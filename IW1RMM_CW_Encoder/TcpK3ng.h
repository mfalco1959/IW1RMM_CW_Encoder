#pragma once

#include <cstddef>
#include <cstdint>

namespace TcpK3ng {
constexpr uint16_t Port = 7300;
constexpr size_t LineLimit = 512;
enum class State { Off, Waiting, Listening, Connected };

// Socket ownership stays with loop(). The serial task exchanges one line at a time.
void poll(uint32_t address);
void setEnabled(bool enabled);
bool enabled();
State state();
uint32_t session();
void cancelPeer();
bool readLine(char (&line)[LineLimit + 1], uint32_t &session);
void reply(uint32_t session, const char *data, size_t length);
}
