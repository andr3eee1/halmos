#include "json.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace hm {

struct JP {
  const char* p;
  const char* e;
  const char* b;
  std::string err;
};

static const int MAX_DEPTH = 64;

static void ws(JP& j) {
  while (j.p < j.e &&
         (*j.p == ' ' || *j.p == '\t' || *j.p == '\n' || *j.p == '\r')) {
    j.p++;
  }
}

static bool fail(JP& j, const char* m) {
  if (j.err.empty()) {
    j.err = std::string(m) + " at offset " + std::to_string(j.p - j.b);
  }
  return false;
}

static void put_utf8(std::string& o, uint32_t c) {
  if (c < 0x80) {
    o += (char)c;
  } else if (c < 0x800) {
    o += (char)(0xc0 | c >> 6);
    o += (char)(0x80 | (c & 63));
  } else if (c < 0x10000) {
    o += (char)(0xe0 | c >> 12);
    o += (char)(0x80 | (c >> 6 & 63));
    o += (char)(0x80 | (c & 63));
  } else {
    o += (char)(0xf0 | c >> 18);
    o += (char)(0x80 | (c >> 12 & 63));
    o += (char)(0x80 | (c >> 6 & 63));
    o += (char)(0x80 | (c & 63));
  }
}

static bool hex4(JP& j, uint32_t& v) {
  if (j.e - j.p < 4) {
    return fail(j, "truncated \\u escape");
  }
  v = 0;
  for (int i = 0; i < 4; i++) {
    char c = *j.p++;
    v <<= 4;
    if (c >= '0' && c <= '9') {
      v |= c - '0';
    } else if (c >= 'a' && c <= 'f') {
      v |= c - 'a' + 10;
    } else if (c >= 'A' && c <= 'F') {
      v |= c - 'A' + 10;
    } else {
      return fail(j, "bad \\u escape");
    }
  }
  return true;
}

static bool str(JP& j, std::string& o) {
  if (j.p >= j.e || *j.p != '"') {
    return fail(j, "expected string");
  }
  j.p++;
  while (j.p < j.e) {
    unsigned char c = (unsigned char)*j.p++;
    if (c == '"') {
      return true;
    }
    if (c < 0x20) {
      return fail(j, "control character in string");
    }
    if (c != '\\') {
      o += (char)c;
      continue;
    }
    if (j.p >= j.e) {
      break;
    }
    char x = *j.p++;
    switch (x) {
      case '"':
        o += '"';
        break;
      case '\\':
        o += '\\';
        break;
      case '/':
        o += '/';
        break;
      case 'b':
        o += '\b';
        break;
      case 'f':
        o += '\f';
        break;
      case 'n':
        o += '\n';
        break;
      case 'r':
        o += '\r';
        break;
      case 't':
        o += '\t';
        break;
      case 'u': {
        uint32_t u;
        if (!hex4(j, u)) {
          return false;
        }
        if (u >= 0xd800 && u < 0xdc00) {
          uint32_t lo;
          if (j.e - j.p < 2 || j.p[0] != '\\' || j.p[1] != 'u') {
            return fail(j, "unpaired surrogate");
          }
          j.p += 2;
          if (!hex4(j, lo)) {
            return false;
          }
          if (lo < 0xdc00 || lo >= 0xe000) {
            return fail(j, "bad low surrogate");
          }
          u = 0x10000 + ((u - 0xd800) << 10) + (lo - 0xdc00);
        } else if (u >= 0xdc00 && u < 0xe000) {
          return fail(j, "unpaired surrogate");
        }
        put_utf8(o, u);
        break;
      }
      default:
        return fail(j, "bad escape");
    }
  }
  return fail(j, "unterminated string");
}

static bool num(JP& j, std::string& o) {
  const char* s = j.p;
  if (j.p < j.e && *j.p == '-') {
    j.p++;
  }
  if (j.p >= j.e) {
    return fail(j, "bad number");
  }
  if (*j.p == '0') {
    j.p++;
  } else if (*j.p >= '1' && *j.p <= '9') {
    while (j.p < j.e && *j.p >= '0' && *j.p <= '9') {
      j.p++;
    }
  } else {
    return fail(j, "bad number");
  }
  if (j.p < j.e && *j.p == '.') {
    j.p++;
    if (j.p >= j.e || *j.p < '0' || *j.p > '9') {
      return fail(j, "bad fraction");
    }
    while (j.p < j.e && *j.p >= '0' && *j.p <= '9') {
      j.p++;
    }
  }
  if (j.p < j.e && (*j.p == 'e' || *j.p == 'E')) {
    j.p++;
    if (j.p < j.e && (*j.p == '+' || *j.p == '-')) {
      j.p++;
    }
    if (j.p >= j.e || *j.p < '0' || *j.p > '9') {
      return fail(j, "bad exponent");
    }
    while (j.p < j.e && *j.p >= '0' && *j.p <= '9') {
      j.p++;
    }
  }
  o.assign(s, j.p);
  return true;
}

static bool lit(JP& j, const char* w) {
  size_t n = strlen(w);
  if ((size_t)(j.e - j.p) < n || memcmp(j.p, w, n)) {
    return fail(j, "bad literal");
  }
  j.p += n;
  return true;
}

static bool val(JP& j, JVal& v, int depth) {
  if (depth > MAX_DEPTH) {
    return fail(j, "nesting too deep");
  }
  ws(j);
  if (j.p >= j.e) {
    return fail(j, "unexpected end");
  }
  char c = *j.p;
  if (c == '{') {
    v.t = J_OBJ;
    j.p++;
    ws(j);
    if (j.p < j.e && *j.p == '}') {
      j.p++;
      return true;
    }
    for (;;) {
      ws(j);
      std::string k;
      if (!str(j, k)) {
        return false;
      }
      ws(j);
      if (j.p >= j.e || *j.p != ':') {
        return fail(j, "expected ':'");
      }
      j.p++;
      JVal x;
      if (!val(j, x, depth + 1)) {
        return false;
      }
      for (auto& kv : v.obj) {
        if (kv.first == k) {
          return fail(j, "duplicate key");
        }
      }
      v.obj.emplace_back(std::move(k), std::move(x));
      ws(j);
      if (j.p < j.e && *j.p == ',') {
        j.p++;
        continue;
      }
      if (j.p < j.e && *j.p == '}') {
        j.p++;
        return true;
      }
      return fail(j, "expected ',' or '}'");
    }
  }
  if (c == '[') {
    v.t = J_ARR;
    j.p++;
    ws(j);
    if (j.p < j.e && *j.p == ']') {
      j.p++;
      return true;
    }
    for (;;) {
      JVal x;
      if (!val(j, x, depth + 1)) {
        return false;
      }
      v.arr.push_back(std::move(x));
      ws(j);
      if (j.p < j.e && *j.p == ',') {
        j.p++;
        continue;
      }
      if (j.p < j.e && *j.p == ']') {
        j.p++;
        return true;
      }
      return fail(j, "expected ',' or ']'");
    }
  }
  if (c == '"') {
    v.t = J_STR;
    return str(j, v.s);
  }
  if (c == 't') {
    v.t = J_BOOL;
    v.b = true;
    return lit(j, "true");
  }
  if (c == 'f') {
    v.t = J_BOOL;
    v.b = false;
    return lit(j, "false");
  }
  if (c == 'n') {
    v.t = J_NULL;
    return lit(j, "null");
  }
  v.t = J_NUM;
  return num(j, v.s);
}

bool json_parse(const std::string& text, JVal& out, std::string& err) {
  JP j{text.data(), text.data() + text.size(), text.data(), ""};
  out = JVal();
  if (!val(j, out, 0)) {
    err = j.err;
    return false;
  }
  ws(j);
  if (j.p != j.e) {
    fail(j, "trailing characters");
    err = j.err;
    return false;
  }
  return true;
}

const JVal* json_get(const JVal& o, const char* key) {
  if (o.t != J_OBJ) {
    return nullptr;
  }
  for (auto& kv : o.obj) {
    if (kv.first == key) {
      return &kv.second;
    }
  }
  return nullptr;
}

bool json_int(const JVal& v, int64_t& out) {
  if (v.t != J_NUM) {
    return false;
  }
  if (v.s.find_first_of(".eE") != std::string::npos) {
    return false;
  }
  errno = 0;
  char* end = nullptr;
  long long x = strtoll(v.s.c_str(), &end, 10);
  if (errno || *end) {
    return false;
  }
  out = x;
  return true;
}

bool json_double(const JVal& v, double& out) {
  if (v.t != J_NUM) {
    return false;
  }
  out = strtod(v.s.c_str(), nullptr);
  return true;
}

std::string json_quote(const std::string& s) {
  std::string o = "\"";
  for (unsigned char c : s) {
    switch (c) {
      case '"':
        o += "\\\"";
        break;
      case '\\':
        o += "\\\\";
        break;
      case '\n':
        o += "\\n";
        break;
      case '\r':
        o += "\\r";
        break;
      case '\t':
        o += "\\t";
        break;
      default:
        if (c < 0x20) {
          char b[8];
          snprintf(b, sizeof b, "\\u%04x", c);
          o += b;
        } else {
          o += (char)c;
        }
    }
  }
  return o + "\"";
}

std::string json_dump(const JVal& v) {
  switch (v.t) {
    case J_NULL:
      return "null";
    case J_BOOL:
      return v.b ? "true" : "false";
    case J_NUM:
      return v.s;
    case J_STR:
      return json_quote(v.s);
    case J_ARR: {
      std::string o = "[";
      for (size_t i = 0; i < v.arr.size(); i++) {
        if (i) {
          o += ',';
        }
        o += json_dump(v.arr[i]);
      }
      return o + "]";
    }
    case J_OBJ: {
      std::vector<const std::pair<std::string, JVal>*> kv;
      for (auto& x : v.obj) {
        kv.push_back(&x);
      }
      std::sort(kv.begin(), kv.end(), [](auto* a, auto* b) {
        return a->first < b->first;
      });
      std::string o = "{";
      for (size_t i = 0; i < kv.size(); i++) {
        if (i) {
          o += ',';
        }
        o += json_quote(kv[i]->first) + ':' + json_dump(kv[i]->second);
      }
      return o + "}";
    }
  }
  return "null";
}

}  // namespace hm
