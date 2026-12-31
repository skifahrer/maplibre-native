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

// 352 bug: a flick went two thirds as far as Google Earth's, 140 px at 600 px/s and 400 at 1500
TEST(GestureGlide, AFlickGoesAsFarAsGoogleEarths) {
    // the first frames after the lift are not in what was measured
    const auto measured = [](double speed) {
        const auto pan = GestureGlide::pan(speed);
        return pan.distance() - pan.travelled(0.03);
    };
    EXPECT_NEAR(measured(600), 145, 25);
    EXPECT_NEAR(measured(1500), 380, 40);
}

// 343 bug: after a slow drag the map stopped dead as the finger lifted
TEST(GestureGlide, ASlowDragSettlesInATenthOfASecond) {
    const auto settle = GestureGlide::afterPan(90);
    EXPECT_NEAR(settle.travelled(1.0 / 240) * 240, 90, 6);
    EXPECT_NEAR(settle.distance(), 3.6, 0.01);
    EXPECT_GT(settle.travelled(0.1) / settle.distance(), 0.9);
    EXPECT_NEAR(settle.duration(), 0.2, 1e-9);
    const auto easing = GestureGlide::afterPanEasing(90);
    for (double share = 0; share <= 1; share += 0.05) {
        EXPECT_NEAR(easing.solve(share, 1e-6),
                    settle.travelled(share * settle.duration()) / settle.travelled(settle.duration()),
                    0.01);
    }
}

// 343 a flick keeps the glide it had, from its first speed on
TEST(GestureGlide, AFlickDoesNotSettle) {
    for (const double speed : {GestureGlide::flickSpeed, 600.0}) {
        EXPECT_DOUBLE_EQ(GestureGlide::afterPan(speed).distance(), GestureGlide::pan(speed).distance());
        EXPECT_EQ(GestureGlide::afterPanEasing(speed).solve(0.3, 1e-6), GestureGlide::panEasing().solve(0.3, 1e-6));
    }
    EXPECT_LT(GestureGlide::afterPan(GestureGlide::flickSpeed - 1).distance(), 4);
    EXPECT_LT(GestureGlide::afterPan(GestureGlide::restSpeed).distance(), 0.5);
}

// 340 its edges: no speed, no time, and a clock set back
TEST(GestureGlide, WithoutSpeedOrTimeItStays) {
    EXPECT_EQ(GestureGlide::pan(0).travelled(1), 0);
    EXPECT_EQ(GestureGlide::pan(1500).travelled(0), 0);
    EXPECT_EQ(GestureGlide::turn(90).travelled(-1), 0);
}
