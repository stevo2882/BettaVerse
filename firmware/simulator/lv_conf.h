/* Simulator-only LVGL config. The board's lv_conf.h lives in the Arduino
 * libraries/ folder (16-bit colour); don't copy this one there.
 * Anything not set here falls back to LVGL's defaults (lv_conf_internal.h). */
#if 1
#ifndef LV_CONF_H
#define LV_CONF_H

#define LV_COLOR_DEPTH 32

/* LVGL's own allocator, as on the board, so main.cpp can report how much the UI uses
 * (smoke.sh checks it fits the board's pool). The pool is far bigger than the board's: it
 * also holds the SDL window's frame and the screenshots. */
#define LV_USE_STDLIB_MALLOC  LV_STDLIB_BUILTIN
#define LV_MEM_SIZE (32 * 1024 * 1024U)
#define LV_USE_STDLIB_STRING  LV_STDLIB_CLIB
#define LV_USE_STDLIB_SPRINTF LV_STDLIB_CLIB

#define LV_USE_OS LV_OS_NONE
#define LV_DEF_REFR_PERIOD 33

/* Same font set as the board. */
#define LV_FONT_MONTSERRAT_12 1
#define LV_FONT_MONTSERRAT_14 1
#define LV_FONT_MONTSERRAT_16 1
#define LV_FONT_MONTSERRAT_24 1
#define LV_FONT_MONTSERRAT_48 1
#define LV_FONT_DEFAULT &lv_font_montserrat_14

/* SDL window + mouse, rendering whole frames like the panel does. */
#define LV_USE_SDL 1
#define LV_SDL_INCLUDE_PATH <SDL2/SDL.h>
#define LV_SDL_RENDER_MODE LV_DISPLAY_RENDER_MODE_FULL
#define LV_SDL_BUF_COUNT 1
#define LV_SDL_FULLSCREEN 0
#define LV_SDL_DIRECT_EXIT 1

/* For AQUARIUM_SCREENSHOT. */
#define LV_USE_SNAPSHOT 1
#define LV_USE_LODEPNG 1      // PNG screenshots and golden-image compares (main.cpp); simulator only

#define LV_USE_LOG 1
#define LV_LOG_LEVEL LV_LOG_LEVEL_WARN
#define LV_LOG_PRINTF 1

#define LV_BUILD_EXAMPLES 0

#endif /* LV_CONF_H */
#endif
