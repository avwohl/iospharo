#!/usr/bin/env python3
"""Render the December 2026 review from its evidence and verified tar files.

This command never runs a VM or contacts any project. Run with --check to
validate the checked-in publication without writing any files.
"""

import argparse
import csv
import io
import json
import re
import tarfile
from collections import Counter, defaultdict
from datetime import date
from functools import cache
from hashlib import sha256
from html import escape as E
from html.parser import HTMLParser
from pathlib import Path, PurePosixPath
from urllib.parse import quote, unquote, urlsplit

ROOT = Path(__file__).resolve().parent
S = ROOT / "site"
INPUT = ROOT / "review"
TRACKER = ROOT.parents[1] / "docs" / "upstream" / "STATUS.md"
SUBMISSION_STATES = ("PR submitted", "Issue only", "Unsubmitted")
ARCHIVE_DIFF = "[Full diff](change.patch)\n\n---\n\n"


def load(name):
    return json.loads((INPUT / (name + ".json")).read_text(encoding="utf-8"))


def read_table(data):
    return list(csv.reader(io.StringIO(data.decode("utf-8")), delimiter="\t"))[1:]


def validate_hashes(text, files):
    expected = {}
    for line in text.splitlines():
        sha, path = line.split("  ", 1)
        if path in expected:
            raise ValueError(f"Duplicate checksum for {path}")
        expected[path] = sha
    if expected != files:
        mismatch = sorted(set(expected.items()) ^ set(files.items()))
        raise ValueError(f"Checksum mismatch {mismatch[:2]}")


def read_archive(path):
    """Read regular files only. No output paths are taken from the tar."""
    entries = {}
    with tarfile.open(path, mode="r:gz") as archive:
        for item in archive:
            member = PurePosixPath(item.name)
            if (
                not item.isfile()
                or member.is_absolute()
                or ".." in member.parts
                or member.parts[0] != path.name[:-7]
            ):
                raise ValueError(f"Unexpected archive member {item.name}")
            name = "/".join(member.parts[1:])
            if name in entries:
                raise ValueError(f"Duplicate {item.name}")
            entries[name] = archive.extractfile(item).read()
    validate_hashes(
        entries.pop("SHA256SUMS").decode(),
        {p: sha256(b).hexdigest() for p, b in entries.items()},
    )
    return entries


def hasrun(t):
    return bool(set(t) & {"FAIL", "ERROR", "TIMEOUT"})


def fmt(t):
    return (
        ", ".join((str(n) + " " if n > 1 else "") + k for k, n in sorted(t.items()))
        or "—"
    )


def tot(t):
    return f"{sum(t.values()):,} cases · " + ", ".join(
        f"{v:,} {k.lower()}" for k, v in t.items() if v
    )


def tsv(h, data):
    out = io.StringIO()
    w = csv.writer(out, delimiter="\t", lineterminator="\n")
    w.writerow(h)
    w.writerows(data)
    return out.getvalue()


refs = load("sources")
projects = list(refs)


def ref(k):
    return refs[k]


def repo(k):
    return refs[k]["repo"]


def url(k, revision=None):
    revision = revision or ref(k)["commit"]
    return (
        "https://github.com/"
        + repo(k)
        + ("/tree/" + revision if revision else "")
    )


def linkref(k):
    return ref(k)["commit"] or "Unresolved"


def recipe(k):
    return k in adaptations


def issue_rows(k):
    return issues[k]


def upstream_urls(report):
    (key,) = report["keys"]
    base = "https://github.com/" + repo(key)
    u = report["upstream"]
    return f"{base}/pull/{u['pr']}", f"{base}/issues/{u['issue']}"


def transpose(results, width):
    if any(len(row) != width for row in results.values()):
        raise ValueError("Wrong number of runs for a selector")
    return [{test: row[i] for test, row in results.items()} for i in range(width)]


catalog = load("reports")
pkg = load("packages")
settings = load("settings")
selected = settings["retested"]
vmorder = settings["vmOrder"]
methods = load("methods")
runs = load("runs")
img = transpose(runs["cases"], 5)
interactive = transpose(runs["interactive"], 2)
links = defaultdict(list)
for slug, report in catalog.items():
    if report["slug"] != slug or not re.fullmatch("[a-z0-9-]+", slug):
        raise ValueError(f"Unexpected report slug {slug}")
    for key in report["keys"]:
        links[key].append(slug)
heads = {}
for key, item in pkg.items():
    item["done"] = item["status"] in ("ok", "completed on retry", "retested")
    item["signal"] = any(map(hasrun, item["tests"]))
    heads[key] = {"branch": item["manifestBranch"], "commit": item["manifestCommit"]}

archives = {}
sources = defaultdict(dict, load("proposals"))
issues = defaultdict(list)
guards = {key: [] for key in settings["guarded"]}
adaptations = {}
mapped = {}


# Keep the source revisions and evidence of each review separate.
archive_sets = {"": {k: {} for k in projects}}
for key, changes in sources.items():
    for name, proposal in changes.items():
        edition = proposal.get("edition", "")
        if edition and not re.fullmatch(r"\d{4}-\d{2}-\d{2}", edition):
            raise ValueError(f"Invalid archive date {edition}")
        archive_sets.setdefault(edition, {}).setdefault(key, {})[name] = proposal


def load_archive_set(edition, projects_in_set):
    folder = S / "archives" / edition
    manifest = list(
        csv.DictReader(
            io.StringIO((folder / "manifest.tsv").read_text(encoding="utf-8")),
            delimiter="\t",
        )
    )
    byrepo = {repo(k): k for k in projects_in_set}
    if len(manifest) != len(byrepo) or {r["Repository"] for r in manifest} != set(
        byrepo
    ):
        raise ValueError("Archive manifest and reviewed repositories disagree")
    hashes = {}
    for row in manifest:
        k = byrepo[row["Repository"]]
        changes = projects_in_set[k]
        revision = linkref(k)
        if edition:
            (revision,) = {change["commit"] for change in changes.values()}
            if not re.fullmatch("[0-9a-f]{40}", revision):
                raise ValueError(f"Invalid revision for {k}")
        name = row["Archive"]
        if not re.fullmatch("[a-z0-9._-]+[.]tar[.]gz", name):
            raise ValueError(f"Unexpected download name {name}")
        path = folder / name
        hashes[name] = sha256(path.read_bytes()).hexdigest()
        if (
            row["Source reference"] != revision
            or row["SHA256"] != hashes[name]
            or int(row["Bytes"]) != path.stat().st_size
        ):
            raise ValueError(f"Archive metadata mismatch for {k}")
        archive = {
            "path": path.relative_to(S).as_posix(),
            "sha": hashes[name],
            "bytes": path.stat().st_size,
        }
        if not edition:
            archives[k] = archive
        entries = read_archive(path)
        for slug in links[k]:
            report = catalog[slug]
            if "upstream" not in report or report["fix"] not in changes:
                continue
            pr, issue = upstream_urls(report)
            for doc in (
                "README.md",
                f"reports/{slug}.md",
                f"changes/{report['fix']}/PROPOSAL.md",
            ):
                body = entries[doc].decode()
                if not all(s in body for s in (pr, issue, report["upstream"]["scope"])):
                    raise ValueError(
                        f"Missing upstream reference for {slug} in {name}/{doc}"
                    )
        if edition and entries.keys() & {"review/guarded.st", "guards.tsv", "observations.tsv"}:
            raise ValueError(f"Later proposals cannot replace the original package results for {k}")
        if "review/guarded.st" in entries:
            adaptations[k] = entries["review/guarded.st"].decode()
        if "guards.tsv" in entries:
            guards[k] = [
                " ".join(values) for values in read_table(entries["guards.tsv"])
            ]
        if "observations.tsv" in entries:
            issues[k] = read_table(entries["observations.tsv"])
        diffs = {
            n.split("/")[1]
            for n in entries
            if n.startswith("changes/") and n.endswith("/change.patch")
        }
        if diffs != set(changes) or int(row["Diffs"]) != len(diffs):
            raise ValueError(f"Patch count or proposal mismatch for {k}")
        for change, info in changes.items():
            prefix = "changes/" + change + "/"
            delta = entries[prefix + "change.patch"].decode()
            test_patch = entries.get(prefix + "regression-tests.patch", b"").decode()
            paired = read_table(entries.get(prefix + "regression-results.tsv", b""))
            if bool(test_patch) != bool(paired):
                raise ValueError(f"Missing regression patch or results for {change}")
            if test_patch and (
                not test_patch.startswith("diff --git ")
                or not delta.endswith("\n" + test_patch)
                or info["grade"] != "Paired tests"
                or any(
                    len(row) != 3 or row[1] not in ("3 FAIL", "3 ERROR")
                    or row[2] != "3 PASS" for row in paired
                )
            ):
                raise ValueError(f"Inconsistent regression tests for {change}")
            info.update(
                id=change,
                revision=revision,
                archive=archive,
                repo=k,
                patch=delta,
                test_patch=test_patch,
                paired=paired,
                paired_classes=read_table(entries.get(prefix + "class-results.tsv", b"")),
                proposal=entries[prefix + "PROPOSAL.md"].decode(),
                files=re.findall(r"^diff --git a/(.*?) b/", delta, re.MULTILINE),
                tests=read_table(entries.get(prefix + "focused-checks.tsv", b"")),
                regress=read_table(entries.get(prefix + "regression-classes.tsv", b"")),
            )
            if not info["files"] or not info["proposal"]:
                raise ValueError(f"Incomplete proposal {change}")
    if set(hashes) != {p.name for p in folder.glob("*.tar.gz")}:
        raise ValueError("Unexpected archive list")
    validate_hashes((folder / "SHA256SUMS").read_text(), hashes)


def load_material():
    for edition, group in archive_sets.items():
        load_archive_set(edition, group)
    for slug, relations in load("related").items():
        ((k, name),) = relations
        mapped[slug] = sources[k][name]
    # Every published diff must have a visible report, including dependencies
    # without a row in the package run.
    expected = Counter((k, name) for k, changes in sources.items() for name in changes)
    actual = Counter((d["repo"], d["id"]) for d in mapped.values())
    if expected != actual:
        raise ValueError(f"Missing or duplicate reports: {expected - actual}, {actual - expected}")


generated = {}


def write(path, text):
    if path in generated:
        raise ValueError(f"Duplicate output {path}")
    generated[path] = text.encode("utf-8")


class Links(HTMLParser):
    def __init__(self, path):
        super().__init__()
        self.path = path

    def handle_starttag(self, tag, attrs):
        for name, value in attrs:
            if name not in ("href", "src"):
                continue
            u = urlsplit(value)
            if u.scheme == "https":
                continue
            target = (self.path.parent / unquote(u.path)).resolve()
            if (
                u.scheme
                or u.netloc
                or not target.is_relative_to(S)
                or not (target in generated or target.is_file())
            ):
                raise ValueError(f"Broken or unsafe link in {self.path.name} {value}")
            if u.fragment and target in generated:
                marker = f'id="{unquote(u.fragment)}"'.encode()
                if generated[target].count(marker) != 1:
                    raise ValueError(f"Missing or duplicate anchor in {value}")


def matrix(k):
    p = pkg[k]
    return [
        [runner, tot(t) if t else "No totals"]
        for runner, t in zip(
            ["Stock Cog", "iospharo ARM64", "iospharo x86-64"], p["tests"]
        )
    ]


def rowstatus(k):
    p = pkg[k]
    return {
        "ok": "Completed",
        "completed on retry": "Completed on retry",
        "retested": "Retested",
        "PATCH-FAIL": "Patch failed",
        "BOTH-INCOMPLETE": "Incomplete",
        "COG-INCOMPLETE": "Cog incomplete",
        "OURS-INCOMPLETE": "iospharo incomplete",
    }.get(p["status"], p["status"].split(" ")[0].capitalize())


def striptail(name):
    return re.sub(r"^20-|^\d+-|^source-", "", name).replace("-", " ")


def archive_label(k):
    project = {"pharo": "Pharo image", "pharo-vm": "Pharo VM"}.get(k, repo(k))
    contents = []
    count = len(archive_sets[""][k])
    if count:
        contents.append("1 patch" if count == 1 else f"{count} patches")
    if recipe(k):
        contents.append("Smalltalk file-in")
    description = " and ".join(contents) or "test report only"
    return f"{project} — {description} (.tar.gz)"


def case_rows(d):
    return [[c] + [fmt(s.get(c, {})) for s in img] for c in sorted(d["tests"])]


column = [
    "Test",
    "Stock Cog",
    "Cog + image changes",
    "Combined build",
    "iospharo ARM64",
    "iospharo x86-64",
]
headers = ["Test", "Stock Cog", "iospharo ARM64", "iospharo x86-64"]


def anchor(u, text, button=False):
    return (
        '<a href="'
        + E(u)
        + '"'
        + (' class="button"' if button else "")
        + ">"
        + E(str(text))
        + "</a>"
    )


def para(t, cl=""):
    return '<p class="' + cl + '">' + E(str(t)) + "</p>"


def submission_status(change):
    if "submittedPR" in change:
        return "PR submitted"
    if "submittedIssue" in change:
        return "Issue only"
    return "Unsubmitted"


def submission_links(change):
    """Keep an earlier issue visible if a proposal later gets a PR."""
    base = "https://github.com/" + repo(change["repo"])
    if "submittedPR" in change:
        pr = change["submittedPR"]
        yield f"Submitted · PR #{pr}", f"{base}/pull/{pr}"
    if "companionPR" in change:
        if "submittedPR" not in change:
            raise ValueError(f"Missing main PR for {change['id']}")
        companion = change["companionPR"]
        pr = companion["number"]
        yield f"Companion · PR #{pr}", f"https://github.com/{repo(companion['repo'])}/pull/{pr}"
    if "submittedIssue" in change:
        issue = change["submittedIssue"]
        yield f"Reported · Issue #{issue}", f"{base}/issues/{issue}"


def submission_badge(slug):
    change = mapped.get(slug)
    if not change:
        return ""
    return " ".join(
        f'<span class="badge">{anchor(url, label)}</span>'
        for label, url in submission_links(change)
    )


def upstream_notice(report, *, brief=False):
    if "upstream" not in report:
        return ""
    u = report["upstream"]
    pr, issue = upstream_urls(report)
    label = anchor(pr, f"Upstream PR #{u['pr']}") + " · " + E(u["scope"])
    if brief:
        return "<small>" + label + "</small>"
    return (
        '<p class="hint"><strong>'
        + label
        + "</strong><br>Open on 13 December 2026 for "
        + anchor(issue, f"issue #{u['issue']}")
        + ". "
        + E(u["detail"])
        + " The results below cover the local draft. We did not test the upstream PR.</p>"
    )


def tag(s):
    cls = (
        "green"
        if s in ["Paired tests", "Combined build", "Retested", "Retested package"]
        else "amber"
        if s
        in [
            "Observed",
            "Mixed evidence",
            "Incomplete",
            "Numerical draft",
            "Patched only",
            "Build only",
        ]
        else ""
    )
    return f'<span class="badge {cls}">{E(s)}</span>'


@cache
def asset(name):
    # The public host caches CSS for a week. Refresh it when its contents change.
    return name + "?v=" + sha256((S / name).read_bytes()).hexdigest()[:12]


def page(f, title, body, *, dates="13 December 2026"):
    pre = "../" if "/" in f else ""
    nav = "".join(
        anchor(pre + dest, label)
        for label, dest in [
            ("Reports", "index.html"),
            ("Downloads", "projects.html"),
            ("Packages", "packages.html"),
            ("Methods", "methods.html"),
        ]
    )
    write(
        S / f,
        f'''<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>{E(title)} · Pharo maintenance reports</title><link rel="stylesheet" href="{pre}{asset('style.css')}"><script defer src="{pre}{asset('filter.js')}"></script></head>
<body><header><div><a class="identity" href="{pre}index.html">Pharo maintenance reports</a><nav>{nav}</nav></div></header>
<main>{body}</main><footer>Independent, AI-assisted review · {dates} · {anchor(pre + "methods.html", "Methods and limitations")}</footer></body></html>''',
    )


def table(h, items, raw=False, attrs=None):
    if not items:
        return ""
    th = "".join('<th scope="col">' + E(c) + "</th>" for c in h)
    trs = []
    for i, row in enumerate(items):
        assert len(h) == len(row), (h, row[:2])
        a = "" if attrs is None else " " + attrs[i]
        trs.append(
            "<tr"
            + a
            + ">"
            + "".join("<td>" + (str(c) if raw else E(str(c))) + "</td>" for c in row)
            + "</tr>"
        )
    return (
        '<div class="wrap"><table><thead><tr>'
        + th
        + "</tr></thead><tbody>"
        + "".join(trs)
        + "</tbody></table></div>"
    )


def attrs(extra, **kw):
    return " ".join(
        "data-" + k + '="' + E(v) + '"' for k, v in dict(key=extra, **kw).items()
    )


def filters(label, **kw):
    s = (
        '<div class="filters"><input type="search" aria-label="'
        + label
        + '" placeholder="'
        + label
        + '">'
    )
    for k, (title, options) in kw.items():
        s += (
            '<select name="'
            + k
            + '" aria-label="'
            + title
            + '"><option value="">'
            + title
            + "</option>"
            + "".join("<option>" + E(x) + "</option>" for x in options)
            + "</select>"
        )
    return s + '<output aria-live="polite"></output></div>'


def stats(*pairs):
    return (
        '<div class="stats">'
        + "".join(f"<div><b>{n:,}</b>{E(text)}</div>" for n, text in pairs)
        + "</div>"
    )


def download(k, *, on_report=False, button=False):
    # Keep the published filenames in sync with the checksum manifest.
    label = archive_label(k)
    path = archives[k]["path"]
    if on_report:
        return anchor("../" + path, "Download " + label, button)
    return anchor(path, label)


def tier(k):
    return (
        "Git patches" if sources[k] else "Image draft" if recipe(k) else "Evidence only"
    )


def code(t):
    return "<code>" + E(t) + "</code>"


def projlist(keys):
    return ", ".join(repo(k) for k in keys)


def title(t, over, lead):
    return para(over, "over") + "<h1>" + E(t) + "</h1>" + para(lead, "lead")


def casesummary(d):
    if d["section"] == "Package":
        return " · ".join(
            f"Row {pkg[k]['row']} · {rowstatus(k)}" if k in pkg else "Dependency only"
            for k in d["keys"]
        )
    return projlist(d["keys"])


def proposal_label(number):
    area, n = number.split("-")
    return {"vm": "VM", "image": "Image"}[area] + " " + n


def proposal_link(number):
    return number.split("-")[0] + ".html#" + number


def proposal_files(entry, prefix=""):
    base = prefix + entry["base"]
    return (
        anchor(base + ".txt", "Proposal text")
        + " · "
        + anchor(base + ".patch", "Git patch")
        + (" · " + anchor(base + "-tests.diff", "Tests only") if entry["has_tests"] else "")
    )


def show_diff(lines):
    """Preserve patch characters, including line endings and context markers."""
    parts = []
    for line in lines:
        style = (
            "file" if line.startswith(("diff --git ", "--- ", "+++ "))
            else "hunk" if line.startswith("@@")
            else "addition" if line.startswith("+")
            else "deletion" if line.startswith("-")
            else ""
        )
        text = E(line, quote=False)
        parts.append(f'<span class="{style}">{text}</span>' if style else text)
    return "<pre><code>" + "&#10;".join(parts) + "</code></pre>"


def explanation(label, text):
    return '<p class="change"><strong>' + E(label) + '</strong> ' + E(text) + '</p>'


def code_review(filename, sample, summary, label, source):
    return (
        '<figure class="excerpt"><figcaption>'
        + E(filename) + " · Excerpt</figcaption>" + sample + "</figure>"
        + '<details class="patch"><summary>' + E(summary) + '</summary>'
        + '<div tabindex="0" role="region" aria-label="' + E(label) + '">'
        + source + "</div></details>"
    )


def draft_code(k, note):
    lines = adaptations[k].split("\n")
    start = next((i for i, line in enumerate(lines) if line.strip() == note["excerpt"]), None)
    if start is None or not 0 < note["lines"] <= len(lines) - start:
        raise ValueError(f"Stale Smalltalk excerpt for {k}")

    def listing(text):
        return "<pre>" + code(text).replace("\n", "&#10;") + "</pre>"

    return code_review(
        "guarded.st",
        listing("\n".join(lines[start : start + note["lines"]])),
        "View Smalltalk code · guarded.st",
        "Local image draft",
        listing(adaptations[k]),
    )


def proposal_excerpt(d, note, *, expand=False):
    # Extract a contiguous example from the same patch linked in the entry.
    # Matching the start of the line keeps the excerpt independent of indentation.
    lines = d["patch"].split("\n")
    excerpt = note["excerpt"]
    start = next(
        (i for i, line in enumerate(lines)
         if line and (line[0] + line[1:].lstrip()).startswith(excerpt)),
        None,
    )
    if start is None or excerpt[0] not in "+-":
        raise ValueError(f"Stale code excerpt for {d['id']}")
    sample = lines[start : start + note["lines"]]
    if not sample or len(sample) != note["lines"] or not all(
        line.startswith((" ", "+", "-")) for line in sample
    ):
        raise ValueError(f"Code excerpt crosses a hunk in {d['id']}")
    path = next(
        line[6:] for line in reversed(lines[:start]) if line.startswith("+++ b/")
    )
    if expand:
        # A proposal has room to show both sides of a short replacement.
        # Keep the reviewed excerpt for long blocks and new files.
        left, right = start, start + len(sample)
        while left and lines[left - 1].startswith(("+", "-")):
            left -= 1
        while right < len(lines) and lines[right].startswith(("+", "-")):
            right += 1
        if (
            right - left <= 12
            and lines[left].startswith("-")
            and sum(map(len, lines[left:right])) <= 700
        ):
            sample = lines[left:right]
    return path, sample


def proposal_intro(d, note):
    path, sample = proposal_excerpt(d, note, expand=True)
    submission = "".join(f"{label} · {url}\n\n" for label, url in submission_links(d))
    if "submissionNote" in d:
        submission += d["submissionNote"] + "\n\n"
    return (
        f"## Problem\n\n{note['problem']}\n\n"
        f"## Proposed fix\n\n{note['change']}\n\n"
        f"### Changed lines · `{path}` (excerpt)\n\n"
        + "```diff\n" + "\n".join(sample) + "\n```\n\n"
        + submission
    )


def proposal_discussion(d, note):
    path, sample = proposal_excerpt(d, note)
    n = len(d["files"])
    return (
        explanation("Problem", note["problem"])
        + (explanation("Submission", d["submissionNote"]) if "submissionNote" in d else "")
        + explanation("Proposed fix", note["change"])
        + (explanation("26 December update", d["followupNote"]) if "followupNote" in d else "")
        + code_review(
            path.rsplit("/", 1)[-1],
            show_diff(sample),
            f"View full diff · {n} " + ("file" if n == 1 else "files"),
            "Full patch",
            show_diff(d["patch"].split("\n")),
        )
    )


def proposal_evidence(d, note):
    results = ""
    if d["paired"]:
        count = len(d["paired"])
        checks = "1 new test" if count == 1 else f"{count} new tests"
        outcomes = Counter(row[1] for row in d["paired"])
        before = ", ".join(
            f"{3 * occurrences} {'errors' if status == '3 ERROR' else 'failures'}"
            for status, occurrences in outcomes.items()
        )
        results = para(
            f"{checks} · {before} before · {3 * count} passes after · macOS ARM64",
            "muted",
        )
    return para(note["review"], "review") + results


def proposal_row(number, entry, entries, numbering):
    r = entry["report"]
    detail = anchor("bugs/" + r["slug"] + ".html", entry["title"])
    related = ""
    for vm, image, note in numbering["companions"]:
        if number not in (vm, image):
            continue
        other = image if number == vm else vm
        partner = entries[other]
        related += (
            '<div class="companion">'
            + anchor(proposal_link(other), proposal_label(other))
            + " · "
            + anchor("bugs/" + partner["report"]["slug"] + ".html", partner["title"])
            + " · "
            + proposal_files(partner)
            + "<small>" + E(note) + "</small></div>"
        )
    if number in numbering["observations"]:
        slug, label = numbering["observations"][number]
        related += (
            '<small class="observation">'
            + anchor("bugs/" + slug + ".html", label)
            + " · Observation only, no image patch</small>"
        )
    return (
        f'<li id="{number}" value="{number.split("-")[1]}">'
        + anchor(proposal_link(number), proposal_label(number))
        + '<div class="proposal"><div class="proposal-title">'
        + detail
        + "</div>"
        + '<div class="proposal-links">'
        + tag(r["tag"])
        + submission_badge(r["slug"])
        + proposal_files(entry)
        + upstream_notice(r, brief=True)
        + "</div>"
        + entry["discussion"]
        + entry["evidence"]
        + related
        + "</div></li>"
    )


def review_period(editions):
    end = date.fromisoformat(max(filter(None, editions), default="2026-12-14"))
    start = "13" if (end.year, end.month) == (2026, 12) else "13 December 2026"
    return start + "–" + end.strftime("%d %B %Y")


def render_proposals():
    """Keep public numbers independent of sort order, test results and GitHub PRs."""
    numbering = load("numbering")
    discussions = load("discussion")
    by_slug = {}
    numbers = {change: n for n, (change, _) in numbering["proposals"].items()}
    for slug, d in mapped.items():
        r = catalog[slug]
        change = d["id"]
        if d["repo"] not in r["keys"] or not re.fullmatch("[A-Za-z0-9-]+", change):
            raise ValueError(f"Proposal and report disagree for {slug}")
        number = numbers.pop(change, None)
        if r["section"] == "Package":
            if number:
                raise ValueError(f"Unexpected VM or image number for {slug}")
            target = "bugs/" + slug + ".html"
        else:
            pattern = r["section"].lower() + r"-[1-9][0-9]*"
            if r["fix"] != change or not re.fullmatch(pattern, number or ""):
                raise ValueError(f"Invalid proposal number {number} for {change}")
            target = proposal_link(number)
        name = (number or "package") + "-" + striptail(change).lower().replace(" ", "-")
        base = "proposals/" + name
        note = discussions.pop(change)
        by_slug[slug] = dict(
            report=r, base=base, repo=d["repo"], number=number, grade=d["grade"],
            problem=note["problem"],
            has_tests=bool(d["test_patch"]),
            discussion=proposal_discussion(d, note),
        )
        if number:
            by_slug[slug].update(
                title=numbering["proposals"][number][1],
                evidence=proposal_evidence(d, note),
            )
        # Keep the patch byte-identical and adapt the archive instructions.
        write(S / (base + ".patch"), d["patch"])
        heading, body = d["proposal"].split("\n\n", 1)
        intro = proposal_intro(d, note)
        if not body.startswith(intro + ARCHIVE_DIFF):
            raise ValueError(f"Stale PROPOSAL.md in {d['repo']} for {change}")
        root = "https://www.awohl.com/pharo_bugs1/"
        body = body.removeprefix(intro + ARCHIVE_DIFF)
        body = body.replace("the adjacent change.patch", name + ".patch")
        if d["test_patch"]:
            write(S / (base + "-tests.diff"), d["test_patch"])
            body = body.replace("regression-tests.patch", name + "-tests.diff")
        if number:
            heading = heading.replace("# ", f"# {proposal_label(number)} · ", 1)
        if "followupNote" in d:
            body += "\n## 26 December update\n\n" + d["followupNote"] + "\n"
        body = re.sub(r"[ \t]+$", "", body, flags=re.MULTILINE)
        text = (
            heading + "\n\n" + intro
            + f"Full diff · {root}{base}.patch\n\nReport · {root}{target}\n\n---\n\n"
            + body
        )
        # The host serves text/plain without a charset. Mark only the text as UTF-8.
        write(S / (base + ".txt"), "\ufeff" + text)
    if numbers or discussions:
        raise ValueError(f"Unused numbers or notes {sorted(numbers.keys() | discussions.keys())}")

    numbered = {e["number"]: e for e in by_slug.values() if e["number"]}
    entries = {n: numbered[n] for n in numbering["proposals"]}
    for area, heading, other, lead in [
        (
            "vm", "VM", "image",
            "Each VM number identifies one pharo-project/pharo-vm change. Linked image changes keep their own numbers.",
        ),
        (
            "image", "Pharo image", "vm",
            "The core changes target pharo-project/pharo. Proposals for other repositories in the image are grouped by project below.",
        ),
    ]:
        groups = defaultdict(list)
        for number, entry in entries.items():
            if number.startswith(area + "-"):
                groups[entry["repo"]].append(number)
        page_title = heading + " proposals"
        count = sum(map(len, groups.values()))
        other_title = "VM" if other == "vm" else "Pharo image"
        body = title(page_title, f"{count} proposals · Pharo 15", lead)
        body += (
            '<div class="actions">'
            + anchor(other + ".html", other_title + " proposals", True)
            + anchor("projects.html", "Project archives")
            + anchor("methods.html", "How to read the evidence")
            + "</div>"
        )
        body += para(
            "Select a number for a permanent link or a title for the test report. Each excerpt comes from the local draft. Lines marked − are removed and lines marked + are added. Expand the full diff to see every file.",
            "muted",
        )
        body += para(
            "Where available, apply “Tests only” to the original revision to reproduce the failure. Apply “Git patch” to a separate clean checkout to run the same tests with the proposed fix. The proposal text gives the steps.",
            "muted",
        )
        body += (
            '<details class="jump" id="contents"><summary>Jump to a proposal</summary>'
            + "".join(
                anchor(proposal_link(n), proposal_label(n) + " · " + entry["title"]
                       + " · " + submission_status(mapped[entry["report"]["slug"]]))
                for n, entry in entries.items() if n.startswith(area + "-")
            )
            + "</details>"
        )
        if area == "vm":
            body += para(
                "The original ARM64 comparison used VM 1 through VM 9 together. The 14 December tests checked individual proposals on macOS ARM64. VM 10 covers a separate plugin experiment on 26 December.",
                "muted",
            )
        if len(groups) > 1:
            body += '<div class="actions">' + "".join(
                anchor(f"{area}.html#{k}", f"{repo(k)} ({len(nums)})")
                for k, nums in groups.items()
            ) + "</div>"
        for k, nums in groups.items():
            body += (
                f'<h2 id="{k}">' + E(repo(k)) + "</h2>"
                + '<ol class="proposals" role="list">'
                + "".join(
                    proposal_row(n, entries[n], entries, numbering)
                    for n in sorted(nums, key=lambda s: int(s.split("-")[1]))
                )
                + "</ol>"
            )
        editions = (
            mapped[entries[n]["report"]["slug"]].get("edition")
            for nums in groups.values() for n in nums
        )
        page(area + ".html", page_title, body, dates=review_period(editions))
    return by_slug


def render_tracker(proposals):
    """Count each proposal once, including those with a companion PR."""
    groups = {state: [] for state in SUBMISSION_STATES}
    areas = ("VM", "Image", "Package")
    headings = {"VM": "VM", "Image": "Pharo image", "Package": "Soogle repositories"}
    totals = Counter()
    image_repos = Counter()
    for slug, entry in proposals.items():
        change = mapped[slug]
        number = entry["number"]
        area = entry["report"]["section"]
        name = proposal_label(number) if number else "Soogle"
        title = entry.get("title", repo(change["repo"]))
        proposal = f"[{name} · {title}](../../scripts/pharo-bugs-site/site/{entry['base']}.txt)"
        links = [f"[{label}]({url})" for label, url in submission_links(change)]
        if "upstream" in entry["report"]:
            pr, _ = upstream_urls(entry["report"])
            links.append(f"[Related PR by another contributor]({pr})")
        if "submissionNote" in change:
            links.append(change["submissionNote"])
        if not number:
            if change["repo"] not in pkg:
                links.append("Dependency only. We checked the source.")
            links.append(entry["problem"])
        elif not links:
            links.append(repo(change["repo"]))
        if "edition" in change:
            links.append(change["note"])
        if "followupNote" in change:
            links.append(change["followupNote"])
            local = ROOT.parent / "image-fixes" / (change["id"] + ".st")
            if local.is_file():
                links.append(f"[Local image fix](../../scripts/image-fixes/{local.name})")
        if "soogleProject" in change:
            k = change["soogleProject"]
            links.append(f"[Soogle row {pkg[k]['row']} · {repo(k)}](../results/soogle-repairs-2026-12-26.tsv)")
        if "localReview" in change:
            links.insert(0, "**Local review** " + change["localReview"])
        order = (areas.index(area), int(number.split("-")[1]) if number else 0, title.lower())
        state = submission_status(change)
        if state == "Unsubmitted" and area == "Image":
            image_repos[repo(change["repo"])] += 1
        groups[state].append((order, proposal, "<br>".join(links)))
        totals[area, state] += 1
        totals["Total", state] += 1

    lines = [
        "# Pharo 15 proposal status", "",
        "This list tracks our Pharo submissions since December 2026. Each proposal counts once, even if it has a companion PR.",
        "The links show the current review and merge status on GitHub. Other contributors’ PRs do not count as our submissions.", "",
        "[1 January review](2027-01-01/README.md) · [31 December review](review-2026-12-31.md) · [Review procedure](review-checklist.md) · [Soogle repositories](#soogle-repositories) · [How to update this list](../../scripts/pharo-bugs-site/README.md#numbered-proposals)", "",
        "Submission counts include archived drafts. A retired or withdrawn draft stays in the archive under its original number.", "",
        "| Area | " + " | ".join(SUBMISSION_STATES) + " | Total |",
        "|---|---:|---:|---:|---:|",
    ]
    for area in (*areas, "Total"):
        counts = [totals[area, state] for state in SUBMISSION_STATES]
        lines.append("| " + " | ".join(map(str, [headings.get(area, area), *counts, sum(counts)])) + " |")
    table_header = ["", "| Proposal | Repository and notes |", "|---|---|"]
    for state, rows in groups.items():
        lines.extend(["", f"## {state} ({len(rows)})"])
        if state != "Unsubmitted":
            lines.extend(table_header)
        rows.sort()
        for i, area in enumerate(areas):
            subset = [row for row in rows if row[0][0] == i]
            if not subset:
                continue
            if state == "Unsubmitted":
                lines.extend(["", "### " + headings[area]])
                if area == "Image":
                    lines.extend(["", " · ".join(
                        f"[{name}](https://github.com/{name}) ({count})"
                        for name, count in image_repos.most_common()
                    )])
                if area == "Package":
                    lines.extend([
                        "",
                        "The [Soogle index](../../scripts/pharo-bugs-site/site/soogle.html) lists 200 projects and two dependencies.",
                        "The [26 December review](../soogle-repairs-2026-12-26.md) covers 80 projects.",
                        "The [test results](../results/soogle-repairs-2026-12-26.tsv) include local changes and retries.",
                        "See Image 48 for Heap, Image 36 for ProcessMonitor and VM 10 for macOS SSL.",
                    ])
                lines.extend(table_header)
            for _, proposal, notes in subset:
                lines.append(f"| {proposal} | {notes} |")
    write(TRACKER, "\n".join(lines) + "\n")


def observation(r):
    """Show a concrete result when there is no patch or local draft to review."""
    if r["section"] != "Package" or len(r["keys"]) > 1 or r["slug"] == "pkg-pillar":
        return r["note"]
    (k,) = r["keys"]
    p = pkg[k]
    if not p["done"]:
        return {
            "LOAD-FAIL": "The package could not be loaded, so the test run did not start.",
            "PREP-FAIL": "The package setup failed before the tests could run.",
            "NO-TEST-CLASSES": "The runner found no test classes in this configuration.",
            "COG-INCOMPLETE": "The stock Cog run did not finish, leaving the runtime comparison incomplete.",
        }.get(p["status"].split()[0], r["note"])
    if issues[k]:
        test, *outcomes = issues[k][0]
        verbs = {"FAIL": "failed", "TIMEOUT": "timed out", "ERROR": "raised an error", "PASS": "passed"}
        if len(set(outcomes)) == 1:
            result = verbs[outcomes[0]] + " on all three runtimes"
        else:
            result = ", ".join(
                f"{verbs[value]} on {runner}" for runner, value in zip(headers[1:], outcomes)
            )
        others = len(issues[k]) - 1
        more = ""
        if others:
            noun = "test" if others == 1 else "tests"
            more = f" The report lists {others} more affected {noun}."
        return f"{test} {result}." + more
    if p["signal"]:
        return " · ".join(
            f"{runner} {fmt({s: n for s, n in t.items() if s in ('FAIL', 'ERROR', 'TIMEOUT')})}"
            for runner, t in zip(headers[1:], p["tests"])
        )
    return "The prepared runs recorded no unexpected failures. The original issue remains unconfirmed on a clean checkout."


def report_summary(r, entry, drafts, *, on_report=False):
    """Share the visible problem, fix and code between the index and the report."""
    body = ""
    if entry:
        body = (
            entry["discussion"]
            + '<div class="proposal-links">'
            + (tag(entry["grade"]) if entry["grade"] != r["tag"] else "")
            + proposal_files(entry, "../" if on_report else "")
            + "</div>"
        )
    for k in r["keys"]:
        if not recipe(k):
            continue
        note = drafts[k]
        body += (
            explanation("Local issue" if entry else "Problem", note["problem"])
            + explanation("Local image draft", note["change"])
            + draft_code(k, note)
        )
    if not body:
        body = explanation("Observation", observation(r))
        if related := r.get("relatedProposal"):
            prefix = "../" if on_report else ""
            body += (
                '<p class="review">No separate ' + E(r["section"].lower()) + " patch. See "
                + anchor(prefix + proposal_link(related), proposal_label(related))
                + " for the related proposal.</p>"
            )
        else:
            body += para("No patch proposed.", "review")
    return '<div class="proposal">' + body + "</div>"


SOOGLE_RESULTS = ("Pass", "Fail", "Unfinished")


def soogle_result(key, row):
    """Use the latest three-VM comparison and keep the reason for an unfinished check."""
    if row:
        date = "26 Dec"
        notes = row["Notes"]
        if not row["Cases"]:
            return "Unfinished", date, notes
        tests = [
            {label: int(row[vm + "_" + label]) for label in ("PASS", "FAIL", "ERROR", "TIMEOUT", "SKIP", "XFAIL")}
            for vm in ("cog", "ours", "x86")
        ]
    else:
        date = "13 Dec" if key in selected else "12–13 Dec"
        notes = ""
        if not pkg[key]["done"]:
            return "Unfinished", date, rowstatus(key)
        tests = pkg[key]["tests"]

    if any(t.get(label) for t in tests for label in ("FAIL", "ERROR", "TIMEOUT")):
        result = "Fail"
    elif len(tests) == 3 and all(t.get("PASS") and not t.get("SKIP") and not t.get("XFAIL") for t in tests):
        result = "Pass"
    else:
        result = "Unfinished"

    for label, description in (("SKIP", "skipped"), ("XFAIL", "expected failures")):
        counts = [t.get(label, 0) for t in tests]
        if any(counts):
            amount = str(counts[0]) if len(set(counts)) == 1 else f"{min(counts)}–{max(counts)}"
            notes = f"{amount} {description} per VM. " + notes
    return result, date, notes.strip()


def render_soogle(proposals):
    """Show the package reviews and the later results without changing the original runs."""
    results = TRACKER.parents[1] / "results"
    repairs = "soogle-repairs-2026-12-26.tsv"
    outstanding = "soogle-open-2026-12-26.tsv"
    data = (results / repairs).read_text(encoding="utf-8")
    write(S / repairs, data)
    write(S / outstanding, (results / outstanding).read_text(encoding="utf-8"))
    latest = {}
    for row in csv.DictReader(io.StringIO(data), delimiter="\t"):
        key = row["Project"]
        if key in latest or key not in pkg or int(row["Row"]) != int(pkg[key]["row"]):
            raise ValueError(f"Duplicate or mismatched Soogle row for {key}")
        latest[key] = row

    patches = {}
    related = defaultdict(list)
    for slug, entry in proposals.items():
        if key := mapped[slug].get("soogleProject"):
            if key not in latest or not entry["number"]:
                raise ValueError(f"Missing Soogle result or proposal number for {slug}")
            related[key].append(entry["number"])
        if entry["report"]["section"] == "Package":
            key = entry["repo"]
            if key in patches:
                raise ValueError(f"Duplicate package proposal for {key}")
            patches[key] = slug
    rows, fields = [], []
    states = set()
    counts = Counter()
    dependencies = sorted(patches.keys() - pkg.keys())
    for k in [*pkg, *dependencies]:
        if k in pkg:
            result, date, detail = soogle_result(k, latest.get(k))
            counts[result] += 1
            display = f"<strong>{result}</strong><small>{date}</small>"
            notes = E(detail)
        else:
            result, display, notes = "", "—", "Dependency only. We checked the source."
        for number in related[k]:
            notes += '<small class="report-meta">Related · ' + anchor(proposal_link(number), proposal_label(number)) + "</small>"
        state = "No package patch"
        proposal = state
        if k in patches:
            slug = patches[k]
            state = submission_status(mapped[slug])
            states.add(state)
            proposal = anchor("bugs/" + slug + ".html", state) + "<small>" + E(proposals[slug]["problem"]) + "</small>"
        rows.append([
            pkg[k]["row"] if k in pkg else "—",
            anchor("https://github.com/" + repo(k), repo(k)),
            display, proposal, notes,
        ])
        fields.append(attrs(k, submission=state, result=result))
    body = title(
        "Soogle repositories", "Pharo 15 · 26 December 2026",
        "Each project shows its latest result on three VMs. The two dependencies have no test run of their own.",
    )
    body += stats(
        (len(pkg), "Projects"), *((counts[result], result) for result in SOOGLE_RESULTS),
    )
    body += para(
        "Pass means every test passed on all three VMs. Fail means at least one test failed, raised an error or timed out. Unfinished covers incomplete runs, skips and expected failures.",
        "muted",
    )
    body += para(
        "The 12–13 December runs used Pharo 15 build 257. The 26 December runs used build 355. Results include local fixes.",
        "muted",
    )
    body += '<div class="actions">' + anchor("packages.html", "Original package results") + anchor(
        repairs, "26 December results (.tsv)"
    ) + anchor(outstanding, "Open test cases (.tsv)") + "</div>"
    body += filters(
        "Find a repository or change",
        result=("All results", SOOGLE_RESULTS),
        submission=("Package proposal", [s for s in SUBMISSION_STATES if s in states] + ["No package patch"]),
    )
    body += table(["Row", "Repository", "Result", "Package proposal", "Notes"], rows, True, fields)
    page("soogle.html", "Soogle repositories", body, dates="26 December 2026")


def render():
    review_dates = review_period(archive_sets)
    proposals = render_proposals()
    render_tracker(proposals)
    render_soogle(proposals)
    drafts = load("adaptations")
    if drafts.keys() != adaptations.keys():
        raise ValueError(f"Local draft descriptions disagree with archives: {drafts.keys() ^ adaptations.keys()}")
    proposal_links = (
        anchor("vm.html", "VM proposals", True)
        + anchor("image.html", "Pharo image proposals", True)
        + anchor("soogle.html", "Soogle repositories", True)
    )
    R = list(catalog.values())
    idx = []
    priority = [
        "Paired tests",
        "Combined build",
        "Observed",
        "Retested",
        "Patched only",
        "Mixed evidence",
        "Tested draft",
        "Source loaded",
        "Source check",
        "Numerical draft",
        "Build only",
        "Reviewed",
        "Incomplete",
        "Prepared run",
        "Historical",
        "Retired",
        "Timing sensitive",
    ]

    kinds = ["Git patch", "Local draft only", "No patch"]

    def report_kind(r):
        if r["slug"] in proposals:
            return "Git patch"
        return "Local draft only" if any(map(recipe, r["keys"])) else "No patch"

    def report_order(r):
        return kinds.index(report_kind(r)), priority.index(r["tag"]), r["title"].casefold()

    for r in sorted(R, key=report_order):
        slug = r["slug"]
        entry = proposals.get(slug)
        number = entry and entry["number"]
        area = anchor(proposal_link(number), proposal_label(number)) if number else E(r["section"])
        data = attrs(
            " ".join([*r["tests"], r["note"], slug, projlist(r["keys"])]),
            area=r["section"],
            status=r["tag"],
            kind=report_kind(r),
            submission=submission_status(mapped[slug]) if entry else "",
        )
        idx.append(
            f'<article {data}><div class="report-heading">'
            + '<div class="report-meta">' + area + tag(r["tag"]) + submission_badge(slug) + "</div>"
            + "<h3>" + anchor("bugs/" + slug + ".html", r["title"]) + "</h3>"
            + "<small>" + E(casesummary(r)) + "</small>"
            + upstream_notice(r, brief=True)
            + "</div>"
            + report_summary(r, entry, drafts)
            + "</article>"
        )
    patchcount = sum(map(len, sources.values()))
    repoct = sum(bool(sources[k]) for k in projects)
    index = title(
        "Pharo 15 test reports",
        review_dates + " · Independent review",
        f"{patchcount} Git patches · {len(drafts)} local image drafts · {len(pkg)} packages checked",
    )
    index += '<div class="actions">' + proposal_links + "</div>"
    submitted = []
    for slug, change in mapped.items():
        number = proposals[slug]["number"]
        label = proposal_label(number) if number else catalog[slug]["title"]
        for reference, target in submission_links(change):
            submitted.append(anchor(target, f"{label} · {reference}"))
    if submitted:
        index += '<div class="flex"><strong>Our PRs and issues</strong>' + "".join(submitted) + "</div>"
    index += (
        '<details class="guide"><summary>How to read the reports</summary>'
        + para(
            "Select a title for the test results and source revision. Each excerpt comes from the proposed change. A minus sign marks a deletion and a plus sign marks an addition. Expand the diff to see every file. Local image drafts can change fixtures or simulate services. Some reports include both a patch and a local draft."
        )
        + para(
            "Paired tests show at least one failure or error before a change and a pass afterward. The original VM comparison used nine changes together. Six VM proposals also have individual regression tests. Filter by submission status to see our proposals. Other contributors’ PRs do not count as our submissions."
        )
        + anchor("projects.html", "Browse project archives") + " · "
        + anchor("methods.html", "Read the test results") + " · "
        + anchor("packages.html", "See all package runs")
        + "</details>"
        + filters(
            "Search reports, fixes or selectors",
            area=("All areas", ["Image", "VM", "Package"]),
            kind=("All changes", kinds),
            submission=("Submission status", SUBMISSION_STATES),
            status=("All evidence", sorted({d["tag"] for d in R})),
        )
        + '<section class="reports" aria-label="Report index">' + "".join(idx) + "</section>"
    )
    page("index.html", "Pharo 15 test reports", index, dates=review_dates)
    proj = title(
        "Project archives",
        "Downloads · SHA-256",
        "Each repository has its own archive with a README and a checksum list. Start with the review status and limitations in each proposal.",
    )
    proj += stats(
        (repoct, "Repositories with diffs"),
        (patchcount, "Git diffs"),
        (sum(recipe(k) for k in projects), "Local image drafts"),
        (sum(tier(k) == "Evidence only" for k in projects), "Evidence-only archives"),
    )
    proj += (
        '<div class="actions">'
        + proposal_links
        + anchor("archives/manifest.tsv", "Download archive manifest (.tsv)")
        + anchor("archives/SHA256SUMS", "Archive checksums (SHA-256)")
        + anchor("methods.html", "How to read the evidence")
        + "</div>"
    )
    proj += para(
        "Apply each proposal separately to its recorded commit. Eleven proposals include a test-only patch for the control. The complete patch includes the same tests. Use the Smalltalk drafts in disposable images. The archives contain AI-assisted drafts for human review.",
        "muted",
    )
    for edition, group in archive_sets.items():
        if not edition:
            continue
        folder = f"archives/{edition}/"
        proj += "<h2>Additional archives · " + E(edition) + "</h2>"
        proj += anchor(folder + "manifest.tsv", "Archive manifest") + " · " + anchor(
            folder + "SHA256SUMS", "Archive checksums (SHA-256)"
        )
        rows = []
        for key, changes in group.items():
            first = next(iter(changes.values()))
            reports = "".join(
                "<small>" + anchor("bugs/" + slug + ".html", catalog[slug]["title"])
                + " " + submission_badge(slug) + "</small>"
                for slug in links[key] if mapped.get(slug, {}).get("edition") == edition
            )
            rows.append([
                anchor(url(key, first["revision"]), repo(key)) + reports,
                code(first["revision"][:12]),
                anchor(first["archive"]["path"], "Download " + repo(key) + " (.tar.gz)"),
            ])
        proj += table(["Repository", "Source revision", "Download"], rows, True)
    proj += "<h2>Original archives · 13–14 December</h2>"
    idx = []
    fields = []
    for k in sorted(
        projects,
        key=lambda k: (
            ["pharo", "pharo-vm"].index(k)
            if k in ["pharo", "pharo-vm"]
            else 2
            if sources[k]
            else 3
            if recipe(k)
            else 4,
            repo(k).lower(),
        ),
    ):
        name = repo(k)
        labels = [striptail(n) for n in archive_sets[""][k]]
        reports = "".join(
            "<small>"
            + anchor("bugs/" + slug + ".html", catalog[slug]["title"])
            + " " + submission_badge(slug)
            + "</small>"
            + upstream_notice(catalog[slug], brief=True)
            for slug in links[k] if "edition" not in mapped.get(slug, {})
        )
        idx.append(
            [
                anchor(url(k), name) + reports,
                code(linkref(k)[:12]),
                download(k) + "<small>" + str(archives[k]["bytes"]) + " bytes</small>",
            ]
        )
        fields.append(attrs(" ".join(labels) + " " + k, kind=tier(k)))
    proj += filters(
        "Find a repository or change",
        kind=("All archive types", ["Git patches", "Image draft", "Evidence only"]),
    ) + table(
        ["Project and reports", "Source revision", "Download"], idx, True, fields
    )
    page("projects.html", "Project archives", proj, dates=review_dates)
    packpage = title(
        "Add-on package results",
        "12–13 December 2026 · macOS",
        "The same package manifest was run with stock ARM64 Cog and the ARM64 and x86-64 builds of iospharo. Six follow-up runs replace earlier results.",
    )
    packpage += anchor("soogle.html", "Soogle repositories and 26 December results", True)
    packpage += stats(
        (sum(p["done"] for p in pkg.values()), "Completed on all three"),
        (
            sum(p["done"] and not p["signal"] for p in pkg.values()),
            "No unexpected failures¹",
        ),
        (
            sum(p["done"] and p["signal"] for p in pkg.values()),
            "With failures or errors¹",
        ),
        (sum(not p["done"] for p in pkg.values()), "Incomplete"),
    )
    packpage += para(
        "¹ Completed rows only. Timeouts count as failures here. Preparation may include dependency locks, local method changes, graphics libraries, longer time limits and test doubles. A prepared pass alone cannot establish upstream behavior.",
        "muted",
    )
    idx = []
    fields = []
    flat = []
    for k, p in pkg.items():
        v = (
            "Incomplete"
            if not p["done"]
            else "With observations"
            if p["signal"]
            else "No unexpected failures"
        )
        package_reports = [s for s in links[k] if catalog[s]["section"] == "Package"]
        label = (
            anchor("bugs/" + package_reports[0] + ".html", repo(k))
            if package_reports
            else anchor(url(k), repo(k))
        )
        idx.append(
            [
                str(p["row"])
                + " · "
                + label
                + "<small>"
                + E(rowstatus(k))
                + "</small><small>"
                + download(k)
                + "</small>"
            ]
            + [E(tot(t)) if t else "—" for t in p["tests"]]
        )
        fields.append(attrs(k + " " + v, outcome=v))
        flat.append(
            [
                p["row"],
                repo(k),
                rowstatus(k),
                heads[k]["branch"],
                heads[k].get("commit") or "Unresolved",
            ]
            + [fmt(t) for t in p["tests"]]
        )
    write(
        S / "package-results.tsv",
        tsv(
            [
                "Row",
                "Repository",
                "Status",
                "Manifest branch",
                "Source check on 13 December",
            ]
            + headers[1:],
            flat,
        ),
    )
    packpage += (
        anchor("package-results.tsv", "Download package test results (.tsv)")
        + filters(
            "Search all packages",
            outcome=(
                "All outcomes",
                ["No unexpected failures", "With observations", "Incomplete"],
            ),
        )
        + table(["Package"] + headers[1:], idx, True, fields)
    )
    page("packages.html", "Add-on packages", packpage)
    for r in R:
        slug = r["slug"]
        keys = r["keys"]
        entry = proposals.get(slug)
        number = entry and entry["number"]
        content = (
            '<div class="crumb">'
            + anchor("../index.html", "All reports")
            + " / "
            + (
                anchor("../" + proposal_link(number), proposal_label(number))
                if number
                else E(r["section"])
            )
            + "</div>"
        )
        content += (
            para(
                "Add-on package" if r["section"] == "Package" else projlist(keys),
                "over",
            )
            + "<h1>"
            + E(r["title"])
            + "</h1>"
            + tag(r["tag"])
            + " " + submission_badge(slug)
            + report_summary(r, entry, drafts, on_report=True)
            + upstream_notice(r)
        )
        if entry or any(map(recipe, keys)):
            content += para(r["note"], "muted")
        if r["section"] == "Package" and all(k in pkg for k in keys):
            for k in keys:
                p = pkg[k]
                content += (
                    "<h2>" + E(repo(k) if len(keys) > 1 else "Test results") + "</h2>"
                )
                days = (
                    "13 December · follow-up run"
                    if k in selected
                    else "12–13 December · original package run"
                )
                content += para(
                    f"Row {p['row']} · {days} · {rowstatus(k)}", "muted"
                ) + table(["Runtime", "Result"], matrix(k))
                if not p["done"]:
                    content += para(
                        "The run did not complete on all three runtimes. Load and preparation failures can reflect unavailable dependencies, setup or the test harness. No upstream diagnosis is assigned.",
                        "hint",
                    )
                if not heads[k].get("commit"):
                    content += para(
                        "The manifest branch could not be resolved during this review. Repository availability and permissions were not established."
                    )
                if issues[k]:
                    content += "<h3>Cases with recorded problems</h3>" + table(
                        headers, issue_rows(k)
                    )
                if p["deps"]:
                    content += para(
                        "Local dependency overrides were listed for "
                        + ", ".join(p["deps"])
                        + "."
                    )
                if k in guards:
                    g = guards[k]
                    if g:
                        c = Counter(x.split(" ")[0] for x in g)
                        content += para(
                            f"Local preparation log · {c['FIXED']} replacements · {c['ADDED']} additions · {c['SKIP']} guards skipped. Installation counts do not measure correctness."
                        )
                        content += (
                            "<details><summary>Guarded method changes</summary>"
                            + table(
                                ["Log action", "Method"], [x.split(" ", 1) for x in g]
                            )
                            + "</details>"
                        )
                    else:
                        content += para(
                            "A local adaptation exists, but this run did not establish that it was installed. It is withheld."
                        )
                if recipe(k):
                    content += para(
                        "The archive includes review/guarded.st, a syntax-checked image adaptation. Inspect any fixture, external service or timing substitutions before using it. This is a file-in for a disposable image."
                    )
                if k in ["shnarazk-aoc-in-pharo", "terryc321-pharo-advent-of-code"]:
                    content += para(
                        "Puzzle data and local answer fixtures are omitted."
                    )
                if heads[k].get("commit") != ref(k).get("commit"):
                    content += para(
                        "The manifest branch was "
                        + heads[k]["branch"]
                        + " at "
                        + str(heads[k].get("commit"))
                        + ". The separate source check below used a different branch."
                    )
            content += para(
                "These results use prepared Pharo 15 images. Local setup can mask a failure or introduce one. Checked source references may be newer than the code loaded in December’s suite.",
                "muted",
            )
        if entry:
            d = mapped[slug]
            content += (
                '<section class="panel"><h2>Patch review</h2>'
                + (tag(d["grade"]) if r["tag"] != d["grade"] else "")
            )
            if d["note"] != r["note"]:
                content += para(d["note"])
            if d["paired"]:
                content += (
                    "<h3>Regression tests · 14 December 2026</h3>"
                    + para("Each check ran three times on macOS ARM64 with the tests alone and three times with this proposal. The archive includes regression-tests.patch for the control and change.patch for the complete change.")
                    + table(["Test", "Before", "After"], d["paired"])
                )
                if d["paired_classes"]:
                    content += "<h3>Full classes · one run each</h3>" + table(
                        ["Class", "Before", "After"], d["paired_classes"]
                    )
                content += "<h3>Earlier checks · 13 December 2026</h3>"
            content += para(d["scope"])
            for h, v in [
                ("Focused comparison", d["tests"]),
                ("Regression classes", d["regress"]),
            ]:
                if v:
                    content += (
                        "<h3>" + h + "</h3>" + table(["Check", "Before", "After"], v)
                    )
            content += "<details><summary>Files at the checked revision</summary><ul>"
            for path in d["files"]:
                pathlink = (
                    url(d["repo"], d["revision"]).replace("/tree/", "/blob/") + "/" + quote(path)
                )
                content += (
                    "<li>"
                    + (
                        anchor(pathlink, path)
                        if path not in d["added"]
                        else E(path) + " (new)"
                    )
                    + "</li>"
                )
            content += "</ul></details></section>"
        if r["section"] == "Image":
            if r["tests"]:
                content += (
                    "<h2>Full-suite observations</h2>"
                    + para(
                        "Columns show separate sweeps. Parameters are grouped by class and selector. Multiple entries reflect parameter combinations. The combined build uses the prepared image with nine VM changes. A dash means no matching result.",
                        "muted",
                    )
                    + table(column, case_rows(r))
                )
                desktop = [
                    [c] + [fmt(v.get(c, {})) for v in interactive]
                    for c in sorted(r["tests"])
                    if any(v.get(c) for v in interactive)
                ]
                if desktop:
                    content += "<h3>Separate interactive runs</h3>" + table(
                        ["Test", "iospharo ARM64", "iospharo x86-64"], desktop
                    )
            if r["group"] in methods:
                m = methods[r["group"]]
                content += (
                    "<details><summary>Image guards and current sources</summary>"
                    + para(
                        "Only methods captured when applying local guards are listed. Source matching compares existing method text with whitespace normalized at line endings. For an addition it checks for a target class and the absence of that selector."
                    )
                    + table(
                        ["Class and selector", "Operation", "Source search"],
                        [
                            [
                                x["cls"] + ">>" + x["selector"],
                                x["kind"],
                                x["source_status"],
                            ]
                            for x in m
                        ],
                    )
                    + "</details>"
                )
        if slug == "image-udp-broadcast":
            content += para(
                "No cross-platform change is offered. An unavailable broadcast route is an environmental limitation."
            )
        if r["section"] == "VM" and "bootstrap" in r["fix"]:
            content += anchor(
                url("pharo-vm").replace("/tree/", "/blob/")
                + "/cmake/vmmaker.cmake#L91",
                "Inspect the bootstrap configuration",
            )
        if r["section"] == "VM" and "typed-stores" in r["fix"]:
            content += anchor("image-writebarriertest.html", "Companion image tests")
        if slug == "image-writebarriertest":
            content += anchor(
                "cog-typed-store-primitives-respect-the-write-barrier.html",
                "Companion VM report",
            )
        content += "<h2>Source and downloads</h2>"
        for k in keys:
            change = mapped.get(slug, {})
            if change.get("repo") != k:
                change = {}
            revision = change.get("revision", linkref(k))
            archive = change.get("archive", archives[k])
            codeid = ref(k)["branch"] + " · " + revision
            content += (
                "<h3>"
                + anchor(url(k, revision if change else None), repo(k))
                + "</h3>"
                + para(codeid, "muted")
                + '<div class="actions">'
                + (anchor("../" + archive["path"], "Download archive · " + change["edition"], True)
                   if "edition" in change else download(k, on_report=True, button=True))
                + "</div>"
                + para("SHA-256  " + archive["sha"], "sum")
            )
        content += (
            "<p>"
            + anchor("../methods.html", "Test environment and limitations")
            + " · "
            + anchor("../projects.html", "All project archives")
            + "</p>"
        )
        dates = "13–14 December 2026" if entry and entry["has_tests"] else "13 December 2026"
        if entry and "edition" in mapped[slug]:
            dates = date.fromisoformat(mapped[slug]["edition"]).strftime("%d %B %Y")
        elif entry and "followupNote" in mapped[slug]:
            dates = "13–26 December 2026"
        page("bugs/" + slug + ".html", r["title"], content, dates=dates)
    runlabels = [
        "Stock Cog · original image",
        "Stock Cog · prepared image",
        "Combined VM · prepared image",
        "iospharo ARM64 · prepared image",
        "iospharo x86-64 · prepared image",
    ]
    bins = ["PASS", "FAIL", "ERROR", "TIMEOUT", "SKIP", "XFAIL"]
    labels = ["Configuration", "Cases"] + [v.title() for v in bins]
    summary = []
    for label, valueset in zip(runlabels, runs["totals"]):
        c = Counter(valueset)
        summary.append([label, sum(c.values())] + [c[k] for k in bins])
    write(S / "suite-results.tsv", tsv(labels, summary))
    involved = set().union(*(r["tests"] for r in R))
    interesting = sorted(
        involved.union(*[{n for n, c in run.items() if hasrun(c)} for run in img])
    )
    write(
        S / "selector-results.tsv",
        tsv(column, [[t] + [fmt(run.get(t, {})) for run in img] for t in interesting]),
    )
    t = title(
        "Test environment and limits",
        review_dates + " · Review notes",
        "The downloadable patches are separate proposals. The full sweeps test combinations. Use a report’s focused comparison to decide which change to reproduce.",
    )
    t += "<h2>TaskIt timeouts · 30 December</h2>" + para(
        "The mutex test compares the first version of PR #20798 with the correction after review. "
        "We used the same test on Cog and iospharo for both versions. The patch contains the complete PR."
    ) + anchor("bugs/image-taskit-timeout.html", "Image 49 · TaskIt timeout results")
    t += "<h2>Separate checks · 26 December</h2>" + para(
        "The later checks used Pharo 15 build 355 on macOS. The Heap tests ran on three VMs. The Teapot HTTPS comparison used a separate OpenSSL plugin in a copy of Cog. The tables below retain the original results."
    ) + anchor("soogle.html", "Soogle repositories and follow-up results")
    t += "<h2>Full image runs</h2>" + table(labels, summary)
    t += (
        anchor("suite-results.tsv", "Full suite totals (.tsv)")
        + " · "
        + anchor("selector-results.tsv", "Selected class and selector counts (.tsv)")
        + " · "
        + anchor("package-results.tsv", "Package test results (.tsv)")
    )
    t += para(
        "Build 257 of Pharo 15 (0428306) ran on an Apple M4 under macOS. The first two sweeps used stock ARM64 Cog v12.0.8-beta (58b42c943). The comparator adds a fake Morphic display for headless operation. The prepared copy adds guarded image changes, including changes to tests. A guard can skip a replacement. An expected failure or skip is never counted as a pass."
    )
    t += para(
        "The baseline recorded two failures, one error and a timeout. DocCommentsReleaseTest expected 120 and observed 131. StTarjanAlgorithmTest encountered a dependency warning. The UDP test reported no route to host. The low-space test reached its time limit. The prepared image on the same VM exposed four write-barrier failures and one failure in CodeSimulationTest."
    )
    t += para(
        "The combined run had an interrupted Iceberg batch. A headless display update could not find a temporary test repository. All 50 classes in that batch were rerun on a fresh copy. Its 327 cases replace the 86 partial detail rows. The final class, selector and parameter list matches the prepared control including repetitions. This run does not establish that the interruption is fixed.",
        "hint",
    )
    t += para(
        "The full runs use the SUnit managed test environment and a time-limit multiplier of 12. Each batch starts from a copy of the image. The iospharo runs are the earlier Mac verification sweeps, before the last AppKit menu change. The subsequent interactive runs each passed 136 cases. x86-64 ran under Rosetta. This review does not establish native Intel or Windows results for the upstream patches."
    )
    t += "<h2>How the comparisons were made</h2>"
    t += para(
        "The 165 previous report URLs are retained. All 220 base entries and 18 additional findings in the November inventory were matched to report pages. A selector can produce several cases or be inherited by subclasses. Absence of a result can mean a missing class, renamed test or different parameters."
    )
    t += para(
        "Image drafts use a source comparison against the commits below or the linked project revision. Build 257 is a separate runtime snapshot. For focused comparisons, changed Tonel definitions were loaded into copies of that runtime and the installed method text was checked. A paired result requires a failing or erroring control and at least one corresponding pass. New tests can encode a proposed contract that still needs maintainer agreement."
    )
    t += para(
        "A tested draft has post-change checks. A source load checks definitions. A source check verifies applicability of a diff. Mixed evidence marks incomplete or inconsistent controls. These categories do not assert that a change was merged, that every test ran or that a problem occurs on the upstream development image."
    )
    t += table(
        ["Repository", "Branch", "Checked revision"],
        [
            [anchor(url(k), repo(k)), E(ref(k)["branch"]), code(linkref(k))]
            for k in ["pharo", "pharo-vm"]
        ],
        True,
    )
    t += "<h2>Individual regression tests · 14 December</h2>" + para(
        "Eight VM checks and six image tests ran three times per variant on macOS ARM64. The control included the new tests alone. Each comparison used one proposal at a time. The four native C checks compiled the affected source with a small harness. The four VM integration scripts ran in Pharo 15 build 257. The SUnit tests ran in separate headless copies of that image on stock ARM64 Cog with the changed Tonel definitions loaded. The six SUnit classes also ran once per variant."
    ) + para(
        "The numbered pages link to test-only diffs. The full Git patch already includes those tests. Proposal text lists the commands or SUnit selectors and the limitations of each check. This follow-up did not repeat the suite or package sweeps or exercise Windows or x86-64."
    )
    t += "<h2>VM build comparison</h2>" + para(
        "Two ARM64 CMake builds used the same pharo-12 revision. The second included the following changes together. Each build supplied the VM core, SocketPlugin and NewFilePlugin in a copy of the stock app. Third-party libraries came from that app. A passing probe narrows the behavior observed in this combination. It does not assign causality to one diff."
    )
    t += (
        "<ul>"
        + "".join(
            "<li>" + anchor("bugs/" + r["slug"] + ".html", r["title"]) + "</li>"
            for n in vmorder
            for r in R
            if r["fix"] == n
        )
        + "</ul>"
    )
    t += para(
        "The VMMaker simulator used its generated Pharo 14 image. The test definitions were loaded on the control side too. JIT comparisons used Unicorn 2.1.4 with the aarch64 matrix only. An initial multi-ISA attempt failed to locate the library. Those harness errors were excluded from the comparisons. The simulator does not establish behavior on a native x86-64 processor."
    )
    t += "<h2>Third-party packages</h2>" + para(
        "The package run of 12–13 December included 200 manifest entries. Six targeted follow-ups on 13 December supersede the earlier results for MuTalk, MyPrecious, Iconography, GemStone Bridge, Alexandrie and CIG. These six total 2,429 passes and 80 skips per runtime. The remaining rows were not retested after those changes."
    )
    t += para(
        "The earlier package sweep used a prepared image and can include substitutions for remote services, fixture changes and non-default time limits. A failure shared by multiple runtimes can have a common environmental cause. Four TSF manifest references could not be resolved. This does not establish whether the repositories were removed."
    )
    t += para(
        "Eighteen of nineteen previously saved package diffs applied to the checked sources. The old Pillar dependency edit was withdrawn. Some diffs address older platform branches. The source references are dated comparisons and do not identify every dependency loaded during the run. The revised Tonel class and extension files parsed successfully. Package descriptors and repository metadata need a loader check. A successful Git check or parsed file cannot guarantee a successful project load."
    )
    t += "<h2>Reproduction materials</h2>"
    rooturl = "https://github.com/avwohl/iospharo/blob/ed6e76031f3298cda6553c6a0f46d6bef3ddcb51/"
    t += (
        "<ul>"
        + "".join(
            "<li>"
            + anchor(
                (
                    "https://github.com/avwohl/pharo-headless-test/blob/50e1c22cabf314c5dc3c0adb700e8ebcedbf2dc5/"
                    + x.split("/")[-1]
                )
                if "pharo-headless-test/" in x
                else rooturl + x,
                y,
            )
            + "</li>"
            for x, y in [
                ("scripts/pharo-headless-test/run_sunit.st", "SUnit runner"),
                (
                    "scripts/pharo-headless-test/setup_fake_gui.st",
                    "Headless display setup",
                ),
                ("scripts/pharo-image-fixes.st", "Combined image changes"),
                ("scripts/upstream-pr/load-pr.st", "Tonel change loader"),
                ("scripts/pkg-jit-test/packages-200.tsv", "Package manifest"),
                ("docs/test-runs.md", "Mac and Windows verification notes"),
            ]
        )
        + "</ul>"
    )
    t += para(
        "Archives are plain tar.gz files. Verify the external SHA-256, then inspect the internal checksum list, README, PROPOSAL.md and change.patch where supplied. The site distributes suggested changes for review. No approval from any project is implied."
    )
    page("methods.html", "Methods and limits", t, dates=review_dates)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--check", action="store_true", help="Report stale files without writing them."
    )
    args = parser.parse_args()
    load_material()
    render()
    for path, data in generated.items():
        if path.suffix == ".html":
            checker = Links(path)
            checker.feed(data.decode("utf-8"))
            checker.close()
    extra = set((S / "bugs").glob("*.html")) - set(generated)
    if extra:
        raise SystemExit(f"Unreviewed pages in bugs/ {sorted(extra)[:3]}")
    extra = set((S / "proposals").glob("*")) - set(generated)
    if extra:
        raise SystemExit(f"Unreviewed proposal files {sorted(extra)[:3]}")
    stale = [
        path
        for path, body in generated.items()
        if not path.is_file() or path.read_bytes() != body
    ]
    if args.check and stale:
        raise SystemExit(f"{len(stale)} stale files including {stale[0].name}")
    for path in stale:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(generated[path])
    archive_count = sum(map(len, archive_sets.values()))
    print(
        f"{len(catalog)} reports, {archive_count} archives, {sum(map(len, sources.values()))} patches, {len(stale)} files updated"
    )


if __name__ == "__main__":
    main()
