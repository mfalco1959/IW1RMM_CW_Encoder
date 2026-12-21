#include "QsoAdif.h"
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <cstdint>
#include <ctime>

namespace QsoAdif {
namespace {
bool digit(char c) { return c >= '0' && c <= '9'; }
bool letter(char c) { return c >= 'A' && c <= 'Z'; }

bool inList(const char *value, const char *list) {
  const size_t size = strlen(value);
  while (*list) {
    const char *end = strchr(list, ' ');
    const size_t count = end ? size_t(end - list) : strlen(list);
    if (size == count && memcmp(value, list, size) == 0) return true;
    if (!end) break;
    list = end + 1;
  }
  return false;
}

int number(const char *text, size_t count) {
  int value = 0;
  while (count--) {
    if (!digit(*text)) return -1;
    value = value * 10 + *text++ - '0';
  }
  return value;
}

bool validDate(const char *date) {
  if (strlen(date) != 8) return false;
  const int year = number(date, 4), month = number(date + 4, 2), day = number(date + 6, 2);
  constexpr int days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
  if (year < 1900 || month < 1 || month > 12 || day < 1) return false;
  const bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
  return day <= days[month - 1] + (month == 2 && leap);
}

bool validTime(const char *time) {
  const size_t size = strlen(time);
  if (size != 4 && size != 6) return false;
  const int hours = number(time, 2), minutes = number(time + 2, 2);
  const int seconds = size == 6 ? number(time + 4, 2) : 0;
  return hours >= 0 && hours < 24 && minutes >= 0 && minutes < 60 && seconds >= 0 && seconds < 60;
}

bool validCall(const char *call) {
  const size_t len = strlen(call);
  if (len < 3 || len > 20 || call[0] == '/' || call[len - 1] == '/') return false;
  bool alpha = false, numeric = false;
  for (const char *p = call; *p; ++p) {
    alpha |= letter(*p);
    numeric |= digit(*p);
    if (!letter(*p) && !digit(*p) && (*p != '/' || p[1] == '/')) return false;
  }
  return alpha && numeric;
}

struct BandRange { const char *name; uint64_t low, high; };
// ADIF 3.1.7 Band Enumeration, limits in Hz.
constexpr BandRange Bands[] = {
  {"2190M", 135700, 137800}, {"630M", 472000, 479000}, {"560M", 501000, 504000},
  {"160M", 1800000, 2000000}, {"80M", 3500000, 4000000}, {"60M", 5060000, 5450000},
  {"40M", 7000000, 7300000}, {"30M", 10100000, 10150000}, {"20M", 14000000, 14350000},
  {"17M", 18068000, 18168000}, {"15M", 21000000, 21450000}, {"12M", 24890000, 24990000},
  {"10M", 28000000, 29700000}, {"8M", 40000000, 45000000}, {"6M", 50000000, 54000000},
  {"5M", 54000001, 69900000}, {"4M", 70000000, 71000000}, {"2M", 144000000, 148000000},
  {"1.25M", 222000000, 225000000}, {"70CM", 420000000, 450000000}, {"33CM", 902000000, 928000000},
  {"23CM", 1240000000, 1300000000}, {"13CM", 2300000000, 2450000000}, {"9CM", 3300000000, 3500000000},
  {"6CM", 5650000000, 5925000000}, {"3CM", 10000000000, 10500000000}, {"1.25CM", 24000000000, 24250000000},
  {"6MM", 47000000000, 47200000000}, {"4MM", 75500000000, 81000000000},
  {"2.5MM", 119980000000, 123000000000}, {"2MM", 134000000000, 149000000000},
  {"1MM", 241000000000, 250000000000}
};

const BandRange *bandRange(const char *band) {
  for (const auto &range : Bands) if (!strcmp(range.name, band)) return &range;
  return nullptr;
}

const char *validateFreq(const char *freq, const BandRange &range) {
  if (!*freq) return nullptr;
  if (!digit(*freq) || strlen(freq) > 16) return Labels[Freq];
  uint64_t hz = 0;
  while (digit(*freq)) {
    hz = hz * 10 + *freq++ - '0';
    if (hz > range.high / 1000000) return "FREQ fuori dalla banda";
  }
  hz *= 1000000;
  bool subHz = false;
  if (*freq == '.' && digit(freq[1])) {
    uint32_t unit = 100000;
    for (++freq; digit(*freq); ++freq, unit /= 10) {
      hz += unit * (*freq - '0');
      if (!unit && *freq != '0') subHz = true;
    }
  }
  if (*freq || (!hz && !subHz)) return Labels[Freq];
  if (hz < range.low || hz > range.high || (hz == range.high && subHz)) return "FREQ fuori dalla banda";
  return nullptr;
}

bool futureUtc(const char *date, const char *time) {
  const time_t now = std::time(nullptr);
  tm utc{};
  if (!gmtime_r(&now, &utc) || utc.tm_year < 120) return false;
  char current[15];
  if (strftime(current, sizeof(current), "%Y%m%d%H%M%S", &utc) != 14) return false;
  const int day = memcmp(date, current, 8);
  return day > 0 || (day == 0 && memcmp(time, current + 8, strlen(time)) > 0);
}

bool validRef(const char *ref, bool summit) {
  if (!*ref) return true;
  if (strlen(ref) > 20) return false;
  const char *dash = strchr(ref, '-');
  if (!dash || dash == ref || strchr(dash + 1, '-')) return false;
  for (const char *p = ref; p < dash; ++p) {
    if (!letter(*p) && !digit(*p) && (!summit || *p != '/')) return false;
  }
  const char *slash = strchr(ref, '/');
  if (summit && (!slash || slash == ref || dash - slash != 3 || !letter(slash[1]) || !letter(slash[2]))) return false;
  if (!summit && dash - ref > 4) return false;
  const size_t len = strlen(dash + 1);
  return (summit ? len == 3 : (len == 4 || len == 5)) && number(dash + 1, len) >= 0;
}
}

unsigned reportLength(const char *mode) {
  char upper[9];
  const size_t size = strlen(mode);
  if (!size || size >= sizeof(upper)) return 0;
  for (size_t i = 0; i <= size; ++i) {
    const char c = mode[i];
    upper[i] = c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c;
  }
  if (inList(upper, "SSB AM FM DIGVOICE")) return 2;
  return inList(upper, "CW RTTY PSK MFSK") ? 3 : 0;
}

const char *validate(Record &record) {
  auto &v = record.value;
  for (size_t field = 0; field < Count; ++field) {
    if (!memchr(v[field], 0, ValueSize)) return Labels[field];
    for (char *p = v[field]; *p; ++p) {
      if (*p < 32 || *p > 126 || *p == '<') return Labels[field];
      if (field != Comment && *p >= 'a' && *p <= 'z') *p -= 'a' - 'A';
    }
  }
  if (!validCall(v[Call])) return Labels[Call];
  if (!validDate(v[Date])) return Labels[Date];
  if (!validTime(v[Time])) return Labels[Time];
  if (futureUtc(v[Date], v[Time])) return "Data o ora UTC futura";
  const auto *range = bandRange(v[Band]);
  if (!range) return Labels[Band];
  if (const char *error = validateFreq(v[Freq], *range)) return error;
  const auto length = reportLength(v[Mode]);
  if (!length) return Labels[Mode];
  for (const auto i : {Sent, Received}) {
    const char *report = v[i];
    if (strlen(report) != length || report[0] < '1' || report[0] > '5' ||
        report[1] < '1' || report[1] > '9' ||
        (length == 3 && (report[2] < '1' || report[2] > '9'))) {
      if (length == 2) return i == Sent ? "RS inviato non valido" : "RS ricevuto non valido";
      return i == Sent ? "RST inviato non valido" : "RST ricevuto non valido";
    }
  }
  if (!validCall(v[Station])) return Labels[Station];
  if (!validRef(v[Pota], false)) return Labels[Pota];
  if (!validRef(v[Sota], true)) return Labels[Sota];
  return nullptr;
}

size_t encode(const Record &record, char (&out)[RecordSize]) {
  size_t used = 0;
  for (size_t i = 0; i < Count; ++i) {
    const char *value = record.value[i];
    if (!*value) continue;
    const int size = snprintf(out + used, sizeof(out) - used, "<%s:%u>%s ", Labels[i],
                              unsigned(strlen(value)), value);
    if (size < 0 || size_t(size) >= sizeof(out) - used) return 0;
    used += size;
  }
  if (sizeof(out) - used < 7) return 0;
  memcpy(out + used, "<EOR>\n", 7);
  return used + 6;
}

bool decodeForm(const char *body, Record &out) {
  for (size_t field = 0; field < Count; ++field) {
    const char *sep = strchr(body, '\n');
    if ((field + 1 < Count) != bool(sep)) return false;
    const size_t length = sep ? size_t(sep - body) : strlen(body);
    if (length >= ValueSize) return false;
    memcpy(out.value[field], body, length);
    out.value[field][length] = 0;
    if (sep) body = sep + 1;
  }
  return true;
}

bool readField(const char *line, Field field, char *out, size_t capacity) {
  char tag[24];
  snprintf(tag, sizeof(tag), "<%s:", Labels[field]);
  const char *entry = strstr(line, tag);
  if (!entry || !capacity) return false;
  entry += strlen(tag);
  const char *end = strchr(entry, '>');
  if (!end || end - entry > 3 || end == entry) return false;
  const int count = number(entry, end - entry);
  if (count < 0 || size_t(count) >= capacity || strlen(end + 1) < size_t(count)) return false;
  memcpy(out, end + 1, count);
  out[count] = 0;
  return true;
}
}
