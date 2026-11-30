#include <mln/test/watchdog.hpp>

#include <cstdlib>
#include <utility>

namespace mln {
namespace test {

Watchdog::Watchdog(std::chrono::milliseconds limit_, Expired expired_)
    : limit(limit_),
      expired(std::move(expired_)),
      thread([this] { watch(); }) {}

Watchdog::~Watchdog() {
    {
        std::lock_guard lock(mutex);
        stopping = true;
    }
    changed.notify_one();
    thread.join();
}

void Watchdog::arm(std::string test) {
    {
        std::lock_guard lock(mutex);
        current = std::move(test);
        deadline = std::chrono::steady_clock::now() + limit;
        armed = true;
    }
    changed.notify_one();
}

void Watchdog::disarm() {
    {
        std::lock_guard lock(mutex);
        armed = false;
    }
    changed.notify_one();
}

void Watchdog::watch() {
    std::unique_lock lock(mutex);
    while (!stopping) {
        if (!armed) {
            changed.wait(lock);
            continue;
        }
        const auto until = deadline;
        if (changed.wait_until(lock, until) == std::cv_status::timeout && armed && deadline == until) {
            armed = false;
            const std::string test = current;
            lock.unlock();
            expired(test);
            lock.lock();
        }
    }
}

std::chrono::seconds testTimeout(const char* setting) {
    if (setting == nullptr || *setting == '\0') {
        return std::chrono::seconds(120);
    }
    return std::chrono::seconds(std::strtol(setting, nullptr, 10));
}

} // namespace test
} // namespace mln
