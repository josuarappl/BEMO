// ---------------------------------------------------------------------------
//  Verbindung zur BEMO-Bruecke, zwei Wege (beide fuellen denselben Status):
//   1. UART-Kabel von der Bruecken-XIAO im Roboter: RX an D6 (GPIO43), 115200 Baud.
//      (D7/GPIO44 wird zusaetzlich gelesen, falls das Kabel dort angeloetet ist.)
//      Die Bruecke schickt jede Sekunde eine Zeile. Immer aktiv, braucht nichts einzustellen.
//   2. WLAN zu einer Node.js-Bruecke (Mac/Pi): nur wenn WLAN_SSID in netz_config.h gesetzt ist.
//      Laeuft als eigener Task auf Kern 0, damit die Augen auf Kern 1 nie stocken.
//  Antwort der Bruecke auf GET /esp:  "<zustand> <akku> <online> <reinigung> <fehler>"
//  z. B. "running -1 1 vacuum_mop -"   (aeltere Bruecken liefern nur die ersten drei Werte)
// ---------------------------------------------------------------------------
#pragma once
#include <WiFi.h>
#include <HTTPClient.h>
#include <ESPmDNS.h>
#include "netz_config.h"
#include "fernwartung.h"   // WLAN-Flashen, Log und Tasten im Browser

struct BridgeStatus {
  char     state[24];   // docked, charging, running, mapping, returning, paused, error, station, stopped ...
  int      battery;     // Prozent, -1 = unbekannt
  bool     online;      // Bruecke ist mit dem Roboter verbunden
  uint32_t stamp;       // millis() der letzten erfolgreichen Abfrage, 0 = noch nie
  char     clean[16];   // Reinigungsart: vacuum, mop, vacuum_mop, deep, "-" = unbekannt
  char     errGroup[16];// Fehlergruppe: lost, tank, lowbat, other, "-" = kein Fehler
};

static portMUX_TYPE  netMux = portMUX_INITIALIZER_UNLOCKED;
static BridgeStatus  netStatus = { "", -1, false, 0, "-", "-" };

bool networkConfigured() { return strlen(WLAN_SSID) > 0; }

// Eine Zeile der Bruecke auswerten (vom Kabel oder aus dem WLAN). false = keine gueltige Zeile.
static bool parseBridgeLine(const char* line) {
  char state[24] = "", clean[16] = "-", err[16] = "-";
  int battery = -1, online = 0;
  if (sscanf(line, "%23s %d %d %15s %15s", state, &battery, &online, clean, err) < 3) return false;
  for (const char* p = state; *p; p++)                  // nur Kleinbuchstaben und _ (Startmuell ausfiltern)
    if (!((*p >= 'a' && *p <= 'z') || *p == '_')) return false;
  portENTER_CRITICAL(&netMux);
  strncpy(netStatus.state, state, sizeof(netStatus.state));
  strncpy(netStatus.clean, clean, sizeof(netStatus.clean));
  strncpy(netStatus.errGroup, err, sizeof(netStatus.errGroup));
  netStatus.battery = battery;
  netStatus.online  = online == 1;
  netStatus.stamp   = millis();
  portEXIT_CRITICAL(&netMux);
  return true;
}

// --- Weg 1: UART-Kabel -------------------------------------------------------
static volatile uint32_t uartStamp = 0;      // letzte gueltige Zeile vom Kabel
static uint32_t uartBytes = 0;               // empfangene Zeichen insgesamt (Fehlersuche)
#define BRIDGE_UART_RX 44          // XIAO D7 (RX): zweiter Eingang, falls das Kabel dort ankommt
#define BRIDGE_UART_BAUD 115200

#define BRIDGE_UART_RX2 43         // XIAO D6 (RX)  <-  Bruecken-XIAO D7 (TX), hier kommen die Daten an

void startUartLink() {
  // GPIO43 ist ab Werk der Sendepin von UART0 und bleibt nach dem Start so eingestellt.
  // Ohne pinMode sieht der Empfaenger nichts (getestet 24.11. mit UartLed C).
  pinMode(BRIDGE_UART_RX2, INPUT);
  pinMode(BRIDGE_UART_RX, INPUT);
  // Genau wie im erfolgreichen Test: Serial1 empfaengt auf D6 (GPIO43)
  Serial1.begin(BRIDGE_UART_BAUD, SERIAL_8N1, BRIDGE_UART_RX2, -1);  // D6
  Serial2.begin(BRIDGE_UART_BAUD, SERIAL_8N1, BRIDGE_UART_RX, -1);   // D7
}

// Im loop() aufrufen: liest alle angekommenen Zeichen, wertet ganze Zeilen aus
static uint32_t uartBytes2 = 0;               // empfangene Zeichen auf D6 (Fehlersuche)

// Eine Leitung lesen und ganze Zeilen auswerten
static void pollOne(HardwareSerial& port, char* buf, int& n, uint32_t& count, const char* pinName) {
  static bool announced = false;
  while (port.available()) {
    char c = port.read();
    count++;
    if (c == '\n' || c == '\r') {
      buf[n] = 0;
      if (n > 0 && parseBridgeLine(buf)) {
        uartStamp = millis();
        if (!announced) {
          announced = true;
          Serial.printf("[kabel] Bruecke per UART verbunden (auf %s): %s\n", pinName, buf);
        }
      }
      n = 0;
    } else if (c >= 32 && c < 127 && n < 79) {
      buf[n++] = c;
    } else {
      n = 0;                       // Muell oder zu lang: Zeile verwerfen
    }
  }
}

// Im loop() aufrufen: liest beide moeglichen Pins
void pollUartLink() {
  static char buf1[80], buf2[80];
  static int  n1 = 0, n2 = 0;
  pollOne(Serial2, buf1, n1, uartBytes, "D7");   // Serial2 = D7 (GPIO44)
  pollOne(Serial1, buf2, n2, uartBytes2, "D6");  // Serial1 = D6 (GPIO43)
}

// --- Weg 2: WLAN -------------------------------------------------------------

// Kopie des letzten Ergebnisses holen (thread-sicher)
BridgeStatus readBridge() {
  BridgeStatus s;
  portENTER_CRITICAL(&netMux);
  s = netStatus;
  portEXIT_CRITICAL(&netMux);
  return s;
}

static bool resolveBridge(IPAddress& ip) {
  const char* host = BRIDGE_HOST;
  if (ip.fromString(host)) return true;
  size_t n = strlen(host);
  if (n > 6 && strcasecmp(host + n - 6, ".local") == 0) {
    char name[64];
    snprintf(name, sizeof(name), "%.*s", (int)(n - 6), host);
    ip = MDNS.queryHost(name, 2000);
    return ip != IPAddress(0, 0, 0, 0);
  }
  return WiFi.hostByName(host, ip) == 1;
}

static bool httpBridgeWanted() {
  if (strlen(BRIDGE_HOST) == 0) return false;            // keine WLAN-Bruecke eingetragen
  return uartStamp == 0 || millis() - uartStamp > 5000;  // Kabel hat Vorrang, solange es Daten liefert
}

static void netTask(void*) {
  WiFi.mode(WIFI_STA);
  WiFi.setHostname(REMOTE_HOSTNAME);
  WiFi.setSleep(false);                       // schnellere Antworten fuer Webseite und Update
  WiFi.begin(WLAN_SSID, WLAN_PASS);

  IPAddress ip;
  bool haveIp = false, wasConnected = false, remoteStarted = false;
  int failures = 0;
  uint32_t nextPoll = 0;

  for (;;) {
    if (WiFi.status() != WL_CONNECTED) {
      if (wasConnected) { Serial.println("[netz] WLAN getrennt, verbinde neu ..."); wasConnected = false; }
      vTaskDelay(pdMS_TO_TICKS(500));
      continue;
    }
    if (!wasConnected) {
      wasConnected = true;
      Serial.printf("[netz] WLAN verbunden, IP %s\n", WiFi.localIP().toString().c_str());
    }
    if (!remoteStarted) { startRemote(); remoteStarted = true; }
    handleRemote();

    if (!otaActive && httpBridgeWanted() && millis() >= nextPoll) {
      nextPoll = millis() + BRIDGE_POLL_MS;
      if (!haveIp) {
        haveIp = resolveBridge(ip);
        if (!haveIp) {
          Serial.printf("[netz] Bruecke %s nicht gefunden, versuche erneut ...\n", BRIDGE_HOST);
          nextPoll = millis() + 3000;
          continue;
        }
        Serial.printf("[netz] Bruecke unter %s\n", ip.toString().c_str());
      }
      bool ok = false;
      HTTPClient http;
      http.setConnectTimeout(1500);
      http.setTimeout(1500);
      String url = String("http://") + ip.toString() + ":" + BRIDGE_PORT + "/esp";
      if (http.begin(url)) {
        if (http.GET() == 200) ok = parseBridgeLine(http.getString().c_str());
        http.end();
      }
      if (ok) {
        failures = 0;
      } else if (++failures >= 3) {
        haveIp = false;           // Bruecke neu gestartet oder neue IP: Adresse neu aufloesen
        failures = 0;
      }
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

void startNetwork() {
  startUartLink();
  if (!networkConfigured()) {
    Serial.println("[netz] kein WLAN eingetragen: Bruecke nur per Kabel, keine Fernwartung");
    return;
  }
  xTaskCreatePinnedToCore(netTask, "netz", 12288, nullptr, 1, nullptr, 0);
}