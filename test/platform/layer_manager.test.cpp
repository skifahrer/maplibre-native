#include <mln/layermanager/layer_manager.hpp>
#include <mln/style/conversion/json.hpp>
#include <mln/style/layer.hpp>
#include <mln/style/rapidjson_conversion.hpp>
#include <mln/util/rapidjson.hpp>

#include <gtest/gtest.h>

#include <cstdlib>

using namespace mln;

namespace {

// 255 The types a worker asks for while laying out a tile.
bool managerStillWorks() {
    auto* manager = LayerManager::get();
    if (!manager) return false;
    for (const char* type : {"background", "fill", "line", "symbol", "raster"}) {
        if (!manager->hasLayerType(type)) return false;
    }
    const JSValue emptyObject(rapidjson::kObjectType);
    style::conversion::Error error;
    return manager->createLayer("background", "probe", &emptyObject, error) != nullptr;
}

#if GTEST_HAS_DEATH_TEST
// 255 Registered first, so it runs after any static made later is destroyed.
void askAfterStaticsAreGone() {
    std::_Exit(managerStillWorks() ? 0 : 1);
}
#endif

} // namespace

// 255 A worker laying out a tile in exit() got a null factory from a dead manager.
TEST(LayerManager, OutlivesExitForThreadsStillLayingOutTiles) {
#if GTEST_HAS_DEATH_TEST
    // A fresh process, so the manager is made after the handler is registered.
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(
        {
            std::atexit(askAfterStaticsAreGone);
            if (!managerStillWorks()) std::_Exit(2);
            std::exit(3);
        },
        ::testing::ExitedWithCode(0),
        "");
#else
    GTEST_SKIP() << "this platform's gtest has no death tests to run a process's exit in";
#endif
}

// 255 Leaking the manager still leaves one instance.
TEST(LayerManager, IsOneInstance) {
    EXPECT_EQ(LayerManager::get(), LayerManager::get());
    EXPECT_TRUE(managerStillWorks());
}
