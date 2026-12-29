"""Check the package report when a VM stops or two VMs disagree."""

import runpy
import tempfile
import unittest
from pathlib import Path


check_results = runpy.run_path(str(Path(__file__).with_name("row-state.py")))["check_results"]


class RowStateTest(unittest.TestCase):
    totals = "tests=2 P=2 F=0 E=0 S=0 T=0 X=0"
    detail = "Example>>same PASS\n" * 2

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        (self.root / "res").mkdir()
        self.fields = ["sample", "ok", "1", self.totals, self.totals, "0", "0", "0"]
        for vm in ("cog", "ours"):
            self.write(vm + ".status", self.detail)

    def write(self, suffix, data):
        if suffix.endswith(".status"):
            prefix = suffix.split(".")[0]
            self.write(prefix + "_run_completed.txt", "Run #1 completed")
            self.write(prefix + "_test_results.txt", "=== BATCH COMPLETE ===\n")
        (self.root / "res" / ("sample." + suffix)).write_text(data)

    def result(self):
        return check_results(self.root, "sample", self.fields)

    def test_two_or_three_vms(self):
        self.assertEqual(self.result(), "ok")
        self.write("x86.totals", "[exit=0] " + self.totals)
        self.assertEqual(self.result(), "MISSING-DETAIL")
        self.write("x86.status", self.detail)
        self.assertEqual(self.result(), "ok")

    def test_exit_codes(self):
        self.write("x86.totals", "[exit=1] " + self.totals)
        self.assertEqual(self.result(), "X86-DIFFERENCE")
        for index in (6, 7):
            self.fields[index] = "1"
            self.assertEqual(self.result(), "VM-EXIT")
            self.fields[index] = "0"

    def test_duplicate_test_names(self):
        self.write("x86.totals", "[exit=0] " + self.totals)
        self.write("x86.status", self.detail.replace("same", "other", 1))
        self.assertEqual(self.result(), "RESULTS-DIFFER")
        self.write("x86.status", "Example>>same PASS\n")
        self.assertEqual(self.result(), "INCOMPLETE-DETAIL")

    def test_detail_disagrees_with_summary(self):
        for vm in ("cog", "ours"):
            self.write(vm + ".status", self.detail.replace("PASS", "FAIL", 1))
        self.assertEqual(self.result(), "INVALID-TOTALS")

    def test_incomplete_comparison(self):
        self.write("x86.status", self.detail)
        self.assertEqual(self.result(), "MISSING-X86-TOTALS")
        self.write("x86.totals", "[exit=0] " + self.totals)
        self.write("x86_run_completed.txt", "")
        self.assertEqual(self.result(), "INCOMPLETE-BATCH")

    def test_missing_batch_end(self):
        self.write("cog_test_results.txt", "Total: 2\n")
        self.assertEqual(self.result(), "INCOMPLETE-BATCH")
        self.write("cog_test_results.txt", "=== BATCH COMPLETE ===\n")
        (self.root / "res/sample.ours_run_completed.txt").unlink()
        self.assertEqual(self.result(), "INCOMPLETE-BATCH")

    def test_empty_run(self):
        self.fields[3:5] = [self.totals.replace("2", "0")] * 2
        self.assertEqual(self.result(), "NO-RESULT")

    def test_difference_in_summary(self):
        self.fields[5] = "1"
        self.assertEqual(self.result(), "RESULTS-DIFFER")


if __name__ == "__main__":
    unittest.main()
