"""The nightly upstream run switches off upstream's workflows and none of ours."""

import os
import re
import subprocess
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OURS = ("android-terrain.yml", "lost-commits.yml", "ready.yml", "terrain-ios.yml", "upstream.yml")


def switched_off(name):
    """Whether the run's own `case` would switch the workflow off."""
    with open(os.path.join(ROOT, ".github", "workflows", "upstream.yml")) as file:
        case = re.search(r'case "\$path" in.*?esac', file.read(), re.DOTALL).group(0)
    script = f'gh() {{ echo off; }}\npath=".github/workflows/{name}"\n{case}'
    done = subprocess.run(["bash", "-c", script], capture_output=True, text=True, check=True)
    return "off" in done.stdout.splitlines()


class UpstreamKeepsOursTests(unittest.TestCase):
    # 322 the nightly run switched android-terrain off, so Android got no more releases
    def test_ours_stay_on(self):
        for name in OURS:
            with self.subTest(name):
                self.assertTrue(os.path.isfile(os.path.join(ROOT, ".github", "workflows", name)))
                self.assertFalse(switched_off(name))

    # 322
    def test_upstreams_go_off(self):
        for name in ("ios-ci.yml", "android-ci.yml", "android-terrain-other.yml"):
            with self.subTest(name):
                self.assertTrue(switched_off(name))


if __name__ == "__main__":
    unittest.main()
