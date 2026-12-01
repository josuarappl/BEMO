// ---------------------------------------------------------------------------
//  WLAN und BEMO-Bruecke
//  Diese Datei nach netz_config.h kopieren und ausfuellen.
//  netz_config.h steht in .gitignore und wird nie hochgeladen.
//  Leeres WLAN_SSID = ohne Netz: Zustand nur per Kabel, keine Fernwartung.
// ---------------------------------------------------------------------------
#pragma once

#define WLAN_SSID      ""              // Name deines WLANs (2,4 GHz)
#define WLAN_PASS      ""              // WLAN-Passwort

// Kommt der Zustand per Kabel von der Bruecken-XIAO, bleibt BRIDGE_HOST leer.
// Fuer eine Node.js-Bruecke im WLAN z. B. "192.168.178.50" oder "bemo.local".
#define BRIDGE_HOST    ""
#define BRIDGE_PORT    8787

// Passwort fuers Flashen per WLAN (leer = ohne Passwort, nicht empfohlen)
#define OTA_PASSWORD   ""

#define BRIDGE_POLL_MS 1000            // nur fuer eine WLAN-Bruecke relevant (ms)
#define LOW_BATTERY    20              // ab hier "Akku leer", wenn nicht in der Station (%)
