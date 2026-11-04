#include <cstring>

#include "check.h"
#include "json.h"
#include "sha256.h"
#include "solvers.h"

using namespace hm;

static std::string sha_hex(const std::string& s) {
  uint8_t h[32];
  sha256(s.data(), s.size(), h);
  return hex_encode(h, 32);
}

static std::string hmac_hex(const std::string& k, const std::string& m) {
  uint8_t h[32];
  hmac_sha256(k.data(), k.size(), m.data(), m.size(), h);
  return hex_encode(h, 32);
}

static std::string solve(const char* key, const char* params) {
  JVal p;
  std::string err;
  if (!json_parse(params, p, err)) {
    return "json:" + err;
  }
  SolveOut o = solver_find(key)->fn(p);
  return o.ok ? o.answer : "err:" + o.err;
}

static std::string norm(const char* s) {
  std::string o, e;
  return normalize_answer(s, o, e) ? o : "!";
}

void test_core() {
  // FIPS 180-4 / NIST vectors.
  CHECK_EQ(sha_hex(""),
           "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  CHECK_EQ(sha_hex("abc"),
           "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  CHECK_EQ(sha_hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"),
           "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
  CHECK_EQ(sha_hex(std::string(1000000, 'a')),
           "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
  // RFC 4231 test cases 1, 2 and 6 (key longer than the block).
  CHECK_EQ(hmac_hex(std::string(20, '\x0b'), "Hi There"),
           "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7");
  CHECK_EQ(hmac_hex("Jefe", "what do ya want for nothing?"),
           "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
  CHECK_EQ(hmac_hex(std::string(131, '\xaa'),
                    "Test Using Larger Than Block-Size Key - Hash Key First"),
           "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54");

  std::string raw;
  CHECK(hex_decode("00ff10Ab", raw));
  CHECK_EQ(raw.size(), (size_t)4);
  CHECK_EQ((int)(unsigned char)raw[1], 255);
  CHECK(!hex_decode("abc", raw));
  CHECK(!hex_decode("zz", raw));

  JVal v;
  std::string err;
  // JSON escapes: é as é, an emoji as a surrogate pair, and \n.
  const char* doc = R"({"a":7, "b":[1,2.5,-3e2], "s":"xé😀\n",
                     "t":true, "n":null})";
  CHECK(json_parse(doc, v, err));
  int64_t i = 0;
  CHECK(json_int(*json_get(v, "a"), i));
  CHECK_EQ(i, (int64_t)7);
  CHECK(!json_int(json_get(v, "b")->arr[1], i));
  CHECK_EQ(json_get(v, "s")->s, std::string("x\xc3\xa9\xf0\x9f\x98\x80\n"));
  // Canonical dump: sorted keys, raw UTF-8, control characters escaped.
  std::string dumped =
      std::string(R"({"a":7,"b":[1,2.5,-3e2],"n":null,"s":"x)") +
      "\xc3\xa9\xf0\x9f\x98\x80" + R"(\n","t":true})";
  CHECK_EQ(json_dump(v), dumped);
  CHECK(json_parse(R"({"big":9223372036854775807})", v, err));
  CHECK(json_int(*json_get(v, "big"), i));
  CHECK_EQ(i, (int64_t)9223372036854775807LL);
  CHECK(json_parse(R"({"big":9223372036854775808})", v, err));
  CHECK(!json_int(*json_get(v, "big"), i));
  CHECK(!json_parse(R"({"a":1,})", v, err));
  CHECK(!json_parse(R"({"a":1,"a":2})", v, err));
  CHECK(!json_parse("[01]", v, err));
  CHECK(!json_parse(R"("\ud800")", v, err));  // unpaired surrogate
  CHECK(!json_parse("{} x", v, err));
  CHECK(!json_parse(std::string(100, '[') + std::string(100, ']'), v, err));

  // Master solvers A-C.
  CHECK_EQ(solve("modular_tower", R"({"a":7,"b":12,"p":1009})"),
           std::string("767"));
  CHECK_EQ(solve("modular_tower", R"({"a":-2,"b":3,"p":11})"),
           std::string("3"));
  CHECK_EQ(solve("modular_tower", R"({"a":5,"b":0,"p":13})"), std::string("1"));
  CHECK_EQ(solve("modular_tower",
                 R"({"a":123456789,"b":1000000006,"p":1000000007})"),
           std::string("1"));  // Fermat
  // 2^61 = 2305843009213693952; needs 128-bit products below a 10^18 modulus.
  CHECK_EQ(solve("modular_tower", R"({"a":2,"b":61,"p":1000000000000000000})"),
           std::string("305843009213693952"));
  CHECK(solve("modular_tower", R"({"a":7,"b":-1,"p":1009})").rfind("err:", 0) ==
        0);
  CHECK(solve("modular_tower", R"({"a":7,"p":1009})").rfind("err:", 0) == 0);
  CHECK_EQ(solve("lattice_paths", R"({"a":2,"b":2,"p":1009})"),
           std::string("6"));
  CHECK_EQ(solve("lattice_paths", R"({"a":3,"b":7,"p":7})"),
           std::string("1"));  // C(10,3)=120 = 1 mod 7 (Lucas)
  CHECK_EQ(solve("lattice_paths", R"({"a":10,"b":10,"p":1000000007})"),
           std::string("184756"));
  CHECK_EQ(solve("lattice_paths", R"({"a":4,"b":3,"p":5})"),
           std::string("0"));  // C(7,4)=35 = 0 mod 5
  CHECK(solve("lattice_paths", R"({"a":2,"b":2,"p":1000})").rfind("err:", 0) ==
        0);
  CHECK_EQ(solve("linear_congruence", R"({"a":3,"b":4,"m":7})"),
           std::string("6"));
  CHECK_EQ(solve("linear_congruence", R"({"a":6,"b":4,"m":10})"),
           std::string("4"));
  CHECK_EQ(solve("linear_congruence", R"({"a":2,"b":3,"m":4})"),
           std::string("-1"));
  CHECK_EQ(solve("linear_congruence", R"({"a":0,"b":0,"m":9})"),
           std::string("0"));
  CHECK_EQ(solve("linear_congruence", R"({"a":0,"b":5,"m":9})"),
           std::string("-1"));
  CHECK_EQ(solve("linear_congruence", R"({"a":-3,"b":1,"m":7})"),
           std::string("2"));  // -3*2 = -6 = 1 mod 7
  CHECK(solver_find("nope") == nullptr);

  CHECK_EQ(norm("  42 "), std::string("42"));
  CHECK_EQ(norm("+0007"), std::string("7"));
  CHECK_EQ(norm("-0"), std::string("0"));
  CHECK_EQ(norm("84/36"), std::string("7/3"));
  CHECK_EQ(norm("-10/5"), std::string("-2"));
  CHECK_EQ(norm("0/9"), std::string("0"));
  CHECK_EQ(norm("123456789012345678901234567890123456789012345678901234567890"),
           std::string(
               "123456789012345678901234567890123456789012345678901234567890"));
  CHECK_EQ(norm("1/0"), std::string("!"));
  CHECK_EQ(norm("1.5"), std::string("!"));
  CHECK_EQ(norm("--1"), std::string("!"));
  CHECK_EQ(norm(""), std::string("!"));
  CHECK_EQ(norm("2 / 3"), std::string("!"));
}
