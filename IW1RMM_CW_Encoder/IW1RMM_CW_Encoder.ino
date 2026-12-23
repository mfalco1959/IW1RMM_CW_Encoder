/*
 * IW1RMM CW Morse Encoder - LVGL Edition
 * Version: v7.8.0 — WEB CONTROL e QSO logger
 * Hardware: ESP32 CYD (ESP32-2432S028R)
 * Display: ILI9341 320x240 with XPT2046 Touch
 *
 * Modified by IW1RMM (Mauri) - September 2026
 * Based on VK2IDL "Ian" original work
 */

#include <lvgl.h>
#include <TFT_eSPI.h>
#include <SPI.h>
#include <SD.h>
#include <XPT2046_Touchscreen.h>
#include <Preferences.h>
#include "DacESP32.h"
#include <NimBLEDevice.h>
#include <CwNimBLETrace.h>
#include <clk_ctrl_os.h>
#include <esp_heap_caps.h>
#include <esp_bt.h>
#include <esp32-hal-bt.h>

static_assert(CONFIG_BT_NIMBLE_MAX_CONNECTIONS == 1, "Use the documented NimBLE build flags");
static_assert(!MYNEWT_VAL(BLE_ROLE_CENTRAL) && !MYNEWT_VAL(BLE_ROLE_OBSERVER),
              "CW Encoder requires only the BLE peripheral and broadcaster roles");
#include "esp_bt.h"
#include "nvs_flash.h"
#include <Wire.h>
#include <atomic>
#include "WifiSta.h"
#include "TcpK3ng.h"
#include "WebControl.h"
#include "WebManage.h"
#include "QsoLocal.h"
#include "Trainer.h"
#include "MorseSpacing.h"
#include "Storage760.h"
#include "ClockSettings.h"
#include "ClockTime.h"
#include <fcntl.h>
#include <unistd.h>
#include "RadioMode.h"
#include "TouchCalibration.h"
#include <esp_attr.h>
#include <esp_system.h>

#ifndef WIFI_PREP_DIAGNOSTICS
#define WIFI_PREP_DIAGNOSTICS 0
#endif

#if WIFI_PREP_DIAGNOSTICS
#include <esp_heap_caps.h>
#include <esp_system.h>

static std::atomic<uint32_t> diagDisplayDrops{0};
static std::atomic<uint32_t> diagBleDrops{0};
static std::atomic<uint32_t> diagAllocFailures{0};
static std::atomic<uint32_t> diagBleStack{0};

static void onAllocationFailure(size_t, uint32_t, const char *) {
  if (!xPortInIsrContext()) diagAllocFailures.fetch_add(1, std::memory_order_relaxed);
}
#endif
//RTC
#define DS3231_I2C_ADDRESS 0x68
bool rtcHardwareFound = false;
static std::atomic<bool> rtcValid{false};
static SemaphoreHandle_t rtcMutex = nullptr;
const char *clockRtcStatus() { return !rtcHardwareFound ? "Absent" : rtcValid.load() ? "OK" : "Invalid"; }


// =================================================================


// BLE UUIDs per UART service (standard Nordic UART)
#define BLE_SERVICE_UUID "6E400001-B5A3-F393-E0A9-E50E24DCCA9E"
#define BLE_CHARACTERISTIC_UUID_RX "6E400002-B5A3-F393-E0A9-E50E24DCCA9E"  // RX dal client
#define BLE_CHARACTERISTIC_UUID_TX "6E400003-B5A3-F393-E0A9-E50E24DCCA9E"  // TX al client

// ============================================================================
// HARDWARE OBJECTS
// ============================================================================
DacESP32 dac1(GPIO_NUM_26);

// ============================================================================
// PIN DEFINITIONS
// ============================================================================
#define TFT_MOSI 13
#define TFT_SCLK 14
#define TFT_CS 15
#define TFT_DC 2
#define TFT_RST -1
#define TFT_BL 21

#define XPT2046_IRQ 36
#define XPT2046_MOSI 32
#define XPT2046_MISO 39
#define XPT2046_CLK 25
#define XPT2046_CS 33
#define AUDIO_OUT 26
#define PADDLE_DAH 22
#define PADDLE_DIT 35
#define MORSE_OUT 27

// SD Card - pin nativi CYD (dedicati, fisicamente cablati alla SD sul PCB)
// I pin della SD NON sono condivisi con TFT (13/14/15) o RGB LED.
// La SD usa il bus SPI VSPI (stesso del touch), ma con CS separato (5 vs 33).
#define SD_CS 5     // Chip Select SD (unico per la SD card)
#define SD_MOSI 23  // Master Out Slave In
#define SD_MISO 19  // Master In Slave Out
#define SD_SCK 18   // Serial Clock

// ============================================================================
// EEPROM (Preferences) KEYS
// ============================================================================
#define PREF_RATIO "ratio"
#define PREF_WEIGHT "weight"
#define PREF_PAD_REV "padrev"
#define PREF_BEACON_INT "bcnint"
#define PREF_WPM "wpm"
#define PREF_VOL "vol"
#define PREF_PROTO "winkey"  // true = modalita' Winkey, false = K3NG (default)
#define PREF_FREQ "freq"
// Prefisso chiavi NVS per memorie K3NG A-Z
// La chiave sarà "mem_A", "mem_B", ... "mem_Z"
#define PREF_MEM_PREFIX "mem_"

// ============================================================================
// CONSTANTS
// ============================================================================
const int screenWidth = 320;
const int screenHeight = 240;
const String VERSION = "v7.8.0";
const String TITLE = "IW1RMM CW ENCODER";
RTC_NOINIT_ATTR static uint32_t radioBootValue;
RTC_NOINIT_ATTR static uint32_t radioBootInverse;
RTC_NOINIT_ATTR static time_t radioBootEpoch;
static RadioBoot nextRadio = RadioBoot::Off;
static bool restartRadioRequested = false;
static std::atomic<bool> morseBufferBusy{false};
static std::atomic<bool> cwOutputActive{false};
static std::atomic<bool> touchCalRequested{false};
static std::atomic<bool> touchCalActive{false};
static std::atomic<bool> touchCalCancelled{false};
const int MIN_WPM = 5;
const int MAX_WPM = 100;
const int MIN_FREQ = 300;
const int MAX_FREQ = 1200;
unsigned long lastClockUpdate = 0;
#define toneVol1 DAC_CW_SCALE_1
#define toneVol2 DAC_CW_SCALE_2
#define toneVol3 DAC_CW_SCALE_4
#define toneVol4 DAC_CW_SCALE_8

// ============================================================================
// DISPLAY QUEUE messaggi da morseTask lvglTask
// ============================================================================
typedef enum {
  DISP_TX_LED = 0,   // payload: u8 (0=off, 1=on)
  DISP_TX_BAR,       // payload: char (append to blue bar)
  DISP_CLEAR,        // clear all display areas
  DISP_WPM,          // payload: i32 (new wpm value)
  DISP_VOL,          // payload: i32 (new vol level)
  DISP_FREQ,         // payload: i32 (new freq value)
  DISP_IAMBIC_MODE,  // payload: i32 (KeyerMode enum)
  DISP_KEYER_LABEL,  // payload: i32 (0=KEYER/yellow, 1=BUFFER/green)
  DISP_TUNE,         // payload: u8 (0=off, 1=on)
  DISP_BEACON,       // payload: u8 (0=off, 1=on)
  DISP_FARNSWORTH,   // Aggiorna il pulsante dallo stato corrente
  DISP_QRSS,         // Aggiorna il pulsante dallo stato corrente
} DisplayMsgType;

typedef struct {
  DisplayMsgType type;
  union {
    int32_t i32;
    uint8_t u8;
    char ch;
  } payload;
} DisplayMsg;

static QueueHandle_t displayQueue = NULL;
static bool appReady = false;
static constexpr uint32_t REFRESH_QRSS = 1u;
static constexpr uint32_t REFRESH_FARNSWORTH = 2u;
static std::atomic<uint32_t> displayRefreshPending{0};

static inline void enqueueDisplay(const DisplayMsg &message);

static inline void enqueueDisplay(const DisplayMsg &message) {
  if (xQueueSend(displayQueue, &message, 0) == pdPASS) return;

  // Conserva l'aggiornamento dei due pulsanti anche a coda piena.
  if (message.type == DISP_QRSS) displayRefreshPending.fetch_or(REFRESH_QRSS);
  if (message.type == DISP_FARNSWORTH) displayRefreshPending.fetch_or(REFRESH_FARNSWORTH);
#if WIFI_PREP_DIAGNOSTICS
  diagDisplayDrops.fetch_add(1, std::memory_order_relaxed);
#endif
}

// Helper: post dal morseTask senza bloccare
inline void postDisplay(DisplayMsgType t, int32_t val = 0) {
  if (t == DISP_TX_LED) cwOutputActive.store(val != 0, std::memory_order_relaxed);
  DisplayMsg m;
  m.type = t;
  m.payload.i32 = val;
  enqueueDisplay(m);
}
inline void postDisplayChar(char c) {
  // Espandi prosign e caratteri speciali in etichette leggibili <XX>
  const char *prosign = nullptr;
  switch ((unsigned char)c) {
    case '+': prosign = "<AR>"; break;  // .-.-. AR end of message
    case '=': prosign = "<BT>"; break;  // -...- BT paragraph/separator
    case '~': prosign = "<SK>"; break;  // ...-.- SK end of work
    case '^': prosign = "<SN>"; break;  // ...-. SN understood
    case '&': prosign = "<AS>"; break;  // .-... AS wait
    case '(': prosign = "<KN>"; break;  // -.--.  KN over to you only
    default: break;
  }
  if (prosign) {
    // Manda ogni carattere dell'etichetta sulla queue
    for (const char *p = prosign; *p; p++) {
      DisplayMsg m;
      m.type = DISP_TX_BAR;
      m.payload.ch = *p;
      enqueueDisplay(m);
    }
  } else {
    DisplayMsg m;
    m.type = DISP_TX_BAR;
    m.payload.ch = c;
    enqueueDisplay(m);
  }
}

// ============================================================================
// MUTEX per variabili condivise
// ============================================================================
static SemaphoreHandle_t xMutex = NULL;
static SemaphoreHandle_t sdMutex = NULL;
static std::atomic<bool> adminSdBusy{false};
static std::atomic<bool> macroSaveBusy{false};
static std::atomic<unsigned> callInput{0};
static std::atomic<unsigned> callMode{0};  // 0 CW, 1 CALL, 2 attesa rilascio del paddle
static portMUX_TYPE rfLock = portMUX_INITIALIZER_UNLOCKED;
static std::atomic<bool> txEnabled{true};
static bool trainerSerialBusy = false;  // protetto da rfLock

// Un'operazione SD completa resta serializzata anche in caso di return anticipato.
class SdLock {
 public:
  explicit SdLock(bool wait = true) : held(sdMutex && xSemaphoreTake(sdMutex, (!wait || adminSdBusy) ? 0 : portMAX_DELAY) == pdTRUE) {}
  ~SdLock() { if (held) xSemaphoreGive(sdMutex); }
  explicit operator bool() const { return held; }

  SdLock(const SdLock &) = delete;
  SdLock &operator=(const SdLock &) = delete;

 private:
  bool held;
};

static void setRfHigh() {
  portENTER_CRITICAL(&rfLock);
  if (txEnabled.load(std::memory_order_relaxed) && !callMode.load(std::memory_order_relaxed) && !Trainer::active()) digitalWrite(MORSE_OUT, HIGH);
  portEXIT_CRITICAL(&rfLock);
}

static bool toggleTxEnabled() {
  portENTER_CRITICAL(&rfLock);
  const bool enabled = !txEnabled.load(std::memory_order_relaxed);
  txEnabled.store(enabled, std::memory_order_relaxed);
  if (!enabled) digitalWrite(MORSE_OUT, LOW);
  portEXIT_CRITICAL(&rfLock);
  return enabled;
}

#define LOCK() xSemaphoreTake(xMutex, portMAX_DELAY)
#define UNLOCK() xSemaphoreGive(xMutex)

// ============================================================================
// GLOBAL VARIABLES
// ============================================================================
TFT_eSPI tft = TFT_eSPI();
SPIClass touchSPI(HSPI);
XPT2046_Touchscreen touchscreen(XPT2046_CS, XPT2046_IRQ);
Preferences preferences;

int touch_x_min, touch_x_max, touch_y_min, touch_y_max;

static lv_disp_draw_buf_t draw_buf;
constexpr size_t tftDrawPixels = screenWidth * 10;

// Morse parameters (accesso con LOCK se scritti da UI task)
int wpm = 20;
int audioTone = 600;
int volumeLevel = 2;
dac_cosine_atten_t toneVol = toneVol2;
bool isMuted = false;
static std::atomic<bool> winkeyMode{false};  // Serial binaria in modalita WinKey

// ============================================================================
// SERIAL GATE: le stampe di debug/console passano da "dbg" invece che da Serial.
// In modalita' WINKEY la seriale trasporta SOLO byte di protocollo binario: qualsiasi
// testo di debug ("WPM: 20", "<AR>", ecc.) verrebbe interpretato dall'host come echo di
// caratteri trasmessi e farebbe perdere il sincronismo. In modalita' K3NG e' trasparente.
// ============================================================================
class SerialGate : public Print {
public:
  using Print::write;
  size_t write(uint8_t c) override {
    return winkeyMode ? 1 : Serial.write(c);
  }
  size_t write(const uint8_t *b, size_t n) override {
    return winkeyMode ? n : Serial.write(b, n);
  }
};
static SerialGate dbg;
static std::atomic<bool> volumeDirty{false};
static int savedVolume = 2;

static void applyVolume(int level) {
  static constexpr dac_cosine_atten_t attenuation[] = {toneVol1, toneVol1, toneVol2, toneVol3, toneVol4};
  volumeLevel = constrain(level, 0, 4);
  isMuted = volumeLevel == 0;
  toneVol = attenuation[volumeLevel];
}

static void changeVolume(int level) {
  if (level != volumeLevel) {
    applyVolume(level);
    volumeDirty = true;
  }
}

// Un solo writer NVS dal loop, senza tenere il mutex CW durante il commit.
static void persistVolume() {
  if (!volumeDirty.exchange(false)) return;
  LOCK();
  const int level = volumeLevel;
  UNLOCK();
  if (level == savedVolume) return;
  Preferences nvs;
  if (nvs.begin("cyd-morse", false) && nvs.putInt(PREF_VOL, level) == sizeof(int32_t)) {
    savedVolume = level;
  } else {
    if (!winkeyMode) dbg.println("VOL: NVS save failed");
  }
}

float dahRatio = 3.0f;
float spacing_Weight = 1.0f;
bool paddleReversed = false;
int beaconIntervalSec = 60;
int contestCounter = 1;

float ditLength = 60.0f;
float dahLength = 180.0f;
float charSpace = 180.0f;
float elemSpace = 60.0f;
float wordSpace_ = 420.0f;

// Farnsworth Timing
bool farnsworthEnabled = false;  // On/Off
int farnsworthWPM = 12;          // Effective WPM (spacing più lento)
int tempFarnsworthWPM = 12;      // ← AGGIUNGI QUESTA RIGA (valore temporaneo nel popup)

// HSCW popup slider
int tempHscwWPM = 60;              // Valore temporaneo slider
lv_obj_t *popupHscwSlider = NULL;  // Slider LVGL
lv_obj_t *popupHscwLabel = NULL;   // Label valore
// OROLOGIO
lv_obj_t *ui_LabelClock = NULL;  // Aggiungi questa riga in alto

// Paddle state (solo morseTask scrive/legge)
volatile int LEFTpaddleState = HIGH;
volatile int RIGHTpaddleState = HIGH;
int ditPaddleFlag = 0;
int dahPaddleFlag = 0;
bool dahOnFlag = false;
bool ditOnFlag = false;
bool dahToneFlag = false;
bool ditToneFlag = false;
bool manual_ON = false;
unsigned long paddleStartTime = 0;
unsigned long paddleEndTime = 0;
unsigned long paddleCountTime = 0;

// Paddle decoder identico al vecchio sketch VK2IDL
// morseNum accumula i bit (dit=1, dah=0) per decodifica
static int morseNum = 1;                 // accumulatore albero binario
static bool paddleChar = false;          // carattere pronto per decodifica
static bool paddleSpace = false;         // flag word space
static unsigned long paddleOutTime = 0;  // fine ultimo elemento
static unsigned long paddleInTime = 0;   // tempo corrente

// Tabella mySet[] estesa ITU-R M.1677 + prosign
// Accesso: morseNum parte da 1, dit = morseNum<<1, dah = (morseNum<<1)+1
// Prosign visibili: SK=~ (..-.-)  SN=^ (...-.)  KN/paren=( (-.--.)
static const char mySet[] = {
  0,     //   0  unused
  ' ',   //   1  root / word space
  'E',   //   2  .
  'T',   //   3  -
  'I',   //   4  ..
  'A',   //   5  .-
  'N',   //   6  -.
  'M',   //   7  --
  'S',   //   8  ...
  'U',   //   9  ..-
  'R',   //  10  .-.
  'W',   //  11  .--
  'D',   //  12  -..
  'K',   //  13  -.-
  'G',   //  14  --.
  'O',   //  15  ---
  'H',   //  16  ....
  'V',   //  17  ...-
  'F',   //  18  ..-.
  0,     //  19  ..--
  'L',   //  20  .-..
  0,     //  21  .-.- (prefisso AR)
  'P',   //  22  .--.
  'J',   //  23  .---
  'B',   //  24  -...
  'X',   //  25  -..-
  'C',   //  26  -.-.
  'Y',   //  27  -.--
  'Z',   //  28  --..
  'Q',   //  29  --.-
  0,     //  30  ---.
  0,     //  31  ----
  '5',   //  32  .....
  '4',   //  33  ....-
  '^',   //  34  ...-. SN understood
  '3',   //  35  ...--
  0,     //  36
  0,     //  37
  0,     //  38
  '2',   //  39  ..---
  '&',   //  40  .-... AS/wait
  0,     //  41
  '+',   //  42  .-.-. AR  (era erroneamente a 43)
  0,     //  43  .-.-- non assegnato
  0,     //  44
  0,     //  45
  0,     //  46
  '1',   //  47  .----
  '6',   //  48  -....
  '=',   //  49  -...- BT
  '/',   //  50  -..-.  slash
  0,     //  51
  0,     //  52
  0,     //  53
  '(',   //  54  -.--.  KN / open paren
  0,     //  55
  '7',   //  56  --...
  0,     //  57
  0,     //  58
  0,     //  59
  '8',   //  60  ---.
  0,     //  61
  '9',   //  62  ----.
  '0',   //  63  -----
  0,     //  64
  0,     //  65
  0,     //  66
  0,     //  67
  0,     //  68
  '~',   //  69  ...-.- SK end of work
  0,     //  70
  0,     //  71
  0,     //  72
  0,     //  73
  0,     //  74
  0,     //  75
  '?',   //  76  ..--.. question mark
  0,     //  77
  0,     //  78
  0,     //  79
  0,     //  80
  0,     //  81
  0,     //  82
  0,     //  83
  0,     //  84
  '.',   //  85  .-.-.- period
  0,     //  86
  0,     //  87
  0,     //  88
  0,     //  89
  '@',   //  90  .--.-. at sign
  0,     //  91
  0,     //  92
  0,     //  93
  '\'',  //  94  .----. apostrophe
  0,     //  95
  0,     //  96
  '-',   //  97  -....- hyphen
  0,     //  98
  0,     //  99
  0,     // 100
  0,     // 101
  0,     // 102
  0,     // 103
  0,     // 104
  0,     // 105
  ';',   // 106  -.-.-. semicolon
  '!',   // 107  -.-.-- exclamation
  0,     // 108
  ')',   // 109  -.--.- close paren
  0,     // 110
  0,     // 111
  0,     // 112
  0,     // 113
  0,     // 114
  ',',   // 115  --..-- comma
  0,     // 116
  0,     // 117
  0,     // 118
  0,     // 119
  ':',   // 120  ---... colon
};
static const int mySetSize = sizeof(mySet);

// Stato morse (condivisi - usa LOCK)
String buffer = "";
static constexpr size_t TCP_MORSE_LIMIT = 1024;
static String tcpMorse;
static uint32_t tcpMorseOwner = 0;  // protetto da xMutex
static std::atomic<uint32_t> tcpTuneOwner{0};
static std::atomic<uint32_t> tcpEchoOwner{0};
static std::atomic<uint32_t> tcpCancelSequence{0};
// Usati solo da morseTask, durante l'emissione di un carattere TCP.
static uint32_t morseTcpSession = 0;
static uint32_t morseTcpSequence = 0;
static bool morseTcpInterrupted = false;
bool isTuneMode = false;
bool isTxActive = false;
bool stopRequested = false;

bool sdBusReady = false;   // bus pronto
bool sdAvailable = false;  // SD inizializzata correttamente

// Testo caricato
String sdText = "";      // testo completo del file
String sdFileName = "";  // nome file corrente
int sdCharIndex = 0;     // indice prossimo carattere da inviare

// Stato player
enum SdState { SD_IDLE,
               SD_PLAYING,
               SD_PAUSED };
volatile SdState sdState = SD_IDLE;

// File list
static const int SD_MAX_FILES = 20;
String sdFileList[SD_MAX_FILES];
int sdFileCount = 0;

// UI refs (tab SD)
lv_obj_t *lblSdFile = NULL;                                // nome file + lunghezza
lv_obj_t *lblSdInfo = NULL;                                // freq + vol
lv_obj_t *lblSdText = NULL;                                // preview testo (riga 1)
lv_obj_t *lblSdRow[5] = { NULL, NULL, NULL, NULL, NULL };  // 5 righe testo SD
lv_obj_t *lblSdWpm = NULL;                                 // valore WPM
lv_obj_t *btnSdPlay = NULL;
lv_obj_t *btnSdPause = NULL;
lv_obj_t *btnSdStop = NULL;
lv_obj_t *sdPopup = NULL;  // popup lista file
bool beaconActive = false;
unsigned long beaconInterval = 60000UL;
unsigned long lastBeaconTime = 0;

// Keyer mode
enum KeyerMode { IAMBIC_A,
                 IAMBIC_B,
                 MANUAL,
                 AUTO_MODE };
KeyerMode currentMode = IAMBIC_B;
bool isBufferMode = false;

enum QrssMode {
  QRSS_OFF = 0,
  QRSS_3 = 3,    // 3 secondi per dit
  QRSS_6 = 6,    // 6 secondi per dit
  QRSS_10 = 10,  // 10 secondi per dit
  QRSS_30 = 30   // 30 secondi per dit
};
// QRSS (Slow Speed CW)
std::atomic<QrssMode> qrssMode{QRSS_OFF};  // Modalità QRSS corrente
float qrssDitMs = 1000.0f;     // Durata dit in ms (calcolato da qrssMode)

// BLE (Bluetooth Low Energy)
std::atomic<bool> bleEnabled{false};
std::atomic<bool> bleClientConnected{false};
std::atomic<bool> bleUiUpdatePending{false};
static std::atomic<bool> bleReadvertise{false};
static NimBLECharacteristic *bleTxCharacteristic = nullptr;
static std::atomic<uint16_t> bleNotifyPeer{BLE_HS_CONN_HANDLE_NONE};
// Un solo produttore GATT e un solo consumatore (serialTask).
// L'ultimo slot resta disponibile per il marcatore di annullamento della riga.
static constexpr size_t BLE_RX_CAPACITY = 1024;
static constexpr uint8_t BLE_RX_ABORT = 0;
static constexpr size_t BLE_LINE_MAX = 1024;
static QueueHandle_t bleRxQueue = NULL;
static char *bleRxLine = nullptr;

static bool isBleLineEnd(uint8_t c) {
  return c == '\n' || c == '\r';
}

static void recordBleDrop() {
#if WIFI_PREP_DIAGNOSTICS
  diagBleDrops.fetch_add(1, std::memory_order_relaxed);
#endif
}

// Messaggi predefiniti
String cqMessage = "CQ CQ DE IW1RMM IW1RMM K";
String nameMessage = "NAME MAURI MAURI K";
String antRigMessage = "RIG IC7300 ANT DIPOLE K";
String qthMessage = "QTH MILAN MILAN K";
String rstMessage = "UR 599 599 K";
String testMessage = "TEST DE IW1RMM K";
String macroMessage;
bool macroCustomized = false;
std::atomic<bool> sdTxtListDirty{false};
// K3NG memories A-ZwinkeyModecheckSerialWinkey()
#define NUM_MEM 26
String k3ngMem[NUM_MEM];  // k3ngMem[0]=A ... k3ngMem[25]=Z

// ============================================================================
// WINKEY WK3 PROTOCOL - variabili globali
// ============================================================================

volatile bool winkeyHostOpen = false;  // Winkey handshake completato
uint8_t winkeyVersion = 0x23;        // Version byte WK2 (0x23 = rev 2.3)
uint8_t winkeyModeReg = 0x00;        // Mode register (Iambic B = 0x00 per spec WK3)
uint8_t winkeyStatusByte = 0xC0;     // Status byte corrente (0xC0=idle, tag MSB=110)
bool winkeyTune = false;             // Tune mode attivo via Winkey
unsigned long winkeyLastStatus = 0;  // Timestamp ultimo status inviato
// Winkey PTT / timing parameters
uint8_t wkPttLead = 0;         // 0x04 p1: PTT lead time (x10ms)
uint8_t wkPttTailTime = 0;     // 0x04 p2: PTT tail time (x10ms)
uint8_t wkFirstExtension = 0;  // 0x10 First extension (ms)
uint8_t wkKeyComp = 0;         // 0x11 Key compensation (ms)
uint8_t wkPaddleSP = 50;       // 0x12 Paddle switchpoint (default 50%)
uint8_t wkPttTail = 0;         // 0x1A PTT tail buffered
uint8_t wkPttLeadTail = 0;     // 0x1B PTT lead/tail buffered
// Speed pot (nessun hardware pot fisico)
uint8_t wkSpeedPotMin = 5;     // 0x05 MinWPM
uint8_t wkSpeedPotRange = 35;  // 0x05 WPM Range
// X1MODE / X2MODE / PinCfg extension registers
uint8_t wkX1Mode = 0;     // Admin 0x0F p15 / Admin subcmd 0x0F
uint8_t wkX2Mode = 0;     // Load Defaults p9
uint8_t wkPinCfg = 0x05;  // 0x09 PinConfig default (PTT+Sidetone enable)

// ============================================================================
// NUOVI FLAG v71
// ============================================================================
bool echoEnabled = false;  // \E — Echo paddle chars to Serial/BLE

// Winkey buffer (per gestire messaggi parziali)
#define WINKEY_BUF_SIZE 120
uint8_t winkeyBuf[WINKEY_BUF_SIZE];
int winkeyBufLen = 0;
// Winkey: stato condiviso tra serialTask (parser) e morseTask (trasmissione)
volatile bool wkTxBusy = false;          // morseTask sta trasmettendo qualcosa dal buffer
volatile bool wkAbort = false;           // interrompe wait/key buffered (clear buffer, break-in)
volatile bool wkPaused = false;          // comando 0x06 Pause
volatile bool wkSending = false;         // flag BUSY dello status byte
volatile bool wkBreakinPending = false;  // paddle ha interrotto la trasmissione da seriale
volatile bool wkTimeWait = false;        // flag WAIT dello status byte (comando Wait in corso)
volatile bool wkXoff = false;            // ultimo stato XOFF notificato all'host
bool wkBufferedSpeed = false;            // un cambio velocita' buffered e' attivo
int wkLastUnbufferedWpm = 0;             // velocita' "di base" impostata con 0x02/0x0C
bool wkHighBaud = false;                 // Admin 17 (9600) attivo

bool contestMode = false;
bool contestActive = false;

// Display ticker a 3 righe (solo lvglTask/loop)
// Ogni riga larga MAX_COLS caratteri, riempita di spazi inizialmente
// I nuovi caratteri entrano da DESTRA, tutto scorre verso SINISTRA
// Display scroll buffers logica identica al vecchio sketch VK2IDL originale
// L3=barra blu (font grande), L2=nera bassa, L1=nera alta
// drawRightString equivalente: label allineata a destra, testo cresce da sinistra
String stringBuf_L3 = "";    // riga blu (attiva): max buffMainMax chars
String stringBuf_L2 = "";    // nera bassa (overflow L3)
String stringBuf_L1 = "";    // nera alta  (overflow L2)
const int buffMainMax = 32;  // max chars riga blu   (font_16, ~9.5px/char su 316px)
const int buffSecMax = 42;   // max chars righe nere (font_12)

// Timer
hw_timer_t *morseTimer = NULL;
volatile uint32_t morseTimerTick = 0;

// Task handles
TaskHandle_t morseTaskHandle = NULL;
// lvglTaskHandle rimosso: LVGL gira nel loop()
TaskHandle_t serialTaskHandle = NULL;

// ============================================================================
// LVGL OBJECTS
// ============================================================================
lv_obj_t *tabview, *tabMorse1, *tabMorse2, *tabSD, *tabSettings, *tabNet;
lv_obj_t *labelTxLed;
lv_obj_t *labelLog1, *labelLog2, *labelTx;
lv_obj_t *btnCQ, *btnName, *btnAntRig, *btnClear;
lv_obj_t *btnProtocol = NULL;    // K3NG/Winkey toggle (tab Settings)
lv_obj_t *btnFarnsworth = NULL;  // Farnsworth toggle (tab Settings)
lv_obj_t *btnQrss = NULL;        // QRSS toggle (tab Settings)
lv_obj_t *btnBle = NULL;         // BLE toggle (tab Settings)
lv_obj_t *btnQth, *btnRst, *btnTest, *btnKeyerMode;
lv_obj_t *btnRatio, *btnWeight, *btnTune, *btnMacro;
lv_obj_t *btnPadRev, *btnBeacon, *btnContest, *btnStop;
lv_obj_t *btnWpmUp, *btnWpmDown, *btnVolUp, *btnVolDown, *btnFreqUp, *btnFreqDown;
lv_obj_t *btnIambicMode;
lv_obj_t *ledTxCircle;
lv_obj_t *ledTxCircle1, *ledTxCircle2;
lv_obj_t *btnIambicMode1, *btnIambicMode2;
lv_obj_t *labelLog1_t1, *labelLog2_t1, *labelTx_t1;
lv_obj_t *labelLog1_t2, *labelLog2_t2, *labelTx_t2;
lv_obj_t *labelWpm1, *labelVol1, *labelFreq1;
lv_obj_t *labelWpm2, *labelVol2, *labelFreq2;

// Popup
lv_obj_t *popupBox = NULL;
// Variabili per il popup di Farnsworth
lv_obj_t *popupValueLabel = NULL;        // usata da altri popup (ratio, weight, ecc)
lv_obj_t *popupFarnsworthLabel1 = NULL;  // label "Effective: xx WPM"
lv_obj_t *popupFarnsworthLabel2 = NULL;  // label "Chars: xx WPM"
// Fine Variabili per il popup di Farnsworth

// Editor messaggi
lv_obj_t *msgEditorBox = NULL;
lv_obj_t *msgEditorKb = NULL;  // keyboard su lv_layer_top()
lv_obj_t *msgEditorTA = NULL;  // textarea
int msgEditIndex = -1;         // 0=CQ,1=NAME,2=ANTRIG,3=QTH,4=RST,5=TEST
void showMsgEditor(int idx);
void onMsgEditorSave(lv_event_t *e);
void onMsgEditorCancel(lv_event_t *e);
float tempRatio = 3.0f;
float tempWeight = 1.0f;
bool tempPadRev = false;
int tempBeacon = 60;
int tempContest = 1;

// Volume display helpers
int volumeUiLevel(int v) {
  return (v == 0) ? 0 : 5 - v;
}

// ============================================================================
// FUNCTION PROTOTYPES
// ============================================================================
bool setupPins();
void setupTouch();
void setupLVGL(lv_color_t *drawPixels);
bool setupTasks();
void setupTimer();
void loadPreferences();
void savePreferences();
void calculateMorseTiming();

void my_disp_flush(lv_disp_drv_t *, const lv_area_t *, lv_color_t *);
void my_touchpad_read(lv_indev_drv_t *, lv_indev_data_t *);

void createUI();
void createTabMorse1();
void createTabMorse2();
void createTabSD();
bool sdScanFiles();
void sdLoadFile(String filename);
void sdOpenFilePopup();
void sdCloseFilePopup();
void sdUpdateFileLabel();
void sdUpdateInfoLabel();
void sdUpdateWpmLabel();
void sdUpdateButtons();
void sdPlayerTask();  // chiamata da loop() - invia char al buffer Morse
void createTabSettings();
void createLogAreas(lv_obj_t *);
void createCommonControls(lv_obj_t *, lv_obj_t **, lv_obj_t **, lv_obj_t **, lv_obj_t **, lv_obj_t **);

// Event handlers
void onWpmUp(lv_event_t *);
void onWpmDown(lv_event_t *);
void onVolUp(lv_event_t *);
void onVolDown(lv_event_t *);
void onFreqUp(lv_event_t *);
void onFreqDown(lv_event_t *);
void onIambicMode(lv_event_t *);
void onCQ(lv_event_t *);
void onName(lv_event_t *);
void onAntRig(lv_event_t *);
void onClear(lv_event_t *);
void onQth(lv_event_t *);
void onRst(lv_event_t *);
void onTest(lv_event_t *);
void onKeyerMode(lv_event_t *);
void onRatio(lv_event_t *);
void onWeight(lv_event_t *);
void onTune(lv_event_t *);
void onMacro(lv_event_t *);
void onPadRev(lv_event_t *);
void onBeacon(lv_event_t *);
void onContest(lv_event_t *);
void onStop(lv_event_t *);
void onRecalibrate(lv_event_t *);
void onProtocolToggle(lv_event_t *);
void onFarnsworthToggle(lv_event_t *);
void showPopupFarnsworth();
void onFarnsworthMinus(lv_event_t *);
void onFarnsworthPlus(lv_event_t *);
void onFarnsworthSave(lv_event_t *);
void showPopupHscw(int currentWPM);
void onHscwSliderChange(lv_event_t *);
void onHscwSave(lv_event_t *);
void onHscwCancel(lv_event_t *);
void onQrssToggle(lv_event_t *);
void updateQrssButton();
void updateFarnsworthButton();
static bool farnsworthActive();
const char *getQrssModeString(QrssMode mode);
static void applyQrssMode(QrssMode mode);
void onBleToggle(lv_event_t *);
void bleInit();
void updateBleButton();
void checkSerialBle();
void bleSend(const String &data);

// Forward declarations per callback BLE
class MyServerCallbacks;
class MyCallbacks;

void updateStatusLabels();

// Popup
lv_obj_t *createPopupBase(const char *);
void closePopup();
void showPopupRatio();
void showPopupWeight();
void showPopupPadRev();
void showPopupBeacon();
void showPopupContest();
void onRatioMinus(lv_event_t *);
void onRatioPlus(lv_event_t *);
void onRatioSave(lv_event_t *);
void onWeightMinus(lv_event_t *);
void onWeightPlus(lv_event_t *);
void onWeightSave(lv_event_t *);
void onPadRevToggle(lv_event_t *);
void onPadRevSave(lv_event_t *);
void onBeaconMinus(lv_event_t *);
void onBeaconPlus(lv_event_t *);
void onBeaconSave(lv_event_t *);
void onContestMinus(lv_event_t *);
void onContestPlus(lv_event_t *);
void onContestSave(lv_event_t *);
void onPopupCancel(lv_event_t *);

// Morse
void addToBuffer(String);
void clearBuffer();
void sendFromBuffer();
void sendMorseChar(char);
void updateProtocolButton();
void sendMerged(char a, char b);
int winkeyTokenLen(uint8_t tok);
void winkeyRunToken(const uint8_t *t);
void winkeyEchoChar(char c);
void winkeyPaddleBreakIn();
static void wkWrite(uint8_t b);
void morseToneOn(int ms);
void morseToneOff(int ms);
void checkPaddle();
void paddle_morse_On();
void paddle_morse_Off();
void paddle_beginDIT();
void paddle_beginDAH();
void paddleTimer();

// lvglTask display processing
void processDisplayQueue();
void lvgl_updateTxLed(bool on);
void lvgl_appendTxBar(char c);
void lvgl_clearAll();

// Serial
void checkSerial();
void sendStatus();
void sendHelp();
void sendContestMsg();

// Tasks
void morseTask(void *);
// void lvglTask rimosso  LVGL nel loop()
void serialTask(void *);

void IRAM_ATTR onMorseTimer();

String getModeName();
int calculateDitDuration();

// ============================================================================
// TIMER-BASED NON-BLOCKING DELAY (chiamato da morseTask / Core 0)
// [FIX-2] sostituisce delay() con busy-wait sul tick HW a 1 kHz
// ============================================================================
static bool paddleIdle() {
  return digitalRead(PADDLE_DIT) == HIGH && digitalRead(PADDLE_DAH) == HIGH;
}

static uint32_t remoteSessionFor(uint32_t owner) {
  return owner & WebControl::SessionBit ? WebControl::session() : TcpK3ng::session();
}

static bool tcpElementAllowed() {
  if (morseTcpInterrupted || remoteSessionFor(morseTcpSession) != morseTcpSession ||
      tcpCancelSequence.load() != morseTcpSequence || !paddleIdle()) {
    morseTcpInterrupted = true;
    return false;
  }
  return true;
}

static inline void morseDelay(uint32_t ms) {
  if (ms == 0) return;
  uint32_t target = morseTimerTick + ms;
  if (morseTcpSession) {
    while ((int32_t)(target - morseTimerTick) > 0 && tcpElementAllowed()) {
      vTaskDelay(1 / portTICK_PERIOD_MS);
    }
    return;
  }
  while ((int32_t)(target - morseTimerTick) > 0) {
    if (Trainer::phase() == Trainer::Phase::Stopping) return;
    vTaskDelay(1 / portTICK_PERIOD_MS);  // cede CPU ogni 1ms, non spreca Core 0
  }
}
// ---------- WinKey over BLE: byte-safe RX/TX rings ----------
#define WK_BLE_RX_SIZE 512
#define WK_BLE_TX_SIZE 512
static uint8_t wkBleRx[WK_BLE_RX_SIZE];
static volatile uint16_t wkBleRxHead = 0, wkBleRxTail = 0;  // callback BLE scrive, serialTask legge
static uint8_t wkBleTx[WK_BLE_TX_SIZE];
static volatile uint16_t wkBleTxHead = 0, wkBleTxTail = 0;  // serialTask/morseTask scrivono, serialTask svuota
static portMUX_TYPE wkBleTxMux = portMUX_INITIALIZER_UNLOCKED;
volatile bool wkFromBle = false;  // l'ultimo byte ricevuto arrivava da BLE -> rispondi su BLE
volatile bool wkBleDisconnectPending = false;

static void wkBleRxPush(uint8_t b) {
  uint16_t next = (wkBleRxHead + 1) % WK_BLE_RX_SIZE;
  if (next == wkBleRxTail) return;  // pieno: scarta
  wkBleRx[wkBleRxHead] = b;
  wkBleRxHead = next;
}

static void wkBleTxPush(uint8_t b) {
  portENTER_CRITICAL(&wkBleTxMux);
  uint16_t next = (wkBleTxHead + 1) % WK_BLE_TX_SIZE;
  if (next != wkBleTxTail) {
    wkBleTx[wkBleTxHead] = b;
    wkBleTxHead = next;
  }
  portEXIT_CRITICAL(&wkBleTxMux);
}

// Un chunk da max 20 byte per chiamata; richiamata ad ogni ciclo di serialTask.
// NimBLE: notify(dati, lunghezza, connHandle) verso il peer che ha attivato le notifiche.
static void wkBleTxFlush() {
  const uint16_t peer = bleNotifyPeer.load();
  if (!bleEnabled || !bleClientConnected || !bleTxCharacteristic || peer == BLE_HS_CONN_HANDLE_NONE) {
    wkBleTxTail = wkBleTxHead;  // nessun client in ascolto: butta via
    return;
  }
  uint8_t chunk[20];
  size_t n = 0;
  while (wkBleTxTail != wkBleTxHead && n < sizeof(chunk)) {
    chunk[n++] = wkBleTx[wkBleTxTail];
    wkBleTxTail = (wkBleTxTail + 1) % WK_BLE_TX_SIZE;
  }
  if (n) bleTxCharacteristic->notify(chunk, n, peer);
}

// ============================================================================
// BLE CALLBACKS
// ============================================================================

// Callback connessione/disconnessione client
class MyServerCallbacks : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer *, NimBLEConnInfo &) override {
    bleClientConnected = true;
    bleUiUpdatePending = true;
    if (!winkeyMode) dbg.println("BLE: Client connected");
  }
  void onDisconnect(NimBLEServer *, NimBLEConnInfo &, int) override {
    bleNotifyPeer = BLE_HS_CONN_HANDLE_NONE;
    bleClientConnected = false;
    bleUiUpdatePending = true;
    if (winkeyMode) wkBleDisconnectPending = true;  // host BLE sparito = Host Close implicito
    if (bleEnabled) bleReadvertise = true;
  }
};

class BleTxCallbacks : public NimBLECharacteristicCallbacks {
  void onSubscribe(NimBLECharacteristic *, NimBLEConnInfo &peer, uint16_t flags) override {
    bleNotifyPeer = (flags & 1) ? peer.getConnHandle() : BLE_HS_CONN_HANDLE_NONE;
  }
};

class MyCallbacks : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic *pCharacteristic, NimBLEConnInfo &) override {
    static bool discardLine = false;
    if (Trainer::active()) return;
    const auto &value = pCharacteristic->getValue<const NimBLEAttValue &>();
    const uint8_t *data = value.data();
    const size_t length = value.size();
    if (winkeyMode) {  // WinKey: protocollo binario, i byte 0x00 sono validi (niente troncamento)
      for (size_t i = 0; i < length; ++i) wkBleRxPush(data[i]);
      return;
    }
    for (size_t i = 0; i < length && data[i] != 0; ++i) {
      const uint8_t c = data[i];
      if (!discardLine) {
        if (uxQueueSpacesAvailable(bleRxQueue) > 1) {
          xQueueSend(bleRxQueue, &c, 0);
          continue;
        }
        // Se la coda e gia piena, termina con un marcatore precedente.
        xQueueSend(bleRxQueue, &BLE_RX_ABORT, 0);
        recordBleDrop();
      }
      discardLine = !isBleLineEnd(c);
    }
  }
};

// =================================================================
// 1. ROUTINE MINIMALI PER RTC DS3231 (DA INSERIRE QUI)
// =================================================================
// Conversioni BCD pulite
uint8_t decToBcd(uint8_t val) {
  return ((val / 10 * 16) + (val % 10));
}
uint8_t bcdToDec(uint8_t val) {
  return ((val / 16 * 10) + (val % 16));
}

// DS3231 stores UTC. Serialize all I2C register transactions.
class RtcLock {
 public:
  RtcLock() : held(rtcMutex && xSemaphoreTake(rtcMutex, pdMS_TO_TICKS(350)) == pdTRUE) {}
  ~RtcLock() { if (held) xSemaphoreGive(rtcMutex); }
  bool held;
};
static int rtcReadStatus() {
  Wire.beginTransmission(DS3231_I2C_ADDRESS);
  Wire.write(0x0F);
  if (Wire.endTransmission() || Wire.requestFrom(DS3231_I2C_ADDRESS, 1) != 1) return -1;
  return Wire.read();
}
bool ds3231Write(int dd, int mo, int yy, int hh, int mi, int ss) {
  int64_t epoch;
  if (!ClockTime::epoch(yy, mo, dd, hh, mi, ss, epoch)) return false;
  RtcLock lock;
  if (!lock.held) return false;
  rtcValid.store(false);
  Wire.beginTransmission(DS3231_I2C_ADDRESS);
  Wire.write(0x00);
  Wire.write(decToBcd(ss));
  Wire.write(decToBcd(mi));
  Wire.write(decToBcd(hh));
  Wire.write(uint8_t((epoch / 86400 + 4) % 7 + 1));
  Wire.write(decToBcd(dd));
  Wire.write(decToBcd(mo));
  Wire.write(decToBcd(yy - 2000));
  if (Wire.endTransmission()) return false;
  const int status = rtcReadStatus();
  if (status < 0) return false;
  Wire.beginTransmission(DS3231_I2C_ADDRESS);
  Wire.write(0x0F);
  Wire.write(uint8_t(status & 0x7F));
  bool ok = Wire.endTransmission() == 0;
  rtcValid.store(ok);
  return ok;
}
bool ds3231Read(int &dd, int &mo, int &yy, int &hh, int &mi, int &ss) {
  RtcLock lock;
  if (!lock.held) return false;
  rtcValid.store(false);
  const int status = rtcReadStatus();
  if (status < 0 || (status & 0x80)) return false;
  Wire.beginTransmission(DS3231_I2C_ADDRESS);
  Wire.write(0x00);
  if (Wire.endTransmission() || Wire.requestFrom(DS3231_I2C_ADDRESS, 7) != 7) return false;
  uint8_t sec = Wire.read() & 0x7F, min = Wire.read() & 0x7F, hour = Wire.read();
  Wire.read();
  uint8_t day = Wire.read() & 0x3F, month = Wire.read(), year = Wire.read();
  auto validBcd = [](uint8_t v) { return (v & 15) <= 9 && (v >> 4) <= 9; };
  if ((month & 0x80) || !validBcd(sec) || !validBcd(min) || !validBcd(day) ||
      !validBcd(month & 0x1F) || !validBcd(year) || !validBcd(hour & ((hour & 0x40) ? 0x1F : 0x3F))) return false;
  ss = bcdToDec(sec); mi = bcdToDec(min);
  if (hour & 0x40) {
    int h12 = bcdToDec(hour & 0x1F);
    if (h12 < 1 || h12 > 12) return false;
    hh = h12 % 12 + ((hour & 0x20) ? 12 : 0);
  } else hh = bcdToDec(hour & 0x3F);
  dd = bcdToDec(day); mo = bcdToDec(month & 0x1F); yy = 2000 + bcdToDec(year);
  int64_t epoch;
  const bool valid = ClockTime::epoch(yy, mo, dd, hh, mi, ss, epoch);
  rtcValid.store(valid);
  return valid;
}

// ============================================================================
// SETUP
// ============================================================================
static const char *radioBootName(RadioBoot mode) {
  switch (mode) {
    case RadioBoot::Off: return "OFF";
    case RadioBoot::Wifi: return "WIFI";
    case RadioBoot::Ble: return "BLE";
    case RadioBoot::Scan: return "SCAN";
  }
  return "?";
}

static bool reportO1Memory(const char *phase) {
  constexpr uint32_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
  const bool valid = lv_mem_test() == LV_RES_OK;
  lv_mem_monitor_t pool{};
  lv_mem_monitor(&pool);
  dbg.printf("[O1] %s reset=%d pool=%u free=%u largest=%u frag=%u%% check=%s heap=%u block=%u\n",
      phase, int(esp_reset_reason()), unsigned(pool.total_size), unsigned(pool.free_size), unsigned(pool.free_biggest_size),
      unsigned(pool.frag_pct), valid ? "OK" : "ERROR",
      unsigned(heap_caps_get_free_size(caps)), unsigned(heap_caps_get_largest_free_block(caps)));
  return valid;
}

void setup() {
  pinMode(MORSE_OUT, OUTPUT);
  digitalWrite(MORSE_OUT, LOW);
  const bool softwareReset = esp_reset_reason() == ESP_RST_SW;
  const RadioBoot bootRadio = decodeRadioBoot(radioBootValue, radioBootInverse, softwareReset);
  const bool radioReset = softwareReset && radioBootInverse == ~radioBootValue &&
      radioBootValue == radioBootToken(bootRadio);
  const time_t savedEpoch = radioReset ? radioBootEpoch : 0;
  radioBootValue = radioBootInverse = 0;
  Serial1.end();  //
  Serial.begin(115200);
  constexpr uint32_t tftCaps = MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT;
  constexpr size_t tftBytes = tftDrawPixels * sizeof(lv_color_t);
  const unsigned tftHeapBefore = heap_caps_get_free_size(tftCaps);
  auto *drawPixels = static_cast<lv_color_t *>(heap_caps_malloc(tftBytes, tftCaps));
  if (!drawPixels) {
    pinMode(MORSE_OUT, OUTPUT);
    digitalWrite(MORSE_OUT, LOW);
    dbg.printf("INIT ERROR: TFT DMA %u B, KEY OFF\n", unsigned(tftBytes));
    return;
  }
  dbg.printf("[TFT] DMA %u B heap=%u->%u\n", unsigned(tftBytes), tftHeapBefore,
      unsigned(heap_caps_get_free_size(tftCaps)));
  constexpr uint32_t poolCaps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
  constexpr size_t poolSizes[] = {64 * 1024, 56 * 1024, 48 * 1024};
  const unsigned poolFreeBefore = heap_caps_get_free_size(poolCaps);
  const unsigned poolBlockBefore = heap_caps_get_largest_free_block(poolCaps);
  size_t poolBytes = 0;
  for (const size_t bytes : poolSizes) {
    void *memory = heap_caps_malloc(bytes, poolCaps);
    if (memory && lv_mem_prepare_project_pool(memory, bytes)) {
      poolBytes = bytes;
      break;
    }
    heap_caps_free(memory);
  }
  if (!poolBytes) {
    pinMode(MORSE_OUT, OUTPUT);
    digitalWrite(MORSE_OUT, LOW);
    heap_caps_free(drawPixels);
    dbg.printf("INIT ERROR: LVGL pool, KEY OFF heap=%u block=%u\n",
        poolFreeBefore, poolBlockBefore);
    return;
  }
  dbg.printf("[O1] ALLOC pool=%u reset=%d heap=%u->%u block=%u->%u\n",
      unsigned(poolBytes), int(esp_reset_reason()), poolFreeBefore,
      unsigned(heap_caps_get_free_size(poolCaps)), poolBlockBefore,
      unsigned(heap_caps_get_largest_free_block(poolCaps)));
#if WIFI_PREP_DIAGNOSTICS
  const esp_err_t allocHook = heap_caps_register_failed_alloc_callback(onAllocationFailure);
  dbg.printf("[DIAG] reset=%d heap_hook=%d\n", (int)esp_reset_reason(), (int)allocHook);
#endif
  //nvs_flash_erase(); // decommentare per clean NVS one shot
  //nvs_flash_init();// decommentare per clean NVS one shot
  //delay(500);// decommentare per clean NVS one shot
  delay(500);
  // SD PRIMA DI TUTTO - prima che tft.begin() occupi il bus
  pinMode(SD_CS, OUTPUT);
  digitalWrite(SD_CS, HIGH);
  delay(10);
  SPI.begin(SD_SCK, SD_MISO, SD_MOSI, SD_CS);
  if (SD.begin(SD_CS)) {
    sdAvailable = true;
    dbg.println("SD Card OK");
    bleSend("SD Card OK\n");
  } else {
    sdAvailable = false;
    dbg.println("SD card unavailable");
    bleSend("SD card unavailable\n");
  }



  // Test minimale del bus I2C per RTC
  dbg.println("[RTC] Avvio I2C su GPIO 16/17...");
  rtcMutex = xSemaphoreCreateMutex();
  Wire.begin(16, 17);
  Wire.setClock(100000);
  Wire.setTimeOut(100);

  // Ping e sincronizzazione RTC DS3231 all'avvio
  Wire.beginTransmission(DS3231_I2C_ADDRESS);
  if (Wire.endTransmission() == 0) {
    rtcHardwareFound = true;
    dbg.println("[RTC] Hardware DS3231 trovato sul bus I2C!");

    int dd = 0, mo = 0, yy = 0, hh = 0, mi = 0, ss = 0;
    dbg.println("[RTC-BOOT] Tentativo di lettura orario dal DS3231...");

    const bool rtcRead = ds3231Read(dd, mo, yy, hh, mi, ss);
    if (esp_reset_reason() == ESP_RST_SW && time(nullptr) >= 1577836800) {
      dbg.println("[RTC-BOOT] Orologio interno conservato");
    } else if (rtcRead) {
      // Normalizzazione anno: garantisce che yy sia a 4 cifre (es. 2026)
      if (yy < 100) yy += 2000;

      dbg.printf("[RTC-BOOT-OK] Data letta: %02d/%02d/%04d %02d:%02d:%02d\n", dd, mo, yy, hh, mi, ss);

      // Aggiorna l'orologio interno dell'ESP32
      int64_t seconds;
      if (ClockTime::epoch(yy, mo, dd, hh, mi, ss, seconds)) {
        const time_t epoch = static_cast<time_t>(seconds);
        struct timeval tv = { .tv_sec = epoch, .tv_usec = 0 };
        settimeofday(&tv, NULL);
        dbg.println("[RTC-BOOT-OK] Orologio di sistema sincronizzato con successo!");
      } else {
        dbg.println("[RTC-BOOT-ERR] Errore calcolo Epoch dal valore letto!");
      }
    } else {
      dbg.println("[RTC-BOOT-ERR] ds3231Read() ha restituito FALSE!");
    }
  } else {
    rtcHardwareFound = false;
    dbg.println("[RTC-ERR] DS3231 non risponde o bus libero.");
  }
  if (savedEpoch >= 1577836800 && time(nullptr) < 1577836800) {
    const timeval tv{savedEpoch, 0};
    settimeofday(&tv, nullptr);
  }


  dbg.println("\n\n=================================");
  dbg.println(TITLE + " " + VERSION);
  dbg.println("=================================");
  bleSend("\n\n=================================\n");
  bleSend(TITLE + " " + VERSION + "\n");
  bleSend("=================================\n");

  // Crea mutex e queue PRIMA di qualsiasi task
  xMutex = xSemaphoreCreateMutex();
  sdMutex = xSemaphoreCreateMutex();
  displayQueue = xQueueCreate(64, sizeof(DisplayMsg));
  const bool resourcesReady = xMutex && sdMutex && displayQueue;
#if WIFI_PREP_DIAGNOSTICS
  dbg.printf("[DIAG] mutex_state=%d mutex_sd=%d queue_display=%d\n",
                xMutex != NULL, sdMutex != NULL, displayQueue != NULL);
#endif
  if (!resourcesReady) {
    pinMode(MORSE_OUT, OUTPUT);
    digitalWrite(MORSE_OUT, LOW);
    dbg.println("INIT ERROR: FreeRTOS resources");
    return;
  }

  dbg.println("Step 1: Preferences...");
  bleSend("Step 1: Preferences...\n");

  preferences.begin("cyd-morse", false);
  loadPreferences();
  preferences.end();
  if (winkeyMode) {  // ultima modalita' = Winkey: seriale subito a 1200 baud
    Serial.flush();
    Serial.begin(1200);
  }
  ClockSettings::load();
  dbg.println("Step 2: Pins...");
  bleSend("Step 2: Pins...\n");
  if (!setupPins()) return;

  dbg.println("Step 3: LVGL...");
  bleSend("Step 3: LVGL...\n");
  setupLVGL(drawPixels);

  dbg.println("Step 4: Touch...");
  bleSend("Step 4: Touch...\n");
  setupTouch();

  dbg.println("Step 5: Timer...");
  bleSend("Step 5: Timer...\n");
  setupTimer();

  dbg.println("Step 6: UI...");
  bleSend("Step 6: UI...\n");
  ledTxCircle1 = NULL;
  ledTxCircle2 = NULL;
  btnIambicMode1 = NULL;
  btnIambicMode2 = NULL;
  labelLog1_t1 = NULL;
  labelLog2_t1 = NULL;
  labelTx_t1 = NULL;
  labelLog1_t2 = NULL;
  labelLog2_t2 = NULL;
  labelTx_t2 = NULL;
  wifiStaLoadCredentials();
  createUI();
  if (!reportO1Memory("BOOT")) {
    digitalWrite(MORSE_OUT, LOW);
    return;
  }

  // Ticker inizializzato: stringBuf_L3/L2/L1 vuote, label mostrano "Ready"

  dbg.println("Step 7: Tasks...");
  if (!setupTasks()) return;
  if (!winkeyMode) dbg.printf("[RADIO] boot=%s\n", radioBootName(bootRadio));
  if (!winkeyMode) dbg.printf("[RTC-BOOT] epoch=%lld RTC=%s\n",
      static_cast<long long>(time(nullptr)), rtcHardwareFound ? "presente" : "assente");
  if (bootRadio == RadioBoot::Ble) bleSetup();
  if (bootRadio == RadioBoot::Wifi || bootRadio == RadioBoot::Scan) {
    const bool scan = bootRadio == RadioBoot::Scan;
    if (scan) lv_tabview_set_act(tabview, 4, LV_ANIM_OFF);
    if (radioAllowWifi(scan)) wifiStaResume(scan);
  }
  appReady = true;

  dbg.println("\n=== INIT COMPLETE ===\n");
  dbg.printf("FREE HEAP: %d bytes\n", ESP.getFreeHeap());
  sendHelp();
}

void savePreferences() {
  preferences.begin("cyd-morse", false);
  preferences.putInt(PREF_WPM, wpm);
  preferences.putInt(PREF_FREQ, audioTone);
  preferences.putFloat(PREF_RATIO, dahRatio);
  preferences.putFloat(PREF_WEIGHT, spacing_Weight);
  preferences.putBool(PREF_PAD_REV, paddleReversed);
  preferences.putInt(PREF_BEACON_INT, beaconIntervalSec);
  preferences.putInt("contestcnt", contestCounter);
  preferences.putBool(PREF_PROTO, winkeyMode);  // ricorda K3NG / Winkey al riavvio
  preferences.end();
}
// Salva UNA memoria K3NG in NVS (chiamata dopo ogni \P)
void saveMemory(int idx) {
  if (idx < 0 || idx >= NUM_MEM) return;
  char key[8];
  snprintf(key, sizeof(key), "mem_%c", 'A' + idx);
  preferences.begin("cyd-morse", false);
  preferences.putString(key, k3ngMem[idx]);
  preferences.end();
}

// Carica tutte le memorie K3NG da NVS (chiamata da loadPreferences)
void loadMemories() {
  preferences.begin("cyd-morse", true);
  for (int i = 0; i < NUM_MEM; i++) {
    char key[8];
    snprintf(key, sizeof(key), "mem_%c", 'A' + i);
    k3ngMem[i] = preferences.getString(key, "");
  }
  preferences.end();
}

void loadPreferences() {
  preferences.begin("cyd-morse", true);

  // Parametri tecnici
  wpm = preferences.getInt(PREF_WPM, 15);
  audioTone = preferences.getInt(PREF_FREQ, 700);
  applyVolume(preferences.getInt(PREF_VOL, 2));
  savedVolume = volumeLevel;
  dahRatio = preferences.getFloat(PREF_RATIO, 3.0f);
  spacing_Weight = preferences.getFloat(PREF_WEIGHT, 1.0f);
  paddleReversed = preferences.getBool(PREF_PAD_REV, false);
  beaconIntervalSec = preferences.getInt(PREF_BEACON_INT, 60);
  contestCounter = preferences.getInt("contestcnt", 1);
  winkeyMode = preferences.getBool(PREF_PROTO, false);

  // CARICAMENTO MESSAGGI (Fondamentale!)
  cqMessage = preferences.getString("msg0", "CQ CQ DE IW1RMM IW1RMM K");
  macroCustomized = preferences.isKey("msg6");
  if (macroCustomized) macroMessage = preferences.getString("msg6", "");
  nameMessage = preferences.getString("msg1", "NAME MAURI MAURI K");
  antRigMessage = preferences.getString("msg2", "ANT DIPOLE RIG FT817 BK");
  qthMessage = preferences.getString("msg3", "QTH GENOVA GENOVA BK");
  rstMessage = preferences.getString("msg4", "RST 599 599 BK");
  testMessage = preferences.getString("msg5", "TEST TEST DE IW1RMM K");

  preferences.end();

  beaconInterval = (unsigned long)beaconIntervalSec * 1000UL;
  calculateMorseTiming();
  loadMemories();  // v71: carica memorie K3NG A-Z da NVS
}

bool setupTasks() {
  const BaseType_t morseResult = xTaskCreatePinnedToCore(morseTask, "MorseTask", 4096, NULL, 2, &morseTaskHandle, 0);
  BaseType_t serialResult = pdFAIL;
  if (morseResult == pdPASS) {
    serialResult = xTaskCreatePinnedToCore(serialTask, "SerialTask", 4096, NULL, 1, &serialTaskHandle, 0);
  }
#if WIFI_PREP_DIAGNOSTICS
  dbg.printf("[DIAG] task_morse=%ld task_serial=%ld\n", (long)morseResult, (long)serialResult);
#endif
  if (serialResult != pdPASS) {
    if (morseResult == pdPASS) vTaskDelete(morseTaskHandle);
    dbg.println("INIT ERROR: application tasks");
    return false;
  }
  return true;
}

bool setupPins() {
  pinMode(MORSE_OUT, OUTPUT);
  digitalWrite(MORSE_OUT, LOW);
  pinMode(PADDLE_DAH, INPUT_PULLUP);
  pinMode(PADDLE_DIT, INPUT);
  // Keep the application reference until reboot. The DAC owns its separate references.
  const bool rtcClockAcquired = periph_rtc_dig_clk8m_enable();
  dbg.printf("[RTC-CLK] acquire=%d frequency_hz=%lu\n", int(rtcClockAcquired),
                rtcClockAcquired ? (unsigned long)periph_rtc_dig_clk8m_get_freq() : 0UL);
  if (!rtcClockAcquired) {
    dbg.println("INIT ERROR: RTC clock for sidetone");
    return false;
  }
  dac1.outputCW(audioTone, toneVol);
  dac1.disable();
  pinMode(TFT_BL, OUTPUT);
  digitalWrite(TFT_BL, HIGH);
  return true;
}

// ============================================================================
// TOUCH CALIBRATION - namespace separato "touch_cal"
// ============================================================================
bool touchCalSave(int xmin, int xmax, int ymin, int ymax) {
  Preferences p;
  const TouchBounds bounds{xmin, xmax, ymin, ymax};
  return p.begin("touch_cal", false) && p.putBytes("bounds", &bounds, sizeof(bounds)) == sizeof(bounds);
}

bool touchCalLoad(int &xmin, int &xmax, int &ymin, int &ymax) {
  Preferences p;
  if (!p.begin("touch_cal", true)) return false;
  TouchBounds bounds{};
  if (p.getBytesLength("bounds") != sizeof(bounds) ||
      p.getBytes("bounds", &bounds, sizeof(bounds)) != sizeof(bounds) ||
      !touchBoundsValid(bounds)) {
    if (!p.getBool("calibrated", false)) return false;
    bounds = {p.getInt("x_min", 220), p.getInt("x_max", 3730),
              p.getInt("y_min", 387), p.getInt("y_max", 3763)};
    if (!touchBoundsValid(bounds)) return false;
  }
  xmin = bounds.xmin;
  xmax = bounds.xmax;
  ymin = bounds.ymin;
  ymax = bounds.ymax;
  return true;
}

static bool calibrationCancelled() {
  if (!appReady && Serial.available()) {
    const int c = Serial.read();
    if (c == 'R' || c == 'r') touchCalCancelled = true;
  }
  return touchCalCancelled;
}

// Disegna croce di calibrazione sul TFT raw
void drawCross(int x, int y, uint16_t color) {
  tft.drawLine(x - 15, y, x + 15, y, color);
  tft.drawLine(x, y - 15, x, y + 15, color);
  tft.drawCircle(x, y, 5, color);
}

// Attende un tocco valido e restituisce coordinate raw XPT2046
// Restituisce true se tocco acquisito, false se timeout (10s) o annullato
bool waitTouch(int &rawX, int &rawY) {
  unsigned long start = millis();
  // Aspetta prima che il dito sia sollevato
  while (touchscreen.tirqTouched() && touchscreen.touched()) {
    if (calibrationCancelled() || millis() - start > 10000) return false;
    delay(10);
  }
  // Aspetta il tocco
  start = millis();
  while (true) {
    if (millis() - start > 10000) return false;
    if (calibrationCancelled()) return false;
    if (touchscreen.tirqTouched() && touchscreen.touched()) {
      TS_Point p = touchscreen.getPoint();
      rawX = p.x;
      rawY = p.y;
      delay(80);  // debounce
      return true;
    }
    delay(10);
  }
}

void runTouchCalibration() {
  dbg.println("TouchCal: START - send 'R' over serial to cancel");

  tft.fillScreen(TFT_BLACK);
  tft.setTextColor(TFT_WHITE);
  tft.setTextDatum(MC_DATUM);
  tft.drawString("TOUCH CALIBRATION", 160, 20, 2);
  tft.drawString("Tap the center of each cross", 160, 45, 2);
  tft.setTextColor(TFT_YELLOW);
  tft.drawString("(Send 'R' to cancel)", 160, 65, 2);

  // Margine dai bordi
  const int M = 20;
  const int W = screenWidth;   // 320
  const int H = screenHeight;  // 240

  // 4 punti: TL, TR, BR, BL
  int px[4] = { M, W - M, W - M, M };
  int py[4] = { M, M, H - M, H - M };
  const char *labels[4] = {
    "1/4: Top left",
    "2/4: Top right",
    "3/4: Bottom right",
    "4/4: Bottom left"
  };

  int rawX[4], rawY[4];

  for (int i = 0; i < 4; i++) {
    tft.fillRect(0, 80, W, H - 80, TFT_BLACK);  // pulisce area sotto istruzioni
    tft.setTextColor(TFT_CYAN);
    tft.setTextDatum(MC_DATUM);
    tft.drawString(labels[i], 160, 110, 2);
    drawCross(px[i], py[i], TFT_GREEN);

    dbg.printf("TouchCal: point %s\n", labels[i]);

    int rx, ry;
    if (!waitTouch(rx, ry)) {
      // Annullato o timeout: conserva la calibrazione corrente
      dbg.println("TouchCal: cancelled - previous calibration kept");
      tft.fillScreen(TFT_BLACK);
      tft.setTextColor(TFT_YELLOW);
      tft.setTextDatum(MC_DATUM);
      tft.drawString("Calibration cancelled", 160, 110, 2);
      tft.drawString("Previous calibration kept", 160, 135, 2);
      delay(2000);
      return;
    }

    rawX[i] = rx;
    rawY[i] = ry;
    dbg.printf("  raw: x=%d y=%d\n", rx, ry);

    // Conferma visiva
    drawCross(px[i], py[i], TFT_RED);
    delay(400);
  }

  TouchBounds bounds{};
  if (!extrapolateTouch(rawX, rawY, W, H, M, bounds)) {
    dbg.println("TouchCal: invalid bounds - previous calibration kept");
    tft.fillScreen(TFT_BLACK);
    tft.setTextColor(TFT_RED);
    tft.setTextDatum(MC_DATUM);
    tft.drawString("Invalid bounds", 160, 100, 2);
    tft.drawString("Previous calibration kept", 160, 125, 2);
    tft.setTextColor(TFT_YELLOW);
    tft.drawString("Retry with Calibrate Touch", 160, 150, 2);
    delay(3000);
    return;
  }

  const int xmin = bounds.xmin, xmax = bounds.xmax;
  const int ymin = bounds.ymin, ymax = bounds.ymax;
  dbg.printf("TouchCal: bounds x=%d-%d y=%d-%d\n", xmin, xmax, ymin, ymax);

  // Mostra risultato e chiede conferma (timeout 10s = conferma automatica)
  tft.fillScreen(TFT_BLACK);
  tft.setTextColor(TFT_GREEN);
  tft.setTextDatum(MC_DATUM);
  tft.drawString("Calibration OK", 160, 70, 2);
  tft.setTextColor(TFT_WHITE);
  tft.drawString("x_min: " + String(xmin), 160, 100, 2);
  tft.drawString("x_max: " + String(xmax), 160, 120, 2);
  tft.drawString("y_min: " + String(ymin), 160, 140, 2);
  tft.drawString("y_max: " + String(ymax), 160, 160, 2);
  tft.setTextColor(TFT_YELLOW);
  tft.drawString("Tap to confirm (auto in 10s)", 160, 195, 2);

  dbg.println("TouchCal: tap to confirm or wait 10s");

  // Il tocco del quarto punto non vale come conferma.
  const unsigned long releaseStart = millis();
  while (touchscreen.tirqTouched() && touchscreen.touched()) {
    if (calibrationCancelled() || millis() - releaseStart >= 10000) return;
    delay(10);
  }

  // Attende conferma tocco o timeout 10s
  unsigned long t = millis();
  bool confirmed = false;
  while (millis() - t < 10000) {
    if (calibrationCancelled()) return;
    if (touchscreen.tirqTouched() && touchscreen.touched()) {
      confirmed = true;
      break;
    }
    delay(50);
  }

  if (confirmed || (millis() - t >= 10000)) {
    if (calibrationCancelled()) return;
    if (!touchCalSave(xmin, xmax, ymin, ymax)) {
      dbg.println("TouchCal: NVS save failed");
      tft.fillScreen(TFT_BLACK);
      tft.setTextColor(TFT_RED);
      tft.drawString("Save failed", 160, 120, 2);
      delay(1500);
      return;
    }
    tft.fillScreen(TFT_BLACK);
    tft.setTextColor(TFT_GREEN);
    tft.setTextDatum(MC_DATUM);
    tft.drawString("Saved. Restarting...", 160, 120, 2);
    delay(1500);
    ESP.restart();
  }
}

void setupTouch() {
  // Carica da NVS se calibrato, altrimenti usa valori hardcoded di default
  if (!touchCalLoad(touch_x_min, touch_x_max, touch_y_min, touch_y_max)) {
    touch_x_min = 220;
    touch_x_max = 3730;
    touch_y_min = 387;
    touch_y_max = 3763;
    dbg.println("TouchCal: no valid NVS calibration, using defaults");
  } else {
    dbg.println("TouchCal: bounds loaded from NVS");
  }

  // Init bus VSPI separato per touch (non condivide con TFT_eSPI)
  touchSPI.begin(XPT2046_CLK, XPT2046_MISO, XPT2046_MOSI);  // CS NON va qui, lo gestisce XPT2046_Touchscreen
  touchscreen.begin(touchSPI);
  touchscreen.setRotation(1);

  dbg.println("Touch init OK (XPT2046_Touchscreen / VSPI)");
  bleSend("Touch init OK (XPT2046_Touchscreen / VSPI)\n");
  // SD init spostata DOPO setupLVGL() - tft.begin() resetta SPI e rompe SD se init prima
  dbg.printf("  Cal: x %d-%d  y %d-%d\n",
                touch_x_min, touch_x_max, touch_y_min, touch_y_max);
}

void setupLVGL(lv_color_t *drawPixels) {
  dbg.println("LVGL: lv_init...");
  bleSend("LVGL: lv_init...\n");
  lv_init();
  delay(500);  // â† aggiungi questa riga
  dbg.println("LVGL: tft.begin...");
  bleSend("LVGL: tft.begin...\n");
  tft.begin();
  dbg.println("LVGL: tft.setRotation...");
  tft.setRotation(1);
  dbg.println("LVGL: lv_disp_draw_buf_init...");
  lv_disp_draw_buf_init(&draw_buf, drawPixels, NULL, tftDrawPixels);
  dbg.println("LVGL: disp_drv...");
  static lv_disp_drv_t disp_drv;
  lv_disp_drv_init(&disp_drv);
  disp_drv.hor_res = screenWidth;
  disp_drv.ver_res = screenHeight;
  disp_drv.flush_cb = my_disp_flush;
  disp_drv.draw_buf = &draw_buf;
  lv_disp_drv_register(&disp_drv);
  dbg.println("LVGL: indev_drv...");
  static lv_indev_drv_t indev_drv;
  lv_indev_drv_init(&indev_drv);
  indev_drv.type = LV_INDEV_TYPE_POINTER;
  indev_drv.read_cb = my_touchpad_read;
  lv_indev_drv_register(&indev_drv);
  dbg.println("LVGL: done.");
}
void setupTimer() {
  morseTimer = timerBegin(1000000);
  timerAttachInterrupt(morseTimer, &onMorseTimer);
  timerAlarm(morseTimer, 1000, true, 0);  // 1 ms tick
}
// ============================================================================
// LVGL CALLBACKS
// ============================================================================
void my_disp_flush(lv_disp_drv_t *disp, const lv_area_t *area, lv_color_t *color_p) {
  uint32_t w = area->x2 - area->x1 + 1;
  uint32_t h = area->y2 - area->y1 + 1;
  tft.startWrite();
  tft.setAddrWindow(area->x1, area->y1, w, h);
  tft.pushColors((uint16_t *)&color_p->full, w * h, true);
  tft.endWrite();
  lv_disp_flush_ready(disp);
}

// [FIX-5] Touch con XPT2046_Touchscreen (Stoffregen) su VSPI
// Calibrazione: x_min=220 x_max=3730 y_min=387 y_max=3763
void my_touchpad_read(lv_indev_drv_t *indev_driver, lv_indev_data_t *data) {
  if (touchscreen.tirqTouched() && touchscreen.touched()) {
    TS_Point p = touchscreen.getPoint();
    // Mappa coordinate raw pixel schermo 320x240
    int screenX = map(p.x, touch_x_min, touch_x_max, 0, screenWidth);
    int screenY = map(p.y, touch_y_min, touch_y_max, 0, screenHeight);
    data->point.x = constrain(screenX, 0, screenWidth - 1);
    data->point.y = constrain(screenY, 0, screenHeight - 1);
    data->state = LV_INDEV_STATE_PR;
  } else {
    data->state = LV_INDEV_STATE_REL;
  }
}

// ============================================================================
// UI CREATION
// ============================================================================
void createUI() {
  tabview = lv_tabview_create(lv_scr_act(), LV_DIR_TOP, 25);
  tabMorse1 = lv_tabview_add_tab(tabview, "Morse 1");
  tabMorse2 = lv_tabview_add_tab(tabview, "Morse 2");
  tabSD = lv_tabview_add_tab(tabview, "SD");
  tabSettings = lv_tabview_add_tab(tabview, "Settings");
  tabNet = lv_tabview_add_tab(tabview, "NET");
  lv_obj_clear_flag(tabMorse1, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_clear_flag(tabMorse2, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_pad_all(tabMorse1, 0, 0);
  lv_obj_set_style_pad_all(tabMorse2, 0, 0);
  createTabMorse1();
  createTabMorse2();
  createTabSD();
  createTabSettings();
  wifiStaCreateNet(tabNet, TITLE.c_str(), VERSION.c_str());
}

void createCommonControls(lv_obj_t *parent,
                          lv_obj_t **lblWpm, lv_obj_t **lblVol, lv_obj_t **lblFreq,
                          lv_obj_t **outLedTx, lv_obj_t **outBtnIambic) {
  const int topY = 5;
  const int btnSz = 22;
  const int gap = 3;

  // WPM
  btnWpmDown = lv_btn_create(parent);
  lv_obj_set_size(btnWpmDown, btnSz, btnSz);
  lv_obj_set_pos(btnWpmDown, 20, topY);
  lv_obj_clear_flag(btnWpmDown, LV_OBJ_FLAG_SCROLLABLE);
  lv_label_set_text(lv_label_create(btnWpmDown), "-");
  lv_obj_center(lv_obj_get_child(btnWpmDown, 0));
  lv_obj_add_event_cb(btnWpmDown, onWpmDown, LV_EVENT_CLICKED, NULL);

  btnWpmUp = lv_btn_create(parent);
  lv_obj_set_size(btnWpmUp, btnSz, btnSz);
  lv_obj_align_to(btnWpmUp, btnWpmDown, LV_ALIGN_OUT_RIGHT_MID, gap, 0);
  lv_obj_clear_flag(btnWpmUp, LV_OBJ_FLAG_SCROLLABLE);
  lv_label_set_text(lv_label_create(btnWpmUp), "+");
  lv_obj_center(lv_obj_get_child(btnWpmUp, 0));
  lv_obj_add_event_cb(btnWpmUp, onWpmUp, LV_EVENT_CLICKED, NULL);

  *lblWpm = lv_label_create(parent);
  lv_label_set_text_fmt(*lblWpm, "WPM:%d", wpm);
  lv_obj_set_style_text_font(*lblWpm, &lv_font_montserrat_12, 0);
  lv_obj_align_to(*lblWpm, btnWpmDown, LV_ALIGN_OUT_BOTTOM_MID, btnSz / 2, 1);

  // VOL
  btnVolDown = lv_btn_create(parent);
  lv_obj_set_size(btnVolDown, btnSz, btnSz);
  lv_obj_set_pos(btnVolDown, 95, topY);
  lv_obj_clear_flag(btnVolDown, LV_OBJ_FLAG_SCROLLABLE);
  lv_label_set_text(lv_label_create(btnVolDown), "-");
  lv_obj_center(lv_obj_get_child(btnVolDown, 0));
  lv_obj_add_event_cb(btnVolDown, onVolDown, LV_EVENT_CLICKED, NULL);

  btnVolUp = lv_btn_create(parent);
  lv_obj_set_size(btnVolUp, btnSz, btnSz);
  lv_obj_align_to(btnVolUp, btnVolDown, LV_ALIGN_OUT_RIGHT_MID, gap, 0);
  lv_obj_clear_flag(btnVolUp, LV_OBJ_FLAG_SCROLLABLE);
  lv_label_set_text(lv_label_create(btnVolUp), "+");
  lv_obj_center(lv_obj_get_child(btnVolUp, 0));
  lv_obj_add_event_cb(btnVolUp, onVolUp, LV_EVENT_CLICKED, NULL);

  *lblVol = lv_label_create(parent);
  if (isMuted)
    lv_label_set_text(*lblVol, "VOL:M");
  else
    lv_label_set_text_fmt(*lblVol, "VOL:%d", volumeUiLevel(volumeLevel));
  lv_obj_set_style_text_font(*lblVol, &lv_font_montserrat_12, 0);
  lv_obj_align_to(*lblVol, btnVolDown, LV_ALIGN_OUT_BOTTOM_MID, btnSz / 2, 1);

  // FREQ
  btnFreqDown = lv_btn_create(parent);
  lv_obj_set_size(btnFreqDown, btnSz, btnSz);
  lv_obj_set_pos(btnFreqDown, 165, topY);
  lv_obj_clear_flag(btnFreqDown, LV_OBJ_FLAG_SCROLLABLE);
  lv_label_set_text(lv_label_create(btnFreqDown), "-");
  lv_obj_center(lv_obj_get_child(btnFreqDown, 0));
  lv_obj_add_event_cb(btnFreqDown, onFreqDown, LV_EVENT_CLICKED, NULL);

  btnFreqUp = lv_btn_create(parent);
  lv_obj_set_size(btnFreqUp, btnSz, btnSz);
  lv_obj_align_to(btnFreqUp, btnFreqDown, LV_ALIGN_OUT_RIGHT_MID, gap, 0);
  lv_obj_clear_flag(btnFreqUp, LV_OBJ_FLAG_SCROLLABLE);
  lv_label_set_text(lv_label_create(btnFreqUp), "+");
  lv_obj_center(lv_obj_get_child(btnFreqUp, 0));
  lv_obj_add_event_cb(btnFreqUp, onFreqUp, LV_EVENT_CLICKED, NULL);

  *lblFreq = lv_label_create(parent);
  lv_label_set_text_fmt(*lblFreq, "FRQ:%d", audioTone);
  lv_obj_set_style_text_font(*lblFreq, &lv_font_montserrat_12, 0);
  lv_obj_align_to(*lblFreq, btnFreqDown, LV_ALIGN_OUT_BOTTOM_MID, btnSz / 2, 1);

  // TX LED
  lv_obj_t *newLed = lv_obj_create(parent);
  lv_obj_set_size(newLed, 16, 16);
  lv_obj_set_pos(newLed, 228, topY + 2);
  lv_obj_set_style_radius(newLed, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_color(newLed, lv_color_hex(0x404040), 0);
  lv_obj_set_style_border_width(newLed, 1, 0);
  lv_obj_set_style_border_color(newLed, lv_color_hex(0x808080), 0);
  lv_obj_set_style_pad_all(newLed, 0, 0);
  lv_obj_clear_flag(newLed, LV_OBJ_FLAG_SCROLLABLE);
  *outLedTx = newLed;
  ledTxCircle = newLed;

  labelTxLed = lv_label_create(parent);
  lv_label_set_text(labelTxLed, "TX");
  lv_obj_set_style_text_color(labelTxLed, lv_color_hex(0x000000), 0);
  lv_obj_set_style_text_font(labelTxLed, &lv_font_montserrat_12, 0);
  lv_obj_set_pos(labelTxLed, 228, topY + 23);

  // IAMBIC MODE button
  lv_obj_t *newIambic = lv_btn_create(parent);
  lv_obj_set_size(newIambic, 60, 22);
  lv_obj_set_pos(newIambic, 252, topY);
  lv_obj_clear_flag(newIambic, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_t *labelIambic = lv_label_create(newIambic);
  lv_label_set_text(labelIambic, "IAMB-B");
  lv_obj_set_style_text_font(labelIambic, &lv_font_montserrat_12, 0);
  lv_obj_center(labelIambic);
  lv_obj_set_style_bg_color(newIambic, lv_color_hex(0x00AACC), 0);
  lv_obj_add_event_cb(newIambic, onIambicMode, LV_EVENT_CLICKED, NULL);
  *outBtnIambic = newIambic;
  btnIambicMode = newIambic;
  // Label "KEY"
  lv_obj_t *lblKey = lv_label_create(parent);
  lv_label_set_text(lblKey, "KEY");
  lv_obj_set_style_text_color(lblKey, lv_color_hex(0x000000), 0);
  lv_obj_set_style_text_font(lblKey, &lv_font_montserrat_12, 0);
  lv_obj_align_to(lblKey, newIambic, LV_ALIGN_OUT_BOTTOM_MID, 0, 1);
}

void createTabMorse1() {
  createCommonControls(tabMorse1, &labelWpm1, &labelVol1, &labelFreq1, &ledTxCircle1, &btnIambicMode1);

  btnCQ = lv_btn_create(tabMorse1);
  lv_obj_set_size(btnCQ, 70, 28);
  lv_obj_set_pos(btnCQ, 6, 52);
  lv_obj_clear_flag(btnCQ, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_t *lCQ = lv_label_create(btnCQ);
  lv_label_set_text(lCQ, "CQ");
  lv_obj_set_style_text_font(lCQ, &lv_font_montserrat_14, 0);
  lv_obj_center(lCQ);
  lv_obj_add_event_cb(btnCQ, onCQ, LV_EVENT_PRESSED, NULL);
  lv_obj_add_event_cb(btnCQ, onCQ, LV_EVENT_RELEASED, NULL);

  btnName = lv_btn_create(tabMorse1);
  lv_obj_set_size(btnName, 70, 28);
  lv_obj_set_pos(btnName, 81, 52);
  lv_obj_clear_flag(btnName, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_t *lN = lv_label_create(btnName);
  lv_label_set_text(lN, "NAME");
  lv_obj_set_style_text_font(lN, &lv_font_montserrat_14, 0);
  lv_obj_center(lN);
  lv_obj_add_event_cb(btnName, onName, LV_EVENT_PRESSED, NULL);
  lv_obj_add_event_cb(btnName, onName, LV_EVENT_RELEASED, NULL);

  btnAntRig = lv_btn_create(tabMorse1);
  lv_obj_set_size(btnAntRig, 70, 28);
  lv_obj_set_pos(btnAntRig, 156, 52);
  lv_obj_clear_flag(btnAntRig, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_t *lAR = lv_label_create(btnAntRig);
  lv_label_set_text(lAR, "ANT/RIG");
  lv_obj_set_style_text_font(lAR, &lv_font_montserrat_14, 0);
  lv_obj_center(lAR);
  lv_obj_add_event_cb(btnAntRig, onAntRig, LV_EVENT_PRESSED, NULL);
  lv_obj_add_event_cb(btnAntRig, onAntRig, LV_EVENT_RELEASED, NULL);

  btnClear = lv_btn_create(tabMorse1);
  lv_obj_set_size(btnClear, 70, 28);
  lv_obj_set_pos(btnClear, 231, 52);
  lv_obj_clear_flag(btnClear, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_t *lCl = lv_label_create(btnClear);
  lv_label_set_text(lCl, "CLEAR");
  lv_obj_set_style_text_font(lCl, &lv_font_montserrat_14, 0);
  lv_obj_center(lCl);
  lv_obj_add_event_cb(btnClear, onClear, LV_EVENT_CLICKED, NULL);

  btnQth = lv_btn_create(tabMorse1);
  lv_obj_set_size(btnQth, 70, 28);
  lv_obj_set_pos(btnQth, 6, 84);
  lv_obj_clear_flag(btnQth, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_t *lQ = lv_label_create(btnQth);
  lv_label_set_text(lQ, "QTH");
  lv_obj_set_style_text_font(lQ, &lv_font_montserrat_14, 0);
  lv_obj_center(lQ);
  lv_obj_add_event_cb(btnQth, onQth, LV_EVENT_PRESSED, NULL);
  lv_obj_add_event_cb(btnQth, onQth, LV_EVENT_RELEASED, NULL);

  btnRst = lv_btn_create(tabMorse1);
  lv_obj_set_size(btnRst, 70, 28);
  lv_obj_set_pos(btnRst, 81, 84);
  lv_obj_clear_flag(btnRst, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_t *lR = lv_label_create(btnRst);
  lv_label_set_text(lR, "RST");
  lv_obj_set_style_text_font(lR, &lv_font_montserrat_14, 0);
  lv_obj_center(lR);
  lv_obj_add_event_cb(btnRst, onRst, LV_EVENT_PRESSED, NULL);
  lv_obj_add_event_cb(btnRst, onRst, LV_EVENT_RELEASED, NULL);

  btnTest = lv_btn_create(tabMorse1);
  lv_obj_set_size(btnTest, 70, 28);
  lv_obj_set_pos(btnTest, 156, 84);
  lv_obj_clear_flag(btnTest, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_t *lT = lv_label_create(btnTest);
  lv_label_set_text(lT, "TEST");
  lv_obj_set_style_text_font(lT, &lv_font_montserrat_14, 0);
  lv_obj_center(lT);
  lv_obj_add_event_cb(btnTest, onTest, LV_EVENT_PRESSED, NULL);
  lv_obj_add_event_cb(btnTest, onTest, LV_EVENT_RELEASED, NULL);

  btnKeyerMode = lv_btn_create(tabMorse1);
  lv_obj_set_size(btnKeyerMode, 70, 28);
  lv_obj_set_pos(btnKeyerMode, 231, 84);
  lv_obj_clear_flag(btnKeyerMode, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_t *lKM = lv_label_create(btnKeyerMode);
  lv_label_set_text(lKM, "KEYER");
  lv_obj_set_style_text_font(lKM, &lv_font_montserrat_14, 0);
  lv_obj_center(lKM);
  lv_obj_set_style_bg_color(btnKeyerMode, lv_color_hex(0xCCCC00), 0);
  lv_obj_add_event_cb(btnKeyerMode, onKeyerMode, LV_EVENT_CLICKED, NULL);

  createLogAreas(tabMorse1);
}

void createTabMorse2() {
  createCommonControls(tabMorse2, &labelWpm2, &labelVol2, &labelFreq2, &ledTxCircle2, &btnIambicMode2);

  btnRatio = lv_btn_create(tabMorse2);
  lv_obj_set_size(btnRatio, 70, 28);
  lv_obj_set_pos(btnRatio, 6, 52);
  lv_obj_t *lRa = lv_label_create(btnRatio);
  lv_label_set_text(lRa, "RATIO");
  lv_obj_center(lRa);
  lv_obj_add_event_cb(btnRatio, onRatio, LV_EVENT_CLICKED, NULL);

  btnWeight = lv_btn_create(tabMorse2);
  lv_obj_set_size(btnWeight, 70, 28);
  lv_obj_set_pos(btnWeight, 81, 52);
  lv_obj_t *lWe = lv_label_create(btnWeight);
  lv_label_set_text(lWe, "WEIGHT");
  lv_obj_center(lWe);
  lv_obj_add_event_cb(btnWeight, onWeight, LV_EVENT_CLICKED, NULL);

  btnTune = lv_btn_create(tabMorse2);
  lv_obj_set_size(btnTune, 70, 28);
  lv_obj_set_pos(btnTune, 156, 52);
  lv_obj_t *lTu = lv_label_create(btnTune);
  lv_label_set_text(lTu, "TUNE");
  lv_obj_center(lTu);
  lv_obj_add_event_cb(btnTune, onTune, LV_EVENT_CLICKED, NULL);

  btnMacro = lv_btn_create(tabMorse2);
  lv_obj_set_size(btnMacro, 70, 28);
  lv_obj_set_pos(btnMacro, 231, 52);
  lv_obj_t *lMa = lv_label_create(btnMacro);
  lv_label_set_text(lMa, "MACRO");
  lv_obj_center(lMa);
  lv_obj_add_event_cb(btnMacro, onMacro, LV_EVENT_PRESSED, NULL);
  lv_obj_add_event_cb(btnMacro, onMacro, LV_EVENT_RELEASED, NULL);

  btnPadRev = lv_btn_create(tabMorse2);
  lv_obj_set_size(btnPadRev, 70, 28);
  lv_obj_set_pos(btnPadRev, 6, 84);
  lv_obj_t *lPR = lv_label_create(btnPadRev);
  lv_label_set_text(lPR, "PAD.REV");
  lv_obj_center(lPR);
  lv_obj_add_event_cb(btnPadRev, onPadRev, LV_EVENT_CLICKED, NULL);

  btnBeacon = lv_btn_create(tabMorse2);
  lv_obj_set_size(btnBeacon, 70, 28);
  lv_obj_set_pos(btnBeacon, 81, 84);
  lv_obj_t *lBe = lv_label_create(btnBeacon);
  lv_label_set_text(lBe, "BEACON");
  lv_obj_center(lBe);
  lv_obj_add_event_cb(btnBeacon, onBeacon, LV_EVENT_PRESSED, NULL);
  lv_obj_add_event_cb(btnBeacon, onBeacon, LV_EVENT_RELEASED, NULL);

  btnContest = lv_btn_create(tabMorse2);
  lv_obj_set_size(btnContest, 70, 28);
  lv_obj_set_pos(btnContest, 156, 84);
  lv_obj_t *lCo = lv_label_create(btnContest);
  lv_label_set_text(lCo, "CONTEST");
  lv_obj_center(lCo);
  lv_obj_add_event_cb(btnContest, onContest, LV_EVENT_PRESSED, NULL);
  lv_obj_add_event_cb(btnContest, onContest, LV_EVENT_RELEASED, NULL);

  btnStop = lv_btn_create(tabMorse2);
  lv_obj_set_size(btnStop, 70, 28);
  lv_obj_set_pos(btnStop, 231, 84);
  lv_obj_set_style_bg_color(btnStop, lv_color_hex(0xFF0000), 0);
  lv_obj_t *lSt = lv_label_create(btnStop);
  lv_label_set_text(lSt, "STOP");
  lv_obj_center(lSt);
  lv_obj_add_event_cb(btnStop, onStop, LV_EVENT_CLICKED, NULL);

  createLogAreas(tabMorse2);
}

void createLogAreas(lv_obj_t *parent) {
  bool isTab1 = (parent == tabMorse1);

  lv_obj_t *logBg = lv_obj_create(parent);
  lv_obj_set_size(logBg, 320, 50);
  lv_obj_set_pos(logBg, 0, 116);
  lv_obj_set_style_bg_color(logBg, lv_color_hex(0x000000), 0);
  lv_obj_set_style_border_width(logBg, 0, 0);
  lv_obj_set_style_pad_all(logBg, 0, 0);
  lv_obj_clear_flag(logBg, LV_OBJ_FLAG_SCROLLABLE);

  lv_obj_t *lLog1 = lv_label_create(logBg);
  lv_label_set_text(lLog1, "");
  lv_obj_set_pos(lLog1, 2, 2);
  lv_obj_set_style_text_color(lLog1, lv_color_hex(0xFFFFFF), 0);
  lv_obj_set_style_text_font(lLog1, &lv_font_montserrat_12, 0);
  lv_label_set_long_mode(lLog1, LV_LABEL_LONG_CLIP);
  lv_obj_set_width(lLog1, 316);
  lv_obj_set_style_text_align(lLog1, LV_TEXT_ALIGN_RIGHT, 0);

  lv_obj_t *lLog2 = lv_label_create(logBg);
  lv_label_set_text(lLog2, "");
  lv_obj_set_pos(lLog2, 2, 23);
  lv_obj_set_style_text_color(lLog2, lv_color_hex(0xFFFFFF), 0);
  lv_obj_set_style_text_font(lLog2, &lv_font_montserrat_12, 0);
  lv_label_set_long_mode(lLog2, LV_LABEL_LONG_CLIP);
  lv_obj_set_width(lLog2, 316);
  lv_obj_set_style_text_align(lLog2, LV_TEXT_ALIGN_RIGHT, 0);

  lv_obj_t *txBg = lv_obj_create(parent);
  lv_obj_set_size(txBg, 320, 35);
  lv_obj_set_pos(txBg, 0, 170);
  lv_obj_set_style_bg_color(txBg, lv_color_hex(0x0000FF), 0);
  lv_obj_set_style_border_width(txBg, 0, 0);
  lv_obj_set_style_pad_all(txBg, 0, 0);
  lv_obj_clear_flag(txBg, LV_OBJ_FLAG_SCROLLABLE);

  lv_obj_t *lTx = lv_label_create(txBg);
  lv_label_set_text(lTx, "Ready");
  lv_obj_set_pos(lTx, 0, 5);
  lv_obj_set_style_text_color(lTx, lv_color_hex(0xFFFF00), 0);
  lv_obj_set_style_text_font(lTx, &lv_font_montserrat_16, 0);
  lv_label_set_long_mode(lTx, LV_LABEL_LONG_CLIP);
  lv_obj_set_width(lTx, 316);
  lv_obj_set_style_text_align(lTx, LV_TEXT_ALIGN_RIGHT, 0);

  if (isTab1) {
    labelLog1_t1 = lLog1;
    labelLog2_t1 = lLog2;
    labelTx_t1 = lTx;
  } else {
    labelLog1_t2 = lLog1;
    labelLog2_t2 = lLog2;
    labelTx_t2 = lTx;
  }
  labelLog1 = lLog1;
  labelLog2 = lLog2;
  labelTx = lTx;
}

void createTabSD() {
  // Sfondo scuro + rimuovi padding LVGL (default ~8px che taglia a destra)
  lv_obj_set_style_bg_color(tabSD, lv_color_hex(0x0A0A1A), 0);
  lv_obj_set_style_bg_opa(tabSD, LV_OPA_COVER, 0);
  lv_obj_set_style_pad_all(tabSD, 0, 0);
  lv_obj_set_style_pad_top(tabSD, 2, 0);
  lv_obj_clear_flag(tabSD, LV_OBJ_FLAG_SCROLLABLE);

  // Area utile: 320 x 215px (tab strip = 25px)
  // Layout:
  //   Y=2   H=16  info file  (nome + lunghezza)
  //   Y=18  H=16  info audio (freq + vol)
  //   Y=36  H=2   separatore
  //   Y=40  H=68  zona testo
  //   Y=112 H=28  speed bar  (SPD-  WPM  SPD+)
  //   Y=144 H=34  bottoni    (PLAY  PAUSE  STOP)
  //   FILE button: alto destra Y=2

  // Info file
  lv_obj_t *lblF = lv_label_create(tabSD);
  lv_label_set_text(lblF, "No file");
  lv_obj_set_pos(lblF, 4, 2);
  lv_obj_set_style_text_font(lblF, &lv_font_montserrat_12, 0);
  lv_obj_set_style_text_color(lblF, lv_color_hex(0xFFFF00), 0);
  lv_label_set_long_mode(lblF, LV_LABEL_LONG_CLIP);
  lv_obj_set_width(lblF, 244);
  lblSdFile = lblF;

  // Info audio
  lv_obj_t *lblI = lv_label_create(tabSD);
  lv_label_set_text(lblI, "Freq:--- Vol:---");
  lv_obj_set_pos(lblI, 4, 18);
  lv_obj_set_style_text_font(lblI, &lv_font_montserrat_12, 0);
  lv_obj_set_style_text_color(lblI, lv_color_hex(0x00FFFF), 0);
  lblSdInfo = lblI;

  // Bottone FILE (alto destra, 4px dal bordo)
  lv_obj_t *btnFile = lv_btn_create(tabSD);
  lv_obj_set_size(btnFile, 58, 30);
  lv_obj_set_pos(btnFile, 258, 2);
  lv_obj_set_style_bg_color(btnFile, lv_color_hex(0x0055AA), 0);
  lv_obj_set_style_radius(btnFile, 4, 0);
  lv_obj_t *lbf = lv_label_create(btnFile);
  lv_label_set_text(lbf, "FILE");
  lv_obj_set_style_text_font(lbf, &lv_font_montserrat_12, 0);
  lv_obj_set_style_text_color(lbf, lv_color_hex(0xFFFFFF), 0);
  lv_obj_center(lbf);
  lv_obj_add_event_cb(
    btnFile, [](lv_event_t *e) {
      sdOpenFilePopup();
    },
    LV_EVENT_CLICKED, NULL);

  // Separatore
  lv_obj_t *sep = lv_obj_create(tabSD);
  lv_obj_set_size(sep, 318, 2);
  lv_obj_set_pos(sep, 0, 36);
  lv_obj_set_style_bg_color(sep, lv_color_hex(0x334455), 0);
  lv_obj_set_style_border_width(sep, 0, 0);
  lv_obj_set_style_pad_all(sep, 0, 0);

  // Zona testo: 5 label fisse su tab SD
  // Niente container, niente WRAP, niente scroll.
  // 5 righe a Y fisso, LV_LABEL_LONG_CLIP, larghezza 316px.
  // sdLoadFile calcola le righe e le scrive direttamente.
  for (int r = 0; r < 5; r++) {
    lv_obj_t *lr = lv_label_create(tabSD);
    lv_label_set_text(lr, "");
    lv_obj_set_pos(lr, 2, 42 + r * 14);
    lv_obj_set_style_text_font(lr, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lr, lv_color_hex(0xDDDDDD), 0);
    lv_label_set_long_mode(lr, LV_LABEL_LONG_CLIP);
    lv_obj_set_width(lr, 316);
    lblSdRow[r] = lr;
  }
  lblSdText = lblSdRow[0];  // compatibilita

  // Speed bar
  lv_obj_t *btnSpM = lv_btn_create(tabSD);
  lv_obj_set_size(btnSpM, 72, 26);
  lv_obj_set_pos(btnSpM, 2, 112);
  lv_obj_set_style_bg_color(btnSpM, lv_color_hex(0x003388), 0);
  lv_obj_set_style_radius(btnSpM, 4, 0);
  lv_obj_t *lSpM = lv_label_create(btnSpM);
  lv_label_set_text(lSpM, "SPD -");
  lv_obj_set_style_text_font(lSpM, &lv_font_montserrat_12, 0);
  lv_obj_set_style_text_color(lSpM, lv_color_hex(0xFFFFFF), 0);
  lv_obj_center(lSpM);
  lv_obj_add_event_cb(
    btnSpM, [](lv_event_t *e) {
      LOCK();
      if (wpm > 5) {
        wpm--;
        calculateMorseTiming();
      }
      UNLOCK();
      sdUpdateWpmLabel();
    },
    LV_EVENT_CLICKED, NULL);

  lv_obj_t *lWpm = lv_label_create(tabSD);
  lv_obj_set_pos(lWpm, 78, 116);
  lv_obj_set_style_text_font(lWpm, &lv_font_montserrat_14, 0);
  lv_obj_set_style_text_color(lWpm, lv_color_hex(0xFFFF00), 0);  // giallo ben visibile su scuro
  lv_obj_set_width(lWpm, 162);
  lv_obj_set_style_text_align(lWpm, LV_TEXT_ALIGN_CENTER, 0);
  lv_label_set_text(lWpm, "20 WPM");
  lblSdWpm = lWpm;

  lv_obj_t *btnSpP = lv_btn_create(tabSD);
  lv_obj_set_size(btnSpP, 72, 26);
  lv_obj_set_pos(btnSpP, 244, 112);
  lv_obj_set_style_bg_color(btnSpP, lv_color_hex(0x003388), 0);
  lv_obj_set_style_radius(btnSpP, 4, 0);
  lv_obj_t *lSpP = lv_label_create(btnSpP);
  lv_label_set_text(lSpP, "SPD +");
  lv_obj_set_style_text_font(lSpP, &lv_font_montserrat_12, 0);
  lv_obj_set_style_text_color(lSpP, lv_color_hex(0xFFFFFF), 0);
  lv_obj_center(lSpP);
  lv_obj_add_event_cb(
    btnSpP, [](lv_event_t *e) {
      LOCK();
      if (wpm < 35) {
        wpm++;
        calculateMorseTiming();
      }
      UNLOCK();
      sdUpdateWpmLabel();
    },
    LV_EVENT_CLICKED, NULL);

  // Play / Pause / Stop
  // Tre bottoni uguali: larghezza (318-6)/3 = 104px, gap 3px
  lv_obj_t *bPlay = lv_btn_create(tabSD);
  lv_obj_set_size(bPlay, 100, 34);
  lv_obj_set_pos(bPlay, 2, 144);
  lv_obj_set_style_bg_color(bPlay, lv_color_hex(0x007700), 0);
  lv_obj_set_style_radius(bPlay, 4, 0);
  lv_obj_t *lPlay = lv_label_create(bPlay);
  lv_label_set_text(lPlay, LV_SYMBOL_PLAY " PLAY");
  lv_obj_set_style_text_font(lPlay, &lv_font_montserrat_12, 0);
  lv_obj_set_style_text_color(lPlay, lv_color_hex(0xFFFFFF), 0);
  lv_obj_center(lPlay);
  lv_obj_add_event_cb(
    bPlay, [](lv_event_t *e) {
      LOCK();
      if (adminSdBusy || callMode || sdText.length() == 0 || sdState == SD_PLAYING) { UNLOCK(); return; }
      if (sdState == SD_PAUSED) {
        sdState = SD_PLAYING;
      } else {
        sdCharIndex = 0;
        sdState = SD_PLAYING;
      }
      UNLOCK();
      sdUpdateButtons();
    },
    LV_EVENT_CLICKED, NULL);
  btnSdPlay = bPlay;

  lv_obj_t *bPause = lv_btn_create(tabSD);
  lv_obj_set_size(bPause, 100, 34);
  lv_obj_set_pos(bPause, 109, 144);
  lv_obj_set_style_bg_color(bPause, lv_color_hex(0x664400), 0);
  lv_obj_set_style_radius(bPause, 4, 0);
  lv_obj_t *lPause = lv_label_create(bPause);
  lv_label_set_text(lPause, LV_SYMBOL_PAUSE " PAUSE");
  lv_obj_set_style_text_font(lPause, &lv_font_montserrat_12, 0);
  lv_obj_set_style_text_color(lPause, lv_color_hex(0xFFFFFF), 0);
  lv_obj_center(lPause);
  lv_obj_add_event_cb(
    bPause, [](lv_event_t *e) {
      if (sdState == SD_PLAYING) {
        sdState = SD_PAUSED;
        sdUpdateButtons();
      } else if (sdState == SD_PAUSED) {
        sdState = SD_PLAYING;
        sdUpdateButtons();
      }
    },
    LV_EVENT_CLICKED, NULL);
  btnSdPause = bPause;

  lv_obj_t *bStop = lv_btn_create(tabSD);
  lv_obj_set_size(bStop, 100, 34);
  lv_obj_set_pos(bStop, 216, 144);
  lv_obj_set_style_bg_color(bStop, lv_color_hex(0x770000), 0);
  lv_obj_set_style_radius(bStop, 4, 0);
  lv_obj_t *lStop = lv_label_create(bStop);
  lv_label_set_text(lStop, LV_SYMBOL_STOP " STOP");
  lv_obj_set_style_text_font(lStop, &lv_font_montserrat_12, 0);
  lv_obj_set_style_text_color(lStop, lv_color_hex(0xFFFFFF), 0);
  lv_obj_center(lStop);
  lv_obj_add_event_cb(
    bStop, [](lv_event_t *e) {
      if (sdState != SD_IDLE) {
        LOCK();
        buffer = "";
        stopRequested = true;
        UNLOCK();
        sdCharIndex = 0;
        sdState = SD_IDLE;
        sdUpdateButtons();
      }
    },
    LV_EVENT_CLICKED, NULL);
  btnSdStop = bStop;
  QsoLocal::addButton(tabSD);
  Trainer::addButton(tabSD);

  sdUpdateWpmLabel();
  sdUpdateInfoLabel();
  sdUpdateButtons();
  if (sdAvailable) sdScanFiles();
}

// ============================================================================
// SD PLAYER - funzioni
// ============================================================================
// Scansione file .txt sulla SD
bool sdScanFiles() {
  if (!sdAvailable) return false;
  const SdLock lock(false);
  if (!lock) return false;
  File root = SD.open("/");
  if (!root) {
    dbg.println("SD: impossibile aprire /");
    return false;
  }
  sdFileCount = 0;
  File f = root.openNextFile();
  while (f && sdFileCount < SD_MAX_FILES) {
    if (!f.isDirectory()) {
      String rawName = f.name();
      dbg.printf("SD scan: [%s]\n", rawName.c_str());
      String nm = rawName;
      nm.toUpperCase();
      if (nm.endsWith(".TXT")) {
        String clean = rawName.startsWith("/") ? rawName.substring(1) : rawName;
        sdFileList[sdFileCount] = clean;
        sdFileCount++;

      }
    }
    f.close();
    f = root.openNextFile();
  }
  if (f) f.close();
  root.close();
  dbg.printf("SD: trovati %d file\n", sdFileCount);
  return true;
}

void WebManage::txtListChanged() { sdTxtListDirty.store(true); }

// Read only the selected TXT, preserving the proven root iteration path.
static const char *sdReadSelected(const String &name) {
  const SdLock lock(false);
  if (!lock || adminSdBusy) return "SD busy; retry";
  File root = SD.open("/");
  if (!root) return "SD read failed";
  const char *error = "File missing";
  for (File f = root.openNextFile(); f; f = root.openNextFile()) {
    String raw = f.name();
    if (raw.startsWith("/")) raw.remove(0, 1);
    if (!f.isDirectory() && raw.equalsIgnoreCase(name)) {
      const size_t size = f.size();
      constexpr uint32_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
      constexpr size_t reserve = 12 * 1024;
      if (!size) error = "File empty";
      else if (size > Storage760::MaxUpload) error = "TXT exceeds 64 KiB";
      else if (heap_caps_get_free_size(caps) < size + 1 + reserve ||
               heap_caps_get_largest_free_block(caps) < size + 1 ||
               !sdText.reserve(size)) error = "Not enough RAM for TXT";
      else {
        error = nullptr;
        bool space = true;
        for (size_t i = 0; i < size; ++i) {
          const int c = f.read();
          if (c < 0) { error = "Incomplete TXT read"; break; }
          const char ch = c == '\n' || c == '\r' ? ' ' :
              c >= 32 && c <= 126 ? char(toupper(c)) : 0;
          if (!ch || (ch == ' ' && space)) continue;
          if (!sdText.concat(ch)) { error = "Not enough RAM for TXT"; break; }
          space = ch == ' ';
        }
        sdText.trim();
        if (!sdText.length() && !error) error = "No playable text";
      }
      f.close();
      break;
    }
    f.close();
  }
  root.close();
  return error;
}
void sdLoadFile(String filename) {
  if (sdState != SD_IDLE) return;
  const String clean = filename.startsWith("/") ? filename.substring(1) : filename;
  sdText = String();
  sdFileName = String();
  sdCharIndex = 0;
  const char *error = !sdAvailable ? "SD card unavailable" : sdReadSelected(clean);
  if (error) {
    sdText = String();
    sdUpdateFileLabel();
    sdUpdateButtons();
    for (int r = 0; r < 5; r++)
      if (lblSdRow[r]) lv_label_set_text(lblSdRow[r], r == 0 ? error : "");
    dbg.printf("SD: %s\n", error);
    return;
  }
  sdFileName = clean;
  sdUpdateFileLabel();
  sdUpdateInfoLabel();

  // Scrivi 5 righe nella finestra testo
  const int ROWW = 50;
  int pos = 0, textLen = sdText.length();
  for (int r = 0; r < 5; r++) {
    if (!lblSdRow[r]) continue;
    if (pos >= textLen) {
      lv_label_set_text(lblSdRow[r], "");
      continue;
    }
    int end2 = pos + ROWW;
    if (end2 >= textLen) end2 = textLen;
    else {
      int sp = sdText.lastIndexOf(' ', end2);
      if (sp > pos) end2 = sp;
    }
    String row = sdText.substring(pos, end2);
    row.trim();
    lv_label_set_text(lblSdRow[r], row.c_str());
    pos = end2;
    while (pos < textLen && sdText[pos] == ' ') pos++;
  }
  sdUpdateButtons();
  dbg.println("sdLoadFile: OK");
}

// Popup lista file
void sdOpenFilePopup() {
  if (sdPopup) return;
  if (adminSdBusy || sdState != SD_IDLE) {
    if (lblSdFile) lv_label_set_text(lblSdFile, adminSdBusy ? "SD busy" : "Stop playback first");
    return;
  }
  if (!sdAvailable) {
    // Popup errore SD
    lv_obj_t *pop = lv_obj_create(lv_scr_act());
    lv_obj_set_size(pop, 260, 100);
    lv_obj_align(pop, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_bg_color(pop, lv_color_hex(0x1A0000), 0);
    lv_obj_t *lb = lv_label_create(pop);
    lv_label_set_text(lb, "SD card unavailable");
    lv_obj_set_style_text_color(lb, lv_color_hex(0xFF4444), 0);
    lv_obj_center(lb);
    lv_obj_t *bc = lv_btn_create(pop);
    lv_obj_set_size(bc, 80, 28);
    lv_obj_align(bc, LV_ALIGN_BOTTOM_MID, 0, -6);
    lv_obj_t *bl = lv_label_create(bc);
    lv_label_set_text(bl, "CLOSE");
    lv_obj_center(bl);
    lv_obj_add_event_cb(
      bc, [](lv_event_t *e) {
        sdCloseFilePopup();
      },
      LV_EVENT_CLICKED, NULL);
    sdPopup = pop;
    return;
  }
  const bool changed = sdTxtListDirty.exchange(false);
  if ((changed || sdFileCount == 0) && !sdScanFiles()) {
    sdTxtListDirty.store(true);
    if (lblSdFile) lv_label_set_text(lblSdFile, "SD busy or read failed");
    return;
  }

  // Popup fullscreen lista file
  lv_obj_t *pop = lv_obj_create(lv_scr_act());
  lv_obj_set_size(pop, 300, 210);
  lv_obj_align(pop, LV_ALIGN_CENTER, 0, 0);
  lv_obj_set_style_bg_color(pop, lv_color_hex(0x0A0A2A), 0);
  lv_obj_set_style_bg_opa(pop, LV_OPA_COVER, 0);
  lv_obj_set_style_border_color(pop, lv_color_hex(0x0066CC), 0);
  lv_obj_set_style_border_width(pop, 2, 0);
  lv_obj_set_style_pad_all(pop, 6, 0);
  lv_obj_clear_flag(pop, LV_OBJ_FLAG_SCROLLABLE);
  sdPopup = pop;

  // Titolo
  lv_obj_t *lTitle = lv_label_create(pop);
  lv_label_set_text(lTitle, "Select SD file");
  lv_obj_set_style_text_color(lTitle, lv_color_hex(0xFFFF00), 0);
  lv_obj_set_style_text_font(lTitle, &lv_font_montserrat_12, 0);
  lv_obj_align(lTitle, LV_ALIGN_TOP_MID, 0, 2);

  // Lista file con sfondo scorrevole
  lv_obj_t *listBg = lv_obj_create(pop);
  lv_obj_set_size(listBg, 284, 150);
  lv_obj_set_pos(listBg, 0, 22);
  lv_obj_set_style_bg_color(listBg, lv_color_hex(0x050510), 0);
  lv_obj_set_style_border_width(listBg, 0, 0);
  lv_obj_set_style_pad_all(listBg, 4, 0);
  // Scrollabile verticalmente se molti file
  lv_obj_set_scroll_dir(listBg, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(listBg, LV_SCROLLBAR_MODE_AUTO);
  lv_obj_set_flex_flow(listBg, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(listBg, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

  if (sdFileCount == 0) {
    lv_obj_t *lNone = lv_label_create(listBg);
    lv_label_set_text(lNone, "No TXT files found");
    lv_obj_set_style_text_color(lNone, lv_color_hex(0x888888), 0);
  } else {
    for (int i = 0; i < sdFileCount; i++) {
      lv_obj_t *btn = lv_btn_create(listBg);
      lv_obj_set_size(btn, 272, 26);
      lv_obj_set_style_bg_color(btn, lv_color_hex(0x112244), 0);
      lv_obj_set_style_bg_color(btn, lv_color_hex(0x224488), LV_STATE_PRESSED);
      lv_obj_set_style_border_width(btn, 0, 0);
      lv_obj_set_style_pad_all(btn, 2, 0);
      lv_obj_t *lbtn = lv_label_create(btn);
      lv_label_set_text(lbtn, sdFileList[i].c_str());
      lv_obj_set_style_text_font(lbtn, &lv_font_montserrat_12, 0);
      lv_obj_set_style_text_color(lbtn, lv_color_hex(0xFFFFFF), 0);
      lv_obj_align(lbtn, LV_ALIGN_LEFT_MID, 4, 0);
      // user_data = puntatore alla String nel array globale
      // lv_event_get_current_target() ritorna SEMPRE il btn registrato,
      // anche se il touch fisico finisce sulla label figlia
      lv_obj_set_user_data(btn, (void *)&sdFileList[i]);
      lv_obj_add_event_cb(
        btn, [](lv_event_t *e) {
          lv_obj_t *b = lv_event_get_current_target(e);
          String *fn = (String *)lv_obj_get_user_data(b);
          if (fn) {
            sdLoadFile(*fn);
            sdCloseFilePopup();
          }
        },
        LV_EVENT_CLICKED, NULL);
    }
  }

  // Bottone CLOSE
  lv_obj_t *bClose = lv_btn_create(pop);
  lv_obj_set_size(bClose, 80, 26);
  lv_obj_align(bClose, LV_ALIGN_BOTTOM_MID, 0, -2);
  lv_obj_set_style_bg_color(bClose, lv_color_hex(0x770000), 0);
  lv_obj_t *lClose = lv_label_create(bClose);
  lv_label_set_text(lClose, "CLOSE");
  lv_obj_set_style_text_font(lClose, &lv_font_montserrat_12, 0);
  lv_obj_center(lClose);
  lv_obj_add_event_cb(
    bClose, [](lv_event_t *e) {
      sdCloseFilePopup();
    },
    LV_EVENT_CLICKED, NULL);
}

void sdCloseFilePopup() {
  if (sdPopup) {
    lv_obj_del(sdPopup);
    sdPopup = NULL;
  }
}

// Aggiorna label info file
void sdUpdateFileLabel() {
  if (!lblSdFile) return;
  if (sdFileName.length() == 0) {
    lv_label_set_text(lblSdFile, "No file");
    return;
  }
  String nm = sdFileName;
  if (nm.startsWith("/")) nm = nm.substring(1);
  if ((int)nm.length() > 20) nm = nm.substring(0, 17) + "...";
  char buf[64];
  snprintf(buf, sizeof(buf), "%s  [%u chars]", nm.c_str(), sdText.length());
  lv_label_set_text(lblSdFile, buf);
}

// Aggiorna label info audio (freq + vol dallo sketch principale)
void sdUpdateInfoLabel() {
  if (!lblSdInfo) return;
  // Usa volumeUiLevel() identico a come viene mostrato in Morse1/2
  // volumeLevel=1 VOL4, volumeLevel=4 VOL1 (stessa inversione)
  char buf[40];
  if (isMuted)
    snprintf(buf, sizeof(buf), "Freq:%d Hz  Vol:M", audioTone);
  else
    snprintf(buf, sizeof(buf), "Freq:%d Hz  Vol:%d", audioTone, volumeUiLevel(volumeLevel));
  lv_label_set_text(lblSdInfo, buf);
}

// Aggiorna label WPM
void sdUpdateWpmLabel() {
  if (!lblSdWpm) return;
  char buf[16];
  LOCK();
  int w = wpm;
  UNLOCK();
  snprintf(buf, sizeof(buf), "%d WPM", w);
  lv_label_set_text(lblSdWpm, buf);
}

// Aggiorna colori/stato bottoni
void sdUpdateButtons() {
  if (!btnSdPlay) return;
  // PLAY: verde se idle/paused e testo presente, grigio se playing o no testo
  bool canPlay = (sdText.length() > 0) && (sdState != SD_PLAYING);
  lv_obj_set_style_bg_color(btnSdPlay,
                            canPlay ? lv_color_hex(0x007700) : lv_color_hex(0x333333), 0);

  // PAUSE: giallo se playing, grigio altrimenti
  lv_obj_set_style_bg_color(btnSdPause,
                            (sdState == SD_PLAYING) ? lv_color_hex(0x886600) : (sdState == SD_PAUSED) ? lv_color_hex(0xAA4400)
                                                                                                      : lv_color_hex(0x333333),
                            0);

  // STOP: rosso se playing/paused, grigio se idle
  lv_obj_set_style_bg_color(btnSdStop,
                            (sdState != SD_IDLE) ? lv_color_hex(0x770000) : lv_color_hex(0x333333), 0);
}

// SD Player task chiamato da loop()
// Inietta caratteri nel buffer Morse uno alla volta solo quando il buffer
// vuoto (per non sovrapporre ad altri messaggi).
// La trasmissione avviene tramite morseTask (Core 0) esattamente come i tasti CQ.
void sdPlayerTask() {
  if (sdState != SD_PLAYING) return;
  if (sdText.length() == 0) return;

  // Invia solo se buffer morse completamente vuoto
  LOCK();
  bool busy = (buffer.length() > 0);
  bool bcon = beaconActive;
  bool tuneOn = isTuneMode;
  UNLOCK();
  if (busy || bcon || tuneOn) return;

  if (sdCharIndex >= (int)sdText.length()) {
    sdState = SD_IDLE;
    sdCharIndex = 0;
    sdUpdateButtons();
    dbg.println("SD Player: fine testo");
    return;
  }

  // Invia UN carattere morseTask lo preleva e lo trasmette
  // esattamente come i tasti CQ/NAME ecc.
  char c = sdText.charAt(sdCharIndex);
  LOCK();
  buffer += c;
  isBufferMode = true;  // attiva modalità  buffer come i tasti messaggio
  UNLOCK();
  sdCharIndex++;
}

// ============================================================================
// FARNSWORTH UI - createTabSettings modificato + popup + event handlers
// ============================================================================

void createTabSettings() {
  wifiStaCreateSettings(tabSettings);

  // Pulsante QRSS (in alto a destra, allineato con titolo)
  btnQrss = lv_btn_create(tabSettings);
  lv_obj_set_size(btnQrss, 140, 32);
  lv_obj_set_pos(btnQrss, 160, 5);                                // X=160, Y=5
  lv_obj_set_style_bg_color(btnQrss, lv_color_hex(0x555555), 0);  // grigio = OFF
  lv_obj_t *lQrss = lv_label_create(btnQrss);
  lv_label_set_text(lQrss, "QRSS: OFF");
  lv_obj_set_style_text_font(lQrss, &lv_font_montserrat_12, 0);
  lv_obj_center(lQrss);
  lv_obj_add_event_cb(btnQrss, onQrssToggle, LV_EVENT_CLICKED, NULL);

  // Pulsante K3NG / Winkey toggle
  btnProtocol = lv_btn_create(tabSettings);
  lv_obj_set_size(btnProtocol, 140, 32);
  lv_obj_set_pos(btnProtocol, 10, 50);
  lv_obj_set_style_bg_color(btnProtocol, lv_color_hex(winkeyMode ? 0x0066CC : 0x00AA00), 0);  // verde = K3NG, blu = Winkey
  lv_obj_t *lProt = lv_label_create(btnProtocol);
  lv_label_set_text(lProt, winkeyMode ? "Mode: WINKEY" : "Mode: K3NG");
  lv_obj_set_style_text_font(lProt, &lv_font_montserrat_12, 0);
  lv_obj_center(lProt);
  lv_obj_add_event_cb(btnProtocol, onProtocolToggle, LV_EVENT_CLICKED, NULL);

  // Pulsante calibrazione touch
  lv_obj_t *btnCal = lv_btn_create(tabSettings);
  lv_obj_set_size(btnCal, 140, 32);
  lv_obj_set_pos(btnCal, 160, 50);  // Y=50
  lv_obj_t *lCal = lv_label_create(btnCal);
  lv_label_set_text(lCal, "Calibrate Touch");
  lv_obj_set_style_text_font(lCal, &lv_font_montserrat_12, 0);
  lv_obj_center(lCal);
  lv_obj_add_event_cb(btnCal, onRecalibrate, LV_EVENT_CLICKED, NULL);

  // Pulsante Farnsworth (sotto btnProtocol)
  btnFarnsworth = lv_btn_create(tabSettings);
  lv_obj_set_size(btnFarnsworth, 140, 32);
  lv_obj_set_pos(btnFarnsworth, 10, 90);
  lv_obj_set_style_bg_color(btnFarnsworth, lv_color_hex(0x555555), 0);  // grigio = OFF
  lv_obj_t *lFarn = lv_label_create(btnFarnsworth);
  lv_label_set_text(lFarn, "FARNSW: OFF");
  lv_obj_set_style_text_font(lFarn, &lv_font_montserrat_12, 0);
  lv_obj_center(lFarn);
  lv_obj_add_event_cb(btnFarnsworth, onFarnsworthToggle, LV_EVENT_CLICKED, NULL);

  ClockSettings::createButton(tabSettings);

  // --- OROLOGIO LVGL ---
  ui_LabelClock = lv_label_create(tabSettings);
  lv_obj_set_size(ui_LabelClock, 140, 32);  // Stessa dimensione di btnBle
  lv_obj_set_pos(ui_LabelClock, 10, 130);   // X=10 (sinistra), Y=130 (allineato a BT)
  lv_obj_set_style_bg_color(ui_LabelClock, lv_color_hex(0x000022), 0);
  lv_obj_set_style_bg_opa(ui_LabelClock, 255, 0);
  lv_obj_set_style_border_width(ui_LabelClock, 2, 0);
  lv_obj_set_style_border_color(ui_LabelClock, lv_color_hex(0xFF0000), 0);  // Rosso = No Sincro
  lv_obj_set_style_radius(ui_LabelClock, 4, 0);
  lv_obj_set_style_text_align(ui_LabelClock, LV_TEXT_ALIGN_CENTER, 0);
  lv_label_set_text(ui_LabelClock, "Syncing...");
  lv_obj_set_style_text_font(ui_LabelClock, &lv_font_montserrat_12, 0);

  // --- INFO PROTOCOLLI (TUTTO COMMENTATO) ---
  // lv_obj_t *lInfo = lv_label_create(tabSettings);
  // lv_label_set_text(lInfo, "...");
  // Queste righe sotto davano errore perché lInfo non esiste più:
  // lv_obj_set_pos(lInfo, 10, 135);                          // <--- COMMENTATA
  // lv_obj_set_style_text_font(lInfo, &lv_font_montserrat_10, 0); // <--- COMMENTATA

  // --- PULSANTE BLE ---
  btnBle = lv_btn_create(tabSettings);
  lv_obj_set_size(btnBle, 140, 32);
  lv_obj_set_pos(btnBle, 160, 130);  // Allineato orizzontalmente all'orologio
  lv_obj_set_style_bg_color(btnBle, lv_color_hex(0x555555), 0);
  lv_obj_t *lBle = lv_label_create(btnBle);
  lv_label_set_text(lBle, "BT: OFF");
  lv_obj_set_style_text_font(lBle, &lv_font_montserrat_12, 0);
  lv_obj_center(lBle);
  lv_obj_add_event_cb(btnBle, onBleToggle, LV_EVENT_CLICKED, NULL);

}  // Fine funzione

// Event handler Farnsworth toggle
void onFarnsworthToggle(lv_event_t *e) {
  if (!btnFarnsworth) return;

  LOCK();
  const bool enabled = farnsworthEnabled;
  UNLOCK();

  // Se OFF -> apri popup per impostare WPM
  if (!enabled) {
    showPopupFarnsworth();
  } else {
    // Se ON -> disabilita
    LOCK();
    farnsworthEnabled = false;
    calculateMorseTiming();
    UNLOCK();

    updateFarnsworthButton();
    dbg.println("Farnsworth DISABLED");
  }
}

void showPopupFarnsworth() {
  LOCK();
  int currentWPM = wpm;
  UNLOCK();
  if (currentWPM <= 5) return;
  tempFarnsworthWPM = constrain(currentWPM - 8, 5, currentWPM - 1);

  // Creazione popup
  lv_obj_t *box = createPopupBase("Farnsworth WPM");

  // Titolo subito sotto il bordo superiore
  lv_obj_t *titleLabel = lv_obj_get_child(box, 0);
  lv_obj_align(titleLabel, LV_ALIGN_TOP_MID, 0, 0);

  // --- Linee centrali gialle ---
  char buf1[32], buf2[32];
  snprintf(buf1, sizeof(buf1), "Effective: %d WPM", tempFarnsworthWPM);
  snprintf(buf2, sizeof(buf2), "Chars: %d WPM", currentWPM);

  // Linea 1 - USA VARIABILE GLOBALE popupFarnsworthLabel1
  popupFarnsworthLabel1 = lv_label_create(box);
  lv_label_set_text(popupFarnsworthLabel1, buf1);
  lv_obj_set_style_text_font(popupFarnsworthLabel1, &lv_font_montserrat_16, 0);
  lv_obj_set_style_text_color(popupFarnsworthLabel1, lv_color_hex(0xFFFF00), 0);
  lv_obj_align(popupFarnsworthLabel1, LV_ALIGN_CENTER, 0, -35);

  // Linea 2 - USA VARIABILE GLOBALE popupFarnsworthLabel2
  popupFarnsworthLabel2 = lv_label_create(box);
  lv_label_set_text(popupFarnsworthLabel2, buf2);
  lv_obj_set_style_text_font(popupFarnsworthLabel2, &lv_font_montserrat_16, 0);
  lv_obj_set_style_text_color(popupFarnsworthLabel2, lv_color_hex(0xFFFF00), 0);
  lv_obj_align(popupFarnsworthLabel2, LV_ALIGN_CENTER, 0, -20);

  // --- Bottoni - / + ---
  lv_obj_t *btnMinus = lv_btn_create(box);
  lv_obj_set_size(btnMinus, 36, 36);
  lv_obj_align(btnMinus, LV_ALIGN_LEFT_MID, 8, 0);
  lv_label_set_text(lv_label_create(btnMinus), "-");
  lv_obj_center(lv_obj_get_child(btnMinus, 0));
  lv_obj_add_event_cb(btnMinus, onFarnsworthMinus, LV_EVENT_CLICKED, NULL);

  lv_obj_t *btnPlus = lv_btn_create(box);
  lv_obj_set_size(btnPlus, 36, 36);
  lv_obj_align(btnPlus, LV_ALIGN_RIGHT_MID, -8, 0);
  lv_label_set_text(lv_label_create(btnPlus), "+");
  lv_obj_center(lv_obj_get_child(btnPlus, 0));
  lv_obj_add_event_cb(btnPlus, onFarnsworthPlus, LV_EVENT_CLICKED, NULL);

  // --- Bottoni Save / Cancel ---
  lv_obj_t *btnSave = lv_btn_create(box);
  lv_obj_set_size(btnSave, 80, 28);
  lv_obj_align(btnSave, LV_ALIGN_BOTTOM_LEFT, 8, -4);
  lv_obj_set_style_bg_color(btnSave, lv_color_hex(0x00AA00), 0);
  lv_label_set_text(lv_label_create(btnSave), "SAVE");
  lv_obj_center(lv_obj_get_child(btnSave, 0));
  lv_obj_add_event_cb(btnSave, onFarnsworthSave, LV_EVENT_CLICKED, NULL);

  lv_obj_t *btnCancel = lv_btn_create(box);
  lv_obj_set_size(btnCancel, 80, 28);
  lv_obj_align(btnCancel, LV_ALIGN_BOTTOM_RIGHT, -8, -4);
  lv_obj_set_style_bg_color(btnCancel, lv_color_hex(0xAA0000), 0);
  lv_label_set_text(lv_label_create(btnCancel), "CANCEL");
  lv_obj_center(lv_obj_get_child(btnCancel, 0));
  lv_obj_add_event_cb(btnCancel, onPopupCancel, LV_EVENT_CLICKED, NULL);

  // --- Nota "Typical range ..." sotto il fondo del box ---
  lv_obj_t *note = lv_label_create(box);
  lv_label_set_text(note, "(Typical range: 5 - Effective WPM)");
  lv_obj_set_style_text_color(note, lv_color_hex(0xAAAAAA), 0);
  lv_obj_set_style_text_font(note, &lv_font_montserrat_12, 0);
  lv_obj_align(note, LV_ALIGN_BOTTOM_MID, 0, 15);
}

void onFarnsworthMinus(lv_event_t *e) {
  LOCK();
  int currentWPM = wpm;
  UNLOCK();
  tempFarnsworthWPM = constrain(tempFarnsworthWPM - 1, 5, currentWPM - 1);

  char buf1[32], buf2[32];
  snprintf(buf1, sizeof(buf1), "Effective: %d WPM", tempFarnsworthWPM);
  snprintf(buf2, sizeof(buf2), "Chars: %d WPM", currentWPM);

  if (popupFarnsworthLabel1) lv_label_set_text(popupFarnsworthLabel1, buf1);
  if (popupFarnsworthLabel2) lv_label_set_text(popupFarnsworthLabel2, buf2);
}

void onFarnsworthPlus(lv_event_t *e) {
  LOCK();
  int currentWPM = wpm;
  UNLOCK();
  tempFarnsworthWPM = constrain(tempFarnsworthWPM + 1, 5, currentWPM - 1);

  char buf1[32], buf2[32];
  snprintf(buf1, sizeof(buf1), "Effective: %d WPM", tempFarnsworthWPM);
  snprintf(buf2, sizeof(buf2), "Chars: %d WPM", currentWPM);

  if (popupFarnsworthLabel1) lv_label_set_text(popupFarnsworthLabel1, buf1);
  if (popupFarnsworthLabel2) lv_label_set_text(popupFarnsworthLabel2, buf2);
}

void onFarnsworthSave(lv_event_t *e) {
  LOCK();
  farnsworthWPM = tempFarnsworthWPM;
  farnsworthEnabled = true;
  calculateMorseTiming();
  const int effectiveWpm = farnsworthWPM;
  const int charWpm = wpm;
  UNLOCK();

  closePopup();

  updateFarnsworthButton();

  dbg.printf("Farnsworth ENABLED: effective=%d WPM, chars=%d WPM\n", effectiveWpm, charWpm);
}
// ============================================================================
// HSCW POPUP SLIDER - Implementazione
// ============================================================================

// Apre popup con slider 60-100 (snap ogni 5 WPM)
void showPopupHscw(int currentWPM) {
  // Inizializza valore temporaneo
  tempHscwWPM = currentWPM;
  if (tempHscwWPM < 60) tempHscwWPM = 60;
  if (tempHscwWPM > 100) tempHscwWPM = 100;

  // Arrotonda a multiplo di 5
  tempHscwWPM = (tempHscwWPM / 5) * 5;

  // Crea popup base (dimensioni ridotte)
  popupBox = lv_obj_create(lv_scr_act());
  lv_obj_set_size(popupBox, 280, 160);  // ← Ridotto da 180 a 160
  lv_obj_center(popupBox);
  lv_obj_set_style_bg_color(popupBox, lv_color_hex(0x222222), 0);
  lv_obj_set_style_border_color(popupBox, lv_color_hex(0x00AAFF), 0);
  lv_obj_set_style_border_width(popupBox, 2, 0);

  // Titolo "HSCW Mode"
  lv_obj_t *titleLabel = lv_label_create(popupBox);
  lv_label_set_text(titleLabel, "HSCW Mode");
  lv_obj_set_style_text_font(titleLabel, &lv_font_montserrat_14, 0);
  lv_obj_set_style_text_color(titleLabel, lv_color_hex(0x00AAFF), 0);
  lv_obj_align(titleLabel, LV_ALIGN_TOP_MID, 0, 5);

  // Label valore WPM (PIÙ IN ALTO per evitare sovrapposizione slider)
  popupHscwLabel = lv_label_create(popupBox);
  char buf[32];
  sprintf(buf, "WPM: %d", tempHscwWPM);
  lv_label_set_text(popupHscwLabel, buf);
  lv_obj_set_style_text_font(popupHscwLabel, &lv_font_montserrat_20, 0);
  lv_obj_set_style_text_color(popupHscwLabel, lv_color_hex(0xFFFF00), 0);
  lv_obj_align(popupHscwLabel, LV_ALIGN_TOP_MID, 0, 28);  // ← Y=28 (era CENTER -10)

  // Slider 60-100 (posizione centrale)
  popupHscwSlider = lv_slider_create(popupBox);
  lv_obj_set_size(popupHscwSlider, 240, 15);             // ← Altezza 15 invece di 20
  lv_obj_align(popupHscwSlider, LV_ALIGN_CENTER, 0, 5);  // ← Y=5 (center + offset piccolo)
  lv_slider_set_range(popupHscwSlider, 60, 100);
  lv_slider_set_value(popupHscwSlider, tempHscwWPM, LV_ANIM_OFF);
  lv_obj_add_event_cb(popupHscwSlider, onHscwSliderChange, LV_EVENT_VALUE_CHANGED, NULL);

  // Label range sotto slider (FONT PIÙ GRANDE)
  lv_obj_t *rangeLabel = lv_label_create(popupBox);
  lv_label_set_text(rangeLabel, "60        80        100");
  lv_obj_set_style_text_font(rangeLabel, &lv_font_montserrat_12, 0);  // ← Era 10, ora 12
  lv_obj_set_style_text_color(rangeLabel, lv_color_hex(0xAAAAAA), 0);
  lv_obj_align(rangeLabel, LV_ALIGN_CENTER, 0, 25);  // ← Sotto slider

  // Info text (più in basso)
  lv_obj_t *infoLabel = lv_label_create(popupBox);
  lv_label_set_text(infoLabel, "High Speed CW");
  lv_obj_set_style_text_font(infoLabel, &lv_font_montserrat_10, 0);
  lv_obj_set_style_text_color(infoLabel, lv_color_hex(0x888888), 0);
  lv_obj_align(infoLabel, LV_ALIGN_CENTER, 0, 42);

  // Pulsante SAVE (in basso a sinistra)
  lv_obj_t *btnSave = lv_btn_create(popupBox);
  lv_obj_set_size(btnSave, 80, 28);  // ← Altezza 28 invece di 30
  lv_obj_align(btnSave, LV_ALIGN_BOTTOM_LEFT, 20, -8);
  lv_obj_set_style_bg_color(btnSave, lv_color_hex(0x00AA00), 0);
  lv_obj_t *lSave = lv_label_create(btnSave);
  lv_label_set_text(lSave, "SAVE");
  lv_obj_center(lSave);
  lv_obj_add_event_cb(btnSave, onHscwSave, LV_EVENT_CLICKED, NULL);

  // Pulsante CANCEL (in basso a destra)
  lv_obj_t *btnCancel = lv_btn_create(popupBox);
  lv_obj_set_size(btnCancel, 80, 28);
  lv_obj_align(btnCancel, LV_ALIGN_BOTTOM_RIGHT, -20, -8);
  lv_obj_set_style_bg_color(btnCancel, lv_color_hex(0xAA0000), 0);
  lv_obj_t *lCancel = lv_label_create(btnCancel);
  lv_label_set_text(lCancel, "CANCEL");
  lv_obj_center(lCancel);
  lv_obj_add_event_cb(btnCancel, onHscwCancel, LV_EVENT_CLICKED, NULL);
}

// Callback slider: snap a multipli di 5
void onHscwSliderChange(lv_event_t *e) {
  if (!popupHscwSlider || !popupHscwLabel) return;

  int rawValue = lv_slider_get_value(popupHscwSlider);

  // Snap a multiplo di 5
  int snappedValue = ((rawValue + 2) / 5) * 5;  // +2 per arrotondamento corretto
  snappedValue = constrain(snappedValue, 60, 100);

  // Aggiorna solo se cambiato
  if (snappedValue != tempHscwWPM) {
    tempHscwWPM = snappedValue;
    lv_slider_set_value(popupHscwSlider, snappedValue, LV_ANIM_OFF);

    char buf[32];
    sprintf(buf, "WPM: %d", snappedValue);
    lv_label_set_text(popupHscwLabel, buf);
  }
}

// Salva valore HSCW
void onHscwSave(lv_event_t *e) {
  LOCK();
  wpm = tempHscwWPM;
  calculateMorseTiming();
  UNLOCK();

  // *** FIX CRITICO: resetta riferimenti PRIMA di closePopup ***
  popupHscwSlider = NULL;
  popupHscwLabel = NULL;

  closePopup();  // ← Distrugge popupBox

  postDisplay(DISP_WPM, tempHscwWPM);
  savePreferences();

  // Log e avviso
  dbg.printf("HSCW mode: %d WPM (dit=%.1f ms)\n", tempHscwWPM, 1200.0f / tempHscwWPM);
}

// Annulla cambio HSCW
void onHscwCancel(lv_event_t *e) {
  // *** FIX CRITICO: resetta riferimenti PRIMA di closePopup ***
  popupHscwSlider = NULL;
  popupHscwLabel = NULL;

  closePopup();  // ← Distrugge popupBox

  // Mantieni WPM corrente
  LOCK();
  int currentWPM = wpm;
  UNLOCK();
  dbg.printf("HSCW popup cancelled, keeping WPM=%d\n", currentWPM);
}

// ============================================================================
// QRSS (Slow Speed CW) - Implementazione
// ============================================================================

// Restituisce stringa descrittiva modalità QRSS
const char *getQrssModeString(QrssMode mode) {
  switch (mode) {
    case QRSS_OFF: return "QRSS: OFF";
    case QRSS_3: return "QRSS3";
    case QRSS_6: return "QRSS6";
    case QRSS_10: return "QRSS10";
    case QRSS_30: return "QRSS30";
    default: return "QRSS: OFF";
  }
}

// Aggiorna aspetto pulsante QRSS
void updateQrssButton() {
  if (!btnQrss) return;

  LOCK();
  const QrssMode mode = qrssMode;
  UNLOCK();

  lv_obj_t *label = lv_obj_get_child(btnQrss, 0);
  lv_label_set_text(label, getQrssModeString(mode));
  lv_obj_set_style_bg_color(btnQrss, lv_color_hex(mode == QRSS_OFF ? 0x555555 : 0xFF6600), 0);
}

void updateFarnsworthButton() {
  if (!btnFarnsworth) return;

  LOCK();
  const bool enabled = farnsworthActive();
  const int effectiveWpm = farnsworthWPM;
  UNLOCK();

  lv_obj_t *label = lv_obj_get_child(btnFarnsworth, 0);
  if (enabled) {
    lv_label_set_text_fmt(label, "FARNSW: %d", effectiveWpm);
  } else {
    lv_label_set_text(label, "FARNSW: OFF");
  }
  lv_obj_set_style_bg_color(btnFarnsworth, lv_color_hex(enabled ? 0x00AA00 : 0x555555), 0);
}

// Il chiamante tiene xMutex durante la modifica della modalita e del timing.
static void applyQrssMode(QrssMode mode) {
  qrssMode = mode;
  if (mode != QRSS_OFF) qrssDitMs = (float)mode * 1000.0f;
  calculateMorseTiming();
}

// Toggle ciclico QRSS: OFF → 3 → 6 → 10 → 30 → OFF
void onQrssToggle(lv_event_t *e) {
  LOCK();
  QrssMode mode;
  switch (qrssMode) {
    case QRSS_OFF: mode = QRSS_3; break;
    case QRSS_3: mode = QRSS_6; break;
    case QRSS_6: mode = QRSS_10; break;
    case QRSS_10: mode = QRSS_30; break;
    default: mode = QRSS_OFF; break;
  }
  if (mode != QRSS_OFF && wpm > 60) {
    wpm = 20;
    postDisplay(DISP_WPM, wpm);
  }
  applyQrssMode(mode);
  const float ditMs = qrssDitMs;
  UNLOCK();

  if (mode != QRSS_OFF) {
    dbg.printf("QRSS%d enabled: dit=%.0f ms (%.3f WPM)\n",
                  (int)mode, ditMs, 1200.0f / ditMs);
  } else {
    dbg.println("QRSS disabled, normal timing restored");
  }
  updateQrssButton();
}

// ============================================================================
// BLE TASK
// ============================================================================

static std::atomic<bool> bleSetupDone{false};
static bool bleSetupStarted = false;
static std::atomic<bool> bleSetupFailed{false};
static uint32_t bleSetupStartedAt = 0;

static void logBleHeap(const char *phase, int result, UBaseType_t stackFree = 0) {
  if (winkeyMode) return;
  constexpr uint32_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
  dbg.printf("[NIMBLE] %s rc=%d free=%u min=%u largest=%u setup_stack=%u controller=%d\n",
                phase, result, unsigned(heap_caps_get_free_size(caps)),
                unsigned(heap_caps_get_minimum_free_size(caps)),
                unsigned(heap_caps_get_largest_free_block(caps)),
                unsigned(stackFree), int(esp_bt_controller_get_status()));
}

static void failBleSetup(const char *phase) {
  logBleHeap(phase, 0, uxTaskGetStackHighWaterMark(nullptr));
  bleSetupFailed = true;
  bleUiUpdatePending = true;
}

void bleSetupTask(void *param) {
  bleRxQueue = xQueueCreate(BLE_RX_CAPACITY + 1, sizeof(uint8_t));
  bleRxLine = static_cast<char *>(malloc(BLE_LINE_MAX + 1));
#if WIFI_PREP_DIAGNOSTICS
  if (!winkeyMode) dbg.printf("[DIAG] queue_ble=%d line_ble=%d\n", bleRxQueue != NULL, bleRxLine != nullptr);
#endif
  if (!bleRxQueue || !bleRxLine) {
    if (bleRxQueue) vQueueDelete(bleRxQueue);
    free(bleRxLine);
    bleRxQueue = NULL;
    bleRxLine = nullptr;
    failBleSetup("rx_alloc_failed");
    vTaskDelete(nullptr);
    return;
  }

  logBleHeap("before_init", 1, uxTaskGetStackHighWaterMark(nullptr));
  const bool initialized = NimBLEDevice::init("CW_Encoder");
  logBleHeap("after_init", initialized, uxTaskGetStackHighWaterMark(nullptr));
  cw_nimble_trace_dump(!initialized && !winkeyMode);
  if (!initialized || bleSetupFailed) {
    failBleSetup("init_failed");
    vTaskDelete(nullptr);
    return;
  }

  auto *server = NimBLEDevice::createServer();
  auto *service = server ? server->createService(BLE_SERVICE_UUID) : nullptr;
  if (!service) {
    failBleSetup("service_failed");
    vTaskDelete(nullptr);
    return;
  }
  static MyServerCallbacks callbacks;
  server->setCallbacks(&callbacks, false);

  logBleHeap("before_tx", 1, uxTaskGetStackHighWaterMark(nullptr));
  bleTxCharacteristic = service->createCharacteristic(BLE_CHARACTERISTIC_UUID_TX, NIMBLE_PROPERTY::NOTIFY);
  auto *rx = service->createCharacteristic(BLE_CHARACTERISTIC_UUID_RX, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR);
  if (!bleTxCharacteristic || !rx) {
    failBleSetup("characteristic_failed");
    vTaskDelete(nullptr);
    return;
  }
  // NimBLE genera il CCCD per TX a partire dalla proprieta NOTIFY.
  static BleTxCallbacks callbacksTx;
  static MyCallbacks callbacksRx;
  bleTxCharacteristic->setCallbacks(&callbacksTx);
  rx->setCallbacks(&callbacksRx);

  if (!server->start()) {
    failBleSetup("gatt_start_failed");
    vTaskDelete(nullptr);
    return;
  }
  logBleHeap("gatt_ready", 1, uxTaskGetStackHighWaterMark(nullptr));
  if (!winkeyMode) dbg.println("BLE: Stack ready");
#if WIFI_PREP_DIAGNOSTICS
  diagBleStack.store(uxTaskGetStackHighWaterMark(NULL), std::memory_order_relaxed);
#endif
  bleSetupDone = true;
  vTaskDelete(NULL);
}

void bleSetup() {
  if (btMemReleased(BT_MODE_BLE)) return;
  bleSetupStartedAt = millis();
  logBleHeap("before_task", 1);
  const BaseType_t result = xTaskCreatePinnedToCore(bleSetupTask, "BLESetup", 8192, NULL, 5, NULL, 1);
  bleSetupStarted = result == pdPASS;
#if WIFI_PREP_DIAGNOSTICS
  if (!winkeyMode) dbg.printf("[DIAG] task_ble=%ld\n", (long)result);
#endif
  if (!bleSetupStarted && !winkeyMode) dbg.println("INIT ERROR: BLESetup task");
  bleUiUpdatePending = true;
}
bool radioBleOwnsStack() {
  return bleSetupStarted;
}

bool radioRestartPending() {
  return restartRadioRequested;
}

static void scheduleRadioRestart(RadioBoot mode) {
  if (restartRadioRequested) return;
  nextRadio = mode;
  restartRadioRequested = true;
  bleUiUpdatePending = true;
  if (!winkeyMode) dbg.printf("[RADIO] restart=%s (attendo CW a riposo)\n", radioBootName(mode));
}

bool radioAllowWifi(bool scan) {
  if (restartRadioRequested) return false;
  if (radioBleOwnsStack()) {
    scheduleRadioRestart(scan ? RadioBoot::Scan : RadioBoot::Wifi);
    return false;
  }
  static bool attempted = false;
  const auto status = esp_bt_controller_get_status();
  if (!attempted && status == ESP_BT_CONTROLLER_STATUS_IDLE) {
    attempted = true;
    constexpr uint32_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    const bool classicBefore = btMemReleased(BT_MODE_CLASSIC_BT);
    const bool bleBefore = btMemReleased(BT_MODE_BLE);
    const unsigned freeBefore = heap_caps_get_free_size(caps);
    const unsigned largestBefore = heap_caps_get_largest_free_block(caps);
    const unsigned minBefore = heap_caps_get_minimum_free_size(caps);
    const bool released = btMemRelease(BT_MODE_BTDM);
    const unsigned freeAfter = heap_caps_get_free_size(caps);
    const unsigned largestAfter = heap_caps_get_largest_free_block(caps);
    const unsigned minAfter = heap_caps_get_minimum_free_size(caps);
    if (!winkeyMode) {
      dbg.printf("[RADIO] BT release=%d controller=%d classic=%d->%d ble=%d->%d "
                    "heap=%u->%u largest=%u->%u min=%u->%u\n",
                    released, int(status), classicBefore, btMemReleased(BT_MODE_CLASSIC_BT),
                    bleBefore, btMemReleased(BT_MODE_BLE), freeBefore, freeAfter,
                    largestBefore, largestAfter, minBefore, minAfter);
    }
  }
  return true;
}

static void serviceRadioRestart() {
  if (!restartRadioRequested || adminSdBusy) return;
  static uint32_t idleSince = 0;
  LOCK();
  const bool busy = buffer.length() || morseBufferBusy || isTuneMode;
  UNLOCK();
  const uint32_t now = millis();
  if (busy || sdState == SD_PLAYING || digitalRead(MORSE_OUT) == HIGH ||
      digitalRead(PADDLE_DIT) == LOW || digitalRead(PADDLE_DAH) == LOW) {
    idleSince = 0;
    return;
  }
  if (!idleSince) idleSince = now;
  if (now - idleSince < 350) return;
  radioBootEpoch = time(nullptr);
  radioBootValue = radioBootToken(nextRadio);
  radioBootInverse = ~radioBootValue;
  ESP.restart();
}

void updateBleButton() {
  if (!btnBle) return;
  lv_obj_t *label = lv_obj_get_child(btnBle, 0);
  if (!label) return;

  if (restartRadioRequested) {
    lv_label_set_text(label, "Radio: restarting");
  } else if (bleSetupFailed) {
    lv_label_set_text(label, "BT: ERROR");
  } else if (bleSetupStarted && !bleEnabled) {
    lv_label_set_text(label, "BT: START");
  } else if (!bleEnabled) {
    lv_label_set_text(label, "BT: OFF");
    lv_obj_set_style_bg_color(btnBle, lv_color_hex(0x555555), 0);
  } else if (bleClientConnected) {
    lv_label_set_text(label, "BT: ON");
    lv_obj_set_style_bg_color(btnBle, lv_color_hex(0x00AA00), 0);  // verde
  } else {
    lv_label_set_text(label, "BT: WAIT");
    lv_obj_set_style_bg_color(btnBle, lv_color_hex(0x6666FF), 0);
  }
  lv_obj_invalidate(btnBle);
}

void bleInit() {
  if (bleEnabled) return;
  auto *adv = NimBLEDevice::getAdvertising();
  NimBLEAdvertisementData advData;
  NimBLEAdvertisementData scanData;
  if (adv) adv->enableScanResponse(true);
  const bool started = adv && advData.setName("CW_Encoder") && advData.setFlags(0x06) &&
                       scanData.setCompleteServices(NimBLEUUID(BLE_SERVICE_UUID)) &&
                       adv->setAdvertisementData(advData) && adv->setScanResponseData(scanData) &&
                       adv->start();
  logBleHeap("advertising", started);
  if (!started) {
    bleSetupFailed = true;
    bleUiUpdatePending = true;
    return;
  }
  bleEnabled = true;
  bleUiUpdatePending = true;
  if (!winkeyMode) dbg.println("BLE: Advertising started");
}
void onBleToggle(lv_event_t *e) {
  if (radioRestartPending()) return;
  if (radioBleOwnsStack()) {
    scheduleRadioRestart(RadioBoot::Off);
  } else if (wifiStaHasDriver() || btMemReleased(BT_MODE_BLE)) {
    scheduleRadioRestart(RadioBoot::Ble);
  } else {
    bleSetup();
  }
  updateBleButton();
}
void bleSend(const String &data) {
  if (winkeyMode) return;  // in WinKey il canale BLE trasporta solo protocollo binario
  if (!bleEnabled || !bleClientConnected || !bleTxCharacteristic) return;
  const uint16_t peer = bleNotifyPeer.load();
  if (peer != BLE_HS_CONN_HANDLE_NONE && data.length() && data.length() <= BLE_ATT_ATTR_MAX_LEN) {
    bleTxCharacteristic->notify(reinterpret_cast<const uint8_t *>(data.c_str()), data.length(), peer);
  }
}
void bleSendLong(const String &data) {
  for (int i = 0; i < (int)data.length(); i += 20) {
    bleSend(data.substring(i, min(i + 20, (int)data.length())));
    vTaskDelay(10 / portTICK_PERIOD_MS);
  }
}

static void k3ngReply(uint32_t peer, const String &data) {
  if (peer & WebControl::SessionBit) return;  // WEB risponde con lo stato effettivo.
  if (peer) TcpK3ng::reply(peer, data.c_str(), data.length());
  else bleSend(data);
}

static void k3ngReplyLong(uint32_t peer, const String &data) {
  if (peer) k3ngReply(peer, data);
  else bleSendLong(data);
}

static void cancelTcpMorse(uint32_t peer) {
  LOCK();
  if (peer && TcpK3ng::session() != peer) {
    UNLOCK();
    return;
  }
  if (!peer || tcpMorseOwner == peer) {
    tcpMorse = "";
    tcpMorseOwner = 0;
  }
  tcpCancelSequence.fetch_add(1);
  const uint32_t tune = tcpTuneOwner.load();
  const bool stopTune = tune && (!peer || tune == peer);
  if (stopTune) tcpTuneOwner.store(0);
  const bool localTune = isTuneMode;
  UNLOCK();
  if (stopTune && !localTune) postDisplay(DISP_TUNE, 0);
}

static bool enqueueTcpMorse(uint32_t peer, const String &text) {
  LOCK();
  bool queued = false;
  if (!stopRequested && !callMode && !Trainer::active() && remoteSessionFor(peer) == peer) {
    if (tcpMorseOwner != peer) tcpMorse = "";
    if (tcpMorse.length() + text.length() <= TCP_MORSE_LIMIT && tcpMorse.concat(text)) {
      tcpMorseOwner = peer;
      queued = true;
    }
  }
  UNLOCK();
  return queued;
}

Storage760::Access Storage760::begin() {
  if (!sdAvailable) return Access::Absent;
  LOCK();
  const bool ready = !Trainer::active() && !adminSdBusy && sdState == SD_IDLE && tcpMorse.isEmpty() && !morseBufferBusy;
  if (ready) adminSdBusy.store(true);
  UNLOCK();
  if (!ready) return Access::Busy;
  if (xSemaphoreTake(sdMutex, 0) == pdTRUE) return Access::Ready;
  adminSdBusy.store(false);
  return Access::Busy;
}

void Storage760::end() {
  xSemaphoreGive(sdMutex);
  adminSdBusy.store(false);
}

bool WebManage::playTxt(uint32_t peer, const char *text) {
  const String play(text);
  return play.length() == strlen(text) && enqueueTcpMorse(peer, play);
}

bool QsoLocal::startPaddle() {
  LOCK();
  const bool ready = !Trainer::active() && !callMode && qrssMode == QRSS_OFF && !isTuneMode && !tcpTuneOwner.load() &&
                     !beaconActive && sdState == SD_IDLE && paddleIdle() && buffer.isEmpty() &&
                     tcpMorse.isEmpty() && !morseBufferBusy && !ditOnFlag && !dahOnFlag &&
                     !manual_ON && !paddleChar && digitalRead(MORSE_OUT) == LOW;
  if (ready) {
    portENTER_CRITICAL(&rfLock);
    callInput.store(0);
    callMode.store(1);
    digitalWrite(MORSE_OUT, LOW);
    portEXIT_CRITICAL(&rfLock);
  }
  UNLOCK();
  return ready;
}

void QsoLocal::stopPaddle() {
  unsigned active = 1;
  callMode.compare_exchange_strong(active, 2);
}

bool QsoLocal::paddleActive() { return callMode != 0; }
unsigned QsoLocal::takePaddle() { return callInput.exchange(0); }

bool Trainer::acquireKey() {
  LOCK();
  const bool idle = !callMode && !adminSdBusy && !radioRestartPending() && !touchCalRequested &&
      sdState == SD_IDLE && !beaconActive && !isTuneMode && !tcpTuneOwner.load() &&
      buffer.isEmpty() && tcpMorse.isEmpty() && !morseBufferBusy && paddleIdle() &&
      !ditOnFlag && !dahOnFlag && !manual_ON && !paddleChar;
  portENTER_CRITICAL(&rfLock);
  const bool ready = idle && !trainerSerialBusy && digitalRead(MORSE_OUT) == LOW;
  if (ready) {
    activate();
    digitalWrite(MORSE_OUT, LOW);
  }
  portEXIT_CRITICAL(&rfLock);
  UNLOCK();
  if (ready) TcpK3ng::cancelPeer();
  return ready;
}

unsigned Trainer::textCount() { return sdAvailable ? unsigned(sdFileCount) : 0; }
const char *Trainer::textName(unsigned index) { return index < textCount() ? sdFileList[index].c_str() : ""; }
int Trainer::openText(unsigned index) {
  if (index >= textCount()) return -1;
  char path[128];
  const char *name = textName(index);
  if (strchr(name, '/') || strchr(name, '\\')) return -1;
  const int length = snprintf(path, sizeof(path), "/sd/%s", name);
  if (length <= 0 || size_t(length) >= sizeof(path)) return -1;
  SdLock lock;
  return lock ? open(path, O_RDONLY) : -1;
}
int Trainer::readText(int fd, char *out, size_t capacity) {
  SdLock lock;
  return lock ? read(fd, out, capacity) : -1;
}
void Trainer::closeText(int fd) {
  SdLock lock;
  if (lock) close(fd);
}

void processK3ngLine(String cmd, uint32_t peer) {
  if (Trainer::active()) return;
  cmd.trim();
  if (cmd.length() == 0 || (peer && remoteSessionFor(peer) != peer)) return;
  if (peer && cmd == "\\") {
    k3ngReply(peer, "ERR: comando incompleto\n");
    return;
  }

  if (cmd.charAt(0) == '\\' && cmd.length() >= 2) {
    char cmdChar = toupper(cmd.charAt(1));
    String param = cmd.length() > 2 ? cmd.substring(2) : "";
    param.trim();
    param.toUpperCase();

    switch (cmdChar) {

      case 'S':
        {
          if (param.length() > 0) {
            int v = constrain(param.toInt(), MIN_WPM, MAX_WPM);
            LOCK();
            wpm = v;
            calculateMorseTiming();
            UNLOCK();
            postDisplay(DISP_WPM, v);
            savePreferences();
            k3ngReply(peer, "WPM: " + String(v) + "\n");
          } else {
            LOCK();
            int v = wpm;
            UNLOCK();
            k3ngReply(peer, "WPM: " + String(wpm) + "\n");
          }
          break;
        }

      case 'F':
        {
          if (param.length() > 0) {
            int v = constrain(param.toInt(), MIN_FREQ, MAX_FREQ);
            LOCK();
            audioTone = v;
            UNLOCK();
            postDisplay(DISP_FREQ, v);
            savePreferences();
            k3ngReply(peer, "Freq: " + String(v) + " Hz\n");
          } else {
            LOCK();
            int v = audioTone;
            UNLOCK();
            k3ngReply(peer, "Freq: " + String(audioTone) + " Hz\n");
          }
          break;
        }

      case 'L':
        {
          if (param.length() > 0) {
            int v = constrain(param.toInt(), 0, 4);
            LOCK();
            const int level = volumeUiLevel(v);
            changeVolume(level);
            UNLOCK();
            postDisplay(DISP_VOL, level);
            k3ngReply(peer, "Vol: " + String(v) + "\n");
          } else {
            LOCK();
            int v = volumeUiLevel(volumeLevel);
            UNLOCK();
            k3ngReply(peer, "Vol: " + String(v) + "\n");
          }
          break;
        }

      case 'W':
        {
          if (param.length() > 0) {
            float v = constrain(param.toInt() / 100.0f, 0.8f, 1.2f);
            LOCK();
            spacing_Weight = v;
            calculateMorseTiming();
            UNLOCK();
            savePreferences();
            k3ngReply(peer, "Weight: " + String(v) + "\n");
          } else {
            LOCK();
            float v = spacing_Weight;
            UNLOCK();
            k3ngReply(peer, "Weight: " + String(spacing_Weight) + "\n");
          }
          break;
        }

      case 'R':
        {
          if (param.length() > 0) {
            float v = constrain(param.toInt() / 100.0f, 2.5f, 4.0f);
            LOCK();
            dahRatio = v;
            calculateMorseTiming();
            UNLOCK();
            savePreferences();
            k3ngReply(peer, "Ratio: " + String(v) + "\n");
          } else {
            LOCK();
            float v = dahRatio;
            UNLOCK();
            k3ngReply(peer, "Ratio: " + String(dahRatio) + "\n");
          }
          break;
        }

      case 'T':
        {
          if (peer) {
            LOCK();
            const bool available = !isTuneMode && !stopRequested && TcpK3ng::session() == peer;
            const bool tune = available && tcpTuneOwner.load() != peer;
            if (available) tcpTuneOwner.store(tune ? peer : 0);
            UNLOCK();
            if (available) postDisplay(DISP_TUNE, tune ? 1 : 0);
            k3ngReply(peer, available ? (tune ? "Tune ON\n" : "Tune OFF\n") : "Tune non disponibile\n");
            break;
          }
          LOCK();
          isTuneMode = !isTuneMode;
          bool t = isTuneMode;
          UNLOCK();
          postDisplay(DISP_TUNE, t ? 1 : 0);
          k3ngReply(peer, t ? "Tune ON\n" : "Tune OFF\n");
          break;
        }

      case 'D':
      case 'I':
        {
          LOCK();
          int v_wpm = wpm;
          int v_freq = audioTone;
          int v_vol = volumeLevel;
          bool v_mute = isMuted;
          float v_ratio = dahRatio;
          float v_weight = spacing_Weight;
          bool v_rev = paddleReversed;
          bool v_fw = farnsworthEnabled;
          int v_fwwpm = farnsworthWPM;
          QrssMode v_qrss = qrssMode;
          bool v_tx = txEnabled;
          bool v_echo = echoEnabled;
          String v_buf = peer ? (tcpMorseOwner == peer ? tcpMorse : String()) : buffer;
          UNLOCK();

          String s = "";
          s += "=== STATUS ===\n";
          s += "WPM:      " + String(v_wpm) + "\n";
          s += "Freq:     " + String(v_freq) + " Hz\n";
          s += "Vol:      " + String(v_mute ? 0 : volumeUiLevel(v_vol)) + (v_mute ? " (MUTE)" : "") + "\n";
          s += "Ratio:    " + String(v_ratio) + "\n";
          s += "Weight:   " + String(v_weight) + "\n";
          s += "Paddle:   " + String(v_rev ? "REVERSED" : "NORMAL") + "\n";
          s += "Mode:     " + getModeName() + "\n";
          s += "Farnswth: " + String(v_fw ? "ON eff=" + String(v_fwwpm) + " WPM" : "OFF") + "\n";
          s += "QRSS:     " + String(v_qrss == QRSS_OFF ? "OFF" : "QRSS" + String((int)v_qrss)) + "\n";
          s += "TX out:   " + String(v_tx ? "ENABLED" : "DISABLED") + "\n";
          s += "Echo:     " + String(v_echo ? "ON" : "OFF") + "\n";
          s += "Buffer:   [" + v_buf + "]\n";
          s += "==============\n";

          k3ngReplyLong(peer, s);
          break;
        }

      case 'G':
        {
          if (param.length() && !ClockSettings::setOffsetText(param.c_str())) k3ngReply(peer, "ERR: GMT offset -12..+14\n");
          else k3ngReply(peer, "GMT impostato a: " + String(ClockSettings::offset()) + "\n");
          break;
        }
      case 'Z':
        {
          if (param.length()) {
            const char *result = ClockSettings::setUtc(param.c_str());
            k3ngReply(peer, String(result) + "\n");
          } else {
            int dd, mo, yy, hh, mi, ss;
            if (rtcHardwareFound && ds3231Read(dd, mo, yy, hh, mi, ss)) {
              char result[80];
              snprintf(result, sizeof(result), "[RTC READ] %02d/%02d/%04d %02d:%02d:%02d UTC\n", dd, mo, yy, hh, mi, ss);
              k3ngReply(peer, result);
            } else k3ngReply(peer, "[RTC-ERR] RTC absent or invalid\n");
          }
          break;
        }

      case 'A':
        {
          LOCK();
          currentMode = IAMBIC_A;
          UNLOCK();
          postDisplay(DISP_IAMBIC_MODE, (int32_t)IAMBIC_A);
          k3ngReply(peer, "Mode: Iambic A\n");
          break;
        }

      case 'B':
        {
          LOCK();
          currentMode = IAMBIC_B;
          UNLOCK();
          postDisplay(DISP_IAMBIC_MODE, (int32_t)IAMBIC_B);
          k3ngReply(peer, "Mode: Iambic B\n");
          break;
        }

      case 'K':
        {
          LOCK();
          currentMode = MANUAL;
          UNLOCK();
          postDisplay(DISP_IAMBIC_MODE, (int32_t)MANUAL);
          k3ngReply(peer, "Mode: Manual\n");
          break;
        }

      case 'N':
        {
          if (param.length() > 0) {
            bool rev = (param.toInt() == 1);
            LOCK();
            paddleReversed = rev;
            UNLOCK();
            savePreferences();
            k3ngReply(peer, rev ? "Paddle: REVERSED\n" : "Paddle: NORMAL\n");
          } else {
            LOCK();
            bool rev = paddleReversed;
            UNLOCK();
            k3ngReply(peer, paddleReversed ? "Paddle: REVERSED\n" : "Paddle: NORMAL\n");
          }
          break;
        }

      case 'C':
        {
          if (peer) cancelTcpMorse(peer);
          else {
            clearBuffer();
            postDisplay(DISP_CLEAR);
          }
          k3ngReply(peer, "Buffer cleared\n");
          break;
        }

      case 'U':
        {
          LOCK();
          int len = peer ? (tcpMorseOwner == peer ? tcpMorse.length() : 0) : buffer.length();
          UNLOCK();
          k3ngReply(peer, "Buffer chars: " + String(len) + "\n");
          break;
        }

      case 'Q':
        {
          if (param.length() > 0) {
            const int mode = constrain(param.toInt(), 0, 30);
            if (mode != 0 && mode != 3 && mode != 6 && mode != 10 && mode != 30) {
              k3ngReply(peer, "Invalid QRSS (0,3,6,10,30)\n");
              break;
            }
            LOCK();
            if (wpm > 60) wpm = 20;
            applyQrssMode(static_cast<QrssMode>(mode));
            UNLOCK();
            postDisplay(DISP_QRSS);
            k3ngReply(peer, mode == 0 ? "QRSS disabled\n" : "QRSS" + String(mode) + " enabled\n");
          } else {
            LOCK();
            const QrssMode mode = qrssMode;
            UNLOCK();
            k3ngReply(peer, mode == QRSS_OFF ? "QRSS: OFF\n" : "QRSS" + String((int)mode) + "\n");
          }
          break;
        }

      case 'Y':
        {
          if (param.length() > 0) {
            int eff = constrain(param.toInt(), 0, MAX_WPM);
            if (eff == 0) {
              LOCK();
              farnsworthEnabled = false;
              calculateMorseTiming();
              UNLOCK();
              postDisplay(DISP_FARNSWORTH);
              k3ngReply(peer, "Farnsworth DISABLED\n");
            } else {
              LOCK();
              if (eff >= wpm) eff = wpm - 1;
              farnsworthWPM = eff;
              farnsworthEnabled = true;
              calculateMorseTiming();
              UNLOCK();
              postDisplay(DISP_FARNSWORTH);
              k3ngReply(peer, "Farnsworth: effective=" + String(eff) + " WPM\n");
            }
          } else {
            LOCK();
            const bool enabled = farnsworthEnabled;
            const int effectiveWpm = farnsworthWPM;
            UNLOCK();
            k3ngReply(peer, enabled ? "Farnsworth: ON eff=" + String(effectiveWpm) + "\n" : "Farnsworth: OFF\n");
          }
          break;
        }

      case 'P':
        {
          if (param.length() >= 1) {
            char letter = param.charAt(0);
            if (letter >= 'A' && letter <= 'Z') {
              String msg = param.substring(1);
              msg.trim();
              if (msg.length() == 0) {
                // Query
                const String &memory = k3ngMem[letter - 'A'];
                if (peer && memory.length() > TCP_MORSE_LIMIT) {
                  k3ngReply(peer, "ERR: memoria troppo lunga per TCP\n");
                } else {
                  k3ngReply(peer, "Memory " + String(letter) + " = [" + memory + "]\n");
                }
              } else {
                // Set
                int idx = letter - 'A';
                k3ngMem[idx] = msg;
                saveMemory(idx);
                k3ngReply(peer, "Memory " + String(letter) + " saved: [" + msg + "]\n");
              }
            } else k3ngReply(peer, "ERR: use A-Z\n");
          } else {
            // \P — lista tutte le memorie non vuote
            String s = "=== Memories ===\n";
            bool any = false;
            for (int i = 0; i < NUM_MEM; i++) {
              if (k3ngMem[i].length() > 0) {
                if (peer && s.length() + k3ngMem[i].length() > 1500) {
                  s += "Lista parziale: interrogare le singole memorie\n";
                  any = true;
                  break;
                }
                s += String((char)('A' + i)) + ": [" + k3ngMem[i] + "]\n";
                any = true;
              }
            }
            if (!any) s += "(all empty)\n";
            s += "================\n";
            k3ngReplyLong(peer, s);
          }
          break;
        }
      case 'M':
        {
          if (param.length() >= 1) {
            char letter = param.charAt(0);
            if (letter >= 'A' && letter <= 'Z') {
              const String &msg = k3ngMem[letter - 'A'];
              if (msg.length() > 0) {
                if (peer && !enqueueTcpMorse(peer, msg)) {
                  k3ngReply(peer, "ERR: coda CW TCP piena o non disponibile\n");
                  break;
                }
                if (!peer) {
                  LOCK();
                  buffer += msg;
                  UNLOCK();
                }
                k3ngReply(peer, "Sending memory " + String(letter) + ": " + msg + "\n");
              } else k3ngReply(peer, "Memory " + String(letter) + " empty\n");
            }
          }
          break;
        }

      case 'O':
        {
          LOCK();
          currentMode = AUTO_MODE;
          UNLOCK();
          postDisplay(DISP_IAMBIC_MODE, (int32_t)AUTO_MODE);
          k3ngReply(peer, "Mode: Auto\n");
          break;
        }

      case 'X':
        {
          const bool tx = toggleTxEnabled();
          k3ngReply(peer, tx ? "TX: ENABLED\n" : "TX: DISABLED (sidetone only)\n");
          break;
        }

      case 'E':
        {
          LOCK();
          echoEnabled = !echoEnabled;
          bool ec = echoEnabled;
          if (peer) tcpEchoOwner.store(ec ? peer : 0);
          UNLOCK();
          k3ngReply(peer, ec ? "Echo: ON\n" : "Echo: OFF\n");
          break;
        }


      case 'V':
        {
          k3ngReply(peer, "=== " + TITLE + " " + VERSION + " ===\n");
          k3ngReply(peer, "HW: ESP32-CYD ILI9341\nProtocol: K3NG\nAuthor: IW1RMM\n");
          break;
        }

      case 'J':
        if (peer) {
          k3ngReply(peer, "Touch calibration started on CYD\n");
          touchCalRequested = true;
        } else k3ngReply(peer, "Unknown cmd: " + cmd + "\n");
        break;

      case 'H':
        {
          String s = "";
          s += "K3NG Commands:\n";
          s += "\\S=WPM \\F=Freq \\L=Vol\n";
          s += "\\W=Weight \\R=Ratio\n";
          s += "\\A=IambicA \\B=IambicB\n";
          s += "\\K=Manual \\O=Auto\n";
          s += "\\N=Paddle reverse\n";
          s += "\\T=Tune \\C=Clear\n";
          s += "\\Q=QRSS \\Y=Farnsworth\n";
          s += "\\X=TX toggle\n";
          s += "\\E=Echo toggle\n";
          s += "\\P<A><txt>=SaveMem\n";
          s += "\\PA=QueryMem\n";
          s += "\\P=ListMems\n";
          s += "\\M<A>=SendMem\n";
          s += "\\I=Status \\V=Version\n";
          s += "\\H=Help\n";
          s += "\\Z=DateTime \\G=GMT\n";
          s += "text=send as morse\n";
          k3ngReplyLong(peer, s);
          break;
        }

      default:
        k3ngReply(peer, "Unknown cmd: " + cmd + "\n");
        break;
    }
  } else {
    // Testo normale → metti in coda morse
    if (peer && !enqueueTcpMorse(peer, cmd)) {
      k3ngReply(peer, "ERR: coda CW TCP piena o non disponibile\n");
      return;
    }
    if (!peer) {
      LOCK();
      buffer += cmd;
      UNLOCK();
    }
    k3ngReply(peer, "TX: " + cmd + "\n");
  }
}

void checkSerialBle() {
  if (!bleEnabled) return;
  char *const line = bleRxLine;
  static size_t length = 0;
  static bool tooLong = false;
  if (Trainer::active()) {
    length = 0;
    tooLong = false;
    xQueueReset(bleRxQueue);
    return;
  }
  uint8_t c;
  const UBaseType_t pending = uxQueueMessagesWaiting(bleRxQueue);
  for (UBaseType_t i = 0; i < pending && xQueueReceive(bleRxQueue, &c, 0) == pdPASS; ++i) {
    if (c == BLE_RX_ABORT) {
      length = 0;
      tooLong = false;
    } else if (isBleLineEnd(c)) {
      if (length > 0 && !tooLong) {
        line[length] = '\0';
        processK3ngLine(String(line), 0);
      }
      length = 0;
      tooLong = false;
    } else if (!tooLong) {
      if (length < BLE_LINE_MAX) {
        line[length++] = static_cast<char>(c);
      } else {
        tooLong = true;
        recordBleDrop();
      }
    }
  }
}

// ============================================================================
// DISPLAY QUEUE PROCESSING [FIX-1] chiamato solo dal loop Arduino (Core 1)
// ============================================================================
void processDisplayQueue() {
  DisplayMsg m;
  // Svuota tutta la coda in un colpo solo, poi LVGL ridisegna
  while (xQueueReceive(displayQueue, &m, 0) == pdTRUE) {
    switch (m.type) {

      case DISP_TX_LED:
        lvgl_updateTxLed(m.payload.u8 != 0);
        break;

      case DISP_TX_BAR:
        lvgl_appendTxBar(m.payload.ch);
        break;

      case DISP_CLEAR:
        lvgl_clearAll();
        break;

      case DISP_WPM:
        lv_label_set_text_fmt(labelWpm1, "WPM:%d", (int)m.payload.i32);
        lv_label_set_text_fmt(labelWpm2, "WPM:%d", (int)m.payload.i32);
        break;

      case DISP_VOL:
        {
          int uiV = volumeUiLevel((int)m.payload.i32);
          if (m.payload.i32 == 0) {
            lv_label_set_text(labelVol1, "VOL:M");
            lv_label_set_text(labelVol2, "VOL:M");
          } else {
            lv_label_set_text_fmt(labelVol1, "VOL:%d", uiV);
            lv_label_set_text_fmt(labelVol2, "VOL:%d", uiV);
          }
          break;
        }

      case DISP_FREQ:
        lv_label_set_text_fmt(labelFreq1, "FRQ:%d", (int)m.payload.i32);
        lv_label_set_text_fmt(labelFreq2, "FRQ:%d", (int)m.payload.i32);
        break;

      case DISP_IAMBIC_MODE:
        {
          const char *txt;
          uint32_t col;
          switch ((KeyerMode)m.payload.i32) {
            case IAMBIC_A:
              txt = "IAMB-A";
              col = 0x0066CC;
              break;
            case IAMBIC_B:
              txt = "IAMB-B";
              col = 0x00AACC;
              break;
            case MANUAL:
              txt = "MANUAL";
              col = 0xFF8800;
              break;
            case AUTO_MODE:
              txt = "AUTO";
              col = 0xAA00AA;
              break;
            default:
              txt = "IAMB-B";
              col = 0x00AACC;
              break;
          }
          if (btnIambicMode1) {
            lv_label_set_text(lv_obj_get_child(btnIambicMode1, 0), txt);
            lv_obj_set_style_bg_color(btnIambicMode1, lv_color_hex(col), 0);
          }
          if (btnIambicMode2) {
            lv_label_set_text(lv_obj_get_child(btnIambicMode2, 0), txt);
            lv_obj_set_style_bg_color(btnIambicMode2, lv_color_hex(col), 0);
          }
          break;
        }

      case DISP_KEYER_LABEL:
        {
          bool bufMode = (m.payload.i32 != 0);
          if (btnKeyerMode) {
            lv_label_set_text(lv_obj_get_child(btnKeyerMode, 0),
                              bufMode ? "BUFFER" : "KEYER");
            lv_obj_set_style_bg_color(btnKeyerMode,
                                      bufMode ? lv_color_hex(0x00AA00) : lv_color_hex(0xCCCC00), 0);
          }
          break;
        }

      case DISP_TUNE:
        if (btnTune)
          lv_obj_set_style_bg_color(btnTune,
                                    m.payload.u8 ? lv_color_hex(0xFF0000)
                                                 : lv_palette_main(LV_PALETTE_GREY),
                                    0);
        break;

      case DISP_BEACON:
        if (btnBeacon)
          lv_obj_set_style_bg_color(btnBeacon,
                                    m.payload.u8 ? lv_color_hex(0xFF0000)
                                                 : lv_palette_main(LV_PALETTE_GREY),
                                    0);
        break;

      case DISP_FARNSWORTH:
        updateFarnsworthButton();
        break;

      case DISP_QRSS:
        updateQrssButton();
        break;
    }
  }

  const uint32_t pending = displayRefreshPending.exchange(0);
  if (pending & REFRESH_QRSS) updateQrssButton();
  if (pending & REFRESH_FARNSWORTH) updateFarnsworthButton();
}

// Aggiorna LED TX su entrambi i tab
void lvgl_updateTxLed(bool on) {
  lv_color_t col = on ? lv_color_hex(0xFF0000) : lv_color_hex(0x404040);
  if (ledTxCircle1) lv_obj_set_style_bg_color(ledTxCircle1, col, 0);
  if (ledTxCircle2) lv_obj_set_style_bg_color(ledTxCircle2, col, 0);
}

// Appende un carattere al ticker logica identica a LCDprint_Char del vecchio sketch
// L3 = barra blu (attiva, max buffMainMax=22 chars, allineata a destra)
// L2 = nera bassa (overflow di L3, max buffSecMax=42)
// L1 = nera alta  (overflow di L2, max buffSecMax=42)
// Quando L3 piena: char[0] di L3 -> L2, char[0] di L2 -> L1, L3 shift+append
void lvgl_appendTxBar(char c) {
  if ((int)stringBuf_L3.length() == buffMainMax) {
    // L3 piena: propaga il carattere piu vecchio verso l'alto
    if ((int)stringBuf_L2.length() == buffSecMax) {
      // Anche L2 piena
      if ((int)stringBuf_L1.length() == buffSecMax) {
        // Anche L1 piena: scarta il piu vecchio di L1
        stringBuf_L1 = stringBuf_L1.substring(1, buffSecMax);
        stringBuf_L1 = stringBuf_L1 + stringBuf_L2.substring(0, 1);
      } else {
        stringBuf_L1 = stringBuf_L1 + stringBuf_L2.substring(0, 1);
      }
      stringBuf_L2 = stringBuf_L2.substring(1, buffSecMax);
      stringBuf_L2 = stringBuf_L2 + stringBuf_L3.substring(0, 1);
    } else {
      // L2 non ancora piena: aggiunge solo
      stringBuf_L2 = stringBuf_L2 + stringBuf_L3.substring(0, 1);
    }
    // Shift L3 + nuovo char a destra
    stringBuf_L3 = stringBuf_L3.substring(1, buffMainMax);
    stringBuf_L3 = stringBuf_L3 + c;
  } else {
    // L3 non ancora piena: aggiunge a destra
    stringBuf_L3 = stringBuf_L3 + c;
  }
  // Aggiorna tutte le label (allineate a destra via stile LVGL)
  if (labelTx_t1) lv_label_set_text(labelTx_t1, stringBuf_L3.c_str());
  if (labelTx_t2) lv_label_set_text(labelTx_t2, stringBuf_L3.c_str());
  if (labelLog2_t1) lv_label_set_text(labelLog2_t1, stringBuf_L2.c_str());
  if (labelLog2_t2) lv_label_set_text(labelLog2_t2, stringBuf_L2.c_str());
  if (labelLog1_t1) lv_label_set_text(labelLog1_t1, stringBuf_L1.c_str());
  if (labelLog1_t2) lv_label_set_text(labelLog1_t2, stringBuf_L1.c_str());
}

void lvgl_clearAll() {
  stringBuf_L3 = "";
  stringBuf_L2 = "";
  stringBuf_L1 = "";
  if (labelTx_t1) lv_label_set_text(labelTx_t1, "Ready");
  if (labelTx_t2) lv_label_set_text(labelTx_t2, "Ready");
  if (labelLog1_t1) lv_label_set_text(labelLog1_t1, "");
  if (labelLog1_t2) lv_label_set_text(labelLog1_t2, "");
  if (labelLog2_t1) lv_label_set_text(labelLog2_t1, "");
  if (labelLog2_t2) lv_label_set_text(labelLog2_t2, "");
}

// ============================================================================
// EVENT HANDLERS  (tutti gira su Core 0 nel lvglTask)
// ============================================================================
void updateStatusLabels() {
  lv_label_set_text_fmt(labelWpm1, "WPM:%d", wpm);
  lv_label_set_text_fmt(labelWpm2, "WPM:%d", wpm);
  if (isMuted) {
    lv_label_set_text(labelVol1, "VOL:M");
    lv_label_set_text(labelVol2, "VOL:M");
  } else {
    lv_label_set_text_fmt(labelVol1, "VOL:%d", volumeUiLevel(volumeLevel));
    lv_label_set_text_fmt(labelVol2, "VOL:%d", volumeUiLevel(volumeLevel));
  }
  lv_label_set_text_fmt(labelFreq1, "FRQ:%d", audioTone);
  lv_label_set_text_fmt(labelFreq2, "FRQ:%d", audioTone);
  // Aggiorna anche tab SD freq e vol sono cambiati
  sdUpdateInfoLabel();
  sdUpdateWpmLabel();
}

void onWpmUp(lv_event_t *e) {
  // Se QRSS attivo, impedisci cambio WPM
  if (qrssMode != QRSS_OFF) {
    dbg.println("WPM locked in QRSS mode");
    return;
  }
  LOCK();
  int currentWPM = wpm;
  UNLOCK();

  // Se raggiungiamo 60, apri popup HSCW slider
  if (currentWPM == 60) {
    showPopupHscw(60);
    return;
  }

  // Altrimenti incrementa normalmente (solo se <60)
  if (currentWPM < 60) {
    LOCK();
    wpm = constrain(wpm + 1, MIN_WPM, 60);
    calculateMorseTiming();
    UNLOCK();
    postDisplay(DISP_WPM, wpm);
    savePreferences();
  }
}

void onWpmDown(lv_event_t *e) {
  // Se QRSS attivo, impedisci cambio WPM
  if (qrssMode != QRSS_OFF) {
    dbg.println("WPM locked in QRSS mode");
    return;
  }
  LOCK();
  int currentWPM = wpm;
  UNLOCK();

  // Se siamo in HSCW (>60) e premiamo -, apri popup per tornare a normale
  if (currentWPM > 60) {
    showPopupHscw(currentWPM);
    return;
  }
  // Altrimenti decrementa normalmente
  LOCK();
  wpm = constrain(wpm - 1, MIN_WPM, 60);
  calculateMorseTiming();
  UNLOCK();
  postDisplay(DISP_WPM, wpm);
  savePreferences();
  dbg.print("WPM: ");
  dbg.println(wpm);
}

void onVolUp(lv_event_t *e) {
  LOCK();
  changeVolume(constrain(volumeLevel - 1, 0, 4));
  UNLOCK();
  updateStatusLabels();
}
void onVolDown(lv_event_t *e) {
  LOCK();
  changeVolume(constrain(volumeLevel + 1, 0, 4));
  UNLOCK();
  updateStatusLabels();
}

void onFreqUp(lv_event_t *e) {
  LOCK();
  audioTone = constrain(audioTone + 50, MIN_FREQ, MAX_FREQ);
  UNLOCK();
  updateStatusLabels();
  savePreferences();
}
void onFreqDown(lv_event_t *e) {
  LOCK();
  audioTone = constrain(audioTone - 50, MIN_FREQ, MAX_FREQ);
  UNLOCK();
  updateStatusLabels();
  savePreferences();
}

// [FIX-1] onIambicMode: aggiorna solo variabile locale, il display
//         viene aggiornato direttamente qui (siamo nel lvglTask/Core 0)
void onIambicMode(lv_event_t *e) {
  LOCK();
  switch (currentMode) {
    case IAMBIC_A: currentMode = IAMBIC_B; break;
    case IAMBIC_B: currentMode = MANUAL; break;
    case MANUAL: currentMode = AUTO_MODE; break;
    case AUTO_MODE: currentMode = IAMBIC_A; break;
  }
  KeyerMode m = currentMode;
  UNLOCK();

  const char *txt;
  uint32_t col;
  switch (m) {
    case IAMBIC_A:
      txt = "IAMB-A";
      col = 0x0066CC;
      break;
    case IAMBIC_B:
      txt = "IAMB-B";
      col = 0x00AACC;
      break;
    case MANUAL:
      txt = "MANUAL";
      col = 0xFF8800;
      break;
    case AUTO_MODE:
      txt = "AUTO";
      col = 0xAA00AA;
      break;
    default:
      txt = "IAMB-B";
      col = 0x00AACC;
      break;
  }
  if (btnIambicMode1) {
    lv_label_set_text(lv_obj_get_child(btnIambicMode1, 0), txt);
    lv_obj_set_style_bg_color(btnIambicMode1, lv_color_hex(col), 0);
  }
  if (btnIambicMode2) {
    lv_label_set_text(lv_obj_get_child(btnIambicMode2, 0), txt);
    lv_obj_set_style_bg_color(btnIambicMode2, lv_color_hex(col), 0);
  }
}

static unsigned long msgBtnPressTime[7] = { 0 };
static bool msgBtnDown[7] = { false };

void handleMsgBtn(lv_event_t *e, int idx, String &msg) {
  lv_event_code_t code = lv_event_get_code(e);
  if (code == LV_EVENT_PRESSED) {
    msgBtnPressTime[idx] = millis();
    msgBtnDown[idx] = true;
  } else if (code == LV_EVENT_RELEASED && msgBtnDown[idx]) {
    msgBtnDown[idx] = false;
    unsigned long held = millis() - msgBtnPressTime[idx];
    if (held >= 800) {
      // Long press: apre editor messaggio
      showMsgEditor(idx);
    } else {
      // Short press: invia messaggio
      LOCK();
      if (idx == 6) {
        if (macroCustomized) buffer += macroMessage;
        else buffer += cqMessage + " " + nameMessage + " " + qthMessage + " " + rstMessage;
      } else {
        buffer += " ";
        buffer += msg;
      }
      isBufferMode = true;
      UNLOCK();
      postDisplay(DISP_KEYER_LABEL, 1);
    }
  }
}
void onCQ(lv_event_t *e) {
  handleMsgBtn(e, 0, cqMessage);
}
void onName(lv_event_t *e) {
  handleMsgBtn(e, 1, nameMessage);
}
void onAntRig(lv_event_t *e) {
  handleMsgBtn(e, 2, antRigMessage);
}
void onQth(lv_event_t *e) {
  handleMsgBtn(e, 3, qthMessage);
}
void onRst(lv_event_t *e) {
  handleMsgBtn(e, 4, rstMessage);
}
void onTest(lv_event_t *e) {
  handleMsgBtn(e, 5, testMessage);
}

void onClear(lv_event_t *e) {
  LOCK();
  buffer = "";
  stopRequested = true;
  isBufferMode = false;
  UNLOCK();
  postDisplay(DISP_CLEAR);
  if (btnKeyerMode) {
    lv_label_set_text(lv_obj_get_child(btnKeyerMode, 0), "KEYER");
    lv_obj_set_style_bg_color(btnKeyerMode, lv_color_hex(0xCCCC00), 0);
  }
}

void onKeyerMode(lv_event_t *e) {
  // Solo informativo - mostra stato corrente, nessun toggle manuale
  // Lo stato gestito automaticamente da addToBuffer e clearBuffer
}

void onTune(lv_event_t *e) {
  LOCK();
  isTuneMode = !isTuneMode;
  bool t = isTuneMode;
  UNLOCK();
  // Audio gestito dal morseTask; qui aggiorna solo colore pulsante
  // (il morseTask lo legge e attiva/disattiva il DAC)
  lv_obj_set_style_bg_color(btnTune,
                            t ? lv_color_hex(0xFF0000) : lv_palette_main(LV_PALETTE_GREY), 0);
  dbg.println(t ? "Tune ON" : "Tune OFF");
}

void onMacro(lv_event_t *e) {
  handleMsgBtn(e, 6, macroMessage);
}

void onStop(lv_event_t *e) {
  QsoLocal::stopPaddle();
  WebControl::setEnabled(false);
  TcpK3ng::cancelPeer();
  cancelTcpMorse(0);
  LOCK();
  stopRequested = true;
  beaconActive = false;
  isTuneMode = false;
  buffer = "";
  ditPaddleFlag = 0;
  dahPaddleFlag = 0;
  ditOnFlag = false;
  dahOnFlag = false;
  ditToneFlag = false;
  dahToneFlag = false;
  manual_ON = false;
  morseNum = 1;
  paddleChar = false;
  paddleSpace = false;
  UNLOCK();
  digitalWrite(MORSE_OUT, LOW);
  dac1.disable();
  postDisplay(DISP_TX_LED, 0);
  lv_obj_set_style_bg_color(btnTune, lv_palette_main(LV_PALETTE_GREY), 0);
  lv_obj_set_style_bg_color(btnBeacon, lv_palette_main(LV_PALETTE_GREY), 0);
  dbg.println("STOP");
}

void onRecalibrate(lv_event_t *e) {
  touchCalRequested = true;
}

void onProtocolToggle(lv_event_t *e) {
  winkeyMode = !winkeyMode;

  // Aggiorna UI
  if (btnProtocol) {
    lv_obj_t *label = lv_obj_get_child(btnProtocol, 0);
    if (winkeyMode) {
      lv_label_set_text(label, "Mode: WINKEY");
      lv_obj_set_style_bg_color(btnProtocol, lv_color_hex(0x0066CC), 0);
      Serial.flush();
      Serial.begin(1200);
    } else {
      lv_label_set_text(label, "Mode: K3NG");
      lv_obj_set_style_bg_color(btnProtocol, lv_color_hex(0x00AA00), 0);
      winkeyHostOpen = false;
      Serial.flush();
      Serial.begin(115200);
      dbg.println("\n>>> K3NG mode ACTIVE <<<");
      dbg.println("Type \\H for help");
    }
  }
  savePreferences();  // ricorda il protocollo scelto al prossimo riavvio
}

// Colore pulsante Mode: K3NG = verde, WINKEY = blu, WINKEY + host PC connesso = verde
void updateProtocolButton() {
  if (!btnProtocol) return;
  uint32_t col;
  if (!winkeyMode) col = 0x00AA00;          // K3NG
  else if (winkeyHostOpen) col = 0x00AA00;  // WinKey con host aperto
  else col = 0x0066CC;                      // WinKey in attesa
  lv_obj_set_style_bg_color(btnProtocol, lv_color_hex(col), 0);
}

// ============================================================================
// POPUP BEACON / CONTEST gestori press/release
// ============================================================================
static unsigned long beaconPressTime_btn = 0;
static bool beaconBtnDown = false;

void onBeacon(lv_event_t *e) {
  lv_event_code_t code = lv_event_get_code(e);
  if (code == LV_EVENT_PRESSED) {
    beaconPressTime_btn = millis();
    beaconBtnDown = true;
  } else if (code == LV_EVENT_RELEASED && beaconBtnDown) {
    beaconBtnDown = false;
    unsigned long held = millis() - beaconPressTime_btn;
    LOCK();
    bool active = beaconActive;
    UNLOCK();
    if (active) {
      LOCK();
      beaconActive = false;
      stopRequested = true;
      buffer = "";
      UNLOCK();
      lv_obj_set_style_bg_color(btnBeacon, lv_palette_main(LV_PALETTE_GREY), 0);
    } else if (held >= 800) {
      LOCK();
      beaconActive = true;
      lastBeaconTime = millis() - beaconInterval;
      UNLOCK();
      lv_obj_set_style_bg_color(btnBeacon, lv_color_hex(0xFF0000), 0);
    } else {
      showPopupBeacon();
    }
  }
}

static unsigned long contestPressTime_btn = 0;
static bool contestBtnDown = false;
static unsigned long contestLastRelease = 0;  // per doppio tocco
static int contestTapCount = 0;

void onContest(lv_event_t *e) {
  lv_event_code_t code = lv_event_get_code(e);

  if (code == LV_EVENT_PRESSED) {
    contestPressTime_btn = millis();
    contestBtnDown = true;
  } else if (code == LV_EVENT_RELEASED && contestBtnDown) {
    contestBtnDown = false;
    unsigned long held = millis() - contestPressTime_btn;
    unsigned long now = millis();

    if (held >= 1000) {
      // LONG PRESS >1s: invia RST + numero e incrementa
      contestTapCount = 0;
      sendContestMsg();
      LOCK();
      contestCounter++;
      if (contestCounter > 999) contestCounter = 1;
      int cc = contestCounter;
      UNLOCK();
      preferences.putInt("contestcnt", cc);
      char buf[12];
      snprintf(buf, sizeof(buf), "CTEST\n%03d", cc);
      if (btnContest) lv_label_set_text(lv_obj_get_child(btnContest, 0), buf);
      dbg.printf("Contest TX sent, next=%d\n", cc);

    } else if (held >= 400) {
      // PRESS 400-1000ms: apri popup setting
      contestTapCount = 0;
      showPopupContest();

    } else {
      // SHORT TAP <400ms: conta per doppio tocco
      if (now - contestLastRelease < 400) {
        // Secondo tocco rapido = RESET
        contestTapCount = 0;
        LOCK();
        contestCounter = 1;
        UNLOCK();
        preferences.putInt("contestcnt", 1);
        if (btnContest) lv_label_set_text(lv_obj_get_child(btnContest, 0), "CONTEST");
        dbg.println("Contest reset to 1");
        contestLastRelease = 0;  // impedisce terzo tocco
      } else {
        // Primo tocco: aspetta il secondo
        contestTapCount = 1;
        contestLastRelease = now;
      }
    }
  }
}

// ============================================================================
// POPUP HELPERS
// ============================================================================
lv_obj_t *createPopupBase(const char *title) {
  lv_obj_t *overlay = lv_obj_create(lv_scr_act());
  lv_obj_set_size(overlay, screenWidth, screenHeight);
  lv_obj_set_pos(overlay, 0, 0);
  lv_obj_set_style_bg_color(overlay, lv_color_hex(0x000000), 0);
  lv_obj_set_style_bg_opa(overlay, LV_OPA_60, 0);
  lv_obj_set_style_border_width(overlay, 0, 0);
  lv_obj_clear_flag(overlay, LV_OBJ_FLAG_SCROLLABLE);
  popupBox = overlay;
  lv_obj_t *box = lv_obj_create(overlay);
  lv_obj_set_size(box, 240, 140);
  lv_obj_align(box, LV_ALIGN_CENTER, 0, 0);
  lv_obj_set_style_bg_color(box, lv_color_hex(0x1A1A2E), 0);
  lv_obj_set_style_border_color(box, lv_color_hex(0x0066CC), 0);
  lv_obj_set_style_border_width(box, 2, 0);
  lv_obj_set_style_radius(box, 8, 0);
  lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_t *lT = lv_label_create(box);
  lv_label_set_text(lT, title);
  lv_obj_set_style_text_color(lT, lv_color_hex(0xFFFFFF), 0);
  lv_obj_set_style_text_font(lT, &lv_font_montserrat_14, 0);
  lv_obj_align(lT, LV_ALIGN_TOP_MID, 0, 0);  //0,0 era 0, 6
  return box;
}

void closePopup() {
  if (popupBox) {
    lv_obj_del(popupBox);
    popupBox = NULL;
    popupValueLabel = NULL;
  }
}

void onPopupCancel(lv_event_t *e) {
  closePopup();
}

// ============================================================================
// EDITOR MESSAGGI  — tastiera LVGL, long press su CQ/NAME/ecc
// ============================================================================
static const char *msgNames[] = { "CQ", "NAME", "ANT/RIG", "QTH", "RST", "TEST", "MACRO" };

static String *macroAt(unsigned index) {
  String *const items[] = {&cqMessage, &nameMessage, &antRigMessage, &qthMessage, &rstMessage, &testMessage, &macroMessage};
  return index < 7 ? items[index] : nullptr;
}

bool WebManage::readMacro(unsigned index, char *out, size_t capacity) {
  const String *msg = macroAt(index);
  if (!msg) return false;
  LOCK();
  const bool fits = msg->length() < capacity;
  if (fits) memcpy(out, msg->c_str(), msg->length() + 1);
  UNLOCK();
  return fits;
}

bool WebManage::saveMacro(unsigned index, const char *text) {
  String *msg = macroAt(index);
  if (!msg || macroSaveBusy.exchange(true)) return false;
  String value(text);
  value.toUpperCase();
  Preferences settings;
  char key[5];
  snprintf(key, sizeof(key), "msg%u", index);
  bool ok = false;
  if (value.length() == strlen(text) && settings.begin("cyd-morse", false)) {
    const size_t written = settings.putString(key, value);
    ok = written ? written == value.length() : value.isEmpty() && settings.getString(key, "!").isEmpty();
    settings.end();
    if (ok) {
      LOCK();
      *msg = std::move(value);
      if (index == 6) macroCustomized = true;
      UNLOCK();
    }
  }
  macroSaveBusy.store(false);
  return ok;
}

void onMsgEditorSave(lv_event_t *e) {
  if (!msgEditorTA || msgEditIndex < 0) return;
  if (!WebManage::saveMacro(msgEditIndex, lv_textarea_get_text(msgEditorTA))) {
    dbg.println("[MACRO] Salvataggio non riuscito");
    return;
  }

  // Chiudi editor
  if (msgEditorKb) {
    lv_obj_del(msgEditorKb);
    msgEditorKb = NULL;
  }
  if (msgEditorBox) {
    lv_obj_del(msgEditorBox);
    msgEditorBox = NULL;
    msgEditorTA = NULL;
  }
}

void onMsgEditorCancel(lv_event_t *e) {
  if (msgEditorKb) {
    lv_obj_del(msgEditorKb);
    msgEditorKb = NULL;
  }
  if (msgEditorBox) {
    lv_obj_del(msgEditorBox);
    msgEditorBox = NULL;
    msgEditorTA = NULL;
  }
}

void showMsgEditor(int idx) {

  msgEditIndex = idx;

  const String *message = idx < 0 ? nullptr : macroAt(unsigned(idx));
  LOCK();
  String current = idx == 6 && !macroCustomized
      ? cqMessage + " " + nameMessage + " " + qthMessage + " " + rstMessage
      : message ? *message : "";
  UNLOCK();

  // Overlay fullscreen 320x240

  lv_obj_t *overlay = lv_obj_create(lv_scr_act());
  lv_obj_set_size(overlay, 320, 240);
  lv_obj_set_style_bg_color(overlay, lv_color_hex(0x0A0A1A), 0);
  lv_obj_set_style_bg_opa(overlay, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(overlay, 0, 0);
  lv_obj_set_style_pad_all(overlay, 0, 0);
  lv_obj_clear_flag(overlay, LV_OBJ_FLAG_SCROLLABLE);
  msgEditorBox = overlay;

  //
  // Titolo
  //
  char title[32];
  snprintf(title, sizeof(title), "Edit: %s",
           idx >= 0 && idx < 7 ? msgNames[idx] : "MSG");

  lv_obj_t *lTitle = lv_label_create(overlay);
  lv_label_set_text(lTitle, title);
  lv_obj_set_style_text_color(lTitle, lv_color_hex(0xFFFF00), 0);
  lv_obj_set_style_text_font(lTitle, &lv_font_montserrat_12, 0);
  lv_obj_set_pos(lTitle, 6, 2);

  //
  // Textarea
  //
  lv_obj_t *ta = lv_textarea_create(overlay);
  lv_obj_set_size(ta, 308, 34);
  lv_obj_set_pos(ta, 6, 16);
  lv_textarea_set_text(ta, current.c_str());
  lv_textarea_set_one_line(ta, true);
  lv_textarea_set_max_length(ta, idx == 6 ? max(192u, unsigned(current.length())) : 60u);
  lv_obj_set_style_text_font(ta, &lv_font_montserrat_12, 0);
  lv_obj_set_style_pad_all(ta, 4, 0);
  msgEditorTA = ta;

  //
  // Bottoni centrati
  //
  int btnW = 90;
  int gap = 12;
  int totalW = btnW * 2 + gap;
  int startX = (320 - totalW) / 2;

  lv_obj_t *btnSave = lv_btn_create(overlay);
  lv_obj_set_size(btnSave, btnW, 24);
  lv_obj_set_pos(btnSave, startX, 52);
  lv_obj_set_style_bg_color(btnSave, lv_color_hex(0x007700), 0);

  lv_obj_t *lS = lv_label_create(btnSave);
  lv_label_set_text(lS, "SAVE");
  lv_obj_set_style_text_font(lS, &lv_font_montserrat_12, 0);
  lv_obj_center(lS);

  lv_obj_add_event_cb(btnSave, onMsgEditorSave,
                      LV_EVENT_CLICKED, NULL);

  lv_obj_t *btnCnl = lv_btn_create(overlay);
  lv_obj_set_size(btnCnl, btnW, 24);
  lv_obj_set_pos(btnCnl, startX + btnW + gap, 52);
  lv_obj_set_style_bg_color(btnCnl, lv_color_hex(0x770000), 0);

  lv_obj_t *lC = lv_label_create(btnCnl);
  lv_label_set_text(lC, "CANCEL");
  lv_obj_set_style_text_font(lC, &lv_font_montserrat_12, 0);
  lv_obj_center(lC);

  lv_obj_add_event_cb(btnCnl, onMsgEditorCancel,
                      LV_EVENT_CLICKED, NULL);


  // Tastiera 4 righe compatta

  lv_obj_t *kb = createEditorKeyboard(overlay, ta, LV_KEYBOARD_MODE_TEXT_UPPER);

  msgEditorKb = kb;
}

// --- RATIO ---
void onRatioMinus(lv_event_t *e) {
  if (tempRatio > 2.5f) tempRatio -= 0.1f;
  if (tempRatio < 2.5f) tempRatio = 2.5f;
  char b[16];
  snprintf(b, sizeof(b), "%.1f", tempRatio);
  lv_label_set_text(popupValueLabel, b);
}
void onRatioPlus(lv_event_t *e) {
  if (tempRatio < 4.0f) tempRatio += 0.1f;
  if (tempRatio > 4.0f) tempRatio = 4.0f;
  char b[16];
  snprintf(b, sizeof(b), "%.1f", tempRatio);
  lv_label_set_text(popupValueLabel, b);
}
void onRatioSave(lv_event_t *e) {
  LOCK();
  dahRatio = tempRatio;
  calculateMorseTiming();
  UNLOCK();
  savePreferences();
  closePopup();
}
void onRatio(lv_event_t *e) {
  showPopupRatio();
}
void showPopupRatio() {
  tempRatio = dahRatio;
  lv_obj_t *box = createPopupBase("DAH:DIT RATIO");
  lv_obj_t *bM = lv_btn_create(box);
  lv_obj_set_size(bM, 36, 36);
  lv_obj_align(bM, LV_ALIGN_LEFT_MID, 8, 0);
  lv_label_set_text(lv_label_create(bM), "-");
  lv_obj_center(lv_obj_get_child(bM, 0));
  lv_obj_add_event_cb(bM, onRatioMinus, LV_EVENT_CLICKED, NULL);
  popupValueLabel = lv_label_create(box);
  char b[16];
  snprintf(b, sizeof(b), "%.1f", tempRatio);
  lv_label_set_text(popupValueLabel, b);
  lv_obj_set_style_text_font(popupValueLabel, &lv_font_montserrat_20, 0);
  lv_obj_set_style_text_color(popupValueLabel, lv_color_hex(0xFFFF00), 0);
  lv_obj_align(popupValueLabel, LV_ALIGN_CENTER, 0, 0);
  lv_obj_t *bP = lv_btn_create(box);
  lv_obj_set_size(bP, 36, 36);
  lv_obj_align(bP, LV_ALIGN_RIGHT_MID, -8, 0);
  lv_label_set_text(lv_label_create(bP), "+");
  lv_obj_center(lv_obj_get_child(bP, 0));
  lv_obj_add_event_cb(bP, onRatioPlus, LV_EVENT_CLICKED, NULL);
  lv_obj_t *note = lv_label_create(box);
  lv_label_set_text(note, "(2.5 - 4.0)");
  lv_obj_set_style_text_color(note, lv_color_hex(0xAAAAAA), 0);
  lv_obj_set_style_text_font(note, &lv_font_montserrat_12, 0);
  lv_obj_align(note, LV_ALIGN_BOTTOM_MID, 0, -30);
  lv_obj_t *bS = lv_btn_create(box);
  lv_obj_set_size(bS, 80, 28);
  lv_obj_align(bS, LV_ALIGN_BOTTOM_LEFT, 8, -4);
  lv_obj_set_style_bg_color(bS, lv_color_hex(0x00AA00), 0);
  lv_label_set_text(lv_label_create(bS), "SAVE");
  lv_obj_center(lv_obj_get_child(bS, 0));
  lv_obj_add_event_cb(bS, onRatioSave, LV_EVENT_CLICKED, NULL);
  lv_obj_t *bC = lv_btn_create(box);
  lv_obj_set_size(bC, 80, 28);
  lv_obj_align(bC, LV_ALIGN_BOTTOM_RIGHT, -8, -4);
  lv_obj_set_style_bg_color(bC, lv_color_hex(0xAA0000), 0);
  lv_label_set_text(lv_label_create(bC), "CANCEL");
  lv_obj_center(lv_obj_get_child(bC, 0));
  lv_obj_add_event_cb(bC, onPopupCancel, LV_EVENT_CLICKED, NULL);
}

// --- WEIGHT ---
void onWeightMinus(lv_event_t *e) {
  if (tempWeight > 0.8f) tempWeight -= 0.05f;
  if (tempWeight < 0.8f) tempWeight = 0.8f;
  char b[16];
  snprintf(b, sizeof(b), "%.2f", tempWeight);
  lv_label_set_text(popupValueLabel, b);
}
void onWeightPlus(lv_event_t *e) {
  if (tempWeight < 1.2f) tempWeight += 0.05f;
  if (tempWeight > 1.2f) tempWeight = 1.2f;
  char b[16];
  snprintf(b, sizeof(b), "%.2f", tempWeight);
  lv_label_set_text(popupValueLabel, b);
}
void onWeightSave(lv_event_t *e) {
  LOCK();
  spacing_Weight = tempWeight;
  calculateMorseTiming();
  UNLOCK();
  savePreferences();
  closePopup();
}
void onWeight(lv_event_t *e) {
  showPopupWeight();
}
void showPopupWeight() {
  tempWeight = spacing_Weight;
  lv_obj_t *box = createPopupBase("SPACING WEIGHT");
  lv_obj_t *bM = lv_btn_create(box);
  lv_obj_set_size(bM, 36, 36);
  lv_obj_align(bM, LV_ALIGN_LEFT_MID, 8, 0);
  lv_label_set_text(lv_label_create(bM), "-");
  lv_obj_center(lv_obj_get_child(bM, 0));
  lv_obj_add_event_cb(bM, onWeightMinus, LV_EVENT_CLICKED, NULL);
  popupValueLabel = lv_label_create(box);
  char b[16];
  snprintf(b, sizeof(b), "%.2f", tempWeight);
  lv_label_set_text(popupValueLabel, b);
  lv_obj_set_style_text_font(popupValueLabel, &lv_font_montserrat_20, 0);
  lv_obj_set_style_text_color(popupValueLabel, lv_color_hex(0xFFFF00), 0);
  lv_obj_align(popupValueLabel, LV_ALIGN_CENTER, 0, 0);
  lv_obj_t *bP = lv_btn_create(box);
  lv_obj_set_size(bP, 36, 36);
  lv_obj_align(bP, LV_ALIGN_RIGHT_MID, -8, 0);
  lv_label_set_text(lv_label_create(bP), "+");
  lv_obj_center(lv_obj_get_child(bP, 0));
  lv_obj_add_event_cb(bP, onWeightPlus, LV_EVENT_CLICKED, NULL);
  lv_obj_t *note = lv_label_create(box);
  lv_label_set_text(note, "(0.80 - 1.20)");
  lv_obj_set_style_text_color(note, lv_color_hex(0xAAAAAA), 0);
  lv_obj_set_style_text_font(note, &lv_font_montserrat_12, 0);
  lv_obj_align(note, LV_ALIGN_BOTTOM_MID, 0, -30);
  lv_obj_t *bS = lv_btn_create(box);
  lv_obj_set_size(bS, 80, 28);
  lv_obj_align(bS, LV_ALIGN_BOTTOM_LEFT, 8, -4);
  lv_obj_set_style_bg_color(bS, lv_color_hex(0x00AA00), 0);
  lv_label_set_text(lv_label_create(bS), "SAVE");
  lv_obj_center(lv_obj_get_child(bS, 0));
  lv_obj_add_event_cb(bS, onWeightSave, LV_EVENT_CLICKED, NULL);
  lv_obj_t *bC = lv_btn_create(box);
  lv_obj_set_size(bC, 80, 28);
  lv_obj_align(bC, LV_ALIGN_BOTTOM_RIGHT, -8, -4);
  lv_obj_set_style_bg_color(bC, lv_color_hex(0xAA0000), 0);
  lv_label_set_text(lv_label_create(bC), "CANCEL");
  lv_obj_center(lv_obj_get_child(bC, 0));
  lv_obj_add_event_cb(bC, onPopupCancel, LV_EVENT_CLICKED, NULL);
}

// --- PAD.REV ---
void onPadRevToggle(lv_event_t *e) {
  tempPadRev = !tempPadRev;
  lv_label_set_text(popupValueLabel, tempPadRev ? "REVERSED" : "NORMAL");
  lv_obj_set_style_text_color(popupValueLabel,
                              tempPadRev ? lv_color_hex(0xFF6600) : lv_color_hex(0x00FF00), 0);
}
void onPadRevSave(lv_event_t *e) {
  LOCK();
  paddleReversed = tempPadRev;
  UNLOCK();
  savePreferences();
  lv_obj_set_style_bg_color(btnPadRev,
                            paddleReversed ? lv_color_hex(0xFF6600) : lv_palette_main(LV_PALETTE_GREY), 0);
  closePopup();
}
void onPadRev(lv_event_t *e) {
  showPopupPadRev();
}
void showPopupPadRev() {
  tempPadRev = paddleReversed;
  lv_obj_t *box = createPopupBase("PADDLE REVERSE");
  lv_obj_t *bT = lv_btn_create(box);
  lv_obj_set_size(bT, 140, 40);
  lv_obj_align(bT, LV_ALIGN_CENTER, 0, 0);
  lv_obj_set_style_bg_color(bT, lv_color_hex(0x0055AA), 0);
  lv_label_set_text(lv_label_create(bT), "TOGGLE");
  lv_obj_center(lv_obj_get_child(bT, 0));
  lv_obj_add_event_cb(bT, onPadRevToggle, LV_EVENT_CLICKED, NULL);
  popupValueLabel = lv_label_create(box);
  lv_label_set_text(popupValueLabel, tempPadRev ? "REVERSED" : "NORMAL");
  lv_obj_set_style_text_font(popupValueLabel, &lv_font_montserrat_16, 0);
  lv_obj_set_style_text_color(popupValueLabel,
                              tempPadRev ? lv_color_hex(0xFF6600) : lv_color_hex(0x00FF00), 0);
  lv_obj_align(popupValueLabel, LV_ALIGN_TOP_MID, 0, 26);
  lv_obj_t *bS = lv_btn_create(box);
  lv_obj_set_size(bS, 80, 28);
  lv_obj_align(bS, LV_ALIGN_BOTTOM_LEFT, 8, -4);
  lv_obj_set_style_bg_color(bS, lv_color_hex(0x00AA00), 0);
  lv_label_set_text(lv_label_create(bS), "SAVE");
  lv_obj_center(lv_obj_get_child(bS, 0));
  lv_obj_add_event_cb(bS, onPadRevSave, LV_EVENT_CLICKED, NULL);
  lv_obj_t *bC = lv_btn_create(box);
  lv_obj_set_size(bC, 80, 28);
  lv_obj_align(bC, LV_ALIGN_BOTTOM_RIGHT, -8, -4);
  lv_obj_set_style_bg_color(bC, lv_color_hex(0xAA0000), 0);
  lv_label_set_text(lv_label_create(bC), "CANCEL");
  lv_obj_center(lv_obj_get_child(bC, 0));
  lv_obj_add_event_cb(bC, onPopupCancel, LV_EVENT_CLICKED, NULL);
}

// --- BEACON ---
void onBeaconMinus(lv_event_t *e) {
  if (tempBeacon > 10) tempBeacon -= 10;
  char b[16];
  snprintf(b, sizeof(b), "%d s", tempBeacon);
  lv_label_set_text(popupValueLabel, b);
}
void onBeaconPlus(lv_event_t *e) {
  if (tempBeacon < 300) tempBeacon += 10;
  char b[16];
  snprintf(b, sizeof(b), "%d s", tempBeacon);
  lv_label_set_text(popupValueLabel, b);
}
void onBeaconSave(lv_event_t *e) {
  LOCK();
  beaconIntervalSec = tempBeacon;
  beaconInterval = (unsigned long)tempBeacon * 1000UL;
  UNLOCK();
  savePreferences();
  closePopup();
}
void showPopupBeacon() {
  tempBeacon = beaconIntervalSec;
  lv_obj_t *box = createPopupBase("BEACON INTERVAL");
  lv_obj_t *bM = lv_btn_create(box);
  lv_obj_set_size(bM, 36, 36);
  lv_obj_align(bM, LV_ALIGN_LEFT_MID, 8, 0);
  lv_label_set_text(lv_label_create(bM), "-");
  lv_obj_center(lv_obj_get_child(bM, 0));
  lv_obj_add_event_cb(bM, onBeaconMinus, LV_EVENT_CLICKED, NULL);
  popupValueLabel = lv_label_create(box);
  char b[16];
  snprintf(b, sizeof(b), "%d s", tempBeacon);
  lv_label_set_text(popupValueLabel, b);
  lv_obj_set_style_text_font(popupValueLabel, &lv_font_montserrat_20, 0);
  lv_obj_set_style_text_color(popupValueLabel, lv_color_hex(0xFFFF00), 0);
  lv_obj_align(popupValueLabel, LV_ALIGN_CENTER, 0, 0);
  lv_obj_t *bP = lv_btn_create(box);
  lv_obj_set_size(bP, 36, 36);
  lv_obj_align(bP, LV_ALIGN_RIGHT_MID, -8, 0);
  lv_label_set_text(lv_label_create(bP), "+");
  lv_obj_center(lv_obj_get_child(bP, 0));
  lv_obj_add_event_cb(bP, onBeaconPlus, LV_EVENT_CLICKED, NULL);
  lv_obj_t *note = lv_label_create(box);
  lv_label_set_text(note, "(10 - 300 sec)");
  lv_obj_set_style_text_color(note, lv_color_hex(0xAAAAAA), 0);
  lv_obj_set_style_text_font(note, &lv_font_montserrat_12, 0);
  lv_obj_align(note, LV_ALIGN_BOTTOM_MID, 0, -30);
  lv_obj_t *bS = lv_btn_create(box);
  lv_obj_set_size(bS, 80, 28);
  lv_obj_align(bS, LV_ALIGN_BOTTOM_LEFT, 8, -4);
  lv_obj_set_style_bg_color(bS, lv_color_hex(0x00AA00), 0);
  lv_label_set_text(lv_label_create(bS), "SAVE");
  lv_obj_center(lv_obj_get_child(bS, 0));
  lv_obj_add_event_cb(bS, onBeaconSave, LV_EVENT_CLICKED, NULL);
  lv_obj_t *bC = lv_btn_create(box);
  lv_obj_set_size(bC, 80, 28);
  lv_obj_align(bC, LV_ALIGN_BOTTOM_RIGHT, -8, -4);
  lv_obj_set_style_bg_color(bC, lv_color_hex(0xAA0000), 0);
  lv_label_set_text(lv_label_create(bC), "CANCEL");
  lv_obj_center(lv_obj_get_child(bC, 0));
  lv_obj_add_event_cb(bC, onPopupCancel, LV_EVENT_CLICKED, NULL);
}

// --- CONTEST ---
void onContestMinus(lv_event_t *e) {
  if (tempContest > 1) tempContest--;
  char b[8];
  snprintf(b, sizeof(b), "%d", tempContest);
  lv_label_set_text(popupValueLabel, b);
}
void onContestPlus(lv_event_t *e) {
  if (tempContest < 999) tempContest++;
  char b[8];
  snprintf(b, sizeof(b), "%d", tempContest);
  lv_label_set_text(popupValueLabel, b);
}
void onContestSave(lv_event_t *e) {
  LOCK();
  contestCounter = tempContest;
  UNLOCK();
  preferences.putInt("contestcnt", contestCounter);
  closePopup();
}
void showPopupContest() {
  LOCK();
  tempContest = contestCounter;
  UNLOCK();
  lv_obj_t *box = createPopupBase("CONTEST COUNTER");
  lv_obj_t *bM = lv_btn_create(box);
  lv_obj_set_size(bM, 36, 36);
  lv_obj_align(bM, LV_ALIGN_LEFT_MID, 8, 0);
  lv_label_set_text(lv_label_create(bM), "-");
  lv_obj_center(lv_obj_get_child(bM, 0));
  lv_obj_add_event_cb(bM, onContestMinus, LV_EVENT_CLICKED, NULL);
  popupValueLabel = lv_label_create(box);
  char b[8];
  snprintf(b, sizeof(b), "%d", tempContest);
  lv_label_set_text(popupValueLabel, b);
  lv_obj_set_style_text_font(popupValueLabel, &lv_font_montserrat_20, 0);
  lv_obj_set_style_text_color(popupValueLabel, lv_color_hex(0xFFFF00), 0);
  lv_obj_align(popupValueLabel, LV_ALIGN_CENTER, 0, 0);
  lv_obj_t *bP = lv_btn_create(box);
  lv_obj_set_size(bP, 36, 36);
  lv_obj_align(bP, LV_ALIGN_RIGHT_MID, -8, 0);
  lv_label_set_text(lv_label_create(bP), "+");
  lv_obj_center(lv_obj_get_child(bP, 0));
  lv_obj_add_event_cb(bP, onContestPlus, LV_EVENT_CLICKED, NULL);
  lv_obj_t *note = lv_label_create(box);
  lv_label_set_text(note, "(1 - 999)");
  lv_obj_set_style_text_color(note, lv_color_hex(0xAAAAAA), 0);
  lv_obj_set_style_text_font(note, &lv_font_montserrat_12, 0);
  lv_obj_align(note, LV_ALIGN_BOTTOM_MID, 0, -30);
  lv_obj_t *bS = lv_btn_create(box);
  lv_obj_set_size(bS, 80, 28);
  lv_obj_align(bS, LV_ALIGN_BOTTOM_LEFT, 8, -4);
  lv_obj_set_style_bg_color(bS, lv_color_hex(0x00AA00), 0);
  lv_label_set_text(lv_label_create(bS), "SAVE");
  lv_obj_center(lv_obj_get_child(bS, 0));
  lv_obj_add_event_cb(bS, onContestSave, LV_EVENT_CLICKED, NULL);
  lv_obj_t *bC = lv_btn_create(box);
  lv_obj_set_size(bC, 80, 28);
  lv_obj_align(bC, LV_ALIGN_BOTTOM_RIGHT, -8, -4);
  lv_obj_set_style_bg_color(bC, lv_color_hex(0xAA0000), 0);
  lv_label_set_text(lv_label_create(bC), "CANCEL");
  lv_obj_center(lv_obj_get_child(bC, 0));
  lv_obj_add_event_cb(bC, onPopupCancel, LV_EVENT_CLICKED, NULL);
}

// ============================================================================
// MORSE LOGIC  tutto in morseTask (Core 1); NESSUNA chiamata lv_*
// ============================================================================

void addToBuffer(String msg) {
  LOCK();
  buffer += msg;
  isBufferMode = true;
  UNLOCK();
  postDisplay(DISP_KEYER_LABEL, 1);
}

void clearBuffer() {
  LOCK();
  buffer = "";
  stopRequested = false;
  isBufferMode = false;
  UNLOCK();
  postDisplay(DISP_KEYER_LABEL, 0);
}

void sendContestMsg() {
  char numStr[5];
  snprintf(numStr, sizeof(numStr), " %03d", contestCounter);
  LOCK();
  String msg = rstMessage + String(numStr);
  UNLOCK();
  addToBuffer(msg);
  LOCK();
  contestActive = true;
  UNLOCK();
}

// [FIX-2] morseToneOn/Off usano morseDelay invece di delay()
void morseToneOn(int ms) {
  if (Trainer::phase() == Trainer::Phase::Stopping) return;
  if (morseTcpSession && !tcpElementAllowed()) return;
  LOCK();
  bool muted = isMuted;
  dac_cosine_atten_t vol = toneVol;
  int freq = audioTone;
  bool txOn = txEnabled;
  UNLOCK();
  if ((morseTcpSession & WebControl::SessionBit) && !tcpElementAllowed()) return;
  if (txOn) setRfHigh();  // \X: key fisico solo se TX abilitato
  if (!muted) {
    dac1.outputCW(freq, vol);
    dac1.enable();
  }  // sidetone sempre
  postDisplay(DISP_TX_LED, 1);
  morseDelay(ms);
  digitalWrite(MORSE_OUT, LOW);
  dac1.disable();
  postDisplay(DISP_TX_LED, 0);
}

void morseToneOff(int ms) {
  morseDelay(ms);
}

void sendDit(int ditLen) {
  morseToneOn(ditLen);
  LOCK();
  int es = (int)elemSpace;
  UNLOCK();
  morseToneOff(Trainer::active() ? Trainer::ditMs() : es);
}

void sendDah(int dahLen) {
  morseToneOn(dahLen);
  LOCK();
  int es = (int)elemSpace;
  UNLOCK();
  morseToneOff(Trainer::active() ? Trainer::ditMs() : es);
}

void sendFromBuffer() {
  LOCK();
  if (stopRequested) {
    buffer = "";
    stopRequested = false;
    isBufferMode = false;
    UNLOCK();
    postDisplay(DISP_KEYER_LABEL, 0);
    return;
  }

  const bool remote = buffer.isEmpty();
  if (remote && tcpMorseOwner != remoteSessionFor(tcpMorseOwner)) {
    tcpMorse = "";
    tcpMorseOwner = 0;
  }
  String &pending = remote ? tcpMorse : buffer;
  if (!pending.length() || (remote && (!paddleIdle() || ditOnFlag || dahOnFlag || manual_ON))) {
    UNLOCK();
    return;
  }

  if (!remote && winkeyMode && wkPaused) {  // Winkey: comando 0x06 Pause
    UNLOCK();
    return;
  }
  if (!remote) wkTxBusy = true;  // visibile al parser Winkey: la trasmissione non e' ancora finita
  morseBufferBusy = true;
  if (remote) {
    morseTcpSession = tcpMorseOwner;
    morseTcpSequence = tcpCancelSequence.load();
    morseTcpInterrupted = false;
  }
  const char c = pending.charAt(0);

  // Token dei comandi Winkey "buffered" (0x01..0x06): eseguiti in ordine col testo
  if (!remote && winkeyMode && (uint8_t)c >= 0x01 && (uint8_t)c <= 0x06) {
    const int need = winkeyTokenLen((uint8_t)c);
    uint8_t tok[3] = { 0, 0, 0 };
    for (int i = 0; i < need && i < (int)pending.length(); i++) tok[i] = (uint8_t)pending.charAt(i);
    pending.remove(0, need);
    const bool tokEmpty = pending.isEmpty();
    UNLOCK();
    winkeyRunToken(tok);
    wkTxBusy = false;
    morseBufferBusy = false;
    if (tokEmpty) {
      LOCK();
      isBufferMode = false;
      UNLOCK();
      postDisplay(DISP_KEYER_LABEL, 0);
    }
    return;
  }

  String prosign;
  int consumed = 1;
  if (c == '<') {
    const int closeIdx = pending.indexOf('>');
    if (closeIdx > 1 && closeIdx <= 4) {
      prosign = pending.substring(1, closeIdx);
      prosign.toUpperCase();
      consumed = closeIdx + 1;
    }
  }

  pending.remove(0, consumed);
  const bool empty = pending.isEmpty();
  UNLOCK();
  if (prosign.length()) {
    if (!remote) dbg.printf("<%s>", prosign.c_str());
    sendProsign(prosign);
  } else {
    if (!remote) {
      dbg.print(c);       // eco console K3NG (muto in modalita' Winkey)
      winkeyEchoChar(c);     // eco verso l'host Winkey (solo winkeyMode + host aperto)
    }
    sendMorseChar(c);
  }

  if (remote && morseTcpInterrupted) {
    LOCK();
    if (tcpMorseOwner == morseTcpSession && tcpCancelSequence.load() == morseTcpSequence) {
      tcpMorse = "";
      tcpMorseOwner = 0;
    }
    UNLOCK();
  }
  morseTcpSession = 0;
  morseBufferBusy = false;
  wkTxBusy = false;
  if (!remote && empty) {
    LOCK();
    isBufferMode = false;
    UNLOCK();
    postDisplay(DISP_KEYER_LABEL, 0);
  }
}

// Winkey "merge letters": due lettere unite in un prosign (nessuno spazio tra le due)
void sendMerged(char a, char b) {
  sendNoCharSpace = true;
  sendMorseChar(a);
  sendNoCharSpace = false;
  sendMorseChar(b);
}

// ============================================================================
// PROSIGN — invia sequenza senza inter-char space
// Convenzione: <AR> <SK> <BT> <KN> <AS> <SN> <HH> <CL>
// ============================================================================
void sendProsign(const String &code) {
  LOCK();
  int ditLen = (int)ditLength;
  int dahLen = (int)dahLength;
  // sendDit/sendDah already include the final element gap.
  const int csAfterElement = (int)charSpace - (int)elemSpace;
  int cs = qrssMode != QRSS_OFF ? (int)charSpace : max(0, csAfterElement);
  UNLOCK();

  // Mappa prosign -> sequenza dit/dah
  if (code == "AR") {
    sendDit(ditLen);
    sendDah(dahLen);
    sendDit(ditLen);
    sendDah(dahLen);
    sendDit(ditLen);
  } else if (code == "SK") {
    sendDit(ditLen);
    sendDit(ditLen);
    sendDit(ditLen);
    sendDah(dahLen);
    sendDit(ditLen);
    sendDah(dahLen);
  } else if (code == "BT") {
    sendDah(dahLen);
    sendDit(ditLen);
    sendDit(ditLen);
    sendDit(ditLen);
    sendDah(dahLen);
  } else if (code == "KN") {
    sendDah(dahLen);
    sendDit(ditLen);
    sendDah(dahLen);
    sendDah(dahLen);
    sendDit(ditLen);
  } else if (code == "AS") {
    sendDit(ditLen);
    sendDah(dahLen);
    sendDit(ditLen);
    sendDit(ditLen);
    sendDit(ditLen);
  } else if (code == "SN") {
    sendDit(ditLen);
    sendDit(ditLen);
    sendDit(ditLen);
    sendDah(dahLen);
    sendDit(ditLen);
  } else if (code == "HH") {
    sendDit(ditLen);
    sendDit(ditLen);
    sendDit(ditLen);
    sendDit(ditLen);
    sendDit(ditLen);
    sendDit(ditLen);
    sendDit(ditLen);
    sendDit(ditLen);
  } else if (code == "CL") {
    sendDah(dahLen);
    sendDit(ditLen);
    sendDah(dahLen);
    sendDit(ditLen);
    sendDit(ditLen);
    sendDit(ditLen);
    sendDah(dahLen);
    sendDit(ditLen);
  } else {
    // Prosign non riconosciuto: invia le lettere normalmente con spazio
    dbg.printf("[PROSIGN] Unknown: <%s> - sending as letters\n", code.c_str());
    for (int i = 0; i < code.length(); i++) {
      sendMorseChar(code.charAt(i));
    }
    return;
  }

  morseToneOff(cs);  // inter-char space dopo il prosign
  // Mostra sul display come <XX>
  String disp = "<" + code + ">";
  for (int i = 0; i < disp.length(); i++) {
    const char c = disp.charAt(i);
    postDisplayChar(c);
    if (!morseTcpSession || !morseTcpInterrupted) WebControl::recordCharacter(c, morseTcpSession);
  }
}

static bool sendNoCharSpace = false;  // true: salta lo spazio dopo il carattere (merge)
void sendMorseChar(char c) {
  c = toupper(c);
  LOCK();
  int ditLen = (int)ditLength;
  int dahLen = (int)dahLength;
  // sendDit/sendDah already include the final element gap.
  const int csAfterElement = (int)charSpace - (int)elemSpace;
  int cs = qrssMode != QRSS_OFF ? (int)charSpace : max(0, csAfterElement);
  int ws = qrssMode != QRSS_OFF ? (int)(wordSpace_ - charSpace) : (int)wordSpace_ - (int)charSpace;
  UNLOCK();
  const bool training = Trainer::active();
  if (training) {
    ditLen = Trainer::ditMs();
    dahLen = ditLen * 3;
    cs = Trainer::playbackGapMs(false) - ditLen;
    ws = Trainer::playbackGapMs(true) - Trainer::playbackGapMs(false);
  }

  if (c == ' ') {
    morseToneOff(ws);
    if (training) return;
    postDisplayChar(c);
    if (!morseTcpSession || !morseTcpInterrupted) WebControl::recordCharacter(c, morseTcpSession);
    return;
  }

  bool supported = true;
  switch (c) {
    case 'A':
      sendDit(ditLen);
      sendDah(dahLen);
      break;
    case 'B':
      sendDah(dahLen);
      sendDit(ditLen);
      sendDit(ditLen);
      sendDit(ditLen);
      break;
    case 'C':
      sendDah(dahLen);
      sendDit(ditLen);
      sendDah(dahLen);
      sendDit(ditLen);
      break;
    case 'D':
      sendDah(dahLen);
      sendDit(ditLen);
      sendDit(ditLen);
      break;
    case 'E': sendDit(ditLen); break;
    case 'F':
      sendDit(ditLen);
      sendDit(ditLen);
      sendDah(dahLen);
      sendDit(ditLen);
      break;
    case 'G':
      sendDah(dahLen);
      sendDah(dahLen);
      sendDit(ditLen);
      break;
    case 'H':
      sendDit(ditLen);
      sendDit(ditLen);
      sendDit(ditLen);
      sendDit(ditLen);
      break;
    case 'I':
      sendDit(ditLen);
      sendDit(ditLen);
      break;
    case 'J':
      sendDit(ditLen);
      sendDah(dahLen);
      sendDah(dahLen);
      sendDah(dahLen);
      break;
    case 'K':
      sendDah(dahLen);
      sendDit(ditLen);
      sendDah(dahLen);
      break;
    case 'L':
      sendDit(ditLen);
      sendDah(dahLen);
      sendDit(ditLen);
      sendDit(ditLen);
      break;
    case 'M':
      sendDah(dahLen);
      sendDah(dahLen);
      break;
    case 'N':
      sendDah(dahLen);
      sendDit(ditLen);
      break;
    case 'O':
      sendDah(dahLen);
      sendDah(dahLen);
      sendDah(dahLen);
      break;
    case 'P':
      sendDit(ditLen);
      sendDah(dahLen);
      sendDah(dahLen);
      sendDit(ditLen);
      break;
    case 'Q':
      sendDah(dahLen);
      sendDah(dahLen);
      sendDit(ditLen);
      sendDah(dahLen);
      break;
    case 'R':
      sendDit(ditLen);
      sendDah(dahLen);
      sendDit(ditLen);
      break;
    case 'S':
      sendDit(ditLen);
      sendDit(ditLen);
      sendDit(ditLen);
      break;
    case 'T': sendDah(dahLen); break;
    case 'U':
      sendDit(ditLen);
      sendDit(ditLen);
      sendDah(dahLen);
      break;
    case 'V':
      sendDit(ditLen);
      sendDit(ditLen);
      sendDit(ditLen);
      sendDah(dahLen);
      break;
    case 'W':
      sendDit(ditLen);
      sendDah(dahLen);
      sendDah(dahLen);
      break;
    case 'X':
      sendDah(dahLen);
      sendDit(ditLen);
      sendDit(ditLen);
      sendDah(dahLen);
      break;
    case 'Y':
      sendDah(dahLen);
      sendDit(ditLen);
      sendDah(dahLen);
      sendDah(dahLen);
      break;
    case 'Z':
      sendDah(dahLen);
      sendDah(dahLen);
      sendDit(ditLen);
      sendDit(ditLen);
      break;
    case '0':
      sendDah(dahLen);
      sendDah(dahLen);
      sendDah(dahLen);
      sendDah(dahLen);
      sendDah(dahLen);
      break;
    case '1':
      sendDit(ditLen);
      sendDah(dahLen);
      sendDah(dahLen);
      sendDah(dahLen);
      sendDah(dahLen);
      break;
    case '2':
      sendDit(ditLen);
      sendDit(ditLen);
      sendDah(dahLen);
      sendDah(dahLen);
      sendDah(dahLen);
      break;
    case '3':
      sendDit(ditLen);
      sendDit(ditLen);
      sendDit(ditLen);
      sendDah(dahLen);
      sendDah(dahLen);
      break;
    case '4':
      sendDit(ditLen);
      sendDit(ditLen);
      sendDit(ditLen);
      sendDit(ditLen);
      sendDah(dahLen);
      break;
    case '5':
      sendDit(ditLen);
      sendDit(ditLen);
      sendDit(ditLen);
      sendDit(ditLen);
      sendDit(ditLen);
      break;
    case '6':
      sendDah(dahLen);
      sendDit(ditLen);
      sendDit(ditLen);
      sendDit(ditLen);
      sendDit(ditLen);
      break;
    case '7':
      sendDah(dahLen);
      sendDah(dahLen);
      sendDit(ditLen);
      sendDit(ditLen);
      sendDit(ditLen);
      break;
    case '8':
      sendDah(dahLen);
      sendDah(dahLen);
      sendDah(dahLen);
      sendDit(ditLen);
      sendDit(ditLen);
      break;
    case '9':
      sendDah(dahLen);
      sendDah(dahLen);
      sendDah(dahLen);
      sendDah(dahLen);
      sendDit(ditLen);
      break;
    case '.':
      sendDit(ditLen);
      sendDah(dahLen);
      sendDit(ditLen);
      sendDah(dahLen);
      sendDit(ditLen);
      sendDah(dahLen);
      break;
    case ',':
      sendDah(dahLen);
      sendDah(dahLen);
      sendDit(ditLen);
      sendDit(ditLen);
      sendDah(dahLen);
      sendDah(dahLen);
      break;
    case '?':
      sendDit(ditLen);
      sendDit(ditLen);
      sendDah(dahLen);
      sendDah(dahLen);
      sendDit(ditLen);
      sendDit(ditLen);
      break;
    case '/':
      sendDah(dahLen);
      sendDit(ditLen);
      sendDit(ditLen);
      sendDah(dahLen);
      sendDit(ditLen);
      break;
    case '=':
      sendDah(dahLen);
      sendDit(ditLen);
      sendDit(ditLen);
      sendDit(ditLen);
      sendDah(dahLen);
      break;
    case '@':
      sendDit(ditLen);
      sendDah(dahLen);
      sendDah(dahLen);
      sendDit(ditLen);
      sendDah(dahLen);
      sendDit(ditLen);
      break;
    case '<':
      sendDit(ditLen);
      sendDah(dahLen);
      sendDit(ditLen);
      sendDah(dahLen);
      sendDit(ditLen);
      break;  // AR
    case '>':
      sendDah(dahLen);
      sendDit(ditLen);
      sendDit(ditLen);
      sendDit(ditLen);
      sendDah(dahLen);
      break;  // BT
    default: supported = false; morseToneOff(ditLen * 2); break;
  }
  if (!sendNoCharSpace) morseToneOff(cs);  // inter-char space
  if (training) return;
  postDisplayChar(c);  // aggiorna barra blu tramite queue
  if (supported && (!morseTcpSession || !morseTcpInterrupted)) WebControl::recordCharacter(c, morseTcpSession);
}

// ============================================================================
// PADDLE KEYER
// ============================================================================
void paddle_morse_On() {
  LOCK();
  bool muted = isMuted;
  dac_cosine_atten_t vol = toneVol;
  int freq = audioTone;
  bool txOn = txEnabled;
  UNLOCK();
  if (txOn) setRfHigh();  // \X: key fisico solo se TX abilitato
  if (!muted) {
    dac1.outputCW(freq, vol);
    dac1.enable();
  }  // sidetone sempre
  postDisplay(DISP_TX_LED, 1);
}
void paddle_morse_Off() {
  digitalWrite(MORSE_OUT, LOW);
  dac1.disable();
  postDisplay(DISP_TX_LED, 0);
}

void paddle_beginDIT() {
  paddleStartTime = millis();
  paddle_morse_On();
  ditOnFlag = true;
  ditToneFlag = true;
  // morseNum aggiornato in paddleTimer quando il tono finisce
}
void paddle_beginDAH() {
  paddleStartTime = millis();
  paddle_morse_On();
  dahOnFlag = true;
  dahToneFlag = true;
  // morseNum aggiornato in paddleTimer quando il tono finisce
}

void paddleTimer() {
  paddleCountTime = millis();
  LOCK();
  int dLen = (int)ditLength;
  int dALen = (int)dahLength;
  int eLen = (int)elemSpace;
  UNLOCK();
  if (Trainer::active()) {
    dLen = eLen = Trainer::ditMs();
    dALen = 3 * dLen;
  }
  if (ditToneFlag && (paddleCountTime - paddleStartTime >= (unsigned long)dLen)) {
    paddleEndTime = paddleCountTime;
    paddle_morse_Off();
    ditToneFlag = false;
    paddleOutTime = paddleCountTime;
    // DIT finito: shift left senza +1 (uguale a vecchio sketch: E=. -> index 2 = 1<<1)
    morseNum = Trainer::active() && morseNum >= mySetSize ? mySetSize : morseNum << 1;
    paddleChar = true;
    paddleSpace = false;
  }
  if (dahToneFlag && (paddleCountTime - paddleStartTime >= (unsigned long)dALen)) {
    paddleEndTime = paddleCountTime;
    paddle_morse_Off();
    dahToneFlag = false;
    paddleOutTime = paddleCountTime;
    // DAH finito: shift left + 1 (uguale a vecchio sketch: T=- -> index 3 = (1<<1)+1)
    morseNum = Trainer::active() && morseNum >= mySetSize ? mySetSize : (morseNum << 1) + 1;
    paddleChar = true;
    paddleSpace = false;
  }
  if (ditOnFlag && !ditToneFlag && (paddleCountTime - paddleEndTime >= (unsigned long)eLen))
    ditOnFlag = false;
  if (dahOnFlag && !dahToneFlag && (paddleCountTime - paddleEndTime >= (unsigned long)eLen))
    dahOnFlag = false;
}

// Decodifica paddle identico a printDitDah() del vecchio sketch
// Chiamata ogni ciclo morseTask; usa timing reale dit/dah per decodifica
void printDitDah() {
  LOCK();
  float dLen = ditLength;
  UNLOCK();
  const bool training = Trainer::active();
  unsigned long elementL = training ? Trainer::ditMs() : (unsigned long)dLen;

  // Se il carattere  pronto e non c'e tono in corso
  if (paddleChar && !ditToneFlag && !dahToneFlag) {
    paddleInTime = millis();
    if ((paddleInTime - paddleOutTime) >= (training ? Trainer::characterGapMs() : elementL * 2)) {
      // Inter-character space: decodifica
      if (morseNum >= 0 && morseNum < mySetSize && mySet[morseNum] != 0) {
        char decoded = mySet[morseNum];
        if (training) {
          Trainer::decoded(decoded);
          paddleChar = false;
          paddleSpace = true;
          morseNum = 1;
          return;
        }
        if (callMode == 1) {
          unsigned pending = callInput.load();
          unsigned shift = 0;
          while (shift < 32 && ((pending >> shift) & 255)) shift += 8;
          if (shift < 32) callInput.compare_exchange_strong(pending, pending | (unsigned(uint8_t(decoded)) << shift));
          paddleChar = false;
          paddleSpace = false;
          morseNum = 1;
          return;
        }
        postDisplayChar(decoded);
        WebControl::recordCharacter(decoded);
        if (winkeyMode && winkeyHostOpen && (winkeyModeReg & 0x40)) wkWrite((uint8_t)decoded);  // WK mode reg bit 6
        // \E Echo paddle: rimanda carattere decodificato su Serial e BLE
        LOCK();
        bool echo = echoEnabled;
        UNLOCK();
        if (echo) {
          dbg.print(decoded);
          bleSend(String(decoded));
          const auto peer = tcpEchoOwner.load();
          if (peer) TcpK3ng::reply(peer, &decoded, 1);
        }
        // SD Logging paddle (opzionale - commentare se troppo verboso)
        paddleChar = false;
        paddleSpace = true;
        morseNum = 1;
      } else {
        if (training) Trainer::decoded('?');
        morseNum = 1;  // fuori range, reset
        paddleChar = false;
      }
    }
  }
  // Word space
  else if (paddleSpace && !ditToneFlag && !dahToneFlag) {
    paddleInTime = millis();
    if ((paddleInTime - paddleOutTime) >= (training ? Trainer::wordGapMs() : elementL * 7)) {
      if (training) {
        Trainer::decoded(' ');
        paddleSpace = false;
        return;
      }
      postDisplayChar(' ');
      WebControl::recordCharacter(' ');
      if (winkeyMode && winkeyHostOpen && (winkeyModeReg & 0x40)) wkWrite((uint8_t)' ');
      paddleSpace = false;
    }
  }
}

void checkPaddle() {
  // Disabilita paddle in modalità QRSS (troppo lento per uso manuale)
  const bool training = Trainer::active();
  if (!training && qrssMode != QRSS_OFF) return;
  int rawDah = digitalRead(PADDLE_DAH);
  int rawDit = digitalRead(PADDLE_DIT);
  LOCK();
  bool rev = paddleReversed;
  KeyerMode mode = currentMode;
  if (training) mode = Trainer::straight() ? MANUAL : mode == IAMBIC_A ? IAMBIC_A : IAMBIC_B;
  if (callMode && mode == AUTO_MODE) mode = IAMBIC_B;
  UNLOCK();
  int dahState = rev ? rawDit : rawDah;
  int ditState = rev ? rawDah : rawDit;

  switch (mode) {
    case MANUAL:
      if (ditState == LOW && !manual_ON) {
        if (training && paddleSpace && millis() - paddleOutTime >= Trainer::wordGapMs()) {
          Trainer::decoded(' ');
          paddleSpace = false;
        }
        paddle_morse_On();
        manual_ON = true;
        paddleStartTime = millis();  // inizia misurazione durata elemento
        ditToneFlag = true;          // mantiene tono attivo per paddleTimer
      } else if (ditState == HIGH && manual_ON) {
        paddle_morse_Off();
        manual_ON = false;
        ditToneFlag = false;  // tono finito
        paddleEndTime = millis();
        const uint32_t previousEnd = paddleOutTime;
        paddleOutTime = paddleEndTime;  // base timing inter-char/word space
        LOCK();
        int dLen = (int)ditLength;
        UNLOCK();
        long dur = (long)(paddleEndTime - paddleStartTime);
        if (training) {
          using TrainerPractice::Mark;
          const auto mark = Trainer::classifyStraight(unsigned(dur));
          if (mark == Mark::Bounce) {
            paddleOutTime = previousEnd;
            return;
          }
          const uint32_t gap = previousEnd && (paddleStartTime - previousEnd < 10000) ?
              paddleStartTime - previousEnd : 0;
          Trainer::straightTiming(unsigned(dur), gap, mark == Mark::Dash);
          morseNum = mark == Mark::Invalid || morseNum >= mySetSize ? mySetSize :
              (morseNum << 1) + (mark == Mark::Dash);
        } else if (dur < dLen * 2) {
          morseNum = morseNum << 1;  // DIT: shift left
        } else {
          morseNum = (morseNum << 1) + 1;  // DAH: shift left + 1
        }
        paddleChar = true;
        paddleSpace = false;
      }
      // NON chiamare paddleTimer() in MANUAL: timing gestito sopra
      break;

    case AUTO_MODE:
      if (ditState == LOW && dahState == HIGH && !dahOnFlag && !ditOnFlag) paddle_beginDIT();
      else if (dahState == LOW && ditState == HIGH && !dahOnFlag && !ditOnFlag) paddle_beginDAH();
      paddleTimer();
      break;

    case IAMBIC_A:
      if (dahState == LOW && dahPaddleFlag == 0 && !dahOnFlag) {
        if (ditPaddleFlag == 0) dahPaddleFlag = 1;
        else if (ditPaddleFlag == 1) dahPaddleFlag = 2;
      }
      if (ditState == LOW && ditPaddleFlag == 0 && !ditOnFlag) {
        if (dahPaddleFlag == 0) ditPaddleFlag = 1;
        else if (dahPaddleFlag == 1) ditPaddleFlag = 2;
      }
      if (dahState == HIGH && ditState == HIGH && (dahPaddleFlag == 1 || ditPaddleFlag == 1)) {
        dahPaddleFlag = 0;
        ditPaddleFlag = 0;
      } else if ((dahPaddleFlag == 1 || ditPaddleFlag == 1) && !dahOnFlag && !ditOnFlag) {
        if (dahPaddleFlag == 1) {
          paddle_beginDAH();
          dahPaddleFlag = 0;
          if (ditPaddleFlag == 2) ditPaddleFlag = 1;
        } else {
          paddle_beginDIT();
          ditPaddleFlag = 0;
          if (dahPaddleFlag == 2) dahPaddleFlag = 1;
        }
      }
      paddleTimer();
      break;

    case IAMBIC_B:
      if (dahState == LOW && dahPaddleFlag == 0 && !dahOnFlag) {
        if (ditPaddleFlag == 0) dahPaddleFlag = 1;
        else if (ditPaddleFlag == 1) dahPaddleFlag = 2;
      }
      if (ditState == LOW && ditPaddleFlag == 0 && !ditOnFlag) {
        if (dahPaddleFlag == 0) ditPaddleFlag = 1;
        else if (dahPaddleFlag == 1) ditPaddleFlag = 2;
      }
      if ((dahPaddleFlag == 1 || ditPaddleFlag == 1) && !dahOnFlag && !ditOnFlag) {
        if (dahPaddleFlag == 1) {
          paddle_beginDAH();
          dahPaddleFlag = 0;
          if (ditPaddleFlag == 2) ditPaddleFlag = 1;
        } else {
          paddle_beginDIT();
          ditPaddleFlag = 0;
          if (dahPaddleFlag == 2) dahPaddleFlag = 1;
        }
      }
      paddleTimer();
      break;
  }
}

// ============================================================================
// SERIAL / K3NG
// ============================================================================
// ============================================================================
// SERIAL / K3NG - versione completa v58
// ============================================================================

// Legge parametro numerico da stringa (es. "15" da "\S15")
static int serialParamInt(const String &s) {
  return s.toInt();
}

void checkSerial() {
  if (touchCalActive) {
    while (Serial.available()) {
      const int c = Serial.read();
      if (c == 'R' || c == 'r') touchCalCancelled = true;
    }
    return;
  }
  // Prima leggi da BLE (se abilitato). In WinKey i byte BLE sono protocollo binario: li legge il parser.
  if (!winkeyMode) checkSerialBle();

  // Switcha tra K3NG (ASCII) e Winkey (binario) in base a winkeyMode
  if (winkeyMode) {
    checkSerialWinkey();
    return;
  }
  // Modalita K3NG (originale)

  while (Serial.available() > 0) {
    char c = Serial.read();
    if (c == '\\') {
      // Attende il carattere comando
      unsigned long t0 = millis();
      while (Serial.available() == 0 && millis() - t0 < 200) { delay(1); }
      if (Serial.available() == 0) break;
      char cmd = toupper(Serial.read());

      // Legge parametro opzionale (tutto fino a newline o timeout)
      String param = "";
      t0 = millis();
      while (millis() - t0 < 100) {
        if (Serial.available()) {
          char pc = Serial.read();
          if (pc == '\r' || pc == '\n') break;
          param += pc;
          t0 = millis();
        }
      }
      param.trim();
      param.toUpperCase();

      switch (cmd) {

        // --- VELOCITA ---
        case 'S':
          {
            if (param.length() > 0) {
              int v = constrain(serialParamInt(param), MIN_WPM, MAX_WPM);
              LOCK();
              wpm = v;
              calculateMorseTiming();
              UNLOCK();
              postDisplay(DISP_WPM, v);
              savePreferences();
              dbg.printf("WPM: %d\n", v);
            } else {
              LOCK();
              int v = wpm;
              UNLOCK();
              dbg.printf("WPM: %d\n", v);
            }
            break;
          }

        // --- FREQUENZA ---
        case 'F':
          {
            if (param.length() > 0) {
              int v = constrain(serialParamInt(param), MIN_FREQ, MAX_FREQ);
              LOCK();
              audioTone = v;
              UNLOCK();
              postDisplay(DISP_FREQ, v);
              savePreferences();
              dbg.printf("Freq: %d Hz\n", v);
            } else {
              LOCK();
              int v = audioTone;
              UNLOCK();
              dbg.printf("Freq: %d Hz\n", v);
            }
            break;
          }

        // --- VOLUME (0=mute, 1-4) ---
        case 'L':
          {
            if (param.length() > 0) {
              int v = constrain(serialParamInt(param), 0, 4);
              LOCK();
              const int level = volumeUiLevel(v);
              changeVolume(level);
              UNLOCK();
              postDisplay(DISP_VOL, level);
              dbg.printf("Vol: %d\n", v);
            } else {
              LOCK();
              int v = volumeUiLevel(volumeLevel);
              UNLOCK();
              dbg.printf("Vol: %d\n", v);
            }
            break;
          }

        // --- WEIGHT ---
        case 'W':
          {
            if (param.length() > 0) {
              float v = constrain(serialParamInt(param) / 100.0f, 0.8f, 1.2f);
              LOCK();
              spacing_Weight = v;
              calculateMorseTiming();
              UNLOCK();
              savePreferences();
              dbg.printf("Weight: %.2f\n", v);
            } else {
              LOCK();
              float v = spacing_Weight;
              UNLOCK();
              dbg.printf("Weight: %.2f\n", v);
            }
            break;
          }

        // --- RATIO ---
        case 'R':
          {
            if (param.length() > 0) {
              float v = constrain(serialParamInt(param) / 100.0f, 2.5f, 4.0f);
              LOCK();
              dahRatio = v;
              calculateMorseTiming();
              UNLOCK();
              savePreferences();
              dbg.printf("Ratio: %.2f\n", v);
            } else {
              LOCK();
              float v = dahRatio;
              UNLOCK();
              dbg.printf("Ratio: %.2f\n", v);
            }
            break;
          }

        // --- TUNE ---
        case 'T':
          {
            LOCK();
            isTuneMode = !isTuneMode;
            bool t = isTuneMode;
            UNLOCK();
            postDisplay(DISP_TUNE, t ? 1 : 0);
            dbg.println(t ? "Tune ON" : "Tune OFF");
            break;
          }

        case 'J':
          touchCalRequested = true;
          break;

        // --- INFO / STATUS ---
        case 'I': sendStatus(); break;

        // --- IAMBIC A ---
        case 'A':
          {
            LOCK();
            currentMode = IAMBIC_A;
            UNLOCK();
            postDisplay(DISP_IAMBIC_MODE, (int32_t)IAMBIC_A);
            dbg.println("Mode: Iambic A");
            break;
          }

        // --- IAMBIC B ---
        case 'B':
          {
            LOCK();
            currentMode = IAMBIC_B;
            UNLOCK();
            postDisplay(DISP_IAMBIC_MODE, (int32_t)IAMBIC_B);
            dbg.println("Mode: Iambic B");
            break;
          }

        // --- MANUAL KEY ---
        case 'K':
          {
            LOCK();
            currentMode = MANUAL;
            UNLOCK();
            postDisplay(DISP_IAMBIC_MODE, (int32_t)MANUAL);
            dbg.println("Mode: Manual");
            break;
          }

        // --- PADDLE REVERSE (\N0=normal, \N1=reversed) ---
        case 'N':
          {
            if (param.length() > 0) {
              bool rev = (serialParamInt(param) == 1);
              LOCK();
              paddleReversed = rev;
              UNLOCK();
              savePreferences();
              dbg.printf("Paddle: %s\n", rev ? "REVERSED" : "NORMAL");
            } else {
              LOCK();
              bool rev = paddleReversed;
              UNLOCK();
              dbg.printf("Paddle: %s\n", rev ? "REVERSED" : "NORMAL");
            }
            break;
          }

        // --- CLEAR BUFFER ---
        case 'C':
          {
            clearBuffer();
            postDisplay(DISP_CLEAR);
            dbg.println("Buffer cleared");
            break;
          }

        // --- QUERY BUFFER ---
        case 'U':
          {
            LOCK();
            int len = buffer.length();
            UNLOCK();
            dbg.printf("Buffer chars: %d\n", len);
            break;
          }

        case 'Q':
          {
            if (param.length() > 0) {
              const int mode = constrain(serialParamInt(param), 0, 30);
              if (mode != 0 && mode != 3 && mode != 6 && mode != 10 && mode != 30) {
                dbg.println("Invalid QRSS mode (use 0, 3, 6, 10, or 30)");
                break;
              }

              LOCK();
              if (mode != 0 && wpm > 60) wpm = 20;
              applyQrssMode(static_cast<QrssMode>(mode));
              UNLOCK();

              if (mode != 0) {
                dbg.printf("QRSS%d enabled\n", mode);
              } else {
                dbg.println("QRSS disabled");
              }

              postDisplay(DISP_QRSS);
            } else {
              LOCK();
              const QrssMode mode = qrssMode;
              const float ditMs = qrssDitMs;
              UNLOCK();
              if (mode == QRSS_OFF) {
                dbg.println("QRSS: OFF");
              } else {
                dbg.printf("QRSS%d: dit=%.0f ms (%.3f WPM)\n", (int)mode, ditMs, 1200.0f / ditMs);
              }
            }
            break;
          }

        // --- PROGRAM MEMORY (\PA<testo> = salva testo in memoria A) ---
        case 'P':
          {
            if (param.length() >= 1) {
              char letter = param.charAt(0);
              if (letter >= 'A' && letter <= 'Z') {
                String msg = param.substring(1);
                msg.trim();
                if (msg.length() == 0) {
                  // Query: nessun testo → mostra contenuto senza toccare memoria
                  dbg.printf("Memory %c = [%s]\n", letter, k3ngMem[letter - 'A'].c_str());
                } else {
                  // Set: salva testo
                  int idx = letter - 'A';
                  k3ngMem[idx] = msg;
                  saveMemory(idx);
                  dbg.printf("Memory %c saved: [%s]\n", letter, msg.c_str());
                }
              } else {
                dbg.println("ERR: use A-Z");
              }
            } else {
              // \PL — lista tutte le memorie non vuote
              dbg.println("\n=== Memories ===");
              bool any = false;
              for (int i = 0; i < NUM_MEM; i++) {
                if (k3ngMem[i].length() > 0) {
                  dbg.printf("  %c: [%s]\n", 'A' + i, k3ngMem[i].c_str());
                  any = true;
                }
              }
              if (!any) dbg.println("  (all empty)");
              dbg.println("================\n");
            }
            break;
          }

        // --- SEND FROM MEMORY (\MA = invia memoria A) ---
        case 'M':
          {
            if (param.length() >= 1) {
              char letter = param.charAt(0);
              if (letter >= 'A' && letter <= 'Z') {
                String msg = k3ngMem[letter - 'A'];
                if (msg.length() > 0) {
                  LOCK();
                  buffer += msg;
                  UNLOCK();
                  dbg.printf("Sending memory %c: %s\n", letter, msg.c_str());
                } else {
                  dbg.printf("Memory %c empty\n", letter);
                }
              }
            }
            break;
          }

        // --- DISPLAY SETTINGS COMPLETO ---
        case 'D': sendStatus(); break;

        // --- VERSION ---
        case 'V':
          {
            String s = "";
            s += "=== " + TITLE + " ===\n";
            s += VERSION + "\n";
            s += "HW: ESP32-CYD ILI9341\n";
            s += "Protocol: K3NG+Winkey\n";
            s += "Author: IW1RMM\n";
            dbg.print(s);
            //bleSendLong(s);
            break;
          }
          //         - aggiungere nel case switch di checkSerial()
          // ============================================================================
          // Inserire questo case dopo gli altri comandi in checkSerial():

        // --- FARNSWORTH WPM (\\Ynn = set effective WPM, \\Y0 = disable) ---
        case 'Y':
          {
            if (param.length() > 0) {
              int effectiveWPM = constrain(serialParamInt(param), 0, MAX_WPM);
              if (effectiveWPM == 0) {
                // Disabilita Farnsworth
                LOCK();
                farnsworthEnabled = false;
                calculateMorseTiming();
                UNLOCK();
                dbg.println("Farnsworth DISABLED");

                postDisplay(DISP_FARNSWORTH);
              } else {
                // Abilita Farnsworth
                LOCK();
                int currentWPM = wpm;
                if (effectiveWPM >= currentWPM) {
                  // Effective WPM deve essere < character WPM
                  effectiveWPM = currentWPM - 1;
                }
                farnsworthWPM = effectiveWPM;
                farnsworthEnabled = true;
                calculateMorseTiming();
                UNLOCK();

                dbg.printf("Farnsworth ENABLED: effective=%d WPM, chars=%d WPM\n", effectiveWPM, currentWPM);

                postDisplay(DISP_FARNSWORTH);
              }
            } else {
              // Query current status
              LOCK();
              bool enabled = farnsworthEnabled;
              int eff = farnsworthWPM;
              int ch = wpm;
              UNLOCK();
              if (enabled) {
                dbg.printf("Farnsworth: ON - effective=%d WPM, chars=%d WPM\n", eff, ch);
              } else {
                dbg.println("Farnsworth: OFF");
              }
            }
            break;
          }

          // --- AUTO MODE (\O) ---
        case 'O':
          {
            LOCK();
            currentMode = AUTO_MODE;
            UNLOCK();
            postDisplay(DISP_IAMBIC_MODE, (int32_t)AUTO_MODE);
            dbg.println("Mode: Auto");
            break;
          }

        // --- TX ENABLE/DISABLE (\X) ---
        case 'X':
          {
            const bool tx = toggleTxEnabled();
            dbg.printf("TX: %s\n", tx ? "ENABLED" : "DISABLED (sidetone only)");
            break;
          }

        // --- PADDLE ECHO (\E) ---
        case 'E':
          {
            LOCK();
            echoEnabled = !echoEnabled;
            bool ec = echoEnabled;
            UNLOCK();
            dbg.printf("Echo: %s\n", ec ? "ON" : "OFF");
            break;
          }

        // --- SET GMT OFFSET (\Gn) ---
        case 'G':
          {
            if (param.length() && !ClockSettings::setOffsetText(param.c_str())) dbg.println("ERR: GMT offset -12..+14");
            else dbg.printf("GMT offset: %+d\n", ClockSettings::offset());
            break;
          }
        case 'Z':
          {
            if (param.length()) dbg.println(ClockSettings::setUtc(param.c_str()));
            else {
              int dd, mo, yy, hh, mi, ss;
              if (rtcHardwareFound && ds3231Read(dd, mo, yy, hh, mi, ss))
                dbg.printf("[RTC READ]: %02d/%02d/%04d %02d:%02d:%02d UTC\n", dd, mo, yy, hh, mi, ss);
              else dbg.println("[RTC-ERR] RTC absent or invalid");
            }
            break;
          }

        case 'H': sendHelp(); break;

        default:
          {
            dbg.print("Unknown: \\");
            dbg.println(cmd);
            break;
          }
      }
    } else {
      // Testo libero -> aggiunge al buffer morse
      if (c != '\r' && c != '\n') {
        LOCK();
        buffer += String(c);
        UNLOCK();
      }
    }
  }
}

void sendStatus() {
  LOCK();
  int v_wpm = wpm;
  int v_freq = audioTone;
  int v_vol = volumeLevel;
  bool v_mute = isMuted;
  float v_ratio = dahRatio;
  float v_weight = spacing_Weight;
  bool v_padrev = paddleReversed;
  String v_buf = buffer;
  bool v_fw = farnsworthEnabled;
  int v_fwwpm = farnsworthWPM;
  QrssMode v_qrss = qrssMode;
  bool v_tx = txEnabled;
  bool v_echo = echoEnabled;
  UNLOCK();

  char buf[512];
  snprintf(buf, sizeof(buf),
           "\n=== Status ===\n"
           "WPM:      %d\n"
           "Freq:     %d Hz\n"
           "Vol:      %d%s\n"
           "Ratio:    %.2f\n"
           "Weight:   %.2f\n"
           "Paddle:   %s\n"
           "Mode:     %s\n"
           "Farnswth: %s\n"
           "QRSS:     %s\n"
           "TX out:   %s\n"
           "Echo:     %s\n"
           "Buffer:   [%s]\n"
           "==============\n",
           v_wpm,
           v_freq,
           v_mute ? 0 : volumeUiLevel(v_vol), v_mute ? " (MUTE)" : "",
           v_ratio,
           v_weight,
           v_padrev ? "REVERSED" : "NORMAL",
           getModeName().c_str(),
           v_fw ? ("ON eff=" + String(v_fwwpm) + " WPM").c_str() : "OFF",
           v_qrss == QRSS_OFF ? "OFF" : ("QRSS" + String((int)v_qrss)).c_str(),
           v_tx ? "ENABLED" : "DISABLED",
           v_echo ? "ON" : "OFF",
           v_buf.c_str());
  dbg.print(buf);
  Serial.flush();  // attende che il buffer TX sia svuotato prima di continuare
}

void sendHelp() {
  dbg.println("\n=== K3NG Commands ===");
  dbg.println("--- Speed/Audio ---");
  dbg.println("\\Snn   - Set/Get WPM (5-60)");
  dbg.println("\\Ynn   - Farnsworth effective WPM (0=off)");
  dbg.println("\\Fnnn  - Set/Get Freq Hz (300-1200)");
  dbg.println("\\Ln    - Set/Get Vol (0=mute, 1-4)");
  dbg.println("\\Wnn   - Set/Get Weight (80-120)");
  dbg.println("\\Rnnn  - Set/Get Ratio (250-400)");
  dbg.println("--- Mode ---");
  dbg.println("\\A     - Iambic A");
  dbg.println("\\B     - Iambic B");
  dbg.println("\\K     - Manual key");
  dbg.println("\\N0/1  - Paddle normal/reversed");
  dbg.println("--- Memory ---");
  dbg.println("\\PA<txt> - Save memory A (A-Z)");
  dbg.println("\\PA     - Query memory A (no text = read)");
  dbg.println("\\P      - List all memories (non-empty)");
  dbg.println("\\MA     - Send memory A (A-Z)");
  dbg.println("--- Control ---");
  dbg.println("\\T     - Tune toggle");
  dbg.println("\\C     - Clear buffer");
  dbg.println("\\O     - Auto mode");
  dbg.println("\\X     - TX enable/disable toggle");
  dbg.println("\\E     - Paddle echo toggle");
  dbg.println("\\Q     - QRSS");
  dbg.println("\\U     - Query buffer length");
  dbg.println("\\G+n   - Set GMT offset (es. \\G1 \\G-5)");
  dbg.println("\\Z     - Set datetime (14 digits: GGMMAAAAHHMMSS)");
  dbg.println("--- Info ---");
  dbg.println("\\I     - Status");
  dbg.println("\\V     - Version");
  dbg.println("\\H     - This help");
  dbg.println("--- Text ---");
  dbg.println("chars  - Send as morse");
  dbg.println("\\J     - ***Touch Calibration***");
  dbg.println("=====================\n");
}

/*
void sendHelp() {
  dbg.println("\n=== K3NG Commands ===");
  dbg.println("\\T - Tune  \\I - Info  \\A - IambicA");
  dbg.println("\\B - IambicB  \\C - Clear  \\H - Help");
  dbg.println("Text chars - send as morse");
  dbg.println("=====================\n");
}
*/
// ============================================================================
// WINKEY (WK2 host mode) - Implementation
//
// Riscritta seguendo la documentazione K1EL WK3 (host mode) e il keyer K3NG
// (service_winkey), che e' noto per funzionare con N1MM, fldigi, DXLab, ecc.
//
// Regole di base
//  * In winkeyMode sulla seriale viaggiano SOLO byte di protocollo: tutte le
//    dbg.print di debug passano da "dbg", che in winkeyMode e' muto.
//  * Byte >= 0x20 = testo CW; byte < 0x20 = comando con 0..N parametri.
//  * I comandi "buffered" (0x18-0x1E) entrano nel buffer di trasmissione come
//    token (0x01..0x06) e vengono eseguiti IN ORDINE da sendFromBuffer().
//  * Byte non sollecitati verso l'host (solo a host aperto):
//      - status  0xC0 | WAIT(0x10) | BUSY(0x04) | XOFF(0x01)
//      - 0xC4 all'inizio della trasmissione, 0xC0 alla fine del buffer
//      - 0xC6 + 0xC0 su break-in dal paddle (sequenza usata da K3NG, gradita a N1MM)
//      - echo dei caratteri man mano che vengono trasmessi
//      - echo dei caratteri del paddle (bit 6 del mode register)
//  * Il parser accetta comandi anche prima di Host Open (come K3NG): se l'host era
//    gia' connesso quando si passa a modalita' WINKEY non deve ripetere l'open.
//
// Limiti noti (accettati e ignorati, ma con i parametri consumati correttamente):
//  pointer command 0x16, software paddle 0x14, first extension 0x10, half-dit '|'.
// ============================================================================

#define WK_XOFF_LEVEL 85       // XOFF quando il buffer supera 2/3 di 128 byte
#define WK_BUF_MAX 250         // protezione da overflow del buffer
#define WK_CMD_TIMEOUT_MS 1000 // comando incompleto -> reset parser (come K3NG)

enum {
  WKT_SPEED = 0x01,         // + wpm
  WKT_WAIT = 0x02,          // + (secondi + 1)
  WKT_KEYDN = 0x03,         // + (secondi + 1)
  WKT_PTT = 0x04,           // + 1 (off) / 2 (on)
  WKT_CANCEL_SPEED = 0x05,  // ripristina velocita' non-buffered
  WKT_MERGE = 0x06          // + c1 + c2 (prosign)
};

// ---- stato del parser ------------------------------------------------------
static bool wkPttState = false;  // stato PTT virtuale (comando 0x18)
static uint8_t wkCmd = 0xFF;  // 0xFF = nessun comando in corso
static uint8_t wkParams[16];
static uint8_t wkIdx = 0;
static uint8_t wkNeed = 0;
static uint16_t wkSkip = 0;      // byte da scartare (Admin 13 upload EEPROM)
static bool wkEchoNext = false;  // Admin 4: il prossimo byte va rimandato indietro
static unsigned long wkLastByte = 0;
static unsigned long wkIdleSince = 0;

static void wkWrite(uint8_t b) {
  if (wkFromBle) wkBleTxPush(b);
  else Serial.write(b);
}

static int wkBufLen() {
  LOCK();
  int n = buffer.length();
  UNLOCK();
  return n;
}

// Status byte: tag 110 + WAIT(4) BUSY(2) XOFF(0).  bit 3 = 0 (WK2: non pushbutton),
// bit 1 BREAKIN viene inviato solo nella notifica di break-in (0xC6).
static uint8_t winkeyStatus() {
  uint8_t s = 0xC0;
  if (wkTimeWait) s |= 0x10;
  if (wkSending) s |= 0x04;
  if (wkBufLen() > WK_XOFF_LEVEL) s |= 0x01;
  return s;
}

static void wkSendStatus() {
  if (winkeyHostOpen) wkWrite(winkeyStatus());
}

// Accoda byte (testo o token) nel buffer di trasmissione.
static void wkQueue(const uint8_t *bytes, int n, bool startsSending) {
  bool wasEmpty;
  LOCK();
  wasEmpty = (buffer.length() == 0);
  if (buffer.length() + n <= WK_BUF_MAX) {
    for (int i = 0; i < n; i++) buffer += (char)bytes[i];
    isBufferMode = true;
  }
  UNLOCK();
  if (wasEmpty) postDisplay(DISP_KEYER_LABEL, 1);
  if (startsSending && !wkSending) {
    wkSending = true;
    wkSendStatus();  // 0xC4: "inizio a trasmettere"
  }
}

static void winkeyQueueText(uint8_t b) {
  if (b >= 'a' && b <= 'z') b -= 32;  // minuscole = maiuscole (come K3NG)
  if (b == '<') {                     // AR
    const uint8_t t[3] = { WKT_MERGE, 'A', 'R' };
    wkQueue(t, 3, true);
    return;
  }
  if (b == '>') {  // BT
    const uint8_t t[3] = { WKT_MERGE, 'B', 'T' };
    wkQueue(t, 3, true);
    return;
  }
  if (b > 0x5D) return;  // per specifica i codici > 0x5D sono ignorati
  wkQueue(&b, 1, true);
}

// ---- token buffered (eseguiti da morseTask via sendFromBuffer) -------------
int winkeyTokenLen(uint8_t tok) {
  switch (tok) {
    case WKT_SPEED:
    case WKT_WAIT:
    case WKT_KEYDN:
    case WKT_PTT: return 2;
    case WKT_MERGE: return 3;
    default: return 1;
  }
}

void winkeyRunToken(const uint8_t *t) {
  switch (t[0]) {
    case WKT_SPEED:
      {
        int v = constrain((int)t[1], MIN_WPM, MAX_WPM);
        LOCK();
        wpm = v;
        calculateMorseTiming();
        UNLOCK();
        wkBufferedSpeed = true;
        postDisplay(DISP_WPM, v);
        break;
      }
    case WKT_CANCEL_SPEED:
      if (wkBufferedSpeed && wkLastUnbufferedWpm > 0) {
        LOCK();
        wpm = wkLastUnbufferedWpm;
        calculateMorseTiming();
        UNLOCK();
        postDisplay(DISP_WPM, wkLastUnbufferedWpm);
      }
      wkBufferedSpeed = false;
      break;
    case WKT_WAIT:
      {
        uint32_t ms = (uint32_t)(t[1] - 1) * 1000UL;
        wkAbort = false;
        wkTimeWait = true;
        while (ms > 0 && !wkAbort) {
          uint32_t slice = ms > 50 ? 50 : ms;
          morseDelay(slice);
          ms -= slice;
        }
        wkTimeWait = false;
        break;
      }
    case WKT_KEYDN:
      morseToneOn((int)((uint32_t)(t[1] - 1) * 1000UL));
      break;
    case WKT_PTT:
      // Nessun pin PTT hardware: MORSE_OUT e' la linea di KEY, NON va usata come PTT.
      wkPttState = (t[1] == 2);
      break;
    case WKT_MERGE:
      sendMerged((char)t[1], (char)t[2]);
      break;
    default: break;
  }
}

// Echo verso l'host del carattere trasmesso (chiamata da sendFromBuffer)
void winkeyEchoChar(char c) {
  if (!winkeyMode || !winkeyHostOpen) return;
  uint8_t b = (uint8_t)c;
  if (b < 0x20) return;
  wkWrite(b);
}

// Il paddle ha priorita' sulla seriale: svuota il buffer e avvisa l'host.
void winkeyPaddleBreakIn() {
  clearBuffer();
  wkAbort = true;
  wkPaused = false;
  if (wkSending) wkBreakinPending = true;
}

// ---- mode register / sidetone ----------------------------------------------
//   Bit 7: disabilita watchdog paddle   Bit 6: echo paddle
//   Bit 5,4: 00 IambicB, 01 IambicA, 10 Ultimatic, 11 Bug
//   Bit 3: swap paddle   Bit 2: echo seriale   Bit 1: autospace   Bit 0: CT spacing
static void winkeyApplyModeReg(uint8_t reg) {
  winkeyModeReg = reg;
  uint8_t keyerMode = (reg >> 4) & 0x03;
  LOCK();
  switch (keyerMode) {
    case 0: currentMode = IAMBIC_B; break;
    case 1: currentMode = IAMBIC_A; break;
    default: currentMode = MANUAL; break;  // Ultimatic/Bug -> MANUAL
  }
  paddleReversed = (reg & 0x08) != 0;
  UNLOCK();
  postDisplay(DISP_IAMBIC_MODE, (int32_t)currentMode);
}

// WK2: nn = 1..10 -> 4000/nn Hz.  WK3: valori piu' alti = 62500/nn Hz.
static void winkeyApplySidetone(uint8_t nn) {
  uint8_t val = nn & 0x7F;  // bit 7 = paddle-only (ignorato)
  int freq;
  if (val == 0) {
    freq = MIN_FREQ;
  } else if (val <= 10) {
    freq = 4000 / val;
  } else {
    freq = (int)(62500 / val);
  }
  freq = constrain(freq, MIN_FREQ, MAX_FREQ);
  LOCK();
  audioTone = freq;
  UNLOCK();
  postDisplay(DISP_FREQ, freq);
}

static uint8_t winkeySidetoneCode() {
  int nn = (int)(4000.0f / (float)audioTone + 0.5f);
  return (uint8_t)constrain(nn, 1, 10);
}

static void winkeySetWpm(int v) {
  int newSpeed = constrain(v, MIN_WPM, MAX_WPM);
  LOCK();
  wpm = newSpeed;
  calculateMorseTiming();
  UNLOCK();
  wkLastUnbufferedWpm = newSpeed;
  wkBufferedSpeed = false;
  postDisplay(DISP_WPM, newSpeed);
}

static void winkeySetWeight(uint8_t w) {
  w = constrain(w, 10, 90);
  LOCK();
  spacing_Weight = w / 50.0f;
  calculateMorseTiming();
  UNLOCK();
}

static void winkeySetRatio(uint8_t r) {
  r = constrain(r, 33, 66);
  LOCK();
  dahRatio = 3.0f * (r / 50.0f);
  calculateMorseTiming();
  UNLOCK();
}

static void winkeySetFarnsworth(int f) {
  LOCK();
  if (f == 0) {
    farnsworthEnabled = false;
  } else {
    farnsworthWPM = constrain(f, 5, max(5, wpm - 1));
    farnsworthEnabled = true;
  }
  calculateMorseTiming();
  UNLOCK();
  postDisplay(DISP_FARNSWORTH, farnsworthEnabled ? (int32_t)farnsworthWPM : 0);
}

static void winkeySetTune(bool on) {
  LOCK();
  isTuneMode = on;
  UNLOCK();
  postDisplay(DISP_TUNE, on ? 1 : 0);
}

// ---- Admin -----------------------------------------------------------------
// 15 byte di "Get Values" (Admin 7) / dump EEPROM
static void winkeyWriteValues() {
  wkWrite(winkeyModeReg);                                     // 1 mode
  wkWrite((uint8_t)constrain(wpm, 0, 99));                    // 2 speed
  wkWrite(winkeySidetoneCode());                              // 3 sidetone
  wkWrite((uint8_t)constrain((int)(spacing_Weight * 50.0f + 0.5f), 10, 90));  // 4 weight
  wkWrite(wkPttLead);                                         // 5 lead-in
  wkWrite(wkPttTailTime);                                     // 6 tail
  wkWrite(wkSpeedPotMin);                                     // 7 pot min
  wkWrite(wkSpeedPotRange);                                   // 8 pot range
  wkWrite(wkFirstExtension);                                  // 9 1st extension
  wkWrite(wkKeyComp);                                         // 10 key comp
  wkWrite(farnsworthEnabled ? (uint8_t)farnsworthWPM : 0);    // 11 farnsworth
  wkWrite(wkPaddleSP);                                        // 12 paddle switchpoint
  wkWrite((uint8_t)constrain((int)(dahRatio / 3.0f * 50.0f + 0.5f), 33, 66));  // 13 ratio
  wkWrite(wkPinCfg);                                          // 14 pin config
  wkWrite(0x00);                                              // 15 (non usato)
}

// Messaggi standalone 1..6 -> messaggi memorizzati della tastiera
static void winkeySendStoredMessage(uint8_t n) {
  String m;
  switch (n) {
    case 1: m = cqMessage; break;
    case 2: m = nameMessage; break;
    case 3: m = antRigMessage; break;
    case 4: m = qthMessage; break;
    case 5: m = rstMessage; break;
    case 6: m = testMessage; break;
    default: return;
  }
  if (m.length() == 0) return;
  addToBuffer(m);
  if (!wkSending) {
    wkSending = true;
    wkSendStatus();
  }
}

static void winkeyResetParser() {
  wkCmd = 0xFF;
  wkIdx = 0;
  wkNeed = 0;
  wkSkip = 0;
  wkEchoNext = false;
}

static void winkeySetBaud(unsigned long baud) {
  Serial.flush();
  Serial.end();
  Serial.begin(baud);
}

static void winkeyReset() {
  clearBuffer();
  wkAbort = true;
  wkPaused = false;
  wkSending = false;
  wkBreakinPending = false;
  wkBufferedSpeed = false;
  winkeyHostOpen = false;
  winkeyModeReg = 0x00;
  winkeySetTune(false);
  winkeyResetParser();
  if (wkHighBaud) {
    wkHighBaud = false;
    winkeySetBaud(1200);
  }
}

// <00><subcmd> [parametro]
void winkeyHandleAdmin(uint8_t sub, uint8_t arg) {
  switch (sub) {
    case 0x00:  // Calibrate (storico): consuma 1 parametro, nessuna risposta
      break;
    case 0x01:  // Reset
      winkeyReset();
      break;
    case 0x02:  // Host Open -> UN solo byte: la revisione
      winkeyHostOpen = true;
      wkWrite(winkeyVersion);
      break;
    case 0x03:  // Host Close
      winkeyReset();
      break;
    case 0x04:  // Echo test: gestito dal parser (rimanda il byte successivo)
      break;
    case 0x05:  // Paddle A2D (storico)
    case 0x06:  // Speed A2D  (storico)
      wkWrite(0x00);
      break;
    case 0x07:  // Get Values: 15 byte
      winkeyWriteValues();
      break;
    case 0x08:  // Debug / riservato
      break;
    case 0x09:  // Get cal: K3NG risponde 0x18 su WK2 per compatibilita'
      wkWrite(0x18);
      break;
    case 0x0A:  // Set WK1 mode
    case 0x0B:  // Set WK2 mode (pushbutton reporting: nessun pushbutton hardware)
      break;
    case 0x0C:  // Dump EEPROM: 256 byte (0xA5 + 15 valori + riempimento)
      wkWrite(0xA5);
      winkeyWriteValues();
      for (int i = 16; i < 256; i++) wkWrite(0x00);
      break;
    case 0x0D:  // Load EEPROM: i 256 byte successivi sono scartati dal parser
      break;
    case 0x0E:  // Send standalone message 1..6
      winkeySendStoredMessage(arg);
      break;
    case 0x0F:  // Load X1MODE
      wkX1Mode = arg;
      break;
    case 0x11:  // High baud (9600)
      wkHighBaud = true;
      winkeySetBaud(9600);
      break;
    case 0x12:  // Low baud (1200)
      wkHighBaud = false;
      winkeySetBaud(1200);
      break;
    case 0x16:  // Load X2MODE (WK3)
      wkX2Mode = arg;
      break;
    default:  // 0x10 firmware update, 0x14 set WK3 mode, 0x15 Vcc...: ignorati
      break;
  }
}

// Parametri aggiuntivi che dipendono dal primo parametro (Admin e Pointer)
static uint8_t winkeyExtraParams(uint8_t cmd, uint8_t first) {
  if (cmd == 0x00) {
    switch (first) {
      case 0x00:
      case 0x0E:
      case 0x0F:
      case 0x16: return 1;
      default: break;
    }
  } else if (cmd == 0x16) {
    if (first == 0x01 || first == 0x03) return 1;
  }
  return 0;
}

// Numero di parametri per comando 0x00-0x1F (dopo il byte comando)
static const uint8_t wkParamCount[32] = {
  1,  // 0x00 Admin
  1,  // 0x01 Sidetone
  1,  // 0x02 Set WPM
  1,  // 0x03 Weighting
  2,  // 0x04 PTT lead/tail
  3,  // 0x05 Speed pot setup
  1,  // 0x06 Pause
  0,  // 0x07 Get speed pot
  0,  // 0x08 Backspace
  1,  // 0x09 PinConfig
  0,  // 0x0A Clear buffer
  1,  // 0x0B Key immediate
  1,  // 0x0C HSCW speed
  1,  // 0x0D Farnsworth
  1,  // 0x0E Mode register
  15, // 0x0F Load defaults
  1,  // 0x10 First extension
  1,  // 0x11 Key compensation
  1,  // 0x12 Paddle switchpoint
  0,  // 0x13 NOP
  1,  // 0x14 Software paddle
  0,  // 0x15 Request status
  1,  // 0x16 Pointer (+1 per sub 1 e 3)
  1,  // 0x17 Dit/dah ratio
  1,  // 0x18 PTT on/off (buffered)
  1,  // 0x19 Key down n secondi (buffered)
  1,  // 0x1A Wait n secondi (buffered)
  2,  // 0x1B Merge letters (buffered)
  1,  // 0x1C Speed change (buffered)
  1,  // 0x1D HSCW speed (buffered) / selezione TX
  0,  // 0x1E Cancel buffered speed
  0   // 0x1F Buffered NOP
};

// Esegue un comando con tutti i parametri gia' ricevuti
void winkeyExecCmd(uint8_t cmd, uint8_t *p, uint8_t n) {
  switch (cmd) {
    case 0x00: winkeyHandleAdmin(p[0], n > 1 ? p[1] : 0); break;
    case 0x01: winkeyApplySidetone(p[0]); break;
    case 0x02:  // Set WPM immediato (0 = leggi pot: non c'e' pot, ignorato)
      if (p[0] != 0) winkeySetWpm(p[0]);
      break;
    case 0x03: winkeySetWeight(p[0]); break;
    case 0x04:
      wkPttLead = p[0];
      wkPttTailTime = p[1];
      break;
    case 0x05:
      wkSpeedPotMin = p[0];
      wkSpeedPotRange = p[1];
      break;
    case 0x06: wkPaused = (p[0] != 0); break;
    case 0x07:  // Get speed pot: 0x80 | (wpm - min)
      {
        int v = wpm - (int)wkSpeedPotMin;
        wkWrite((uint8_t)(0x80 | (constrain(v, 0, 63) & 0x3F)));
        break;
      }
    case 0x08:  // Backspace: solo se l'ultimo elemento e' un carattere
      LOCK();
      if (buffer.length() > 0 && (uint8_t)buffer.charAt(buffer.length() - 1) >= 0x20)
        buffer.remove(buffer.length() - 1);
      UNLOCK();
      break;
    case 0x09: wkPinCfg = p[0]; break;
    case 0x0A:  // Clear buffer: annulla anche pausa, tune e cambio velocita' buffered
      clearBuffer();
      wkAbort = true;
      wkPaused = false;
      if (isTuneMode) winkeySetTune(false);
      if (wkBufferedSpeed && wkLastUnbufferedWpm > 0) winkeySetWpm(wkLastUnbufferedWpm);
      if (wkSending) {
        wkSending = false;
        wkSendStatus();
      }
      postDisplay(DISP_CLEAR);
      break;
    case 0x0B: winkeySetTune(p[0] != 0); break;  // Key immediate
    case 0x0C:                                   // HSCW: nn*100 lpm -> wpm = lpm/5
      if (p[0] != 0) winkeySetWpm((int)p[0] * 100 / 5);
      break;
    case 0x0D: winkeySetFarnsworth(p[0]); break;
    case 0x0E: winkeyApplyModeReg(p[0]); break;
    case 0x0F:  // Load defaults: mode, wpm, sidetone, weight, lead, tail, potMin, potRange,
                // X2/1stExt, keycomp, farns, paddleSP, ratio, pincfg, X1
      winkeyApplyModeReg(p[0]);
      if (p[1] != 0) winkeySetWpm(p[1]);
      winkeyApplySidetone(p[2]);
      winkeySetWeight(p[3]);
      wkPttLead = p[4];
      wkPttTailTime = p[5];
      wkSpeedPotMin = p[6];
      wkSpeedPotRange = p[7];
      wkX2Mode = p[8];
      wkKeyComp = p[9];
      winkeySetFarnsworth(p[10]);
      wkPaddleSP = p[11];
      winkeySetRatio(p[12]);
      wkPinCfg = p[13];
      wkX1Mode = p[14];
      break;
    case 0x10: wkFirstExtension = p[0]; break;
    case 0x11: wkKeyComp = p[0]; break;
    case 0x12: wkPaddleSP = p[0]; break;
    case 0x13: break;                    // NOP
    case 0x14: break;                    // software paddle: non supportato
    case 0x15: wkWrite(winkeyStatus()); break;  // risposta sempre, anche a host chiuso
    case 0x16: break;                    // pointer: parametri consumati, ignorato
    case 0x17: winkeySetRatio(p[0]); break;

    // ---- buffered: in coda con il testo, eseguiti in ordine ----
    case 0x18:
      {
        const uint8_t t[2] = { WKT_PTT, (uint8_t)(p[0] ? 2 : 1) };
        wkQueue(t, 2, false);
        break;
      }
    case 0x19:
      {
        const uint8_t t[2] = { WKT_KEYDN, (uint8_t)(p[0] + 1) };
        wkQueue(t, 2, true);
        break;
      }
    case 0x1A:
      {
        const uint8_t t[2] = { WKT_WAIT, (uint8_t)(p[0] + 1) };
        wkQueue(t, 2, true);
        break;
      }
    case 0x1B:
      {
        const uint8_t t[3] = { WKT_MERGE, p[0], p[1] };
        wkQueue(t, 3, true);
        break;
      }
    case 0x1C:
      {
        const uint8_t t[2] = { WKT_SPEED, p[0] };
        wkQueue(t, 2, false);
        break;
      }
    case 0x1D:  // nn > 1: HSCW buffered; nn = 0/1: selezione TX (non supportata)
      if (p[0] > 1) {
        const uint8_t t[2] = { WKT_SPEED, (uint8_t)constrain((int)p[0] * 100 / 5, MIN_WPM, MAX_WPM) };
        wkQueue(t, 2, false);
      }
      break;
    case 0x1E:
      {
        const uint8_t t[1] = { WKT_CANCEL_SPEED };
        wkQueue(t, 1, false);
        break;
      }
    case 0x1F: break;  // buffered NOP
    default: break;
  }
}

// ---- housekeeping: status non sollecitati, XOFF, fine trasmissione, timeout --
static void winkeyHousekeeping() {
  unsigned long now = millis();

  if (wkBleDisconnectPending) {
    wkBleDisconnectPending = false;
    if (wkFromBle) {  // host BLE sparito = Host Close implicito
      winkeyReset();
      wkFromBle = false;
    }
  }

  // comando incompleto per troppo tempo -> reset del parser
  if ((wkCmd != 0xFF || wkSkip || wkEchoNext) && (now - wkLastByte > WK_CMD_TIMEOUT_MS)) {
    winkeyResetParser();
    wkSendStatus();
  }

  // break-in dal paddle
  if (wkBreakinPending) {
    wkBreakinPending = false;
    wkSending = false;
    if (winkeyHostOpen) {
      wkWrite(0xC6);  // BREAKIN | BUSY
      wkWrite(0xC0);
    }
  }

  // transizione XOFF
  bool xoff = (wkBufLen() > WK_XOFF_LEVEL);
  if (xoff != wkXoff) {
    wkXoff = xoff;
    if (winkeyHostOpen) wkWrite(winkeyStatus());
  }

  // fine trasmissione: buffer vuoto e nulla in uscita -> 0xC0
  if (wkSending) {
    if (wkBufLen() == 0 && !wkTxBusy) {
      if (wkIdleSince == 0) {
        wkIdleSince = now ? now : 1;
      } else if (now - wkIdleSince >= 2) {
        wkSending = false;
        wkIdleSince = 0;
        wkSendStatus();
      }
    } else {
      wkIdleSince = 0;
    }
  } else {
    wkIdleSince = 0;
  }
}

// ---- parser a macchina a stati ---------------------------------------------
static void winkeyFeedByte(uint8_t b) {
  wkLastByte = millis();
  if (wkSkip) {  // upload EEPROM: scarta
    wkSkip--;
    return;
  }
  if (wkEchoNext) {  // Admin 4: echo del byte successivo
    wkEchoNext = false;
    wkWrite(b);
    return;
  }
  if (wkCmd == 0xFF) {
    if (b >= 0x20) {  // testo CW
      winkeyQueueText(b);
      return;
    }
    wkCmd = b;  // byte comando
    wkIdx = 0;
    wkNeed = wkParamCount[b];
    if (wkNeed == 0) {
      winkeyExecCmd(wkCmd, wkParams, 0);
      wkCmd = 0xFF;
    }
    return;
  }
  // byte di parametro
  wkParams[wkIdx++] = b;
  if (wkIdx == 1) {
    if (wkCmd == 0x00 && b == 0x04) {  // Admin Echo
      wkEchoNext = true;
      wkCmd = 0xFF;
      return;
    }
    if (wkCmd == 0x00 && b == 0x0D) {  // Admin Load EEPROM: 256 byte da scartare
      wkSkip = 256;
      wkCmd = 0xFF;
      return;
    }
    wkNeed += winkeyExtraParams(wkCmd, b);
  }
  if (wkIdx >= wkNeed) {
    winkeyExecCmd(wkCmd, wkParams, wkIdx);
    wkCmd = 0xFF;
  }
}

void checkSerialWinkey() {
  if (Trainer::active()) {  // CW Trainer attivo: scarta l'input del protocollo e azzera il parser
    winkeyResetParser();
    wkBleRxTail = wkBleRxHead;
    for (unsigned i = 0; i < 128 && Serial.available(); ++i) Serial.read();
    return;
  }
  while (wkBleRxTail != wkBleRxHead) {  // BLE
    uint8_t b = wkBleRx[wkBleRxTail];
    wkBleRxTail = (wkBleRxTail + 1) % WK_BLE_RX_SIZE;
    wkFromBle = true;
    winkeyFeedByte(b);
  }
  while (Serial.available()) {  // USB seriale
    wkFromBle = false;
    winkeyFeedByte(Serial.read());
  }
  winkeyHousekeeping();
  wkBleTxFlush();
}


// ============================================================================
// TASKS
// ============================================================================
void morseTask(void *parameter) {
  dbg.println("MorseTask started Core 0");
  vTaskDelay(2000 / portTICK_PERIOD_MS);  // attendi stabilizzazione pin paddle
  bool trainerInputArmed = false;
  uint32_t trainerReleasedSince = 0;
  while (true) {
    using Phase = Trainer::Phase;
    const Phase trainerPhase = Trainer::phase();
    if (trainerPhase != Phase::Off) {
      if (trainerPhase == Phase::Running) {
        trainerReleasedSince = 0;
        if (Trainer::resetInput()) {
          if (ditToneFlag || dahToneFlag || manual_ON) paddle_morse_Off();
          ditOnFlag = dahOnFlag = ditToneFlag = dahToneFlag = manual_ON = false;
          ditPaddleFlag = dahPaddleFlag = 0;
          paddleChar = paddleSpace = false;
          paddleOutTime = 0;
          morseNum = 1;
          trainerInputArmed = false;
        }
        if (Trainer::captureEnabled()) {
          if (paddleIdle()) trainerInputArmed = true;
          if (trainerInputArmed) {
            printDitDah();
            checkPaddle();
          }
        } else if (char trainingCharacter = Trainer::queued()) {
          sendMorseChar(trainingCharacter);
          Trainer::consumed();
        }
      } else {
        if (ditToneFlag || dahToneFlag || manual_ON) paddle_morse_Off();
        trainerInputArmed = false;
        ditOnFlag = dahOnFlag = ditToneFlag = dahToneFlag = manual_ON = false;
        ditPaddleFlag = dahPaddleFlag = 0;
        paddleChar = paddleSpace = false;
        paddleOutTime = 0;
        morseNum = 1;
        const bool draining = trainerPhase == Phase::Stopping || trainerPhase == Phase::Closing;
        const uint32_t now = millis();
        if (!draining || !paddleIdle()) trainerReleasedSince = 0;
        else if (!trainerReleasedSince) trainerReleasedSince = now;
        if (trainerReleasedSince && now - trainerReleasedSince >= 30) {
          LOCK();
          buffer = "";
          tcpMorse = "";
          tcpMorseOwner = 0;
          tcpTuneOwner.store(0);
          isBufferMode = isTuneMode = beaconActive = stopRequested = false;
          UNLOCK();
          Trainer::consumed();
          portENTER_CRITICAL(&rfLock);
          digitalWrite(MORSE_OUT, LOW);
          if (trainerPhase == Phase::Stopping) Trainer::stopped();
          else if (Trainer::serialIsDrained() && paddleIdle()) Trainer::closed();
          portEXIT_CRITICAL(&rfLock);
        }
      }
      vTaskDelay(pdMS_TO_TICKS(1));
      continue;
    }
    if (callMode) {
      if (callMode == 1) {
        checkPaddle();
        printDitDah();
      } else if (paddleIdle()) {
        paddle_morse_Off();
        LOCK();
        buffer = "";
        tcpMorse = "";
        tcpMorseOwner = 0;
        tcpTuneOwner.store(0);
        isBufferMode = false;
        isTuneMode = beaconActive = false;
        ditOnFlag = dahOnFlag = ditToneFlag = dahToneFlag = manual_ON = false;
        ditPaddleFlag = dahPaddleFlag = 0;
        paddleChar = paddleSpace = false;
        morseNum = 1;
        UNLOCK();
        callInput.store(0);
        callMode.store(0);
      }
      vTaskDelay(pdMS_TO_TICKS(1));
      continue;
    }
    LOCK();
    bool beacon = beaconActive;
    bool bufEmpty = (buffer.length() == 0);
    bool tuneOn = isTuneMode;
    UNLOCK();

    const auto tunePeer = tcpTuneOwner.load();
    if (tunePeer) {
      if (!tuneOn && tunePeer == TcpK3ng::session() && paddleIdle()) {
        tuneOn = true;
      } else {
        auto expected = tunePeer;
        if (tcpTuneOwner.compare_exchange_strong(expected, 0) && !tuneOn) postDisplay(DISP_TUNE, 0);
      }
    }

    // TUNE MODE: attiva tono una sola volta, poi mantieni
    static bool tuneWasOn = false;
    if (tuneOn && !tuneWasOn) {
      // Prima volta che tune si attiva: avvia DAC
      LOCK();
      bool muted = isMuted;
      dac_cosine_atten_t vol = toneVol;
      int freq = audioTone;
      UNLOCK();
      setRfHigh();  // PTT ON
      if (!muted) {
        dac1.outputCW(freq, vol);
        dac1.enable();
      }
      postDisplay(DISP_TX_LED, 1);
      tuneWasOn = true;
    } else if (!tuneOn && tuneWasOn) {
      // Tune appena disattivato: spegni DAC
      dac1.disable();
      digitalWrite(MORSE_OUT, LOW);  // PTT OFF
      postDisplay(DISP_TX_LED, 0);
      tuneWasOn = false;
    }
    if (tuneOn) {
      vTaskDelay(10 / portTICK_PERIOD_MS);
      continue;
    }

    // WINKEY: il paddle ha priorita' sulla seriale (break-in)
    if (winkeyMode && !bufEmpty && !beacon) {
      if (digitalRead(PADDLE_DIT) == LOW || digitalRead(PADDLE_DAH) == LOW) winkeyPaddleBreakIn();
    }

    // PADDLE (solo se buffer vuoto e non beacon)
    if (bufEmpty && !beacon) {
      checkPaddle();
      printDitDah();  // decodifica e mostra carattere sul display
    }

    // BEACON
    if (beacon && bufEmpty) {
      unsigned long now = millis();
      LOCK();
      unsigned long interval = beaconInterval;
      unsigned long last = lastBeaconTime;
      UNLOCK();
      if (now - last >= interval) {
        LOCK();
        buffer += cqMessage;
        lastBeaconTime = now;
        UNLOCK();
      }
    }

    // BUFFER TX
    sendFromBuffer();

    vTaskDelay(2 / portTICK_PERIOD_MS);
  }
}

// lvglTask RIMOSSO: LVGL ora gira nel loop() su Core 1 (Arduino framework)
// Questo garantisce che lv_timer_handler() giri sempre sullo stesso core
// dove setup() ha creato tutti gli oggetti LVGL.

bool WebControl::readSnapshot(uint32_t peer, WebControl::Snapshot &data) {
  if (xSemaphoreTake(xMutex, 0) != pdTRUE) return false;
  data.wpm = wpm;
  data.freq = audioTone;
  data.volume = volumeUiLevel(volumeLevel);
  data.ratio = lroundf(dahRatio * 100);
  data.weight = lroundf(spacing_Weight * 100);
  data.mode = currentMode == IAMBIC_A ? 'A' : currentMode == IAMBIC_B ? 'B' :
              currentMode == MANUAL ? 'K' : 'O';
  data.key = digitalRead(MORSE_OUT) == HIGH;
  data.cw = data.key || cwOutputActive.load(std::memory_order_relaxed) || morseBufferBusy.load();
  data.tx = txEnabled;
  data.muted = isMuted;
  data.localQueued = buffer.length();
  data.webQueued = tcpMorseOwner == peer ? tcpMorse.length() : 0;
  UNLOCK();
  return true;
}

static bool processWebCommand(const WebControl::Command &command) {
  if (Trainer::active()) return false;
  const uint32_t peer = command.peer;
  if (WebControl::session() != peer) return false;
  switch (command.type) {
    case 't':
      return enqueueTcpMorse(peer, String(command.text));
    case 'c': {
      LOCK();
      if (tcpMorseOwner == peer) tcpMorse = "";
      UNLOCK();
      return WebControl::session() == peer;
    }
    case 'q': case 'n': case 'h': case 'i': case 'a': case 'z': {
      LOCK();
      const String &saved = command.type == 'q' ? cqMessage : command.type == 'n' ? nameMessage :
                            command.type == 'h' ? qthMessage : command.type == 'z' ? rstMessage : antRigMessage;
      String text = saved;
      UNLOCK();
      return text.length() && enqueueTcpMorse(peer, text);
    }
    case 'm':
      processK3ngLine(String("\\") + command.text[0], peer);
      return true;
    case 'w': case 'f': case 'v': case 'r': case 's': {
      const char op = command.type == 'w' ? 'S' : command.type == 'f' ? 'F' :
                      command.type == 'v' ? 'L' : command.type == 'r' ? 'R' : 'W';
      processK3ngLine(String("\\") + op + command.text, peer);
      return true;
    }
    default: return false;
  }
}

void serialTask(void *parameter) {
  dbg.println("SerialTask started Core 0");
  while (true) {
    portENTER_CRITICAL(&rfLock);
    const bool trainer = Trainer::active();
    trainerSerialBusy = !trainer;
    portEXIT_CRITICAL(&rfLock);
    if (trainer) {
      if (!winkeyMode) checkSerialBle();
      checkSerialWinkey();
    } else {
      checkSerial();
    }
    if (!touchCalActive) {
      static char line[TcpK3ng::LineLimit + 1];
      uint32_t peer;
      if (TcpK3ng::readLine(line, peer)) processK3ngLine(String(line), peer);
      WebControl::Command command;
      if (WebControl::take(command)) WebControl::complete(command, processWebCommand(command));
    }
    portENTER_CRITICAL(&rfLock);
    trainerSerialBusy = false;
    if (trainer && !Serial.available()) Trainer::serialDrained();
    portEXIT_CRITICAL(&rfLock);
    vTaskDelay(1 / portTICK_PERIOD_MS);
  }
}

// ============================================================================
// TIMER ISR
// ============================================================================
void IRAM_ATTR onMorseTimer() {
  morseTimerTick++;
}

// ============================================================================
// UTILITY
// ============================================================================
String getModeName() {
  switch (currentMode) {
    case IAMBIC_A: return "Iambic A";
    case IAMBIC_B: return "Iambic B";
    case MANUAL: return "Manual";
    case AUTO_MODE: return "Auto";
    default: return "Unknown";
  }
}

// Read with the timing state locked.
static bool farnsworthActive() {
  return farnsworthEnabled && qrssMode == QRSS_OFF && farnsworthWPM >= 5 && farnsworthWPM < wpm;
}

void calculateMorseTiming() {
  // Chiamata con LOCK già tenuto dall'esterno
  displayRefreshPending.fetch_or(REFRESH_FARNSWORTH, std::memory_order_relaxed);

  // PRIORITÀ 1: QRSS (modalità ultra-lenta)
  if (qrssMode != QRSS_OFF) {
    // QRSS: timing basato su qrssDitMs (già calcolato in secondi)
    ditLength = qrssDitMs;
    dahLength = ditLength * 3.0f;   // DAH = 3x DIT (standard morse)
    elemSpace = ditLength * 1.0f;   // Spazio elemento = 1 DIT
    charSpace = ditLength * 3.0f;   // Spazio carattere = 3 DIT
    wordSpace_ = ditLength * 7.0f;  // Spazio parola = 7 DIT

    // dbg.printf("Timing QRSS%d: dit=%.0f ms (%.3f WPM)\n",
    //               (int)qrssMode, ditLength, 1200.0f / ditLength);
    // dbg.printf("  dit=%.0f dah=%.0f el=%.0f ch=%.0f wrd=%.0f ms\n",
    //               ditLength, dahLength, elemSpace, charSpace, wordSpace_);
    return;
  }

  ditLength = 1200.0f / wpm;
  dahLength = ditLength * dahRatio;
  charSpace = ditLength * 3.0f * spacing_Weight;
  elemSpace = ditLength * spacing_Weight;
  wordSpace_ = ditLength * 7.0f * spacing_Weight;

  if (farnsworthActive()) {
    const auto spacing = MorseSpacing::weightedParisGaps(
        farnsworthWPM, (int)ditLength, (int)dahLength, (int)elemSpace, charSpace / 3.0f);
    charSpace = spacing.character;
    wordSpace_ = spacing.word;
  }
}

int calculateDitDuration() {
  return (int)ditLength;
}

// ============================================================================
// PREFERENCES
// ============================================================================

void updateClockLVGL() {
  if (ui_LabelClock == NULL) return;

  char buf[64];
  ClockSettings::formatDisplay(buf, sizeof(buf));
  lv_label_set_text(ui_LabelClock, buf);
  lv_label_set_recolor(ui_LabelClock, true);
  lv_obj_set_style_border_color(ui_LabelClock,
      lv_color_hex(time(nullptr) >= 1577836800 ? 0x00FF7F : 0xFF4500), 0);
  ClockSettings::refresh();

}
// ============================================================================
// MAIN LOOP LVGL gira qui, su Core 1 garantito da Arduino framework
// Questo e l'unico posto sicuro per lv_timer_handler() e processDisplayQueue()
// perché setup() crea tutti gli oggetti LVGL su Core 1 (loopTask Arduino)
// ============================================================================
#if WIFI_PREP_DIAGNOSTICS
static void reportDiagnostics() {
  static uint32_t lastReport = 0;
  static uint32_t lastAttempt = 0;
  const uint32_t now = millis();
  if (winkeyMode || now - lastReport < 60000 || now - lastAttempt < 1000) return;
  lastAttempt = now;
  if (Serial.available() || digitalRead(MORSE_OUT) == HIGH) return;
  if (xSemaphoreTake(xMutex, 0) != pdTRUE) return;
  const bool busy = buffer.length() != 0 || isTuneMode;
  UNLOCK();
  if (busy) return;

  char line[128];
  const int length = snprintf(
    line, sizeof(line), "[DIAG] heap=%lu min=%lu maxInt=%lu stack=%lu/%lu/%lu/%lu drop=%lu/%lu alloc=%lu\n",
    (unsigned long)ESP.getFreeHeap(),
    (unsigned long)ESP.getMinFreeHeap(),
    (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
    (unsigned long)uxTaskGetStackHighWaterMark(morseTaskHandle),
    (unsigned long)uxTaskGetStackHighWaterMark(serialTaskHandle),
    (unsigned long)uxTaskGetStackHighWaterMark(NULL),
    (unsigned long)diagBleStack.load(std::memory_order_relaxed),
    (unsigned long)diagDisplayDrops.load(std::memory_order_relaxed),
    (unsigned long)diagBleDrops.load(std::memory_order_relaxed),
    (unsigned long)diagAllocFailures.load(std::memory_order_relaxed));
  if (length > 0 && length < (int)sizeof(line) && Serial.availableForWrite() >= length) {
    Serial.write(reinterpret_cast<const uint8_t *>(line), length);
    lastReport = now;
  }
}
#endif

void loop() {
  if (!appReady) {
    delay(1000);
    return;
  }

  // ===============================
  // BLE deferred operations (SAFE)
  // ===============================
  if (bleUiUpdatePending.exchange(false)) updateBleButton();


  if (bleSetupStarted && !bleSetupFailed && !radioRestartPending()) {
    if (bleSetupDone && !bleEnabled) {
      bleInit();
    } else if (!bleSetupDone && millis() - bleSetupStartedAt >= 10000) {
      // Il wrapper NimBLE puo restare in attesa della sincronizzazione.
      // Lasciamo il task isolato fino al prossimo riavvio controllato.
      logBleHeap("sync_timeout", 0);
      cw_nimble_trace_dump(!winkeyMode);
      bleSetupFailed = true;
      bleUiUpdatePending = true;
    }
  }
  static bool advertisePending = false;
  static uint32_t advertiseAt = 0;
  if (bleReadvertise.exchange(false)) {
    advertiseAt = millis() + 2000;
    advertisePending = true;
  }
  if (advertisePending && static_cast<int32_t>(millis() - advertiseAt) >= 0) {
    advertisePending = false;
    if (bleEnabled && !bleClientConnected && !radioRestartPending()) {
      logBleHeap("readvertising", NimBLEDevice::startAdvertising());
    }
  }

  // WinKey: colore pulsante Mode quando l'host PC apre/chiude la connessione
  {
    static bool lastWkOpen = false;
    static bool lastWkMode = false;
    const bool wkNow = winkeyMode;
    if (winkeyHostOpen != lastWkOpen || wkNow != lastWkMode) {
      lastWkOpen = winkeyHostOpen;
      lastWkMode = wkNow;
      updateProtocolButton();
    }
  }

  processDisplayQueue();  // consuma messaggi da morseTask
  lv_timer_handler();     // LVGL ridisegna e processa touch
  Trainer::poll();
  QsoLocal::poll();
  wifiStaLoop(!winkeyMode);
  const uint32_t networkAddress = wifiStaTcpAddress();
  WebControl::poll(networkAddress, !winkeyMode);
  if (!winkeyMode) {
    static unsigned previousRadio = 0;
    const unsigned radio = bleEnabled ? 3 : WebControl::service() == WebControl::Service::Ready ? 2 :
                           networkAddress ? 1 : 0;
    if (radio != previousRadio) {
      previousRadio = radio;
      const char *const phases[] = {"RADIO OFF", "WIFI", "WEB", "BLE"};
      reportO1Memory(phases[radio]);
    }
  }
  TcpK3ng::poll(WebControl::busy() || Trainer::active() ? 0 : networkAddress);
  persistVolume();
  if (!radioRestartPending() && touchCalRequested.exchange(false)) {
    TcpK3ng::poll(0);
    WebControl::poll(0, !winkeyMode);
    touchCalCancelled = false;
    touchCalActive = true;
    runTouchCalibration();
    touchCalActive = false;
    lv_obj_invalidate(lv_scr_act());
  }

  if (sdTxtListDirty.load() && !sdPopup && !adminSdBusy && sdState == SD_IDLE && !Trainer::active()) {
    static uint32_t lastRefresh = 0;
    if (millis() - lastRefresh >= 500) {
      lastRefresh = millis();
      if (sdTxtListDirty.exchange(false) && !sdScanFiles()) sdTxtListDirty.store(true);
    }
  }

  // SD Player: inietta prossimo carattere nel buffer morse quando in play
  sdPlayerTask();
  serviceRadioRestart();

  // Aggiorna label freq/vol/wpm nel tab SD ogni 2 secondi
  static uint32_t lastSdInfoMs = 0;
  if (millis() - lastSdInfoMs > 2000) {
    sdUpdateInfoLabel();
    sdUpdateWpmLabel();
    lastSdInfoMs = millis();
  }

  if (millis() - lastClockUpdate >= 1000) {
    lastClockUpdate = millis();
    updateClockLVGL();
  }
#if WIFI_PREP_DIAGNOSTICS
  reportDiagnostics();
#endif
  delay(5);  // 5ms valore raccomandato LVGL
}
