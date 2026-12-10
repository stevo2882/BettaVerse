#include "auth.h"
#include "sha256.h"
#include <stdio.h>
#include <stdlib.h>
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

bool Auth::valid(const char* p) {
  size_t n = strlen(p);
  if (n < MIN_LEN || n > MAX_LEN) return false;
  for (size_t i = 0; i < n; i++)
    if (p[i] < 0x20 || p[i] > 0x7e) return false;
  return true;
}

void Auth::hash(const char* password, uint8_t out[32]) const {
  Sha256 s;
  sha256_init(&s);
  sha256_update(&s, salt_, sizeof salt_);
  sha256_update(&s, password, strlen(password));
  sha256_final(&s, out);
  for (uint32_t i = 1; i < iterations_; i++) {
    sha256_init(&s);
    sha256_update(&s, out, 32);
    sha256_update(&s, salt_, sizeof salt_);
    sha256_final(&s, out);
  }
}

bool Auth::load_file(const char* path) {
  FILE* f = fopen(path, "rb");
  if (!f) return false;
  char line[200] = "";
  size_t n = fread(line, 1, sizeof line - 1, f);
  fclose(f);
  line[n] = 0;
  char salt[40], h[72];
  unsigned version = 0, iter = 0;
  set_ = true;   // a file is there: a password was set, even if it's unreadable
  if (sscanf(line, "aqhq-auth %u %u %39s %71s", &version, &iter, salt, h) == 4 && version == 1 && iter >= 1 &&
      iter <= 1000000 && from_hex(salt, salt_, sizeof salt_) && from_hex(h, hash_, sizeof hash_)) {
    iterations_ = iter;
    damaged_ = false;
  } else {
    damaged_ = true;
  }
  return true;
}

void Auth::begin(const char* dir) {
  dir_ = dir;
  set_ = damaged_ = false;
  fails_ = 0;
  lock_until_ = 0;
  // auth.tmp alone: a power cut between removing auth.txt and renaming (see save_line)
  if (!load_file((dir_ + "/auth.txt").c_str())) load_file((dir_ + "/auth.tmp").c_str());
}

bool Auth::save_line(const char* line) {
  std::string tmp = dir_ + "/auth.tmp", path = dir_ + "/auth.txt";
  FILE* f = fopen(tmp.c_str(), "wb");
  if (!f) return false;
  size_t len = strlen(line);
  bool ok = fwrite(line, 1, len, f) == len;
  ok = fclose(f) == 0 && ok;
  if (!ok) { remove(tmp.c_str()); return false; }
  if (rename(tmp.c_str(), path.c_str()) != 0) {   // file systems that won't rename over a file
    remove(path.c_str());
    if (rename(tmp.c_str(), path.c_str()) != 0) return false;   // auth.tmp stays: begin() reads it
  }
  return true;
}

bool Auth::set(const char* password, const uint8_t salt[16]) {
  if (!valid(password)) return false;
  Auth next = *this;
  memcpy(next.salt_, salt, sizeof next.salt_);
  next.iterations_ = ITERATIONS;
  next.hash(password, next.hash_);
  char s[33], h[65], line[160];
  to_hex(next.salt_, sizeof next.salt_, s);
  to_hex(next.hash_, sizeof next.hash_, h);
  snprintf(line, sizeof line, "aqhq-auth 1 %u %s %s\n", (unsigned)next.iterations_, s, h);
  if (!save_line(line)) return false;
  next.set_ = true;
  next.damaged_ = false;
  next.fails_ = 0;
  next.lock_until_ = 0;
  *this = next;
  return true;
}

bool Auth::clear() {
  remove((dir_ + "/auth.txt").c_str());
  remove((dir_ + "/auth.tmp").c_str());
  FILE* f = fopen((dir_ + "/auth.txt").c_str(), "rb");
  if (f) { fclose(f); return false; }
  set_ = damaged_ = false;
  fails_ = 0;
  lock_until_ = 0;
  return true;
}

uint32_t Auth::locked_for(uint32_t up_s) const { return up_s < lock_until_ ? lock_until_ - up_s : 0; }

// Constant time, so how much of a token matched can't be timed.
static bool same(const std::string& a, const std::string& b) {
  if (a.size() != b.size()) return false;
  unsigned char d = 0;
  for (size_t i = 0; i < a.size(); i++) d |= (unsigned char)(a[i] ^ b[i]);
  return d == 0;
}

Auth::Result Auth::login(const char* password, uint32_t up_s, std::string* token) {
  if (!set_) return NOT_SET;
  if (locked_for(up_s)) return LOCKED;
  uint8_t h[32];
  hash(password, h);
  char a[65], b[65];
  to_hex(h, 32, a);
  to_hex(hash_, 32, b);
  if (!damaged_ && same(a, b)) {
    fails_ = 0;
    if (token) *token = this->token();
    return OK;
  }
  if (++fails_ >= MAX_FAILS) lock_until_ = up_s + LOCK_S;   // and again after each wrong one
  return WRONG;
}

std::string Auth::token() const {
  if (!set_ || damaged_) return "";
  Sha256 s;
  sha256_init(&s);
  sha256_update(&s, "aqhq-token\n", 11);
  sha256_update(&s, salt_, sizeof salt_);
  sha256_update(&s, hash_, sizeof hash_);
  uint8_t t[32];
  sha256_final(&s, t);
  char hex[65];
  to_hex(t, sizeof t, hex);
  return hex;
}

bool Auth::token_ok(const std::string& token) const {
  if (!set_) return true;
  if (damaged_) return false;
  return same(token, this->token());
}
