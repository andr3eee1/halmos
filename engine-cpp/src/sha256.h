// SHA-256 (FIPS 180-4) and HMAC-SHA256 (RFC 2104).
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace hm {

struct Sha256 {
  uint32_t h[8];
  uint8_t buf[64];
  uint64_t len;
  size_t fill;
};

void sha256_init(Sha256& s);
void sha256_update(Sha256& s, const void* data, size_t n);
void sha256_final(Sha256& s, uint8_t out[32]);
void sha256(const void* data, size_t n, uint8_t out[32]);
void hmac_sha256(const void* key, size_t klen, const void* msg, size_t mlen,
                 uint8_t out[32]);

std::string hex_encode(const uint8_t* p, size_t n);
bool hex_decode(const std::string& s, std::string& out);

}  // namespace hm
