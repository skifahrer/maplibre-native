#include <mln/gfx/frames_in_flight.hpp>
#include <mln/test/util.hpp>

#include <functional>
#include <thread>
#include <vector>

using namespace mln::gfx;

// 363 hang: the main thread stood 964 ms waiting for a picture a hot graphics chip still drew
TEST(FramesInFlight, NoFrameStartsWhileTwoAreDrawn) {
    FramesInFlight frames;
    EXPECT_TRUE(frames.hasRoom());
    const auto first = frames.begin();
    EXPECT_TRUE(frames.hasRoom()) << "one being drawn and one waiting keep the chip busy";
    const auto second = frames.begin();
    EXPECT_FALSE(frames.hasRoom());
    first();
    EXPECT_TRUE(frames.hasRoom());
    second();
    EXPECT_TRUE(frames.hasRoom());
}

// 363 a frame told twice that it is done makes no room for a third
TEST(FramesInFlight, AFrameIsCountedOutOnce) {
    FramesInFlight frames;
    const auto first = frames.begin();
    const auto second = frames.begin();
    first();
    first();
    const auto third = frames.begin();
    EXPECT_FALSE(frames.hasRoom());
}

// 363 the map is closed while the chip still draws its last frame
TEST(FramesInFlight, AFrameMayEndAfterItsView) {
    std::function<void()> last;
    {
        FramesInFlight frames;
        last = frames.begin();
    }
    last();
}

// 363 the chip tells from threads of its own
TEST(FramesInFlight, FramesEndOnAnyThread) {
    FramesInFlight frames;
    std::vector<std::thread> chip;
    for (int i = 0; i < 64; ++i) {
        chip.emplace_back(frames.begin());
    }
    for (auto& thread : chip) thread.join();
    EXPECT_TRUE(frames.hasRoom());
    const auto next = frames.begin();
    EXPECT_TRUE(frames.hasRoom());
}
