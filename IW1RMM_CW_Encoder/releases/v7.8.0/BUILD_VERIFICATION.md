# IW1RMM CW Encoder v7.8.0 — build finale / final build

Pacchetto di pubblicazione derivato dall'archivio definitivo del 18 dicembre 2026.
The supplied final build is included with its original manifest. Source and binary were not rebuilt or changed for publication.

- Application: IW1RMM_CW_Encoder_v7.8.0.ino.bin (1,765,056 bytes)
- Application SHA-256: `BD7AB03A185257B0F471939C09D915E6ECCE398F42F99A6D87FB40F5D8757605`
- Huge APP partition binary SHA-256: `AAAE2888C5A6A348004B5B436F47ABB25AE32E72D9003902955A998EDA723EDD`
- QsoLocal.cpp SHA-256: `0239D6AF8F43D17A4465A4865E146EB8704C5181BF7DCCF37BB5C742254CAED0`
- Build date (UTC): 2026-12-18T11:32:23.0855227Z
- Core ESP32 3.3.10; LVGL 8.4.0 O1, NimBLE-Arduino 2.6.0 and TFT_eSPI 2.5.43 vendor versions included.
- External dependencies: Arduino CLI, XPT2046_Touchscreen 1.4, DacESP32 2.1.2, esptool 5.3.0.
- FQBN: `esp32:esp32:esp32:UploadSpeed=921600,CPUFreq=240,FlashFreq=40,FlashMode=dio,FlashSize=4M,PartitionScheme=huge_app,DebugLevel=none,PSRAM=disabled,LoopCore=1,EventsCore=1,EraseFlash=none,JTAGAdapter=default,ZigbeeMode=default`

The archive contains COMPILA_V780.bat, CARICA_V780.bat, vendor libraries and CYD configuration. The update script is for a CYD with matching partition table; it verifies the manifest and writes only the application. For new devices, see the [first-install package](first-install/IW1RMM_V780_FIRST_INSTALL.zip) and [browser installer](../../../install.html). Disconnect the radio during testing.

The application and partition binary hashes were checked against BUILD_OK.json. The older build hash printed in the original build report has been superseded by this verified manifest. The final firmware was not flashed or hardware-tested as part of this publishing work. No build caches or earlier binaries are included.

## First-install verification / Verifica prima installazione

Original full 4 MB image and four corresponding segments recovered from the original final build. Each segment was compared byte for byte with the merged image at its original flash offset; reconstruction (including erased padding) matched the full image exactly. Application and partitions match the published BUILD_OK.json. See [SHA-256 and layout](first-install/SHA256.json). This is an offline verification, not a physical CYD installation test.
