"""Check the counts for selectors that have several parameters."""

from pathlib import Path
import tempfile
import unittest

from recheck import compare
from openai_live import TESTS


class RecheckTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.rows = [dict(Row="1", Project="p", Class="Example", Test="testA",
                          ours_FAIL="1", ours_ERROR="0", ours_SKIP="1", ours_PASS="1")]
        for vm in ("ours", "cog", "x86"):
            (self.root / f"p.{vm}_run_completed.txt").write_text("Run #1 completed")
            (self.root / f"p.{vm}_test_results.txt").write_text("=== BATCH COMPLETE ===\n")
            self.results(vm, "PASS", "PASS", "PASS")

    def results(self, vm, *statuses):
        (self.root / f"p.{vm}_test_detail.txt").write_text(
            "".join(f"1\tExample\ttestA\t{status}\t1\n" for status in statuses))

    def test_separate_counts(self):
        row, = compare(self.rows, self.root)
        self.assertEqual(row[4:], [2, 1, 0, 1, "PASS", "PASS", "PASS"])

    def test_missing_parameter(self):
        self.results("cog", "PASS", "PASS")
        with self.assertRaisesRegex(ValueError, "needs 3 results"):
            list(compare(self.rows, self.root))

    def test_mixed_outcomes(self):
        self.results("ours", "FAIL", "PASS", "PASS")
        with self.assertRaisesRegex(ValueError, "mixed results"):
            list(compare(self.rows, self.root))

    def test_partial_run(self):
        (self.root / "p.x86_test_results.txt").write_text("Partial run")
        with self.assertRaisesRegex(ValueError, "Incomplete run"):
            list(compare(self.rows, self.root))


class LiveRecheckTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.live = self.root / "openai"
        project = "kasperosterbye-pharoaiactions"
        self.rows = [
            dict(Row="176", Project=project, Class=cls, Test=name,
                 ours_FAIL="0", ours_ERROR="1", ours_SKIP="0", ours_PASS="0")
            for cls, names in TESTS.items() for name in names
        ]
        self.rows.append(dict(self.rows[0], Class="AIAYouTubeEpisodeTest", Test="testMembersOnlyEpisode"))
        for vm in ("ours", "cog", "x86"):
            (self.live / vm).mkdir(parents=True)
            for prefix, rows, status in [(self.root / f"{project}.{vm}", self.rows, "ERROR"),
                                         (self.live / vm / "live", self.rows[:-1], "PASS")]:
                Path(f"{prefix}_run_completed.txt").touch()
                Path(f"{prefix}_test_results.txt").write_text("=== BATCH COMPLETE ===\n")
                Path(f"{prefix}_test_detail.txt").write_text("".join(
                    f"1\t{row['Class']}\t{row['Test']}\t{status}\t1\n" for row in rows))

    def test_only_report_the_actual_live_results(self):
        path = self.live / "cog/live_test_detail.txt"
        path.write_text(path.read_text().replace("PASS", "FAIL", 1))
        self.assertTrue(all(row[8:] == ["ERROR"] * 3 for row in compare(self.rows, self.root)))
        rows = list(compare(self.rows, self.root, self.live))
        self.assertEqual(rows[0][8:], ["PASS", "FAIL", "PASS"])
        self.assertTrue(all(row[8:] == ["PASS"] * 3 for row in rows[1:-1]))
        self.assertEqual(rows[-1][8:], ["ERROR"] * 3)

    def test_duplicate_or_incomplete_live_run(self):
        path = self.live / "ours/live_test_detail.txt"
        first = path.read_text().splitlines(keepends=True)[0]
        for data in (first + path.read_text(), first):
            path.write_text(data)
            with self.assertRaisesRegex(ValueError, "exactly once"):
                list(compare(self.rows, self.root, self.live))

    def test_live_run_cannot_replace_a_missing_package_run(self):
        (self.root / "kasperosterbye-pharoaiactions.x86_test_detail.txt").write_text("")
        with self.assertRaisesRegex(ValueError, "needs 1 results"):
            list(compare(self.rows, self.root, self.live))
