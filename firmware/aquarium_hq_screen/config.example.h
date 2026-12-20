#pragma once
// Copy this file to config.h (which is gitignored) and fill in your values.
// Home Wi-Fi: optional. Easier: leave these and use the setup hotspot (the screen shows
// how); a network saved there replaces these. 2.4 GHz only (the ESP32-S3 can't see 5 GHz).
#define WIFI_SSID   "your-wifi-name"
#define WIFI_PASS   "your-wifi-password"
#define SOURCE_ID   "touchscreen"          // source_id stored with readings entered on the screen

// Temperature probe (DS18B20, waterproof): the GPIO its data wire (yellow) is on, with a
// 4.7k resistor from that pin to 3.3 V; red to 3.3 V, black to GND. -1: no probe.
// The phone page can change it (and lists the free pins); once saved there, this is ignored.
#define PROBE_PIN   -1

// microSD card slot (SPI). With a card in (FAT32 or exFAT), the log is kept on it: the
// first time, the readings already in flash are copied onto it. These are the slot's
// pins on the JC3248W535; see BRINGUP.md 12. SD_CS -1: never use a card.
#define SD_CS       10
#define SD_MOSI     11
#define SD_SCK      12
#define SD_MISO     13

// Clock (set over Wi-Fi by NTP). TIMEZONE is a POSIX TZ string; it only changes how
// times are shown (stored times are UTC). The setup page can change it. Examples:
//   "EST5EDT,M3.2.0,M11.1.0"  US Eastern      "CST6CDT,M3.2.0,M11.1.0"  US Central
//   "MST7MDT,M3.2.0,M11.1.0"  US Mountain     "PST8PDT,M3.2.0,M11.1.0"  US Pacific
//   "GMT0BST,M3.5.0/1,M10.5.0" UK             "UTC0"                    UTC
#define TIMEZONE    "EST5EDT,M3.2.0,M11.1.0"
#define NTP_SERVER  "pool.ntp.org"

// Phone access. Open http://HOSTNAME.local (or the IP the screen shows) on your phone.
#define HOSTNAME    "aquarium"
#define TANK_NAME   "Betta tank"
// Your betta's name, for the fish buddy on the screen. Both names can be changed on the
// phone page; once saved there, these are ignored.
#define FISH_NAME   "Bubbles"
// Setup hotspot, on when no home network works. The password needs 8+ characters and is
// shown on the screen. Keep Aquarium HQ on your home network.
#define AP_SSID     "AquariumHQ"
#define AP_PASS     "aquariumhq"
