#pragma once
// mini_test.h · 零依赖单测桩（项目内共用；不引入 Catch2 等外部下载依赖）
// 用法：
//   TEST_CASE("suite / name") { CHECK(expr); CHECK_NEAR(a, b, eps); }
//   在其中一个 TU 写 int main() { return mt::runAll("binary"); }
#include <cmath>
#include <cstdio>
#include <exception>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <type_traits>
#include <vector>

namespace mt {

struct Case {
  const char* suite;
  const char* name;
  void (*fn)();
};

inline std::vector<Case>& registry() {
  static std::vector<Case> r;
  return r;
}
inline int& failures() {
  static int f = 0;
  return f;
}
inline int& checks() {
  static int c = 0;
  return c;
}
struct Fatal {};

struct Registrar {
  Registrar(const char* s, const char* n, void (*f)()) { registry().push_back({s, n, f}); }
};

inline void reportFail(const char* file, int line, const std::string& msg) {
  ++failures();
  std::cerr << "    FAIL " << file << ":" << line << "  " << msg << "\n";
}

template <class T> std::string toStr(const T& v) {
  if constexpr (std::is_enum_v<T>) {
    return std::to_string(static_cast<long long>(v));
  } else {
    std::ostringstream o;
    o.precision(9);
    o << v;
    return o.str();
  }
}
inline std::string toStr(bool v) { return v ? "true" : "false"; }
inline std::string toStr(float v) {
  std::ostringstream o;
  o.precision(7);
  o << v;
  return o.str();
}

inline int runAll(const char* binary) {
  std::cout << "== " << binary << " : " << registry().size() << " test cases ==\n";
  int passedCases = 0;
  for (const auto& c : registry()) {
    const int failBefore = failures();
    try {
      c.fn();
    } catch (const Fatal&) {
      // 已在 REQUIRE 处记录
    } catch (const std::exception& e) {
      reportFail(c.suite, 0, std::string("unhandled exception: ") + e.what());
    } catch (...) {
      reportFail(c.suite, 0, "unhandled unknown exception");
    }
    if (failures() == failBefore) {
      ++passedCases;
    } else {
      std::cout << "  [FAILED] " << c.suite << " :: " << c.name << "\n";
    }
  }
  std::cout << "-- " << passedCases << "/" << registry().size() << " cases passed, " << checks()
            << " checks, " << failures() << " failures --\n";
  return failures() == 0 ? 0 : 1;
}

} // namespace mt

#define MT_CAT2(a, b) a##b
#define MT_CAT(a, b) MT_CAT2(a, b)

#define TEST_CASE(name)                                                                \
  static void MT_CAT(mt_test_, __LINE__)();                                            \
  static ::mt::Registrar MT_CAT(mt_reg_, __LINE__)(__FILE__, name, &MT_CAT(mt_test_, __LINE__)); \
  static void MT_CAT(mt_test_, __LINE__)()

#define CHECK(expr)                                                                    \
  do {                                                                                 \
    ++::mt::checks();                                                                  \
    if (!(expr)) ::mt::reportFail(__FILE__, __LINE__, "CHECK(" #expr ") failed");      \
  } while (0)

#define REQUIRE(expr)                                                                  \
  do {                                                                                 \
    ++::mt::checks();                                                                  \
    if (!(expr)) {                                                                     \
      ::mt::reportFail(__FILE__, __LINE__, "REQUIRE(" #expr ") failed");               \
      throw ::mt::Fatal{};                                                             \
    }                                                                                  \
  } while (0)

#define CHECK_EQ(a, b)                                                                 \
  do {                                                                                 \
    ++::mt::checks();                                                                  \
    const auto mt_a = (a);                                                             \
    const auto mt_b = (b);                                                             \
    if (!(mt_a == mt_b))                                                               \
      ::mt::reportFail(__FILE__, __LINE__,                                             \
                       std::string("CHECK_EQ(" #a ", " #b ") ") + ::mt::toStr(mt_a) + " != " + ::mt::toStr(mt_b)); \
  } while (0)

#define CHECK_NEAR(a, b, eps)                                                          \
  do {                                                                                 \
    ++::mt::checks();                                                                  \
    const double mt_a = static_cast<double>(a);                                        \
    const double mt_b = static_cast<double>(b);                                        \
    if (!(std::fabs(mt_a - mt_b) <= static_cast<double>(eps)))                         \
      ::mt::reportFail(__FILE__, __LINE__,                                             \
                       std::string("CHECK_NEAR(" #a ", " #b ") ") + ::mt::toStr(mt_a) + " vs " + ::mt::toStr(mt_b) + " (eps " + ::mt::toStr(static_cast<double>(eps)) + ")"); \
  } while (0)