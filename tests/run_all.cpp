#include <cstring>

#include "expect.h"

std::vector<TestCase>& test_registry() {
    static std::vector<TestCase> r;
    return r;
}
int g_test_failures = 0;

int main(int argc, char** argv) {
    int ran = 0, failed = 0;
    for (const TestCase& t : test_registry()) {
        if (argc > 1 && std::strstr(t.name, argv[1]) == nullptr) continue;
        const int before = g_test_failures;
        t.fn();
        ++ran;
        if (g_test_failures != before) {
            ++failed;
            std::printf("FAIL %s\n", t.name);
        }
    }
    std::printf("%d tests, %d failed\n", ran, failed);
    return failed ? 1 : 0;
}
