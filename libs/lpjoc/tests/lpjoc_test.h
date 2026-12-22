#pragma once
// lpjoc_tests 极简测试框架（无第三方依赖）。
// 用法：
//   LPJOC_TEST(my_case) { CHECK_EQ(1 + 1, 2); CHECK_NEAR(x, 1.0, 1e-6); }
// 每个 test_*.cpp 文件由 CMake 的 file(GLOB tests/*.cpp) 自动纳入。
#include <cmath>
#include <cstdio>
#include <sstream>
#include <string>
#include <vector>

namespace lpjoc_test {

struct TestReg {
  const char* name;
  void (*fn)();
};

std::vector<TestReg>& registry();
inline int g_checks = 0;
inline int g_failures = 0;

struct Registrar {
  Registrar(const char* n, void (*f)()) { registry().push_back({n, f}); }
};

template <typename T>
std::string toStr(const T& v) {
  std::ostringstream os;
  os.precision(9);
  os << v;
  return os.str();
}
inline std::string toStr(const char* s) { return s ? std::string(s) : std::string("(null)"); }

}  // namespace lpjoc_test

#define LPJOC_TEST(name)                                                   \
  static void lpjoc_test_##name();                                         \
  static ::lpjoc_test::Registrar lpjoc_reg_##name(#name, &lpjoc_test_##name); \
  static void lpjoc_test_##name()

#define CHECK_TRUE(cond)                                                              \
  do {                                                                                \
    ::lpjoc_test::g_checks++;                                                         \
    if (!(cond)) {                                                                    \
      ::lpjoc_test::g_failures++;                                                     \
      std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                  \
    }                                                                                 \
  } while (0)

#define CHECK_FALSE(cond) CHECK_TRUE(!(cond))

#define CHECK_EQ(a, b)                                                                \
  do {                                                                                \
    ::lpjoc_test::g_checks++;                                                         \
    const auto _va = (a);                                                             \
    const auto _vb = (b);                                                             \
    if (!(_va == _vb)) {                                                              \
      ::lpjoc_test::g_failures++;                                                     \
      std::printf("  FAIL %s:%d: %s == %s  (got %s vs %s)\n", __FILE__, __LINE__,     \
                  #a, #b, ::lpjoc_test::toStr(_va).c_str(), ::lpjoc_test::toStr(_vb).c_str());        \
    }                                                                                 \
  } while (0)

#define CHECK_NE(a, b) CHECK_TRUE((a) != (b))

#define CHECK_NEAR(a, b, tol)                                                         \
  do {                                                                                \
    ::lpjoc_test::g_checks++;                                                         \
    const double _va = static_cast<double>(a);                                        \
    const double _vb = static_cast<double>(b);                                        \
    const double _tol = static_cast<double>(tol);                                     \
    if (!(std::fabs(_va - _vb) <= _tol)) {                                            \
      ::lpjoc_test::g_failures++;                                                     \
      std::printf("  FAIL %s:%d: |%s(%g) - %s(%g)| > %g\n", __FILE__, __LINE__,       \
                  #a, _va, #b, _vb, _tol);                                            \
    }                                                                                 \
  } while (0)

#define CHECK_GE(a, b) CHECK_TRUE((a) >= (b))
#define CHECK_LE(a, b) CHECK_TRUE((a) <= (b))