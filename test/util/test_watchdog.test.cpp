#include <mln/test/watchdog.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <future>

using namespace mln::test;
using namespace std::chrono_literals;

// 207: a test that waited on a server nobody started held the run for 1.5 hours.
TEST(TestWatchdog, ATestPastItsLimitIsNamed) {
    std::promise<std::string> named;
    Watchdog watchdog(20ms, [&](const std::string& test) { named.set_value(test); });
    watchdog.arm("HTTPFileSource.HTTP200");

    auto result = named.get_future();
    ASSERT_EQ(result.wait_for(5s), std::future_status::ready);
    EXPECT_EQ(result.get(), "HTTPFileSource.HTTP200");
}

// 207
TEST(TestWatchdog, ATestThatEndsInTimeIsLeftAlone) {
    std::atomic<int> expirations{0};
    {
        Watchdog watchdog(200ms, [&](const std::string&) { ++expirations; });
        for (int i = 0; i < 5; ++i) {
            watchdog.arm("Quick.Test");
            watchdog.disarm();
        }
        std::this_thread::sleep_for(300ms);
    }
    EXPECT_EQ(expirations, 0);
}

// 207
TEST(TestWatchdog, TheLimitComesFromTheSetting) {
    EXPECT_EQ(testTimeout(nullptr), 120s);
    EXPECT_EQ(testTimeout(""), 120s);
    EXPECT_EQ(testTimeout("600"), 600s);
    EXPECT_EQ(testTimeout("0"), 0s);
}
