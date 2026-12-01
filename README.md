# BEMO-Augen

Zwei runde Augen für einen Saugroboter (Dreame X40 Ultra). Die Augen zeigen, was der Roboter gerade tut: Sie schlafen in der Station, strengen sich beim Saugen an, zeigen Herzen beim Wischen und drehende Spiralen, wenn er feststeckt. Die Dreame-App bleibt dabei voll nutzbar, denn der Zustand kommt über **Matter**.

*Two round TFT eyes for a robot vacuum. A second ESP32-S3 reads the robot state via Matter and sends it over UART to the eyes. Documentation is in German.*

```
Dreame X40 ──Matter (WLAN)──▶ Brücken-XIAO ──UART──▶ Augen-XIAO ──SPI──▶ 2× GC9A01 (240×240, rund)
```

## Hardware

| Teil | Anzahl | Hinweis |
|---|---|---|
| Seeed XIAO ESP32-S3 | 2 | einer für die Augen, einer als Matter-Brücke |
| GC9A01 Rund-Display 1,28″ 240×240 | 2 | SPI, gemeinsamer Bus, getrennte CS |
| 2,4-GHz-Antenne (U.FL) | 2 | die Brücke braucht sie, die Augen nur für WLAN-Flashen |
| Step-down (z. B. MP1584) | 1 | Versorgung aus dem Roboterakku, siehe unten |

## Verkabelung

### Augen-XIAO → Displays

| Display | XIAO | GPIO |
|---|---|---|
| SCL | D8 | 7 |
| SDA | D10 | 9 |
| DC (auf manchen Modulen „SC“) | D3 | 4 |
| RST | D4 | 5 |
| CS linkes Auge | D0 | 1 |
| CS rechtes Auge | D1 | 2 |
| VCC | 3V3 | |
| GND | GND | |

SCL, SDA, DC, RST, VCC und GND gehen an **beide** Displays, CS getrennt.

### Brücken-XIAO → Augen-XIAO

| Brücken-XIAO | Augen-XIAO | wofür |
|---|---|---|
| D7 (TX) | D6 (RX, GPIO43) | Zustandszeile, 115200 Baud |
| D6 (TX) | D7 (RX, GPIO44) | optional, zweiter Weg |
| GND | GND | gemeinsame Masse, Pflicht |
| 5V | 5V | gemeinsame Versorgung |

Die Brücke sendet auf **beiden** Pins, die Augen hören auf **beiden** – ein Draht reicht.

> **Stolperfalle GPIO43:** D6 ist beim ESP32-S3 ab Werk der Sendepin von UART0 und bleibt nach dem Start so eingestellt. Ohne `pinMode(43, INPUT)` vor `Serial.begin(…, 43, -1)` kommt dort **nichts** an, obwohl das Signal am Pin anliegt. `netz.h` erledigt das.

**Nicht** 3V3 zwischen den Boards verbinden, und die BAT-Pads frei lassen (nur für eine einzelne LiPo-Zelle). Solange 5V verbunden ist, **nie beide** XIAOs gleichzeitig an USB stecken.

### Strom im Roboter

Akku (14,4 V, voll 16,8 V) → PTC 0,5 A → Step-down auf 5 V → Schottky-Diode 1N5819 → 5V beider XIAOs. Liegt die Eingangsspannung über der Grenze des Step-downs, Dioden in Reihe davor setzen. **Den Ausgang messen, bevor die XIAOs dranhängen.**

## Augen-XIAO (Arduino)

**Einstellungen:** Board *XIAO_ESP32S3*, PSRAM *OPI PSRAM*, Partition *Default with spiffs* (Platz für WLAN-Updates). Bibliothek: **LovyanGFX**.

1. Ordner `RoboterAugen/` öffnen.
2. `netz_config.example.h` nach **`netz_config.h`** kopieren und ausfüllen (WLAN, OTA-Passwort). Diese Datei steht in `.gitignore` und wird nie hochgeladen.
3. Das erste Mal per USB-C hochladen, danach per WLAN: *Werkzeuge → Port →* **bemo-augen**.
4. Im Browser: **http://bemo-augen.local** – Log in Echtzeit und alle Tasten.

Die Drehung der Displays steht in `lgfx_config.h` (`ROT_L`, `ROT_R`, Werte 0–3 in 90°-Schritten).

### Tasten (Serieller Monitor oder Browser)

| Taste | Wirkung |
|---|---|
| 1–9, 0 | normal, Freude, süß, traurig, genervt, wütend, misstrauisch, staunen, müde, schlafen |
| v / h / z / t / e | saugen, Herzen, verwirrt, traurig (Tank), Akku leer |
| b / l | blinzeln / umherschauen an-aus |
| w a s x / c | Blick hoch, links, rechts, runter / Mitte |
| d / r | Demo Ausdrücke / Demo Roboterzustände |
| **n** | **zurück zum Live-Betrieb** |
| f / p | SPI-Takt durchschalten / Bildspeicher PSRAM-intern (Fehlersuche) |

### Was die Augen zeigen

| Roboter | Augen |
|---|---|
| in der Station / lädt | schlafen, nach 20 min aus |
| reinigt, nur Saugen („Quiet“) | strengt sich an |
| reinigt, Wischen und alle kombinierten Modi | pulsierende Herzen |
| kartiert | staunen |
| fährt zur Station, Station arbeitet | Freude |
| pausiert | misstrauisch |
| steckt fest / Navigation | drehende Spiralen |
| Behälter / Wasser / Mopp | traurig mit Tränchen |
| Akku niedrig | flache Striche, müdes Blinzeln |
| sonstiger Fehler | wütend |
| keine Verbindung | normal, nach 20 min aus |

## Brücken-XIAO (Matter-Controller)

Quellcode in `BemoBruecke/` (ESP-IDF 5.4.1, esp-matter release/v1.4.2, Grundlage ist das Beispiel *controller*). Die Brücke koppelt sich als Matter-Controller mit dem Roboter, abonniert *RVC Operational State*, *RVC Run Mode*, *RVC Clean Mode* (und *Power Source*, falls vorhanden) und schickt jede Sekunde eine Zeile über UART an die Augen:

```
<zustand> <akku> <online> <reinigung> <fehlergruppe>
docked -1 1 vacuum_mop -
unknown -1 0 - -          (noch keine Verbindung zum Roboter)
```

| Feld | Werte |
|---|---|
| zustand | `stopped` `running` `paused` `error` `returning` `charging` `docked` `station` `mapping` `unknown` |
| akku | Prozent, `-1` = unbekannt (der X40 meldet keinen Akkustand über Matter) |
| online | `1` = Abo steht, `0` = keine Verbindung |
| reinigung | `vacuum` `mop` `vacuum_mop` `deep` `-` (aus den Mode-Tags des Reinigungsmodus) |
| fehlergruppe | `lost` (steckt fest, Dock nicht gefunden) `tank` (Behälter, Wasser, Mopp) `lowbat` `other` `-` |

### Flashen

Fertige Images liegen in `firmware/`. Im Browser (Chrome) mit https://espressif.github.io/esptool-js/, Baudrate 460800:

- **Update, Kopplung und WLAN bleiben erhalten:** `bemo-bruecke-app-0x20000.bin` an Adresse **0x20000**
- **Neuinstallation:** *Erase Flash*, dann `bemo-bruecke-full.bin` an Adresse **0x0**

Klappt *Connect* nicht: BOOT gedrückt halten, USB einstecken, loslassen.

### Einrichten (Konsole über USB, 115200 Baud, Zeilenende CR oder CR+LF)

```
matter esp wifi connect <ssid> <passwort>    WLAN speichern (2,4 GHz, dasselbe Netz wie der Roboter)
matter esp bemo pair <code>                  koppeln mit dem Matter-Code aus der Roboter-App
matter esp bemo pair-ip <ip> <code>          koppeln mit fester IP, falls die Suche nichts findet
matter esp bemo suche                        koppelbare Geräte im Netz anzeigen
matter esp bemo stop                         laufendes Koppeln oder Suche abbrechen
matter esp bemo status                       WLAN, Abo und die Zeile an die Augen
matter esp bemo unpair                       Kopplung beim Roboter entfernen
matter esp bemo scan                         WLANs in Reichweite
matter esp bemo wlan                         gespeichertes WLAN und Signalstärke
```

Die Kopplung mit dem Roboter bleibt über Neustarts erhalten; die Brücke verbindet sich danach von selbst und baut das Abo nach Verbindungsabbrüchen neu auf. Die Geräte-Bescheinigung (DAC) des Roboters wird nicht geprüft – für ein Bastelprojekt im eigenen Netz vertretbar.

### Selbst bauen

`BemoBruecke/setup-build.sh` richtet ESP-IDF, esp-matter und alle Abhängigkeiten ein und baut beide Images. Das Skript funktioniert auch ohne Zugriff auf den ESP Component Registry und die CIPD-Server (gn wird aus dem Quellcode gebaut, die Komponenten werden direkt von GitHub geholt).

## Testsketche (`tools/`)

- **PinTest** – ersetzt ein Multimeter: Zeigt, ob an D6/D7 eine Spannung anliegt und wie viele Flanken pro Sekunde ankommen. Eine Zeile `unknown -1 0 - -` ergibt genau 102 Flanken.
- **UartLed** – liest die Zeilen auf D6 und zeigt mit der LED, ob sie sauber ankommen.

## Lizenz

GPL-3.0, siehe [LICENSE](LICENSE). Die Gesichtsausdrücke basieren auf [Akno](https://github.com/AbdulsalamAbbod/Akno) von Abdulsalam Abbod Shihab (GPL-3.0).
