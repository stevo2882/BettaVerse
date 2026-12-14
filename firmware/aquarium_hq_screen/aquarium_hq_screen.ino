// Aquarium HQ touchscreen - Guition JC3248W535 (ESP32-S3, 320x480 portrait)
// LVGL 9 + JC3248W535 driver (Arduino_GFX). See README.md for setup.
#include <Arduino.h>
#include <lvgl.h>
#include <JC3248W535.h>
#include <esp_system.h>
#include "api.h"
#include "local.h"
#include "touch_filter.h"
#include "ui.h"

JC3248W535_Display display;   // portrait, 320x480 (native; no software rotation cost)
JC3248W535_Touch   touch;

static uint8_t* draw_buf;

static uint32_t tick_ms() { return millis(); }

static const char* reset_reason() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON:  return "power-on";
    case ESP_RST_SW:       return "software";
    case ESP_RST_PANIC:    return "panic (crash)";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:      return "watchdog";
    case ESP_RST_BROWNOUT: return "brownout";
    default:               return "other";
  }
}

// One line of memory stats; printed at boot and every 60 s so leaks show up as a trend.
static void log_status(const char* when) {
  lv_mem_monitor_t m;
  lv_mem_monitor(&m);
  Serial.printf("[sys] %s: heap %u KB free (min %u), PSRAM %u KB free, LVGL %u/%u KB (peak %u, frag %u%%), "
                "loop stack %u bytes never used (of %u)\n",
                when, (unsigned)(ESP.getFreeHeap() >> 10), (unsigned)(ESP.getMinFreeHeap() >> 10),
                (unsigned)(ESP.getFreePsram() >> 10),
                (unsigned)((m.total_size - m.free_size) >> 10), (unsigned)(m.total_size >> 10),
                (unsigned)(m.max_used >> 10), (unsigned)m.frag_pct,
                (unsigned)uxTaskGetStackHighWaterMark(nullptr), (unsigned)CONFIG_ARDUINO_LOOP_STACK_SIZE);
}

// The AXS15231B panel needs full-frame updates, so LVGL runs in FULL render mode
// and we copy each finished frame into the driver's canvas, then flush once.
static void flush_cb(lv_display_t* d, const lv_area_t* a, uint8_t* px_map) {
  auto gfx = display.getCanvas();
  gfx->draw16bitRGBBitmap(a->x1, a->y1, (uint16_t*)px_map,
                          lv_area_get_width(a), lv_area_get_height(a));
  if (lv_display_flush_is_last(d)) display.flush();
  lv_display_flush_ready(d);
}

// The controller drops out for a read or two mid-press; unfiltered, one tap clicked twice.
static TouchFilter g_touch_filter;

static void touch_cb(lv_indev_t*, lv_indev_data_t* data) {
  TouchPoint p;
  bool raw = touch.read(p);
  int x, y;
  bool down = g_touch_filter.update(raw, raw ? p.x : 0, raw ? p.y : 0, millis(), &x, &y);
  data->state = down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
  data->point.x = x;
  data->point.y = y;
}

// The build stamp: when this file was compiled. arduino-cli regenerates the sketch's
// .ino.cpp on every build, so this file, unlike the others, is always recompiled and the
// stamp is always this build's. It's only a label: the image's id (/api/status
// firmware_id, its appended SHA-256) is what tells builds apart (issue #37).
const char* local_build() { return __DATE__ " " __TIME__; }

void setup() {
  Serial.begin(115200);
  delay(1000);   // let USB CDC enumerate so the boot log isn't lost
  Serial.printf("\n[sys] Aquarium HQ starting (reset: %s, built " __DATE__ " " __TIME__ ")\n", reset_reason());
  if (!psramFound()) Serial.println("PSRAM not found: set Tools > PSRAM to OPI PSRAM");

  if (!display.begin()) { Serial.println("Display init failed"); while (1) delay(1000); }
  touch.begin();
  display.backlightOn();

  lv_init();
  lv_tick_set_cb(tick_ms);

  const uint32_t w = display.width(), h = display.height();
  const size_t bytes = (size_t)w * h * 2;   // RGB565
  draw_buf = (uint8_t*)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
  if (!draw_buf) { Serial.println("Draw buffer alloc failed"); while (1) delay(1000); }

  lv_display_t* disp = lv_display_create(w, h);
  lv_display_set_color_format(disp, LV_COLOR_FORMAT_RGB565);
  lv_display_set_flush_cb(disp, flush_cb);
  lv_display_set_buffers(disp, draw_buf, NULL, bytes, LV_DISPLAY_RENDER_MODE_FULL);

  lv_indev_t* indev = lv_indev_create();
  lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(indev, touch_cb);

  ui_init();
  log_status("UI built");
  api_begin();
}

void loop() {
  static uint32_t last_status = 0;
  if (millis() - last_status > 60000) {
    last_status = millis();
    log_status("status");
  }
  lv_timer_handler();
  delay(5);
}
