#pragma once
// Settings anyone can change from the phone page (POST /api/settings), without building
// their own firmware: the tank's name, the fish's name and the temperature probe's pin.
// Portable (board, simulator, host tests).
//
// Each one has a default from the build (config.h on the board) that applies until it's
// saved; a saved one wins from then on, whatever firmware runs.
// Stored as <dir>/settings.txt (in flash, next to auth.txt, card or not):
//   aqhq-settings 1
//   tank_name=Betta tank        only the settings that were saved
//   fish_name=Finn
//   probe_pin=17                -1: no probe
//   end
// Written to settings.tmp and renamed, as auth.txt. A file without its "end" (cut short) is
// ignored; so is a line with a value this firmware wouldn't accept, or one it doesn't know.
#include <stddef.h>
#include <string>

enum { TANK_NAME_MAX = 24, FISH_NAME_MAX = 16 };   // characters; the phone page's maxlength too

struct DeviceSettings {
  char tank_name[TANK_NAME_MAX + 1];
  char fish_name[FISH_NAME_MAX + 1];
  int  probe_pin;   // the GPIO the DS18B20's data wire is on, -1: none
};

class Settings {
 public:
  // GPIOs the board brings out that nothing on it uses (ends with -1). Left out: display and
  // touch (1, 3, 4, 8, 21, 38-40, 45, 47, 48), microSD (10-13), the battery's divider (5),
  // USB and serial (19, 20, 43, 44), flash and PSRAM (26-37), strapping pins (0, 3, 45, 46),
  // and the audio chip's (2, 41, 42).
  static const int PROBE_PINS[];

  // Loads what was saved over the build's defaults. Works without storage (defaults only).
  void begin(const char* dir, const char* tank_name, const char* fish_name, int probe_pin);
  const DeviceSettings& get() const { return now_; }
  int  default_probe_pin() const { return default_.probe_pin; }

  // Saves the ones given (null: leave it as it is). They must be valid. false: not saved,
  // and nothing changed.
  bool save(const char* tank_name, const char* fish_name, const int* probe_pin);

  // 1 to max printable ASCII characters (the screen's font has no others), no space at
  // either end.
  static bool valid_name(const char* s, size_t max);
  bool valid_pin(int pin) const;   // -1, one of PROBE_PINS, or the build's own

 private:
  bool           load_file(const char* path);
  std::string    dir_;
  DeviceSettings default_ = {"", "", -1};
  DeviceSettings now_ = {"", "", -1};
  bool           has_tank_ = false, has_fish_ = false, has_pin_ = false;   // saved ones
};
