// lpjoc_tests 入口：遍历注册表的全部 LPJOC_TEST，汇总 PASS/FAIL。
#include <cstdio>
#include <vector>

#include "lpjoc_test.h"

namespace lpjoc_test {
std::vector<TestReg>& registry() {
  static std::vector<TestReg> r;
  return r;
}
}  // namespace lpjoc_test

int main() {
  auto& reg = lpjoc_test::registry();
  int failedCases = 0;
  for (auto& t : reg) {
    const int before = lpjoc_test::g_failures;
    std::printf("[ RUN  ] %s\n", t.name);
    t.fn();
    const bool ok = (lpjoc_test::g_failures == before);
    if (!ok) ++failedCases;
    std::printf("[ %s ] %s\n", ok ? " OK " : "FAIL", t.name);
  }
  std::printf("\n== lpjoc_tests: %zu test cases, %d checks, %d failures ==\n", reg.size(),
              lpjoc_test::g_checks, lpjoc_test::g_failures);
  std::printf("-- %zu/%zu cases passed --\n", reg.size() - failedCases, reg.size());
  return failedCases == 0 ? 0 : 1;
}