// ---------------------------------------------------------------------------
//  Fernwartung ueber WLAN (nur wenn WLAN_SSID in netz_config.h gesetzt ist)
//
//   - Flashen per WLAN: Arduino IDE -> Tools -> Port -> Netzwerk-Port "bemo-augen"
//   - Log und Tasten im Browser: http://bemo-augen.local  (oder die IP aus dem Log)
//
//  Alles, was der Sketch mit Serial.print... ausgibt, landet zusaetzlich in einem
//  Ringpuffer fuer die Webseite. Tasten aus dem Browser kommen beim Sketch an,
//  als waeren sie im Seriellen Monitor getippt worden.
//
//  Muss nach den Bibliotheken und VOR netz.h eingebunden werden.
// ---------------------------------------------------------------------------
#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <ESPmDNS.h>
#include <WebServer.h>
#include <ArduinoOTA.h>
#include <type_traits>
#include "netz_config.h"

#ifndef OTA_PASSWORD
#define OTA_PASSWORD ""              // leer = ohne Passwort (in netz_config.h setzen, empfohlen)
#endif
#define REMOTE_HOSTNAME "bemo-augen"

// --- Ringpuffer fuers Log ------------------------------------------------------
static const size_t LOG_SIZE = 8192;
static char         logBuf[LOG_SIZE];
static uint32_t     logTotal = 0;           // Anzahl aller je geschriebenen Zeichen
static portMUX_TYPE logMux = portMUX_INITIALIZER_UNLOCKED;

static void logPut(const uint8_t* p, size_t n) {
  portENTER_CRITICAL(&logMux);
  for (size_t i = 0; i < n; i++) logBuf[(logTotal + i) % LOG_SIZE] = (char)p[i];
  logTotal += n;
  portEXIT_CRITICAL(&logMux);
}

// --- Tasten aus dem Browser ----------------------------------------------------
static char         keyQ[32];
static uint8_t      keyHead = 0, keyTail = 0;
static portMUX_TYPE keyMux = portMUX_INITIALIZER_UNLOCKED;

static void injectKey(char c) {
  portENTER_CRITICAL(&keyMux);
  uint8_t next = (keyHead + 1) % sizeof(keyQ);
  if (next != keyTail) { keyQ[keyHead] = c; keyHead = next; }
  portEXIT_CRITICAL(&keyMux);
}

// --- Serial, das zusaetzlich ins Log schreibt und Browser-Tasten liefert ---------
using RealSerialT = std::remove_reference<decltype(Serial)>::type;
static RealSerialT& RealSerial = Serial;

class TeeSerial : public Print {
public:
  void begin(unsigned long baud) { RealSerial.begin(baud); }
  int available() {
    portENTER_CRITICAL(&keyMux);
    bool k = keyHead != keyTail;
    portEXIT_CRITICAL(&keyMux);
    return k ? 1 : RealSerial.available();
  }
  int read() {
    int c = -1;
    portENTER_CRITICAL(&keyMux);
    if (keyHead != keyTail) { c = (uint8_t)keyQ[keyTail]; keyTail = (keyTail + 1) % sizeof(keyQ); }
    portEXIT_CRITICAL(&keyMux);
    return c >= 0 ? c : RealSerial.read();
  }
  size_t write(uint8_t c) override { RealSerial.write(c); logPut(&c, 1); return 1; }
  size_t write(const uint8_t* b, size_t n) override { RealSerial.write(b, n); logPut(b, n); return n; }
  using Print::write;
};
static TeeSerial Tee;
#undef Serial
#define Serial Tee

// --- Update-Zustand (die Augen zeigen dabei einen Fortschrittsring) -------------
static volatile bool otaActive = false;
static volatile int  otaPercent = 0;

// --- Webseite --------------------------------------------------------------------
static WebServer web(80);

static const char PAGE[] PROGMEM = R"HTML(<!doctype html>
<html lang="de"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>BEMO-Augen</title>
<style>
:root{--bg:#f4f6f7;--fg:#1b2226;--muted:#5c6870;--card:#fff;--line:#d5dce0;--acc:#1f6fd1}
@media (prefers-color-scheme:dark){:root{--bg:#121719;--fg:#e4eaed;--muted:#94a2aa;--card:#1a2124;--line:#2e383d;--acc:#5ea3ff}}
body{margin:0;background:var(--bg);color:var(--fg);font:15px/1.5 system-ui,sans-serif}
.wrap{max-width:900px;margin:0 auto;padding:16px;display:grid;gap:14px}
h1{font-size:22px;margin:0}
#st{color:var(--muted);font-size:13px}
.keys{display:flex;flex-wrap:wrap;gap:6px}
button{font:inherit;padding:8px 12px;border-radius:8px;border:1px solid var(--line);background:var(--card);color:var(--fg);cursor:pointer}
button:active{background:var(--acc);color:#fff}
h2{font-size:13px;text-transform:uppercase;letter-spacing:.06em;color:var(--muted);margin:6px 0 0}
pre{background:var(--card);border:1px solid var(--line);border-radius:10px;padding:12px;height:55vh;overflow:auto;
font:12px/1.45 ui-monospace,Menlo,monospace;white-space:pre-wrap;margin:0}
</style></head><body><div class="wrap">
<h1>BEMO-Augen</h1><div id="st">verbinde ...</div>
<h2>Ausdruck</h2><div class="keys" id="k1"></div>
<h2>Animationen und Betrieb</h2><div class="keys" id="k2"></div>
<h2>Log</h2><pre id="log"></pre>
</div><script>
const K1=[["1","normal"],["2","Freude"],["3","süß"],["4","traurig"],["5","genervt"],["6","wütend"],["7","misstrauisch"],["8","staunen"],["9","müde"],["0","schlafen"]];
const K2=[["v","saugen"],["h","Herzen"],["z","verwirrt"],["t","traurig (Tank)"],["e","Akku leer"],["b","blinzeln"],["l","umherschauen an/aus"],
["d","Demo Ausdrücke"],["r","Demo Roboter"],["n","Live (Roboter)"],["f","SPI-Takt"],["p","Speicher PSRAM/intern"]];
function mk(id,list){const el=document.getElementById(id);for(const[k,t]of list){const b=document.createElement("button");
b.textContent=t+" ("+k+")";b.onclick=()=>fetch("/key?k="+encodeURIComponent(k));el.appendChild(b);}}
mk("k1",K1);mk("k2",K2);
let from=0;const log=document.getElementById("log");
async function poll(){try{const r=await fetch("/log?from="+from);from=+r.headers.get("X-Next");const t=await r.text();
if(t){const end=log.scrollTop+log.clientHeight>=log.scrollHeight-20;log.textContent+=t;
if(log.textContent.length>60000)log.textContent=log.textContent.slice(-40000);if(end)log.scrollTop=log.scrollHeight;}
const s=await (await fetch("/status")).json();document.getElementById("st").textContent=
s.version+" · IP "+s.ip+" · WLAN "+s.rssi+" dBm · läuft seit "+s.uptime+" s · frei "+Math.round(s.heap/1024)+" KB";
}catch(e){document.getElementById("st").textContent="keine Verbindung ...";}setTimeout(poll,1000);}
poll();
</script></body></html>)HTML";

static const char* remoteVersion = "";   // vom Sketch gesetzt

static void webLog() {
  uint32_t from = web.hasArg("from") ? strtoul(web.arg("from").c_str(), nullptr, 10) : 0;
  static char out[LOG_SIZE + 1];
  size_t n = 0;
  uint32_t total;
  portENTER_CRITICAL(&logMux);
  total = logTotal;
  uint32_t oldest = total > LOG_SIZE ? total - LOG_SIZE : 0;
  if (from < oldest || from > total) from = oldest;
  for (uint32_t i = from; i < total; i++) out[n++] = logBuf[i % LOG_SIZE];
  portEXIT_CRITICAL(&logMux);
  out[n] = 0;
  web.sendHeader("X-Next", String(total));
  web.sendHeader("Cache-Control", "no-store");
  web.send(200, "text/plain; charset=utf-8", out);
}

static void webStatus() {
  char json[200];
  snprintf(json, sizeof(json), "{\"version\":\"%s\",\"ip\":\"%s\",\"rssi\":%d,\"uptime\":%lu,\"heap\":%u}",
           remoteVersion, WiFi.localIP().toString().c_str(), WiFi.RSSI(), (unsigned long)(millis() / 1000),
           (unsigned)ESP.getFreeHeap());
  web.sendHeader("Cache-Control", "no-store");
  web.send(200, "application/json", json);
}

static void webKey() {
  String k = web.arg("k");
  if (k.length() == 1) { injectKey(k[0]); web.send(200, "text/plain", "ok"); }
  else web.send(400, "text/plain", "?k=<taste>");
}

// Einmal aufrufen, sobald das WLAN steht (aus dem Netz-Task)
static void startRemote() {
  ArduinoOTA.setHostname(REMOTE_HOSTNAME);
  if (strlen(OTA_PASSWORD) > 0) ArduinoOTA.setPassword(OTA_PASSWORD);
  ArduinoOTA.onStart([]() { otaActive = true; otaPercent = 0; Serial.println("[ota] Update startet ..."); });
  ArduinoOTA.onProgress([](unsigned int done, unsigned int total) { otaPercent = total ? done * 100 / total : 0; });
  ArduinoOTA.onEnd([]() { otaPercent = 100; Serial.println("[ota] fertig, starte neu"); });
  ArduinoOTA.onError([](ota_error_t e) { otaActive = false; Serial.printf("[ota] Fehler %u\n", (unsigned)e); });
  ArduinoOTA.begin();                        // startet auch mDNS unter bemo-augen.local

  web.on("/", []() { web.send_P(200, "text/html; charset=utf-8", PAGE); });
  web.on("/log", webLog);
  web.on("/status", webStatus);
  web.on("/key", webKey);
  web.begin();
  MDNS.addService("http", "tcp", 80);
  Serial.printf("[netz] Fernwartung: http://%s.local oder http://%s, Flashen per WLAN: Port \"%s\"%s\n",
                REMOTE_HOSTNAME, WiFi.localIP().toString().c_str(), REMOTE_HOSTNAME,
                strlen(OTA_PASSWORD) ? " (mit Passwort)" : " (ohne Passwort)");
}

// Regelmaessig aufrufen (aus dem Netz-Task)
static void handleRemote() {
  ArduinoOTA.handle();
  web.handleClient();
}
