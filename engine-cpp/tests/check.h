// Dependency-free test harness.
#pragma once
#include <cstdio>
#include <string>

extern int g_pass, g_fail;

#define CHECK(c)                                                            \
  do {                                                                      \
    if (c)                                                                  \
      g_pass++;                                                             \
    else {                                                                  \
      g_fail++;                                                             \
      fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
    }                                                                       \
  } while (0)

#define CHECK_EQ(a, b)                                                  \
  do {                                                                  \
    auto va_ = (a);                                                     \
    auto vb_ = (b);                                                     \
    if (va_ == vb_)                                                     \
      g_pass++;                                                         \
    else {                                                              \
      g_fail++;                                                         \
      fprintf(stderr, "%s:%d: CHECK_EQ(%s, %s) failed: [%s] vs [%s]\n", \
              __FILE__, __LINE__, #a, #b, check_str(va_).c_str(),       \
              check_str(vb_).c_str());                                  \
    }                                                                   \
  } while (0)

inline std::string check_str(const std::string& s) {
  return s;
}

inline std::string check_str(const char* s) {
  return s;
}

inline std::string check_str(bool v) {
  return v ? "true" : "false";
}

template <typename T>
std::string check_str(T v) {
  return std::to_string(v);
}

void test_core();
void test_expr();
void test_ted();
void test_elommr();
void test_params();
void test_judge();
void test_proof();
void test_check();
void test_corpus();
