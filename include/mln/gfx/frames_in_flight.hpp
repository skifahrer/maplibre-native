#pragma once

#include <atomic>
#include <functional>
#include <memory>

namespace mln {
namespace gfx {

/// Counts the frames given to the graphics chip that it has not finished.
class FramesInFlight {
public:
    /// Of three pictures one is on the screen: with two more being drawn the next frame waits.
    static constexpr int most = 2;

    /// Counts a frame in; what it returns counts that frame out, from any thread, once.
    std::function<void()> begin() {
        ++*unfinished;
        // The chip may finish after the view is gone, so each frame holds the count itself
        return [count = unfinished, done = std::make_shared<std::atomic<bool>>(false)] {
            if (!done->exchange(true)) {
                --*count;
            }
        };
    }

    /// Whether a frame can start without waiting for the chip.
    bool hasRoom() const { return *unfinished < most; }

private:
    std::shared_ptr<std::atomic<int>> unfinished = std::make_shared<std::atomic<int>>(0);
};

} // namespace gfx
} // namespace mln
