# IW1RMM CW Encoder — v7.8.0

[English README](README_EN.md) · [Sito e guida visiva bilingue](https://mfalco1959.github.io/IW1RMM_CW_Encoder/)

Keyer Morse per ESP32-2432S028R (CYD), display ILI9341 320×240 e touch resistivo, derivato dal firmware VK2IDL.

## Novità

- CW Trainer: ascolto, COPY, esercizi, feedback di manipolazione, progressione Koch e dizionari IT/EN.
- QSO LOGGER su CYD e WEB: archivi ADIF su SD, creazione, apertura, inserimento, controllo duplicati e import/export.
- Wi-Fi STA, tre profili, scansione, TCP K3NG e WEB CONTROL per inviare CW, gestire macro e file SD.
- BLE Nordic UART (NimBLE-Arduino, dispositivo CW_Encoder) tramite Serial Bluetooth Terminal; Wi-Fi e BLE non simultanei.
- UTC, NTP, ora locale e RTC DS3231 opzionale.
- Manipolazione Iambic A/B, Manual, Auto, macro, QRSS, HSCW, beacon, contest, Farnsworth, calibrazione touch, memorie K3NG, seriale USB K3NG e sottoinsieme WinKey.

## Installazione e download

### CYD nuovo — prima installazione (senza Arduino IDE)

1. Collega un **ESP32-2432S028R (4 MB)** con un cavo USB dati e scollega il ricetrasmettitore.
2. Apri **[Installa v7.8.0 nel browser](https://mfalco1959.github.io/IW1RMM_CW_Encoder/install.html?lang=it)** in Chrome o Edge desktop, scegli la porta seriale e conferma.
3. Attendi, riavvia e calibra il touch; consulta il manuale.

**Attenzione:** la prima installazione cancella la flash interna e le impostazioni. Per preservarle, usa l'aggiornamento qui sotto. Alternativa: [pacchetto prima installazione ZIP](IW1RMM_CW_Encoder/releases/v7.8.0/first-install/IW1RMM_V780_FIRST_INSTALL.zip) con immagine completa, BAT Windows e istruzioni esptool. Verifiche offline completate; collaudo fisico ancora da effettuare.

### Aggiornamento e compilazione

- [v7.8.0 – ZIP](IW1RMM_CW_Encoder/releases/v7.8.0/IW1RMM_CW_Encoder_v7.8.0.zip)
- [BIN v7.8.0](IW1RMM_CW_Encoder/releases/v7.8.0/IW1RMM_CW_Encoder_v7.8.0.ino.bin)
- [BUILD_OK.json](IW1RMM_CW_Encoder/releases/v7.8.0/BUILD_OK.json) · [SHA-256](IW1RMM_CW_Encoder/releases/v7.8.0/BUILD_VERIFICATION.md)

Il pacchetto ZIP è la cartella di build autonoma: contiene lo sketch, le librerie vendor modificate, la configurazione, gli script Windows e il binario finale verificato con il relativo manifest. Estrarlo in una cartella separata.

1. Preparare Arduino CLI (o Arduino IDE), core ESP32 **3.3.10**, XPT2046_Touchscreen 1.4 e DacESP32 2.1.2. Il pacchetto contiene LVGL 8.4.0 O1, NimBLE-Arduino 2.6.0 e TFT_eSPI 2.5.43 configurati. Non sostituirli con le versioni standard.
2. Eseguire `COMPILA_V780.bat` per ricompilare, se necessario. Il target è ESP32 Dev Module, flash 4 MB, DIO 40 MHz, Huge APP 3 MiB, PSRAM disabilitata.
3. Per aggiornare un CYD con la medesima tabella di partizioni, scollegare il ricetrasmettitore e usare `CARICA_V780.bat`, che verifica manifest/hash e partizioni, scrivendo solo l'applicativo. Per un CYD nuovo o con partizioni diverse usare la prima installazione sopra (dopo aver salvato eventuali dati).
4. Consultare il manuale per configurazione e calibrazione.

Il sorgente del repository è identico a quello del pacchetto (il file .ino mantiene il nome storico del repository). Per ricostruire usare il ZIP completo; non è sufficiente un insieme generico di librerie Arduino. Il binario è quello fornito nella build finale, verificato con SHA-256; nessun nuovo collaudo hardware è stato svolto durante la pubblicazione.

## Documentazione

| 🇮🇹 Italiano | 🇬🇧 English |
|---|---|
| [Manuale utente v7.8.0](IW1RMM_CW_Encoder/docs/IW1RMM_v780_Manuale_Utente_IT.pdf) | [User manual v7.8.0](IW1RMM_CW_Encoder/docs/IW1RMM_v780_User_Manual_EN.pdf) |
| [Analisi routine v7.8.0](IW1RMM_CW_Encoder/docs/IW1RMM_v780_Analisi_Routine_SW_IT.pdf) | [Routine analysis v7.8.0](IW1RMM_CW_Encoder/docs/IW1RMM_v780_Software_Routine_Analysis_EN.pdf) |
| [Guida RTC DS3231 (v7.2.1)](IW1RMM_CW_Encoder/docs/RTC_DS3231_INSTALLAZIONE.md) | [RTC DS3231 guide (v7.2.1)](IW1RMM_CW_Encoder/docs/RTC_DS3231_INSTALLATION_EN.md) |
| [Manuale storico](IW1RMM_CW_Encoder/docs/CYD_Device_e_Funzioni_CW_Encoder_v714_IT.pdf) | [Legacy user guide](IW1RMM_CW_Encoder/docs/CYD_Device_and_Functions_CW_Encoder_EN.pdf) |
| [Analisi storica v7.1.4](IW1RMM_CW_Encoder/docs/IW1RMM_v714_Analisi_Routine_SW_IT.pdf) | [Legacy routine analysis v7.1.4](IW1RMM_CW_Encoder/docs/IW1RMM_v714_Software_Routine_Analysis_EN.pdf) |

## Interfaccia e schermate

![Morse 1](IW1RMM_CW_Encoder/images/v7.8.0/PRINCIPALI/MORSE1.png) ![CW Trainer](IW1RMM_CW_Encoder/images/v7.8.0/TRAINER/TRAINER_RANDOM.png) ![QSO Logger](IW1RMM_CW_Encoder/images/v7.8.0/LOGGER/QSO_ENTRY.png)

![WEB CONTROL](IW1RMM_CW_Encoder/images/v7.8.0/WEB/WEB_HOME.png)

[Indice completo delle 55 viste CYD e 6 WEB](IW1RMM_CW_Encoder/images/v7.8.0/INDICE_SCHERMATE.md). Immagini illustrative con dati dimostrativi, non fotografie o risultati di collaudo hardware.

## Hardware

![Circuito originale](IW1RMM_CW_Encoder/images/schematic.jpg)
![Cablaggio paddle e tasto](IW1RMM_CW_Encoder/images/hardware_connections.jpg)
![Foto cablaggio interno](IW1RMM_CW_Encoder/images/internal_wiring.jpg)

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

### Modifica RTC v7.2.1
Modulo DS3231SN opzionale, GPIO16/17. Per il CYD documentato rimuovere **R16 e R20**, lasciare il LED RGB in sede e seguire lo schema. Verificare revisione della scheda e livelli/tensioni prima di alimentare; la batteria di backup è necessaria per mantenere l'orario a dispositivo spento.

![Installazione originale DS3231](IW1RMM_CW_Encoder/docs/images/RTC_DS3231_CYD_collegamenti.png)

### Bluetooth
Utilizzare [Serial Bluetooth Terminal](https://play.google.com/store/apps/details?id=de.kai_morich.serial_bluetooth_terminal), attivare BLE e collegarsi a **CW_Encoder** con NUS. L'immagine storica dello smartphone resta a titolo illustrativo sulla homepage.

### Case CYD2USB
[Pacchetto delle quattro parti e assieme](IW1RMM_CW_Encoder/hardware/CYD2USB/CASE_CYD2USB_COMPLETO_5_5mm.zip). Apertura comune micro-USB/USB-C, scritta CW Encoder da 5,5 mm incisa 0,4 mm. Geometria STL verificata; montaggio reale e tolleranze USB da collaudare. I quattro STL originali restano in [hardware](IW1RMM_CW_Encoder/hardware/).

![Assieme esploso](IW1RMM_CW_Encoder/hardware/CYD2USB/anteprime/ESPLOSO.png)

## Crediti e licenza
VK2IDL (original firmware), IW1RMM/Mauri (CYD adaptation and development), K3NG, K1EL, LVGL, Brian Lough and the CYD community. [GNU GPL v3](LICENSE). [Trainer word-list attribution (CC BY-SA 4.0)](IW1RMM_CW_Encoder/TRAINER_WORDS_LICENSE.md).


73 de Mauri · IW1RMM
