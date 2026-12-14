// Aquarium HQ bring-up test - Guition JC3248W535 (ESP32-S3, 320x480 portrait)
//
// Checks the hardware without LVGL or Wi-Fi credentials in the way:
//   1. Serial report: chip, flash, PSRAM, heap, reset reason
//   2. Panel: colour bars, edge border and corner labels (orientation, colour order,
//      offsets), plus full-frame flush time
//   3. Touch: tap 5 targets; prints the error for each and PASS/FAIL
//   4. Wi-Fi radio: scans and lists 2.4 GHz networks
// After the targets, the screen becomes a free-draw pad (tap top bar to clear).
//
// Same board settings as aquarium_hq_screen (see firmware/README.md). Serial: 115200.
#include <Arduino.h>
#include <WiFi.h>
#include <esp_system.h>
#include <JC3248W535.h>
#include "touch_filter.h"   // a copy of aquarium_hq_screen/touch_filter.h (lint keeps them equal)

JC3248W535_Display display;
JC3248W535_Touch   touch;
static Arduino_Canvas* gfx;

static const int W = 320, H = 480;
static const int TOL_PX = 15;   // max tap error that still counts as a pass

static uint16_t rgb(uint8_t r, uint8_t g, uint8_t b) {
  return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}
static const uint16_t C_BLACK = 0x0000, C_WHITE = 0xFFFF;
static const uint16_t C_RED = 0xF800, C_GREEN = 0x07E0, C_BLUE = 0x001F;
static const uint16_t C_YELLOW = 0xFFE0, C_CYAN = 0x07FF, C_MAGENTA = 0xF81F;
static const uint16_t C_GREY = 0x8410;

static const char* reset_reason() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON:  return "power-on";
    case ESP_RST_SW:       return "software";
    case ESP_RST_PANIC:    return "panic (crash)";
    case ESP_RST_INT_WDT:  return "interrupt watchdog";
    case ESP_RST_TASK_WDT: return "task watchdog";
    case ESP_RST_WDT:      return "other watchdog";
    case ESP_RST_BROWNOUT: return "brownout (check USB power)";
    case ESP_RST_USB:      return "USB";
    default:               return "other";
  }
}

static void report_chip() {
  Serial.println();
  Serial.println("==== Aquarium HQ bring-up test ====");
  Serial.printf("Chip:   %s rev %d, %d cores, %u MHz\n", ESP.getChipModel(),
                ESP.getChipRevision(), ESP.getChipCores(), (unsigned)ESP.getCpuFreqMHz());
  Serial.printf("SDK:    %s\n", ESP.getSdkVersion());
  Serial.printf("Flash:  %u MB  (expect 16)\n", (unsigned)(ESP.getFlashChipSize() >> 20));
  Serial.printf("PSRAM:  %s, %u KB total, %u KB free  (expect ~8192)\n",
                psramFound() ? "found" : "MISSING - set Tools > PSRAM to OPI PSRAM",
                (unsigned)(ESP.getPsramSize() >> 10), (unsigned)(ESP.getFreePsram() >> 10));
  Serial.printf("Heap:   %u KB free internal\n", (unsigned)(ESP.getFreeHeap() >> 10));
  Serial.printf("Reset:  %s\n", reset_reason());
}

static void label(int x, int y, const char* txt, uint16_t fg, uint8_t size = 2) {
  gfx->setTextColor(fg);
  gfx->setTextSize(size);
  gfx->setCursor(x, y);
  gfx->print(txt);
}

// Colour bars + edge border + corner labels. Wrong colours mean a colour-order or
// byte-swap problem; a missing border edge means an offset or size problem.
static void draw_pattern() {
  gfx->fillScreen(C_BLACK);
  const uint16_t bars[] = {C_RED, C_GREEN, C_BLUE, C_WHITE, C_YELLOW, C_CYAN, C_MAGENTA, C_BLACK};
  const char* names[]   = {"R", "G", "B", "W", "Y", "C", "M", "K"};
  const int bw = W / 8;
  for (int i = 0; i < 8; i++) {
    gfx->fillRect(i * bw, 40, bw, 120, bars[i]);
    label(i * bw + 14, 168, names[i], C_WHITE);
  }
  for (int x = 0; x < W; x++) {   // grey ramp: banding is fine, gaps or noise are not
    uint8_t v = (uint8_t)(x * 255 / (W - 1));
    gfx->drawFastVLine(x, 200, 40, rgb(v, v, v));
  }
  gfx->drawRect(0, 0, W, H, C_RED);      // 1 px border on the very edge
  gfx->drawRect(2, 2, W - 4, H - 4, C_GREEN);
  label(8, 8, "TL", C_WHITE);
  label(W - 32, 8, "TR", C_WHITE);
  label(8, H - 24, "BL", C_WHITE);
  label(W - 32, H - 24, "BR", C_WHITE);
  label(60, 260, "TOP = USB side?", C_YELLOW);
  label(40, 300, "Check serial for", C_GREY);
  label(40, 324, "what to look for.", C_GREY);

  uint32_t t0 = micros();
  display.flush();
  uint32_t us = micros() - t0;
  Serial.println();
  Serial.println("-- Panel --");
  Serial.printf("Full-frame flush: %u ms (~%u fps max)\n", (unsigned)(us / 1000),
                (unsigned)(us ? 1000000UL / us : 0));
  Serial.println("Look for: bars in order R G B W Y C M K; red+green border on all 4 edges;");
  Serial.println("TL/TR/BL/BR in the right corners; smooth grey ramp. Note which edge the USB port is on.");
}

// ---- touch targets ----
struct Target { int x, y; };
static const Target TARGETS[] = {{30, 30}, {W - 30, 30}, {W - 30, H - 30}, {30, H - 30}, {W / 2, H / 2}};
static const int N_TARGETS = sizeof(TARGETS) / sizeof(TARGETS[0]);
static int  g_target = 0;
static int  g_pass = 0;
static int  g_worst = 0;
static bool g_was_down = false;
static int  g_last_x = 0, g_last_y = 0;   // free draw: the stroke's previous point
static bool g_free_draw = false;

static void draw_target(int i) {
  gfx->fillScreen(C_BLACK);
  char buf[40];
  snprintf(buf, sizeof buf, "Tap target %d of %d", i + 1, N_TARGETS);
  label(60, H / 2 - 60, buf, C_WHITE);
  const Target& t = TARGETS[i];
  gfx->drawCircle(t.x, t.y, 18, C_YELLOW);
  gfx->drawCircle(t.x, t.y, TOL_PX, C_GREY);
  gfx->drawFastHLine(t.x - 24, t.y, 49, C_YELLOW);
  gfx->drawFastVLine(t.x, t.y - 24, 49, C_YELLOW);
  display.flush();
}

static void draw_pad() {
  gfx->fillScreen(C_BLACK);
  gfx->fillRect(0, 0, W, 44, rgb(0x24, 0x32, 0x41));
  char buf[48];
  snprintf(buf, sizeof buf, "Touch %s  %d/%d", g_pass == N_TARGETS ? "PASS" : "FAIL", g_pass, N_TARGETS);
  label(10, 14, buf, g_pass == N_TARGETS ? C_GREEN : C_RED);
  label(10, 54, "Draw anywhere. Tap bar to clear.", C_GREY, 1);
  display.flush();
}

static void on_tap(int x, int y) {
  if (g_free_draw) {
    if (y < 44) draw_pad();
    return;
  }
  const Target& t = TARGETS[g_target];
  int dx = x - t.x, dy = y - t.y;
  int err = (int)lroundf(sqrtf((float)(dx * dx + dy * dy)));
  bool ok = err <= TOL_PX;
  if (ok) g_pass++;
  if (err > g_worst) g_worst = err;
  Serial.printf("Target %d at (%d,%d): touch (%d,%d), error %d px  %s\n", g_target + 1, t.x, t.y,
                x, y, err, ok ? "ok" : "MISS");
  if (++g_target < N_TARGETS) {
    draw_target(g_target);
  } else {
    Serial.printf("Touch: %s, %d/%d within %d px, worst %d px\n",
                  g_pass == N_TARGETS ? "PASS" : "FAIL", g_pass, N_TARGETS, TOL_PX, g_worst);
    if (g_pass < N_TARGETS)
      Serial.println("  Consistent offsets or swapped/mirrored axes point to a touch mapping issue.");
    g_free_draw = true;
    draw_pad();
  }
}

static void scan_wifi() {
  Serial.println();
  Serial.println("-- Wi-Fi radio --");
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  int n = WiFi.scanNetworks();
  if (n <= 0) {
    Serial.println("No networks found (radio or antenna problem, or nothing in range).");
  } else {
    Serial.printf("%d networks (ESP32-S3 only sees 2.4 GHz):\n", n);
    for (int i = 0; i < n && i < 15; i++)
      Serial.printf("  %-32s ch %2d  %4d dBm\n", WiFi.SSID(i).c_str(), (int)WiFi.channel(i), (int)WiFi.RSSI(i));
    Serial.println("Your network should be listed; better than -70 dBm is comfortable.");
  }
  WiFi.scanDelete();
  WiFi.mode(WIFI_OFF);
}

void setup() {
  Serial.begin(115200);
  delay(1500);   // give USB CDC time to enumerate so the report isn't lost
  report_chip();

  if (!display.begin()) {
    Serial.println("Display: init FAILED (PSRAM setting? driver/GFX version?)");
    while (1) delay(1000);
  }
  display.backlightOn();
  gfx = display.getCanvas();
  Serial.println("Display: OK");
  Serial.println(touch.begin() ? "Touch: OK" : "Touch: init FAILED (I2C 0x3B on SDA 4 / SCL 8)");

  draw_pattern();
  scan_wifi();   // runs while the pattern is on screen

  Serial.println();
  Serial.println("-- Touch --  Tap the screen to start the target test.");
}

static TouchFilter g_filter;   // the app's debounce: a dropout mid-press is not a release

void loop() {
  static bool started = false;
  static uint32_t reported = 0;
  TouchPoint raw;
  bool raw_down = touch.read(raw);
  int fx, fy;
  bool down = g_filter.update(raw_down, raw_down ? raw.x : 0, raw_down ? raw.y : 0, millis(), &fx, &fy);
  struct { int x, y; } p = {fx, fy};
  if (g_filter.bridged() != reported) {   // how often the controller drops out, and for how long
    reported = g_filter.bridged();
    Serial.printf("  touch dropout bridged (%u so far, longest %u ms; a gap of %u ms is a release)\n",
                  (unsigned)reported, (unsigned)g_filter.longest_gap_ms(), (unsigned)TouchFilter::HOLD_MS);
  }
  static uint32_t rejected = 0;
  if (g_filter.rejected() != rejected) {
    rejected = g_filter.rejected();
    Serial.printf("  touch garbage frame (319,479) ignored (%u so far)\n", (unsigned)rejected);
  }
  if (down && !g_was_down) {   // tap = press edge
    g_last_x = p.x;            // a new stroke starts here (free draw)
    g_last_y = p.y;
    if (!started) {
      started = true;
      Serial.printf("First touch at (%d,%d)\n", p.x, p.y);
      draw_target(0);
    } else {
      on_tap(p.x, p.y);
    }
  } else if (down && g_free_draw && p.y >= 44) {
    // A full-frame flush takes ~70 ms, so a moving finger is read only every ~80 ms: join each
    // point to the last one of the same stroke, or a line comes out as dots.
    if (g_last_y < 44) {   // the stroke's first point on the pad
      gfx->fillCircle(p.x, p.y, 2, C_CYAN);
    } else {
      for (int d = -2; d <= 2; d++) {   // 5 px wide
        gfx->drawLine(g_last_x + d, g_last_y, p.x + d, p.y, C_CYAN);
        gfx->drawLine(g_last_x, g_last_y + d, p.x, p.y + d, C_CYAN);
      }
    }
    g_last_x = p.x;
    g_last_y = p.y;
    display.flush();
  }
  g_was_down = down;
  delay(10);
}
