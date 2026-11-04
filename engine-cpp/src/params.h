// Deterministic expansion of a 32-byte instance seed into template parameters.
//
// Seed (computed by the API, which alone holds SEED_HMAC_KEY):
//   seed = HMAC-SHA256(key, "halmos:v1:" + user_id + ":" + problem_id + ":" +
//   template_version)
//
// Expansion (this file is the reference implementation; other languages must
// reproduce it bit-for-bit):
//   For parameter `name`, draw number k (k = 0,1,2,..., decimal) is
//     u_k = first 8 bytes, big-endian, of HMAC-SHA256(seed, name + ":" + k)
//   int   in [min,max]:  span = max-min+1, limit = 2^64 - (2^64 mod span);
//                        first u_k < limit gives min + u_k mod span
//   prime in [min,max]:  repeat the int draw (continuing k) until the value is
//   prime "coprime_with": "<other>" repeats draws until gcd(value, other) = 1;
//   the
//                   referenced parameter must not itself use coprime_with.
//   Independent parameters are expanded first, then dependent ones; each
//   parameter's stream depends only on its own name, so JSON key order is
//   irrelevant.
#pragma once
#include <cstdint>
#include <string>

#include "json.h"

namespace hm {

const int64_t PARAM_ABS_MAX = 1000000000000000000LL;  // |min|,|max| <= 1e18

bool is_prime_u64(uint64_t n);
uint64_t gcd_u64(uint64_t a, uint64_t b);
// schema: {"a":{"type":"int","min":2,"max":50},
// "p":{"type":"prime","min":1000,"max":100000}, ...} out: canonical JSON object
// with sorted keys, e.g. {"a":7,"p":1009}
bool params_expand(const JVal& schema, const std::string& seed32,
                   std::string& out, std::string& err);
std::string seed_derive(const std::string& key, int64_t user_id,
                        int64_t problem_id, int template_version);

}  // namespace hm
