// ---------------------------------------------------------------------------
//  Hardware-Konfiguration: XIAO ESP32S3 + 2x GC9A01 (1,28", 240x240, SPI)
//
//  Beide Displays haengen am selben SPI-Bus (SCK, MOSI, DC, RST geteilt).
//  Jedes Display hat einen eigenen CS-Pin, den der Sketch selbst schaltet.
//  Deshalb steht pin_cs im Panel auf -1.
// ---------------------------------------------------------------------------
#pragma once
#define LGFX_USE_V1
#include <LovyanGFX.hpp>

// --- Pins als GPIO-Nummern --------------------------------------------------
// Funktioniert mit Board "XIAO_ESP32S3" und mit "ESP32S3 Dev Module".
// In Klammern die Beschriftung auf dem XIAO.
#define PIN_SCK    7     // (D8)  Display: SCL
#define PIN_MOSI   9     // (D10) Display: SDA
#define PIN_DC     4     // (D3)  Display: DC  (auf deinen Modulen "SC")
#define PIN_RST    5     // (D4)  Display: RST (beide Displays)
#define PIN_CS_L   1     // (D0)  Display links: CS
#define PIN_CS_R   2     // (D1)  Display rechts: CS
#define PIN_BL     6     // (D5)  Display: BLK (deine Module haben keinen)

// Haben deine Displays KEINEN BLK-Pin? Dann hier 0 eintragen.
#define USE_BACKLIGHT 0

// Ausrichtung pro Display (0..3, je 90 Grad im Uhrzeigersinn).
// Die Module sind um 90 Grad im Uhrzeigersinn gedreht eingebaut -> Bild 90 Grad
// gegen den Uhrzeigersinn drehen = 3. Steht das Bild auf dem Kopf: 1.
#define ROT_L 1
#define ROT_R 3

// DMA: 0 = aus. Mit DMA aus dem internen RAM blieben die Displays schwarz,
// obwohl das Bild im Speicher stimmte (Version 24.10. C). Ohne DMA gleich schnell,
// weil wir ohnehin auf das Ende jeder Uebertragung warten.
#ifndef USE_DMA
#define USE_DMA 0
#endif

// SPI-Takt. 40 MHz laufen mit deinen Kabeln (getestet 10-40 MHz mit Taste f).
#ifndef SPI_FREQ
#define SPI_FREQ 40000000
#endif

class LGFX_Eyes : public lgfx::LGFX_Device {
  lgfx::Panel_GC9A01 _panel;
  lgfx::Bus_SPI      _bus;
#if USE_BACKLIGHT
  lgfx::Light_PWM    _light;
#endif

public:
  // SPI-Takt im Betrieb aendern (gilt ab der naechsten Uebertragung)
  void setSpiClock(uint32_t hz) { _bus.setClock(hz); }
  // Bus neu einstellen (Taktteiler und DC-Pin), ohne das Display neu zu starten.
  // Genau das passierte beim Druck auf f, danach waren die Augen sichtbar.
  void refreshBus() { uint32_t f = _bus.config().freq_write; _bus.setClock(f + 1); _bus.setClock(f); }

  LGFX_Eyes() {
    {
      auto cfg = _bus.config();
      cfg.spi_host   = SPI2_HOST;
      cfg.spi_mode   = 0;
      cfg.freq_write = SPI_FREQ;
      cfg.freq_read  = 16000000;
      cfg.spi_3wire  = true;     // kein MISO
      cfg.use_lock   = true;
      cfg.pin_sclk   = PIN_SCK;
      cfg.pin_mosi   = PIN_MOSI;
      cfg.pin_miso   = -1;
      cfg.pin_dc     = PIN_DC;
#if !USE_DMA
      cfg.dma_channel = 0;       // ohne DMA
#endif
      _bus.config(cfg);
      _panel.setBus(&_bus);
    }
    {
      auto cfg = _panel.config();
      cfg.pin_cs     = -1;       // CS schaltet der Sketch (zwei Displays)
      cfg.pin_rst    = PIN_RST;
      cfg.pin_busy   = -1;
      cfg.readable   = false;
      cfg.invert     = true;     // Farben falsch (Schwarz = Weiss)? -> false
      cfg.rgb_order  = false;    // Rot und Blau vertauscht? -> true
      cfg.bus_shared = false;
      _panel.config(cfg);
    }
#if USE_BACKLIGHT
    {
      auto cfg = _light.config();
      cfg.pin_bl      = PIN_BL;
      cfg.invert      = false;
      cfg.freq        = 44100;
      cfg.pwm_channel = 7;
      _light.config(cfg);
      _panel.setLight(&_light);
    }
#endif
    setPanel(&_panel);
  }
};
