#include <mln/map/finger_speed.hpp>
#include <mln/test/util.hpp>

using namespace mln;

namespace {
FingerSpeed moving(double speed, double seconds, double interval = 1.0 / 60) {
    FingerSpeed fingers;
    for (double t = 0; t <= seconds + 1e-9; t += interval) {
        fingers.add(t, {speed * t, 0});
    }
    return fingers;
}
} // namespace

// 352 bug: the system told half the speed of a slow flick, so the map glided half the way.
TEST(FingerSpeed, IsTheFingersOwnHoweverLateTheLiftIsTold) {
    for (const double speed : {600.0, 1500.0}) {
        const auto fingers = moving(speed, 0.2);
        for (const double late : {0.0, 0.004, 0.012, FingerSpeed::liftDelay}) {
            EXPECT_NEAR(fingers.whenLifted(0.2 + late).x, speed, 1e-6) << speed << " lifted " << late << " s late";
        }
    }
}

// 352
TEST(FingerSpeed, AFingerThatRestedHasNone) {
    auto fingers = moving(600, 0.2);
    EXPECT_NEAR(fingers.whenLifted(0.5).x, 0, 1e-9);
    EXPECT_LT(fingers.whenLifted(0.25).x, 400) << "a short rest slows it";
    fingers.add(0.5, {120.5, 0});
    EXPECT_LT(fingers.whenLifted(0.5).x, 5) << "a tremble as it lifts is no flick";
}

// 352
TEST(FingerSpeed, FollowsATurnBack) {
    FingerSpeed fingers;
    for (int i = 0; i <= 20; ++i) {
        const double t = i / 60.0;
        fingers.add(t, {0, i <= 10 ? 600 * t : 200 - 600 * t});
    }
    EXPECT_NEAR(fingers.whenLifted(20 / 60.0).y, -600, 1e-6);
}

// 352
TEST(FingerSpeed, NeedsTwoPlaces) {
    FingerSpeed fingers;
    EXPECT_FALSE(fingers.measures());
    EXPECT_EQ(fingers.whenLifted(1).x, 0);
    fingers.add(1, {10, 10});
    EXPECT_FALSE(fingers.measures());
    EXPECT_EQ(fingers.whenLifted(1).x, 0);
    fingers.add(1, {90, 10});
    EXPECT_FALSE(fingers.measures()) << "two places at one time";
    fingers.add(1.01, {96, 10});
    EXPECT_NEAR(fingers.whenLifted(1.01).x, 600, 1e-6);
    fingers.reset();
    EXPECT_FALSE(fingers.measures());
}
