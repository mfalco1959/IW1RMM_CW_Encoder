# IW1RMM CW Encoder — v7.8.0

[README italiano](README.md) · [Bilingual website and visual guide](https://mfalco1959.github.io/IW1RMM_CW_Encoder/)

Morse keyer for the ESP32-2432S028R (CYD), with ILI9341 320×240 resistive touchscreen, based on the original VK2IDL firmware.

## What's new

- CW Trainer: listening, COPY, exercises, keying feedback, Koch progression and English/Italian word lists.
- QSO LOGGER on CYD and WEB: ADIF files on SD, creation, opening, record entry, duplicate checking and import/export.
- Wi-Fi station mode, three profiles, scanning, TCP K3NG and WEB CONTROL for CW sending, macros and SD files.
- Bluetooth LE Nordic UART (NimBLE-Arduino, device CW_Encoder) with Serial Bluetooth Terminal; Wi-Fi and BLE are mutually exclusive.
- UTC, NTP, local time and optional DS3231 RTC.
- Iambic A/B, Manual, Auto, macros, QRSS, HSCW, beacon, contest, Farnsworth, touch calibration, K3NG memories, USB K3NG and a subset of WinKey.

## Installation and downloads

### New CYD — first installation (no Arduino IDE)

1. Connect an **ESP32-2432S028R (4 MB)** with a USB data cable, with the radio disconnected.
2. Open **[Install v7.8.0 in the browser](https://mfalco1959.github.io/IW1RMM_CW_Encoder/install.html?lang=en)** in desktop Chrome or Edge, choose the serial port and confirm.
3. Wait, restart and calibrate the touch screen; consult the manual.

**Warning:** first installation erases internal flash and saved settings. To preserve them, use the update below. Alternative: [first-install ZIP](IW1RMM_CW_Encoder/releases/v7.8.0/first-install/IW1RMM_V780_FIRST_INSTALL.zip) containing a full image, Windows BAT and esptool instructions. Offline verification completed; physical first-install test pending.

### Update and build from source

- [v7.8.0 – ZIP](IW1RMM_CW_Encoder/releases/v7.8.0/IW1RMM_CW_Encoder_v7.8.0.zip)
- [BIN v7.8.0](IW1RMM_CW_Encoder/releases/v7.8.0/IW1RMM_CW_Encoder_v7.8.0.ino.bin)
- [BUILD_OK.json](IW1RMM_CW_Encoder/releases/v7.8.0/BUILD_OK.json) · [SHA-256](IW1RMM_CW_Encoder/releases/v7.8.0/BUILD_VERIFICATION.md)

The ZIP is the self-contained build folder: sketch, modified vendor libraries, configuration, Windows scripts and the verified final binary with its manifest. Extract it into a separate directory.

1. Install Arduino CLI (or Arduino IDE), ESP32 core **3.3.10**, XPT2046_Touchscreen 1.4 and DacESP32 2.1.2. The package includes the configured LVGL 8.4.0 O1, NimBLE-Arduino 2.6.0 and TFT_eSPI 2.5.43 libraries. Do not substitute stock libraries.
2. Run `COMPILA_V780.bat` to rebuild if needed. Target: ESP32 Dev Module, 4 MB flash, DIO 40 MHz, Huge APP 3 MiB, no PSRAM.
3. For an existing CYD with matching partitions, disconnect the radio and run `CARICA_V780.bat`: it verifies the manifest, application hash and partition table, then writes the application only. A new board or different partition scheme requires the first-install procedure above (back up any existing data first).
4. Consult the manual for setup and touch calibration.

Repository source bytes match the package (the .ino retains the repository's original filename). Use the complete ZIP to reproduce the build; generic Arduino libraries alone are insufficient. The binary is the supplied final build, checked against its SHA-256 manifest; no new hardware test was conducted during publication.

## Documentation

| 🇮🇹 Italiano | 🇬🇧 English |
|---|---|
| [Manuale utente v7.8.0](IW1RMM_CW_Encoder/docs/IW1RMM_v780_Manuale_Utente_IT.pdf) | [User manual v7.8.0](IW1RMM_CW_Encoder/docs/IW1RMM_v780_User_Manual_EN.pdf) |
| [Analisi routine v7.8.0](IW1RMM_CW_Encoder/docs/IW1RMM_v780_Analisi_Routine_SW_IT.pdf) | [Routine analysis v7.8.0](IW1RMM_CW_Encoder/docs/IW1RMM_v780_Software_Routine_Analysis_EN.pdf) |
| [Guida RTC DS3231 (v7.2.1)](IW1RMM_CW_Encoder/docs/RTC_DS3231_INSTALLAZIONE.md) | [RTC DS3231 guide (v7.2.1)](IW1RMM_CW_Encoder/docs/RTC_DS3231_INSTALLATION_EN.md) |
| [Manuale storico](IW1RMM_CW_Encoder/docs/CYD_Device_e_Funzioni_CW_Encoder_v714_IT.pdf) | [Legacy user guide](IW1RMM_CW_Encoder/docs/CYD_Device_and_Functions_CW_Encoder_EN.pdf) |
| [Analisi storica v7.1.4](IW1RMM_CW_Encoder/docs/IW1RMM_v714_Analisi_Routine_SW_IT.pdf) | [Legacy routine analysis v7.1.4](IW1RMM_CW_Encoder/docs/IW1RMM_v714_Software_Routine_Analysis_EN.pdf) |

## Interface and screenshots

![Morse 1](IW1RMM_CW_Encoder/images/v7.8.0/PRINCIPALI/MORSE1.png) ![CW Trainer](IW1RMM_CW_Encoder/images/v7.8.0/TRAINER/TRAINER_RANDOM.png) ![QSO Logger](IW1RMM_CW_Encoder/images/v7.8.0/LOGGER/QSO_ENTRY.png)

![WEB CONTROL](IW1RMM_CW_Encoder/images/v7.8.0/WEB/WEB_HOME.png)

[Complete index: 55 CYD and 6 WEB views](IW1RMM_CW_Encoder/images/v7.8.0/INDICE_SCHERMATE.md). Illustrative screens use demonstration data, not physical test results.

## Hardware

![Original circuit](IW1RMM_CW_Encoder/images/schematic.jpg)
![Paddle and straight key wiring](IW1RMM_CW_Encoder/images/hardware_connections.jpg)
![Internal wiring](IW1RMM_CW_Encoder/images/internal_wiring.jpg)

| Function / Funzione | GPIO |
|---|---|
| CW KEY | 27 |
| DAC sidetone | 26 |
| DIT | 35 |
| DAH | 22 |
| TFT ILI9341 | MOSI 13, MISO 12, SCLK 14, CS 15, DC 2, BL 21 |
| Touch XPT2046 | MOSI 32, MISO 39, CLK 25, CS 33, IRQ 36 |
| SD | MOSI 23, MISO 19, SCK 18, CS 5 |
| DS3231 (optional / opzionale) | SDA 16, SCL 17 |

### RTC modification v7.2.1
Optional DS3231SN module on GPIO16/17. For the documented CYD revision, remove **R16 and R20**, keep the RGB LED in place and follow the wiring diagram. Verify board revision and voltage/logic compatibility before power-on; a working backup supply is needed to retain time when the device is off.

![Original DS3231 installation](IW1RMM_CW_Encoder/docs/images/RTC_DS3231_CYD_collegamenti.png)

### Bluetooth
Use [Serial Bluetooth Terminal](https://play.google.com/store/apps/details?id=de.kai_morich.serial_bluetooth_terminal), enable BLE and connect to **CW_Encoder** over NUS. The historical smartphone image remains on the homepage as an illustration.

### CYD2USB case
[Complete package: four printable parts and assembly](IW1RMM_CW_Encoder/hardware/CYD2USB/CASE_CYD2USB_COMPLETO_5_5mm.zip). Common micro-USB/USB-C opening, 5.5 mm CW Encoder engraving, 0.4 mm deep. STL geometry checked; physical fit and USB tolerances remain to be tested. The four original STLs remain in [hardware](IW1RMM_CW_Encoder/hardware/).

![Exploded assembly](IW1RMM_CW_Encoder/hardware/CYD2USB/anteprime/ESPLOSO.png)

## Credits and licence
VK2IDL (original firmware), IW1RMM/Mauri (CYD adaptation and development), K3NG, K1EL, LVGL, Brian Lough and the CYD community. [GNU GPL v3](LICENSE). [Trainer word-list attribution (CC BY-SA 4.0)](IW1RMM_CW_Encoder/TRAINER_WORDS_LICENSE.md).


73 de Mauri · IW1RMM
