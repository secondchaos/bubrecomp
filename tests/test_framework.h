#pragma once

#include <cstdio>
#include <vector>

namespace testfw {

struct Test {
    const char* name;
    void (*fn)();
};

std::vector<Test>& registry();
extern int failures;

struct Registrar {
    Registrar(const char* n, void (*f)()) { registry().push_back({n, f}); }
};

}  // namespace testfw

#define TEST(name)                                                   \
    static void test_##name();                                       \
    static testfw::Registrar reg_##name(#name, &test_##name);        \
    static void test_##name()

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            std::printf("  %s:%d: check failed: %s\n", __FILE__, __LINE__, #cond);       \
            testfw::failures++;                                                          \
        }                                                                                \
    } while (0)

#define CHECK_EQ(a, b)                                                                              \
    do {                                                                                            \
        const auto va_ = (a);                                                                       \
        const auto vb_ = (b);                                                                       \
        if (!(va_ == vb_)) {                                                                        \
            std::printf("  %s:%d: %s == %s failed (%lld vs %lld)\n", __FILE__, __LINE__, #a, #b,    \
                        (long long)va_, (long long)vb_);                                            \
            testfw::failures++;                                                                     \
        }                                                                                           \
    } while (0)
