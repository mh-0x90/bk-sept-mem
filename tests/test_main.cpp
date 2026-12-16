#include "test_framework.hpp"
#include <cstdio>

namespace meridian::testing {

std::vector<TestCase>& registry() {
    static std::vector<TestCase> cases;
    return cases;
}

int register_test(const char* name, std::function<void()> fn) {
    registry().push_back(TestCase{name, std::move(fn)});
    return static_cast<int>(registry().size());
}

} // namespace meridian::testing

int main() {
    auto& tests = meridian::testing::registry();
    std::printf("Running %zu Meridian test cases...\n", tests.size());
    size_t passed = 0;
    for (const auto& tc : tests) {
        tc.fn();
        ++passed;
        std::printf("  [PASS] %s\n", tc.name.c_str());
    }
    std::printf("All %zu/%zu tests passed.\n", passed, tests.size());
    return 0;
}
