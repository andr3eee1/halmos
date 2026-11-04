// Minimal strict JSON (RFC 8259) reader plus string escaping for writers.
// Numbers keep their source text so 64-bit integers round-trip exactly.
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace hm {

enum JType { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ };

struct JVal {
  JType t = J_NULL;
  bool b = false;
  std::string s;  // J_STR: decoded text, J_NUM: literal text
  std::vector<JVal> arr;
  std::vector<std::pair<std::string, JVal>> obj;
};

bool json_parse(const std::string& text, JVal& out, std::string& err);
const JVal* json_get(const JVal& o, const char* key);
// True when v is a number literal without fraction/exponent that fits int64.
bool json_int(const JVal& v, int64_t& out);
bool json_double(const JVal& v, double& out);
std::string json_quote(const std::string& s);
// Canonical compact form: object keys sorted, no whitespace.
std::string json_dump(const JVal& v);

}  // namespace hm
