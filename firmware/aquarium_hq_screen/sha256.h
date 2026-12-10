#pragma once
// SHA-256 (FIPS 180-4), portable: the same code hashes the device password on the board,
// in the simulator and in the host tests.
#include <stddef.h>
#include <stdint.h>

struct Sha256 {
  uint32_t h[8];
  uint8_t  buf[64];
  uint64_t bytes;
  size_t   n;   // bytes in buf
};

void sha256_init(Sha256* s);
void sha256_update(Sha256* s, const void* data, size_t len);
void sha256_final(Sha256* s, uint8_t out[32]);
void sha256(const void* data, size_t len, uint8_t out[32]);
