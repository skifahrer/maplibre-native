"""A workflow that opens a pull request labels it `workflow`, as the shared rules say."""

import glob
import os
import re
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OPENS = re.compile(r"\bgh pr create\b|/pulls\b[^\n]*-f head=")
LABELS = re.compile(r"--add-label workflow\b|--label workflow\b")


class WorkflowLabelTests(unittest.TestCase):
    # 228 its PR tells by the light grey `workflow` label that no person booked it
    def test_a_workflow_that_opens_a_pull_request_labels_it(self):
        opening = []
        for path in sorted(glob.glob(os.path.join(ROOT, ".github", "workflows", "*.y*ml"))):
            with open(path) as file:
                text = file.read()
            if OPENS.search(text):
                opening.append(os.path.basename(path))
                with self.subTest(os.path.basename(path)):
                    self.assertRegex(text, LABELS)
        self.assertTrue(opening, "no workflow opens a pull request, so this test checks nothing")


if __name__ == "__main__":
    unittest.main()
