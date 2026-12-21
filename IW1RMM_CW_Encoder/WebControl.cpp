#include "WebControl.h"
#include "Trainer.h"
#include "WebManage.h"
#include "SdWorker.h"
#include "WebFeedback.h"
#include "WebControlPage.h"
#include "WebControlPageGzip.h"

#include <Arduino.h>
#include <atomic>
#include <cstring>
#include <new>
#include <esp_heap_caps.h>
#include <esp_http_server.h>
#include <esp_random.h>

namespace WebControl {
namespace {
constexpr uint32_t LeaseMs = 3200;
constexpr uint32_t HeapCaps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
constexpr size_t WorkerStack = 3072;
std::atomic<bool> allowed{false}, working{false};
std::atomic<bool> textLog{true};
std::atomic<Service> status{Service::Off};
std::atomic<uint32_t> desiredAddress{0};
std::atomic<uint32_t> activePeer{0}, deadline{0};
std::atomic<bool> feedbackLost{false};
portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
struct Context {
  char token[17];
  uint32_t resultId;
  bool resultOk, inFlight, available;
  Command mailbox;
  FeedbackRing feedback;
};
Context *context = nullptr;  // Valido solo mentre WEB Ã¨ avviato. Accessi sotto lock.
uint32_t generation = 0, sequence = 0;

void revokeLocked() {
  activePeer.store(0);
  if (!context) return;
  context->token[0] = 0;
  context->available = context->inFlight = false;
  context->resultId = 0;
}

bool hasTime(uint32_t now) {
  return static_cast<int32_t>(deadline.load() - now) > 0;
}

bool matchesLocked(const char *candidate, uint32_t now) {
  return context && allowed.load() && desiredAddress.load() && activePeer.load() &&
         hasTime(now) && strcmp(context->token, candidate) == 0;
}

void recordFeedback(uint8_t value, uint32_t remotePeer) {
  const uint32_t peer = activePeer.load(std::memory_order_relaxed);
  if (!peer || (remotePeer && remotePeer != peer)) return;
  const uint32_t now = millis();
  if (!portTRY_ENTER_CRITICAL(&lock, 0)) {
    feedbackLost.store(true, std::memory_order_relaxed);
    return;
  }
  if (activePeer.load(std::memory_order_relaxed) == peer && context && hasTime(now)) {
    context->feedback.push(value);
  }
  portEXIT_CRITICAL(&lock);
}

bool readCursor(httpd_req_t *req, uint32_t &cursor) {
  if (!httpd_req_get_hdr_value_len(req, "X-CW-Cursor")) return true;
  char value[11];
  if (httpd_req_get_hdr_value_str(req, "X-CW-Cursor", value, sizeof(value)) != ESP_OK) return false;
  for (const char *c = value; *c; ++c) {
    if (*c < '0' || *c > '9') return false;
    const uint32_t digit = *c - '0';
    if (cursor > (UINT32_MAX - digit) / 10) return false;
    cursor = cursor * 10 + digit;
  }
  return true;
}

esp_err_t respond(httpd_req_t *req, const char *code, const char *body) {
  httpd_resp_set_status(req, code);
  httpd_resp_set_type(req, "text/plain; charset=utf-8");
  return httpd_resp_sendstr(req, body);
}

bool headerIs(httpd_req_t *req, const char *name, const char *value) {
  char buf[40];
  return httpd_req_get_hdr_value_str(req, name, buf, sizeof(buf)) == ESP_OK &&
         strcmp(buf, value) == 0;
}

bool acceptsGzip(httpd_req_t *req) {
  char encodings[128];
  if (httpd_req_get_hdr_value_str(req, "Accept-Encoding", encodings, sizeof(encodings)) != ESP_OK) return false;
  char *state = nullptr;
  for (char *entry = strtok_r(encodings, ",", &state); entry; entry = strtok_r(nullptr, ",", &state)) {
    while (*entry == ' ' || *entry == '\t') ++entry;
    if (strncasecmp(entry, "gzip", 4) != 0) continue;
    entry += 4;
    while (*entry == ' ' || *entry == '\t') ++entry;
    if (!*entry) return true;
    if (*entry++ != ';') continue;
    while (*entry == ' ' || *entry == '\t') ++entry;
    return strncasecmp(entry, "q=", 2) == 0 && strtod(entry + 2, nullptr) > 0;
  }
  return false;
}

bool localRequest(httpd_req_t *req, char (&ip)[16]) {
  const uint32_t addr = desiredAddress.load();
  if (!addr || !allowed.load() || service() != Service::Ready) return false;
  const auto *b = reinterpret_cast<const uint8_t *>(&addr);
  snprintf(ip, sizeof(ip), "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
  char origin[24];
  snprintf(origin, sizeof(origin), "http://%s", ip);
  return headerIs(req, "Host", ip) &&
         (!httpd_req_get_hdr_value_len(req, "Origin") || headerIs(req, "Origin", origin));
}

bool validCommand(Command &command, size_t length) {
  if (length < 1) return false;
  command.type = command.text[0];
  memmove(command.text, command.text + 1, length);
  --length;
  const char code = command.type;
  if (code == 't') {
    bool hasText = false;
    for (size_t i = 0; i < length; ++i) {
      char &c = command.text[i];
      if (c == '\r' || c == '\n' || c == '\t') c = ' ';
      if (c < 32 || c > 126) return false;
      hasText |= c != ' ';
    }
    return hasText;
  }
  if (strchr("cqnhaiz", code)) return length == 0;
  if (code == 'm') return length == 1 && strchr("ABKO", command.text[0]);
  if (!strchr("wfvrs", code) || !length || length > 4) return false;
  int value = 0;
  for (size_t i = 0; i < length; ++i) {
    const char c = command.text[i];
    if (c < '0' || c > '9') return false;
    value = value * 10 + c - '0';
  }
  switch (code) {
    case 'w': return value >= 5 && value <= 100;
    case 'f': return value >= 300 && value <= 1200;
    case 'v': return value <= 4;
    case 'r': return value >= 250 && value <= 400;
    case 's': return value >= 80 && value <= 120;
    default: return false;
  }
}

esp_err_t handle(httpd_req_t *req) {
  char ip[16];
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
  if (!localRequest(req, ip)) return respond(req, "403 Forbidden", "WEB disabled or invalid origin");
  if (req->method == HTTP_GET && strcmp(req->uri, "/") == 0) {
    httpd_resp_set_hdr(req, "Content-Security-Policy",
      "default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; "
      "connect-src 'self'; img-src data:; frame-ancestors 'none'; form-action 'none'");
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Vary", "Accept-Encoding");
    const char *body = WEB_CONTROL_PAGE;
    size_t bodyLength = sizeof(WEB_CONTROL_PAGE) - 1;
    if (acceptsGzip(req)) {
      httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
      body = reinterpret_cast<const char *>(WEB_CONTROL_PAGE_GZIP);
      bodyLength = sizeof(WEB_CONTROL_PAGE_GZIP);
    }
    // Keep individual TCP writes small on the shared Wi-Fi heap.
    constexpr size_t chunkSize = 1024;
    for (size_t offset = 0; offset < bodyLength; offset += chunkSize) {
      const size_t remaining = bodyLength - offset;
      const esp_err_t error = httpd_resp_send_chunk(req, body + offset,
          remaining < chunkSize ? remaining : chunkSize);
      if (error != ESP_OK) return error;
    }
    return httpd_resp_send_chunk(req, nullptr, 0);
  }
  const bool download = req->method == HTTP_GET &&
    (strncmp(req->uri, "/manage/adif?", 13) == 0 || strncmp(req->uri, "/manage/txt?", 12) == 0);
  if (!download && !headerIs(req, "X-CW-Client", "1")) return respond(req, "403 Forbidden", "Unauthorized client");

  if (strcmp(req->uri, "/claim") == 0) {
    if (req->content_len) return respond(req, "400 Bad Request", "Unexpected request body");
    char fresh[17];
    snprintf(fresh, sizeof(fresh), "%08lx%08lx",
             static_cast<unsigned long>(esp_random()), static_cast<unsigned long>(esp_random()));
    const uint32_t now = millis();
    portENTER_CRITICAL(&lock);
    const bool ready = context && allowed.load() && desiredAddress.load();
    const bool claimed = ready && (!activePeer.load() || !hasTime(now));
    if (claimed) {
      revokeLocked();
      memcpy(context->token, fresh, sizeof(context->token));
      context->feedback.next = context->feedback.count = 0;
      feedbackLost.store(false, std::memory_order_relaxed);
      generation = (generation + 1) & ~SessionBit;
      deadline.store(now + LeaseMs);
      activePeer.store(generation | SessionBit);
    }
    portEXIT_CRITICAL(&lock);
    if (!ready) return respond(req, "503 Service Unavailable", "WEB disabled");
    if (!claimed) return respond(req, "409 Conflict", "WEB session already in use. Disconnect the other browser or tab, then retry.");
    if (textLog.load()) Serial.println("[WEB] Sessione acquisita");
    char cookie[80];
    snprintf(cookie, sizeof(cookie), "CWDownload=%s; Path=/manage; SameSite=Strict; HttpOnly", fresh);
    httpd_resp_set_hdr(req, "Set-Cookie", cookie);
    return respond(req, "200 OK", fresh);
  }

  char candidate[17];
  size_t candidateSize = sizeof(candidate);
  if (httpd_req_get_hdr_value_str(req, "X-CW-Session", candidate, sizeof(candidate)) != ESP_OK &&
      (!download || httpd_req_get_cookie_val(req, "CWDownload", candidate, &candidateSize) != ESP_OK)) {
    return respond(req, "403 Forbidden", "Session required");
  }
  const bool stateRequest = strcmp(req->uri, "/state") == 0;
  const bool stopRequest = strcmp(req->uri, "/stop") == 0;
  const bool releaseRequest = strcmp(req->uri, "/release") == 0;
  const bool commandRequest = strcmp(req->uri, "/command") == 0;
  const bool trainerBlocksCommand = commandRequest && Trainer::active();
  const bool manageRequest = strncmp(req->uri, "/manage/", 8) == 0;
  if (!commandRequest && !manageRequest && req->content_len) return respond(req, "400 Bad Request", "Unexpected request body");
  uint32_t now = millis();
  portENTER_CRITICAL(&lock);
  const bool authorized = matchesLocked(candidate, now);
  const uint32_t peer = activePeer.load();
  const uint32_t last = authorized ? context->resultId : 0;
  const bool ok = authorized && context->resultOk;
  if (authorized && stateRequest) deadline.store(now + LeaseMs);
  if (authorized && (stopRequest || releaseRequest)) revokeLocked();
  portEXIT_CRITICAL(&lock);
  if (!authorized) return respond(req, "403 Forbidden", "Session expired");
  if (manageRequest) return WebManage::start(req, peer);
  if (stopRequest || releaseRequest) {
    if (stopRequest) Trainer::stop();
    if (textLog.load()) Serial.println(stopRequest ? "[WEB] STOP remoto" : "[WEB] Session closed");
    return respond(req, "200 OK", stopRequest ? "STOP" : "Session closed");
  }
  if (stateRequest) {
    uint32_t cursor = 0;
    if (!readCursor(req, cursor)) return respond(req, "400 Bad Request", "Invalid cursor");
    Snapshot data{};
    if (!readSnapshot(peer, data)) return respond(req, "503 Service Unavailable", "Encoder busy");
    uint8_t events[FeedbackRing::Batch];
    bool gap = false;
    size_t count = 0;
    bool more = false;
    portENTER_CRITICAL(&lock);
    const bool current = activePeer.load() == peer && context;
    if (current) {
      FeedbackRing &ring = context->feedback;
      if (feedbackLost.exchange(false, std::memory_order_relaxed)) {
        ring.count = 0;
        cursor = ring.next;
        gap = true;
      } else {
        count = ring.read(cursor, events, gap);
        more = cursor != ring.next;
      }
    }
    portEXIT_CRITICAL(&lock);
    if (!current) return respond(req, "403 Forbidden", "Session expired");
    const bool resources = headerIs(req, "X-CW-Resources", "1");
    char json[512];
    size_t length = snprintf(json, sizeof(json),
             "{\"version\":\"v7.8.0\",\"ip\":\"%s\",\"wpm\":%d,\"freq\":%d,\"volume\":%d,"
             "\"ratio\":%d,\"weight\":%d,\"mode\":\"%c\",\"cw\":%u,\"key\":%u,\"tx\":%u,"
             "\"muted\":%u,\"local\":%u,\"web\":%u,\"result\":%lu,\"ok\":%u,"
             "\"cursor\":%lu,\"gap\":%u,\"more\":%u,\"events\":[",
             ip, data.wpm, data.freq, data.volume, data.ratio, data.weight, data.mode,
             unsigned(data.cw), unsigned(data.key), unsigned(data.tx), unsigned(data.muted),
             data.localQueued, data.webQueued, static_cast<unsigned long>(last), unsigned(ok),
             static_cast<unsigned long>(cursor),
             unsigned(gap), unsigned(more));
    for (size_t i = 0; i < count && length < sizeof(json); ++i) {
      length += snprintf(json + length, sizeof(json) - length, "%s%u", i ? "," : "", unsigned(events[i]));
    }
    if (length >= sizeof(json)) return ESP_FAIL;
    if (resources) {
      length += snprintf(json + length, sizeof(json) - length, "],\"heap\":%u,\"largest\":%u}",
                         unsigned(heap_caps_get_free_size(HeapCaps)),
                         unsigned(heap_caps_get_largest_free_block(HeapCaps)));
    } else {
      length += snprintf(json + length, sizeof(json) - length, "]}");
    }
    if (length >= sizeof(json)) return ESP_FAIL;
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, json);
  }

  const size_t length = req->content_len;
  if (!length || length > TextLimit + 1) return respond(req, "413 Payload Too Large", "Text limit: 192 bytes");
  Command cmd{};
  size_t received = 0;
  const uint32_t started = millis();
  while (received < length) {
    if (millis() - started >= 1000) return ESP_FAIL;
    const int n = httpd_req_recv(req, cmd.text + received, length - received);
    if (n <= 0) return ESP_FAIL;
    received += n;
  }
  if (memchr(cmd.text, 0, length) || !validCommand(cmd, length)) {
    return respond(req, "400 Bad Request", "Invalid command or text");
  }
  uint32_t id = 0;
  now = millis();
  portENTER_CRITICAL(&lock);
  const bool stillAuthorized = matchesLocked(candidate, now);
  const bool training = trainerBlocksCommand || Trainer::active();
  if (stillAuthorized && !context->inFlight && !training) {
    cmd.peer = peer;
    if (++sequence == 0) ++sequence;
    cmd.id = id = sequence;
    context->mailbox = cmd;
    context->available = context->inFlight = true;
  }
  portEXIT_CRITICAL(&lock);
  if (!stillAuthorized) return respond(req, "403 Forbidden", "Session expired");
  if (training) return respond(req, "409 Conflict", "Trainer active");
  if (!id) return respond(req, "429 Too Many Requests", "Previous command still running");
  char accepted[12];
  snprintf(accepted, sizeof(accepted), "%lu", static_cast<unsigned long>(id));
  return respond(req, "202 Accepted", accepted);
}

esp_err_t start(httpd_handle_t &server) {
  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  config.task_priority = 1;
  config.core_id = 0;
  config.max_open_sockets = 2;
  config.max_uri_handlers = 7;
  config.uri_match_fn = httpd_uri_match_wildcard;
  config.backlog_conn = 2;
  config.lru_purge_enable = true;
  config.recv_wait_timeout = 1;
  config.send_wait_timeout = 1;
  esp_err_t error = httpd_start(&server, &config);
  if (error != ESP_OK) return error;
  const httpd_uri_t routes[] = {
    {"/", HTTP_GET, handle, nullptr},
    {"/state", HTTP_GET, handle, nullptr},
    {"/claim", HTTP_POST, handle, nullptr},
    {"/command", HTTP_POST, handle, nullptr},
    {"/stop", HTTP_POST, handle, nullptr},
    {"/release", HTTP_POST, handle, nullptr},
    {"/manage/*", static_cast<httpd_method_t>(HTTP_ANY), handle, nullptr}
  };
  for (const auto &route : routes) {
    error = httpd_register_uri_handler(server, &route);
    if (error != ESP_OK) return error;
  }
  return ESP_OK;
}

void worker(void *) {
  httpd_handle_t server = nullptr;
  const uint32_t ip = desiredAddress.load();
  esp_err_t error = ESP_ERR_NO_MEM;
  Context *allocated = nullptr;
  const bool sdWorkerAllocated = SdWorker::started();
  if (heap_caps_get_free_size(HeapCaps) >= (sdWorkerAllocated ? 12288u : 16384u) &&
      heap_caps_get_largest_free_block(HeapCaps) >= (sdWorkerAllocated ? 6144u : 8192u)) {
    allocated = new (std::nothrow) Context{};
    if (allocated) {
      portENTER_CRITICAL(&lock);
      context = allocated;
      portEXIT_CRITICAL(&lock);
      error = start(server);
    }
  }
  if (error == ESP_OK && (heap_caps_get_free_size(HeapCaps) < (sdWorkerAllocated ? 6144u : 10240u) ||
                          heap_caps_get_largest_free_block(HeapCaps) < 4096)) error = ESP_ERR_NO_MEM;
  if (error == ESP_OK && allowed.load() && desiredAddress.load() == ip) {
    status.store(Service::Ready);
    if (textLog.load()) {
      Serial.printf("[WEB] LISTEN :80 heap=%u largest=%u\n",
                    unsigned(heap_caps_get_free_size(HeapCaps)), unsigned(heap_caps_get_largest_free_block(HeapCaps)));
    }
    while (allowed.load() && desiredAddress.load() == ip) {
      const uint32_t now = millis();
      portENTER_CRITICAL(&lock);
      const bool expired = activePeer.load() && !hasTime(now);
      if (expired) revokeLocked();
      portEXIT_CRITICAL(&lock);
      if (expired && textLog.load()) Serial.println("[WEB] Timeout sessione");
      vTaskDelay(pdMS_TO_TICKS(50));
    }
  }
  status.store(Service::Stopping);
  setEnabled(false);
  while (WebManage::busy()) vTaskDelay(pdMS_TO_TICKS(20));
  portENTER_CRITICAL(&lock);
  context = nullptr;
  portEXIT_CRITICAL(&lock);
  delete allocated;
  if (server) {
    const esp_err_t stopped = httpd_stop(server);
    if (stopped != ESP_OK) {
      if (textLog.load()) Serial.printf("[WEB] Arresto fallito: %s\n", esp_err_to_name(stopped));
      status.store(Service::Error);
      vTaskDelete(nullptr);  // Mantiene l'esclusione TCP fino al riavvio.
      return;
    }
  }
  if (textLog.load()) {
    if (error != ESP_OK) Serial.printf("[WEB] Avvio fallito: %s heap=%u largest=%u\n",
                                        esp_err_to_name(error), unsigned(heap_caps_get_free_size(HeapCaps)),
                                        unsigned(heap_caps_get_largest_free_block(HeapCaps)));
    else Serial.println("[WEB] OFF");
  }
  status.store(error == ESP_OK ? Service::Off : Service::Error);
  working.store(false);
  vTaskDelete(nullptr);
}
}

bool enabled() { return allowed.load(); }
bool busy() { return enabled() || working.load(); }
Service service() { return status.load(); }

void setEnabled(bool value) {
  portENTER_CRITICAL(&lock);
  allowed.store(value);
  if (!value) revokeLocked();
  portEXIT_CRITICAL(&lock);
}

void poll(uint32_t address, bool logEnabled) {
  textLog.store(logEnabled);
  const uint32_t previous = desiredAddress.exchange(address);
  if (!address || (previous && previous != address)) setEnabled(false);
  if (!address || !enabled() || working.exchange(true)) return;
  status.store(Service::Starting);
  if (xTaskCreatePinnedToCore(worker, "CW-Web", WorkerStack, nullptr, 1, nullptr, 0) != pdPASS) {
    setEnabled(false);
    status.store(Service::Error);
    working.store(false);
    if (logEnabled) Serial.println("[WEB] Task non disponibile");
  }
}

uint32_t session() {
  const uint32_t peer = activePeer.load();
  return peer && allowed.load() && desiredAddress.load() && hasTime(millis()) &&
         activePeer.load() == peer ? peer : 0;
}

void recordCharacter(char character, uint32_t remotePeer) {
  recordFeedback(static_cast<uint8_t>(character), remotePeer);
}

bool take(Command &command) {
  const uint32_t now = millis();
  portENTER_CRITICAL(&lock);
  const bool ready = context && context->available && hasTime(now);
  if (ready) {
    command = context->mailbox;
    context->available = false;
  }
  portEXIT_CRITICAL(&lock);
  return ready;
}

void complete(const Command &command, bool success) {
  portENTER_CRITICAL(&lock);
  if (context && activePeer.load() == command.peer &&
      context->inFlight && context->mailbox.id == command.id) {
    context->resultId = command.id;
    context->resultOk = success;
    context->inFlight = false;
  }
  portEXIT_CRITICAL(&lock);
}
}
