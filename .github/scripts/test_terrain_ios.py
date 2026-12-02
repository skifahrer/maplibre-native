"""Tests for terrain_ios.py: where a pull request is tested, and the morning report."""

import io
import json
import os
import sys
import tempfile
import unittest
from contextlib import redirect_stdout

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import terrain_ios  # noqa: E402


def step(name, conclusion="success", start="2026-12-01T03:00:00Z", end="2026-12-01T03:10:00Z"):
    return {"name": name, "conclusion": conclusion, "started_at": start, "completed_at": end}


class WhereTests(unittest.TestCase):
    """225: a Mac's pull request is tested there; the cloud's and upstream's here."""

    def test_upstream_branches_test_here(self):
        for branch in ("upstream", "upstream-terrain"):
            self.assertEqual(terrain_ios.where(branch, []), "ci")

    def test_upstream_tests_here_even_labelled_mac(self):
        self.assertEqual(terrain_ios.where("upstream", ["mac"]), "ci")

    def test_cloud_tests_here(self):
        self.assertEqual(terrain_ios.where("bug/x", ["cloud", "coding"]), "ci")

    def test_mac_and_local_test_on_the_mac(self):
        self.assertEqual(terrain_ios.where("bug/x", ["mac"]), "mac")
        self.assertEqual(terrain_ios.where("bug/x", ["local", "ready running"]), "mac")

    def test_unlabelled_tests_here(self):
        self.assertEqual(terrain_ios.where("bug/x", []), "ci")


class MacStatusTests(unittest.TestCase):
    """225: a Mac's pull request is green only once ready's full run passed on its head."""

    # 233 ready's basic run labels it `done-basic`, which leaves it waiting
    def test_waits_without_full(self):
        self.assertEqual(terrain_ios.mac_status(["mac", "done-basic"], "synchronize"), ("pending", terrain_ios.WAITING, False))

    def test_full_labelled_is_green(self):
        self.assertEqual(terrain_ios.mac_status(["mac", "full"], "labeled"), ("success", terrain_ios.TESTED, False))

    def test_done_full_labelled_is_green(self):
        """231: ready marks a pull request `done-full` now."""
        self.assertEqual(
            terrain_ios.mac_status(["mac", "done-full"], "labeled"), ("success", terrain_ios.TESTED, False)
        )

    def test_a_push_after_done_full_takes_it_off(self):
        """231: a push after the mark leaves its head untested."""
        self.assertEqual(
            terrain_ios.mac_status(["local", "done-full"], "synchronize"), ("pending", terrain_ios.STALE, True)
        )

    # 233 a push after `done-full` takes it off as it did `full`
    def test_a_push_after_full_takes_it_off(self):
        self.assertEqual(terrain_ios.mac_status(["mac", "done-full"], "synchronize"), ("pending", terrain_ios.STALE, True))
        self.assertEqual(terrain_ios.mac_status(["mac", "full"], "synchronize"), ("pending", terrain_ios.STALE, True))

    def test_plan_prints_what_the_workflow_reads(self):
        out = io.StringIO()
        with redirect_stdout(out):
            terrain_ios.main(["plan", "--head-ref", "perf/x", "--labels", "local,ready running", "--action", "opened"])
        self.assertEqual(
            out.getvalue().splitlines(),
            ["where=mac", "state=pending", f"description={terrain_ios.WAITING}", "drop_full=false"],
        )

    def test_plan_of_a_cloud_pull_request_sets_no_status(self):
        out = io.StringIO()
        with redirect_stdout(out):
            terrain_ios.main(["plan", "--head-ref", "bug/x", "--labels", "cloud"])
        self.assertIn("where=ci", out.getvalue())
        self.assertIn("state=\n", out.getvalue())


class ReportTests(unittest.TestCase):
    """225: the morning report says whether to merge, and how size and time moved."""

    BASE = [step("Build the XCFramework"), step("Test ours on a simulator")]

    def test_green_when_every_test_passed(self):
        text = terrain_ios.report("upstream", "abcdef123", "u", self.BASE, [], 0, 0)
        self.assertIn("**Green**", text)
        self.assertTrue(text.endswith("@skifahrer\n"))

    def test_red_names_the_failed_step(self):
        steps = self.BASE + [step("Test upstream's iOS on a simulator", "failure")]
        text = terrain_ios.report("upstream", "abcdef123", "u", steps, [], 0, 0)
        self.assertIn("**Red**", text)
        self.assertIn("Failed: Test upstream's iOS on a simulator.", text)

    def test_red_when_nothing_ran(self):
        self.assertIn("Nothing was built", terrain_ios.report("upstream", "abcdef123", "u", [], [], 0, 0))

    def test_other_steps_are_not_weighed(self):
        steps = self.BASE + [step("Save the Bazel cache", "failure")]
        self.assertIn("**Green**", terrain_ios.report("upstream", "abcdef123", "u", steps, [], 0, 0))

    def test_time_against_master(self):
        slower = [step("Test ours on a simulator", end="2026-12-01T03:12:00Z")]
        text = terrain_ios.report("upstream", "abcdef123", "u", slower, self.BASE, 0, 0)
        self.assertIn("| Test ours on a simulator | success | 12.0 min | +20% |", text)

    def test_size_against_the_release(self):
        text = terrain_ios.report("upstream", "abcdef123", "u", self.BASE, [], 105 * 2**20, 100 * 2**20)
        self.assertIn("Framework zip: 105.0 MB, +5% against the last release.", text)

    def test_report_reads_missing_files_as_nothing(self):
        with tempfile.TemporaryDirectory() as folder:
            steps = os.path.join(folder, "steps.json")
            with open(steps, "w") as file:
                json.dump(self.BASE, file)
            out = io.StringIO()
            with redirect_stdout(out):
                terrain_ios.main(
                    ["report", "--branch", "upstream", "--sha", "abcdef123", "--run-url", "u", "--steps", steps,
                     "--baseline-steps", os.path.join(folder, "missing.json")]
                )
        self.assertIn("**Green**", out.getvalue())


if __name__ == "__main__":
    unittest.main()
