#include "check.h"
#include "json.h"
#include "params.h"
#include "sha256.h"

using namespace hm;

static std::string expand(const char* schema, const std::string& seed) {
  JVal s;
  std::string err;
  std::string out;
  if (!json_parse(schema, s, err)) {
    return "json:" + err;
  }
  if (!params_expand(s, seed, out, err)) {
    return "err:" + err;
  }
  return out;
}

static bool rejected(const char* schema, const std::string& seed) {
  return expand(schema, seed).rfind("err:", 0) == 0;
}

void test_params() {
  CHECK(!is_prime_u64(0));
  CHECK(!is_prime_u64(1));
  CHECK(is_prime_u64(2));
  CHECK(is_prime_u64(1000000007));
  CHECK(is_prime_u64(1000000009));
  // Carmichael number.
  CHECK(!is_prime_u64(561));
  // Strong pseudoprime to bases 2, 3, 5 and 7.
  CHECK(!is_prime_u64(3215031751ULL));
  // Strong pseudoprime to every base from 2 to 23.
  CHECK(!is_prime_u64(3825123056546413051ULL));
  // Largest prime below 2^64.
  CHECK(is_prime_u64(18446744073709551557ULL));
  CHECK(!is_prime_u64(18446744073709551555ULL));
  CHECK_EQ(gcd_u64(84, 36), (uint64_t)12);

  // Golden vectors from an independent Python implementation of the spec in
  // params.h.
  std::string seed = seed_derive("test-key", 42, 7, 1);
  CHECK_EQ(hex_encode((const uint8_t*)seed.data(), 32),
           std::string("93ef831f92a81821a21e496fd1717b714e3c6743"
                       "150b7fe8d591fa1e3de6eb34"));

  const char* schema = R"({
    "a": {"type": "int", "min": 2, "max": 50},
    "p": {"type": "prime", "min": 1000, "max": 100000},
    "c": {"type": "int", "min": 1, "max": 100, "coprime_with": "p"}
  })";
  CHECK_EQ(expand(schema, seed), std::string(R"({"a":49,"c":63,"p":34673})"));

  // Key order in the schema does not matter.
  const char* reordered = R"({
    "c": {"coprime_with": "p", "max": 100, "min": 1, "type": "int"},
    "p": {"type": "prime", "min": 1000, "max": 100000},
    "a": {"type": "int", "min": 2, "max": 50}
  })";
  CHECK_EQ(expand(reordered, seed),
           std::string(R"({"a":49,"c":63,"p":34673})"));

  std::string bytes;
  for (int i = 0; i < 32; i++) {
    bytes += (char)i;
  }
  CHECK_EQ(expand(R"({"z": {"type": "int",
                            "min": -1000000000000000000,
                            "max": 1000000000000000000}})",
                  bytes),
           std::string(R"({"z":513504634859855074})"));
  CHECK_EQ(expand(R"({"big": {"type": "prime",
                              "min": 100000000000000000,
                              "max": 1000000000000000000}})",
                  bytes),
           std::string(R"({"big":973674465453422563})"));

  // Range and determinism over many seeds.
  const char* small = R"({
    "x": {"type": "int", "min": -3, "max": 3},
    "q": {"type": "prime", "min": 2, "max": 30}
  })";
  bool ok = true;
  for (int user = 1; user <= 200 && ok; user++) {
    std::string sd = seed_derive("k", user, 1, 1);
    std::string params = expand(small, sd);
    JVal v;
    std::string err;
    int64_t x;
    int64_t q;
    ok = json_parse(params, v, err) && json_int(*json_get(v, "x"), x) &&
         json_int(*json_get(v, "q"), q);
    ok = ok && x >= -3 && x <= 3;
    ok = ok && q >= 2 && q <= 30 && is_prime_u64((uint64_t)q);
    ok = ok && params == expand(small, sd);
  }
  CHECK(ok);
  CHECK_EQ(expand(R"({"k": {"type": "int", "min": 5, "max": 5}})", seed),
           std::string(R"({"k":5})"));
  CHECK_EQ(expand("{}", seed), std::string("{}"));

  // No prime in [24, 28].
  CHECK(rejected(R"({"p": {"type": "prime", "min": 24, "max": 28}})", seed));
  CHECK(rejected(R"({"a": {"type": "float", "min": 1, "max": 2}})", seed));
  CHECK(rejected(R"({"a": {"type": "int", "min": 3, "max": 2}})", seed));
  CHECK(rejected(R"({"a": {"type": "int", "min": 1,
                          "max": 2000000000000000000}})",
                 seed));
  CHECK(rejected(R"({"a": {"type": "int", "min": 1, "max": 9,
                          "coprime_with": "zz"}})",
                 seed));
  CHECK(rejected(R"({
    "a": {"type": "int", "min": 1, "max": 9, "coprime_with": "b"},
    "b": {"type": "int", "min": 1, "max": 9, "coprime_with": "a"}
  })",
                 seed));
  CHECK(rejected(R"({"a": {"type": "int", "min": 1, "max": 9}})", "short"));
}
