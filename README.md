# BEMO

**My robot vacuum has feelings now.**

Two round eyes show what BEMO is going through: it strains while vacuuming, falls in love while mopping, sees spirals when it gets stuck under the sofa, and cries when the water tank runs dry. Back in its dock it falls asleep. The vendor app (Dreame) keeps working, because the robot state comes in over **Matter**.

```
Dreame X40 ──Matter (Wi-Fi)──▶ Bridge XIAO ──UART──▶ Eyes XIAO ──SPI──▶ 2× GC9A01 (240×240, round)
```

Built for a Dreame X40 Ultra. Any robot vacuum that speaks Matter (RVC device type) should work.

## Hardware

| Part | Qty | Note |
|---|---|---|
| Seeed XIAO ESP32-S3 | 2 | one for the eyes, one as the Matter bridge |
| GC9A01 round display 1.28″ 240×240 | 2 | SPI, shared bus, separate CS |
| 2.4 GHz antenna (U.FL) | 2 | the bridge needs one; the eyes only for over-the-air updates |
| Step-down converter (e.g. MP1584) | 1 | power from the robot battery, see below |

## Wiring

### Eyes XIAO → displays

| Display | XIAO | GPIO |
|---|---|---|
| SCL | D8 | 7 |
| SDA | D10 | 9 |
| DC (labelled "SC" on some modules) | D3 | 4 |
| RST | D4 | 5 |
| CS left eye | D0 | 1 |
| CS right eye | D1 | 2 |
| VCC | 3V3 | |
| GND | GND | |

SCL, SDA, DC, RST, VCC and GND go to **both** displays; CS is separate for each.

### Bridge XIAO → eyes XIAO

| Bridge XIAO | Eyes XIAO | Purpose |
|---|---|---|
| D7 (TX) | D6 (RX, GPIO43) | status line, 115200 baud |
| D6 (TX) | D7 (RX, GPIO44) | optional second path |
| GND | GND | common ground, required |
| 5V | 5V | shared supply |

The bridge transmits on **both** pins and the eyes listen on **both**, so one wire is enough.

> **GPIO43 gotcha:** On the ESP32-S3, D6 is the UART0 TX pin by default and stays configured that way after boot. Without `pinMode(43, INPUT)` before `Serial.begin(…, 43, -1)` **nothing** is received, even though the signal is right there on the pin. `netz.h` takes care of this.

Do **not** connect 3V3 between the boards, and leave the BAT pads alone (they are for a single LiPo cell only). While the 5V pins are linked, **never** plug both XIAOs into USB at the same time.

### Power inside the robot

Battery (14.4 V, 16.8 V when full) → PTC fuse 0.5 A → step-down to 5 V → Schottky diode 1N5819 → 5V of both XIAOs. If the battery voltage exceeds the step-down's input limit, put diodes in series in front of it. **Measure the output before connecting the XIAOs.**

## Eyes XIAO (Arduino)

**Settings:** board *XIAO_ESP32S3*, PSRAM *OPI PSRAM*, partition scheme *Default with spiffs* (leaves room for OTA updates). Library: **LovyanGFX**.

1. Open the folder `RoboterAugen/`.
2. Copy `netz_config.example.h` to **`netz_config.h`** and fill it in (Wi-Fi, OTA password). This file is listed in `.gitignore` and never gets uploaded.
3. Upload over USB-C the first time, after that over Wi-Fi: *Tools → Port →* **bemo-augen**.
4. In the browser: **http://bemo-augen.local** shows a live log and buttons for all keys.

Display rotation is set in `lgfx_config.h` (`ROT_L`, `ROT_R`, values 0–3 in 90° steps).

### Keys (serial monitor or browser)

| Key | Action |
|---|---|
| 1–9, 0 | normal, happy, cute, sad, annoyed, angry, suspicious, amazed, tired, sleep |
| v / h / z / t / e | vacuuming, hearts, dizzy, sad (tank), battery empty |
| b / l | blink / look around on-off |
| w a s x / c | look up, left, right, down / center |
| d / r | demo of all expressions / demo of robot states |
| **n** | **back to live mode** |
| f / p | cycle SPI clock / frame buffer PSRAM vs. internal (debugging) |

### What the eyes show

| Robot | Eyes |
|---|---|
| in the dock / charging | asleep, off after 20 min |
| cleaning, vacuum only ("Quiet") | straining |
| cleaning, mopping and all combined modes | beating hearts |
| mapping | amazed |
| heading home, dock busy | happy |
| paused | suspicious |
| stuck / navigation trouble | spinning spirals |
| bin / water / mop problem | sad, with a little tear |
| battery low | flat lines, sleepy blink |
| any other error | angry |
| no connection | normal, off after 20 min |

## Bridge XIAO (Matter controller)

Source code is in `BemoBruecke/` (ESP-IDF 5.4.1, esp-matter release/v1.4.2, based on the *controller* example). The bridge commissions the robot as a Matter controller, subscribes to *RVC Operational State*, *RVC Run Mode*, *RVC Clean Mode* (and *Power Source* if present) and sends one line per second over UART to the eyes:

```
<state> <battery> <online> <clean> <errorgroup>
docked -1 1 vacuum_mop -
unknown -1 0 - -          (no connection to the robot yet)
```

| Field | Values |
|---|---|
| state | `stopped` `running` `paused` `error` `returning` `charging` `docked` `station` `mapping` `unknown` |
| battery | percent, `-1` = unknown (the X40 does not report its battery over Matter) |
| online | `1` = subscription active, `0` = no connection |
| clean | `vacuum` `mop` `vacuum_mop` `deep` `-` (from the mode tags of the clean mode) |
| errorgroup | `lost` (stuck, dock not found) `tank` (bin, water, mop) `lowbat` `other` `-` |

### Flashing

Ready-made images are in `firmware/`. Flash them from Chrome with https://espressif.github.io/esptool-js/ at 460800 baud:

- **Update, keeping pairing and Wi-Fi:** `bemo-bruecke-app-0x20000.bin` at address **0x20000**
- **Fresh install:** *Erase Flash*, then `bemo-bruecke-full.bin` at address **0x0**

If *Connect* fails: hold BOOT, plug in USB, release.

### Setup (console over USB, 115200 baud, line ending CR or CR+LF)

```
matter esp wifi connect <ssid> <password>    save Wi-Fi (2.4 GHz, same network as the robot)
matter esp bemo pair <code>                  pair using the Matter code from the robot's app
matter esp bemo pair-ip <ip> <code>          pair with a fixed IP if discovery finds nothing
matter esp bemo suche                        list commissionable devices on the network
matter esp bemo stop                         cancel pairing or discovery
matter esp bemo status                       Wi-Fi, subscription and the line sent to the eyes
matter esp bemo unpair                       remove the pairing from the robot
matter esp bemo scan                         Wi-Fi networks in range
matter esp bemo wlan                         saved Wi-Fi and signal strength
```

The pairing survives reboots. The bridge reconnects on its own and re-subscribes after connection drops. The robot's device attestation (DAC) is not verified, which is acceptable for a hobby project on your own network.

### Building it yourself

`BemoBruecke/setup-build.sh` sets up ESP-IDF, esp-matter and all dependencies and builds both images. It also works without access to the ESP Component Registry and Google's CIPD servers: gn is built from source, and the components are fetched straight from GitHub.

## Test sketches (`tools/`)

- **PinTest** replaces a multimeter: it shows whether D6/D7 carry a voltage and how many edges per second arrive. One `unknown -1 0 - -` line produces exactly 102 edges.
- **UartLed** reads the lines on D6 and uses the LED to show whether they arrive intact.

## License

GPL-3.0, see [LICENSE](LICENSE). The facial expressions are based on [Akno](https://github.com/AbdulsalamAbbod/Akno) by Abdulsalam Abbod Shihab (GPL-3.0).
