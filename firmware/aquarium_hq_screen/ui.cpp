#include "ui.h"
#include "api.h"
#include "buddy.h"
#include "kidlock.h"
#include "metrics.h"
#include <lvgl.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define C_BG      lv_color_hex(0x0f1720)
#define C_CARD    lv_color_hex(0x18222d)
#define C_TRACK   lv_color_hex(0x2a3744)
#define C_CHIP    lv_color_hex(0x243241)
#define C_TEXT    lv_color_hex(0xe6edf3)
#define C_MUTED   lv_color_hex(0x8b98a5)
#define C_OK      lv_color_hex(0x7ee2a0)
#define C_WARN    lv_color_hex(0xf0b84a)
#define C_ALERT   lv_color_hex(0xf06a6a)
#define C_ACCENT  lv_color_hex(0x3b78d8)
#define C_WARN_BORDER  lv_color_hex(0x6b4e16)
#define C_ALERT_BORDER lv_color_hex(0x7a2e2e)

static lv_obj_t *g_home, *g_log, *g_settings, *g_trends;

// ---------- small helpers ----------
static lv_obj_t* make_label(lv_obj_t* parent, const char* txt, const lv_font_t* font, lv_color_t color) {
  lv_obj_t* l = lv_label_create(parent);
  lv_label_set_text(l, txt);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, color, 0);
  return l;
}

static lv_obj_t* make_row(lv_obj_t* parent, int h) {
  lv_obj_t* r = lv_obj_create(parent);
  lv_obj_remove_style_all(r);
  lv_obj_remove_flag(r, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(r, LV_PCT(100), h);
  lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  return r;
}

static lv_obj_t* make_card(lv_obj_t* parent, int w, int h, int pad) {
  lv_obj_t* c = lv_obj_create(parent);
  lv_obj_remove_style_all(c);
  lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(c, w, h);
  lv_obj_set_style_bg_color(c, C_CARD, 0);
  lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(c, 10, 0);
  lv_obj_set_style_pad_all(c, pad, 0);
  lv_obj_set_style_border_color(c, C_CARD, 0);
  lv_obj_set_style_border_width(c, 1, 0);
  lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
  return c;
}

static lv_obj_t* make_screen() {
  lv_obj_t* s = lv_obj_create(NULL);
  lv_obj_remove_flag(s, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_color(s, C_BG, 0);
  lv_obj_set_style_bg_opa(s, LV_OPA_COVER, 0);
  lv_obj_set_style_pad_all(s, 8, 0);
  lv_obj_set_style_pad_row(s, 8, 0);
  lv_obj_set_flex_flow(s, LV_FLEX_FLOW_COLUMN);
  return s;
}

static lv_obj_t* make_button(lv_obj_t* parent, const char* txt, const lv_font_t* font,
                             lv_color_t bg, lv_color_t fg, int w, int h) {
  lv_obj_t* b = lv_button_create(parent);
  lv_obj_set_size(b, w, h);
  lv_obj_set_style_bg_color(b, bg, 0);
  lv_obj_set_style_radius(b, 10, 0);
  lv_obj_set_style_shadow_width(b, 0, 0);
  lv_obj_t* l = make_label(b, txt, font, fg);
  lv_obj_center(l);
  return b;
}

static void fmt_age(char* out, size_t n, uint32_t s) {
  if (s < 60)         snprintf(out, n, "%u s", (unsigned)s);
  else if (s < 3600)  snprintf(out, n, "%u min", (unsigned)(s / 60));
  else if (s < 86400) snprintf(out, n, "%u h", (unsigned)(s / 3600));
  else                snprintf(out, n, "%u d", (unsigned)(s / 86400));
}

// Last care event for Home: "3 d ago", "none", or "before restart" (no clock then).
static void fmt_last(char* out, size_t n, int32_t age_s, bool known, uint32_t extra) {
  if (age_s < 0) { snprintf(out, n, "none"); return; }
  if (!known)    { snprintf(out, n, "before restart"); return; }
  char age[16];
  fmt_age(age, sizeof age, (uint32_t)age_s + extra);
  snprintf(out, n, "%s ago", age);
}

static void status_look(const char* st, lv_color_t* col, const char** txt) {
  if (!strcmp(st, "ok"))           { *col = C_OK;    *txt = LV_SYMBOL_OK " OK"; }
  else if (!strcmp(st, "warning")) { *col = C_WARN;  *txt = LV_SYMBOL_WARNING " Warning"; }
  else if (!strcmp(st, "alert"))   { *col = C_ALERT; *txt = LV_SYMBOL_WARNING " Alert"; }
  else                             { *col = C_MUTED; *txt = "No data"; }
}

// ---------- fish buddy: drawing ----------
// The betta is drawn with shapes (no image files), at any size: on Home, small in the
// temperature card, and big on its own screen. Units: a 100 x 62 box, head on the left.
// Static: the face changes with the mood (buddy.h), nothing moves.
#define C_FISH_BODY     lv_color_hex(0x3b78d8)
#define C_FISH_FIN      lv_color_hex(0xd8508f)
#define C_FISH_FIN2     lv_color_hex(0xf28bbd)
#define C_FISH_PALE     lv_color_hex(0x7d8ea3)
#define C_FISH_PALEFIN  lv_color_hex(0xa3889a)
#define C_FISH_PALEFIN2 lv_color_hex(0xbfa9b6)
#define C_FISH_INK      lv_color_hex(0x0f1720)
#define C_FISH_EYE      lv_color_hex(0xffffff)
#define C_FISH_FOOD     lv_color_hex(0xc08a4a)
#define C_FISH_BUBBLE   lv_color_hex(0x9fd3ff)

struct FishPen { lv_layer_t* layer; float x0, y0, s; };
static int32_t fx(const FishPen& p, float u) { return (int32_t)lroundf(p.x0 + u * p.s); }
static int32_t fy(const FishPen& p, float v) { return (int32_t)lroundf(p.y0 + v * p.s); }
static int32_t fw(const FishPen& p, float w) {
  int32_t r = (int32_t)lroundf(w * p.s);
  return r < 1 ? 1 : r;
}

static void fish_tri(const FishPen& p, lv_color_t c, float ax, float ay, float bx, float by, float cx, float cy) {
  lv_draw_triangle_dsc_t d;
  lv_draw_triangle_dsc_init(&d);
  d.bg_color = c;
  d.bg_opa = LV_OPA_COVER;
  d.p[0].x = fx(p, ax); d.p[0].y = fy(p, ay);
  d.p[1].x = fx(p, bx); d.p[1].y = fy(p, by);
  d.p[2].x = fx(p, cx); d.p[2].y = fy(p, cy);
  lv_draw_triangle(p.layer, &d);
}

// An oval (a pill when it's long), filled, or just an outline (ring > 0).
static void fish_oval(const FishPen& p, lv_color_t c, float cx, float cy, float rx, float ry, float ring = 0) {
  lv_draw_rect_dsc_t d;
  lv_draw_rect_dsc_init(&d);
  d.radius = LV_RADIUS_CIRCLE;
  if (ring > 0) {
    d.bg_opa = LV_OPA_TRANSP;
    d.border_color = c;
    d.border_width = fw(p, ring);
    d.border_opa = LV_OPA_COVER;
  } else {
    d.bg_color = c;
    d.bg_opa = LV_OPA_COVER;
  }
  lv_area_t a = {fx(p, cx - rx), fy(p, cy - ry), fx(p, cx + rx), fy(p, cy + ry)};
  lv_draw_rect(p.layer, &d, &a);
}

static void fish_box(const FishPen& p, lv_color_t c, float x1, float y1, float x2, float y2) {
  lv_draw_rect_dsc_t d;
  lv_draw_rect_dsc_init(&d);
  d.bg_color = c;
  d.bg_opa = LV_OPA_COVER;
  lv_area_t a = {fx(p, x1), fy(p, y1), fx(p, x2), fy(p, y2)};
  lv_draw_rect(p.layer, &d, &a);
}

// An arc around (cx, cy): angles in degrees, 0 to the right, 90 down.
static void fish_arc(const FishPen& p, lv_color_t c, float cx, float cy, float r, int a0, int a1, float w) {
  lv_draw_arc_dsc_t d;
  lv_draw_arc_dsc_init(&d);
  d.color = c;
  d.width = fw(p, w);
  d.rounded = 1;
  d.center.x = fx(p, cx);
  d.center.y = fy(p, cy);
  d.radius = (uint16_t)fw(p, r);
  d.start_angle = a0;
  d.end_angle = a1;
  lv_draw_arc(p.layer, &d);
}

static void fish_line(const FishPen& p, lv_color_t c, float x1, float y1, float x2, float y2, float w) {
  lv_draw_line_dsc_t d;
  lv_draw_line_dsc_init(&d);
  d.color = c;
  d.width = fw(p, w);
  d.round_start = d.round_end = 1;
  d.p1.x = fx(p, x1); d.p1.y = fy(p, y1);
  d.p2.x = fx(p, x2); d.p2.y = fy(p, y2);
  lv_draw_line(p.layer, &d);
}

static void fish_text(const FishPen& p, const char* txt, lv_color_t c, float x, float y) {
  lv_draw_label_dsc_t d;
  lv_draw_label_dsc_init(&d);
  d.text = txt;
  d.color = c;
  d.font = p.s >= 2 ? &lv_font_montserrat_24 : p.s >= 1.2f ? &lv_font_montserrat_16 : &lv_font_montserrat_12;
  int32_t h = lv_font_get_line_height(d.font);
  lv_area_t a = {fx(p, x), fy(p, y), fx(p, x) + h * 3, fy(p, y) + h};
  lv_draw_label(p.layer, &d, &a);
}

static void draw_fish(lv_layer_t* layer, const lv_area_t& area, Mood mood) {
  float w = (float)lv_area_get_width(&area), h = (float)lv_area_get_height(&area);
  FishPen p;
  p.layer = layer;
  p.s = w / 100.0f < h / 62.0f ? w / 100.0f : h / 62.0f;
  p.x0 = area.x1 + (w - 100.0f * p.s) / 2;
  p.y0 = area.y1 + (h - 62.0f * p.s) / 2 + 2 * p.s;   // units y -2..60

  bool pale = mood == MOOD_SICK;
  lv_color_t body = pale ? C_FISH_PALE : C_FISH_BODY;
  lv_color_t fin  = pale ? C_FISH_PALEFIN : C_FISH_FIN;
  lv_color_t fin2 = pale ? C_FISH_PALEFIN2 : C_FISH_FIN2;

  // Long flowing tail and fins, then the body over their roots.
  fish_tri(p, fin, 58, 30, 99, 0, 92, 30);
  fish_tri(p, fin, 58, 30, 92, 30, 99, 60);
  fish_tri(p, fin2, 60, 30, 90, 10, 88, 30);
  fish_tri(p, fin2, 60, 30, 88, 30, 90, 50);
  fish_tri(p, fin, 26, 20, 50, 1, 68, 26);
  fish_tri(p, fin, 28, 40, 58, 60, 70, 34);
  fish_oval(p, body, 30, 30, 24, 14);          // head and belly
  fish_tri(p, body, 36, 16.5f, 36, 43.5f, 70, 30);   // tapering to the tail

  // Eye
  if (mood == MOOD_SLEEPY) {
    fish_arc(p, C_FISH_INK, 23, 25, 4.5f, 20, 160, 1.6f);   // closed
  } else {
    fish_oval(p, C_FISH_EYE, 23, 26, 5.5f, 5.5f);
    fish_oval(p, C_FISH_INK, 22, 26.5f, 3, 3);
    if (pale) fish_box(p, body, 16, 19.5f, 30, 25.5f);       // droopy lid
    if (mood == MOOD_WORRIED) fish_line(p, C_FISH_INK, 17, 17.5f, 29, 19.5f, 1.6f);
  }

  // Mouth
  if (mood == MOOD_HUNGRY) {
    fish_oval(p, C_FISH_INK, 12.5f, 34, 3, 3.5f);   // open, waiting for food
    fish_oval(p, C_FISH_FOOD, 2.5f, 26, 2.2f, 2.2f);
    fish_oval(p, C_FISH_FOOD, 4, 41, 2, 2);
  } else if (mood == MOOD_SICK || mood == MOOD_WORRIED) {
    fish_arc(p, C_FISH_INK, 15, 39, 5, 215, 325, 1.6f);   // frown
  } else if (mood == MOOD_SLEEPY || mood == MOOD_CURIOUS) {
    fish_oval(p, C_FISH_INK, 13, 34, 1.8f, 1.8f);          // small "o"
  } else {
    fish_arc(p, C_FISH_INK, 15, 30, 5, 35, 145, 1.6f);     // smile
  }

  // Extras
  if (mood == MOOD_HAPPY) {
    fish_oval(p, C_FISH_BUBBLE, 7, 13, 2.6f, 2.6f, 0.8f);
    fish_oval(p, C_FISH_BUBBLE, 3, 4, 1.8f, 1.8f, 0.8f);
  } else if (mood == MOOD_SLEEPY) {
    fish_text(p, "z Z", C_TEXT, 4, 0);
  } else if (mood == MOOD_CURIOUS) {
    fish_text(p, "?", C_TEXT, 2, 2);
  }
}

static void fish_draw_cb(lv_event_t* e) {
  lv_obj_t* o = (lv_obj_t*)lv_event_get_current_target(e);
  lv_area_t a;
  lv_obj_get_coords(o, &a);
  draw_fish(lv_event_get_layer(e), a, (Mood)(intptr_t)lv_obj_get_user_data(o));
}

static lv_obj_t* make_fish(lv_obj_t* parent, int w, int h, Mood mood) {
  lv_obj_t* f = lv_obj_create(parent);
  lv_obj_remove_style_all(f);
  lv_obj_remove_flag(f, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(f, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_size(f, w, h);
  lv_obj_set_user_data(f, (void*)(intptr_t)mood);
  lv_obj_add_event_cb(f, fish_draw_cb, LV_EVENT_DRAW_MAIN, NULL);
  return f;
}

static void set_fish_mood(lv_obj_t* f, Mood m) {
  if ((Mood)(intptr_t)lv_obj_get_user_data(f) == m) return;
  lv_obj_set_user_data(f, (void*)(intptr_t)m);
  lv_obj_invalidate(f);
}

static lv_color_t mood_color(Mood m) {
  switch (m) {
    case MOOD_HAPPY:   return C_OK;
    case MOOD_WORRIED: return C_WARN;
    case MOOD_SICK:    return C_ALERT;
    case MOOD_HUNGRY:  return C_WARN;
    case MOOD_SLEEPY:  return lv_color_hex(0xa99cf0);
    case MOOD_CURIOUS: return C_TEXT;
  }
  return C_TEXT;
}

// ---------- Home ----------
struct Tile { lv_obj_t *box, *value, *status, *meta; };
static Tile g_tile[M_COUNT];
static DeviceSettings g_names;   // the tank's and the fish's names, read each second
static lv_obj_t *g_tank, *g_temp_bar, *g_wifi, *g_change, *g_net;
static lv_obj_t *g_fish_home;   // the fish buddy, in the temperature card: tap it for its screen
static const int FISH_W = 86, FISH_H = 54;   // ends above the temperature bar
// The widest temperature that leaves the fish room: the card's 284 px inside, less the fish.
static const int32_t FISH_ROOM = 284 - FISH_W - 6;
static const char* TEMP_EMPTY_META = "68 - 90 F scale";   // the bar's range, while there's no temperature


static void refresh_settings();
static void refresh_kid_buttons();
static void make_kid_buttons(lv_obj_t* row);
static void trends_request();
static void buddy_open_cb(lv_event_t*);

static void nav_cb(lv_event_t* e) {
  int idx = (int)(intptr_t)lv_event_get_user_data(e);
  if (idx == 0) lv_screen_load(g_home);
  else if (idx == 2) lv_screen_load(g_log);
  else if (idx == 1) { trends_request(); lv_screen_load(g_trends); }
  else if (idx == 3) { refresh_settings(); lv_screen_load(g_settings); }
}

static void make_nav(lv_obj_t* parent, int active) {
  static const char* icons[4] = {LV_SYMBOL_HOME, LV_SYMBOL_LIST, LV_SYMBOL_EDIT, LV_SYMBOL_SETTINGS};
  static const char* names[4] = {"Home", "Trends", "Log", "Settings"};
  lv_obj_t* bar = lv_obj_create(parent);
  lv_obj_remove_style_all(bar);
  lv_obj_remove_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(bar, LV_PCT(100), 52);
  lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(bar, 4, 0);
  for (int i = 0; i < 4; i++) {
    lv_obj_t* b = lv_obj_create(bar);
    lv_obj_remove_style_all(b);
    lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_flex_grow(b, 1);
    lv_obj_set_height(b, LV_PCT(100));
    lv_obj_set_style_radius(b, 8, 0);
    lv_obj_set_style_bg_color(b, C_CHIP, 0);
    lv_obj_set_style_bg_opa(b, i == active ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_color_t c = (i == active) ? C_TEXT : C_MUTED;
    make_label(b, icons[i], &lv_font_montserrat_16, c);
    make_label(b, names[i], &lv_font_montserrat_12, c);
    lv_obj_add_event_cb(b, nav_cb, LV_EVENT_CLICKED, (void*)(intptr_t)i);
  }
}

static Tile make_tile(lv_obj_t* parent, const char* name) {
  Tile t;
  t.box = make_card(parent, 148, 88, 6);
  lv_obj_set_style_pad_row(t.box, 0, 0);
  make_label(t.box, name, &lv_font_montserrat_12, C_MUTED);
  t.value  = make_label(t.box, "--", &lv_font_montserrat_24, C_TEXT);
  t.status = make_label(t.box, "No data", &lv_font_montserrat_12, C_MUTED);
  t.meta   = make_label(t.box, "", &lv_font_montserrat_12, C_MUTED);
  return t;
}

static void build_home() {
  g_home = make_screen();

  lv_obj_t* top = make_row(g_home, 24);
  make_label(top, LV_SYMBOL_HOME "  ", &lv_font_montserrat_16, C_TEXT);
  g_tank = make_label(top, "", &lv_font_montserrat_16, C_TEXT);
  lv_obj_set_flex_grow(g_tank, 1);
  lv_label_set_long_mode(g_tank, LV_LABEL_LONG_DOT);   // a long name doesn't push Wi-Fi off
  g_wifi = make_label(top, LV_SYMBOL_WIFI " ...", &lv_font_montserrat_12, C_MUTED);

  // Hero: temperature
  lv_obj_t* hero = make_card(g_home, LV_PCT(100), LV_SIZE_CONTENT, 10);
  lv_obj_set_style_pad_row(hero, 2, 0);
  lv_obj_t* hrow = make_row(hero, LV_SIZE_CONTENT);
  make_label(hrow, metric_spec(M_TEMP).label, &lv_font_montserrat_12, C_MUTED);
  g_tile[M_TEMP].box    = hero;
  g_tile[M_TEMP].status = make_label(hrow, "No data", &lv_font_montserrat_12, C_MUTED);
  g_tile[M_TEMP].value  = make_label(hero, "--", &lv_font_montserrat_48, C_TEXT);
  g_temp_bar = lv_bar_create(hero);
  lv_obj_set_size(g_temp_bar, LV_PCT(100), 8);
  lv_bar_set_range(g_temp_bar, 680, 900);        // tenths of a degree F
  lv_bar_set_value(g_temp_bar, 680, LV_ANIM_OFF);
  lv_obj_set_style_bg_color(g_temp_bar, C_TRACK, LV_PART_MAIN);
  lv_obj_set_style_bg_color(g_temp_bar, C_MUTED, LV_PART_INDICATOR);
  g_tile[M_TEMP].meta = make_label(hero, TEMP_EMPTY_META, &lv_font_montserrat_12, C_MUTED);
  // The fish buddy, right of the temperature (the card's last child: the simulator's
  // AQUARIUM_SCREEN=buddy taps it).
  g_fish_home = make_fish(hero, FISH_W, FISH_H, MOOD_CURIOUS);
  lv_obj_add_flag(g_fish_home, LV_OBJ_FLAG_FLOATING);
  lv_obj_align(g_fish_home, LV_ALIGN_TOP_RIGHT, 0, 14);
  lv_obj_add_event_cb(g_fish_home, buddy_open_cb, LV_EVENT_CLICKED, NULL);

  // 2x2 water-test tiles
  lv_obj_t* grid = lv_obj_create(g_home);
  lv_obj_remove_style_all(grid);
  lv_obj_remove_flag(grid, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(grid, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_set_style_pad_row(grid, 8, 0);
  lv_obj_set_style_pad_column(grid, 8, 0);
  for (int i = M_PH; i < M_COUNT; i++) g_tile[i] = make_tile(grid, metric_spec(i).label);

  g_change = make_label(g_home, "Water change: --   Fed: --", &lv_font_montserrat_12, C_MUTED);
  lv_obj_set_width(g_change, LV_PCT(100));
  lv_label_set_long_mode(g_change, LV_LABEL_LONG_WRAP);   // two "before restart"s wrap
  g_net = make_label(g_home, "", &lv_font_montserrat_12, C_MUTED);   // phone address or setup steps
  lv_obj_set_width(g_net, LV_PCT(100));
  lv_label_set_long_mode(g_net, LV_LABEL_LONG_WRAP);   // long network names wrap

  // Spacer pushes the nav bar to the bottom.
  lv_obj_t* sp = lv_obj_create(g_home);
  lv_obj_remove_style_all(sp);
  lv_obj_set_width(sp, 1);
  lv_obj_set_flex_grow(sp, 1);

  make_nav(g_home, 0);
}

static void apply_metric(int i, const MetricData& d, uint32_t extra_s) {
  Tile& t = g_tile[i];
  lv_color_t col; const char* txt;
  status_look(d.valid ? d.status : "none", &col, &txt);
  lv_label_set_text(t.status, txt);
  lv_obj_set_style_text_color(t.status, col, 0);

  if (!d.valid) {
    lv_label_set_text(t.value, "--");
    // Back to how it starts, also after its readings were removed. With a probe,
    // apply_probe() then writes the temperature's meta line.
    lv_label_set_text(t.meta, i == M_TEMP ? TEMP_EMPTY_META : "");
    if (i == M_TEMP) {
      lv_obj_set_style_text_color(t.meta, C_MUTED, 0);
      lv_bar_set_value(g_temp_bar, 680, LV_ANIM_OFF);
      lv_obj_set_style_bg_color(g_temp_bar, C_MUTED, LV_PART_INDICATOR);
    }
    lv_obj_set_style_border_color(t.box, C_CARD, 0);
    return;
  }

  char num[24], v[32];
  metric_format(i, d.value, num, sizeof num);   // as saved: never rounded across a threshold
  if (i == M_PH) snprintf(v, sizeof v, "%s", num);
  else if (i == M_TEMP) snprintf(v, sizeof v, "%s °F", num);
  else snprintf(v, sizeof v, "%s ppm", num);
  lv_label_set_text(t.value, v);

  char age[16], meta[40];
  const char* src = !strcmp(d.source, "sensor") ? "Sensor" : !strcmp(d.source, "manual") ? "Manual" : "Import";
  if (d.age_known) {
    fmt_age(age, sizeof age, d.age_s + extra_s);
    snprintf(meta, sizeof meta, "%s - %s ago", src, age);
  } else {
    snprintf(meta, sizeof meta, "%s - before restart", src);   // saved before the clock was set
  }
  lv_label_set_text(t.meta, meta);

  lv_obj_set_style_border_color(t.box,
      !strcmp(d.status, "warning") ? C_WARN_BORDER : !strcmp(d.status, "alert") ? C_ALERT_BORDER : C_CARD, 0);

  if (i == M_TEMP) {
    int tenths = (int)lroundf(d.value * 10.0f);
    if (tenths < 680) tenths = 680;
    if (tenths > 900) tenths = 900;
    lv_bar_set_value(g_temp_bar, tenths, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(g_temp_bar, col, LV_PART_INDICATOR);
  }
}

// The temperature probe, on the hero's last line: live, or missing (then the value above
// is the last stored reading, if any).
static void apply_probe(const Snapshot& s, uint32_t extra_s) {
  lv_obj_t* meta = g_tile[M_TEMP].meta;
  lv_obj_set_style_text_color(meta, s.probe == PROBE_MISSING ? C_WARN : C_MUTED, 0);
  if (s.probe == PROBE_OK) {
    lv_label_set_text(meta, "Probe - live");
  } else if (s.probe == PROBE_MISSING) {
    const MetricData& d = s.m[M_TEMP];
    char age[16], buf[48];
    if (!d.valid) snprintf(buf, sizeof buf, LV_SYMBOL_WARNING " Probe missing");
    else if (!d.age_known) snprintf(buf, sizeof buf, LV_SYMBOL_WARNING " Probe missing - last before restart");
    else {
      fmt_age(age, sizeof age, d.age_s + extra_s);
      snprintf(buf, sizeof buf, LV_SYMBOL_WARNING " Probe missing - last %s ago", age);
    }
    lv_label_set_text(meta, buf);
  }
}

static void set_text(lv_obj_t* l, const char* txt);
static void refresh_home(const Snapshot& s) {
  set_text(g_tank, g_names.tank_name);
  uint32_t extra = s.have_data ? lv_tick_elaps(s.fetched_ms) / 1000 : 0;
  for (int i = 0; i < M_COUNT; i++) apply_metric(i, s.m[i], extra);
  apply_probe(s, extra);
  // The fish makes room for a long temperature ("100.5 °F").
  const char* tv = lv_label_get_text(g_tile[M_TEMP].value);
  bool room = lv_text_get_width(tv, (uint32_t)strlen(tv), &lv_font_montserrat_48, 0) <= FISH_ROOM;
  if (room == lv_obj_has_flag(g_fish_home, LV_OBJ_FLAG_HIDDEN)) {
    if (room) lv_obj_remove_flag(g_fish_home, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(g_fish_home, LV_OBJ_FLAG_HIDDEN);
  }

  // Local time (once NTP has set the clock), then the status: storage problems matter
  // most; Wi-Fi is optional (only phones and the clock need it).
  char clock[16] = "";
  if (s.clock_ok) {
    time_t t = (time_t)(s.now_epoch + extra);
    struct tm lt;
    localtime_r(&t, &lt);
    strftime(clock, sizeof clock, "%I:%M %p   ", &lt);
  }
  const char* shown = clock[0] == '0' ? clock + 1 : clock;   // "9:05 PM", not "09:05 PM"
  char status[48];
  if (!s.storage_ok) {
    snprintf(status, sizeof status, "%s" LV_SYMBOL_SD_CARD " Storage error", shown);
    lv_obj_set_style_text_color(g_wifi, C_ALERT, 0);
  } else if (s.storage_where == STORE_CARD_MISSING || s.storage_where == STORE_CARD_FAILED) {
    // Saving still works (in flash), but the card needs looking at.
    snprintf(status, sizeof status, "%s" LV_SYMBOL_SD_CARD " %s", shown,
             s.storage_where == STORE_CARD_MISSING ? "Card missing" : "Card error");
    lv_obj_set_style_text_color(g_wifi, C_WARN, 0);
  } else if (s.wifi_ok) {
    snprintf(status, sizeof status, "%s" LV_SYMBOL_WIFI " Wi-Fi", shown);
    lv_obj_set_style_text_color(g_wifi, C_OK, 0);
  } else if (s.ap_active) {
    snprintf(status, sizeof status, "%s" LV_SYMBOL_WIFI " Setup", shown);
    lv_obj_set_style_text_color(g_wifi, C_WARN, 0);
  } else {
    snprintf(status, sizeof status, "%s" LV_SYMBOL_WIFI " Offline", shown);
    lv_obj_set_style_text_color(g_wifi, C_MUTED, 0);
  }
  if (strcmp(lv_label_get_text(g_wifi), status)) lv_label_set_text(g_wifi, status);

  char wc[24], fed[24], buf[72];
  fmt_last(wc, sizeof wc, s.water_change_age_s, s.water_change_age_known, extra);
  fmt_last(fed, sizeof fed, s.feeding_age_s, s.feeding_age_known, extra);
  snprintf(buf, sizeof buf, "Water change: %s   Fed: %s", wc, fed);
  if (strcmp(lv_label_get_text(g_change), buf)) lv_label_set_text(g_change, buf);
  if (strcmp(lv_label_get_text(g_net), s.net_hint)) lv_label_set_text(g_net, s.net_hint);
  lv_obj_set_style_text_color(g_net, s.ap_active && !s.wifi_ok ? C_WARN : C_MUTED, 0);
}

// ---------- Log ----------
// Stepper settings for the Log screen. The ok/warning ranges come from metrics.cpp.
struct LogMetric {
  const char* chip;  const char* name;  MetricId id;  const char* unit;
  float step, vmin, vmax, vdef;  int decimals;
};
static const LogMetric LOGM[4] = {
  {"pH",  "pH",      M_PH,  "",     0.1f,  4.0f, 10.0f,  7.0f,  1},
  {"NH3", "Ammonia", M_NH3, " ppm", 0.25f, 0.0f, 8.0f,   0.0f,  2},
  {"NO2", "Nitrite", M_NO2, " ppm", 0.25f, 0.0f, 10.0f,  0.0f,  2},
  {"NO3", "Nitrate", M_NO3, " ppm", 5.0f,  0.0f, 160.0f, 20.0f, 0},
};
static int   g_sel = 3;
static float g_val = 20.0f;
static lv_obj_t *g_chip[4], *g_name, *g_valLabel, *g_level, *g_result, *g_undo;
static const uint32_t UNDO_MS = 15000;   // how long Undo stays offered after a save
static uint32_t g_undo_at = 0;           // tick when it was offered
static bool     g_undoing = false;       // the result being waited for is an undo

static void undo_hide() { lv_obj_add_flag(g_undo, LV_OBJ_FLAG_HIDDEN); }

static void refresh_log() {
  const LogMetric& m = LOGM[g_sel];
  char buf[40];
  snprintf(buf, sizeof buf, "%.*f%s", m.decimals, g_val, m.unit);
  lv_label_set_text(g_valLabel, buf);
  lv_label_set_text(g_name, m.name);
  int st = metric_level(m.id, g_val);   // L_OK = 0, L_WARNING = 1, L_ALERT = 2
  lv_label_set_text(g_level, st == 0 ? LV_SYMBOL_OK " In range" : st == 1 ? LV_SYMBOL_WARNING " Warning" : LV_SYMBOL_WARNING " Alert");
  lv_obj_set_style_text_color(g_level, st == 0 ? C_OK : st == 1 ? C_WARN : C_ALERT, 0);
  for (int i = 0; i < 4; i++) {
    bool on = (i == g_sel);
    lv_obj_set_style_bg_opa(g_chip[i], on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_color(g_chip[i], on ? C_ACCENT : C_TRACK, 0);
  }
}

static void chip_cb(lv_event_t* e) {
  g_sel = (int)(intptr_t)lv_event_get_user_data(e);
  g_val = LOGM[g_sel].vdef;
  lv_label_set_text(g_result, "");
  undo_hide();
  refresh_log();
}

static void step_cb(lv_event_t* e) {
  int dir = (int)(intptr_t)lv_event_get_user_data(e);
  const LogMetric& m = LOGM[g_sel];
  g_val += dir * m.step;
  if (g_val < m.vmin) g_val = m.vmin;
  if (g_val > m.vmax) g_val = m.vmax;
  float p = powf(10.0f, (float)m.decimals);
  g_val = roundf(g_val * p) / p;
  refresh_log();
}

// What the last save was, for the result line ("Saved: Feeding").
static char g_saving[32] = "";

static void show_queued(bool queued, const char* what) {
  snprintf(g_saving, sizeof g_saving, "%s", what);
  lv_label_set_text(g_result, queued ? "Saving..." : "Busy, try again");
  lv_obj_set_style_text_color(g_result, C_MUTED, 0);
  undo_hide();   // it would undo this save, not the one it was offered for
  g_undoing = false;
}

// Removes the last save (the log keeps it, with a void record after it).
static void undo_cb(lv_event_t*) {
  bool queued = api_undo_last();
  undo_hide();
  g_undoing = queued;
  lv_label_set_text(g_result, queued ? "Undoing..." : "Busy, try again");
  lv_obj_set_style_text_color(g_result, C_MUTED, 0);
}

static void save_cb(lv_event_t*) {
  show_queued(api_post_reading(metric_spec(LOGM[g_sel].id).key, g_val), LOGM[g_sel].name);
}

static void change_cb(lv_event_t* e) {
  int pct = (int)(intptr_t)lv_event_get_user_data(e);
  char what[32];
  snprintf(what, sizeof what, "Water change %d%%", pct);
  show_queued(api_post_care("water_change", (float)pct), what);
}

// Care events without an amount (store.h lists the types).
struct CareButton { const char* text; const char* type; const char* name; };
static const CareButton CARE[4] = {
  {"Fed", "feeding", "Feeding"}, {"Meds", "medication", "Medication"},
  {"Filter", "filter_maintenance", "Filter maintenance"}, {"Clean", "tank_clean", "Tank clean"},
};

static void care_cb(lv_event_t* e) {
  const CareButton& c = CARE[(intptr_t)lv_event_get_user_data(e)];
  show_queued(api_post_care(c.type, NAN), c.name);
}

static void back_cb(lv_event_t*) { lv_screen_load(g_home); }

static void build_log() {
  g_log = make_screen();

  // Header
  lv_obj_t* hdr = lv_obj_create(g_log);
  lv_obj_remove_style_all(hdr);
  lv_obj_remove_flag(hdr, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(hdr, LV_PCT(100), 36);
  lv_obj_set_flex_flow(hdr, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(hdr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(hdr, 8, 0);
  lv_obj_t* back = make_button(hdr, LV_SYMBOL_LEFT, &lv_font_montserrat_16, C_CHIP, C_TEXT, 44, 36);
  lv_obj_add_event_cb(back, back_cb, LV_EVENT_CLICKED, NULL);
  make_label(hdr, "Log reading or care", &lv_font_montserrat_16, C_TEXT);

  // Metric chips
  lv_obj_t* chips = make_row(g_log, 40);
  lv_obj_set_style_pad_column(chips, 6, 0);
  for (int i = 0; i < 4; i++) {
    g_chip[i] = lv_obj_create(chips);
    lv_obj_remove_style_all(g_chip[i]);
    lv_obj_remove_flag(g_chip[i], LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_chip[i], LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_flex_grow(g_chip[i], 1);
    lv_obj_set_height(g_chip[i], LV_PCT(100));
    lv_obj_set_style_radius(g_chip[i], 8, 0);
    lv_obj_set_style_bg_color(g_chip[i], C_CHIP, 0);
    lv_obj_set_style_border_width(g_chip[i], 1, 0);
    lv_obj_set_flex_align(g_chip[i], LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_flex_flow(g_chip[i], LV_FLEX_FLOW_COLUMN);
    make_label(g_chip[i], LOGM[i].chip, &lv_font_montserrat_12, C_TEXT);
    lv_obj_add_event_cb(g_chip[i], chip_cb, LV_EVENT_CLICKED, (void*)(intptr_t)i);
  }

  // Value card
  lv_obj_t* card = make_card(g_log, LV_PCT(100), 100, 10);
  lv_obj_set_flex_grow(card, 1);
  lv_obj_set_flex_align(card, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_row(card, 6, 0);
  g_name = make_label(card, "", &lv_font_montserrat_12, C_MUTED);
  lv_obj_t* row = make_row(card, 64);
  lv_obj_t* minus = make_button(row, LV_SYMBOL_MINUS, &lv_font_montserrat_24, C_CHIP, C_TEXT, 64, 64);
  g_valLabel = make_label(row, "", &lv_font_montserrat_24, C_TEXT);
  lv_obj_t* plus = make_button(row, LV_SYMBOL_PLUS, &lv_font_montserrat_24, C_CHIP, C_TEXT, 64, 64);
  // Step on touch-down, then repeat while held. SHORT_CLICKED (a press under 400 ms)
  // depended on when the release was reported, and on the board quick taps missed it.
  lv_obj_add_event_cb(minus, step_cb, LV_EVENT_PRESSED, (void*)(intptr_t)-1);
  lv_obj_add_event_cb(minus, step_cb, LV_EVENT_LONG_PRESSED_REPEAT, (void*)(intptr_t)-1);
  lv_obj_add_event_cb(plus,  step_cb, LV_EVENT_PRESSED, (void*)(intptr_t)1);
  lv_obj_add_event_cb(plus,  step_cb, LV_EVENT_LONG_PRESSED_REPEAT, (void*)(intptr_t)1);
  g_level = make_label(card, "", &lv_font_montserrat_12, C_OK);
  make_label(card, "Source: manual", &lv_font_montserrat_12, C_MUTED);

  // Water change
  lv_obj_t* wc = make_row(g_log, 40);
  lv_obj_set_style_pad_column(wc, 6, 0);
  make_label(wc, "Water change", &lv_font_montserrat_12, C_MUTED);
  lv_obj_t* b25 = make_button(wc, "25%", &lv_font_montserrat_12, C_CHIP, C_TEXT, 80, 40);
  lv_obj_t* b50 = make_button(wc, "50%", &lv_font_montserrat_12, C_CHIP, C_TEXT, 80, 40);
  lv_obj_add_event_cb(b25, change_cb, LV_EVENT_CLICKED, (void*)(intptr_t)25);
  lv_obj_add_event_cb(b50, change_cb, LV_EVENT_CLICKED, (void*)(intptr_t)50);

  // Other care, one tap each
  lv_obj_t* care = make_row(g_log, 40);
  lv_obj_set_style_pad_column(care, 6, 0);
  for (int i = 0; i < 4; i++) {
    lv_obj_t* b = make_button(care, CARE[i].text, &lv_font_montserrat_12, C_CHIP, C_TEXT, 10, 40);
    lv_obj_set_flex_grow(b, 1);
    lv_obj_add_event_cb(b, care_cb, LV_EVENT_CLICKED, (void*)(intptr_t)i);
  }

  lv_obj_t* res = make_row(g_log, 32);
  g_result = make_label(res, "", &lv_font_montserrat_12, C_MUTED);
  lv_obj_set_flex_grow(g_result, 1);
  g_undo = make_button(res, LV_SYMBOL_LOOP " Undo", &lv_font_montserrat_12, C_CHIP, C_TEXT, 84, 32);
  lv_obj_add_event_cb(g_undo, undo_cb, LV_EVENT_CLICKED, NULL);
  undo_hide();

  lv_obj_t* save = make_button(g_log, "Save reading", &lv_font_montserrat_16, C_ACCENT, lv_color_white(), LV_PCT(100), 48);
  lv_obj_add_event_cb(save, save_cb, LV_EVENT_CLICKED, NULL);

  refresh_log();
}

// ---------- Trends ----------
// One metric's history as a chart over its ok / warning / alert bands (metrics.cpp).
// The data task reads the log (api_request_trend); the chart is drawn when it answers.
struct TrendMetric { const char* chip; MetricId id; int decimals; };
static const TrendMetric TRM[5] = {
  {"Temp", M_TEMP, 1}, {"pH", M_PH, 1}, {"NH3", M_NH3, 2}, {"NO2", M_NO2, 2}, {"NO3", M_NO3, 0},
};
static const int TR_DAYS[3] = {7, 30, 90};
static const int TR_PAD = 6;   // chart padding, so points on the edge stay visible
static const int TR_FLOOR = 18;      // a chart down to the plausible floor: that much room under it, for the low label
static const int TR_POINT_BAND = 10; // height of an OK band that is one value (ammonia, nitrite: 0 ppm)
static int g_tr_m = 1, g_tr_r = 1;   // pH, 30 days
static lv_obj_t *g_tr_chip[5], *g_tr_rchip[3], *g_tr_title, *g_tr_plot, *g_tr_chart;
static lv_obj_t *g_tr_warn, *g_tr_ok, *g_tr_hi, *g_tr_lo, *g_tr_empty, *g_tr_x0, *g_tr_latest, *g_tr_sum;
static lv_chart_series_t* g_tr_ser;
static lv_timer_t* g_tr_poll;
static bool g_tr_waiting = false;
static uint32_t g_tr_request = 0;   // the request waited for: only its answer is drawn
static uint32_t g_tr_asked_at = 0;

// A reading (latest, low, high), as saved (metric_format), with its unit.
static void fmt_reading(char* out, size_t n, int metric, float v) {
  char num[24];
  metric_format(metric, v, num, sizeof num);
  const char* unit = metric_spec(metric).unit;
  if (metric == M_PH) snprintf(out, n, "%s", num);
  else if (metric == M_TEMP) snprintf(out, n, "%s%s", num, unit);
  else snprintf(out, n, "%s %s", num, unit);
}

// The chart's scale labels: fixed decimals (they're not readings).
static void fmt_value(char* out, size_t n, int metric, float v, int decimals) {
  const char* unit = metric_spec(metric).unit;
  if (metric == M_PH) snprintf(out, n, "%.*f", decimals, v);
  else if (metric == M_TEMP) snprintf(out, n, "%.*f%s", decimals, v, unit);
  else snprintf(out, n, "%.*f %s", decimals, v, unit);
}

static lv_obj_t* make_chip(lv_obj_t* parent, const char* txt, lv_event_cb_t cb, int idx) {
  lv_obj_t* c = lv_obj_create(parent);
  lv_obj_remove_style_all(c);
  lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_flex_grow(c, 1);
  lv_obj_set_height(c, LV_PCT(100));
  lv_obj_set_style_radius(c, 8, 0);
  lv_obj_set_style_bg_color(c, C_CHIP, 0);
  lv_obj_set_style_border_width(c, 1, 0);
  lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(c, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  make_label(c, txt, &lv_font_montserrat_12, C_TEXT);
  lv_obj_add_event_cb(c, cb, LV_EVENT_CLICKED, (void*)(intptr_t)idx);
  return c;
}

static void chip_look(lv_obj_t* c, bool on) {
  lv_obj_set_style_bg_opa(c, on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_color(c, on ? C_ACCENT : C_TRACK, 0);
}

// Places a band for [a, b] in a plot showing lo..hi (the chart's content area). A band
// that is one value (a == b, e.g. ammonia OK only at 0) gets TR_POINT_BAND px around it;
// to_bottom: it starts at the floor (0 ppm), so it also covers the room drawn below.
static void place_band(lv_obj_t* band, float a, float b, float lo, float hi, int w, int h, bool to_bottom) {
  float ch = (float)(h - 2 * TR_PAD);
  if (a == b && a >= lo && a <= hi) {
    int y = TR_PAD + (int)lroundf((hi - a) / (hi - lo) * ch);
    int y0 = y - TR_POINT_BAND / 2 < 0 ? 0 : y - TR_POINT_BAND / 2;
    int y1 = to_bottom || y + TR_POINT_BAND / 2 > h ? h : y + TR_POINT_BAND / 2;
    lv_obj_remove_flag(band, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_pos(band, 0, y0);
    lv_obj_set_size(band, w, y1 - y0);
    return;
  }
  if (a < lo) a = lo;
  if (b > hi) b = hi;
  if (b <= a) { lv_obj_add_flag(band, LV_OBJ_FLAG_HIDDEN); return; }
  int y0 = TR_PAD + (int)lroundf((hi - b) / (hi - lo) * ch);
  int y1 = to_bottom ? h : TR_PAD + (int)lroundf((hi - a) / (hi - lo) * ch);
  lv_obj_remove_flag(band, LV_OBJ_FLAG_HIDDEN);
  lv_obj_set_pos(band, 0, y0);
  lv_obj_set_size(band, w, y1 - y0 < 1 ? 1 : y1 - y0);
}

static void trends_draw(const Trend& t) {
  const TrendMetric& tm = TRM[g_tr_m];
  const MetricSpec& sp = metric_spec(tm.id);
  char buf[96], a[24], b[24];
  if (!t.n) {
    lv_obj_add_flag(g_tr_chart, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(g_tr_warn, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(g_tr_ok, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(g_tr_hi, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(g_tr_lo, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_bg_color(g_tr_plot, C_CARD, 0);
    snprintf(buf, sizeof buf, "No %s readings\nin the last %d days", sp.label, TR_DAYS[g_tr_r]);
    lv_label_set_text(g_tr_empty, buf);
    lv_obj_remove_flag(g_tr_empty, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(g_tr_latest, "");
    if (t.undated) snprintf(buf, sizeof buf, "%u saved before a restart without a clock can't be shown",
                            (unsigned)t.undated);
    else snprintf(buf, sizeof buf, "Log one on the Log screen or the phone page");
    lv_label_set_text(g_tr_sum, buf);
    return;
  }
  lv_obj_add_flag(g_tr_empty, LV_OBJ_FLAG_HIDDEN);
  lv_obj_remove_flag(g_tr_chart, LV_OBJ_FLAG_HIDDEN);
  lv_obj_remove_flag(g_tr_hi, LV_OBJ_FLAG_HIDDEN);
  lv_obj_remove_flag(g_tr_lo, LV_OBJ_FLAG_HIDDEN);

  // Range: the readings and the warning band, a little padding, never below the plausible floor.
  float lo = t.min < sp.warn_min ? t.min : sp.warn_min;
  float hi = t.max > sp.warn_max ? t.max : sp.warn_max;
  float pad = (hi - lo) * 0.08f;
  if (pad <= 0) pad = 0.5f;
  lo -= pad;
  hi += pad;
  bool floor = lo < sp.plaus_min;
  if (floor) lo = sp.plaus_min;

  lv_obj_update_layout(g_tr_plot);
  int w = lv_obj_get_width(g_tr_plot), h = lv_obj_get_height(g_tr_plot);
  // Down to the floor (0 ppm): draw a little below it, so readings there sit TR_FLOOR px
  // up, clear of the low label, which still names the floor.
  float bot = lo;
  if (floor) {
    float ch = (float)(h - 2 * TR_PAD);
    bot = hi - (hi - lo) * ch / (ch - TR_FLOOR);
  }
  lv_obj_set_style_bg_color(g_tr_plot, lv_color_mix(C_ALERT, C_CARD, 48), 0);   // outside warning = alert
  place_band(g_tr_warn, sp.warn_min, sp.warn_max, bot, hi, w, h, floor && sp.warn_min <= sp.plaus_min);
  place_band(g_tr_ok, sp.ok_min, sp.ok_max, bot, hi, w, h, floor && sp.ok_min <= sp.plaus_min);
  fmt_value(a, sizeof a, tm.id, hi, tm.decimals);
  lv_label_set_text(g_tr_hi, a);
  fmt_value(a, sizeof a, tm.id, lo, tm.decimals);
  lv_label_set_text(g_tr_lo, a);

  // x: minutes into the window (0 = its start, right edge = now); y: value x 100.
  uint32_t win_min = t.window_s / 60;
  lv_chart_set_range(g_tr_chart, LV_CHART_AXIS_PRIMARY_X, 0, (int32_t)win_min);
  lv_chart_set_range(g_tr_chart, LV_CHART_AXIS_PRIMARY_Y, (int32_t)lroundf(bot * 100), (int32_t)lroundf(hi * 100));
  // LVGL 9.2's scatter chart never draws its last point's dot (and nothing at all for a
  // single point), so the newest point goes in twice.
  lv_chart_set_point_count(g_tr_chart, t.n + 1);
  for (int i = 0; i <= t.n; i++) {
    const TrendPoint& p = t.p[i < t.n ? i : t.n - 1];
    uint32_t age_min = p.age_s / 60;
    lv_chart_set_value_by_id2(g_tr_chart, g_tr_ser, i, (int32_t)(win_min - (age_min < win_min ? age_min : win_min)),
                              (int32_t)lroundf(p.value * 100));
  }
  int dot = t.n > 40 ? 0 : 7;   // dense (averaged) data: just the line
  lv_obj_set_style_width(g_tr_chart, dot, LV_PART_INDICATOR);
  lv_obj_set_style_height(g_tr_chart, dot, LV_PART_INDICATOR);
  lv_chart_refresh(g_tr_chart);

  Level lv = metric_level(tm.id, t.latest);
  fmt_reading(a, sizeof a, tm.id, t.latest);
  fmt_age(b, sizeof b, t.latest_age_s);
  snprintf(buf, sizeof buf, "Latest %s, %s ago (%s)", a, b, lv == L_OK ? "ok" : lv == L_WARNING ? "warning" : "alert");
  lv_label_set_text(g_tr_latest, buf);
  lv_obj_set_style_text_color(g_tr_latest, lv == L_OK ? C_OK : lv == L_WARNING ? C_WARN : C_ALERT, 0);
  fmt_reading(a, sizeof a, tm.id, t.min);
  fmt_reading(b, sizeof b, tm.id, t.max);
  int k = snprintf(buf, sizeof buf, "%u reading%s, low %s, high %s%s", (unsigned)t.readings, t.readings == 1 ? "" : "s",
                   a, b, t.averaged ? "\n(averaged to fit)" : "");
  if (t.undated && k > 0 && k < (int)sizeof buf)
    snprintf(buf + k, sizeof buf - k, "\n%u from before a restart not shown", (unsigned)t.undated);
  lv_label_set_text(g_tr_sum, buf);
}

static void trends_request() {
  char buf[48];
  snprintf(buf, sizeof buf, "%s, last %d days", metric_spec(TRM[g_tr_m].id).label, TR_DAYS[g_tr_r]);
  lv_label_set_text(g_tr_title, buf);
  snprintf(buf, sizeof buf, "%d days ago", TR_DAYS[g_tr_r]);
  lv_label_set_text(g_tr_x0, buf);
  for (int i = 0; i < 5; i++) chip_look(g_tr_chip[i], i == g_tr_m);
  for (int i = 0; i < 3; i++) chip_look(g_tr_rchip[i], i == g_tr_r);
  g_tr_request = api_request_trend(TRM[g_tr_m].id, (uint32_t)TR_DAYS[g_tr_r] * 86400);
  g_tr_waiting = true;
  g_tr_asked_at = lv_tick_get();
  lv_timer_resume(g_tr_poll);
}

// Every 50 ms while waiting for the data task's answer.
static void trends_poll_cb(lv_timer_t* tm) {
  static Trend t;   // ~0.8 KB
  // An earlier answer (even for the same metric and window) is older data: keep waiting.
  if (g_tr_waiting && api_get_trend(&t) && t.request == g_tr_request) {
    g_tr_waiting = false;
    trends_draw(t);
  }
  if (!g_tr_waiting) lv_timer_pause(tm);
}

static void tr_metric_cb(lv_event_t* e) { g_tr_m = (int)(intptr_t)lv_event_get_user_data(e); trends_request(); }
static void tr_range_cb(lv_event_t* e)  { g_tr_r = (int)(intptr_t)lv_event_get_user_data(e); trends_request(); }

static void build_trends() {
  g_trends = make_screen();
  lv_obj_t* top = make_row(g_trends, 24);
  make_label(top, LV_SYMBOL_LIST "  Trends", &lv_font_montserrat_16, C_TEXT);

  lv_obj_t* chips = make_row(g_trends, 36);
  lv_obj_set_style_pad_column(chips, 6, 0);
  for (int i = 0; i < 5; i++) g_tr_chip[i] = make_chip(chips, TRM[i].chip, tr_metric_cb, i);

  lv_obj_t* card = make_card(g_trends, LV_PCT(100), 100, 8);
  lv_obj_set_flex_grow(card, 1);
  lv_obj_set_style_pad_row(card, 4, 0);
  g_tr_title = make_label(card, "", &lv_font_montserrat_14, C_TEXT);
  g_tr_plot = lv_obj_create(card);
  lv_obj_remove_style_all(g_tr_plot);
  lv_obj_remove_flag(g_tr_plot, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_width(g_tr_plot, LV_PCT(100));
  lv_obj_set_flex_grow(g_tr_plot, 1);
  lv_obj_set_style_radius(g_tr_plot, 6, 0);
  lv_obj_set_style_clip_corner(g_tr_plot, true, 0);
  lv_obj_set_style_bg_opa(g_tr_plot, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(g_tr_plot, C_CARD, 0);
  g_tr_warn = lv_obj_create(g_tr_plot);
  g_tr_ok = lv_obj_create(g_tr_plot);
  lv_obj_t* bands[2] = {g_tr_warn, g_tr_ok};
  lv_color_t cols[2] = {lv_color_mix(C_WARN, C_CARD, 56), lv_color_mix(C_OK, C_CARD, 48)};
  for (int i = 0; i < 2; i++) {
    lv_obj_remove_style_all(bands[i]);
    lv_obj_remove_flag(bands[i], LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_opa(bands[i], LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(bands[i], cols[i], 0);
    lv_obj_add_flag(bands[i], LV_OBJ_FLAG_HIDDEN);
  }
  g_tr_chart = lv_chart_create(g_tr_plot);
  lv_obj_set_size(g_tr_chart, LV_PCT(100), LV_PCT(100));
  lv_obj_remove_flag(g_tr_chart, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_bg_opa(g_tr_chart, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(g_tr_chart, 0, 0);
  lv_obj_set_style_radius(g_tr_chart, 0, 0);
  lv_obj_set_style_pad_all(g_tr_chart, TR_PAD, 0);
  lv_obj_set_style_line_width(g_tr_chart, 2, LV_PART_ITEMS);
  lv_obj_set_style_radius(g_tr_chart, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
  lv_chart_set_type(g_tr_chart, LV_CHART_TYPE_SCATTER);
  lv_chart_set_div_line_count(g_tr_chart, 0, 0);
  g_tr_ser = lv_chart_add_series(g_tr_chart, C_TEXT, LV_CHART_AXIS_PRIMARY_Y);
  lv_obj_add_flag(g_tr_chart, LV_OBJ_FLAG_HIDDEN);
  g_tr_hi = make_label(g_tr_plot, "", &lv_font_montserrat_12, C_TEXT);
  lv_obj_align(g_tr_hi, LV_ALIGN_TOP_LEFT, 4, 2);
  g_tr_lo = make_label(g_tr_plot, "", &lv_font_montserrat_12, C_TEXT);
  lv_obj_align(g_tr_lo, LV_ALIGN_BOTTOM_LEFT, 4, -2);
  g_tr_empty = make_label(g_tr_plot, "", &lv_font_montserrat_14, C_MUTED);
  lv_obj_set_style_text_align(g_tr_empty, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_center(g_tr_empty);
  lv_obj_t* xrow = make_row(card, 14);
  g_tr_x0 = make_label(xrow, "", &lv_font_montserrat_12, C_MUTED);
  make_label(xrow, "now", &lv_font_montserrat_12, C_MUTED);
  g_tr_latest = make_label(card, "", &lv_font_montserrat_14, C_TEXT);
  g_tr_sum = make_label(card, "", &lv_font_montserrat_12, C_MUTED);
  lv_obj_set_width(g_tr_sum, LV_PCT(100));
  lv_label_set_long_mode(g_tr_sum, LV_LABEL_LONG_WRAP);

  lv_obj_t* ranges = make_row(g_trends, 36);
  lv_obj_set_style_pad_column(ranges, 6, 0);
  static const char* names[3] = {"7 days", "30 days", "90 days"};
  for (int i = 0; i < 3; i++) g_tr_rchip[i] = make_chip(ranges, names[i], tr_range_cb, i);

  make_nav(g_trends, 1);
  g_tr_poll = lv_timer_create(trends_poll_cb, 50, NULL);
  lv_timer_pause(g_tr_poll);
}

// ---------- Settings ----------
// Device status (Wi-Fi, clock, storage), "Forget Wi-Fi", which starts the setup
// hotspot, and "Remove device password" (shown when one is set, for when it's forgotten:
// whoever can touch the screen is trusted). The data comes from api_get_device_info(),
// refreshed by the data task.
static lv_obj_t *g_set_wifi, *g_set_wifi2, *g_set_clock, *g_set_store, *g_set_dev;
static lv_obj_t *g_forget, *g_forget_lbl;
static bool     g_forget_armed = false;   // first tap done, waiting for the second
static uint32_t g_forget_armed_at;        // tick of the first tap
static lv_obj_t *g_set_pw, *g_pw, *g_pw_lbl;   // the password line and its Remove button (two taps)
static bool     g_pw_armed = false;
static uint32_t g_pw_armed_at;

static lv_obj_t* make_info_card(lv_obj_t* parent, const char* title) {
  lv_obj_t* c = make_card(parent, LV_PCT(100), LV_SIZE_CONTENT, 8);
  lv_obj_set_style_pad_row(c, 2, 0);
  make_label(c, title, &lv_font_montserrat_12, C_MUTED);
  return c;
}

static lv_obj_t* make_info_line(lv_obj_t* card, const lv_font_t* font, lv_color_t col) {
  lv_obj_t* l = make_label(card, "", font, col);
  lv_obj_set_width(l, LV_PCT(100));
  lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  return l;
}

static void set_text(lv_obj_t* l, const char* txt) {
  if (strcmp(lv_label_get_text(l), txt)) lv_label_set_text(l, txt);
}

static void fmt_uptime(char* out, size_t n, uint32_t s) {
  if (s < 3600)       snprintf(out, n, "%u min", (unsigned)(s / 60));
  else if (s < 86400) snprintf(out, n, "%u h %u min", (unsigned)(s / 3600), (unsigned)(s % 3600 / 60));
  else                snprintf(out, n, "%u d %u h", (unsigned)(s / 86400), (unsigned)(s % 86400 / 3600));
}

static void forget_look(const char* txt, lv_color_t bg, lv_color_t fg) {
  set_text(g_forget_lbl, txt);
  lv_obj_set_style_bg_color(g_forget, bg, 0);
  lv_obj_set_style_text_color(g_forget_lbl, fg, 0);
}

static void refresh_settings() {
  refresh_kid_buttons();
  DeviceInfo d;
  if (!api_get_device_info(&d)) return;
  char buf[224];   // longest: problem + hotspot SSID, password and IP (~194)

  if (d.connected) {
    snprintf(buf, sizeof buf, LV_SYMBOL_WIFI " Connected to %s", d.ssid);
    lv_obj_set_style_text_color(g_set_wifi, C_OK, 0);
  } else if (d.hotspot) {
    snprintf(buf, sizeof buf, LV_SYMBOL_WIFI " Setup hotspot on");
    lv_obj_set_style_text_color(g_set_wifi, C_WARN, 0);
  } else if (d.ssid[0]) {
    snprintf(buf, sizeof buf, LV_SYMBOL_WARNING " Not connected to %s", d.ssid);
    lv_obj_set_style_text_color(g_set_wifi, C_ALERT, 0);
  } else {
    snprintf(buf, sizeof buf, "No home network set");
    lv_obj_set_style_text_color(g_set_wifi, C_MUTED, 0);
  }
  set_text(g_set_wifi, buf);
  if (d.connected)
    snprintf(buf, sizeof buf, "IP %s, signal %d dBm\nPhone: http://%s.local", d.ip, d.rssi, d.hostname);
  else if (d.hotspot)
    snprintf(buf, sizeof buf, "%s%sJoin '%s' (pass: %s), then open http://%s", d.problem,
             d.problem[0] ? "\n" : "", d.hotspot_ssid, d.hotspot_pass, d.hotspot_ip);
  else
    snprintf(buf, sizeof buf, "%s", d.problem[0] ? d.problem : "Retrying every 30 s");
  set_text(g_set_wifi2, buf);

  char when[40] = "Not set yet (needs Wi-Fi)";
  if (d.clock_ok) {
    time_t t = (time_t)d.now_epoch;
    struct tm lt;
    localtime_r(&t, &lt);
    char day[20], hm[12];
    strftime(day, sizeof day, "%a %d %b", &lt);
    strftime(hm, sizeof hm, "%I:%M %p", &lt);
    snprintf(when, sizeof when, "%s, %s", day, hm[0] == '0' ? hm + 1 : hm);   // "9:05 AM"
  }
  snprintf(buf, sizeof buf, "%s\nTimezone %s", when, d.timezone);
  set_text(g_set_clock, buf);

  if (d.storage_ok && d.storage_where == STORE_CARD) {
    snprintf(buf, sizeof buf, "%u entries, log %u KB\nmicroSD: %u MB used of %u MB", (unsigned)d.records,
             (unsigned)d.log_kb, (unsigned)(d.fs_used_kb >> 10), (unsigned)(d.fs_total_kb >> 10));
    lv_obj_set_style_text_color(g_set_store, C_TEXT, 0);
  } else if (d.storage_ok && (d.storage_where == STORE_CARD_MISSING || d.storage_where == STORE_CARD_FAILED)) {
    snprintf(buf, sizeof buf, "%u entries, log %u KB\n" LV_SYMBOL_WARNING " %s: saving to flash", (unsigned)d.records,
             (unsigned)d.log_kb, d.storage_where == STORE_CARD_MISSING ? "Card missing" : "Card error");
    lv_obj_set_style_text_color(g_set_store, C_WARN, 0);
  } else if (d.storage_ok) {
    snprintf(buf, sizeof buf, "%u entries, log %u KB\nFlash: %u KB used of %u KB", (unsigned)d.records,
             (unsigned)d.log_kb, (unsigned)d.fs_used_kb, (unsigned)d.fs_total_kb);
    lv_obj_set_style_text_color(g_set_store, C_TEXT, 0);
  } else {
    snprintf(buf, sizeof buf, LV_SYMBOL_WARNING " Storage error: saving doesn't work");
    lv_obj_set_style_text_color(g_set_store, C_ALERT, 0);
  }
  set_text(g_set_store, buf);

  char up[24];
  fmt_uptime(up, sizeof up, d.uptime_s);
  snprintf(buf, sizeof buf, "Up %s, built %s", up, d.build);
  set_text(g_set_dev, buf);
  set_text(g_set_pw, d.password_set ? "Password on: phones log in" : "No password: set one on the phone page");

  // Forget button: needs a second tap within 5 s; nothing to forget = disabled.
  if (g_forget_armed && lv_tick_elaps(g_forget_armed_at) > 5000) g_forget_armed = false;
  if (!d.ssid[0]) {
    g_forget_armed = false;
    forget_look(d.hotspot ? "Setup hotspot is on" : "No network to forget", C_CARD, C_MUTED);
  } else if (g_forget_armed) {
    forget_look(LV_SYMBOL_WARNING " Tap again to forget Wi-Fi", C_ALERT_BORDER, C_TEXT);
  } else {
    forget_look("Forget Wi-Fi and start setup", C_CHIP, C_ALERT);
  }

  if (g_pw_armed && lv_tick_elaps(g_pw_armed_at) > 5000) g_pw_armed = false;
  if (!d.password_set) {
    g_pw_armed = false;
    lv_obj_add_flag(g_pw, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_remove_flag(g_pw, LV_OBJ_FLAG_HIDDEN);
    set_text(g_pw_lbl, g_pw_armed ? "Tap again" : "Remove");
    lv_obj_set_style_bg_color(g_pw, g_pw_armed ? C_ALERT_BORDER : C_CHIP, 0);
    lv_obj_set_style_text_color(g_pw_lbl, g_pw_armed ? C_TEXT : C_ALERT, 0);
  }
}

static void pw_cb(lv_event_t*) {
  if (!g_pw_armed) {
    g_pw_armed = true;
    g_pw_armed_at = lv_tick_get();
  } else {
    g_pw_armed = false;
    api_clear_password();
    set_text(g_pw_lbl, "...");
    return;
  }
  refresh_settings();
}

static void forget_cb(lv_event_t*) {
  DeviceInfo d;
  if (!api_get_device_info(&d) || !d.ssid[0]) return;
  if (!g_forget_armed) {
    g_forget_armed = true;
    g_forget_armed_at = lv_tick_get();
  } else {
    g_forget_armed = false;
    api_forget_wifi();
    forget_look("Forgetting...", C_CARD, C_MUTED);
    return;
  }
  refresh_settings();
}

static void build_settings() {
  g_settings = make_screen();
  lv_obj_t* top = make_row(g_settings, 24);
  make_label(top, LV_SYMBOL_SETTINGS "  Settings", &lv_font_montserrat_16, C_TEXT);
  make_kid_buttons(top);

  lv_obj_t* wifi = make_info_card(g_settings, "Wi-Fi");
  g_set_wifi = make_info_line(wifi, &lv_font_montserrat_14, C_TEXT);
  g_set_wifi2 = make_info_line(wifi, &lv_font_montserrat_12, C_MUTED);
  g_set_clock = make_info_line(make_info_card(g_settings, "Clock"), &lv_font_montserrat_14, C_TEXT);
  g_set_store = make_info_line(make_info_card(g_settings, "Storage"), &lv_font_montserrat_14, C_TEXT);
  lv_obj_t* dev = make_info_card(g_settings, "Device");
  g_set_dev = make_info_line(dev, &lv_font_montserrat_12, C_MUTED);
  lv_obj_t* pw_row = make_row(dev, 28);
  g_set_pw = make_label(pw_row, "", &lv_font_montserrat_12, C_MUTED);
  g_pw = make_button(pw_row, "", &lv_font_montserrat_12, C_CHIP, C_ALERT, 84, 28);
  g_pw_lbl = lv_obj_get_child(g_pw, 0);
  lv_obj_add_event_cb(g_pw, pw_cb, LV_EVENT_CLICKED, NULL);
  lv_obj_add_flag(g_pw, LV_OBJ_FLAG_HIDDEN);

  g_forget = make_button(g_settings, "", &lv_font_montserrat_14, C_CHIP, C_ALERT, LV_PCT(100), 44);
  g_forget_lbl = lv_obj_get_child(g_forget, 0);
  lv_obj_add_event_cb(g_forget, forget_cb, LV_EVENT_CLICKED, NULL);

  lv_obj_t* sp = lv_obj_create(g_settings);   // pushes the nav bar to the bottom
  lv_obj_remove_style_all(sp);
  lv_obj_set_width(sp, 1);
  lv_obj_set_flex_grow(sp, 1);
  make_nav(g_settings, 3);
}

// ---------- fish buddy: its screen ----------
// The fish, big, with what it says in a speech card. Tapping the fish shows the next line.
static lv_obj_t *g_buddy, *g_fish_big, *g_bud_name, *g_bud_mood, *g_bud_card, *g_bud_say, *g_bud_more;
static lv_obj_t *g_bud_back, *g_bud_adult, *g_bud_nav;   // back and nav hidden in kid mode, adult shown
static void pin_adult_cb(lv_event_t*);
static Buddy g_bud;
static int   g_bud_line = 0;

static void buddy_show() {
  if (g_bud.n == 0) return;
  if (g_bud_line >= g_bud.n) g_bud_line = 0;
  lv_color_t c = mood_color(g_bud.mood);
  set_text(g_bud_name, g_names.fish_name);
  set_text(g_bud_mood, mood_name(g_bud.mood));
  lv_obj_set_style_text_color(g_bud_mood, c, 0);
  lv_obj_set_style_border_color(g_bud_card, c, 0);
  set_text(g_bud_say, g_bud.line[g_bud_line]);
  set_text(g_bud_more, g_bud.n > 1 ? "Tap me to hear more!" : "");
  set_fish_mood(g_fish_big, g_bud.mood);
}

static void buddy_open_cb(lv_event_t*) {
  g_bud_line = 0;
  buddy_show();
  lv_screen_load(g_buddy);
}

static void buddy_next_cb(lv_event_t*) {
  if (g_bud.n == 0) return;
  g_bud_line = (g_bud_line + 1) % g_bud.n;
  buddy_show();
}

static void build_buddy() {
  g_buddy = make_screen();

  lv_obj_t* hdr = lv_obj_create(g_buddy);
  lv_obj_remove_style_all(hdr);
  lv_obj_remove_flag(hdr, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(hdr, LV_PCT(100), 36);
  lv_obj_set_flex_flow(hdr, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(hdr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(hdr, 10, 0);
  g_bud_back = make_button(hdr, LV_SYMBOL_LEFT, &lv_font_montserrat_16, C_CHIP, C_TEXT, 44, 36);
  lv_obj_add_event_cb(g_bud_back, back_cb, LV_EVENT_CLICKED, NULL);
  // Kid mode: the way out, for grown-ups (the PIN pad).
  g_bud_adult = make_button(hdr, LV_SYMBOL_SETTINGS, &lv_font_montserrat_16, C_CHIP, C_MUTED, 44, 36);
  lv_obj_add_event_cb(g_bud_adult, pin_adult_cb, LV_EVENT_CLICKED, NULL);
  lv_obj_add_flag(g_bud_adult, LV_OBJ_FLAG_HIDDEN);
  g_bud_name = make_label(hdr, "", &lv_font_montserrat_24, C_TEXT);
  lv_obj_set_flex_grow(g_bud_name, 1);
  lv_label_set_long_mode(g_bud_name, LV_LABEL_LONG_DOT);   // a long name doesn't push the mood off
  g_bud_mood = make_label(hdr, "", &lv_font_montserrat_16, C_TEXT);

  g_bud_card = make_card(g_buddy, LV_PCT(100), LV_SIZE_CONTENT, 12);
  lv_obj_set_style_border_width(g_bud_card, 2, 0);
  lv_obj_set_style_radius(g_bud_card, 16, 0);
  lv_obj_set_style_pad_row(g_bud_card, 6, 0);
  g_bud_say = make_label(g_bud_card, "", &lv_font_montserrat_16, C_TEXT);
  lv_obj_set_width(g_bud_say, LV_PCT(100));
  lv_label_set_long_mode(g_bud_say, LV_LABEL_LONG_WRAP);
  g_bud_more = make_label(g_bud_card, "", &lv_font_montserrat_12, C_MUTED);

  g_fish_big = make_fish(g_buddy, LV_PCT(100), 100, MOOD_CURIOUS);
  lv_obj_set_flex_grow(g_fish_big, 1);
  lv_obj_add_event_cb(g_fish_big, buddy_next_cb, LV_EVENT_CLICKED, NULL);

  make_nav(g_buddy, 0);
  g_bud_nav = lv_obj_get_child(g_buddy, -1);
}

// Every second: what the fish feels and says (both fish), from the same snapshot as Home.
static void refresh_buddy(const Snapshot& s) {
  uint32_t extra = s.have_data ? lv_tick_elaps(s.fetched_ms) / 1000 : 0;
  int hour = -1;
  if (s.clock_ok) {
    time_t t = (time_t)(s.now_epoch + extra);
    struct tm lt;
    localtime_r(&t, &lt);
    hour = lt.tm_hour;
  }
  Mood before = g_bud.mood;
  bool first = g_bud.n == 0;
  buddy_read(s, g_names.fish_name, hour, extra, &g_bud);
  if (!first && g_bud.mood != before) g_bud_line = 0;   // something new to say first
  set_fish_mood(g_fish_home, g_bud.mood);
  if (lv_screen_active() == g_buddy || first) buddy_show();
}

// ---------- kid mode ----------
// With a PIN set (kidlock.h), the screen shows only the fish buddy: no back button, no nav
// bar. A grown-up taps the settings button there and enters the PIN; the whole UI is then
// open until "Lock now" (Settings), or 5 minutes without a touch. The PIN is chosen on the
// screen (Settings, "Kid mode"); a forgotten one is turned off from the phone page.
static const uint32_t KID_RELOCK_MS = 5 * 60 * 1000;
static bool g_kid_locked = false;
static int  g_kid_seen = -1;   // api_kid_mode() at the last tick; -1 before the first

static void show_if(lv_obj_t* o, bool on) {
  if (on) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
  else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

static void kid_apply() {
  show_if(g_bud_back, !g_kid_locked);
  show_if(g_bud_nav, !g_kid_locked);
  show_if(g_bud_adult, g_kid_locked);
  if (g_kid_locked && lv_screen_active() != g_buddy) {
    g_bud_line = 0;
    buddy_show();
    lv_screen_load(g_buddy);
  }
}

static void kid_lock() {
  g_kid_locked = true;
  kid_apply();
}

// The PIN pad: to unlock, or to choose a PIN (twice).
enum PinMode { PIN_UNLOCK, PIN_NEW, PIN_AGAIN };
static lv_obj_t *g_pin, *g_pin_title, *g_pin_dots, *g_pin_msg;
static PinMode g_pin_mode = PIN_UNLOCK;
static char    g_pin_buf[KidLock::PIN_LEN + 1], g_pin_first[KidLock::PIN_LEN + 1];

static void pin_show(const char* msg, lv_color_t c) {
  char dots[16] = "";
  size_t n = strlen(g_pin_buf);
  for (size_t i = 0; i < KidLock::PIN_LEN; i++) strcat(dots, i < n ? "* " : "- ");
  dots[strlen(dots) - 1] = 0;
  set_text(g_pin_dots, dots);
  if (msg) {
    set_text(g_pin_msg, msg);
    lv_obj_set_style_text_color(g_pin_msg, c, 0);
  }
}

static void pin_open(PinMode m) {
  g_pin_mode = m;
  g_pin_buf[0] = 0;
  set_text(g_pin_title, m == PIN_UNLOCK ? "Grown-ups: enter the PIN"
                       : m == PIN_NEW  ? "Kid mode: choose a 4-digit PIN"
                                       : "Enter the same PIN again");
  pin_show(m == PIN_UNLOCK ? "" : "Kid mode shows only the fish. The PIN opens everything else.", C_MUTED);
  lv_screen_load(g_pin);
}

static void pin_adult_cb(lv_event_t*) { pin_open(PIN_UNLOCK); }

static void pin_submit() {
  if (g_pin_mode == PIN_UNLOCK) {
    KidTry r = api_kid_try(g_pin_buf);
    g_pin_buf[0] = 0;
    if (r == KID_OK) {
      g_kid_locked = false;
      kid_apply();
      lv_screen_load(g_home);
      return;
    }
    char msg[64];
    if (r == KID_WAIT) snprintf(msg, sizeof msg, "Too many tries. Wait %u s.", (unsigned)api_kid_wait_s());
    else snprintf(msg, sizeof msg, "%s", r == KID_BUSY ? "Busy, try again." : "That's not the PIN.");
    pin_show(msg, C_ALERT);
  } else if (g_pin_mode == PIN_NEW) {
    snprintf(g_pin_first, sizeof g_pin_first, "%s", g_pin_buf);
    g_pin_mode = PIN_AGAIN;
    g_pin_buf[0] = 0;
    set_text(g_pin_title, "Enter the same PIN again");
    pin_show("", C_MUTED);
  } else if (!strcmp(g_pin_buf, g_pin_first)) {
    api_kid_set(g_pin_first);
    memset(g_pin_first, 0, sizeof g_pin_first);
    g_pin_buf[0] = 0;
    g_kid_seen = 1;
    kid_lock();
  } else {
    g_pin_mode = PIN_NEW;
    g_pin_buf[0] = 0;
    set_text(g_pin_title, "Kid mode: choose a 4-digit PIN");
    pin_show("They didn't match. Choose one again.", C_ALERT);
  }
}

static void pin_key_cb(lv_event_t* e) {
  const char* k = (const char*)lv_event_get_user_data(e);
  size_t n = strlen(g_pin_buf);
  if (!strcmp(k, "Cancel")) {
    g_pin_buf[0] = 0;
    if (g_pin_mode == PIN_UNLOCK) lv_screen_load(g_buddy);
    else { refresh_settings(); lv_screen_load(g_settings); }
    return;
  }
  if (!strcmp(k, "Del")) {
    if (n) g_pin_buf[n - 1] = 0;
    pin_show(nullptr, C_MUTED);
    return;
  }
  if (n >= KidLock::PIN_LEN) return;
  g_pin_buf[n] = k[0];
  g_pin_buf[n + 1] = 0;
  pin_show(nullptr, C_MUTED);
  if (n + 1 == KidLock::PIN_LEN) pin_submit();
}

static void build_pin() {
  g_pin = make_screen();
  lv_obj_set_flex_align(g_pin, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  g_pin_title = make_label(g_pin, "", &lv_font_montserrat_16, C_TEXT);
  g_pin_dots = make_label(g_pin, "", &lv_font_montserrat_48, C_TEXT);
  g_pin_msg = make_label(g_pin, "", &lv_font_montserrat_12, C_MUTED);
  lv_obj_set_width(g_pin_msg, LV_PCT(100));
  lv_label_set_long_mode(g_pin_msg, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_align(g_pin_msg, LV_TEXT_ALIGN_CENTER, 0);

  lv_obj_t* pad = lv_obj_create(g_pin);
  lv_obj_remove_style_all(pad);
  lv_obj_remove_flag(pad, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(pad, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(pad, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_set_style_pad_row(pad, 8, 0);
  lv_obj_set_style_pad_column(pad, 8, 0);
  static const char* const KEYS[12] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "Cancel", "0", "Del"};
  for (const char* k : KEYS) {
    bool digit = k[0] >= '0' && k[0] <= '9';
    lv_obj_t* b = make_button(pad, k, digit ? &lv_font_montserrat_24 : &lv_font_montserrat_14,
                              C_CHIP, digit ? C_TEXT : C_MUTED, 96, 64);
    lv_obj_add_event_cb(b, pin_key_cb, LV_EVENT_CLICKED, (void*)k);
  }
}

// Settings' title row: "Kid mode" (choose a PIN), or "Lock now" and "Turn off" once it's on.
static lv_obj_t *g_kid_btn, *g_kid_btn_lbl, *g_kid_off;

static void kid_btn_cb(lv_event_t*) {
  if (api_kid_mode()) kid_lock();
  else pin_open(PIN_NEW);
}

static void kid_off_cb(lv_event_t*) {
  api_kid_clear();
  g_kid_seen = 0;
  g_kid_locked = false;
  kid_apply();
  refresh_settings();
}

static void refresh_kid_buttons() {
  bool on = api_kid_mode();
  set_text(g_kid_btn_lbl, on ? "Lock now" : "Kid mode");
  show_if(g_kid_off, on);
}

static void make_kid_buttons(lv_obj_t* row) {
  lv_obj_t* box = lv_obj_create(row);
  lv_obj_remove_style_all(box);
  lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(box, LV_SIZE_CONTENT, LV_PCT(100));
  lv_obj_set_flex_flow(box, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(box, 6, 0);
  g_kid_off = make_button(box, "Turn off", &lv_font_montserrat_12, C_CHIP, C_ALERT, 72, 24);
  lv_obj_add_event_cb(g_kid_off, kid_off_cb, LV_EVENT_CLICKED, NULL);
  g_kid_btn = make_button(box, "Kid mode", &lv_font_montserrat_12, C_CHIP, C_TEXT, 80, 24);
  g_kid_btn_lbl = lv_obj_get_child(g_kid_btn, 0);
  lv_obj_add_event_cb(g_kid_btn, kid_btn_cb, LV_EVENT_CLICKED, NULL);
  lv_obj_add_flag(g_kid_off, LV_OBJ_FLAG_HIDDEN);
}

// Every second: lock at boot and when it's turned on, unlock when a phone turned it off,
// lock again after a while without a touch.
static void refresh_kid() {
  bool on = api_kid_mode();
  if (g_kid_seen != (int)on) {
    g_kid_locked = on;
    g_kid_seen = on;
    kid_apply();
    if (lv_screen_active() == g_settings) refresh_settings();
  }
  if (on && !g_kid_locked && lv_display_get_inactive_time(NULL) > KID_RELOCK_MS) kid_lock();
}

// ---------- firmware update overlay ----------
// Over every screen (LVGL's top layer) while a phone sends a firmware file, and while the
// board restarts into it. It takes the taps too: saves wait until the update is done.
static lv_obj_t *g_upd, *g_upd_lbl;

static void build_update_overlay() {
  g_upd = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(g_upd);
  lv_obj_set_size(g_upd, LV_PCT(100), LV_PCT(100));
  lv_obj_set_style_bg_color(g_upd, C_BG, 0);
  lv_obj_set_style_bg_opa(g_upd, LV_OPA_COVER, 0);
  lv_obj_add_flag(g_upd, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_flag(g_upd, LV_OBJ_FLAG_HIDDEN);
  g_upd_lbl = make_label(g_upd, "", &lv_font_montserrat_16, C_TEXT);
  lv_obj_set_width(g_upd_lbl, LV_PCT(90));
  lv_label_set_long_mode(g_upd_lbl, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_align(g_upd_lbl, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_center(g_upd_lbl);
}

static void refresh_update_overlay(const Snapshot& s) {
  if (!s.updating) {
    lv_obj_add_flag(g_upd, LV_OBJ_FLAG_HIDDEN);
    return;
  }
  char buf[120];
  if (s.updating == 1)
    snprintf(buf, sizeof buf, LV_SYMBOL_DOWNLOAD " Updating firmware\n\n%u%%\n\nDon't unplug the screen.",
             (unsigned)s.update_pct);
  else
    snprintf(buf, sizeof buf, LV_SYMBOL_REFRESH " Restarting into\nthe new firmware...");
  if (strcmp(lv_label_get_text(g_upd_lbl), buf)) lv_label_set_text(g_upd_lbl, buf);
  lv_obj_remove_flag(g_upd, LV_OBJ_FLAG_HIDDEN);
}

// ---------- refresh timer ----------
static void tick_cb(lv_timer_t*) {
  Snapshot s = {};   // fields a data layer leaves out read as zero, not stack garbage
  api_get_snapshot(&s);
  api_get_settings(&g_names);
  refresh_update_overlay(s);
  refresh_home(s);
  refresh_buddy(s);
  refresh_kid();
  if (lv_screen_active() == g_settings) refresh_settings();
  // Trends: redraw every minute (ages move on, a phone may have logged one).
  if (lv_screen_active() == g_trends && !g_tr_waiting && lv_tick_elaps(g_tr_asked_at) > 60000) trends_request();

  static uint32_t seen = 0;
  uint32_t seq = api_result_seq();
  if (seq != seen) {
    seen = seq;
    bool ok = api_result_ok();
    char msg[72];
    const char* head = g_undoing ? (ok ? "Undone" : LV_SYMBOL_WARNING " Not undone")
                                 : (ok ? LV_SYMBOL_OK " Saved" : LV_SYMBOL_WARNING " Not saved");
    snprintf(msg, sizeof msg, "%s%s%s%s", head, g_saving[0] ? ": " : "", g_saving,
             !ok && !s.storage_ok ? " - storage error" : "");
    lv_label_set_text(g_result, msg);
    lv_obj_set_style_text_color(g_result, !ok ? C_ALERT : g_undoing ? C_MUTED : C_OK, 0);
    if (ok && !g_undoing) {   // offer Undo for a while
      lv_obj_remove_flag(g_undo, LV_OBJ_FLAG_HIDDEN);
      g_undo_at = lv_tick_get();
    }
    g_undoing = false;
  }
  if (!lv_obj_has_flag(g_undo, LV_OBJ_FLAG_HIDDEN) && lv_tick_elaps(g_undo_at) > UNDO_MS) undo_hide();
}

void ui_init() {
  build_home();
  build_log();
  build_settings();
  build_trends();
  build_buddy();
  build_pin();
  build_update_overlay();
  lv_screen_load(g_home);
  lv_timer_create(tick_cb, 1000, NULL);
}
