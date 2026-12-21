#include "WebManage.h"
#include "WebControl.h"
#include "Storage760.h"
#include "SdWorker.h"
#include "Trainer.h"
#include <Arduino.h>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <cstring>
#include <cstdlib>
#include <cerrno>
#include <esp_random.h>
#include <new>

namespace WebManage {
namespace {
struct Work {
  httpd_req_t *req;
  uint32_t peer;
};

esp_err_t reply(httpd_req_t *req, const char *status, const char *message) {
  httpd_resp_set_status(req, status);
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  httpd_resp_set_type(req, "text/plain; charset=utf-8");
  return httpd_resp_sendstr(req, message);
}

bool valid(const Work &work) { return WebControl::session() == work.peer; }

bool body(const Work &work, char *out, size_t capacity) {
  const size_t size = work.req->content_len;
  if (size >= capacity) return false;
  size_t used = 0;
  while (used < size && valid(work)) {
    const int n = httpd_req_recv(work.req, out + used, size - used);
    if (n <= 0) return false;
    used += n;
  }
  out[used] = 0;
  return valid(work) && used == size && !memchr(out, 0, size);
}

const char *ok = "200 OK";
const char *invalid = "400 Bad Request";
const char *sdError = "503 Service Unavailable";

esp_err_t macro(const Work &work, const char *index) {
  auto *req = work.req;
  if (!index || strlen(index) != 1 || *index < '0' || *index > '5') return reply(req, invalid, "Invalid macro index");
  char text[193];
  if (req->method == HTTP_GET) {
    if (!readMacro(*index - '0', text, sizeof(text))) return reply(req, sdError, "Macro too long");
    return reply(req, ok, text);
  }
  if (req->method != HTTP_POST || !body(work, text, sizeof(text))) return reply(req, invalid, "Invalid macro");
  for (const char *c = text; *c; ++c) {
    if (*c < 32 || *c > 126) return reply(req, invalid, "Use one line of ASCII text");
  }
  if (!saveMacro(*index - '0', text)) return reply(req, sdError, "NVS save failed");
  return reply(req, ok, "Macro saved");
}

__attribute__((noinline)) esp_err_t download(const Work &work, const char *path, bool adif) {
  auto *req = work.req;
  const int fd = open(path, O_RDONLY);
  if (fd < 0) return reply(req, "404 Not Found", "File unavailable");
  long remaining = adif ? Storage760::committedSize(fd) : lseek(fd, 0, SEEK_END);
  if (remaining < 0 || lseek(fd, 0, SEEK_SET) < 0) {
    close(fd);
    return reply(req, sdError, "SD read failed");
  }
  httpd_resp_set_type(req, adif ? "application/octet-stream" : "text/plain");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  char disposition[300];
  snprintf(disposition, sizeof(disposition), "attachment; filename=\"%s\"", strrchr(path, '/') + 1);
  httpd_resp_set_hdr(req, "Content-Disposition", disposition);
  char block[Storage760::Chunk];
  bool sent = true;
  while (remaining > 0 && valid(work)) {
    const ssize_t length = read(fd, block, min(remaining, long(sizeof(block))));
    if (length <= 0 || httpd_resp_send_chunk(req, block, length) != ESP_OK) {
      sent = false;
      break;
    }
    remaining -= length;
  }
  const bool closed = close(fd) == 0;
  if (sent && closed && remaining == 0 && valid(work)) return httpd_resp_send_chunk(req, nullptr, 0);
  return ESP_FAIL;
}

__attribute__((noinline)) esp_err_t upload(const Work &work, const char *path) {
  auto *req = work.req;
  if (req->content_len > Storage760::MaxUpload) return reply(req, "413 Payload Too Large", "TXT limit: 64 KiB");
  if (access(path, F_OK) == 0) return reply(req, "409 Conflict", "TXT already exists");
  constexpr char temp[] = "/sd/.CWUPLOAD.TMP";
  const int fd = open(temp, O_WRONLY | O_CREAT | O_TRUNC, 0666);
  if (fd < 0) return reply(req, sdError, "Cannot open temporary file");
  size_t left = req->content_len;
  char bytes[Storage760::Chunk];
  bool written = true;
  while (left && valid(work)) {
    const int count = httpd_req_recv(req, bytes, min(left, sizeof(bytes)));
    if (count <= 0 || write(fd, bytes, count) != count) {
      written = false;
      break;
    }
    left -= count;
  }
  const bool flushed = written && !left && valid(work) && fsync(fd) == 0;
  const bool closed = close(fd) == 0;
  if (flushed && closed && valid(work) && rename(temp, path) == 0) {
    txtListChanged();
    return reply(req, ok, "TXT saved");
  }
  unlink(temp);
  return reply(req, sdError, "Upload not confirmed");
}

__attribute__((noinline)) esp_err_t files(const Work &work, const char *cursor) {
  auto *req = work.req;
  unsigned skip = 0;
  if (cursor && *cursor) {
    char *end;
    const unsigned long value = strtoul(cursor, &end, 10);
    if (*end || value > 65535) return reply(req, invalid, "Invalid page");
    skip = value;
  }
  DIR *root = opendir("/sd");
  if (!root) return reply(req, sdError, "Cannot read SD directory");
  char page[840];
  size_t used = 0;
  unsigned seen = 0, count = 0;
  bool more = false;
  while (valid(work)) {
    const auto *entry = readdir(root);
    if (!entry) break;
    if (entry->d_type == DT_DIR || !Storage760::usableName(entry->d_name)) continue;
    if (seen++ < skip) continue;
    if (count == 16) { more = true; break; }
    used += snprintf(page + used, sizeof(page) - used, "%s\n", entry->d_name);
    ++count;
  }
  const int closed = closedir(root);
  if (!valid(work) || closed) return ESP_FAIL;
  snprintf(page + used, sizeof(page) - used, "%u", more ? skip + count : 0);
  return reply(req, ok, page);
}

__attribute__((noinline)) esp_err_t viewLog(httpd_req_t *req, char *argument) {
  if (!argument) return reply(req, invalid, "Select an ADIF file");
  auto *separator = strchr(argument, ',');
  if (!separator) return reply(req, invalid, "Invalid page");
  *separator++ = 0;
  char *end;
  const unsigned long index = strtoul(argument, &end, 10);
  if (!*argument || *end || index > 10000000) return reply(req, invalid, "Invalid page");
  char record[QsoAdif::RecordSize];
  unsigned total;
  if (!Storage760::page(separator, index, total, record)) return reply(req, sdError, "Cannot read ADIF log");
  char count[16];
  snprintf(count, sizeof(count), "%u\n", total);
  httpd_resp_set_type(req, "text/plain; charset=utf-8");
  if (httpd_resp_sendstr_chunk(req, count) != ESP_OK ||
      (*record && httpd_resp_sendstr_chunk(req, record) != ESP_OK)) return ESP_FAIL;
  return httpd_resp_sendstr_chunk(req, nullptr);
}

__attribute__((noinline)) esp_err_t logRequest(const Work &work, const char *argument) {
  auto *req = work.req;
  if (req->method != HTTP_POST || !argument || (argument[0] != '0' && argument[0] != '1') ||
      argument[1] != ',') return reply(req, invalid, "Active log identity required");
  char text[QsoAdif::RecordSize];
  auto *record = new (std::nothrow) QsoAdif::Record{};
  if (!record) return reply(req, sdError, "Insufficient RAM");
  const bool parsed = body(work, text, sizeof(text)) && QsoAdif::decodeForm(text, *record);
  const char *error = parsed ? Storage760::save(*record, argument[0] == '1', argument + 2) : "Invalid QSO fields";
  delete record;
  if (error == Storage760::Prior) return reply(req, "409 Conflict", "PRIOR: QSO already worked today on the same band and mode");
  if (error == Storage760::Duplicate) return reply(req, "409 Conflict", "Exact duplicate: QSO not saved");
  if (error) {
    if (!strcmp(error, "Data o ora UTC futura")) error = "Future UTC date or time";
    else if (!strcmp(error, "FREQ fuori dalla banda")) error = "Frequency outside selected band";
    else if (!strncmp(error, "RS inviato", 10) || !strncmp(error, "RST inviato", 11)) error = "Invalid sent report for mode";
    else if (!strncmp(error, "RS ricevuto", 11) || !strncmp(error, "RST ricevuto", 12)) error = "Invalid received report for mode";
    else if (!strcmp(error, "Record ADIF troppo lungo")) error = "ADIF record too long";
    else if (!strcmp(error, "Scrittura SD non confermata")) error = "SD write not confirmed";
  }
  return reply(req, error ? invalid : ok, error ? error : "QSO saved");
}

__attribute__((noinline)) esp_err_t play(const Work &work, const char *path) {
  auto *req = work.req;
  const int fd = open(path, O_RDONLY);
  if (fd < 0) return reply(req, "404 Not Found", "TXT unavailable");
  char text[Storage760::MaxPlay + 1];
  const ssize_t length = read(fd, text, sizeof(text));
  const bool closed = close(fd) == 0;
  if (!closed || length <= 0 || length >= ssize_t(sizeof(text))) return reply(req, invalid, "WEB playback: TXT from 1 to 1024 bytes");
  text[length] = 0;
  for (ssize_t i = 0; i < length; ++i) {
    if (text[i] == '\n' || text[i] == '\r' || text[i] == '\t') text[i] = ' ';
    else if (text[i] < 32 || text[i] > 126) return reply(req, invalid, "WEB playback: use ASCII");
  }
  if (!valid(work) || !playTxt(work.peer, text)) return reply(req, "409 Conflict", "CW queue busy");
  return reply(req, ok, "Playback queued");
}

__attribute__((noinline)) esp_err_t logStatus(httpd_req_t *req, bool verify) {
  Storage760::LogStatus status;
  Storage760::status(status, verify);
  char text[Storage760::LogIdSize + 32];
  snprintf(text, sizeof(text), "%s\n%u\n%u", status.id, status.count, unsigned(status.missing));
  return reply(req, ok, text);
}

__attribute__((noinline)) esp_err_t adifList(httpd_req_t *req, const char *argument) {
  unsigned skip = 0, next;
  if (argument) {
    char *end;
    const unsigned long value = strtoul(argument, &end, 10);
    if (*end || value > 65535) return reply(req, invalid, "Invalid page");
    skip = value;
  }
  char page[840];
  if (!Storage760::listLogs(skip, page, sizeof(page) - 12, next)) return reply(req, sdError, "Cannot list ADIF files");
  const size_t used = strlen(page);
  snprintf(page + used, sizeof(page) - used, "%u", next);
  return reply(req, ok, page);
}

__attribute__((noinline)) esp_err_t uploadAdif(const Work &work, const char *path) {
  auto *req = work.req;
  if (!req->content_len || req->content_len > Storage760::MaxUpload)
    return reply(req, "413 Payload Too Large", "ADIF from 1 to 65536 bytes");
  if (access(path, F_OK) == 0) return reply(req, "409 Conflict", "ADIF already exists");
  if (errno != ENOENT) return reply(req, sdError, "Cannot verify destination");
  char temp[36];
  snprintf(temp, sizeof(temp), "/sd/.AD%08lx.TMP", static_cast<unsigned long>(esp_random()));
  const int fd = open(temp, O_RDWR | O_CREAT | O_EXCL, 0666);
  if (fd < 0) return reply(req, sdError, "Temporary file unavailable");
  size_t left = req->content_len;
  char block[Storage760::Chunk];
  while (left && valid(work)) {
    const int n = httpd_req_recv(req, block, min(left, sizeof(block)));
    if (n <= 0 || write(fd, block, n) != n) break;
    left -= n;
  }
  const bool flushed = !left && valid(work) && fsync(fd) == 0;
  const bool parsed = flushed && Storage760::committedSize(fd) == long(req->content_len);
  const bool closed = close(fd) == 0;
  if (parsed && closed && valid(work) && access(path, F_OK) != 0 && errno == ENOENT && rename(temp, path) == 0)
    return reply(req, ok, "ADIF saved");
  unlink(temp);
  return reply(req, flushed && !parsed ? invalid : sdError,
               flushed && !parsed ? "Invalid or incomplete ADIF" : "Upload not confirmed");
}

__attribute__((noinline)) esp_err_t adifOperation(const Work &work, const char *route, char *argument) {
  auto *req = work.req;
  if (!strcmp(route, "logs") && req->method == HTTP_GET) return adifList(req, argument);
  if (!strcmp(route, "viewadi") && req->method == HTTP_GET) return viewLog(req, argument);
  if (req->method == HTTP_POST) {
    const char *error;
    if (!strcmp(route, "newlog")) error = Storage760::newLog(argument);
    else if (!strcmp(route, "openadi")) error = Storage760::openLog(argument);
    else if (!strcmp(route, "closeadi")) error = Storage760::closeLog(argument);
    else return reply(req, invalid, "Invalid ADIF operation");
    return reply(req, error ? "409 Conflict" : ok, error ? error : "ADIF status updated");
  }
  char path[Storage760::LogPathSize];
  if (strcmp(route, "adif") || !Storage760::logPath(argument, path)) return reply(req, invalid, "Invalid ADIF name");
  if (req->method == HTTP_GET) {
    if (!Storage760::existingLog(argument, path)) return reply(req, "404 Not Found", "ADIF unavailable");
    return download(work, path, true);
  }
  if (req->method == HTTP_PUT && !strchr(argument, '/')) return uploadAdif(work, path);
  if (req->method == HTTP_DELETE) {
    const char *error = Storage760::deleteLog(argument);
    return reply(req, error ? "409 Conflict" : ok, error ? error : "ADIF deleted");
  }
  return reply(req, invalid, "Invalid ADIF operation");
}

bool decodeArgument(const char *source, char *out, size_t capacity) {
  if (!source) return true;
  const auto hex = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
  };
  while (*source) {
    unsigned char c = *source++;
    if (c == '%') {
      if (!source[0] || !source[1]) return false;
      const int hi = hex(source[0]), lo = hex(source[1]);
      if (hi < 0 || lo < 0) return false;
      source += 2;
      c = hi * 16 + lo;
    }
    if (c < 32 || c == 127 || capacity < 2) return false;
    *out++ = c;
    --capacity;
  }
  *out = 0;
  return true;
}

__attribute__((noinline)) esp_err_t sdRequest(const Work &work, const char *route, char *argument) {
  auto *req = work.req;
  // CLOSE only commits the active identity to NVS. The single worker excludes SAVE.
  if (!strcmp(route, "closeadi") && req->method == HTTP_POST) {
    if (Trainer::active()) return reply(req, sdError, "Close TRAINER before closing the log");
    return valid(work) ? adifOperation(work, route, argument) : ESP_FAIL;
  }
  const bool statusRequest = !strcmp(route, "logstatus") && req->method == HTTP_GET;
  const auto access = Storage760::begin();
  if (access != Storage760::Access::Ready) {
    if (statusRequest && access == Storage760::Access::Busy && valid(work)) return logStatus(req, false);
    return reply(req, sdError, access == Storage760::Access::Absent ? "SD unavailable" : "SD busy");
  }
  struct Release { ~Release() { Storage760::end(); } } release;
  if (!valid(work)) return ESP_FAIL;
  if (statusRequest) return logStatus(req, true);
  if (strcmp(route, "log") == 0) return logRequest(work, argument);

  if (strcmp(route, "files") == 0 && req->method == HTTP_GET) return files(work, argument);
  if (!strcmp(route, "logs") || !strcmp(route, "logstatus") || !strcmp(route, "viewadi") ||
      !strcmp(route, "newlog") || !strcmp(route, "openadi") || !strcmp(route, "closeadi") ||
      !strcmp(route, "adif")) return adifOperation(work, route, argument);
  if (!argument || !Storage760::usableName(argument)) return reply(req, invalid, "Invalid TXT name");
  char path[56];
  snprintf(path, sizeof(path), "/sd/%s", argument);
  if (strcmp(route, "play") == 0 && req->method == HTTP_POST) return play(work, path);
  if (strcmp(route, "txt") == 0) {
    if (req->method == HTTP_GET) return download(work, path, false);
    if (req->method == HTTP_PUT) return upload(work, path);
    if (req->method == HTTP_DELETE) {
      if (unlink(path) != 0) return reply(req, sdError, "Delete failed");
      txtListChanged();
      return reply(req, ok, "TXT deleted");
    }
  }
  return reply(req, "404 Not Found", "Unknown operation");
}

__attribute__((noinline)) esp_err_t defaults(httpd_req_t *req) {
  QsoAdif::Record record;
  Storage760::defaults(record);
  char fields[150];
  snprintf(fields, sizeof(fields), "%s\n%s\n%s\n%s\n%s\n%s\n%s", record.value[QsoAdif::Date],
           record.value[QsoAdif::Time], record.value[QsoAdif::Band], record.value[QsoAdif::Mode],
           record.value[QsoAdif::Sent], record.value[QsoAdif::Received], record.value[QsoAdif::Station]);
  return reply(req, ok, fields);
}

void worker(void *arg) {
  auto *job = static_cast<Work *>(arg);
  auto *req = job->req;
  if (req->content_len) httpd_resp_set_hdr(req, "Connection", "close");
  char route[16], decoded[Storage760::LogIdSize + 12];
  const char *start = req->uri + 8;
  const char *query = strchr(start, '?');
  const size_t length = query ? size_t(query - start) : strlen(start);
  const char *error = nullptr;
  esp_err_t result = ESP_FAIL;
  if (length >= sizeof(route)) error = "Invalid or oversized path";
  else if (!valid(*job)) error = "Session expired";
  else {
    memcpy(route, start, length);
    route[length] = 0;
    const bool unchanged = !strcmp(route,"txt") || !strcmp(route,"play") || !strcmp(route,"files") ||
                           !strcmp(route,"macro") || !strcmp(route,"defaults");
    char *argument = query ? decoded : nullptr;
    if (query && unchanged && strlen(start) < 64) strcpy(decoded, query + 1);
    else if (query && (unchanged || !decodeArgument(query + 1, decoded, sizeof(decoded)))) error = "Invalid or oversized path";
    if (!error) {
      if (strcmp(route, "macro") == 0) result = macro(*job, argument);
      else if (strcmp(route, "defaults") == 0 && req->method == HTTP_GET) result = defaults(req);
      else result = sdRequest(*job, route, argument);
    }
  }
  if (error) result = reply(req, invalid, error);
  const int fd = httpd_req_to_sockfd(req);
  const auto server = req->handle;
  const bool closeAfter = req->content_len || result != ESP_OK;
  httpd_req_async_handler_complete(req);
  if (closeAfter) httpd_sess_trigger_close(server, fd);
  delete job;
}
}

bool busy() { return SdWorker::busy(); }

esp_err_t start(httpd_req_t *req, uint32_t peer) {
  const auto reject = [req](const char *status, const char *text) {
    if (req->content_len) httpd_resp_set_hdr(req, "Connection", "close");
    const auto result = reply(req, status, text);
    // Impedisce di interpretare un corpo residuo come nuova richiesta.
    return req->content_len ? ESP_FAIL : result;
  };
  const auto slot = SdWorker::reserve();
  if (slot == SdWorker::Slot::Busy) return reject("429 Too Many Requests", "SD busy. Retry.");
  if (slot == SdWorker::Slot::NoMemory) return reject(sdError, "Insufficient RAM for SD worker");
  auto *job = new (std::nothrow) Work{nullptr, peer};
  if (job && httpd_req_async_handler_begin(req, &job->req) == ESP_OK) {
    SdWorker::dispatch(worker, job);
    return ESP_OK;
  }
  delete job;
  SdWorker::cancel();
  return reject(sdError, "Insufficient RAM for HTTP request");
}
}
