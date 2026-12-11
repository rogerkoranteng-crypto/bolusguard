// Minimal test registry: TEST(name) { CHECK(...); }
#pragma once
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

struct TestCase {
    const char* name;
    std::function<void()> fn;
};
std::vector<TestCase>& test_registry();
extern int g_test_failures;

struct TestReg {
    TestReg(const char* n, std::function<void()> f) { test_registry().push_back({n, std::move(f)}); }
};

#define TEST(name)                                     \
    static void name();                                \
    static TestReg name##_reg(#name, name);            \
    static void name()

#define CHECK(cond)                                                                        \
    do {                                                                                   \
        if (!(cond)) {                                                                     \
            ++g_test_failures;                                                             \
            std::printf("    %s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond);       \
        }                                                                                  \
    } while (0)

#define CHECK_EQ(a, b)                                                                     \
    do {                                                                                   \
        const auto va_ = (a);                                                              \
        const auto vb_ = (b);                                                              \
        if (!(va_ == vb_)) {                                                               \
            ++g_test_failures;                                                             \
            std::printf("    %s:%d: %s == %s failed (%lld vs %lld)\n", __FILE__, __LINE__, #a, #b, \
                        static_cast<long long>(va_), static_cast<long long>(vb_));         \
        }                                                                                  \
    } while (0)
