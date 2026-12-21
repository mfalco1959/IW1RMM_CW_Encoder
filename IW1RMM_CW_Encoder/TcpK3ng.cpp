#include "TcpK3ng.h"
#include "TcpK3ngLine.h"

#include <Arduino.h>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <lwip/sockets.h>
#include <unistd.h>

namespace TcpK3ng {
namespace {
constexpr size_t OutputSize = 2048;
constexpr size_t IoChunk = 128;
constexpr char overflow[] = "\nERR: risposta troppo lunga\n";
constexpr char badLine[] = "ERR: riga TCP non valida o troppo lunga\n";
static portMUX_TYPE exchangeLock = portMUX_INITIALIZER_UNLOCKED;
std::atomic<uint32_t> active{0};
bool on = false;
int listener = -1;
int client = -1;
uint32_t boundAddress = 0;
uint32_t previousSession = 0;
uint32_t bindAfter = 0;
TcpK3ngLine framer;
uint8_t incoming[IoChunk]{};
size_t inputAt = 0;
size_t inputLength = 0;
char readyLine[LineLimit + 1]{};
uint32_t readySession = 0;
char output[OutputSize]{};
size_t outputHead = 0;
size_t outputSize = 0;

bool wouldBlock() { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR; }

bool nonblocking(int socket) {
  const int flags = fcntl(socket, F_GETFL, 0);
  return flags >= 0 && fcntl(socket, F_SETFL, flags | O_NONBLOCK) == 0;
}

void append(const char *data, size_t length) {
  size_t tail = (outputHead + outputSize) % OutputSize;
  const size_t first = min(length, OutputSize - tail);
  memcpy(output + tail, data, first);
  memcpy(output, data + first, length - first);
  outputSize += length;
}

void dropClient() {
  active.store(0);
  if (client >= 0) close(client);
  client = -1;
  framer.reset();
  inputAt = inputLength = 0;
  portENTER_CRITICAL(&exchangeLock);
  readySession = 0;
  outputHead = outputSize = 0;
  portEXIT_CRITICAL(&exchangeLock);
}

void stopListener() {
  if (client >= 0) dropClient();
  if (listener >= 0) close(listener);
  listener = -1;
  boundAddress = 0;
  bindAfter = 0;
}

void startListener(uint32_t address) {
  listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (listener < 0) return;
  sockaddr_in local{};
  local.sin_family = AF_INET;
  local.sin_port = htons(Port);
  local.sin_addr.s_addr = address;
  int yes = 1;
  setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
  if (!nonblocking(listener) ||
      bind(listener, reinterpret_cast<sockaddr *>(&local), sizeof(local)) != 0 ||
      listen(listener, 1) != 0) {
    close(listener);
    listener = -1;
    return;
  }
  boundAddress = address;
}

void acceptClient() {
  const int peer = accept(listener, nullptr, nullptr);
  if (peer < 0) return;
  if (client >= 0 || !nonblocking(peer)) {
    close(peer);
    return;
  }
  const int yes = 1, idle = 5, interval = 2, count = 3;
  // Keepalive detects a silent path failure even when no further commands arrive.
  if (setsockopt(peer, SOL_SOCKET, SO_KEEPALIVE, &yes, sizeof(yes)) != 0 ||
      setsockopt(peer, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof(idle)) != 0 ||
      setsockopt(peer, IPPROTO_TCP, TCP_KEEPINTVL, &interval, sizeof(interval)) != 0 ||
      setsockopt(peer, IPPROTO_TCP, TCP_KEEPCNT, &count, sizeof(count)) != 0) {
    close(peer);
    return;
  }
  setsockopt(peer, IPPROTO_TCP, TCP_NODELAY, &yes, sizeof(yes));
  client = peer;
  if (++previousSession == 0x80000000u) previousSession = 1;  // Bit alto riservato alle sessioni WEB.
  active.store(previousSession);
}

void pumpOutput() {
  char chunk[IoChunk];
  portENTER_CRITICAL(&exchangeLock);
  const size_t size = min(sizeof(chunk), min(outputSize, OutputSize - outputHead));
  memcpy(chunk, output + outputHead, size);
  portEXIT_CRITICAL(&exchangeLock);
  if (!size) return;
  const int sent = send(client, chunk, size, MSG_DONTWAIT);
  if (sent < 0 && !wouldBlock()) dropClient();
  if (sent <= 0) return;
  portENTER_CRITICAL(&exchangeLock);
  outputHead = (outputHead + sent) % OutputSize;
  outputSize -= sent;
  portEXIT_CRITICAL(&exchangeLock);
}

bool peerEnded() {
  char pending;
  const int result = recv(client, &pending, 1, MSG_PEEK | MSG_DONTWAIT);
  if (result > 0 || (result < 0 && wouldBlock())) return false;
  dropClient();
  return true;
}

void pumpInput(uint32_t id) {
  portENTER_CRITICAL(&exchangeLock);
  const bool busy = readySession != 0;
  portEXIT_CRITICAL(&exchangeLock);
  if (busy) {
    peerEnded();
    return;
  }
  if (inputAt == inputLength) {
    const int received = recv(client, incoming, sizeof(incoming), MSG_DONTWAIT);
    if (received == 0 || (received < 0 && !wouldBlock())) dropClient();
    if (received <= 0) return;
    inputAt = 0;
    inputLength = received;
  }
  while (inputAt < inputLength) {
    const auto step = framer.feed(incoming[inputAt++]);
    if (step == TcpK3ngLine::Result::More) continue;
    if (step == TcpK3ngLine::Result::Invalid) {
      reply(id, badLine, sizeof(badLine) - 1);
      return;
    }
    // Discard the final line if the peer's EOF is already observable.
    if (inputAt == inputLength && peerEnded()) return;
    portENTER_CRITICAL(&exchangeLock);
    if (active.load() == id) {
      strcpy(readyLine, framer.line());
      readySession = id;
    }
    portEXIT_CRITICAL(&exchangeLock);
    return;
  }
}
}

void poll(uint32_t address) {
  if (!on || !address) {
    stopListener();
    return;
  }
  if (listener >= 0 && boundAddress != address) stopListener();
  if (client >= 0 && !active.load()) dropClient();
  if (listener < 0) {
    const uint32_t now = millis();
    if (bindAfter && int32_t(now - bindAfter) < 0) return;
    bindAfter = now + 1000;
    startListener(address);
    if (listener < 0) return;
  }
  acceptClient();
  if (client < 0) return;
  const uint32_t id = active.load();
  if (!id) return;
  pumpInput(id);
  if (client >= 0 && active.load() == id) pumpOutput();
}

void setEnabled(bool value) {
  on = value;
  if (!value) cancelPeer();
}
bool enabled() { return on; }
uint32_t session() { return active.load(); }
void cancelPeer() { active.store(0); }

State state() {
  if (!on) return State::Off;
  if (active.load()) return State::Connected;
  return listener >= 0 ? State::Listening : State::Waiting;
}

bool readLine(char (&line)[LineLimit + 1], uint32_t &id) {
  portENTER_CRITICAL(&exchangeLock);
  id = readySession;
  const bool valid = id && id == active.load();
  if (valid) strcpy(line, readyLine);
  readySession = 0;
  portEXIT_CRITICAL(&exchangeLock);
  return valid;
}

void reply(uint32_t id, const char *data, size_t length) {
  if (!length || !id) return;
  portENTER_CRITICAL(&exchangeLock);
  if (id == active.load()) {
    const size_t remaining = OutputSize - outputSize;
    if (length <= remaining && remaining - length >= sizeof(overflow)) append(data, length);
    else if (remaining >= sizeof(overflow)) append(overflow, sizeof(overflow) - 1);
  }
  portEXIT_CRITICAL(&exchangeLock);
}
}
