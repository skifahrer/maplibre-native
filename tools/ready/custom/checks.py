"""MapLibre Native's checks for tools/ready/: format and workflow lint, then the core's tests."""

import sys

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
        ["bazel", "test", "--//:renderer=metal", "//platform/ios/test:ios_test"],
        covers=IOS,
        needs="darwin",
        waits=True,
        limit=120 * 60,
        part="unit",
        simulator=True,
    ),
    Check(
        "unit tests, Riki",
        ["bazel", "test", "--//:renderer=metal", "//platform/ios/riki-test:riki_test"],
        covers=IOS,
        needs="darwin",
        waits=True,
        limit=120 * 60,
        part="unit",
        simulator=True,
    ),
]
