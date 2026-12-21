#pragma once

#include <cstddef>
#include <cstdint>

namespace WebControl {
constexpr uint32_t SessionBit = 0x80000000u;
constexpr size_t TextLimit = 192;
enum class Service : uint8_t { Off, Starting, Ready, Stopping, Error };

struct Command {
  uint32_t peer;
  uint32_t id;
  char type;
  char text[TextLimit + 1];
};

struct Snapshot {
  int wpm, freq, volume, ratio, weight;
  unsigned localQueued, webQueued;
  char mode;
  bool cw, key, tx, muted;
};

bool readSnapshot(uint32_t peer, Snapshot &data);
bool take(Command &command);
void complete(const Command &command, bool success);
bool enabled();
bool busy();
Service service();
void setEnabled(bool value);
void poll(uint32_t address, bool logEnabled);
uint32_t session();
void recordCharacter(char character, uint32_t remotePeer = 0);
}
