// Minimal unit test runner (no external dependencies).
#include "test_framework.h"

#include <cstdio>

namespace testfw {

std::vector<Test>& registry() {
    static std::vector<Test> tests;
    return tests;
}

int failures = 0;

}  // namespace testfw

int main() {
    int run = 0;
    for (const auto& t : testfw::registry()) {
        const int before = testfw::failures;
        t.fn();
        run++;
        std::printf("%s %s\n", testfw::failures == before ? "[ OK ]" : "[FAIL]", t.name);
    }
    std::printf("%d tests, %d failed checks\n", run, testfw::failures);
    return testfw::failures ? 1 : 0;
}
