#include "test_main.hpp"

TEST(harness_passes_true_checks) {
    CHECK(1 + 1 == 2);
    CHECK_EQ(3, 3);
}

// The runner must report a failing check, otherwise every later test is
// meaningless. Runs a deliberately failing case in isolation.
TEST(harness_detects_failure) {
    const bool passed = testing::run_isolated([] { CHECK(false); });
    CHECK(!passed);
}

TEST(harness_detects_equality_failure) {
    const bool passed = testing::run_isolated([] { CHECK_EQ(1, 2); });
    CHECK(!passed);
}
