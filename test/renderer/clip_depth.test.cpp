#include <mln/test/util.hpp>

#include <mln/map/transform.hpp>
#include <mln/math/angles.hpp>
#include <mln/renderer/clip_depth.hpp>

#include <algorithm>
#include <cmath>

using namespace mln;

namespace {

mat4 lookingAround(double pitch, double bearing, LatLng center) {
    Transform transform;
    transform.resize({414, 896});
    transform.setMaxPitch(180);
    transform.jumpTo(CameraOptions()
                         .withCenter(center)
                         .withCenterAltitude(2000.0)
                         .withZoom(18.8)
                         .withBearing(bearing)
                         .withPitch(pitch));
    mat4 projection;
    transform.getState().getProjMatrix(projection);
    return projection;
}

} // namespace

// 366 standing in Look around, the peaks' names blinked with the sight at the horizon
TEST(ClipDepth, HoldsAtTheHorizon) {
    for (const double pitch : {0.0, 45.0, 89.0, 89.9, 89.999, 90.0, 90.001, 91.0, 135.0}) {
        for (const double bearing : {0.0, 37.0, 90.0, 180.0, 271.0}) {
            for (int step = 0; step < 20; ++step) {
                const LatLng center{49.16879 + step * 1e-6, 20.04275 - step * 1e-6};
                const auto projection = lookingAround(pitch, bearing, center);
                const auto terms = clipDepthTerms(projection);
                // near plane 1: a = (far + 1) / (far - 1), b = -2 far / (far - 1)
                EXPECT_NEAR(terms[1], -(terms[0] + 1.0), 1e-6) << pitch << " " << bearing << " " << step;
                EXPECT_GT(terms[0], 1.0);
                EXPECT_LT(terms[0], 1.01);
            }
        }
    }
}

TEST(ClipDepth, GivesEveryPointItsOwnDepth) {
    const LatLng center{49.16879, 20.04275};
    const auto projection = lookingAround(90.0, 37.0, center);
    const auto terms = clipDepthTerms(projection);
    const double world = 512.0 * std::pow(2.0, 18.8);
    const double x = (center.longitude() + 180.0) / 360.0 * world;
    const double y = (0.5 - std::asinh(std::tan(util::deg2rad(center.latitude()))) / (2.0 * M_PI)) * world;
    for (const double metres : {0.0, 2000.0, 2421.0}) {
        vec4 point = {{x + 900.0, y - 2500.0, metres, 1}};
        matrix::transformMat4(point, point, projection);
        EXPECT_NEAR(terms[0] * point[3] + terms[1], point[2], 1e-5) << metres;
    }
}
