"""MapLibre Native's checks for tools/ready/: format and workflow lint, then the core's tests."""

import fnmatch
import sys

import core
from core import Check

CORE = ("src/*", "include/*", "test/*", "CMakeLists.txt", "cmake/*")
IOS = ("platform/ios/*", "platform/darwin/*", "src/*", "include/*", "BUILD.bazel", "MODULE.bazel")
LINUX_CORE_TESTS = (
    "cmake --preset linux-opengl > /dev/null && cmake --build build-linux-opengl --target mbgl-test-runner"
    " && xvfb-run -a build-linux-opengl/mbgl-test-runner"
)
# upstream's macOS CI skips these: they need fonts or a network a Mac runner lacks
MAC_SKIPPED = (
    "Map.StyleNetworkErrorRetry",
    "LocalGlyphRasterizer.PingFang",
    "LocalGlyphRasterizer.PingFangWithBoldInStyle",
    "LocalGlyphRasterizer.PingFangSemibold",
    "Map.Offline",
)
# ccache is optional and GLFW only builds the demo app; express serves the storage tests
MAC_CORE_TESTS = (
    "(test -d node_modules/express || npm ci --ignore-scripts --no-audit --no-fund > /dev/null)"
    " && cmake --preset macos-metal -DCMAKE_CXX_COMPILER_LAUNCHER= -DMLN_WITH_GLFW=OFF > /dev/null"
    " && cmake --build build-macos-metal --target mbgl-test-runner"
    " && node test/storage/with-server.js test/storage/server.js"
    " build-macos-metal/mbgl-test-runner --gtest_filter=-" + ":".join(MAC_SKIPPED)
)


def core_tests(platform=sys.platform):
    """The core's test command and what it needs: Metal on a Mac, OpenGL under xvfb elsewhere."""
    return (MAC_CORE_TESTS, "npm") if platform == "darwin" else (LINUX_CORE_TESTS, "xvfb-run")


CORE_TESTS, CORE_NEEDS = core_tests()
# a clean build takes about 15 minutes and the tests 2; mbgl-test-runner ends a test past 120 s
CORE_LIMIT = 40 * 60

# 231 what terrain-ios builds and tests on CI, so a Mac's run does the same
BAZEL_FLAGS = ["--compilation_mode=opt", "--//:renderer=metal", "--features=thin_lto", "--apple_generate_dsym"]
# 231 bazel's separate XML step segfaults after tests that passed; the test writes it itself
BAZEL_TEST = ["--test_output=errors", "--noexperimental_split_xml_generation"]
CORE_ON_IOS = "*TerrainCamera*:*TileCover*:*MeshCover*:*TerrainSourceCover*:*TerrainSecondMap*"
# 231 paths a 3D change touches: those need the full run, a basic one leaves its simulator tests out
THREE_D = (
    "*terrain*",
    "*drape*",
    "*hillshade*",
    "*raster_dem*",
    "*dem_data*",
    "*tile_cover*",
    "*mesh*",
    "*render_target*",
    "*tile_pyramid*",
    "src/mln/shaders/*",
    "include/mln/shaders/*",
    "platform/ios/riki-test/*",
)


def three_d(paths):
    """The changed paths a 3D change touches."""
    return [path for path in core.code_paths(paths) if any(fnmatch.fnmatch(path, glob) for glob in THREE_D)]


# a fork of upstream: a file is held to its format once the branch touches it
CHECKS = [
    Check(
        "format, C++",
        ["clang-format", "--dry-run", "--Werror"],
        covers=("src/*.[ch]pp", "include/*.[ch]pp", "test/*.[ch]pp", "platform/*.[ch]pp", "*.h", "*.mm"),
        tool="clang-format==20.1.8",
        on_paths=True,
    ),
    Check(
        "format, Swift",
        ["swiftformat", "--lint", "--swiftversion", "5.8"],
        covers=("*.swift",),
        needs="swiftformat",
        on_paths=True,
    ),
    Check(
        "workflows",
        ["actionlint"],
        covers=(".github/workflows/*.yml", ".github/workflows/*.yaml"),
        tool="actionlint-py==1.7.12.24",
        on_paths=True,
    ),
    Check(
        "build, XCFramework",
        ["bazel", "build", *BAZEL_FLAGS, "//platform/ios:MapLibre.dynamic"],
        covers=IOS,
        needs="darwin",
        limit=60 * 60,
        part="build",
    ),
    Check(
        "unit tests, core",
        ["sh", "-c", CORE_TESTS],
        covers=CORE,
        needs=CORE_NEEDS,
        waits=True,
        limit=CORE_LIMIT,
        part="unit",
    ),
    Check(
        "unit tests, workflow scripts",
        ["python3", "-m", "unittest", "discover", "-s", ".github/scripts", "-p", "test_*.py"],
        covers=(".github/scripts/*",),
        part="unit",
    ),
    # 225: CI tests a Mac's pull request no more, so upstream's iOS tests run here too
    Check(
        "unit tests, iOS",
        ["bazel", "test", *BAZEL_TEST, "--//:renderer=metal", "//platform/ios/test:ios_test"],
        covers=IOS,
        needs="darwin",
        waits=True,
        limit=120 * 60,
        part="unit",
        simulator=True,
    ),
    Check(
        "unit tests, Riki",
        ["bazel", "test", *BAZEL_TEST, "--//:renderer=metal", "//platform/ios/riki-test:riki_test"],
        covers=IOS,
        needs="darwin",
        waits=True,
        limit=120 * 60,
        part="unit",
        simulator=True,
    ),
    Check(
        "unit tests, core on iOS",
        [
            "bazel",
            "test",
            *BAZEL_FLAGS,
            *BAZEL_TEST,
            f"--test_env=GTEST_FILTER={CORE_ON_IOS}",
            "//platform/ios/test/core:CppUnitTests",
        ],
        covers=IOS,
        needs="darwin",
        waits=True,
        limit=120 * 60,
        part="unit",
        simulator=True,
    ),
]


def unit(report, paths):
    """231 the unit checks; a basic run of a 3D change fails, as only the full one tests it."""
    touched = three_d(paths)
    if core.BASIC and touched:
        report.fail(
            "3D needs the full run",
            [f"{touched[0]} touches 3D: run tools/ready/ready.py without --basic, as terrain-ios tests it"],
        )
    core.run_checks(report, paths, [check for check in CHECKS if check.part == "unit"])


# what `unit` runs, for --list
NAMES = {"unit": ["3D needs the full run", *(check.name for check in CHECKS if check.part == "unit")]}
