// ===========================================================================
//  Roboter-Augen
//  XIAO ESP32S3 + 2x GC9A01 (240x240 rund)
//  Zustand des Saugroboters kommt von der BEMO-Bruecke (Matter):
//  per Kabel von der Bruecken-XIAO (UART, RX an D6) oder per WLAN (netz_config.h).
//
//  Gesichtsausdruecke nach "Akno" von Abdulsalam Abbod Shihab (GPL-3.0),
//  github.com/AbdulsalamAbbod/Akno – dort auf einem 128x64-Monochrom-Display
//  mit beiden Augen. Hier: ein Auge pro Display, weiss (ohne Glow), weiche Uebergaenge
//  zwischen allen Ausdruecken, automatisches Blinzeln und Umherschauen.
//  Dieser Sketch steht daher ebenfalls unter GPL-3.0.
//
//  Bedienung ueber den Seriellen Monitor (115200 Baud):
//    1 normal     2 freude    3 suess     4 traurig    5 genervt
//    6 wuetend    7 misstrauisch          8 staunen    9 muede
//    0 schlafen   l umherschauen an/aus   b blinzeln
//    v saugen     h herzen (wischen)      z verwirrt   t traurig (Tank)   e Akku leer
//    f SPI-Takt durchschalten (10/20/27/40 MHz)   p Bild-Speicher PSRAM/intern
//    w/a/s/x Blick hoch/links/rechts/runter   c Blick Mitte
//    r Roboter-Zustaende durchspielen (docked, cleaning, ...)
//    d Demo: alle Ausdruecke im Wechsel
//    n Live: Zustand vom Roboter (Standard)
//  Mit WLAN: Log und Tasten unter http://bemo-augen.local, Flashen per WLAN
//  ueber den Netzwerk-Port "bemo-augen" (siehe fernwartung.h)
// ===========================================================================
#include "lgfx_config.h"
#include "netz.h"          // Bruecke (Kabel/WLAN) und Fernwartung (fernwartung.h)

LGFX_Eyes   lcd;
LGFX_Sprite canvas(&lcd);

static const int   SIZE = 240;
static const float CX   = SIZE / 2.0f;
static const float CY   = SIZE / 2.0f;

// ---------------------------------------------------------------------------
//  Augenform
//  Akno-Masse (128x64) x3 = 240er Display. Normal: 50x35, Radius 9 -> 150x105
// ---------------------------------------------------------------------------
struct EyeShape {
  float w, h;       // Breite, Hoehe
  float r;          // Eckenradius
  float lidTop;     // 0..1   oberes Lid (Anteil der Augenhoehe)
  float lidTilt;    // -1..1  + innen tiefer (boese), - aussen tiefer (traurig)
  float lidBottom;  // 0..1   Laechel-Bogen von unten (Freude)
  float dy;         // senkrechter Versatz
};

struct Mood {
  const char* name;
  EyeShape    left, right;
  bool        lookAround;   // schaut von selbst umher
  bool        blinks;       // blinzelt von selbst
  bool        breathe;      // langsames Pulsieren (Schlafen)
  uint8_t     anim;         // eigene Animation statt Augenform (ANIM_...)
};

enum { ANIM_NONE, ANIM_EFFORT, ANIM_HEARTS, ANIM_DIZZY, ANIM_SADTANK, ANIM_EMPTY };

#define EYE(w, h, r, top, tilt, bot, dy) { w, h, r, top, tilt, bot, dy }

enum MoodId {
  M_NORMAL, M_HAPPY, M_CUTE, M_SAD, M_UPSET, M_ANGRY,
  M_SUSPICIOUS, M_WONDER, M_TIRED, M_SLEEP,
  M_EFFORT, M_HEARTS, M_DIZZY, M_SADTANK, M_EMPTY, M_COUNT
};

static const Mood MOODS[M_COUNT] = {
  // name        links                                 rechts                                umher  blinz  atmen
  {"normal",     EYE(150,105,27, 0.00, 0.0, 0.00, 0), EYE(150,105,27, 0.00, 0.0, 0.00, 0), true,  true,  false, ANIM_NONE},
  {"freude",     EYE(150,105,33, 0.00, 0.0, 0.62, 0), EYE(150,105,33, 0.00, 0.0, 0.62, 0), false, true,  false, ANIM_NONE},
  {"suess",      EYE(140,105,36, 0.00, 0.0, 0.50, 4), EYE(140,105,36, 0.00, 0.0, 0.50, 4), false, true,  false, ANIM_NONE},
  {"traurig",    EYE(150, 87,27, 0.22,-0.7, 0.00,10), EYE(150, 87,27, 0.22,-0.7, 0.00,10), false, true,  false, ANIM_NONE},
  {"genervt",    EYE(150,105,27, 0.45, 0.0, 0.00, 0), EYE(150,105,27, 0.45, 0.0, 0.00, 0), true,  true,  false, ANIM_NONE},
  {"wuetend",    EYE(150, 87,27, 0.28, 0.8, 0.00,10), EYE(150, 87,27, 0.28, 0.8, 0.00,10), false, false, false, ANIM_NONE},
  {"misstrauisch",EYE(150,60,24, 0.08, 0.5, 0.00, 0), EYE(150, 60,24, 0.08, 0.5, 0.00, 0), true,  false, false, ANIM_NONE},
  {"staunen",    EYE(150,105,27, 0.30, 0.0, 0.00, 8), EYE(160,120,30, 0.00, 0.0, 0.00,-6), false, true,  false, ANIM_NONE},
  {"muede",      EYE(150, 95,27, 0.50,-0.2, 0.00, 6), EYE(150, 95,27, 0.50,-0.2, 0.00, 6), false, true,  false, ANIM_NONE},
  {"schlafen",   EYE(150, 54,18, 0.85, 0.0, 0.00,20), EYE(150, 54,18, 0.85, 0.0, 0.00,20), false, false, true,  ANIM_NONE},
  // eigene Animationen (Augenform = Grundform fuer die Uebergaenge)
  {"saugen",     EYE(150,105,27, 0.00, 0.0, 0.00, 0), EYE(150,105,27, 0.00, 0.0, 0.00, 0), false, false, false, ANIM_EFFORT},
  {"herzen",     EYE(150,105,27, 0.00, 0.0, 0.00, 0), EYE(150,105,27, 0.00, 0.0, 0.00, 0), false, false, false, ANIM_HEARTS},
  {"verwirrt",   EYE(150,105,27, 0.00, 0.0, 0.00, 0), EYE(150,105,27, 0.00, 0.0, 0.00, 0), false, false, false, ANIM_DIZZY},
  {"traurig-tank",EYE(150,105,27,0.00, 0.0, 0.00, 0), EYE(150,105,27, 0.00, 0.0, 0.00, 0), false, false, false, ANIM_SADTANK},
  {"akku leer",  EYE(150, 54,18, 0.85, 0.0, 0.00,20), EYE(150, 54,18, 0.85, 0.0, 0.00,20), false, false, false, ANIM_EMPTY},
};

// ---------------------------------------------------------------------------
//  Roboter-Zustaende (kommen von der BEMO-Bruecke, siehe robotFromBridge)
// ---------------------------------------------------------------------------
enum RobotState { R_DOCKED, R_IDLE, R_CLEANING, R_VACUUM, R_MOP, R_MAPPING, R_RETURNING,
                  R_PAUSED, R_ERROR, R_LOST, R_TANK, R_LOWBAT, R_STATION, R_OFFLINE, R_COUNT };
static const char* ROBOT_NAMES[R_COUNT] = {
  "docked", "idle", "cleaning", "vacuum", "mop", "mapping", "returning", "paused", "error",
  "lost", "tank", "low battery", "station", "offline" };

MoodId moodForRobot(RobotState s) {
  switch (s) {
    case R_DOCKED:    return M_SLEEP;
    case R_IDLE:      return M_NORMAL;
    case R_CLEANING:  return M_NORMAL;     // Reinigungsart unbekannt: umherschauen
    case R_VACUUM:    return M_EFFORT;     // nur Saugen (Quiet): strengt sich an
    case R_MOP:       return M_HEARTS;     // Wischen und alle kombinierten Modi: Herzen
    case R_LOST:      return M_DIZZY;      // steckt fest / findet den Weg nicht
    case R_TANK:      return M_SADTANK;    // Behaelter, Wasser, Mopp
    case R_MAPPING:   return M_WONDER;
    case R_RETURNING: return M_HAPPY;      // faehrt heim zur Station: freut sich
    case R_PAUSED:    return M_SUSPICIOUS;
    case R_ERROR:     return M_ANGRY;
    case R_LOWBAT:    return M_EMPTY;
    case R_STATION:   return M_HAPPY;      // Station waescht Mopp / saugt Behaelter ab
    case R_OFFLINE:   return M_NORMAL;     // keine Daten: einfach wach bleiben
    default:          return M_NORMAL;
  }
}

// Antwort der Bruecke -> Roboter-Zustand
RobotState robotFromBridge(const BridgeStatus& b) {
  const char* s = b.state;
  bool atHome = !strcmp(s, "docked") || !strcmp(s, "charging") || !strcmp(s, "station");
  if (!strcmp(s, "error")) {
    if (!strcmp(b.errGroup, "lost"))   return R_LOST;
    if (!strcmp(b.errGroup, "tank"))   return R_TANK;
    if (!strcmp(b.errGroup, "lowbat")) return R_LOWBAT;
    return R_ERROR;
  }
  if (b.battery >= 0 && b.battery < LOW_BATTERY && !atHome) return R_LOWBAT;
  if (!strcmp(s, "docked") || !strcmp(s, "charging")) return R_DOCKED;
  if (!strcmp(s, "station"))                       return R_STATION;
  if (!strcmp(s, "running")) {
    if (!strcmp(b.clean, "vacuum")) return R_VACUUM;
    if (!strcmp(b.clean, "mop") || !strcmp(b.clean, "vacuum_mop") || !strcmp(b.clean, "deep")) return R_MOP;
    return R_CLEANING;
  }
  if (!strcmp(s, "mapping"))                       return R_MAPPING;
  if (!strcmp(s, "returning"))                     return R_RETURNING;
  if (!strcmp(s, "paused"))                        return R_PAUSED;
  return R_IDLE;                                   // stopped oder unbekannt
}

// ---------------------------------------------------------------------------
//  Laufzeit-Zustand
// ---------------------------------------------------------------------------
EyeShape curL, curR;          // aktuelle (interpolierte) Form
MoodId   mood = M_NORMAL;

float gazeX = 0, gazeY = 0, gazeTX = 0, gazeTY = 0;
bool  manualGaze = false;
bool  lookAroundEnabled = true;
uint32_t nextSaccade = 0;

float    blinkAmt = 0;        // 0 offen .. 1 zu
uint32_t blinkStart = 0, nextBlink = 0;
bool     blinking = false, doubleBlink = false;

enum DemoMode { DEMO_OFF, DEMO_MOODS, DEMO_ROBOT };
DemoMode demo = DEMO_MOODS;
bool       liveMode  = false;     // true: Augen folgen dem echten Roboter
RobotState liveState = R_COUNT;   // zuletzt angezeigter Live-Zustand
uint32_t   liveSince = 0;         // seit wann dieser Zustand gilt (millis)

// Displays abschalten, wenn der Roboter lange in der Station steht oder aus ist
#define DOCK_OFF_MIN     20       // Minuten in der Station (docked/laedt), dann Augen aus
#define OFFLINE_OFF_MIN  20       // Minuten ohne Verbindung zum Roboter (aus), dann Augen aus
bool displaysOff = false;
uint32_t nextDemoStep = 0;
int      demoIndex = 0;

// ---------------------------------------------------------------------------
float lerpf(float a, float b, float k) { return a + (b - a) * k; }

void tweenShape(EyeShape& c, const EyeShape& t, float k) {
  c.w = lerpf(c.w, t.w, k);   c.h = lerpf(c.h, t.h, k);   c.r = lerpf(c.r, t.r, k);
  c.lidTop    = lerpf(c.lidTop,    t.lidTop,    k);
  c.lidTilt   = lerpf(c.lidTilt,   t.lidTilt,   k);
  c.lidBottom = lerpf(c.lidBottom, t.lidBottom, k);
  c.dy = lerpf(c.dy, t.dy, k);
}

uint32_t moodStart = 0;            // Startzeit der aktuellen Animation
void setMood(MoodId m) {
  if (m != mood) moodStart = millis();
  mood = m;
  Serial.printf("Ausdruck: %s\n", MOODS[m].name);
}

void setRobotState(RobotState s) {
  Serial.printf("Roboter: %-12s -> ", ROBOT_NAMES[s]);
  setMood(moodForRobot(s));
}

void triggerBlink() {
  if (blinking) return;
  blinking = true;
  blinkStart = millis();
  doubleBlink = random(100) < 20;
}

// Blinzel-Kurve: 70 ms zu, 40 ms geschlossen, 120 ms auf
void updateBlink(uint32_t now) {
  if (!blinking) {
    blinkAmt = 0;
    if (MOODS[mood].blinks && now > nextBlink) {
      triggerBlink();
    }
    return;
  }
  int32_t t = (int32_t)(now - blinkStart);
  if      (t < 0)   blinkAmt = 0;              // Pause zwischen Doppel-Blinzeln
  else if (t < 70)  blinkAmt = t / 70.0f;
  else if (t < 110) blinkAmt = 1.0f;
  else if (t < 230) blinkAmt = 1.0f - (t - 110) / 120.0f;
  else {
    blinkAmt = 0;
    if (doubleBlink) { doubleBlink = false; blinkStart = now + 60; return; }
    blinking  = false;
    nextBlink = now + random(2000, 6000);
  }
  if (blinkAmt < 0) blinkAmt = 0;
}

void updateGaze(uint32_t now, float dt) {
  if (!manualGaze) {
    if (MOODS[mood].lookAround && lookAroundEnabled) {
      if (now > nextSaccade) {
        gazeTX = random(-30, 31);
        gazeTY = random(-16, 17);
        nextSaccade = now + random(600, 2500);
      }
    } else {
      gazeTX = 0; gazeTY = 0;
    }
  }
  float k = 1.0f - expf(-dt * 22.0f);   // Blickspruenge sind schnell
  gazeX = lerpf(gazeX, gazeTX, k);
  gazeY = lerpf(gazeY, gazeTY, k);
}

// ---------------------------------------------------------------------------
//  Auge zeichnen: weiss auf schwarz, geglaettete Kanten
//  innerRight: true fuer das linke Auge (Nase liegt rechts davon)
//  Farben als uint16_t (RGB565). Achtung: uint32_t deutet LovyanGFX als RGB888.
// ---------------------------------------------------------------------------
void drawEye(LGFX_Sprite& t, const EyeShape& e, bool innerRight, float bright) {
  uint8_t  v   = (uint8_t)(255 * bright);
  uint16_t ON  = lcd.color565(v, v, v);
  uint16_t OFF = 0;
  t.fillScreen(OFF);

  float x0 = CX - e.w / 2 + gazeX;
  float y0 = CY - e.h / 2 + gazeY + e.dy;
  float x1 = x0 + e.w;

  t.fillSmoothRoundRect((int)x0, (int)y0, (int)e.w, (int)e.h, (int)e.r, ON);

  // Oberes Lid: Blinzeln schiebt es Richtung geschlossen
  float top  = e.lidTop + (0.92f - e.lidTop) * blinkAmt;
  float tilt = e.lidTilt * (1.0f - blinkAmt);
  if (top > 0.005f || fabsf(tilt) > 0.01f) {
    float base   = y0 + top * e.h;
    float slope  = tilt * e.h * 0.35f;
    float yInner = base + slope;
    float yOuter = base - slope;
    float yL = innerRight ? yOuter : yInner;   // Hoehe der Lidkante links
    float yR = innerRight ? yInner : yOuter;   // Hoehe der Lidkante rechts
    int   xa = (int)x0 - 4, xb = (int)x1 + 4, yt = (int)y0 - 60;
    t.fillTriangle(xa, yt, xb, yt, xb, (int)yR, OFF);
    t.fillTriangle(xa, yt, xb, (int)yR, xa, (int)yL, OFF);
  }

  // Unterer Bogen (Freude): grosser Kreis von unten loescht den unteren Teil
  if (e.lidBottom > 0.005f) {
    float R  = e.w * 0.9f;
    float cy = y0 + e.h + R - e.lidBottom * e.h;
    t.fillSmoothCircle((int)(x0 + e.w / 2), (int)cy, (int)R, OFF);
  }
}


// ---------------------------------------------------------------------------
//  Eigene Animationen (gleiche Formen wie in den GIF-Vorschauen)
//  Kanten geglaettet: Kreise/RoundRects "Smooth", gerade Kanten per drawWideLine
// ---------------------------------------------------------------------------
static inline uint16_t grayCol(float b) { uint8_t v = (uint8_t)(255 * b); return lcd.color565(v, v, v); }
static inline float easeCos(float x) { x = constrain(x, 0.0f, 1.0f); return 0.5f - 0.5f * cosf(PI * x); }

// Saugen: Augen abwechselnd zusammengepresst / gross, gepresstes Auge zittert
void drawEffort(LGFX_Sprite& t, bool left, float sec, uint16_t ON) {
  float s = sinf(TWO_PI * sec / 1.0f);
  float p = 0.5f + 0.5f * copysignf(powf(fabsf(s), 0.55f), s);   // haelt an den Enden kurz
  float k = left ? p : 1.0f - p;                                  // 0 gepresst, 1 gross
  float w = lerpf(165, 135, k), h = lerpf(38, 135, k), r = lerpf(14, 32, k);
  float j = (1.0f - k) * 2.2f;
  float jx = random(-100, 101) / 100.0f * j, jy = random(-100, 101) / 100.0f * j;
  float cx = CX + jx, cy = CY + jy + (1.0f - k) * 6;
  t.fillSmoothRoundRect((int)(cx - w / 2), (int)(cy - h / 2), (int)w, (int)h, (int)r, ON);
}

// Herz aus zwei Kreisen und einem Dreieck mit tangentialen Kanten
void drawHeart(LGFX_Sprite& t, float cx, float cy, float size, uint16_t ON) {
  // auf ganze Pixel runden, damit Kreise und Dreieck exakt aneinanderstossen
  float R = roundf(size * 0.27f), a = roundf(size * 0.23f), b = size * 0.62f;
  cx = roundf(cx);  float cy0 = roundf(cy - size * 0.17f);
  float px = cx, py = cy0 + b;
  float tx[2], ty[2];
  for (int i = 0; i < 2; i++) {
    float sx = i ? 1 : -1, ccx = cx + sx * a;
    float dx = px - ccx, dy = py - cy0, dd = sqrtf(dx * dx + dy * dy);
    // fillSmoothCircle(x,y,r) fuellt ein (2r+1)-Quadrat: echte Mitte x+0.5, echter Radius r+0.5
    float mx = ccx + 0.5f, my = cy0 + 0.5f, Rt = R + 0.5f;
    dx = px - mx; dy = py - my; dd = sqrtf(dx * dx + dy * dy);
    float ang = atan2f(dy, dx) - sx * acosf(Rt / dd);
    tx[i] = mx + Rt * cosf(ang);  ty[i] = my + Rt * sinf(ang);
    t.fillSmoothCircle((int)ccx, (int)cy0, (int)R, ON);
  }
  t.fillTriangle((int)tx[0], (int)ty[0], (int)(cx - a), (int)cy0, (int)px, (int)py, ON);
  t.fillTriangle((int)(cx - a), (int)cy0, (int)(cx + a), (int)cy0, (int)px, (int)py, ON);
  t.fillTriangle((int)(cx + a), (int)cy0, (int)tx[1], (int)ty[1], (int)px, (int)py, ON);
  t.drawWideLine((int)tx[0], (int)ty[0], (int)px, (int)py, 1.2f, ON);   // glatte Kanten
  t.drawWideLine((int)tx[1], (int)ty[1], (int)px, (int)py, 1.2f, ON);
}
void drawHearts(LGFX_Sprite& t, float sec, uint16_t ON) {
  float x = fmodf(sec, 1.1f);
  float beat = expf(-sq((x - 0.10f) / 0.06f)) + 0.6f * expf(-sq((x - 0.32f) / 0.06f));
  drawHeart(t, CX, CY + 4, 150 * (1 + 0.07f * beat), ON);
}

// Verwirrt: dicke, sich drehende Spirale, leicht schwankend
void drawDizzy(LGFX_Sprite& t, bool left, float sec, uint16_t ON) {
  const float turns = 2.15f, r0 = 8, r1 = 72, halfW = 8.5f;
  const int   N = 70;
  float rot = -sec * TWO_PI * 0.7f + (left ? 0 : 0.9f);
  float wx = left ? 3 * sinf(sec * 5.0f) : 3 * sinf(sec * 4.6f + 1);
  float wy = left ? 3 * cosf(sec * 4.1f) : 3 * cosf(sec * 5.3f + 2);
  float lx = 0, ly = 0;
  for (int i = 0; i <= N; i++) {
    float u = (float)i / N, th = u * turns * TWO_PI + rot, r = r0 + (r1 - r0) * u;
    float x = CX + r * cosf(th) + wx, y = CY + r * sinf(th) + wy;
    if (i) t.drawWideLine((int)lx, (int)ly, (int)x, (int)y, halfW, ON);
    lx = x; ly = y;
  }
}

// Abgerundetes Viereck: Mitte als zwei Dreiecke, Raender als breite Linien mit runden Enden
void fillRoundQuad(LGFX_Sprite& t, const float* x, const float* y, float r, uint16_t ON) {
  float mx = (x[0] + x[1] + x[2] + x[3]) / 4, my = (y[0] + y[1] + y[2] + y[3]) / 4;
  float cx[4], cy[4];
  for (int i = 0; i < 4; i++) {                 // Ecken um r nach innen ziehen
    float dx = mx - x[i], dy = my - y[i], l = sqrtf(dx * dx + dy * dy);
    cx[i] = x[i] + dx / l * r * 1.3f;  cy[i] = y[i] + dy / l * r * 1.3f;
  }
  t.fillTriangle((int)cx[0], (int)cy[0], (int)cx[1], (int)cy[1], (int)cx[2], (int)cy[2], ON);
  t.fillTriangle((int)cx[0], (int)cy[0], (int)cx[2], (int)cy[2], (int)cx[3], (int)cy[3], ON);
  for (int i = 0; i < 4; i++) {
    int j = (i + 1) & 3;
    t.drawWideLine((int)cx[i], (int)cy[i], (int)cx[j], (int)cy[j], r, ON);
  }
}

// Traurig (Behaelter/Wasser): grosse Kulleraugen, zitternd, mit Traenchen
void drawSadTank(LGFX_Sprite& t, bool left, float sec, uint16_t ON) {
  if (!left) sec += 0.07f;
  float bx = fmodf(sec, 4.5f);
  float blink = (bx > 3.6f && bx < 4.2f) ? sinf(PI * (bx - 3.6f) / 0.6f) : 0;
  const float w = 148, hi = 132, ho = 100, dy = -4;
  float q = 0.8f * sinf(sec * TWO_PI * 6.5f);
  float s = 1 + 0.025f * sinf(sec * TWO_PI * 0.45f);
  float cx = CX + q, bot = CY + dy + hi / 2 * s - 4;
  float x0 = cx - w / 2 * s, x1 = cx + w / 2 * s;
  float tin = bot - hi * s * (1 - blink * 0.85f), tout = bot - ho * s * (1 - blink * 0.8f);
  // linkes Auge: Nase rechts -> innen (rechts) hoeher
  float px[4] = { x0, x1, x1, x0 };
  float py[4] = { left ? tout : tin, left ? tin : tout, bot, bot };
  fillRoundQuad(t, px, py, 24, ON);

  if (bx > 0.6f && bx < 2.4f) {               // Traenchen am aeusseren Eck
    float u = (bx - 0.6f) / 1.8f;
    float grow = min(1.0f, u / 0.3f), fall = max(0.0f, (u - 0.3f) / 0.7f);
    float r = 8 * grow * (1 - 0.5f * fall);
    float tx = left ? x0 + 16 : x1 - 16, ty = bot + 12 + fall * fall * 32;
    if (r > 0.8f) {
      t.fillSmoothCircle((int)tx, (int)ty, (int)r, ON);
      t.drawWedgeLine((int)tx, (int)(ty - r * 0.3f), (int)tx, (int)(ty - r * 2.2f), r * 0.85f, 0.6f, ON);
    }
  }
}

// Akku leer: flache Striche, oeffnen sich langsam einen Spalt und sinken wieder zu
void drawEmpty(LGFX_Sprite& t, float sec, uint16_t ON) {
  float x = fmodf(sec, 4.0f), k;
  if      (x < 1.2f) k = easeCos(x / 1.2f);
  else if (x < 1.8f) k = 1;
  else if (x < 3.0f) k = 1 - easeCos((x - 1.8f) / 1.2f);
  else               k = 0;
  float h = 12 + 26 * k, sag = 4 * (1 - k);
  t.fillSmoothRoundRect((int)(CX - 75), (int)(CY + 8 + sag - h / 2), 150, (int)h, (int)min(6.0f, h / 2), ON);
}

void drawAnim(LGFX_Sprite& t, uint8_t anim, bool left, float sec, float bright) {
  uint16_t ON = grayCol(bright);
  t.fillScreen((uint16_t)0);
  switch (anim) {
    case ANIM_EFFORT:  drawEffort(t, left, sec, ON); break;
    case ANIM_HEARTS:  drawHearts(t, sec, ON);       break;
    case ANIM_DIZZY:   drawDizzy(t, left, sec, ON);  break;
    case ANIM_SADTANK: drawSadTank(t, left, sec, ON); break;
    case ANIM_EMPTY:   drawEmpty(t, sec, ON);        break;
  }
}

void pushToDisplay(int csPin, int rotation) {
  digitalWrite(csPin, LOW);
  lcd.setRotation(rotation);
  canvas.pushSprite(0, 0);
  lcd.waitDisplay();
  digitalWrite(csPin, HIGH);
}

// ---------------------------------------------------------------------------
//  Augen aus/an (Panel-Schlafmodus). Das Hintergrundlicht der Module haengt fest an VCC
//  und bleibt schwach an, das Bild ist aber schwarz und der Panel-Treiber schlaeft.
// ---------------------------------------------------------------------------
bool shouldBeOff(uint32_t now) {
  if (!liveMode) return false;                       // Tasten/Demo: Augen immer an
  uint32_t mins = (now - liveSince) / 60000;
  if (liveState == R_DOCKED  && mins >= DOCK_OFF_MIN)    return true;
  if (liveState == R_OFFLINE && mins >= OFFLINE_OFF_MIN) return true;
  return false;
}

void setDisplaysOff(bool off) {
  if (off == displaysOff) return;
  if (off) {
    canvas.fillScreen((uint16_t)0);
    pushToDisplay(PIN_CS_L, ROT_L);
    pushToDisplay(PIN_CS_R, ROT_R);
  }
  digitalWrite(PIN_CS_L, LOW);
  digitalWrite(PIN_CS_R, LOW);
  if (off) lcd.sleep(); else lcd.wakeup();
  lcd.waitDisplay();
  digitalWrite(PIN_CS_L, HIGH);
  digitalWrite(PIN_CS_R, HIGH);
  if (!off) { delay(120); lcd.refreshBus(); }       // Panel braucht nach dem Aufwachen 120 ms
  displaysOff = off;
  Serial.printf("[augen] %s\n", off ? (liveState == R_DOCKED ? "aus (lange in der Station)" : "aus (Roboter nicht erreichbar)")
                                     : "wieder an");
}

// ---------------------------------------------------------------------------
//  Serielle Steuerung
// ---------------------------------------------------------------------------
void handleSerial() {
  while (Serial.available()) {
    char c = Serial.read();
    if (c >= '0' && c <= '9') {
      static const MoodId keys[10] = { M_SLEEP, M_NORMAL, M_HAPPY, M_CUTE, M_SAD,
                                       M_UPSET, M_ANGRY, M_SUSPICIOUS, M_WONDER, M_TIRED };
      demo = DEMO_OFF;
      liveMode = false;
      setMood(keys[c - '0']);
      continue;
    }
    switch (c) {
      case 'b': triggerBlink(); break;
      case 'f': {   // SPI-Takt durchschalten: 10 -> 20 -> 27 -> 40 MHz
                  static const uint32_t F[] = { 10000000, 20000000, 26666667, 40000000 };
                  static int fi = 3;   // Start: SPI_FREQ (40 MHz)
                  fi = (fi + 1) % 4;
                  lcd.setSpiClock(F[fi]);
                  Serial.printf("SPI-Takt: %.1f MHz\n", F[fi] / 1e6f);
                  break; }
      case 'p': {   // Bild-Speicher wechseln: intern <-> PSRAM (Fehlersuche)
                  bool toPsram = !esp_ptr_external_ram(canvas.getBuffer());
                  canvas.deleteSprite();
                  canvas.setPsram(toPsram);
                  if (!canvas.createSprite(SIZE, SIZE)) { canvas.setPsram(!toPsram); canvas.createSprite(SIZE, SIZE); }
                  Serial.printf("Canvas jetzt: %s\n", esp_ptr_external_ram(canvas.getBuffer()) ? "PSRAM" : "intern");
                  break; }
      case 'v': demo = DEMO_OFF; liveMode = false; setMood(M_EFFORT);  break;
      case 'h': demo = DEMO_OFF; liveMode = false; setMood(M_HEARTS);  break;
      case 'z': demo = DEMO_OFF; liveMode = false; setMood(M_DIZZY);   break;
      case 't': demo = DEMO_OFF; liveMode = false; setMood(M_SADTANK); break;
      case 'e': demo = DEMO_OFF; liveMode = false; setMood(M_EMPTY);   break;
      case 'l': lookAroundEnabled = !lookAroundEnabled;
                Serial.printf("Umherschauen: %s\n", lookAroundEnabled ? "an" : "aus"); break;
      case 'w': manualGaze = true; gazeTX = 0;   gazeTY = -30; break;
      case 'x': manualGaze = true; gazeTX = 0;   gazeTY = 30;  break;
      case 'a': manualGaze = true; gazeTX = -36; gazeTY = 0;   break;
      case 's': manualGaze = true; gazeTX = 36;  gazeTY = 0;   break;
      case 'c': manualGaze = false; gazeTX = gazeTY = 0;       break;
      case 'd': demo = DEMO_MOODS; demoIndex = 0; nextDemoStep = 0; liveMode = false;
                Serial.println("Demo: Ausdruecke"); break;
      case 'r': demo = DEMO_ROBOT; demoIndex = 0; nextDemoStep = 0; liveMode = false;
                Serial.println("Demo: Roboter-Zustaende"); break;
      case 'n': demo = DEMO_OFF; liveMode = true; liveState = R_COUNT;
                Serial.println("Live: Zustand vom Roboter");
                break;
      default: break;
    }
  }
}

// Live-Zustand von der Bruecke uebernehmen (nur bei Aenderung)
void updateLive(uint32_t now) {
  if (!liveMode) return;
  BridgeStatus b = readBridge();
  bool fresh = b.stamp != 0 && now - b.stamp < 10000;   // Bruecke in den letzten 10 s erreicht
  RobotState s = (fresh && b.online) ? robotFromBridge(b) : R_OFFLINE;
  if (s != liveState) {
    liveState = s;
    liveSince = now;
    if (fresh) Serial.printf("[live] %s, Akku %d %% -> ", b.state, b.battery);
    else       Serial.print("[live] keine Daten von der Bruecke -> ");
    setRobotState(s);
  }
}

void updateDemo(uint32_t now) {
  if (demo == DEMO_OFF || now < nextDemoStep) return;
  if (demo == DEMO_MOODS) {
    setMood((MoodId)demoIndex);
    demoIndex = (demoIndex + 1) % M_COUNT;
    nextDemoStep = now + 3500;
  } else {
    setRobotState((RobotState)demoIndex);
    demoIndex = (demoIndex + 1) % R_COUNT;
    nextDemoStep = now + 5000;
  }
}

// ---------------------------------------------------------------------------
void setup() {
  Serial.begin(115200);
  delay(300);

  pinMode(PIN_CS_L, OUTPUT);
  pinMode(PIN_CS_R, OUTPUT);

  // Beide Displays gleichzeitig auswaehlen -> beide bekommen dieselbe Init
  digitalWrite(PIN_CS_L, LOW);
  digitalWrite(PIN_CS_R, LOW);
  lcd.init();
  lcd.fillScreen(TFT_BLACK);
  lcd.waitDisplay();
  digitalWrite(PIN_CS_L, HIGH);
  digitalWrite(PIN_CS_R, HIGH);
  lcd.setBrightness(255);

  // Bild-Speicher 240x240x16 bit = 115 KB. Zuerst PSRAM, wie in der Version, die lief.
  // (Aus dem internen RAM blieben die Displays schwarz.) Taste p wechselt zum Testen.
  canvas.setColorDepth(16);
  canvas.setPsram(psramFound());
  if (!canvas.createSprite(SIZE, SIZE)) {
    canvas.setPsram(!psramFound());
    if (!canvas.createSprite(SIZE, SIZE)) {
      Serial.println("FEHLER: kein Speicher fuer den Sprite");
      while (true) delay(1000);
    }
  }
  Serial.printf("Canvas: %s\n", esp_ptr_external_ram(canvas.getBuffer()) ? "PSRAM" : "intern");
  curL = MOODS[M_SLEEP].left;
  curR = MOODS[M_SLEEP].right;
  randomSeed(esp_random());
  nextBlink = millis() + 1500;

  remoteVersion = "Version 24.11. Q";
  startNetwork();                       // UART-Kabel immer, WLAN nur wenn eingetragen
  demo = DEMO_OFF; liveMode = true;

  Serial.printf("Roboter-Augen bereit (Version 24.11. Q, SPI %d MHz, DMA %s). Tasten: 0-9, v, h, z, t, e, b, l, w/a/s/x, c, d, r, n, p, f\n", SPI_FREQ / 1000000, USE_DMA ? "an" : "aus");
}

void loop() {
  static uint32_t last = millis();
  static uint32_t fpsTimer = 0, frames = 0;
  uint32_t now = millis();
  float dt = (now - last) / 1000.0f;
  last = now;
  if (dt > 0.1f) dt = 0.1f;

  // Update per WLAN laeuft: nur Fortschrittsring zeigen
  if (otaActive) {
    setDisplaysOff(false);            // Fortschrittsring auch zeigen, wenn die Augen gerade aus sind
    static int shown = -1;
    if (otaPercent / 2 != shown) {
      shown = otaPercent / 2;
      canvas.fillScreen((uint16_t)0);
      canvas.fillArc(120, 120, 96, 84, -90, -90 + 3.6f * otaPercent, (uint16_t)0xFFFF);
      canvas.setTextColor((uint16_t)0xFFFF);
      canvas.setTextDatum(middle_center);
      canvas.setTextSize(3);
      canvas.drawString(String(otaPercent) + "%", 120, 120);
      pushToDisplay(PIN_CS_L, ROT_L);
      pushToDisplay(PIN_CS_R, ROT_R);
    }
    delay(20);
    return;
  }

  handleSerial();
  pollUartLink();
  updateLive(now);

  // Lange in der Station oder Roboter aus: Augen aus, nur noch auf Aenderungen warten
  setDisplaysOff(shouldBeOff(now));
  if (displaysOff) { last = millis(); delay(50); return; }
  updateDemo(now);
  updateBlink(now);
  updateGaze(now, dt);

  // Form weich zum Ziel-Ausdruck ziehen
  const Mood& m = MOODS[mood];
  float k = 1.0f - expf(-dt * 10.0f);
  tweenShape(curL, m.left,  k);
  tweenShape(curR, m.right, k);

  // Schlafen: langsames Atmen ueber die Helligkeit (geht auch ohne BLK-Pin)
  static float bright = 1.0f;
  float brightTarget = m.breathe ? 0.35f + 0.25f * (0.5f + 0.5f * sinf(now / 900.0f)) : 1.0f;
  bright = lerpf(bright, brightTarget, k);
  // Wechsel zwischen Augenform und eigener Animation: kurz ab- und wieder aufblenden
  static uint8_t shownAnim = ANIM_NONE;
  static float   fade = 1.0f;
  if (m.anim != shownAnim) {
    fade -= dt / 0.15f;
    if (fade <= 0) { fade = 0; shownAnim = m.anim; moodStart = now; }
  } else if (fade < 1.0f) {
    fade = min(1.0f, fade + dt / 0.15f);
  }
  float b = bright * fade;
  float sec = (now - moodStart) / 1000.0f;

  if (shownAnim == ANIM_NONE) drawEye(canvas, curL, true, b);
  else                        drawAnim(canvas, shownAnim, true, sec, b);
  pushToDisplay(PIN_CS_L, ROT_L);
  if (shownAnim == ANIM_NONE) drawEye(canvas, curR, false, b);
  else                        drawAnim(canvas, shownAnim, false, sec, b);
  pushToDisplay(PIN_CS_R, ROT_R);

  // Bus regelmaessig neu einstellen (Workaround): Nach dem Start blieben die Displays
  // schwarz, bis der Bus per Taste f neu eingestellt wurde. Kostet praktisch nichts.
  static uint32_t nextBusRefresh = 0;
  if (now > nextBusRefresh) { lcd.refreshBus(); nextBusRefresh = now + 2000; }

  frames++;
  if (now - fpsTimer > 5000) {
    Serial.printf("%.1f fps  (Canvas %s, Ausdruck %s)  Kabel: D7 %lu / D6 %lu Zeichen\n", frames * 1000.0f / (now - fpsTimer),
                  esp_ptr_external_ram(canvas.getBuffer()) ? "PSRAM" : "intern", MOODS[mood].name, (unsigned long)uartBytes, (unsigned long)uartBytes2);
    frames = 0;
    fpsTimer = now;
  }
}