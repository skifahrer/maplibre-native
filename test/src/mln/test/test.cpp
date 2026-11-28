#include <mln/actor/scheduler.hpp>
#include <mln/test.hpp>
#include <mln/test/util.hpp>
#include <mln/test/watchdog.hpp>

#include <gtest/gtest.h>

#include <cstdio>
#include <cstdlib>
#include <memory>

namespace mln {
namespace {

class WatchdogListener final : public testing::EmptyTestEventListener {
public:
    explicit WatchdogListener(std::chrono::seconds limit)
        : watchdog(limit, [limit](const std::string& test) {
              std::fprintf(stderr, "[ TIMEOUT  ] %s ran past %llds\n", test.c_str(), (long long)limit.count());
              std::fflush(stderr);
              std::_Exit(124);
          }) {}

    void OnTestStart(const testing::TestInfo& info) override {
        watchdog.arm(std::string(info.test_suite_name()) + "." + info.name());
    }
    void OnTestEnd(const testing::TestInfo&) override { watchdog.disarm(); }

private:
    test::Watchdog watchdog;
};

} // namespace

int runTests(int argc, char *argv[]) {
#if (TEST_HAS_SERVER && defined(__QT__)) || USE_CPP_TEST_SERVER
    auto server = std::make_unique<test::HttpServer>();
#endif

    testing::InitGoogleTest(&argc, argv);

    // 207: a test waiting on what never comes ends the run instead of holding it
    if (const auto limit = test::testTimeout(std::getenv("MLN_TEST_TIMEOUT")); limit.count() > 0) {
        testing::UnitTest::GetInstance()->listeners().Append(new WatchdogListener(limit));
    }

    // In order to run specific tests
    // testing::GTEST_FLAG(filter) = "TileServerOptions*";
    // testing::GTEST_FLAG(filter) = "MainResourceLoader.ResourceOptions";

    return RUN_ALL_TESTS();
}

} // namespace mln
