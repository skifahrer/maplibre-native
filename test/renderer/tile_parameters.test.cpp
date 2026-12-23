// 308 first and alone, so the header has to hold every type its vectors need
#include <mln/renderer/tile_parameters.hpp>

#include <mln/test/util.hpp>

using namespace mln;

// 308 libstdc++ cannot destroy a vector of a type only declared: the core did not build on Linux
TEST(TileParameters, HeaderStandsAlone) {
    decltype(TileParameters::aheadViews) views;
    EXPECT_TRUE(views.empty());
    views.emplace_back();
    EXPECT_EQ(1u, views.size());
}
