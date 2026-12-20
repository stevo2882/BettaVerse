/* LVGL config for the Guition JC3248W535 board (LVGL 9.2.x).
 * tools/build.sh copies this to libraries/lv_conf.h. For the Arduino IDE, copy it
 * yourself to <Arduino sketchbook>/libraries/lv_conf.h (next to the lvgl/ folder).
 * Anything not set here uses LVGL's defaults (lv_conf_internal.h).
 * The simulator has its own config in simulator/lv_conf.h; keep them separate. */
#if 1
#ifndef LV_CONF_H
#define LV_CONF_H

#define LV_COLOR_DEPTH 16          /* RGB565, what the panel takes */

/* LVGL heap, in PSRAM (megabytes free there; internal RAM is for Wi-Fi and the tasks).
 * LVGL halts when it runs out, and the default 64 KB was nearly full: 54 of 56 KB usable
 * at its peak on the board (2026-12), without opening Trends. The simulator's smoke.sh
 * reads LV_MEM_SIZE and fails when a screen's peak passes 3/4 of it. */
#define LV_MEM_SIZE (256 * 1024U)
#define LV_MEM_POOL_INCLUDE <esp32-hal-psram.h>
#define LV_MEM_POOL_ALLOC ps_malloc

#define LV_USE_OS LV_OS_NONE       /* LVGL only runs on the Arduino loop task */
#define LV_DEF_REFR_PERIOD 33

/* Fonts used by ui.cpp. Keep in sync with simulator/lv_conf.h. */
#define LV_FONT_MONTSERRAT_12 1
#define LV_FONT_MONTSERRAT_14 1
#define LV_FONT_MONTSERRAT_16 1
#define LV_FONT_MONTSERRAT_24 1
#define LV_FONT_MONTSERRAT_48 1
#define LV_FONT_DEFAULT &lv_font_montserrat_14

#define LV_USE_LOG 1
#define LV_LOG_LEVEL LV_LOG_LEVEL_WARN
#define LV_LOG_PRINTF 1

#define LV_BUILD_EXAMPLES 0

#endif /* LV_CONF_H */
#endif
