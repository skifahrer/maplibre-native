#include <mln/gfx/rendering_stats.hpp>

#include <gtest/gtest.h>

using namespace mln;

// 142 the wait for a drawable and the GPU's time add up over frames like the CPU's
TEST(RenderingStats, WaitAndGpuTimeAddUp) {
    gfx::RenderingStats total;
    gfx::RenderingStats frame;
    frame.encodingTime = 0.010;
    frame.drawableWaitTime = 0.004;
    frame.gpuTime = 0.006;
    total += frame;
    total += frame;
    EXPECT_DOUBLE_EQ(total.drawableWaitTime, 0.008);
    EXPECT_DOUBLE_EQ(total.gpuTime, 0.012);
    EXPECT_DOUBLE_EQ(total.encodingTime, 0.020);
}

// 142 a new frame's stats start with neither, so a backend without them reports nothing
TEST(RenderingStats, WaitAndGpuTimeStartAtZero) {
    const gfx::RenderingStats fresh;
    EXPECT_EQ(fresh.drawableWaitTime, 0.0);
    EXPECT_EQ(fresh.gpuTime, 0.0);
#ifndef NDEBUG
    EXPECT_EQ(fresh.toString(" ").find("gpuTime"), std::string::npos);
#endif
}

#ifndef NDEBUG
// 142 the printed stats name both once they are measured; only debug builds print
TEST(RenderingStats, WaitAndGpuTimeArePrinted) {
    gfx::RenderingStats frame;
    frame.drawableWaitTime = 0.004;
    frame.gpuTime = 0.006;
    const auto printed = frame.toString(" ");
    EXPECT_NE(printed.find("drawableWaitTime"), std::string::npos);
    EXPECT_NE(printed.find("gpuTime"), std::string::npos);
}
#endif

// 197 the terrain counters add up over frames, and the vertices pass 2^31
TEST(RenderingStats, TerrainCountersAddUp) {
    gfx::RenderingStats total;
    gfx::RenderingStats frame;
    frame.numDrapeTargetsMade = 3;
    frame.numDrapeTargetsFreed = 2;
    frame.numHillshadePrepares = 5;
    frame.numTerrainVertices = int64_t{1} << 31;
    // 209 6CA1
    frame.numDrapeTargetsResized = 1;
    frame.drapeTexelsRendered = int64_t{4096} * 4096 * 100;
    total += frame;
    total += frame;
    EXPECT_EQ(total.numDrapeTargetsMade, 6);
    EXPECT_EQ(total.numDrapeTargetsFreed, 4);
    EXPECT_EQ(total.numHillshadePrepares, 10);
    EXPECT_EQ(total.numTerrainVertices, int64_t{1} << 32);
    EXPECT_EQ(total.numDrapeTargetsResized, 2);
    EXPECT_EQ(total.drapeTexelsRendered, int64_t{4096} * 4096 * 200) << "past 2^31, so 64 bits";
}

// 226 the raster tiles' texture bytes add up like every texture's, past 2^31
TEST(RenderingStats, RasterTextureBytesAddUp) {
    gfx::RenderingStats total;
    gfx::RenderingStats frame;
    frame.memTextures = int64_t{3} << 30;
    frame.memRasterTextures = int64_t{3} << 29;
    total += frame;
    total += frame;
    EXPECT_EQ(total.memRasterTextures, int64_t{3} << 30);
    EXPECT_LE(total.memRasterTextures, total.memTextures);
#ifndef NDEBUG
    EXPECT_NE(frame.toString(" ").find("memRasterTextures"), std::string::npos);
#endif
}
