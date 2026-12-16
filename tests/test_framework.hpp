#pragma once

#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

namespace meridian::testing {

struct TestCase {
    std::string name;
    std::function<void()> fn;
};

std::vector<TestCase>& registry();
int register_test(const char* name, std::function<void()> fn);

#define MERIDIAN_TEST(name)                                                         \
    static void test_fn_##name();                                                   \
    static int test_reg_##name =                                                    \
        ::meridian::testing::register_test(#name, &test_fn_##name);                 \
    static void test_fn_##name()

#define MERIDIAN_ASSERT(cond)                                                       \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::fprintf(stderr, "[FAIL] %s:%d: Assertion failed: %s\n",            \
                         __FILE__, __LINE__, #cond);                                \
            std::abort();                                                           \
        }                                                                           \
    } while (0)

} // namespace meridian::testing
