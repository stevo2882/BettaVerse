// Aquarium HQ UI simulator: runs firmware/aquarium_hq_screen/ui.cpp in an SDL
// window the size of the panel (320x480 portrait). The mouse is the touchscreen.
//
// Environment:
//   AQUARIUM_SCENARIO   ok | warning | alert | empty | offline | storagefail | noclock | setup  (see sim_api.cpp)
//   AQUARIUM_HTTP_PORT  phone page / API port (default 8080, 0 = off)
//   AQUARIUM_SCREEN     home (default) | trends | log | settings   - screen to open on
//   AQUARIUM_SCREENSHOT path.bmp               - render, save the frame, and exit
//   AQUARIUM_TAPS       "Fed;wait;Undo"        - steps before the screenshot, 300 ms apart:
//                         a button's text (its label, icon left out), "x,y" (a point), or
//                         "wait" (do nothing for one step). A text that matches no visible,
//                         enabled button (or more than one) is an error: exit code 2.
//   AQUARIUM_NOW        epoch seconds          - fixed clock (and boot id), see sim_api.cpp
//   AQUARIUM_BOOT_ID    number                 - fixed boot id
//
// Screenshot mode runs on virtual time: each loop step advances LVGL's clock by exactly
// TICK_MS, with no waiting, so taps, saves (~300 ms) and the capture land on the same
// frame on any machine. With AQUARIUM_NOW and a scenario, the same settings give the
// same image byte for byte.
#include <lvgl.h>
#include <SDL2/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>
#include "api.h"
#include "ui.h"
#include "sim_http.h"

static const int W = 320, H = 480;
static const uint32_t TICK_MS = 5;        // virtual time per loop step (screenshot mode)
static const uint32_t STEP_MS = 300;      // between AQUARIUM_TAPS steps
static const uint32_t SETTLE_MS = 1500;   // after the last step, before the screenshot

static bool     g_virtual = false;
static uint32_t g_vtick = 0;

static uint32_t tick_cb() { return g_virtual ? g_vtick : SDL_GetTicks(); }

// Opens a tab by clicking its nav button, the same path a tap takes. The nav bar is
// the Home screen's last child; its buttons are Home, Trends, Log, Settings.
static void open_tab(int index) {
  lv_obj_t* home = lv_screen_active();
  lv_obj_t* nav = lv_obj_get_child(home, -1);
  lv_obj_t* btn = nav ? lv_obj_get_child(nav, index) : NULL;
  if (btn) lv_obj_send_event(btn, LV_EVENT_CLICKED, NULL);
  else fprintf(stderr, "Could not find nav button %d\n", index);
}

static bool visible(lv_obj_t* o) {
  for (; o; o = lv_obj_get_parent(o))
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return false;
  return true;
}

// Label text without LV_SYMBOL_* icons (private-use UTF-8, lead byte 0xEE/0xEF) and
// without surrounding spaces: LV_SYMBOL_LOOP " Undo" -> "Undo".
static std::string plain(const char* s) {
  std::string out;
  for (const unsigned char* p = (const unsigned char*)s; *p;) {
    if ((*p == 0xEE || *p == 0xEF) && p[1] && p[2]) { p += 3; continue; }
    out += (char)*p++;
  }
  size_t a = out.find_first_not_of(' '), b = out.find_last_not_of(' ');
  return a == std::string::npos ? "" : out.substr(a, b - a + 1);
}

// Clickable objects on the active screen showing a label with exactly this text.
static void find_buttons(lv_obj_t* o, const std::string& name, std::vector<lv_obj_t*>* hits) {
  uint32_t n = lv_obj_get_child_count(o);
  for (uint32_t i = 0; i < n; i++) {
    lv_obj_t* c = lv_obj_get_child(o, i);
    if (lv_obj_check_type(c, &lv_label_class) && visible(c) && plain(lv_label_get_text(c)) == name) {
      lv_obj_t* t = lv_obj_get_parent(c);
      while (t && !lv_obj_has_flag(t, LV_OBJ_FLAG_CLICKABLE)) t = lv_obj_get_parent(t);
      if (t && t != lv_screen_active()) hits->push_back(t);
    }
    find_buttons(c, name, hits);
  }
}

// One AQUARIUM_TAPS step. False (with a message) if it can't be done.
static bool step(const std::string& s) {
  if (s == "wait" || s.empty()) return true;
  int x, y;
  char end;
  if (sscanf(s.c_str(), "%d,%d%c", &x, &y, &end) == 2) {   // a point, as a click would
    lv_point_t p = {x, y};
    lv_obj_t* o = lv_indev_search_obj(lv_screen_active(), &p);
    while (o && !lv_obj_has_flag(o, LV_OBJ_FLAG_CLICKABLE)) o = lv_obj_get_parent(o);
    if (!o) { fprintf(stderr, "Nothing to tap at %d,%d\n", x, y); return false; }
    lv_obj_send_event(o, LV_EVENT_CLICKED, NULL);
    return true;
  }
  std::vector<lv_obj_t*> hits;
  find_buttons(lv_screen_active(), s, &hits);
  if (hits.size() != 1) {
    fprintf(stderr, "Tap '%s': %s on this screen\n", s.c_str(),
            hits.empty() ? "no visible button shows that text" : "more than one button shows that text");
    return false;
  }
  if (lv_obj_has_state(hits[0], LV_STATE_DISABLED)) {
    fprintf(stderr, "Tap '%s': the button is disabled\n", s.c_str());
    return false;
  }
  lv_obj_send_event(hits[0], LV_EVENT_CLICKED, NULL);
  return true;
}

static std::vector<std::string> split_steps(const char* s) {
  std::vector<std::string> out;
  if (!s || !*s) return out;
  std::string cur;
  for (; ; s++) {
    if (*s == ';' || !*s) { out.push_back(cur); cur.clear(); if (!*s) break; }
    else cur += *s;
  }
  return out;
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
  const char* shot = getenv("AQUARIUM_SCREENSHOT");
  g_virtual = shot && *shot;

  lv_init();
  lv_display_t* disp = lv_sdl_window_create(W, H);
  lv_tick_set_cb(tick_cb);   // after the window: the SDL driver installs SDL_GetTicks itself
  lv_sdl_window_set_title(disp, "Aquarium HQ (simulator)");
  lv_sdl_mouse_create();

  ui_init();
  api_begin();

  const char* screen = getenv("AQUARIUM_SCREEN");
  if (screen && !strcmp(screen, "log")) open_tab(2);
  else if (screen && !strcmp(screen, "settings")) open_tab(3);
  else if (screen && !strcmp(screen, "trends")) open_tab(1);

  const std::vector<std::string> steps = split_steps(getenv("AQUARIUM_TAPS"));
  const uint32_t start = tick_cb();
  const uint32_t shot_at = STEP_MS * (uint32_t)steps.size() + SETTLE_MS;   // after the last step
  size_t done = 0;

  for (;;) {
    uint32_t idle = lv_timer_handler();
    sim_api_poll();   // phone page / API requests
    uint32_t t = tick_cb() - start;
    if (done < steps.size() && t >= STEP_MS * (uint32_t)(done + 1)) {
      if (!step(steps[done])) return 2;
      done++;
    }
    if (shot && t >= shot_at) {
      bool ok = save_bmp(shot);
      fprintf(ok ? stdout : stderr, ok ? "Saved %s\n" : "Failed to save %s\n", shot);
      return ok ? 0 : 1;
    }
    if (g_virtual) g_vtick += TICK_MS;
    else SDL_Delay(idle < 5 ? idle : 5);
  }
}
