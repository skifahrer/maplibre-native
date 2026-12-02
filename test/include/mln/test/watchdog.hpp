#pragma once

#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace mln {
namespace test {

/// Calls `expired` with a test's name when that test outlasts the limit, so no test waits forever.
class Watchdog {
public:
    using Expired = std::function<void(const std::string& test)>;

    Watchdog(std::chrono::milliseconds limit, Expired expired);
    ~Watchdog();

    void arm(std::string test);
    void disarm();

private:
    void watch();

    const std::chrono::milliseconds limit;
    const Expired expired;
    std::mutex mutex;
    std::condition_variable changed;
    std::string current;
    std::chrono::steady_clock::time_point deadline;
    bool armed = false;
    bool stopping = false;
    std::thread thread;
};

/// The limit for one test: MLN_TEST_TIMEOUT seconds, 120 when unset; 0 turns the watchdog off.
std::chrono::seconds testTimeout(const char* setting);

} // namespace test
} // namespace mln
