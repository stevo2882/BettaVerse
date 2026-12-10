#pragma once
// The device password (portable: board, simulator, host tests). Optional: with none set,
// every route is open, as before. With one set, saves and settings from phones need a
// token from POST /api/login (web_api.cpp); viewing stays open. Forgotten? Remove it on
// the screen (Settings): whoever can touch the device is trusted.
//
// Stored as <dir>/auth.txt, one line:
//   aqhq-auth 1 <iterations> <salt: 32 hex> <hash: 64 hex>
// hash = SHA-256 of salt + password, then SHA-256 of (hash + salt) iterations - 1 more
// times. Written to auth.tmp and renamed, so a power cut leaves the old or the new file.
// A damaged file locks writes (no password matches) until it is removed on the screen.
#include <stddef.h>
#include <stdint.h>
#include <string>

class Auth {
 public:
  static const size_t   MIN_LEN = 8, MAX_LEN = 64;
  static const uint32_t ITERATIONS = 2000;
  static const int      MAX_FAILS = 5;     // wrong passwords in a row before a lock
  static const uint32_t LOCK_S = 60;       // then this long without trying

  enum Result { OK, WRONG, LOCKED, NOT_SET };

  void begin(const char* dir);   // loads the saved password, if any
  bool is_set() const { return set_; }

  // Set or change the password (8-64 printable ASCII characters; check with valid()).
  // salt: 16 random bytes. false: it couldn't be saved (the old one stays).
  bool set(const char* password, const uint8_t salt[16]);
  bool clear();                  // no password (Settings on the screen, or the phone)

  // A login attempt at uptime up_s. OK: *token is what the phone sends from then on.
  Result login(const char* password, uint32_t up_s, std::string* token);
  uint32_t locked_for(uint32_t up_s) const;   // seconds until logging in is allowed again
  // Is this token good for writes? Always true with no password set.
  bool token_ok(const std::string& token) const;
  std::string token() const;     // the current token ("" with no password)

  static bool valid(const char* password);

 private:
  bool        save_line(const char* line);
  bool        load_file(const char* path);
  void        hash(const char* password, uint8_t out[32]) const;
  std::string dir_;
  bool        set_ = false;
  bool        damaged_ = false;
  uint32_t    iterations_ = ITERATIONS;
  uint8_t     salt_[16] = {};
  uint8_t     hash_[32] = {};
  int         fails_ = 0;
  uint32_t    lock_until_ = 0;
};
