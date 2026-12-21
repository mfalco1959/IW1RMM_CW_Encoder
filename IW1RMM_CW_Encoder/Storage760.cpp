#include "Storage760.h"
#include <Arduino.h>
#include <Preferences.h>
#include <fcntl.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <cerrno>
#include <atomic>
#include <cctype>
#include <esp_heap_caps.h>
#include <ctime>
#include <cstring>

namespace Storage760 {
namespace {
bool writeAll(int fd, const char *data, size_t size) {
  while (size) {
    const ssize_t sent = write(fd, data, size);
    if (sent <= 0) return false;
    data += sent;
    size -= sent;
  }
  return true;
}

LogStatus selected;
bool initialized = false;
std::atomic<uint32_t> revision{1};
constexpr char Root[] = "/sd";
constexpr char Legacy[] = "/sd/QSOARCH";

struct Reader {
  int fd;
  unsigned pos = 0, end = 0, blocks = 0;
  bool failed = false;
  unsigned char buffer[256];
  int get() {
    if (pos == end) {
      const auto n = read(fd, buffer, sizeof(buffer));
      if (n <= 0) { failed = n < 0; return -1; }
      pos = 0;
      end = n;
      if (!(++blocks % 8)) vTaskDelay(1);
    }
    return buffer[pos++];
  }
};

bool scan(int fd, unsigned &total, void (*visit)(void *, unsigned, const QsoAdif::Record &) = nullptr,
          void *context = nullptr) {
  if (lseek(fd, 0, SEEK_SET) != 0) return false;
  Reader input{fd};
  static QsoAdif::Record record;
  memset(record.value, 0, sizeof(record.value));
  bool header = false, started = false, fields = false;
  total = 0;
  for (int c; (c = input.get()) >= 0;) {
    if (c != '<') {
      if (!c || (started && !isspace(c))) return false;
      continue;
    }
    char tag[96];
    unsigned used = 0;
    while ((c = input.get()) >= 0 && c != '>') {
      if (used == sizeof(tag)-1 || c < 33 || c > 126 || c == '<') return false;
      tag[used++] = toupper(c);
    }
    if (c < 0 || !used) return false;
    tag[used] = 0;
    started = true;
    if (!strcmp(tag, "EOH")) {
      if (header || total) return false;
      header = true;
      fields = false;
      memset(record.value, 0, sizeof(record.value));
      continue;
    }
    if (!strcmp(tag, "EOR")) {
      if (!fields || !record.value[QsoAdif::Call][0]) return false;
      if (visit) visit(context, total, record);
      ++total;
      fields = false;
      memset(record.value, 0, sizeof(record.value));
      continue;
    }
    char *digits = strchr(tag, ':');
    if (!digits) return false;
    *digits++ = 0;
    if (!*tag || !isdigit(static_cast<unsigned char>(*digits))) return false;
    for (const char *p = tag; *p; ++p) if (!isalnum(static_cast<unsigned char>(*p)) && *p != '_') return false;
    unsigned length = 0;
    while (isdigit(static_cast<unsigned char>(*digits))) {
      if (length > (UINT32_MAX - 9) / 10) return false;
      length = length * 10 + (*digits++ - '0');
    }
    if (*digits && (*digits != ':' || !isalpha(static_cast<unsigned char>(digits[1])) || digits[2])) return false;
    char *value = nullptr;
    for (unsigned i = 0; i < QsoAdif::Count; ++i) {
      if (!strcmp(tag, QsoAdif::Labels[i])) { value = record.value[i]; break; }
    }
    for (unsigned i = 0; i < length; ++i) {
      c = input.get();
      if (c <= 0) return false;
      if (value && i < QsoAdif::ValueSize - 1) value[i] = c;
    }
    if (value) value[min(length, unsigned(QsoAdif::ValueSize - 1))] = 0;
    fields = true;
  }
  return !input.failed && !fields && (header || total);
}

void logResources(const char *operation, const char *phase) {
  constexpr uint32_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
  Serial.printf("[ADIF] %s %s heap=%u block=%u stack_min=%u\n", operation, phase,
                unsigned(heap_caps_get_free_size(caps)), unsigned(heap_caps_get_largest_free_block(caps)),
                unsigned(uxTaskGetStackHighWaterMark(nullptr)));
}
bool inspect(const char *path, unsigned &total) {
  const int fd = open(path, O_RDONLY);
  if (fd < 0) return false;
  const bool valid = scan(fd, total);
  return close(fd) == 0 && valid;
}

bool persist(const char *id) {
  Preferences store;
  if (!store.begin("cyd-qso", false)) return false;
  const size_t written = store.putString("openlog", id);
  const bool ok = *id ? written == strlen(id) : !store.getString("openlog", "!").length();
  store.end();
  return ok;
}

void init() {
  if (initialized) return;
  initialized = true;
  Preferences store;
  char id[LogIdSize]{}, path[LogPathSize];
  if (store.begin("cyd-qso", true)) {
    if (store.isKey("openlog")) store.getString("openlog", id, sizeof(id));
    store.end();
  }
  if (*id) {
    if (existingLog(id, path) && inspect(path, selected.count)) strcpy(selected.id, path + 4);
    else selected.missing = true;
  }
}

bool current() {
  init();
  if (!*selected.id) return false;
  char path[LogPathSize];
  struct stat st{};
  if (logPath(selected.id, path) && stat(path, &st) == 0 && !S_ISDIR(st.st_mode)) return true;
  selected.id[0] = 0;
  selected.count = 0;
  selected.missing = true;
  ++revision;
  return false;
}

bool matches(const char *id) { return current() && id && !strcasecmp(id, selected.id); }

bool usableLogName(const char *name) {
  const size_t len = strlen(name);
  if (len < 5 || len > 255 || strcasecmp(name + len - 4, ".ADI")) return false;
  for (const unsigned char *p = reinterpret_cast<const unsigned char *>(name); *p; ++p) {
    if (*p < 32 || *p == 127 || strchr("/\\\"*:<>?|", *p)) return false;
  }
  return true;
}

template<class Visit>
bool visitLogs(Visit visit) {
  for (const char *directory : {Root, Legacy}) {
    DIR *dir = opendir(directory);
    if (!dir) {
      if (directory == Legacy && errno == ENOENT) continue;
      return false;
    }
    bool done = false;
    int error = 0;
    while (!done) {
      errno = 0;
      const auto *entry = readdir(dir);
      if (!entry) { error = errno; break; }
      if (entry->d_type == DT_DIR || !usableLogName(entry->d_name)) continue;
      char id[LogIdSize];
      snprintf(id, sizeof(id), "%s%s", directory == Legacy ? "QSOARCH/" : "", entry->d_name);
      done = visit(id);
    }
    if (closedir(dir) != 0 || error) return false;
    if (done) return true;
  }
  return true;
}

bool duplicateTime(const char *a, const char *b) {
  if (!strcmp(a,b)) return true;
  if (strlen(a) == 4 && strlen(b) == 6) return !memcmp(a,b,4) && !strcmp(b+4,"00");
  return strlen(a) == 6 && strlen(b) == 4 && !memcmp(a,b,4) && !strcmp(a+4,"00");
}
} // namespace

bool usableName(const char *name) {
  const size_t len = strlen(name);
  if (len < 5 || len > 48 || strcasecmp(name + len - 4, ".txt") != 0) return false;
  for (size_t i = 0; i < len - 4; ++i) {
    const char c = name[i];
    if (!(c >= 'A' && c <= 'Z') && !(c >= 'a' && c <= 'z') &&
        !(c >= '0' && c <= '9') && c != '_' && c != '-') return false;
  }
  return true;
}

void defaults(QsoAdif::Record &qso) {
  qso = {};
  strcpy(qso.value[QsoAdif::Mode], "CW");
  strcpy(qso.value[QsoAdif::Sent], "599");
  strcpy(qso.value[QsoAdif::Received], "599");
  strcpy(qso.value[QsoAdif::Band], "20M");
  strcpy(qso.value[QsoAdif::Station], "IW1RMM");
  Preferences settings;
  if (settings.begin("cyd-qso", true)) {
    settings.getString("station", qso.value[QsoAdif::Station], QsoAdif::ValueSize);
    settings.end();
  }
  const time_t now = time(nullptr);
  struct tm utc{};
  if (gmtime_r(&now, &utc) && utc.tm_year >= 120) {
    strftime(qso.value[QsoAdif::Date], QsoAdif::ValueSize, "%Y%m%d", &utc);
    strftime(qso.value[QsoAdif::Time], QsoAdif::ValueSize, "%H%M%S", &utc);
  }
}

uint32_t logRevision() { return revision.load(); }
void status(LogStatus &out, bool verify) { if (verify) current(); out = selected; }

bool logPath(const char *id, char (&path)[LogPathSize]) {
  if (!id || strlen(id) >= LogIdSize) return false;
  const bool legacy = !strncmp(id, "QSOARCH/", 8);
  if (!usableLogName(id + (legacy ? 8 : 0))) return false;
  snprintf(path, sizeof(path), "/sd/%s", id);
  return true;
}

bool existingLog(const char *id, char (&path)[LogPathSize]) {
  if (!logPath(id, path)) return false;
  bool found = false;
  const bool listed = visitLogs([&](const char *entry) {
    if (strcasecmp(id, entry)) return false;
    found = logPath(entry, path);
    return true;
  });
  return listed && found;
}

bool listLogs(unsigned skip, char *out, size_t capacity, unsigned &next) {
  unsigned seen = 0, written = 0;
  size_t used = 0;
  next = 0;
  *out = 0;
  return visitLogs([&](const char *id) {
    if (seen++ < skip) return false;
    const size_t len = strlen(id);
    if (used + len + 2 > capacity) { next = skip + written; return true; }
    memcpy(out + used, id, len);
    used += len;
    out[used++] = '\n';
    out[used] = 0;
    ++written;
    return false;
  });
}

const char *openLog(const char *id) {
  logResources("OPEN", "begin");
  if (current()) return "Close the open log first";
  char path[LogPathSize];
  unsigned count;
  if (!existingLog(id, path) || !inspect(path, count)) return "ADIF missing or incomplete";
  if (!persist(id)) return "Open status not saved to NVS";
  strcpy(selected.id, path + 4);
  selected.count = count;
  selected.missing = false;
  ++revision;
  logResources("OPEN", "ok");
  return nullptr;
}

const char *newLog(const char *base) {
  if (current()) return "Close the open log first";
  if (!base || !*base || strlen(base) > 32) return "Invalid log name";
  for (const char *p = base; *p; ++p)
    if (!isalnum(static_cast<unsigned char>(*p)) && *p != '_' && *p != '-') return "Invalid log name";
  char id[37], path[LogPathSize];
  snprintf(id, sizeof(id), "%s.ADI", base);
  if (!logPath(id, path)) return "Invalid log name";
  const int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0666);
  if (fd < 0) return errno == EEXIST ? "File already exists" : "Cannot create log";
  const bool written = writeAll(fd, QsoAdif::Header, sizeof(QsoAdif::Header)-1) && fsync(fd) == 0;
  const bool closed = close(fd) == 0;
  if (!written || !closed) { unlink(path); return "ADIF header not saved"; }
  if (const char *error = openLog(id)) { ++revision; return error; }
  return nullptr;
}

const char *closeLog(const char *expected) {
  logResources("CLOSE", "begin");
  if (!initialized || !*selected.id || !expected || strcasecmp(expected, selected.id))
    return "Open log changed; refresh";
  if (!persist("")) return "Closed status not saved to NVS";
  selected = {};
  ++revision;
  logResources("CLOSE", "ok");
  return nullptr;
}

const char *deleteLog(const char *id) {
  char path[LogPathSize];
  if (!existingLog(id, path)) return "ADIF file not found";
  if (matches(path + 4)) return "Close the open log first";
  if (unlink(path) != 0) return "Cannot delete log";
  ++revision;
  return nullptr;
}

long committedSize(int fd) {
  unsigned total;
  return scan(fd, total) ? lseek(fd, 0, SEEK_END) : -1;
}

const char *save(QsoAdif::Record &record, bool confirmPrior, const char *expected) {
  if (!matches(expected)) return "No log open or open log changed";
  if (const char *invalid = QsoAdif::validate(record)) return invalid;
  char line[QsoAdif::RecordSize], path[LogPathSize];
  const size_t length = QsoAdif::encode(record, line);
  if (!length) return "Record ADIF troppo lungo";
  if (!logPath(selected.id, path)) return "Invalid ADIF filename";
  const int fd = open(path, O_RDWR);
  if (fd < 0) return "Cannot open active log";
  struct Check { const QsoAdif::Record &record; bool exact = false, prior = false; } check{record};
  unsigned count;
  const bool readable = scan(fd, count, [](void *ctx, unsigned, const QsoAdif::Record &row) {
    auto &c = *static_cast<Check *>(ctx);
    for (auto f : {QsoAdif::Call, QsoAdif::Date, QsoAdif::Band, QsoAdif::Mode}) {
      if (strcasecmp(row.value[f], c.record.value[f])) return;
    }
    if (duplicateTime(row.value[QsoAdif::Time], c.record.value[QsoAdif::Time])) c.exact = true;
    else c.prior = true;
  }, &check);
  const long offset = readable ? lseek(fd, 0, SEEK_END) : -1;
  if (offset < 0 || check.exact || (check.prior && !confirmPrior)) {
    close(fd);
    if (offset < 0) return "Incomplete or unreadable ADIF log";
    return check.exact ? Duplicate : Prior;
  }
  const bool ok = writeAll(fd, "\n", 1) && writeAll(fd, line, length) && fsync(fd) == 0;
  if (!ok) { ftruncate(fd, offset); fsync(fd); }
  const bool closed = close(fd) == 0;
  if (!ok || !closed) return "Scrittura SD non confermata";
  selected.count = count + 1;
  ++revision;
  Preferences store;
  if (store.begin("cyd-qso", false)) {
    const char *station = record.value[QsoAdif::Station];
    if (store.getString("station", "IW1RMM") != station) store.putString("station", station);
    store.end();
  }
  return nullptr;
}

bool page(const char *id, unsigned index, unsigned &total, char (&record)[QsoAdif::RecordSize]) {
  total = 0;
  record[0] = 0;
  char path[LogPathSize];
  if (!existingLog(id, path)) return false;
  const int fd = open(path, O_RDONLY);
  if (fd < 0) return false;
  bool ok = scan(fd, total);
  if (ok && index < total) {
    struct Result { unsigned want; char *out; } result{total - index - 1, record};
    unsigned checked;
    ok = scan(fd, checked, [](void *ctx, unsigned i, const QsoAdif::Record &row) {
      const auto &r = *static_cast<Result *>(ctx);
      if (i != r.want) return;
      size_t used = 0;
      for (unsigned f = 0; f < QsoAdif::Count; ++f) {
        const auto *v = row.value[f];
        if (!*v) continue;
        const size_t length = strlen(v);
        char tag[42];
        const int n = snprintf(tag, sizeof(tag), "<%s:%u>", QsoAdif::Labels[f], unsigned(length));
        if (n <= 0 || size_t(n) + length + 2 >= QsoAdif::RecordSize - used) continue;
        memcpy(r.out + used, tag, n);
        used += n;
        memcpy(r.out + used, v, length);
        used += length;
        r.out[used++] = ' ';
      }
      r.out[used] = 0;
    }, &result) && checked == total;
  }
  return close(fd) == 0 && ok;
}
}
