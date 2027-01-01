#include <mln/test/util.hpp>

#include <mln/util/pinch_catch_up.hpp>

#include <limits>

using mln::util::PinchCatchUp;

// 366: fingers from 150 to 300 points apart zoomed 1.90 times, as the first 8 were lost
TEST(PinchCatchUp, FingersTwiceAsFarApartZoomTwice) {
    PinchCatchUp catchUp;
    catchUp.begin(150, 158);
    for (int i = 0; i < 40; ++i) catchUp.step();
    EXPECT_NEAR(300.0 / 158 * catchUp.factor(), 2, 1e-9);
}

// 366: the same pinch inwards
TEST(PinchCatchUp, FingersHalfAsFarApartZoomHalf) {
    PinchCatchUp catchUp;
    catchUp.begin(300, 292);
    for (int i = 0; i < 40; ++i) catchUp.step();
    EXPECT_NEAR(150.0 / 292 * catchUp.factor(), 0.5, 1e-9);
}

// 366: all at once it would be a jump at the recognition
TEST(PinchCatchUp, NothingJumpsAtTheRecognition) {
    PinchCatchUp catchUp;
    catchUp.begin(150, 158);
    EXPECT_EQ(catchUp.factor(), 1);
    double last = 1;
    for (int i = 0; i < PinchCatchUp::steps; ++i) {
        catchUp.step();
        EXPECT_GT(catchUp.factor(), last);
        EXPECT_LT(catchUp.factor() / last, 1.01);
        last = catchUp.factor();
    }
    catchUp.step();
    EXPECT_EQ(catchUp.factor(), last);
}

// 366: one finger, as in the one-finger zoom, or no distance to go by changes nothing
TEST(PinchCatchUp, WithoutADistanceTheScaleIsTheSystems) {
    PinchCatchUp catchUp;
    const double none = std::numeric_limits<double>::quiet_NaN();
    for (const auto& [touched, now] : {std::pair{0.0, 158.0}, {150.0, 0.0}, {none, 158.0}, {150.0, none}}) {
        catchUp.begin(touched, now);
        catchUp.step();
        EXPECT_EQ(catchUp.factor(), 1);
    }
}

// 366: a finger put down anew far off is no late recognition
TEST(PinchCatchUp, AFarLeadIsHeld) {
    PinchCatchUp catchUp;
    catchUp.begin(10, 500);
    for (int i = 0; i < PinchCatchUp::steps; ++i) catchUp.step();
    EXPECT_EQ(catchUp.factor(), 2);
}

// 366: the next pinch starts from nothing
TEST(PinchCatchUp, AResetForgetsThePinch) {
    PinchCatchUp catchUp;
    catchUp.begin(150, 158);
    catchUp.step();
    catchUp.reset();
    catchUp.step();
    EXPECT_EQ(catchUp.factor(), 1);
}
