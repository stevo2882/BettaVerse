#include "kidlock.h"
#include "sha256.h"
#include <stdio.h>
#include <string.h>

static void to_hex(const uint8_t* b, size_t n, char* out) {
  static const char* d = "0123456789abcdef";
  for (size_t i = 0; i < n; i++) {
    out[i * 2] = d[b[i] >> 4];
    out[i * 2 + 1] = d[b[i] & 15];
  }
  out[n * 2] = 0;
}

static bool from_hex(const char* s, uint8_t* out, size_t n) {
  if (strlen(s) != n * 2) return false;
  for (size_t i = 0; i < n * 2; i++) {
    char c = s[i];
    int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
    if (v < 0) return false;
    if (i % 2 == 0) out[i / 2] = (uint8_t)(v << 4);
    else out[i / 2] |= (uint8_t)v;
  }
  return true;
}

bool KidLock::valid(const char* pin) {
  if (!pin || strlen(pin) != PIN_LEN) return false;
  for (size_t i = 0; i < PIN_LEN; i++)
    if (pin[i] < '0' || pin[i] > '9') return false;
  return true;
}

void KidLock::hash(const char* pin, uint8_t out[32]) const {
  Sha256 s;
  sha256_init(&s);
  sha256_update(&s, salt_, sizeof salt_);
  sha256_update(&s, pin, strlen(pin));
  sha256_final(&s, out);
  for (uint32_t i = 1; i < ITERATIONS; i++) {
    sha256_init(&s);
    sha256_update(&s, out, 32);
    sha256_update(&s, salt_, sizeof salt_);
    sha256_final(&s, out);
  }
}

bool KidLock::load_file(const char* path) {
  FILE* f = fopen(path, "rb");
  if (!f) return false;
  char line[160] = "";
  size_t n = fread(line, 1, sizeof line - 1, f);
  fclose(f);
  line[n] = 0;
  char salt[40], h[72];
  unsigned version = 0;
  on_ = true;   // a file is there: kid mode was turned on, even if it's unreadable
  damaged_ = !(sscanf(line, "aqhq-kid %u %39s %71s", &version, salt, h) == 3 && version == 1 &&
               from_hex(salt, salt_, sizeof salt_) && from_hex(h, hash_, sizeof hash_));
  return true;
}

void KidLock::begin(const char* dir) {
  dir_ = dir;
  on_ = damaged_ = false;
  fails_ = 0;
  wait_until_ = 0;
  // kid.tmp alone: a power cut between removing kid.txt and renaming (see set)
  if (!load_file((dir_ + "/kid.txt").c_str())) load_file((dir_ + "/kid.tmp").c_str());
}

bool KidLock::set(const char* pin, const uint8_t salt[16]) {
  if (!valid(pin)) return false;
  KidLock next = *this;
  memcpy(next.salt_, salt, sizeof next.salt_);
  next.hash(pin, next.hash_);
  char s[33], h[65], line[128];
  to_hex(next.salt_, sizeof next.salt_, s);
  to_hex(next.hash_, sizeof next.hash_, h);
  snprintf(line, sizeof line, "aqhq-kid 1 %s %s\n", s, h);

  std::string tmp = dir_ + "/kid.tmp", path = dir_ + "/kid.txt";
  FILE* f = fopen(tmp.c_str(), "wb");
  if (!f) return false;
  size_t len = strlen(line);
  bool ok = fwrite(line, 1, len, f) == len;
  ok = fclose(f) == 0 && ok;
  if (!ok) { remove(tmp.c_str()); return false; }
  if (rename(tmp.c_str(), path.c_str()) != 0) {   // file systems that won't rename over a file
    remove(path.c_str());
    if (rename(tmp.c_str(), path.c_str()) != 0) return false;   // kid.tmp stays: begin() reads it
  }
  next.on_ = true;
  next.damaged_ = false;
  next.fails_ = 0;
  next.wait_until_ = 0;
  *this = next;
  return true;
}

bool KidLock::clear() {
  remove((dir_ + "/kid.txt").c_str());
  remove((dir_ + "/kid.tmp").c_str());
  FILE* f = fopen((dir_ + "/kid.txt").c_str(), "rb");
  if (f) { fclose(f); return false; }
  on_ = damaged_ = false;
  fails_ = 0;
  wait_until_ = 0;
  return true;
}

uint32_t KidLock::wait_s(uint32_t up_s) const { return up_s < wait_until_ ? wait_until_ - up_s : 0; }

KidLock::Result KidLock::check(const char* pin, uint32_t up_s) {
  if (!on_) return OFF;
  if (wait_s(up_s)) return WAIT;
  uint8_t h[32] = {};
  if (valid(pin)) hash(pin, h);
  unsigned char d = 0;   // constant time
  for (int i = 0; i < 32; i++) d |= (unsigned char)(h[i] ^ hash_[i]);
  if (valid(pin) && !damaged_ && d == 0) {
    fails_ = 0;
    return OK;
  }
  if (++fails_ >= MAX_FAILS) wait_until_ = up_s + WAIT_S;   // and again after each wrong one
  return WRONG;
}
