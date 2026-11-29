// Minimal test runner: TEST(name) registers a case, CHECK/CHECK_EQ record
// failures without aborting, and main() returns non-zero if any case failed.
// Header-only so each test binary needs no extra link step; include it from
// exactly one translation unit per binary or define TEST_MAIN_NO_MAIN in the rest.
#pragma once

#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace testing {

struct Case {
    const char* name;
    void (*fn)();
};

inline std::vector<Case>& registry() {
    static std::vector<Case> cases;
    return cases;
}

// Failures recorded since the counter was last reset.
inline int& failures() {
    static int count = 0;
    return count;
}

inline bool& quiet() {
    static bool value = false;
    return value;
}

inline void fail(const char* file, int line, const std::string& what) {
    ++failures();
    if (quiet()) {
        return;
    }
    std::fprintf(stderr, "  FAIL %s:%d: %s\n", file, line, what.c_str());
}

// Runs fn and reports whether it recorded no failures. Recorded failures are
// discarded so a deliberately failing case does not fail the run.
inline bool run_isolated(const std::function<void()>& fn) {
    const int before = failures();
    const bool was_quiet = quiet();
    quiet() = true;
    fn();
    quiet() = was_quiet;
    const bool passed = failures() == before;
    failures() = before;
    return passed;
}

struct Registrar {
    Registrar(const char* name, void (*fn)()) { registry().push_back({name, fn}); }
};

inline int run_all() {
    int failed_cases = 0;
    for (const Case& c : registry()) {
        const int before = failures();
        c.fn();
        const bool ok = failures() == before;
        std::printf("[%s] %s\n", ok ? " OK " : "FAIL", c.name);
        if (!ok) {
            ++failed_cases;
        }
    }
    std::printf("%zu cases, %d failed\n", registry().size(), failed_cases);
    return failed_cases == 0 ? 0 : 1;
}

}  // namespace testing

#define TEST(name)                                                   \
    static void test_##name();                                       \
    static ::testing::Registrar registrar_##name(#name, test_##name); \
    static void test_##name()

#define CHECK(cond)                                                 \
    do {                                                            \
        if (!(cond)) {                                              \
            ::testing::fail(__FILE__, __LINE__, "CHECK(" #cond ")"); \
        }                                                           \
    } while (0)

#define CHECK_EQ(a, b)                                                           \
    do {                                                                         \
        if (!((a) == (b))) {                                                     \
            ::testing::fail(__FILE__, __LINE__, "CHECK_EQ(" #a ", " #b ")");     \
        }                                                                        \
    } while (0)

#ifndef TEST_MAIN_NO_MAIN
int main() { return ::testing::run_all(); }
#endif
