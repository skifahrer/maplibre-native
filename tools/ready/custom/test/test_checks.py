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
        self.assertEqual(reached, ["format, C++", "unit tests, core", "unit tests, iOS", "unit tests, Riki"])

    def test_upstreams_ios_tests_run_on_a_mac_simulator(self):
        """225: CI leaves a Mac's pull request to ready, upstream's iOS tests with it."""
        ios = named("unit tests, iOS")
        self.assertEqual((ios.needs, ios.simulator, ios.part), ("darwin", True, "unit"))
        self.assertIn("//platform/ios/test:ios_test", ios.command)

    def test_workflow_scripts_have_their_tests_run(self):
        """225: the script deciding where terrain-ios tests is unit tested."""
        reached = [c.name for c in checks.CHECKS if core.covered(c, [".github/scripts/terrain_ios.py"])]
        self.assertEqual(reached, ["unit tests, workflow scripts"])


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

