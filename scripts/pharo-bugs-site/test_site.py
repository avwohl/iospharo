"""Check the index, individual reports and downloadable proposals."""

import csv
import re
import unittest
from collections import Counter
from datetime import date
from html.parser import HTMLParser
from pathlib import Path

import gen


class ReportText(HTMLParser):
    """Collect rendered text, excluding attributes such as the search index."""

    def __init__(self, path):
        super().__init__()
        self.articles = {}
        self.parts = []
        self.slug = None
        self.feed(path.read_text(encoding="utf-8"))
        self.close()

    def handle_starttag(self, tag, attrs):
        if tag == "article":
            self.parts = []
            self.slug = None
        if tag == "a":
            href = dict(attrs).get("href", "")
            if href.startswith("bugs/"):
                self.slug = Path(href).stem

    def handle_data(self, data):
        self.parts.append(data)

    def handle_endtag(self, tag):
        if tag == "article":
            if self.slug is None or self.slug in self.articles:
                raise ValueError(f"Missing or duplicate report link for {self.slug}")
            self.articles[self.slug] = "".join(self.parts)


class ReportTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        gen.load_material()

    def test_index_and_report_show_the_same_fix(self):
        notes = gen.load("discussion")
        drafts = gen.load("adaptations")
        index = ReportText(gen.S / "index.html").articles
        self.assertEqual(index.keys(), gen.catalog.keys())
        for slug, report in gen.catalog.items():
            expected = []
            if change := gen.mapped.get(slug):
                note = notes[change["id"]]
                expected.extend(["Problem", note["problem"], "Proposed fix", note["change"], change["patch"]])
            for key in report["keys"]:
                if key in drafts:
                    draft = drafts[key]
                    expected.extend([draft["problem"], "Local image draft", draft["change"], gen.adaptations[key]])
            if not expected:
                expected = ["Observation", gen.observation(report), "patch"]
            page = ReportText(gen.S / "bugs" / (slug + ".html"))
            for location, text in [("index", index[slug]), ("report", "".join(page.parts))]:
                with self.subTest(slug=slug, location=location):
                    for part in expected:
                        self.assertTrue(part and part in text, f"Missing {part[:75]!r}")

    def test_proposal_openings(self):
        notes = gen.load("discussion")
        downloads = {}
        for path in (gen.S / "proposals").glob("*.txt"):
            content = path.read_text(encoding="utf-8-sig")
            patch = path.with_suffix(".patch")
            self.assertIn("Full diff · https://www.awohl.com/pharo_bugs1/proposals/" + patch.name, content)
            downloads[patch.read_bytes()] = content
        self.assertEqual(len(downloads), len(gen.mapped))
        for change in gen.mapped.values():
            with self.subTest(change=change["id"]):
                note = notes[change["id"]]
                archive = change["proposal"].split("\n\n", 1)[1]
                standalone = downloads[change["patch"].encode()].split("\n\n", 1)[1]
                intro, review = archive.split(gen.ARCHIVE_DIFF, 1)
                self.assertTrue(intro.startswith("## Problem\n\n" + note["problem"]))
                self.assertIn("## Proposed fix\n\n" + note["change"], intro)
                self.assertTrue(standalone.startswith(intro + "Full diff · "))
                self.assertIn("## Source", review)
                self.check_excerpt(intro, change["patch"])

    def test_submissions_are_distinct_from_related_upstream_prs(self):
        index = ReportText(gen.S / "index.html").articles
        tracker = gen.TRACKER.read_text()
        numbers = {name: number for number, (name, _) in gen.load("numbering")["proposals"].items()}
        for slug, change in gen.mapped.items():
            with self.subTest(slug=slug):
                self.assertEqual("Submitted · PR #" in index[slug], "submittedPR" in change)
                self.assertEqual("Reported · Issue #" in index[slug], "submittedIssue" in change)
                self.assertEqual("Companion · PR #" in index[slug], "companionPR" in change)
                pages = ["index.html", "projects.html", f"bugs/{slug}.html"]
                if number := numbers.get(change["id"]):
                    pages.append(gen.proposal_link(number).split("#")[0])
                for label, url in gen.submission_links(change):
                    self.assertIn(label, index[slug])
                    self.assertIn(f"{label} · {url}", change["proposal"])
                    self.assertIn(f"[{label}]({url})", tracker)
                    for page in pages:
                        self.assertIn(gen.anchor(url, label), (gen.S / page).read_text())

    def test_tracker_and_filter_cover_every_proposal_once(self):
        tracker = gen.TRACKER.read_text()
        targets = re.findall(r"\]\(([^)]+\.txt)\)", tracker)
        self.assertCountEqual(
            [(gen.TRACKER.parent / path).resolve() for path in targets],
            (gen.S / "proposals").glob("*.txt"),
        )
        index = (gen.S / "index.html").read_text()
        counts = Counter(re.findall(r'data-submission="([^"]+)"', index))
        self.assertEqual(sum(counts.values()), len(gen.mapped))
        for state in gen.SUBMISSION_STATES:
            self.assertIn(f"<option>{state}</option>", index)
            self.assertIn(f"## {state} ({counts[state]})", tracker)

    def test_local_review_notes_stay_out_of_downloads(self):
        tracker = gen.TRACKER.read_text()
        notes = [d["localReview"] for d in gen.mapped.values() if "localReview" in d]
        self.assertTrue(notes)
        self.assertEqual(tracker.count("**Local review** "), len(notes))
        for note, count in Counter(notes).items():
            self.assertEqual(tracker.count("**Local review** " + note), count)
        for change in gen.mapped.values():
            if "localReview" in change:
                self.assertNotIn(change["localReview"], change["proposal"])
        for target in re.findall(r"\]\(([^)]+)\)", tracker):
            if not target.startswith(("https://", "#")):
                self.assertTrue((gen.TRACKER.parent / target.split("#")[0]).exists(), target)

    def test_issue_then_pr_preserves_both_links(self):
        change = {"repo": "pharo-vm"}
        self.assertEqual(gen.submission_status(change), "Unsubmitted")
        change["submittedIssue"] = 1257
        self.assertEqual(gen.submission_status(change), "Issue only")
        change.update(submittedPR=1, companionPR={"repo": "pharo", "number": 2})
        self.assertEqual(gen.submission_status(change), "PR submitted")
        self.assertCountEqual([url for _, url in gen.submission_links(change)], [
            "https://github.com/pharo-project/pharo-vm/issues/1257",
            "https://github.com/pharo-project/pharo-vm/pull/1",
            "https://github.com/pharo-project/pharo/pull/2",
        ])

    def test_later_proposals_use_their_own_revisions_and_archives(self):
        projects = (gen.S / "projects.html").read_text()
        for slug, filename in [
            ("image-heap-storage", "pharo-heap-storage.patch"),
            ("cog-macos-openssl", "cog-macos-openssl.patch"),
        ]:
            change = gen.mapped[slug]
            key = change["repo"]
            report = (gen.S / "bugs" / (slug + ".html")).read_text()
            with self.subTest(slug=slug):
                self.assertEqual(change["patch"].encode(), (gen.TRACKER.parent / filename).read_bytes())
                self.assertNotEqual(change["revision"], gen.linkref(key))
                self.assertIn(gen.url(key, change["revision"]), report)
                self.assertIn(change["archive"]["sha"], report)
                self.assertNotIn(gen.archives[key]["path"], report)
                for page in (report, projects):
                    self.assertIn(change["archive"]["path"], page)
        original = gen.mapped["image-process-monitor-yield"]
        self.assertEqual(original["archive"], gen.archives["pharo"])
        self.assertEqual(gen.TRACKER.read_text().count(original["followupNote"]), 1)

    def test_dated_reports_show_the_archive_date(self):
        for slug, change in gen.mapped.items():
            if "edition" not in change:
                continue
            with self.subTest(slug=slug):
                report = (gen.S / "bugs" / (slug + ".html")).read_text()
                day = date.fromisoformat(change["edition"])
                self.assertIn(day.strftime("%d %B %Y"), report.split("<footer>")[1])

    def test_soogle_index_separates_retests_from_patch_status(self):
        html = (gen.S / "soogle.html").read_text()
        rows = re.findall(r'<tr data-key="([^"]+)" data-submission="([^"]+)" data-result="([^"]*)">(.*?)</tr>', html)
        packages = {
            change["repo"]: slug for slug, change in gen.mapped.items()
            if gen.catalog[slug]["section"] == "Package"
        }
        self.assertCountEqual([k for k, *_ in rows], gen.pkg.keys() | packages.keys())
        with (gen.S / "soogle-repairs-2026-12-26.tsv").open() as stream:
            latest = {r["Project"]: r["Result"] for r in csv.DictReader(stream, delimiter="\t")}
        self.assertEqual(len(latest), 80)
        self.assertNotIn("No retest", html)
        self.assertEqual(Counter(result for _, _, result, _ in rows),
                         {"Pass": 173, "Fail": 6, "Unfinished": 21, "": 2})
        for k, state, result, body in rows:
            with self.subTest(project=k):
                if k not in gen.pkg:
                    self.assertEqual(result, "")
                    self.assertIn("Dependency only", body)
                elif k in latest:
                    expected = {"Passed": "Pass", "Failed": "Fail"}.get(latest[k], "Unfinished")
                    self.assertEqual(result, expected)
                    self.assertIn("26 Dec", body)
                else:
                    complete = all(set(t) == {"PASS"} for t in gen.pkg[k]["tests"])
                    self.assertEqual(result, "Pass" if complete else "Unfinished")
                    self.assertIn("13 Dec", body)
                    if not complete:
                        self.assertRegex(body, "skipped|expected failures")
                if result:
                    self.assertIn(f"<strong>{result}</strong>", body)
                if k in packages:
                    slug = packages[k]
                    self.assertIn(f'bugs/{slug}.html', body)
                    self.assertEqual(state, gen.submission_status(gen.mapped[slug]))
                else:
                    self.assertEqual(state, "No package patch")
        for number in ("image-36", "image-48", "vm-10"):
            self.assertEqual(html.count(gen.proposal_link(number)), 1)
        section = gen.TRACKER.read_text().split("### Soogle repositories\n", 1)[1]
        active = [slug for slug in packages.values() if gen.submission_status(gen.mapped[slug]) == "Unsubmitted"]
        self.assertEqual(section.count(".txt)"), len(active))

    def check_excerpt(self, intro, patch):
        path = intro.split("### Changed lines · `")[1].split("`")[0]
        sample = intro.split("```diff\n")[1].split("\n```")[0]
        file_diff = patch.split("+++ b/" + path + "\n", 1)[1].split("\ndiff --git ", 1)[0]
        self.assertIn("\n" + sample + "\n", file_diff + "\n")
        self.assertTrue(any(line.startswith(("+", "-")) for line in sample.splitlines()))

    def test_earlier_pr_drafts_use_their_own_patches(self):
        directory = gen.ROOT.parents[1] / "docs" / "upstream" / "prs"
        for patch in directory.glob("*.patch"):
            with self.subTest(draft=patch.stem):
                draft = patch.with_suffix(".md").read_text()
                body, local = draft.split("\n---\n\n## Local data", 1)
                self.assertIn("## Pull request text\n\n### Problem", body)
                self.assertIn("### Proposed fix", body)
                self.assertIn("Local branch", local)
                self.check_excerpt(body.split("### The defect")[0], patch.read_text())


if __name__ == "__main__":
    unittest.main()
