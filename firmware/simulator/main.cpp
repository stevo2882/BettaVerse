// Aquarium HQ UI simulator: runs firmware/aquarium_hq_screen/ui.cpp in an SDL
// window the size of the panel (320x480 portrait). The mouse is the touchscreen.
//
// Environment:
//   AQUARIUM_SCENARIO   ok | warning | alert | empty | offline | storagefail | noclock | setup  (see sim_api.cpp)
//   AQUARIUM_HTTP_PORT  phone page / API port (default 8080, 0 = off)
//   AQUARIUM_SCREEN     home (default) | log   - screen to open on
//   AQUARIUM_SCREENSHOT path.bmp               - render, save the frame, and exit
#include <lvgl.h>
#include <SDL2/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "api.h"
#include "ui.h"
#include "sim_http.h"

static const int W = 320, H = 480;

static uint32_t tick_cb() { return SDL_GetTicks(); }

// Opens the Log screen by clicking its nav button, the same path a tap takes.
// The nav bar is the Home screen's last child; Log is its third button.
static void open_log() {
  lv_obj_t* home = lv_screen_active();
  lv_obj_t* nav = lv_obj_get_child(home, -1);
  lv_obj_t* log_btn = nav ? lv_obj_get_child(nav, 2) : NULL;
  if (log_btn) lv_obj_send_event(log_btn, LV_EVENT_CLICKED, NULL);
  else fprintf(stderr, "Could not find the Log nav button\n");
}

static bool save_bmp(const char* path) {
  lv_draw_buf_t* buf = lv_snapshot_take(lv_screen_active(), LV_COLOR_FORMAT_ARGB8888);
  if (!buf) return false;
  FILE* f = fopen(path, "wb");
  if (!f) { lv_draw_buf_destroy(buf); return false; }
  const uint32_t w = buf->header.w, h = buf->header.h, stride = buf->header.stride;
  const uint32_t data = w * h * 4, file = 54 + data;
  uint8_t hdr[54] = {'B', 'M'};
  auto put32 = [&](int off, uint32_t v) { memcpy(hdr + off, &v, 4); };
  put32(2, file);  put32(10, 54);  put32(14, 40);
  put32(18, w);    put32(22, (uint32_t)-(int32_t)h);   // negative height = top-down rows
  hdr[26] = 1;     hdr[28] = 32;   put32(34, data);
  fwrite(hdr, 1, sizeof hdr, f);
  for (uint32_t y = 0; y < h; y++) fwrite(buf->data + y * stride, 1, w * 4, f);  // BGRA, as BMP wants
  fclose(f);
  lv_draw_buf_destroy(buf);
  return true;
}

int main(int, char**) {
  lv_init();
  lv_tick_set_cb(tick_cb);

  lv_display_t* disp = lv_sdl_window_create(W, H);
  lv_sdl_window_set_title(disp, "Aquarium HQ (simulator)");
  lv_sdl_mouse_create();

  ui_init();
  api_begin();

  const char* screen = getenv("AQUARIUM_SCREEN");
  if (screen && !strcmp(screen, "log")) open_log();

  const char* shot = getenv("AQUARIUM_SCREENSHOT");
  uint32_t start = SDL_GetTicks();

  for (;;) {
    uint32_t idle = lv_timer_handler();
    sim_api_poll();   // phone page / API requests
    if (shot && SDL_GetTicks() - start > 1500) {   // past the first 1 s refresh tick
      bool ok = save_bmp(shot);
      fprintf(ok ? stdout : stderr, ok ? "Saved %s\n" : "Failed to save %s\n", shot);
      return ok ? 0 : 1;
    }
    SDL_Delay(idle < 5 ? idle : 5);
  }
}
