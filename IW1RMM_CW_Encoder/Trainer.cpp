#include "Trainer.h"
#include "TrainerWords.h"
#include "TrainerItalian.h"
#include "MorseSpacing.h"
#include "TrainerReception.h"

#include <Arduino.h>
#include <Preferences.h>
#include <atomic>
#include <cctype>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <new>

namespace Trainer {
namespace {
enum Mode : uint8_t { Random, Words, Callsign, Qso, Contest, Paddle, Straight, Sd, Koch };
enum Reveal : uint8_t { During, After, OnRequest };
constexpr char Alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
constexpr char Digits[] = "0123456789";
constexpr char Mixed[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
constexpr char KochOrder[] = "KMURESNAPTLWI.JZ=FOY,VG5/Q9H38B?427C1D60X";
constexpr unsigned KochCount = sizeof(KochOrder) - 1;
static_assert(KochCount <= 48, "Koch selection grid capacity");
constexpr uint64_t KochMask = (uint64_t{1} << KochCount) - 1;
constexpr const char *Practice[] = {
    "CQ CQ DE TEST", "THE BAND IS OPEN", "GOOD MORNING", "MY NAME IS ALEX",
    "THE SIGNAL IS STRONG", "RIG AND ANTENNA", "THANKS FOR THE CALL",
    "WHAT IS YOUR NAME", "THE WEATHER IS CLEAR", "PLEASE SEND AGAIN",
    "COPY IS SOLID HERE", "I AM RUNNING FIVE WATTS", "THE WIND IS LIGHT",
    "MEET ME ON FORTY METERS", "SLOW DOWN A LITTLE", "YOUR TONE IS CLEAN",
    "MY DIPOLE IS IN THE ATTIC", "I LIVE NEAR THE COAST", "GOOD LUCK WITH THE NEW RIG",
    "I CAN HEAR YOU WELL", "THE BAND IS QUIET", "TRY AGAIN AFTER SUNSET",
    "MY ANTENNA IS A VERTICAL", "THANKS FOR THE SIGNAL REPORT",
    "I WILL CALL YOU TOMORROW", "NICE TO MEET YOU ON CW", "PLEASE CONFIRM MY CALL",
    "WE HAD RAIN THIS MORNING", "THE SUN IS SETTING HERE", "I AM USING A STRAIGHT KEY",
    "SEND YOUR SIGNAL REPORT", "I HAVE BEEN ON THE AIR ALL DAY",
    "THE RECEIVER IS WORKING WELL", "THE NOISE IS HIGH TONIGHT",
    "I WILL LISTEN ON THIS FREQUENCY", "HAVE A GOOD WEEKEND", "MY BATTERY IS FULL",
    "I AM OPERATING FROM A PARK", "LET US TRY A LOWER BAND", "THANK YOU AND BEST WISHES",
    "OPEN THE WINDOW", "THE COFFEE IS READY", "I WALK TO WORK", "TAKE THE NEXT TRAIN",
    "THE LAKE IS CALM TODAY", "WE CAN MEET AFTER LUNCH", "THE BOOK IS ON THE TABLE",
    "THERE IS SNOW ON THE HILLS", "TURN LEFT AT THE BRIDGE", "I WILL BRING A MAP",
    "THE CHILDREN ARE HOME FROM SCHOOL", "MY NEIGHBOR GROWS TOMATOES",
    "WE HEARD BIRDS EARLY THIS MORNING", "PLEASE LEAVE THE DOOR OPEN",
    "THE OLD CLOCK IS STILL RUNNING", "I TOOK THE PATH THROUGH THE WOODS"
};
constexpr const char *PracticeItalian[] = {
    "BUONGIORNO", "A DOMANI", "APRITE LA FINESTRA", "BUONA SERATA",
    "IL CAFFE E PRONTO", "IL TRENO STA PER PARTIRE", "IL LIBRO E SUL TAVOLO",
    "PRENDI LA STRADA A DESTRA", "OGGI IL LAGO E CALMO", "CI VEDIAMO DOPO PRANZO",
    "PORTO IO LA MAPPA", "IL PANE E ANCORA CALDO", "LA SCUOLA E VICINA",
    "LA NEVE COPRE LE COLLINE", "SENTO GLI UCCELLI IN GIARDINO", "IL VENTO SOFFIA DA NORD",
    "IL GATTO DORME SUL DIVANO", "MIO NONNO COLTIVA I POMODORI",
    "LASCIA PURE LA PORTA APERTA", "IL VECCHIO OROLOGIO FUNZIONA ANCORA",
    "OGGI HO PRESO IL SENTIERO NEL BOSCO", "DOMANI ANDIAMO AL MARE IN TRENO",
    "SU QUESTA BANDA IL SEGNALE E FORTE", "QUI IL RUMORE E MOLTO BASSO",
    "RIPETI IL TUO NOMINATIVO", "LA MIA ANTENNA E UN DIPOLO", "TRASMETTO CON CINQUE WATT",
    "GRAZIE PER IL RAPPORTO", "PROVIAMO DOPO IL TRAMONTO", "TI ASCOLTO SU QUESTA FREQUENZA",
    "MI RICEVI BENE", "A PRESTO IN FREQUENZA", "IL TEMPO QUI E SERENO",
    "OGGI TRASMETTO DAL PARCO", "LA BATTERIA E CARICA", "POSSIAMO SCENDERE DI BANDA",
    "BUON FINE SETTIMANA", "GRAZIE PER IL COLLEGAMENTO", "LA PROPAGAZIONE STA MIGLIORANDO",
    "PER FAVORE MANDA PIU LENTO"
};
constexpr const char *Names[] = {"ALEX", "ANNA", "BEN", "EMMA", "KIM", "LEE", "MAYA", "NICK", "PAT", "SAM", "TOM", "ZOE"};
constexpr const char *Places[] = {"ROME", "PARIS", "OSLO", "BONN", "LEEDS", "LIMA", "PERTH", "TOKYO", "DOVER", "TURIN", "VIENNA", "MALTA"};
constexpr const char *Rigs[] = {"IC7300", "KX2", "FT891", "FT817", "TS590", "TRX QRP", "K3", "HOMEBREW"};
constexpr const char *Antennas[] = {"DIPOLE", "VERTICAL", "LOOP", "END FED", "YAGI", "LONG WIRE", "INVERTED V", "DOUBLE ZEPP"};

template <size_t N>
const char *choose(const char *const (&options)[N]) { return options[esp_random() % N]; }

constexpr const char *ItalianNames[] = {"ALDO", "ANNA", "CARLO", "ELENA", "GIULIA", "LUCA", "MARCO", "PAOLO", "ROSA", "SARA"};
constexpr const char *ItalianPlaces[] = {"ROMA", "TORINO", "PISA", "GENOVA", "PARMA", "MILANO", "TRIESTE", "BARI", "RIMINI", "NAPOLI"};
constexpr const char *ItalianAntennas[] = {"DIPOLO", "VERTICALE", "LOOP", "END FED", "YAGI", "FILO LUNGO", "V INVERTITA"};

constexpr unsigned Minutes[] = {2, 5, 10, 15, 0};

struct Settings {
  uint8_t mode = Random, wpm = 20, gap = 0, duration = 1, reveal = After;
  uint8_t alphabet = 2, wordLength = 0, koch = 2, file = 0;
  uint8_t manual = 0, tolerance = 1, effective = 0, freeKey = 0;
};
struct Reception {
  TrainerReception::Alignment aligned;
  TrainerReception::Statistics stats;
  TrainerReception::Attempt attempt;
  bool answering = false, evaluated = false, statsView = false, revealView = false, keyboardFailed = false;
  unsigned page = 0;
};

struct Session {
  Settings settings;
  Reception *copy = nullptr;
  bool copyMode = false;
  uint8_t groupSize = 5, wordBand = 0, wordCount = 1;
  uint64_t kochSelection = 3;
  bool italian = false, customKoch = false, kochEditing = false;
  char shown[56]{}, status[80] = "Ready";
  bool exercise = false, rendered = false, loggedDraw = false;
  char group[56]{}, received[56]{}, last[56]{}, sdPart[56]{}, chunk[128]{}, call[12]{}, other[12]{};
  const char *name = nullptr, *place = nullptr, *rig = nullptr, *antenna = nullptr;
  uint8_t report = 0, request = 0;
  bool more = false, waiting = false, extraPending = false;
  uint32_t statusColor = 0xffd24d;
  uint32_t lastInput = 0;
  unsigned pos = 0, receivedSize = 0, offset = 0, length = 0, sequence = 0, round = 0, wordSize = 0;
  uint32_t started = 0, pauseAt = 0, next = 0;
  int fd = -1;
  bool closing = false, presented = false, revealed = false, played = false, checked = false, startedRun = false;
  const char *finish = nullptr;
};

Session *ui = nullptr;
lv_obj_t *layer = nullptr;
lv_obj_t *keyboard = nullptr;
constexpr uint32_t Night = 0x0a0a1a, Blue = 0x0055aa, Green = 0x007700, Red = 0xaa0000,
                   Border = 0x0088cc, Yellow = 0xffff00, Cyan = 0x00ffff, White = 0xffffff,
                   Error = 0xff6666, Disabled = 0x343b43;
bool receiveMode(const Session &s) { return s.settings.mode != Paddle && s.settings.mode != Straight; }
bool copying(const Session &s) { return s.copyMode && receiveMode(s); }
constexpr unsigned DrawReserve = 512;  // 320 B glyph mask limit, plus pool overhead.
void redraw() { if (layer) lv_obj_invalidate(layer); }
void message(Session &s, const char *value, uint32_t color = 0xffd24d) {
  s.statusColor = color;
  snprintf(s.status, sizeof(s.status), "%s", value);
  redraw();
}
std::atomic<Phase> state{Phase::Off};
std::atomic<bool> drained{false};
std::atomic<unsigned> inputMode{0}, speed{20}, effectiveSpeed{0}, tolerance{1}, tx{0}, rx{0}, timing{0};
std::atomic<bool> restartInput{false};
bool freePractice(const Session &s) {
  return s.settings.freeKey && (s.settings.mode == Paddle || s.settings.mode == Straight);
}

unsigned randomBelow(unsigned limit) { return esp_random() % limit; }

void resources(const char *point, const lv_mem_monitor_t &pool) {
  constexpr uint32_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
  Serial.printf("[TRAINER] %s heap=%u largest=%u LVGL free=%u largest=%u frag=%u%% used=%u/%u\n",
      point, unsigned(heap_caps_get_free_size(caps)), unsigned(heap_caps_get_largest_free_block(caps)),
      unsigned(pool.free_size), unsigned(pool.free_biggest_size), unsigned(pool.frag_pct),
      unsigned(pool.total_size - pool.free_size), unsigned(pool.total_size));
}

void resources(const char *point) {
  lv_mem_monitor_t pool{};
  lv_mem_monitor(&pool);
  resources(point, pool);
}

void adjust(Session &s, unsigned id) {
  if (phase() != Phase::Ready) return;
  auto &v = s.settings;
  switch (id) {
    case 1:
      if (v.wpm > 5) --v.wpm;
      if (v.effective >= v.wpm) v.effective = v.wpm > 5 ? v.wpm - 1 : 0;
      break;
    case 2: if (v.wpm < 60) ++v.wpm; break;
    case 3: if (v.gap) --v.gap; break;
    case 4: if (v.gap < 20) ++v.gap; break;
    case 5: v.duration = (v.duration + 1) % 5; break;
    case 6: v.reveal = (v.reveal + 1) % 3; break;
    case 7: case 8: {
      const bool next = id == 7;
      switch (v.mode) {
        case Random: v.alphabet = (v.alphabet + (next ? 1 : 2)) % 3; break;
        case Words:
          if (copying(s)) s.wordBand = (s.wordBand + (next ? 1 : 3)) % 4;
          else v.wordLength = (v.wordLength + (next ? 1 : 7)) % 8;
          break;
        case Koch: {
          const unsigned lessons = sizeof(KochOrder) - 2;
          v.koch = 2 + (v.koch - 2 + (next ? 1 : lessons - 1)) % lessons;
          break;
        }
        case Paddle: case Straight: v.freeKey ^= 1; break;
        case Sd: {
          const unsigned files = textCount();
          if (files) v.file = (v.file + (next ? 1 : files - 1)) % files;
          break;
        }
      }
      break;
    }
    case 9: v.mode = (v.mode + 8) % 9; break;
    case 10: v.mode = (v.mode + 1) % 9; break;
    case 11: v.manual ^= 1; break;
    case 12: v.tolerance = (v.tolerance + 1) % 3; break;
    case 13: if (v.effective > 5) --v.effective; else v.effective = 0; break;
    case 14: if (v.wpm > 5 && v.effective < v.wpm - 1) v.effective = v.effective ? v.effective + 1 : 5; break;
  }
  redraw();
}

void settingsNvs(Session &s, bool save) {
  auto &value = s.settings;
  Preferences store;
  if (!store.begin("cyd-trainer", !save)) {
    if (save) message(s, "Settings could not be saved", 0xff6666);
    return;
  }
  constexpr unsigned DefaultCopy = 3u << 1;
  const unsigned copyOptions = store.isKey("rxcopy") ? store.getULong64("rxcopy", DefaultCopy) : DefaultCopy;
  if (save) {
    const unsigned selected = unsigned(s.copyMode) | ((s.groupSize - 2u) << 1) |
        (unsigned(s.wordBand) << 3) | ((s.wordCount - 1u) << 5);
    if (selected != copyOptions && store.putULong64("rxcopy", selected) != sizeof(uint64_t)) {
      message(s, "COPY settings not saved", Error);
    }
  } else {
    s.copyMode = copyOptions & 1;
    s.groupSize = 2 + ((copyOptions >> 1) & 3);
    s.wordBand = ((copyOptions >> 3) & 3);
    s.wordCount = 1 + ((copyOptions >> 5) & 3);
    if (s.wordCount > 3) s.wordCount = 1;
  }
  // Separate options keep the legacy settings blob compatible with beta.8.
  constexpr uint64_t ItalianFlag = uint64_t{1} << 62;
  constexpr uint64_t CustomFlag = uint64_t{1} << 63;
  const uint64_t stored = store.isKey("o6") ? store.getULong64("o6", 3) : 3;
  if (save) {
    const uint64_t options = s.kochSelection |
        (s.italian ? ItalianFlag : 0) | (s.customKoch ? CustomFlag : 0);
    if (stored != options && store.putULong64("o6", options) != sizeof(options)) {
      message(s, "Options could not be saved", 0xff6666);
    }
  } else {
    s.italian = stored & ItalianFlag;
    s.kochSelection = stored & KochMask;
    if (!s.kochSelection) s.kochSelection = 3;
    s.customKoch = (stored & CustomFlag) && (stored & KochMask);
  }
  if (save) {
    Settings old;
    if (store.getBytes("settings", &old, sizeof(old)) != sizeof(old) ||
        memcmp(&old, &value, sizeof(value))) {
      if (store.putBytes("settings", &value, sizeof(value)) != sizeof(value)) {
        message(s, "Settings could not be saved", 0xff6666);
      }
    }
    return;
  }
  Settings old;
  const size_t size = store.getBytesLength("settings");
  if ((size != sizeof(old) && size != offsetof(Settings, manual)) ||
      store.getBytes("settings", &old, size) != size) return;
  if (old.mode <= Koch && old.wpm >= 5 && old.wpm <= 60 && old.gap <= 20 &&
      old.duration <= 4 && old.reveal <= OnRequest && old.alphabet <= 2 &&
      old.wordLength <= 7 && old.koch >= 2 && old.koch < sizeof(KochOrder) && old.manual <= 1 &&
      old.tolerance <= 2 && (!old.effective || (old.effective >= 5 && old.effective < old.wpm)) &&
      old.freeKey <= 1) {
    value = old;
  }
}

void callsign(char (&out)[12]) {
  const char *const prefixes[] = {"K", "W", "N", "VE", "DL", "G", "F", "I", "JA", "VK", "PY", "ZS"};
  const unsigned length = 2 + randomBelow(2);
  char suffix[4]{};
  for (unsigned i = 0; i < length; ++i) suffix[i] = Alphabet[randomBelow(26)];
  snprintf(out, sizeof(out), "%s%u%s", prefixes[randomBelow(12)], randomBelow(10), suffix);
}

bool sdWord(Session &s) {
  if (s.offset == s.length) {
    const int count = readText(s.fd, s.chunk, sizeof(s.chunk));
    if (count < 0) { s.finish = "SD read error"; return false; }
    if (!count) {
      if (!s.wordSize) { s.finish = "End of file"; return false; }
      s.sdPart[s.wordSize] = 0;
      strcpy(s.group, s.sdPart);
      s.wordSize = 0;
      return true;
    }
    s.offset = 0;
    s.length = count;
  }
  while (s.offset < s.length && s.wordSize < sizeof(s.group) - 1) {
    const int c = toupper(static_cast<unsigned char>(s.chunk[s.offset++]));
    if ((c && strchr(Mixed, c)) || c == '/' || c == '.' || c == ',' || c == '?') {
      s.sdPart[s.wordSize++] = char(c);
    } else if (s.wordSize) {
      s.sdPart[s.wordSize] = 0;
      strcpy(s.group, s.sdPart);
      s.wordSize = 0;
      return true;
    }
  }
  if (s.wordSize < sizeof(s.group) - 1) return false;
  s.sdPart[s.wordSize] = 0;
  strcpy(s.group, s.sdPart);
  s.wordSize = 0;
  return true;
}

bool nextGroup(Session &s) {
  const auto &v = s.settings;
  switch (v.mode) {
    case Random: case Koch: {
      const char *chars = v.mode == Koch ? KochOrder : v.alphabet == 0 ? Alphabet :
                          v.alphabet == 1 ? Digits : Mixed;
      char selected[KochCount];
      unsigned count = v.mode == Koch ? v.koch : strlen(chars);
      if (v.mode == Koch && s.customKoch) {
        count = 0;
        for (unsigned i = 0; i < KochCount; ++i) {
          if (s.kochSelection & (uint64_t{1} << i)) selected[count++] = KochOrder[i];
        }
        chars = selected;
      }
      const unsigned groupsize = copying(s) ? s.groupSize : 5;
      for (unsigned i = 0; i < groupsize; ++i) s.group[i] = chars[randomBelow(count)];
      s.group[groupsize] = 0;
      break;
    }
    case Words: {
      if (copying(s)) {
        const auto *lists = s.italian ? TrainerItalian::Lists : TrainerWords::Lists;
        char result[sizeof(s.group)]{};
        unsigned used = 0;
        for (unsigned i = 0; i < s.wordCount; ++i) {
          const unsigned index = s.wordBand == 1 ? randomBelow(3) :
                                 s.wordBand == 2 ? 3 + randomBelow(3) :
                                 s.wordBand == 3 ? 6 : randomBelow(7);
          const unsigned width = index + 2;
          const auto list = lists[index];
          unsigned pick = randomBelow(list.count);
          const char *word = list.words + width * pick;
          if (!i && s.wordCount == 1 && strlen(s.group) == width && !memcmp(s.group, word, width)) {
            word = list.words + width * ((pick + 1 + randomBelow(list.count - 1)) % list.count);
          }
          if (used) result[used++] = ' ';
          memcpy(result + used, word, width);
          used += width;
        }
        memcpy(s.group, result, used + 1);
        break;
      }
      const unsigned index = v.wordLength ? v.wordLength - 1 : randomBelow(7);
      const unsigned length = index + 2;
      const auto list = s.italian ? TrainerItalian::Lists[index] : TrainerWords::Lists[index];
      const unsigned pick = randomBelow(list.count);
      const char *word = list.words + length * pick;
      if (strlen(s.group) == length && !memcmp(word, s.group, length)) {
        word = list.words + length * ((pick + 1 + randomBelow(list.count - 1)) % list.count);
      }
      memcpy(s.group, word, length);
      s.group[length] = 0;
      break;
    }
    case Callsign: case Qso: case Contest: {
      if (v.mode != Qso || s.round % 5 == 0) {
        callsign(s.call);
        if (v.mode == Qso) {
          do { callsign(s.other); } while (strcmp(s.call, s.other) == 0);
          s.name = s.italian ? choose(ItalianNames) : choose(Names);
          s.place = s.italian ? choose(ItalianPlaces) : choose(Places);
          s.rig = choose(Rigs);
          s.antenna = s.italian ? choose(ItalianAntennas) : choose(Antennas);
          s.report = 55 + randomBelow(5);
        }
      }
      if (v.mode == Callsign) strcpy(s.group, s.call);
      if (v.mode == Qso) {
        constexpr const char *Openings[] = {"CQ CQ", "CQ DX", "CQ CQ CQ", "CQ"};
        constexpr const char *Reports[] = {"UR RST", "RST", "UR SIG"};
        constexpr const char *Copy[] = {"HW CPY", "HW", "QSL"};
        constexpr const char *CopyIT[] = {"COME COPI", "MI COPI", "QSL"};
        constexpr const char *Closings[] = {"TNX FER CALL", "GL AND 73", "TNX NICE QSO", "HPE CUAGN"};
        constexpr const char *ClosingsIT[] = {"TNX QSO", "GRAZIE", "A PRESTO", "VY TNX"};
        switch (s.round++ % 5) {
          case 0: snprintf(s.group, sizeof(s.group), "%s DE %s %s K", choose(Openings), s.call, s.call); break;
          case 1: snprintf(s.group, sizeof(s.group), "%s DE %s %s %u9 K", s.call, s.other, choose(Reports), s.report); break;
          case 2: snprintf(s.group, sizeof(s.group), "NAME %s QTH %s %s K", s.name, s.place, s.italian ? choose(CopyIT) : choose(Copy)); break;
          case 3: {
            const bool qrp = !strcmp(s.rig, "KX2") || !strcmp(s.rig, "FT817") || !strcmp(s.rig, "TRX QRP");
            const unsigned watts = qrp ? 5 : 20 + 10 * randomBelow(9);
            snprintf(s.group, sizeof(s.group), "RIG %s ANT %s PWR %u W BK", s.rig, s.antenna, watts);
            break;
          }
          case 4: snprintf(s.group, sizeof(s.group), "%s DE %s %s 73 SK", s.other, s.call, s.italian ? choose(ClosingsIT) : choose(Closings)); break;
        }
      }
      if (v.mode == Contest) snprintf(s.group, sizeof(s.group), "%s 599 %03u", s.call, ++s.sequence);
      break;
    }
    case Paddle: case Straight: {
      if (freePractice(s)) { s.group[0] = 0; break; }
      const auto *phrases = s.italian ? PracticeItalian : Practice;
      const unsigned choices = s.italian ? sizeof(PracticeItalian) / sizeof(*PracticeItalian) :
                                           sizeof(Practice) / sizeof(*Practice);
      const unsigned index = s.round ? (s.round + randomBelow(choices - 1)) % choices : randomBelow(choices);
      s.round = index + 1;
      strcpy(s.group, phrases[index]);
      break;
    }
    case Sd: return sdWord(s);
  }
  return true;
}

void setSolution(Session &s) {
  const bool show = !s.copy && (listening() || s.revealed || s.settings.reveal == During ||
                    (s.settings.reveal == After && s.played));
  snprintf(s.shown, sizeof(s.shown), "%s", show ? s.group : "");
  redraw();
}

void start(Session &s) {
  if (phase() != Phase::Ready) return;
  if (!copying(s)) {
    delete s.copy;
    s.copy = nullptr;
  } else {
    if (!s.copy) s.copy = new (std::nothrow) Reception;
    if (!s.copy) { message(s, "COPY memory unavailable", Error); return; }
    *s.copy = {};
  }
  s.finish = nullptr;
  if (s.fd >= 0) { closeText(s.fd); s.fd = -1; }
  s.fd = s.settings.mode == Sd ? openText(s.settings.file) : -1;
  if (s.settings.mode == Sd && s.fd < 0) {
    message(s, "Cannot open SD text", 0xff6666);
    return;
  }
  s.pos = s.offset = s.length = s.sequence = s.receivedSize = s.round = s.wordSize = 0;
  s.group[0] = s.received[0] = s.shown[0] = s.last[0] = 0;
  s.request = 0;
  s.waiting = s.extraPending = false;
  s.lastInput = 0;
  restartInput.store(true);
  s.presented = s.revealed = s.played = s.checked = false;
  s.startedRun = s.exercise = true;
  s.next = s.started = millis();
  tx.store(0);
  rx.store(0);
  timing.store(0);
  speed.store(s.settings.wpm);
  effectiveSpeed.store(s.settings.effective);
  tolerance.store(s.settings.tolerance);
  inputMode.store(s.settings.mode == Straight ? 2 : s.settings.mode == Paddle ? 1 : 0);
  message(s, "Running", 0x00ff7f);
  settingsNvs(s, true);
  state.store(Phase::Running);
  resources("START");
}

void pause(Session &s) {
  Phase expected = Phase::Running;
  if (state.compare_exchange_strong(expected, Phase::Paused)) {
    s.pauseAt = millis();
    message(s, "Paused");
    return;
  }
  expected = Phase::Paused;
  if (state.compare_exchange_strong(expected, Phase::Running)) {
    const uint32_t paused = millis() - s.pauseAt;
    s.started += paused;
    s.next += paused;
    if (s.lastInput) s.lastInput += paused;
    message(s, "Running");
  }
}

void closeScreen(Session &s) {
  if (s.closing) return;
  if (phase() == Phase::Ready) settingsNvs(s, true);
  s.closing = true;
  stop();
  message(s, "Stopping. Release the key.");
}

void checkCopy(Session &s) {
  while (s.receivedSize && s.received[s.receivedSize - 1] == ' ') s.received[--s.receivedSize] = 0;
  const auto errors = TrainerPractice::compare(s.group, s.received);
  const unsigned score = TrainerPractice::percentage(strlen(s.group), errors.distance());
  s.checked = true;
  s.next = millis() + 3500;
  const unsigned correct = strlen(s.group) - errors.wrong - errors.missing;
  s.statusColor = !errors.distance() ? 0x00ff7f : score >= 75 ? 0xffd24d : 0xff6666;
  snprintf(s.status, sizeof(s.status), "%u%%  Correct %u  Replaced %u\nMissing %u  Extra %u",
           score, correct, errors.wrong, errors.missing, errors.added);
  redraw();
}

void clearCopy(Session &s) {
  s.receivedSize = 0;
  s.received[0] = 0;
  s.checked = false;
  s.lastInput = 0;
  rx.store(0);
  timing.store(0);
  restartInput.store(true);
}

void requestExercise(Session &s, bool repeat) {
  if (s.copy && s.exercise) {
    if (phase() == Phase::Paused || !s.copy->answering || (s.copy->statsView || s.copy->revealView)) return;
    if (!repeat && !s.copy->evaluated) return;
  }
  if (repeat && !s.last[0]) return;
  if (phase() == Phase::Paused) pause(s);
  if (phase() == Phase::Running) s.request = repeat ? 2 : 1;
}

void checkOrReveal(Session &s) {
  if (listening() && phase() == Phase::Running) {
    if (freePractice(s)) { clearCopy(s); redraw(); }
    else if (!s.checked && s.presented) checkCopy(s);
  } else {
    s.revealed = true;
    setSolution(s);
  }
}

enum Action : uint8_t { LessWpm = 1, MoreWpm, LessGap, MoreGap, Duration, Solution,
  NextOption, PreviousOption, PreviousMode, NextMode, Advance, Timing, LessEffective, MoreEffective,
  Start, Pause, Stop, Close, Check, More, Next, Repeat, Language, KochSet,
  ReceiveType, LengthOption, CopyReveal, Statistics, AlignmentPage, RetryKeyboard };

struct Control {
  lv_area_t box;
  Action action;
  const char *text;
};
constexpr Control setupControls[] = {
    {{6, 28, 54, 60}, PreviousMode, "<"}, {{265, 28, 313, 60}, NextMode, ">"},
    {{6, 65, 54, 97}, PreviousOption, "<"}, {{265, 65, 313, 97}, NextOption, ">"},
    {{6, 102, 54, 134}, LessWpm, "-"}, {{265, 102, 313, 134}, MoreWpm, "+"},
    {{6, 139, 156, 171}, Advance, ""}, {{6, 139, 156, 171}, ReceiveType, ""},
    {{163, 139, 313, 171}, More, "MORE"},
    {{6, 176, 156, 197}, Language, ""}, {{6, 176, 156, 197}, KochSet, "KOCH SET"},
    {{163, 176, 313, 197}, LengthOption, ""},
    {{6, 200, 156, 235}, Start, "START"}, {{163, 200, 313, 235}, Close, "CLOSE"}
};
constexpr Control moreControls[] = {
    {{6, 28, 54, 60}, LessEffective, "-"}, {{265, 28, 313, 60}, MoreEffective, "+"},
    {{6, 65, 54, 97}, LessGap, "-"}, {{265, 65, 313, 97}, MoreGap, "+"},
    {{6, 102, 156, 134}, Duration, ""}, {{163, 102, 313, 134}, Solution, ""},
    {{6, 139, 313, 171}, Timing, ""}, {{6, 139, 313, 171}, Advance, ""},
    {{6, 200, 156, 235}, More, "BACK"}, {{163, 200, 313, 235}, Start, "START"}
};
constexpr Control runControls[] = {
    {{6, 161, 104, 194}, Pause, ""}, {{110, 161, 209, 194}, Stop, "STOP"},
    {{215, 161, 313, 194}, Close, "CLOSE"}, {{6, 200, 104, 235}, Repeat, "REPEAT"},
    {{110, 200, 209, 235}, Next, "NEXT"}, {{215, 200, 313, 235}, Check, ""}
};

constexpr Control copyControls[] = {
    {{6, 24, 102, 52}, Pause, ""}, {{111, 24, 208, 52}, Stop, "STOP"},
    {{217, 24, 313, 52}, Close, "CLOSE"},
    {{6, 79, 102, 107}, CopyReveal, "REVEAL"}, {{111, 79, 208, 107}, Repeat, "REPEAT"},
    {{217, 79, 313, 107}, Statistics, "STATS"}
};
constexpr Control checkedControls[] = {
    {{6, 24, 102, 52}, Pause, ""}, {{111, 24, 208, 52}, Stop, "STOP"},
    {{217, 24, 313, 52}, Close, "CLOSE"},
    {{6, 163, 102, 194}, AlignmentPage, "MORE TEXT"}, {{111, 163, 208, 194}, Statistics, "STATS"},
    {{6, 200, 154, 235}, Repeat, "REPEAT"}, {{163, 200, 313, 235}, Next, "NEXT"}
};
constexpr Control revealControls[] = {
    {{6, 200, 154, 235}, CopyReveal, "BACK"}, {{163, 200, 313, 235}, Stop, "STOP"}
};
constexpr Control statsControls[] = {
    {{6, 200, 154, 235}, Statistics, "BACK"}, {{163, 200, 313, 235}, Stop, "STOP"}
};
constexpr Control noKeyboardControls[] = {
    {{6, 24, 102, 52}, Pause, ""}, {{111, 24, 208, 52}, Stop, "STOP"},
    {{217, 24, 313, 52}, Close, "CLOSE"},
    {{6, 79, 102, 107}, CopyReveal, "REVEAL"}, {{111, 79, 208, 107}, Repeat, "REPEAT"},
    {{217, 79, 313, 107}, Statistics, "STATS"}, {{81, 163, 238, 199}, RetryKeyboard, "KEYBOARD"}
};

const char *const modes[] = {"RANDOM", "WORDS", "CALLSIGN", "QSO", "CONTEST", "PADDLE",
                            "STRAIGHT KEY", "SD TEXT", "KOCH"};
const char *const solutions[] = {"During", "After", "On request"};

const char *optionText(const Session &s, char *out, size_t capacity) {
  const auto &v = s.settings;
  switch (v.mode) {
    case Random: {
      const char *const types[] = {"Letters", "Digits", "Mixed"};
      return types[v.alphabet];
    }
    case Words:
      if (copying(s)) {
        constexpr const char *sizes[]{"Mixed length", "Short: 2-4", "Medium: 5-7", "Long: 8+"};
        return sizes[s.wordBand];
      }
      if (!v.wordLength) return "Mixed length";
      snprintf(out, capacity, "Length %u", v.wordLength + 1);
      return out;
    case Koch:
      if (s.customKoch) {
        snprintf(out, capacity, "Custom: %u characters", unsigned(__builtin_popcountll(s.kochSelection)));
        return out;
      }
      snprintf(out, capacity, "First %u characters", v.koch);
      return out;
    case Paddle: case Straight: return v.freeKey ? "FREE KEY" : "COPY PRACTICE";
    case Sd:
      if (!textCount()) return "No TXT files";
      snprintf(out, capacity, "%.28s", textName(v.file));
      return out;
    default: return "Standard exercise";
  }
}

struct Controls {
  const Control *items;
  size_t count;
};
Controls controls(const Session &s) {
  if (s.exercise && s.copy) {
    if (s.copy->revealView) return {revealControls, sizeof(revealControls) / sizeof(*revealControls)};
    if (s.copy->statsView) return {statsControls, sizeof(statsControls) / sizeof(*statsControls)};
    if (s.copy->evaluated || phase() == Phase::Ready) {
      return {checkedControls, sizeof(checkedControls) / sizeof(*checkedControls)};
    }
    if (s.copy->keyboardFailed) return {noKeyboardControls, sizeof(noKeyboardControls) / sizeof(*noKeyboardControls)};
    return {copyControls, sizeof(copyControls) / sizeof(*copyControls)};
  }
  if (s.exercise) return {runControls, sizeof(runControls) / sizeof(*runControls)};
  if (s.more) return {moreControls, sizeof(moreControls) / sizeof(*moreControls)};
  return {setupControls, sizeof(setupControls) / sizeof(*setupControls)};
}

bool visible(Action action, const Session &s) {
  const auto mode = s.settings.mode;
  if (action == ReceiveType) return receiveMode(s);
  if (action == Advance) return s.more ? receiveMode(s) && !copying(s) : !receiveMode(s);
  if (action == Timing) return !receiveMode(s);
  if (action == Solution) return !copying(s);
  if (action == LengthOption) return copying(s) && (mode == Words || mode == Random || mode == Koch);
  if (action == Language) return mode == Words || mode == Qso || mode == Paddle || mode == Straight;
  return action != KochSet || mode == Koch;
}

bool enabled(Action action, Phase current, const Session &s) {
  const bool running = current == Phase::Running || current == Phase::Paused;
  if (action == Pause || action == Close) return true;
  if (s.copy && s.exercise) {
    const auto &c = *s.copy;
    switch (action) {
      case CopyReveal: return c.revealView || (current == Phase::Running && c.answering);
      case RetryKeyboard: return current == Phase::Running && c.answering;
      case Repeat: return current == Phase::Running && c.answering && s.last[0];
      case Next: return current == Phase::Running && c.evaluated;
      case Statistics: return c.answering || c.statsView || current == Phase::Ready;
      case AlignmentPage: return c.evaluated && c.aligned.size > 40;
      default: break;
    }
  }
  if (action == Repeat) return running && s.last[0];
  if (action == Stop || action == Next) return running;
  if (action == Check) return !listening() || running;
  if (s.customKoch && s.settings.mode == Koch && (action == NextOption || action == PreviousOption)) return false;
  return current == Phase::Ready;
}

void rectangle(lv_draw_ctx_t *context, const lv_area_t &area, uint32_t color, bool button = false) {
  lv_draw_rect_dsc_t descriptor;
  lv_draw_rect_dsc_init(&descriptor);
  descriptor.bg_color = lv_color_hex(color);
  descriptor.bg_opa = LV_OPA_COVER;
  if (button) {
    descriptor.radius = 4;
    descriptor.border_width = 1;
    descriptor.border_opa = LV_OPA_COVER;
    descriptor.border_color = lv_color_hex(color == Disabled ? Disabled : Border);
  }
  lv_draw_rect(context, &descriptor, &area);
}

void text(lv_draw_ctx_t *context, const lv_area_t &area, const char *value,
          lv_text_align_t alignment = LV_TEXT_ALIGN_LEFT, uint32_t color = 0xffffff,
          const lv_font_t *font = &lv_font_montserrat_14) {
  lv_draw_label_dsc_t descriptor;
  lv_draw_label_dsc_init(&descriptor);
  descriptor.font = font;
  descriptor.color = lv_color_hex(color);
  descriptor.align = alignment;
  lv_draw_label(context, &descriptor, &area, value, nullptr);
}

const char *controlText(const Control &control, const Session &s, Phase current,
                        char *out, size_t capacity) {
  switch (control.action) {
    case Duration:
      if (!Minutes[s.settings.duration]) return "Time: Unlimited";
      snprintf(out, capacity, "Time: %u min", Minutes[s.settings.duration]);
      return out;
    case Solution:
      snprintf(out, capacity, "Solution: %s", solutions[s.settings.reveal]);
      return out;
    case Language: return s.italian ? "ITALIAN" : "ENGLISH";
    case ReceiveType: return copying(s) ? "MODE: COPY" : "MODE: LISTEN";
    case LengthOption:
      if (s.settings.mode == Words) snprintf(out, capacity, "%u WORD%s", s.wordCount, s.wordCount == 1 ? "" : "S");
      else snprintf(out, capacity, "%u CHARACTERS", s.groupSize);
      return out;
    case Advance: return s.settings.manual ? "ADV: MANUAL" : "ADV: AUTO";
    case Timing: {
      const char *const profiles[] = {"TIMING: RELAXED", "TIMING: NORMAL", "TIMING: STRICT"};
      return profiles[s.settings.tolerance];
    }
    case Pause: return current == Phase::Ready ? "SETUP" : current == Phase::Paused ? "RESUME" : "PAUSE";
    case Check: return listening() ? (freePractice(s) ? "CLEAR" : "CHECK") : "REVEAL";
    default: return control.text;
  }
}

constexpr lv_area_t KochApply{163, 200, 313, 235};
constexpr lv_area_t KochProgression{6, 200, 156, 235};

lv_area_t kochCell(unsigned index) {
  const lv_coord_t x = 6 + (index % 8) * 39;
  const lv_coord_t y = 31 + (index / 8) * 26;
  return {x, y, lv_coord_t(x + 34), lv_coord_t(y + 23)};
}

bool hits(const lv_area_t &box, const lv_point_t &point) {
  return point.x >= box.x1 && point.x <= box.x2 && point.y >= box.y1 && point.y <= box.y2;
}

void drawKoch(Session &s, lv_draw_ctx_t *context) {
  text(context, {8, 6, 311, 25}, "KOCH SET  |  KEY INHIBITED", LV_TEXT_ALIGN_LEFT, 0x00ffff, &lv_font_montserrat_16);
  for (unsigned i = 0; i < KochCount; ++i) {
    auto cell = kochCell(i);
    const bool selected = s.kochSelection & (uint64_t{1} << i);
    rectangle(context, cell, selected ? Green : Blue, true);
    const char symbol[] = {KochOrder[i], 0};
    cell.y1 += 3;
    text(context, cell, symbol, LV_TEXT_ALIGN_CENTER, selected ? Yellow : White, &lv_font_montserrat_16);
  }
  rectangle(context, KochProgression, Blue, true);
  rectangle(context, KochApply, s.kochSelection ? Green : Disabled, true);
  text(context, {7, 207, 155, 235}, "PROGRESSION", LV_TEXT_ALIGN_CENTER);
  text(context, {164, 207, 312, 235}, s.kochSelection ? "USE SELECTED" : "SELECT A SYMBOL",
       LV_TEXT_ALIGN_CENTER);
}

void drawStatistics(lv_draw_ctx_t *context, const Session &s) {
  const auto &stats = s.copy->stats;
  const auto &total = stats.overall;
  char line[80];
  text(context, {8, 29, 312, 51}, "COPY SESSION", LV_TEXT_ALIGN_LEFT, Cyan, &lv_font_montserrat_16);
  snprintf(line, sizeof(line), "Character %u WPM   Effective %u WPM", s.settings.wpm,
           s.settings.effective ? s.settings.effective : s.settings.wpm);
  text(context, {8, 54, 312, 73}, line);
  snprintf(line, sizeof(line), "Completed %lu | Correct %lu | Reveal %lu",
           static_cast<unsigned long>(stats.completed), static_cast<unsigned long>(total.exact),
           static_cast<unsigned long>(stats.revealed));
  text(context, {8, 77, 312, 96}, line, LV_TEXT_ALIGN_LEFT, Yellow);
  snprintf(line, sizeof(line), "Accuracy %u%%   Repl %lu  Miss %lu  Extra %lu", total.accuracy(),
           static_cast<unsigned long>(total.replaced), static_cast<unsigned long>(total.omitted),
           static_cast<unsigned long>(total.added));
  text(context, {8, 101, 312, 119}, line, LV_TEXT_ALIGN_LEFT, White, &lv_font_montserrat_12);
  snprintf(line, sizeof(line), "First   %lu/%lu correct   %u%% accuracy",
           static_cast<unsigned long>(stats.first.exact), static_cast<unsigned long>(stats.first.checked),
           stats.first.accuracy());
  text(context, {8, 125, 312, 146}, line);
  snprintf(line, sizeof(line), "Repeat   %lu/%lu correct   %u%% accuracy",
           static_cast<unsigned long>(stats.repeat.exact), static_cast<unsigned long>(stats.repeat.checked),
           stats.repeat.accuracy());
  text(context, {8, 149, 312, 170}, line);
  snprintf(line, sizeof(line), "Most errors:");
  size_t used = strlen(line);
  int selected[3]{-1, -1, -1};
  for (unsigned rank = 0; rank < 3; ++rank) {
    int best = -1;
    for (unsigned i = 0; i < sizeof(stats.errors) / sizeof(*stats.errors); ++i) {
      if (int(i) == selected[0] || int(i) == selected[1] ||
          !stats.errors[i] || (best >= 0 && stats.errors[i] <= stats.errors[best])) continue;
      best = i;
    }
    if (best < 0) break;
    selected[rank] = best;
    const char symbol = TrainerReception::Symbols[best];
    if (symbol == ' ') used += snprintf(line + used, sizeof(line) - used, " SP(%u)", stats.errors[best]);
    else used += snprintf(line + used, sizeof(line) - used, " %c(%u)", symbol, stats.errors[best]);
  }
  if (selected[0] < 0) strcat(line, " -");
  text(context, {8, 173, 312, 195}, line, LV_TEXT_ALIGN_LEFT, Yellow);
}

void drawAlignment(lv_draw_ctx_t *context, const Reception &c) {
  const auto &a = c.aligned;
  char line[80];
  const auto &e = a.errors;
  const unsigned verified = a.expected - e.missing - e.wrong;
  snprintf(line, sizeof(line), "%u%%  OK %u  Repl %u  Miss %u  Extra %u",
           TrainerPractice::percentage(a.expected, e.distance()), verified, e.wrong, e.missing, e.added);
  text(context, {8, 55, 312, 72}, line, LV_TEXT_ALIGN_LEFT, e.distance() ? Error : Yellow, &lv_font_montserrat_12);
  if (c.attempt.revealed) text(context, {8, 72, 312, 88}, "Revealed - excluded from scores",
                                LV_TEXT_ALIGN_LEFT, Yellow, &lv_font_montserrat_12);
  for (unsigned row = 0; row < 2; ++row) {
    const unsigned start = 40 * c.page + 20 * row;
    if (start >= a.size) break;
    const lv_coord_t y = 88 + row * 36;
    text(context, {8, y, 49, lv_coord_t(y + 16)}, "TX", LV_TEXT_ALIGN_LEFT, Cyan);
    text(context, {8, lv_coord_t(y + 17), 49, lv_coord_t(y + 34)}, "YOU", LV_TEXT_ALIGN_LEFT, Cyan);
    for (unsigned i = start; i < a.size && i < start + 20; ++i) {
      const lv_coord_t x = 56 + 12 * (i - start);
      const uint32_t color = a.target[i] == a.copy[i] ? White : Error;
      const char target[]{a.target[i] == TrainerReception::Gap ? '-' : a.target[i], 0};
      const char answer[]{a.copy[i] == TrainerReception::Gap ? '-' : a.copy[i], 0};
      text(context, {x, y, lv_coord_t(x + 11), lv_coord_t(y + 16)}, target, LV_TEXT_ALIGN_CENTER, color);
      text(context, {x, lv_coord_t(y + 17), lv_coord_t(x + 11), lv_coord_t(y + 34)}, answer,
           LV_TEXT_ALIGN_CENTER, color);
    }
  }
}

void drawReception(lv_draw_ctx_t *context, const Session &s) {
  const auto &c = *s.copy;
  if (c.statsView) { drawStatistics(context, s); return; }
  if (c.revealView) {
    text(context, {8, 37, 312, 58}, "REVEALED - PRACTICE ONLY", LV_TEXT_ALIGN_LEFT, Yellow);
    text(context, {8, 82, 312, 150}, s.last, LV_TEXT_ALIGN_LEFT, White, &lv_font_montserrat_16);
    return;
  }
  if (c.evaluated) { drawAlignment(context, c); return; }
  char line[80];
  if (c.answering) {
    const unsigned tail = s.receivedSize > 40 ? s.receivedSize - 40 : 0;
    snprintf(line, sizeof(line), "%s%s|", tail ? "..." : "", s.received + tail);
    text(context, {8, 55, 312, 77}, line, LV_TEXT_ALIGN_LEFT, White, &lv_font_montserrat_12);
  } else {
    text(context, {8, 55, 312, 77}, phase() == Phase::Ready ? s.status : "Listen to the exercise",
         LV_TEXT_ALIGN_LEFT, Cyan);
  }
  if (c.keyboardFailed) text(context, {8, 118, 312, 157}, s.status, LV_TEXT_ALIGN_LEFT, Error);
}

void draw(Session &s, lv_draw_ctx_t *context) {
  rectangle(context, {0, 0, 319, 239}, Night);
  if (s.kochEditing) {
    drawKoch(s, context);
    s.rendered = true;
    return;
  }
  text(context, {9, 7, 311, 24}, "CW TRAINER   |   KEY INHIBITED",
       LV_TEXT_ALIGN_LEFT, 0x00ffff, &lv_font_montserrat_16);
  char line[80];
  if (s.exercise && s.copy) {
    drawReception(context, s);
  } else if (s.exercise) {
    snprintf(line, sizeof(line), "%s  %u WPM  %s", modes[s.settings.mode], s.settings.wpm,
             s.settings.manual ? "MANUAL" : "AUTO");
    text(context, {8, 28, 311, 49}, line);
    snprintf(line, sizeof(line), "Target: %s", freePractice(s) ? "FREE KEY" : s.shown[0] ? s.shown : "-");
    text(context, {8, 51, 311, 86}, line);
    if (listening()) {
      snprintf(line, sizeof(line), "Copy: %s", s.received);
      text(context, {8, 93, 311, 126}, line);
    }
    text(context, {8, 126, 311, 160}, s.status, LV_TEXT_ALIGN_LEFT, s.statusColor);
  } else if (s.more) {
    if (s.settings.effective) snprintf(line, sizeof(line), "Farnsworth %u WPM", s.settings.effective);
    else strcpy(line, "Farnsworth OFF");
    text(context, {61, 36, 258, 58}, line, LV_TEXT_ALIGN_CENTER, 0xffff00, &lv_font_montserrat_16);
    snprintf(line, sizeof(line), "Extra gap: %u ms", 100u * s.settings.gap);
    text(context, {61, 73, 258, 95}, line, LV_TEXT_ALIGN_CENTER);
    text(context, {8, 176, 311, 197}, s.status, LV_TEXT_ALIGN_LEFT, s.statusColor);
  } else {
    text(context, {61, 36, 258, 58}, modes[s.settings.mode], LV_TEXT_ALIGN_CENTER, 0xffff00, &lv_font_montserrat_16);
    text(context, {61, 73, 258, 95}, optionText(s, line, sizeof(line)), LV_TEXT_ALIGN_CENTER);
    snprintf(line, sizeof(line), "%u character WPM", s.settings.wpm);
    text(context, {61, 110, 258, 132}, line, LV_TEXT_ALIGN_CENTER);
    if (!visible(LengthOption, s)) text(context, {162, 176, 313, 197}, s.status, LV_TEXT_ALIGN_LEFT, s.statusColor);
  }
  const Phase current = phase();
  const auto display = controls(s);
  for (size_t i = 0; i < display.count; ++i) {
    const auto &control = display.items[i];
    if (!visible(control.action, s)) continue;
    const uint32_t color = !enabled(control.action, current, s) ? Disabled :
                           control.action == Stop || control.action == Close ? Red :
                           control.action == Start || control.action == Check ? Green : Blue;
    rectangle(context, control.box, color, true);
    const lv_area_t caption{control.box.x1, lv_coord_t(control.box.y1 + (control.box.y1 == 176 ? 2 : 6)),
                            control.box.x2, control.box.y2};
    text(context, caption, controlText(control, s, current, line, sizeof(line)), LV_TEXT_ALIGN_CENTER);
  }
  s.rendered = true;
}

void layerEvent(lv_event_t *event) {
  if (!ui) return;
  auto &s = *ui;
  const auto code = lv_event_get_code(event);
  if (code == LV_EVENT_DRAW_MAIN_END) {
    draw(s, lv_event_get_draw_ctx(event));
    return;
  }
  const bool repeated = code == LV_EVENT_LONG_PRESSED_REPEAT;
  if (s.closing || (code != LV_EVENT_CLICKED && !repeated)) return;
  auto *input = lv_indev_get_act();
  if (!input) return;
  lv_point_t point{};
  lv_indev_get_point(input, &point);
  if (s.kochEditing) {
    if (repeated) return;
    if (hits(KochProgression, point)) {
      s.customKoch = s.kochEditing = false;
      if (!s.kochSelection) s.kochSelection = 3;
      message(s, "Progression", 0x00ff7f);
    } else if (hits(KochApply, point) && s.kochSelection) {
      s.customKoch = true;
      s.kochEditing = false;
      message(s, "Set selected", 0x00ff7f);
    } else {
      for (unsigned i = 0; i < KochCount; ++i) {
        if (hits(kochCell(i), point)) {
          s.kochSelection ^= uint64_t{1} << i;
          redraw();
          break;
        }
      }
    }
    return;
  }
  const auto display = controls(s);
  for (size_t i = 0; i < display.count; ++i) {
    const auto &control = display.items[i];
    const auto &box = control.box;
    if (!visible(control.action, s) || !hits(box, point)) continue;
    if (!enabled(control.action, phase(), s) || (repeated && control.action > MoreGap &&
        control.action != LessEffective && control.action != MoreEffective)) return;
    switch (control.action) {
      case Start: start(s); break;
      case Pause:
        if (phase() == Phase::Ready) { s.exercise = false; message(s, "Ready"); }
        else pause(s);
        break;
      case Stop: stop(); message(s, "Stopping. Release the key."); break;
      case Close: closeScreen(s); break;
      case Check: checkOrReveal(s); break;
      case More: s.more = !s.more; redraw(); break;
      case Language: s.italian = !s.italian; redraw(); break;
      case ReceiveType: s.copyMode = !s.copyMode; redraw(); break;
      case LengthOption:
        if (s.settings.mode == Words) s.wordCount = s.wordCount % 3 + 1;
        else s.groupSize = 2 + (s.groupSize - 1) % 4;
        redraw();
        break;
      case CopyReveal:
        s.copy->revealView = !s.copy->revealView;
        if (s.copy->revealView) s.copy->attempt.revealed = true;
        redraw();
        break;
      case Statistics: s.copy->statsView = !s.copy->statsView; redraw(); break;
      case AlignmentPage:
        s.copy->page = (s.copy->page + 1) % ((s.copy->aligned.size + 39) / 40);
        redraw();
        break;
      case RetryKeyboard: s.copy->keyboardFailed = false; redraw(); break;
      case KochSet: s.kochEditing = true; redraw(); break;
      case Next: requestExercise(s, false); break;
      case Repeat: requestExercise(s, true); break;
      default: adjust(s, control.action); break;
    }
    return;
  }
}

// Assign the native button matrix per instance. USER_n maps are shared by LVGL.
const char *CwKeys[] = {
    "1","2","3","4","5","6","7","8","9","0","\n",
    "Q","W","E","R","T","Y","U","I","O","P","\n",
    "A","S","D","F","G","H","J","K","L","\n",
    "Z","X","C","V","B","N","M","\n",
    ".",",","?","/","=","@","<",">","\n",
    "SPACE","DEL","CLEAR","CHECK",""
};
constexpr unsigned SpaceKey = 44, DelKey = 45, ClearKey = 46, CheckKey = 47;

void handleAnswer(Session &s, unsigned key, const char *label) {
  auto &c = *s.copy;
  if (c.evaluated) return;
  if (key == CheckKey) {
    TrainerReception::align(s.last, s.received, c.aligned);
    c.attempt.check(c.aligned, c.stats);
    c.evaluated = true;
    c.page = 0;
  } else if (key == ClearKey) {
    s.receivedSize = 0;
  } else if (key == DelKey) {
    if (s.receivedSize) --s.receivedSize;
  } else if (s.receivedSize + 1 < sizeof(s.received)) {
    const char symbol = key == SpaceKey ? ' ' : label[0];
    if (symbol != ' ' || (s.receivedSize && s.received[s.receivedSize - 1] != ' ')) {
      s.received[s.receivedSize++] = symbol;
    }
  }
  s.received[s.receivedSize] = 0;
  redraw();
}

void keyboardEvent(lv_event_t *event) {
  if (!ui || !ui->copy) return;
  if (lv_event_get_code(event) == LV_EVENT_DRAW_PART_BEGIN) {
    auto *part = lv_event_get_draw_part_dsc(event);
    if (part && part->part == LV_PART_ITEMS && part->rect_dsc) {
      if (part->id == CheckKey) part->rect_dsc->bg_color = lv_color_hex(Green);
      if (part->id == ClearKey) part->rect_dsc->bg_color = lv_color_hex(Red);
    }
    return;
  }
  auto &s = *ui;
  if (phase() != Phase::Running || !s.copy->answering || s.copy->evaluated ||
      s.copy->statsView || s.copy->revealView) return;
  auto *target = lv_event_get_target(event);
  const unsigned key = lv_btnmatrix_get_selected_btn(target);
  const char *label = lv_btnmatrix_get_btn_text(target, key);
  if (label && key <= CheckKey) handleAnswer(s, key, label);
}

void updateKeyboard(Session &s) {
  const auto *c = s.copy;
  const bool needed = c && !s.closing && phase() == Phase::Running && c->answering &&
                      !c->evaluated && !c->statsView && !c->revealView && !c->keyboardFailed;
  if (!needed) {
    if (keyboard) { lv_obj_del(keyboard); keyboard = nullptr; }
    return;
  }
  if (keyboard) return;
  lv_mem_monitor_t pool{};
  lv_mem_monitor(&pool);
  // Reserve space for the stock constructor, map arrays, event/style data and drawing.
  if (pool.free_size >= 6144 && pool.free_biggest_size >= 3072) {
    keyboard = lv_obj_class_create_obj(&lv_keyboard_class, layer);
    if (keyboard) {
      lv_obj_class_init_obj(keyboard);
      lv_obj_remove_event_cb(keyboard, lv_keyboard_def_event_cb);
      lv_obj_set_size(keyboard, 320, 130);
      lv_obj_align(keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
      lv_keyboard_set_popovers(keyboard, false);
      lv_btnmatrix_set_map(keyboard, CwKeys);
      lv_btnmatrix_set_btn_ctrl_all(keyboard, LV_BTNMATRIX_CTRL_CLICK_TRIG | LV_BTNMATRIX_CTRL_NO_REPEAT);
      lv_btnmatrix_set_btn_width(keyboard, SpaceKey, 4);
      lv_btnmatrix_set_btn_width(keyboard, CheckKey, 2);
      lv_obj_set_style_bg_color(keyboard, lv_color_hex(Night), LV_PART_MAIN);
      lv_obj_set_style_border_width(keyboard, 0, LV_PART_MAIN);
      lv_obj_set_style_pad_all(keyboard, 3, LV_PART_MAIN);
      lv_obj_set_style_pad_row(keyboard, 2, LV_PART_MAIN);
      lv_obj_set_style_pad_column(keyboard, 2, LV_PART_MAIN);
      lv_obj_set_style_bg_color(keyboard, lv_color_hex(Blue), LV_PART_ITEMS);
      lv_obj_set_style_bg_color(keyboard, lv_color_hex(Border), LV_PART_ITEMS | LV_STATE_PRESSED);
      lv_obj_set_style_text_color(keyboard, lv_color_hex(White), LV_PART_ITEMS);
      lv_obj_set_style_text_font(keyboard, &lv_font_montserrat_12, LV_PART_ITEMS);
      lv_obj_set_style_border_color(keyboard, lv_color_hex(Border), LV_PART_ITEMS);
      lv_obj_set_style_border_width(keyboard, 1, LV_PART_ITEMS);
      lv_obj_set_style_radius(keyboard, 4, LV_PART_ITEMS);
      lv_obj_add_event_cb(keyboard, keyboardEvent, LV_EVENT_VALUE_CHANGED, nullptr);
      lv_obj_add_event_cb(keyboard, keyboardEvent, LV_EVENT_DRAW_PART_BEGIN, nullptr);
      resources("COPY KEYBOARD");
      return;
    }
  }
  s.copy->keyboardFailed = true;
  message(s, "Keyboard memory low - retry", Error);
  resources("COPY KEYBOARD LOW", pool);
}

void open(lv_event_t *event) {
  if (ui) return;
  auto *caption = lv_obj_get_child(lv_event_get_target(event), 0);
  lv_mem_monitor_t pool{};
  lv_mem_monitor(&pool);
  resources("BEFORE", pool);
  if (!layer || pool.free_biggest_size < DrawReserve) {
    lv_label_set_text_static(caption, "LOW MEMORY");
    return;
  }
  if (lv_obj_get_child_cnt(layer) || lv_obj_has_flag(layer, LV_OBJ_FLAG_CLICKABLE)) return;
  auto *s = new (std::nothrow) Session;
  if (!s || !acquireKey()) {
    delete s;
    lv_label_set_text_static(caption, "RETRY TRAINER");
    return;
  }
  lv_label_set_text_static(caption, "TRAINER");
  ui = s;
  settingsNvs(*s, false);
  if (s->settings.file >= textCount()) s->settings.file = 0;
  lv_obj_add_flag(layer, LV_OBJ_FLAG_CLICKABLE);
  redraw();
  resources("OPEN");
}

}

Phase phase() { return state.load(); }
bool active() { return phase() != Phase::Off; }
void activate() { state.store(Phase::Ready); }
void closed() { state.store(Phase::Off); }
void stopped() { state.store(Phase::Ready); }
void stop() {
  Phase expected = phase();
  while (expected == Phase::Running || expected == Phase::Paused) {
    if (state.compare_exchange_weak(expected, Phase::Stopping)) return;
  }
}
void serialDrained() { if (phase() == Phase::Closing) drained.store(true); }
bool serialIsDrained() { return drained.load(); }
bool listening() { return inputMode.load() != 0; }
bool captureEnabled() { return listening(); }
bool resetInput() { return restartInput.exchange(false); }
unsigned characterGapMs() {
  return TrainerPractice::characterGap(ditMs(), static_cast<TrainerPractice::Tolerance>(tolerance.load()));
}
unsigned wordGapMs() {
  return TrainerPractice::wordGap(ditMs(), static_cast<TrainerPractice::Tolerance>(tolerance.load()));
}
unsigned playbackGapMs(bool word) {
  const unsigned effective = effectiveSpeed.load();
  if (!effective) return (word ? 7 : 3) * ditMs();
  const auto gaps = MorseSpacing::farnsworth(effective, 1.0f, speed.load());
  return unsigned(word ? gaps.word : gaps.character);
}
TrainerPractice::Mark classifyStraight(unsigned ms) {
  return TrainerPractice::classify(ms, ditMs(), static_cast<TrainerPractice::Tolerance>(tolerance.load()));
}
bool straight() { return inputMode.load() == 2; }
unsigned ditMs() { return 1200 / speed.load(); }
char queued() { return char(tx.load()); }
void consumed() { tx.store(0); }
void decoded(char c) {
  unsigned pending = rx.load();
  unsigned shift = 0;
  while (shift < 32 && ((pending >> shift) & 255)) shift += 8;
  if (shift < 32) rx.compare_exchange_strong(pending, pending | (unsigned(uint8_t(c)) << shift));
}
void straightTiming(unsigned mark, unsigned gap, bool dash) {
  timing.store((min(mark, 32767u) << 16) | (unsigned(dash) << 31) | min(gap, 65535u));
}

void addButton(lv_obj_t *parent) {
  auto *entry = lv_btn_create(parent);
  lv_obj_set_pos(entry, 107, 179);
  lv_obj_set_size(entry, 100, 29);
  lv_obj_set_style_bg_color(entry, lv_color_hex(0x20364A), 0);
  lv_obj_set_style_border_width(entry, 1, 0);
  lv_obj_set_style_border_color(entry, lv_color_hex(0x6C879D), 0);
  auto *caption = lv_label_create(entry);
  lv_label_set_text_static(caption, "TRAINER");
  lv_obj_set_style_text_color(caption, lv_color_hex(0xF5FAFF), 0);
  lv_obj_set_style_text_font(caption, &lv_font_montserrat_12, 0);
  lv_obj_center(caption);
  lv_obj_add_event_cb(entry, open, LV_EVENT_CLICKED, nullptr);

  // Install once, on the layer LVGL already owns. Opening creates no widgets.
  lv_mem_monitor_t pool{};
  lv_mem_monitor(&pool);
  if (pool.free_biggest_size >= DrawReserve) {
    auto *top = lv_layer_top();
    if (lv_obj_add_event_cb(top, layerEvent, LV_EVENT_ALL, nullptr)) layer = top;
  }
}

void poll() {
  static bool bootLogged = false;
  if (!bootLogged) {
    bootLogged = true;
    resources("BOOT");
  }
  if (!ui) return;
  auto &s = *ui;
  if (s.rendered && !s.loggedDraw) {
    s.loggedDraw = true;
    resources("DRAWN");
  }
  const Phase current = phase();
  updateKeyboard(s);
  if (current == Phase::Off) {
    if (s.fd >= 0) closeText(s.fd);
    lv_obj_clear_flag(layer, LV_OBJ_FLAG_CLICKABLE);
    ui = nullptr;
    delete s.copy;
    delete &s;
    redraw();
    resources("CLOSED");
    return;
  }
  if (current == Phase::Ready) {
    if (s.fd >= 0) { closeText(s.fd); s.fd = -1; }
    if (s.closing) {
      drained.store(false);
      state.store(Phase::Closing);
    } else if (s.startedRun) {
      s.startedRun = s.presented = false;
      if (!s.copy && s.settings.reveal == After) s.revealed = true;
      setSolution(s);
      message(s, s.finish ? s.finish : "Stopped");
    }
    return;
  }
  if (current != Phase::Running) return;

  const uint32_t now = millis();
  const unsigned minutes = Minutes[s.settings.duration];
  const bool expired = minutes && now - s.started >= minutes * 60000ul;
  if (expired && (!s.copy || !s.presented || s.request == 1)) {
    s.finish = "Time complete";
    stop();
    return;
  }

  if (s.request && !tx.load()) {
    s.waiting = s.extraPending = false;
    s.next = now;
    if (s.copy) {
      auto &c = *s.copy;
      if (s.request == 2) c.attempt.repeated = true;
      else c.attempt = {};
      c.answering = c.evaluated = c.keyboardFailed = false;
      c.page = 0;
    }
    clearCopy(s);
    s.presented = s.request == 2;
    s.played = s.revealed = false;
    if (s.presented) {
      strcpy(s.group, s.last);
      s.pos = 0;
      setSolution(s);
    }
    s.request = 0;
    message(s, listening() ? "Copy the target" : "Running", 0x00ff7f);
  }

  if (s.copy && s.played) {
    if (!tx.load() && !s.copy->answering) {
      s.copy->answering = true;
      redraw();
    }
    return;
  }
  if (s.waiting) return;
  if (s.extraPending) {
    if (tx.load()) return;
    s.extraPending = false;
    // The Morse engine completed the standard/Farnsworth word gap. Add only the configured extra.
    s.next = now + 100u * s.settings.gap;
  }
  if (!s.presented) {
    if (tx.load() || int32_t(now - s.next) < 0) return;
    if (!nextGroup(s)) {
      if (s.finish) stop();
      return;
    }
    s.presented = true;
    s.pos = 0;
    s.played = s.revealed = false;
    if (listening() && !freePractice(s)) {
      strcpy(s.last, s.group);
      message(s, "Copy the target", 0x00ff7f);
    }
    setSolution(s);
  }
  if (captureEnabled()) {
    unsigned symbols = rx.exchange(0);
    if (s.checked) {
      if (!s.settings.manual && int32_t(now - s.next) >= 0) s.request = 1;
      return;
    }
    if (!symbols) {
      if (!s.settings.manual && !freePractice(s) && s.lastInput &&
          s.receivedSize >= strlen(s.group) && now - s.lastInput >= 1000) checkCopy(s);
      return;
    }
    while (symbols) {
      const char c = char(symbols & 255);
      symbols >>= 8;
      if (c == ' ' && (!s.receivedSize || s.received[s.receivedSize - 1] == ' ')) continue;
      if (s.receivedSize == sizeof(s.received) - 1) {
        if (!freePractice(s)) break;
        memmove(s.received, s.received + 1, --s.receivedSize);
      }
      s.received[s.receivedSize++] = c;
    }
    s.received[s.receivedSize] = 0;
    s.lastInput = now;
    if (straight()) {
      const unsigned value = timing.load();
      s.statusColor = 0xffd24d;
      snprintf(s.status, sizeof(s.status), "%s %u ms | Gap %u ms",
               value >> 31 ? "Dash" : "Dot", (value >> 16) & 32767, value & 65535);
    }
    redraw();
    return;
  }
  if (tx.load() || int32_t(now - s.next) < 0) return;
  const char c = s.group[s.pos];
  if (c) {
    tx.store(static_cast<unsigned char>(c));
    ++s.pos;
    if (c == ' ') s.extraPending = true;
    return;
  }
  strcpy(s.last, s.group);
  s.played = true;
  tx.store(' ');
  if (s.copy) return;
  setSolution(s);
  s.presented = false;
  s.waiting = s.settings.manual;
  s.extraPending = true;
  if (s.waiting) message(s, "REPEAT or NEXT");
}
}
