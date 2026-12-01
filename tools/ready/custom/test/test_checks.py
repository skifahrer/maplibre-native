"""Tests for this repo's checks in tools/ready/custom/checks.py."""

import os
import sys
import unittest

READY = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, READY)

import core  # noqa: E402

checks = core.load_custom()


def named(name):
    return next(check for check in checks.CHECKS if check.name == name)


class CoreTests(unittest.TestCase):
    """207 214: a Mac runs the core's tests itself, so nothing is left for Linux."""

    def test_mac_runs_metal_without_xvfb(self):
        command, needs = checks.core_tests("darwin")
        self.assertIn("macos-metal", command)
        self.assertNotIn("xvfb", command)
        self.assertEqual(needs, "npm")

    def test_mac_installs_the_storage_server_first(self):
        command, _ = checks.core_tests("darwin")
        self.assertLess(command.index("npm ci"), command.index("mbgl-test-runner"))
        self.assertIn("with-server.js test/storage/server.js build-macos-metal/mbgl-test-runner", command)

    def test_mac_skips_what_upstream_skips(self):
        command, _ = checks.core_tests("darwin")
        self.assertIn("--gtest_filter=-Map.StyleNetworkErrorRetry:", command)
        self.assertTrue(command.endswith("Map.Offline"))

    def test_a_hung_core_run_ends_within_the_hour(self):
        self.assertLessEqual(named("unit tests, core").limit, 60 * 60)

    def test_linux_keeps_opengl_under_xvfb(self):
        command, needs = checks.core_tests("linux")
        self.assertIn("xvfb-run -a build-linux-opengl/mbgl-test-runner", command)
        self.assertEqual(needs, "xvfb-run")


class PartTests(unittest.TestCase):
    """214: each check sits in the part that runs it."""

    def test_format_and_workflows_are_lint(self):
        for name in ("format, C++", "format, Swift", "workflows"):
            self.assertEqual(named(name).part, "lint", name)

    def test_the_tests_are_unit_and_wait_for_lint(self):
        for name in ("unit tests, core", "unit tests, Riki"):
            self.assertEqual(named(name).part, "unit", name)
            self.assertTrue(named(name).waits, name)

    def test_riki_tests_need_a_mac_simulator(self):
        riki = named("unit tests, Riki")
        self.assertEqual(riki.needs, "darwin")
        self.assertTrue(riki.simulator)

    def test_a_core_change_reaches_both_test_runs(self):
        reached = [c.name for c in checks.CHECKS if core.covered(c, ["src/mbgl/map/map.cpp"])]
        self.assertEqual(
            reached,
            [
                "format, C++",
                "build, XCFramework",
                "unit tests, core",
                "unit tests, iOS",
                "unit tests, Riki",
                "unit tests, core on iOS",
            ],
        )

    def test_upstreams_ios_tests_run_on_a_mac_simulator(self):
        """225: CI leaves a Mac's pull request to ready, upstream's iOS tests with it."""
        ios = named("unit tests, iOS")
        self.assertEqual((ios.needs, ios.simulator, ios.part), ("darwin", True, "unit"))
        self.assertIn("//platform/ios/test:ios_test", ios.command)

    def test_workflow_scripts_have_their_tests_run(self):
        """225: the script deciding where terrain-ios tests is unit tested."""
        reached = [c.name for c in checks.CHECKS if core.covered(c, [".github/scripts/terrain_ios.py"])]
        self.assertEqual(reached, ["unit tests, workflow scripts"])


class FakeReport:
    def __init__(self):
        self.failed = []

    def fail(self, what, why):
        self.failed.append(what)


class LikeCiTests(unittest.TestCase):
    """231: a Mac's run builds and tests what terrain-ios does on CI."""

    def test_the_framework_is_built_as_ci_builds_it(self):
        build = named("build, XCFramework")
        self.assertEqual((build.part, build.needs), ("build", "darwin"))
        self.assertIn("//platform/ios:MapLibre.dynamic", build.command)
        for flag in ("--compilation_mode=opt", "--//:renderer=metal", "--features=thin_lto"):
            self.assertIn(flag, build.command)

    def test_the_cores_terrain_tests_run_on_a_simulator(self):
        tests = named("unit tests, core on iOS")
        self.assertTrue(tests.simulator)
        self.assertIn("//platform/ios/test/core:CppUnitTests", tests.command)
        filters = next(arg for arg in tests.command if arg.startswith("--test_env=GTEST_FILTER="))
        for suite in ("TerrainCamera", "TileCover", "MeshCover", "TerrainSourceCover"):
            self.assertIn(f"*{suite}*", filters)

    def test_bazel_writes_the_test_xml_in_the_test(self):
        for name in ("unit tests, iOS", "unit tests, Riki", "unit tests, core on iOS"):
            self.assertIn("--noexperimental_split_xml_generation", named(name).command, name)

    def test_terrain_drapes_and_shaders_are_3d(self):
        paths = [
            "src/mln/renderer/render_terrain.cpp",
            "src/mln/renderer/render_target.cpp",
            "include/mln/geometry/hillshade_slopes.hpp",
            "src/mln/shaders/mtl/hillshade.cpp",
            "src/mln/util/tile_cover.cpp",
        ]
        self.assertEqual(checks.three_d(paths), paths)

    def test_docs_and_other_code_are_not_3d(self):
        self.assertEqual(checks.three_d(["src/mln/map/map.cpp", "docs/terrain.md", "RIKI.md"]), [])

    def test_a_basic_run_of_a_3d_change_fails(self):
        report = FakeReport()
        before = core.BASIC
        core.BASIC = True
        try:
            original, core.run_checks = core.run_checks, lambda *_: None
            checks.unit(report, ["src/mln/renderer/render_terrain.cpp"])
        finally:
            core.BASIC, core.run_checks = before, original
        self.assertEqual(report.failed, ["3D needs the full run"])

    def test_a_basic_run_of_other_code_does_not(self):
        report = FakeReport()
        before = core.BASIC
        core.BASIC = True
        try:
            original, core.run_checks = core.run_checks, lambda *_: None
            checks.unit(report, ["src/mln/map/map.cpp"])
        finally:
            core.BASIC, core.run_checks = before, original
        self.assertEqual(report.failed, [])


class WithServerTests(unittest.TestCase):
    """216: a test runner the storage server wraps fails the check when it crashes."""

    REPO = os.path.dirname(os.path.dirname(READY))

    def run_wrapped(self, script):
        import subprocess

        return subprocess.run(
            ["node", "test/storage/with-server.js", "test/storage/server.js", "sh", "-c", script],
            cwd=self.REPO,
            capture_output=True,
            timeout=60,
        ).returncode

    @unittest.skipUnless(os.path.isdir(os.path.join(REPO, "node_modules", "express")), "needs npm ci")
    def test_a_crashed_runner_fails(self):
        self.assertNotEqual(self.run_wrapped("kill -ABRT $$"), 0)

    @unittest.skipUnless(os.path.isdir(os.path.join(REPO, "node_modules", "express")), "needs npm ci")
    def test_a_runner_keeps_its_own_code(self):
        self.assertEqual(self.run_wrapped("exit 0"), 0)
        self.assertEqual(self.run_wrapped("exit 3"), 3)


if __name__ == "__main__":
    unittest.main()

