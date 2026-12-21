# Schermate IW1RMM CW Encoder v7.8.0

Le acquisizioni CYD usano LVGL 8.4.0 a 320 × 240. I JPG sono ingrandimenti 3× da 960 × 720. Le cinque immagini approvate sono copiate dagli originali. Le acquisizioni WEB usano la pagina decompressa dal GZIP del firmware in Edge a 1040 × 940.

Dati e risposte WEB sono dimostrativi. Riproduzione SD, BLE, TCP e NTP rappresentano stati dell'interfaccia. La resa ottica del display e l'interazione fisica non sono riprodotte.

KEYER in Morse 1 è un indicatore. Il selettore della modalità è IAMB-A / IAMB-B / MANUAL / AUTO. UTC/LOCAL e NTP sono controlli di CLOCK SETTINGS. Anche la lingua del Trainer si cambia direttamente nelle modalità che la supportano. OPEN LOG opera sulla selezione di LOGS.


## PRINCIPALI

| File | Descrizione | Accesso |
| --- | --- | --- |
| [MORSE1.png](PRINCIPALI/MORSE1.png) · [MORSE1.jpg](PRINCIPALI/MORSE1.jpg) | Controlli Morse e macro principali | Morse 1 |
| [MORSE2.png](PRINCIPALI/MORSE2.png) · [MORSE2.jpg](PRINCIPALI/MORSE2.jpg) | Controlli Morse aggiuntivi | Morse 2 |
| [SD.png](PRINCIPALI/SD.png) · [SD.jpg](PRINCIPALI/SD.jpg) | Lettore TXT, Trainer e Logger | SD |
| [SETTINGS.png](PRINCIPALI/SETTINGS.png) · [SETTINGS.jpg](PRINCIPALI/SETTINGS.jpg) | Impostazioni del dispositivo | Settings |
| [NET.png](PRINCIPALI/NET.png) · [NET.jpg](PRINCIPALI/NET.jpg) | Wi-Fi, profili e servizi di rete | NET |

## MORSE

| File | Descrizione | Accesso |
| --- | --- | --- |
| [MORSE1_EDITOR_CQ.png](MORSE/MORSE1_EDITOR_CQ.png) · [MORSE1_EDITOR_CQ.jpg](MORSE/MORSE1_EDITOR_CQ.jpg) | Editor CQ | Morse 1 → pressione prolungata CQ |
| [MORSE1_KEYER_MANUAL.png](MORSE/MORSE1_KEYER_MANUAL.png) · [MORSE1_KEYER_MANUAL.jpg](MORSE/MORSE1_KEYER_MANUAL.jpg) | Keyer in stato MANUAL | Morse 1 → pulsante IAMB-B |
| [MORSE1_HSCW.png](MORSE/MORSE1_HSCW.png) · [MORSE1_HSCW.jpg](MORSE/MORSE1_HSCW.jpg) | High Speed CW | Morse 1 → aumentare WPM fino alla soglia HSCW |
| [MORSE2_EDITOR_MACRO.png](MORSE/MORSE2_EDITOR_MACRO.png) · [MORSE2_EDITOR_MACRO.jpg](MORSE/MORSE2_EDITOR_MACRO.jpg) | Editor della macro composta | Morse 2 → pressione prolungata MACRO |
| [MORSE2_RATIO.png](MORSE/MORSE2_RATIO.png) · [MORSE2_RATIO.jpg](MORSE/MORSE2_RATIO.jpg) | Rapporto linea/punto | Morse 2 → RATIO |
| [MORSE2_WEIGHT.png](MORSE/MORSE2_WEIGHT.png) · [MORSE2_WEIGHT.jpg](MORSE/MORSE2_WEIGHT.jpg) | Peso della spaziatura | Morse 2 → WEIGHT |
| [MORSE2_PADDLE_REVERSE.png](MORSE/MORSE2_PADDLE_REVERSE.png) · [MORSE2_PADDLE_REVERSE.jpg](MORSE/MORSE2_PADDLE_REVERSE.jpg) | Inversione paddle | Morse 2 → PAD.REV |
| [MORSE2_BEACON.png](MORSE/MORSE2_BEACON.png) · [MORSE2_BEACON.jpg](MORSE/MORSE2_BEACON.jpg) | Intervallo del beacon | Morse 2 → tocco breve BEACON (intervallo); pressione ≥800 ms per avvio |
| [MORSE2_CONTEST.png](MORSE/MORSE2_CONTEST.png) · [MORSE2_CONTEST.jpg](MORSE/MORSE2_CONTEST.jpg) | Contatore contest | Morse 2 → pressione 0,4–<1 s (impostazione contatore) |

## SD

| File | Descrizione | Accesso |
| --- | --- | --- |
| [SD_FILE.png](SD/SD_FILE.png) · [SD_FILE.jpg](SD/SD_FILE.jpg) | Elenco TXT su SD | SD → FILE |
| [SD_PLAYING.png](SD/SD_PLAYING.png) · [SD_PLAYING.jpg](SD/SD_PLAYING.jpg) | Lettore durante la riproduzione | SD → FILE → scegliere un TXT → PLAY |

## LOGGER

| File | Descrizione | Accesso |
| --- | --- | --- |
| [QSO_ENTRY.png](LOGGER/QSO_ENTRY.png) · [QSO_ENTRY.jpg](LOGGER/QSO_ENTRY.jpg) | Inserimento con registro attivo | SD → QSO LOGGER |
| [QSO_BAND.png](LOGGER/QSO_BAND.png) · [QSO_BAND.jpg](LOGGER/QSO_BAND.jpg) | Elenco bande | QSO LOGGER → BAND |
| [QSO_MODE.png](LOGGER/QSO_MODE.png) · [QSO_MODE.jpg](LOGGER/QSO_MODE.jpg) | Elenco modi | QSO LOGGER → MODE |
| [QSO_MORE.png](LOGGER/QSO_MORE.png) · [QSO_MORE.jpg](LOGGER/QSO_MORE.jpg) | Data e ora UTC e campi facoltativi | QSO LOGGER → MORE |
| [QSO_KEYBOARD.png](LOGGER/QSO_KEYBOARD.png) · [QSO_KEYBOARD.jpg](LOGGER/QSO_KEYBOARD.jpg) | Tastiera del nominativo | QSO LOGGER → CALLSIGN |
| [QSO_NEW_LOG.png](LOGGER/QSO_NEW_LOG.png) · [QSO_NEW_LOG.jpg](LOGGER/QSO_NEW_LOG.jpg) | Nome del nuovo registro | QSO LOGGER → LOGS → NEW LOG |
| [QSO_LOGS.png](LOGGER/QSO_LOGS.png) · [QSO_LOGS.jpg](LOGGER/QSO_LOGS.jpg) | Elenco e gestione registri | QSO LOGGER → LOGS |
| [QSO_OPEN_LOG.png](LOGGER/QSO_OPEN_LOG.png) · [QSO_OPEN_LOG.jpg](LOGGER/QSO_OPEN_LOG.jpg) | Selezione del file da aprire | QSO LOGGER → LOGS → elenco ADIF → OPEN LOG |
| [QSO_VIEW_LOG.png](LOGGER/QSO_VIEW_LOG.png) · [QSO_VIEW_LOG.jpg](LOGGER/QSO_VIEW_LOG.jpg) | Dettaglio ADIF e navigazione fra record | QSO LOGGER → LOGS → VIEW LOG |

## TRAINER

| File | Descrizione | Accesso |
| --- | --- | --- |
| [TRAINER_RANDOM.png](TRAINER/TRAINER_RANDOM.png) · [TRAINER_RANDOM.jpg](TRAINER/TRAINER_RANDOM.jpg) | Menu principale sulla modalità RANDOM | SD → TRAINER → RANDOM |
| [TRAINER_WORDS.png](TRAINER/TRAINER_WORDS.png) · [TRAINER_WORDS.jpg](TRAINER/TRAINER_WORDS.jpg) | Esercizi con parole | TRAINER → WORDS |
| [TRAINER_CALLSIGN.png](TRAINER/TRAINER_CALLSIGN.png) · [TRAINER_CALLSIGN.jpg](TRAINER/TRAINER_CALLSIGN.jpg) | Esercizi con nominativi | TRAINER → CALLSIGN |
| [TRAINER_QSO.png](TRAINER/TRAINER_QSO.png) · [TRAINER_QSO.jpg](TRAINER/TRAINER_QSO.jpg) | Esercizi con collegamenti | TRAINER → QSO |
| [TRAINER_CONTEST.png](TRAINER/TRAINER_CONTEST.png) · [TRAINER_CONTEST.jpg](TRAINER/TRAINER_CONTEST.jpg) | Esercizi contest | TRAINER → CONTEST |
| [TRAINER_PADDLE.png](TRAINER/TRAINER_PADDLE.png) · [TRAINER_PADDLE.jpg](TRAINER/TRAINER_PADDLE.jpg) | Pratica con paddle | TRAINER → PADDLE |
| [TRAINER_STRAIGHT_KEY.png](TRAINER/TRAINER_STRAIGHT_KEY.png) · [TRAINER_STRAIGHT_KEY.jpg](TRAINER/TRAINER_STRAIGHT_KEY.jpg) | Pratica con tasto verticale | TRAINER → STRAIGHT KEY |
| [TRAINER_SD_TEXT.png](TRAINER/TRAINER_SD_TEXT.png) · [TRAINER_SD_TEXT.jpg](TRAINER/TRAINER_SD_TEXT.jpg) | Scelta del TXT | TRAINER → SD TEXT |
| [TRAINER_KOCH.png](TRAINER/TRAINER_KOCH.png) · [TRAINER_KOCH.jpg](TRAINER/TRAINER_KOCH.jpg) | Progressione Koch | TRAINER → KOCH |
| [TRAINER_KOCH_SET.png](TRAINER/TRAINER_KOCH_SET.png) · [TRAINER_KOCH_SET.jpg](TRAINER/TRAINER_KOCH_SET.jpg) | Selezione personalizzata dei caratteri | TRAINER → KOCH → KOCH SET |
| [TRAINER_LANGUAGE_ITALIAN.png](TRAINER/TRAINER_LANGUAGE_ITALIAN.png) · [TRAINER_LANGUAGE_ITALIAN.jpg](TRAINER/TRAINER_LANGUAGE_ITALIAN.jpg) | Lingua italiana | TRAINER → WORDS → ENGLISH / ITALIAN |
| [TRAINER_COPY.png](TRAINER/TRAINER_COPY.png) · [TRAINER_COPY.jpg](TRAINER/TRAINER_COPY.jpg) | Configurazione COPY | TRAINER → RANDOM → MODE: COPY |
| [TRAINER_COPY_KEYBOARD.png](TRAINER/TRAINER_COPY_KEYBOARD.png) · [TRAINER_COPY_KEYBOARD.jpg](TRAINER/TRAINER_COPY_KEYBOARD.jpg) | Tastiera per la risposta | TRAINER → COPY → START → ascoltare il gruppo |
| [TRAINER_LISTEN.png](TRAINER/TRAINER_LISTEN.png) · [TRAINER_LISTEN.jpg](TRAINER/TRAINER_LISTEN.jpg) | Ascolto in corso | TRAINER → MODE: LISTEN → START |
| [TRAINER_RESULT.png](TRAINER/TRAINER_RESULT.png) · [TRAINER_RESULT.jpg](TRAINER/TRAINER_RESULT.jpg) | Esito e confronto dei caratteri | TRAINER → COPY → digitare la risposta → CHECK |
| [TRAINER_STATISTICS.png](TRAINER/TRAINER_STATISTICS.png) · [TRAINER_STATISTICS.jpg](TRAINER/TRAINER_STATISTICS.jpg) | Statistiche di sessione | TRAINER → COPY → STATS |
| [TRAINER_STRAIGHT_EXERCISE.png](TRAINER/TRAINER_STRAIGHT_EXERCISE.png) · [TRAINER_STRAIGHT_EXERCISE.jpg](TRAINER/TRAINER_STRAIGHT_EXERCISE.jpg) | Valutazione con il tasto verticale | TRAINER → STRAIGHT KEY → START → CHECK |
| [TRAINER_MORE.png](TRAINER/TRAINER_MORE.png) · [TRAINER_MORE.jpg](TRAINER/TRAINER_MORE.jpg) | Velocità effettiva, pausa, durata e tolleranza | TRAINER → STRAIGHT KEY → MORE |

## SETTINGS / NET

| File | Descrizione | Accesso |
| --- | --- | --- |
| [SETTINGS_FARNSWORTH.png](SETTINGS_NET/SETTINGS_FARNSWORTH.png) · [SETTINGS_FARNSWORTH.jpg](SETTINGS_NET/SETTINGS_FARNSWORTH.jpg) | Regolazione WPM effettivi | Settings → FARNSW |
| [SETTINGS_CLOCK_UTC.png](SETTINGS_NET/SETTINGS_CLOCK_UTC.png) · [SETTINGS_CLOCK_UTC.jpg](SETTINGS_NET/SETTINGS_CLOCK_UTC.jpg) | Orologio UTC e comandi NTP | Settings → CLOCK SETTINGS |
| [SETTINGS_CLOCK_LOCAL.png](SETTINGS_NET/SETTINGS_CLOCK_LOCAL.png) · [SETTINGS_CLOCK_LOCAL.jpg](SETTINGS_NET/SETTINGS_CLOCK_LOCAL.jpg) | Visualizzazione LOCAL, fuso e ora legale | Settings → CLOCK SETTINGS → Display: LOCAL |
| [SETTINGS_SET_UTC.png](SETTINGS_NET/SETTINGS_SET_UTC.png) · [SETTINGS_SET_UTC.jpg](SETTINGS_NET/SETTINGS_SET_UTC.jpg) | Tastiera per l'ora manuale | Settings → CLOCK SETTINGS → SET UTC |
| [SETTINGS_BT_WAIT.png](SETTINGS_NET/SETTINGS_BT_WAIT.png) · [SETTINGS_BT_WAIT.jpg](SETTINGS_NET/SETTINGS_BT_WAIT.jpg) | BLE in attesa di connessione | Settings → BT → BT: WAIT |
| [SETTINGS_BT_ON.png](SETTINGS_NET/SETTINGS_BT_ON.png) · [SETTINGS_BT_ON.jpg](SETTINGS_NET/SETTINGS_BT_ON.jpg) | BLE connesso | Settings → BT → collegare il client BLE |
| [NET_WEB_ON.png](SETTINGS_NET/NET_WEB_ON.png) · [NET_WEB_ON.jpg](SETTINGS_NET/NET_WEB_ON.jpg) | WEB attivo | NET → WEB |
| [NET_TCP_LISTEN.png](SETTINGS_NET/NET_TCP_LISTEN.png) · [NET_TCP_LISTEN.jpg](SETTINGS_NET/NET_TCP_LISTEN.jpg) | TCP in ascolto | NET → TCP |
| [NET_PROFILE_2.png](SETTINGS_NET/NET_PROFILE_2.png) · [NET_PROFILE_2.jpg](SETTINGS_NET/NET_PROFILE_2.jpg) | Profilo selezionato distinto da quello connesso | NET → NET 2 |
| [NET_EDITOR_SSID.png](SETTINGS_NET/NET_EDITOR_SSID.png) · [NET_EDITOR_SSID.jpg](SETTINGS_NET/NET_EDITOR_SSID.jpg) | Tastiera per il nome della rete | NET → SSID |
| [NET_EDITOR_PASSWORD.png](SETTINGS_NET/NET_EDITOR_PASSWORD.png) · [NET_EDITOR_PASSWORD.jpg](SETTINGS_NET/NET_EDITOR_PASSWORD.jpg) | Password dimostrativa mascherata | NET → PWD |
| [NET_SCAN_RESULTS.png](SETTINGS_NET/NET_SCAN_RESULTS.png) · [NET_SCAN_RESULTS.jpg](SETTINGS_NET/NET_SCAN_RESULTS.jpg) | Reti trovate e dettagli della rete | NET → SCAN → aprire l'elenco |

## WEB

| File | Descrizione | Accesso |
| --- | --- | --- |
| [WEB_HOME.png](WEB/WEB_HOME.png) | Pagina principale con sessione attiva | Browser → indirizzo IP del CYD → Connect |
| [WEB_CW.png](WEB/WEB_CW.png) | Invio testo e CW MONITOR | WEB → CW transmission |
| [WEB_MACRO.png](WEB/WEB_MACRO.png) | Lettura e modifica macro | WEB → Macro → Read |
| [WEB_SD.png](WEB/WEB_SD.png) | Elenco e gestione TXT | WEB → SD files → Refresh list |
| [WEB_QSO.png](WEB/WEB_QSO.png) | Modulo QSO con registro attivo | WEB → QSO LOGGER |
| [WEB_ADIF.png](WEB/WEB_ADIF.png) | Elenco registri, lettura record e comandi ADIF | WEB → QSO LOGGER → ADIF logs |
