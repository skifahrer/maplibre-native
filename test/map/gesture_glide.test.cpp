#include <mln/map/gesture_glide.hpp>
#include <mln/test/util.hpp>

using namespace mln;

// 340 bug: a flick's glide set off at half the finger's speed, a jolt at every lift
TEST(GestureGlide, SetsOffAtTheFingersSpeed) {
    constexpr double frame = 1.0 / 120;
    for (const auto& glide : {GestureGlide::pan(1500), GestureGlide::zoom(1500), GestureGlide::turn(1500)}) {
        EXPECT_NEAR(glide.travelled(frame) / frame, 1500, 100);
    }
    const auto easing = GestureGlide::panEasing();
    const auto pan = GestureGlide::pan(1500);
    EXPECT_NEAR(easing.solve(frame / pan.duration(), 1e-6) * pan.distance() / frame, 1500, 100);
}

// 340 no frame goes further than the one before it, and the last ones all but stand still
TEST(GestureGlide, FadesEvenlyToRest) {
    for (const auto& glide : {GestureGlide::pan(600), GestureGlide::zoom(-2), GestureGlide::turn(160)}) {
        double step = std::abs(glide.travelled(1.0 / 60));
        for (int frame = 1; frame < 120; ++frame) {
            const double next = std::abs(glide.travelled((frame + 1) / 60.0) - glide.travelled(frame / 60.0));
            EXPECT_LE(next, step);
            step = next;
        }
        EXPECT_NEAR(glide.travelled(glide.duration()) / glide.distance(), 1, 0.01);
    }
}

// 340 the pan eases along the curve the others step along
TEST(GestureGlide, TheEasingFollowsTheCurve) {
    const auto pan = GestureGlide::pan(1000);
    const auto easing = GestureGlide::panEasing();
    for (double share = 0; share <= 1; share += 0.05) {
        EXPECT_NEAR(
            easing.solve(share, 1e-6), pan.travelled(share * pan.duration()) / pan.travelled(pan.duration()), 0.01);
    }
}

// 340 its edges: no speed, no time, and a clock set back
TEST(GestureGlide, WithoutSpeedOrTimeItStays) {
    EXPECT_EQ(GestureGlide::pan(0).travelled(1), 0);
    EXPECT_EQ(GestureGlide::pan(1500).travelled(0), 0);
    EXPECT_EQ(GestureGlide::turn(90).travelled(-1), 0);
}
