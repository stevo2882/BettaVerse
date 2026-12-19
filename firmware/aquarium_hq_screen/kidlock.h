#pragma once
// Kid mode's PIN (portable: board, simulator, host tests). With a PIN set, the screen
// shows only the fish buddy until a grown-up enters it (ui.cpp); phones are unaffected.
// It only keeps young kids out of the log and settings: 4 digits are no security.
// Forgotten? Turn kid mode off from the phone page (POST /api/kid-mode, which needs the
// device password if one is set).
//
// Stored as <dir>/kid.txt (in flash, next to auth.txt), one line:
//   aqhq-kid 1 <salt: 32 hex> <hash: 64 hex>
// hash = SHA-256 of salt + PIN, then SHA-256 of (hash + salt) ITERATIONS - 1 more times.
// Written to kid.tmp and renamed, as auth.txt. A damaged file keeps kid mode on with no PIN
// matching (it fails closed) until it's turned off from the phone.
#include <stddef.h>
#include <stdint.h>
#include <string>

class KidLock {
 public:
  static constexpr size_t   PIN_LEN = 4;
  static constexpr uint32_t ITERATIONS = 500;
  static constexpr int      MAX_FAILS = 5;   // wrong PINs in a row before a wait
  static constexpr uint32_t WAIT_S = 60;     // then this long without trying

  enum Result { OK, WRONG, WAIT, OFF };

  void begin(const char* dir);   // loads the saved PIN, if any
  bool on() const { return on_; }

  // Turn kid mode on with this PIN (valid()); salt: 16 random bytes. false: not saved.
  bool set(const char* pin, const uint8_t salt[16]);
  bool clear();                  // kid mode off. false: the file couldn't be removed

  Result   check(const char* pin, uint32_t up_s);   // a try at uptime up_s
  uint32_t wait_s(uint32_t up_s) const;             // seconds until trying is allowed again

  static bool valid(const char* pin);   // exactly PIN_LEN digits

 private:
  bool        load_file(const char* path);
  void        hash(const char* pin, uint8_t out[32]) const;
  std::string dir_;
  bool        on_ = false;
  bool        damaged_ = false;
  uint8_t     salt_[16] = {};
  uint8_t     hash_[32] = {};
  int         fails_ = 0;
  uint32_t    wait_until_ = 0;
};
