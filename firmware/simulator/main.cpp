// Aquarium HQ UI simulator: runs firmware/aquarium_hq_screen/ui.cpp in an SDL
// window the size of the panel (320x480 portrait). The mouse is the touchscreen.
//
// Environment:
//   AQUARIUM_SCENARIO   ok | warning | alert | empty | offline | storagefail | noclock | setup | probe |
//                       probemissing | updating  (see sim_api.cpp)
//   AQUARIUM_PROBE=1    a fake temperature probe (see sim_api.cpp)
//   AQUARIUM_PASSWORD   a device password, set at start (8-64 characters)
//   AQUARIUM_UPDATE_ROLLBACK=1  after a firmware update, come back with the old build
//   AQUARIUM_CARD       a folder standing in for a microSD card in the slot (card.h)
//   AQUARIUM_HTTP_PORT  phone page / API port (default 8080, 0 = off)
//   AQUARIUM_SCREEN     home (default) | trends | log | settings | buddy   - screen to open on
//                       (buddy: the fish buddy, opened by tapping the fish on Home)
//   AQUARIUM_KID_PIN    kid mode on at start, with this PIN (4 digits)
//   AQUARIUM_TANK_NAME, AQUARIUM_FISH_NAME  the names until a phone changes them (defaults:
//                       "Betta tank", "Bubbles")
//   AQUARIUM_PROBE_PIN  the probe's pin until a phone changes it (the fake probe is on 17,
//                       the default with one; -1: none)
//   AQUARIUM_SCREENSHOT path.png | path.bmp    - render, save the frame, and exit
//   AQUARIUM_GOLDEN     golden.png             - then compare it pixel for pixel: exit 3 if any
//                                                 pixel differs (writes path-diff.png), 4 if the
//                                                 golden is missing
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
#define LODEPNG_NO_COMPILE_CPP   // LVGL builds lodepng as C: only its C API exists
#include "src/libs/lodepng/lodepng.h"
#include <strings.h>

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

// Opens the fish buddy by clicking the fish on Home: the temperature card's last child
// (the card is Home's second child, after the title row).
static void open_buddy() {
  lv_obj_t* hero = lv_obj_get_child(lv_screen_active(), 1);
  lv_obj_t* fish = hero ? lv_obj_get_child(hero, -1) : NULL;
  if (fish) lv_obj_send_event(fish, LV_EVENT_CLICKED, NULL);
  else fprintf(stderr, "Could not find the fish on Home\n");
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
  if (s.compare(0, 7, "remove:") == 0) {   // as the phone's Remove, on every reading of a metric
    if (sim_api_remove_metric(s.c_str() + 7) > 0) return true;
    fprintf(stderr, "Remove '%s': no such metric, or none of its readings\n", s.c_str() + 7);
    return false;
  }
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

// The active screen as RGBA pixels (top row first), with LVGL's top layer (the firmware
// update overlay) blended over it, as the panel shows them.
struct Frame {
  uint32_t w = 0, h = 0;
  std::vector<uint8_t> rgba;
};

static bool capture(Frame* f) {
  lv_draw_buf_t* buf = lv_snapshot_take(lv_screen_active(), LV_COLOR_FORMAT_ARGB8888);
  if (!buf) return false;
  f->w = buf->header.w;
  f->h = buf->header.h;
  f->rgba.resize((size_t)f->w * f->h * 4);
  for (uint32_t y = 0; y < f->h; y++)
    for (uint32_t x = 0; x < f->w; x++) {
      const uint8_t* p = buf->data + y * buf->header.stride + x * 4;   // B G R A
      uint8_t* q = &f->rgba[((size_t)y * f->w + x) * 4];
      q[0] = p[2]; q[1] = p[1]; q[2] = p[0]; q[3] = p[3];
    }
  lv_draw_buf_destroy(buf);
  lv_obj_t* top = lv_layer_top();
  bool shown = false;
  for (uint32_t i = 0; i < lv_obj_get_child_count(top); i++)
    if (!lv_obj_has_flag(lv_obj_get_child(top, i), LV_OBJ_FLAG_HIDDEN)) shown = true;
  if (!shown) return true;
  lv_draw_buf_t* over = lv_snapshot_take(top, LV_COLOR_FORMAT_ARGB8888);
  if (!over) return false;
  for (uint32_t y = 0; y < f->h && y < over->header.h; y++)
    for (uint32_t x = 0; x < f->w && x < over->header.w; x++) {
      const uint8_t* p = over->data + y * over->header.stride + x * 4;   // B G R A
      uint8_t* q = &f->rgba[((size_t)y * f->w + x) * 4];
      unsigned a = p[3];
      q[0] = (uint8_t)((p[2] * a + q[0] * (255 - a)) / 255);
      q[1] = (uint8_t)((p[1] * a + q[1] * (255 - a)) / 255);
      q[2] = (uint8_t)((p[0] * a + q[2] * (255 - a)) / 255);
    }
  lv_draw_buf_destroy(over);
  return true;
}

static bool write_file(const char* path, const void* data, size_t n) {
  FILE* f = fopen(path, "wb");
  if (!f) return false;
  bool ok = fwrite(data, 1, n, f) == n;
  return fclose(f) == 0 && ok;
}

static bool read_file(const char* path, std::vector<uint8_t>* out) {
  FILE* f = fopen(path, "rb");
  if (!f) return false;
  uint8_t buf[65536];
  size_t n;
  out->clear();
  while ((n = fread(buf, 1, sizeof buf, f)) > 0) out->insert(out->end(), buf, buf + n);
  fclose(f);
  return true;
}

static bool ends_with(const char* s, const char* suffix) {
  size_t a = strlen(s), b = strlen(suffix);
  return a >= b && !strcasecmp(s + a - b, suffix);
}

// 32-bit BMP (BGRA, top-down rows).
static bool save_bmp(const char* path, const Frame& fr) {
  const uint32_t data = fr.w * fr.h * 4, file = 54 + data;
  std::vector<uint8_t> out(54 + data);
  uint8_t* hdr = out.data();
  auto put32 = [&](int off, uint32_t v) { memcpy(hdr + off, &v, 4); };
  hdr[0] = 'B'; hdr[1] = 'M';
  put32(2, file);  put32(10, 54);  put32(14, 40);
  put32(18, fr.w); put32(22, (uint32_t)-(int32_t)fr.h);   // negative height = top-down rows
  hdr[26] = 1;     hdr[28] = 32;   put32(34, data);
  for (size_t i = 0; i < (size_t)fr.w * fr.h; i++) {
    const uint8_t* p = &fr.rgba[i * 4];
    uint8_t* q = hdr + 54 + i * 4;
    q[0] = p[2]; q[1] = p[1]; q[2] = p[0]; q[3] = p[3];
  }
  return write_file(path, out.data(), out.size());
}

// PNG through the lodepng that LVGL bundles (LV_USE_LODEPNG; it allocates with lv_malloc).
static bool save_png(const char* path, const Frame& fr) {
  unsigned char* png = nullptr;
  size_t n = 0;
  bool ok = lodepng_encode32(&png, &n, fr.rgba.data(), fr.w, fr.h) == 0 && write_file(path, png, n);
  lv_free(png);
  return ok;
}

static bool save_frame(const char* path, const Frame& fr) {
  return ends_with(path, ".bmp") ? save_bmp(path, fr) : save_png(path, fr);
}

// Compares the frame with a golden PNG, pixel for pixel (frames repeat exactly, on macOS
// and Linux alike, so no tolerance). On a mismatch, writes <shot>-diff.png: changed pixels
// red, the rest dimmed. Returns 0 same, 3 different, 4 golden missing or unreadable.
static int compare_golden(const char* golden, const Frame& fr, const char* shot) {
  std::vector<uint8_t> file;
  if (!read_file(golden, &file)) {
    fprintf(stderr, "No golden image %s (UPDATE_GOLDENS=1 smoke.sh writes it)\n", golden);
    return 4;
  }
  // LVGL's lodepng returns an lv_draw_buf_t (RGBA rows, stride 4*w) cast to unsigned char*.
  unsigned char* out = nullptr;
  unsigned w = 0, h = 0;
  if (lodepng_decode32(&out, &w, &h, file.data(), file.size()) != 0 || !out) {
    fprintf(stderr, "Golden image %s isn't a readable PNG\n", golden);
    if (out) lv_draw_buf_destroy((lv_draw_buf_t*)out);
    return 4;
  }
  lv_draw_buf_t* gbuf = (lv_draw_buf_t*)out;
  const uint8_t* img = gbuf->data;
  if (w != fr.w || h != fr.h) {
    fprintf(stderr, "Golden image %s is %ux%u, the frame is %ux%u\n", golden, w, h, fr.w, fr.h);
    lv_draw_buf_destroy(gbuf);
    return 3;
  }
  Frame d = fr;
  size_t changed = 0;
  uint32_t x0 = w, y0 = h, x1 = 0, y1 = 0;
  for (uint32_t y = 0; y < h; y++)
    for (uint32_t x = 0; x < w; x++) {
      size_t i = ((size_t)y * w + x) * 4;
      uint8_t* q = &d.rgba[i];
      if (memcmp(img + i, &fr.rgba[i], 4) != 0) {
        changed++;
        if (x < x0) x0 = x;
        if (y < y0) y0 = y;
        if (x > x1) x1 = x;
        if (y > y1) y1 = y;
        q[0] = 255; q[1] = 0; q[2] = 0; q[3] = 255;
      } else {
        uint8_t g = (uint8_t)((q[0] + q[1] + q[2]) / 9);
        q[0] = q[1] = q[2] = g; q[3] = 255;
      }
    }
  lv_draw_buf_destroy(gbuf);
  if (!changed) return 0;
  std::string diff = shot;
  size_t dot = diff.find_last_of('.');
  diff = (dot == std::string::npos ? diff : diff.substr(0, dot)) + "-diff.png";
  bool saved = save_png(diff.c_str(), d);
  fprintf(stderr, "%zu pixels differ from %s (x %u-%u, y %u-%u)%s%s\n", changed, golden, x0, x1, y0, y1,
          saved ? "; diff: " : "", saved ? diff.c_str() : "");
  return 3;
}

// LVGL's memory, as the board's "[sys] status: ... LVGL" line counts it.
struct LvglMem { size_t now, peak; };
static LvglMem lvgl_mem() {
  lv_mem_monitor_t m;
  lv_mem_monitor(&m);
  return {m.total_size - m.free_size, m.max_used};
}

int main(int, char**) {
  // Line by line even into a file or pipe: smoke.sh reads "[sim] phone page: ..." while it
  // runs, and the e2e tests read the log.
  setvbuf(stdout, nullptr, _IOLBF, 0);
  const char* shot = getenv("AQUARIUM_SCREENSHOT");
  g_virtual = shot && *shot;

  lv_init();
  lv_display_t* disp = lv_sdl_window_create(W, H);
  lv_tick_set_cb(tick_cb);   // after the window: the SDL driver installs SDL_GetTicks itself
  lv_sdl_window_set_title(disp, "Aquarium HQ (simulator)");
  lv_sdl_mouse_create();
  const size_t window_mem = lvgl_mem().now;   // the SDL window's own, not on the board

  ui_init();
  api_begin();

  const char* screen = getenv("AQUARIUM_SCREEN");
  if (screen && !strcmp(screen, "log")) open_tab(2);
  else if (screen && !strcmp(screen, "settings")) open_tab(3);
  else if (screen && !strcmp(screen, "trends")) open_tab(1);
  else if (screen && !strcmp(screen, "buddy")) open_buddy();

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
      // Before capture(): the screenshot itself takes far more than the UI.
      printf("[sim] LVGL memory: peak %zu bytes\n", lvgl_mem().peak - window_mem);
      Frame fr;
      bool ok = capture(&fr) && save_frame(shot, fr);
      fprintf(ok ? stdout : stderr, ok ? "Saved %s\n" : "Failed to save %s\n", shot);
      if (!ok) return 1;
      const char* golden = getenv("AQUARIUM_GOLDEN");
      return golden && *golden ? compare_golden(golden, fr, shot) : 0;
    }
    if (g_virtual) g_vtick += TICK_MS;
    else SDL_Delay(idle < 5 ? idle : 5);
  }
}
