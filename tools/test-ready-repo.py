"""Tests for tools/ready_repo.py's choice of how to run the core's tests."""

import importlib.util
import sys
import unittest
from pathlib import Path

TOOLS = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS))
spec = importlib.util.spec_from_file_location("ready_repo", TOOLS / "ready_repo.py")
ready_repo = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ready_repo)


class CoreTests(unittest.TestCase):
    """207: a Mac runs the core's tests itself, so nothing is left for Linux."""

    def test_mac_runs_metal_without_xvfb(self):
        command, needs = ready_repo.core_tests("darwin")
        self.assertIn("macos-metal", command)
        self.assertNotIn("xvfb", command)
        self.assertEqual(needs, "npm")

    def test_mac_installs_the_storage_server_first(self):
        command, _ = ready_repo.core_tests("darwin")
        self.assertLess(command.index("npm ci"), command.index("mbgl-test-runner"))
        self.assertIn("with-server.js test/storage/server.js build-macos-metal/mbgl-test-runner", command)

    def test_mac_skips_what_upstream_skips(self):
        command, _ = ready_repo.core_tests("darwin")
        self.assertIn("--gtest_filter=-Map.StyleNetworkErrorRetry:", command)
        self.assertTrue(command.endswith("Map.Offline"))

    def test_a_hung_core_run_ends_within_the_hour(self):
        core = next(check for check in ready_repo.CHECKS if check.name == "unit tests, core")
        self.assertLessEqual(core.limit, 60 * 60)

    def test_linux_keeps_opengl_under_xvfb(self):
        command, needs = ready_repo.core_tests("linux")
        self.assertIn("xvfb-run -a build-linux-opengl/mbgl-test-runner", command)
        self.assertEqual(needs, "xvfb-run")


if __name__ == "__main__":
    unittest.main()
