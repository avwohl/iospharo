# Pharo maintenance reports

The [public review](https://www.awohl.com/pharo_bugs1/) is the contents of
`site/`. The [project index](https://www.awohl.com/pharo_bugs1/projects.html)
links to the per-repository archives. The [methods and results](https://www.awohl.com/pharo_bugs1/methods.html)
describe what was exercised and which conclusions the tests support.

## Reviewing a fix

The [report index](https://www.awohl.com/pharo_bugs1/) and each report
show the problem, the proposed change and an excerpt above the full code.
Use **All changes** to select Git patches, local drafts only or observations
without a patch. A report with both kinds of change appears under Git
patches. The report title opens the results and source revision.

Each Git patch has an individual download. Of the 23 package patches,
two cover dependencies without a separate test run. We checked only
the source for Teapot from ba-st-dependencies and Famix-Fortran.
Keep [the report mappings](review/related.json) in sync with the archives.
The generator requires each patch to appear in exactly one report.

The [Soogle index](site/soogle.html) lists 200 projects and two dependencies.
The [26 December review](../../docs/soogle-repairs-2026-12-26.md) covers
80 of those projects. Its results include local fixes and retries.
Use the package proposal filter to find the patches for those repositories.

The result filter uses the latest check for each project. The date
appears below the result. The two dependencies have no test result.

- **Pass** means every test passed on all three VMs.
- **Fail** means at least one test failed, raised an error or timed out.
  A failure takes priority over a skip.
- **Unfinished** means the comparison lacks a complete run on all three
  VMs, or the tests include skips or expected failures.

The 50 local drafts are Smalltalk file-ins for a prepared image. Their
[descriptions](review/adaptations.json) identify an example in each
archive’s `review/guarded.st` by its first line without surrounding
whitespace and the number of lines to show. The full file-in may cover
several changes. A passing prepared run alone cannot establish that a
particular change fixed a failure.

## Numbered proposals

The [VM](https://www.awohl.com/pharo_bugs1/vm.html) and
[image](https://www.awohl.com/pharo_bugs1/image.html) lists use stable IDs from
[`review/numbering.json`](review/numbering.json). For example, [VM 2](https://www.awohl.com/pharo_bugs1/vm.html#vm-2)
identifies the SocketPlugin bind and listen proposal. Keep these numbers when
reordering reports. Give new proposals unused numbers. Use the repository
heading to distinguish Pharo itself from other projects in the image.

The [proposal status list](../../docs/upstream/STATUS.md) and the report
index use the same [proposal metadata](review/proposals.json). The
**Submission status** filter covers Git patches only. Local image drafts
and observations have no submission status.

| Status | What we recorded |
|---|---|
| PR submitted | Our `submittedPR` number, with any earlier issue and companion PR |
| Issue only | Our `submittedIssue` number without a PR |
| Unsubmitted | No PR or issue from us |

Edit the proposal metadata to update the list. Keep the issue number when
you add a PR. For a companion PR, set `companionPR` to the repository key
and PR number, as in VM 8. Use `submissionNote` for context or follow-up
work. Keep other contributors’ PRs in the separate `upstream` field in
the report metadata.

Use `localReview` for a decision that applies to the local work list.
It appears only in `docs/upstream/STATUS.md`. Keep the original ID and
submission history when you retire a draft. Regenerate the list with
`python3 gen.py`. Archive checksums stay the same for these updates.

For a later patch, put the archive, manifest and checksums in a dated
directory under `site/archives/`. Set `edition` to the directory name
and `commit` to the full source revision. Use `soogleProject` to link
an image or VM proposal to the project that exposed the problem.
Use `followupNote` for later results that the original patch does not cover.

Run `refresh_proposals.py` and then `gen.py` to update the archives, list
and pages. Run `gen.py --check` to check the result.

The VM list links to companion image drafts by their image numbers. Check
the scope of each link before using a patch. Some refer only to a test.
The renderer extracts individual patches unchanged from the project archives
and adapts the proposal text to refer to the individual download names.

Each **Proposal text** download and its matching `PROPOSAL.md` in the
archive start with the problem, the proposed fix and a diff excerpt.
The excerpt names the source file and includes both sides of a short
replacement when possible. A link immediately below opens the full patch.
The November [PR drafts](../../docs/upstream/prs/) use their own patches.

Each entry includes a discussion, an excerpt and the full diff. The notes in
[`review/discussion.json`](review/discussion.json) are keyed by the archive
change name. The excerpt starts at the first matching added or removed line,
ignoring indentation after the sign. The renderer takes the specified number
of lines directly from the patch and checks that they stay in one hunk.
When a patch changes, review both the excerpt and the interpretation of the
test results.

## Reproducing the 14 December regression tests

VM 2, 3, 6, 7, 8 and 9 and Image 29, 33, 36, 41 and 43 include a **Tests only**
link. Apply that diff to a clean checkout at the recorded commit. Apply the
full **Git patch** to another checkout of the same commit. The full patch
already contains the tests. The proposal text lists the commands or SUnit
selectors, the expected results and the limits of the comparison.

Each corresponding archive directory contains `regression-tests.patch`,
`change.patch` and `regression-results.tsv`. The renderer checks that the full
patch ends with the exact test patch. The six image test classes also have
one run per variant in `class-results.tsv`. The eight VM checks and six image
tests each ran three times per variant on macOS ARM64. The 13 December
combined VM comparison and package results remain separate.

## December 2026 snapshot

The comparison uses Pharo 15 build 257 (0428306) and a stock ARM64 Cog
build (58b42c943). The changes were checked against Pharo15 at
`11d2a2696d4b42de13641c92f0e85de564d76a1f` and pharo-12 at
`0b4d5a5d8e817d5998b6944ed59fead8061ca383`. These source references
are distinct from the runtime snapshots.

- [Suite totals](site/suite-results.tsv) include the original and prepared
  image on stock Cog and the prepared image with nine VM changes together.
  The combined run replaced a partial Iceberg batch with the complete
  50-class rerun. The 42,259 class, selector and parameter entries then
  matched the prepared control, including repetitions.
- [Selector results](site/selector-results.tsv) group parameter cases.
  Targeted tests and full sweeps can have different fixtures or time limits.
  Changing an assertion, enabling a test or extending its timeout requires
  separate review.
- [Package results](site/package-results.tsv) replace six rows of the earlier
  run with targeted retests. A prepared pass says nothing conclusive about
  the unmodified package. There are 163 complete three-runtime rows and
  37 incomplete rows.
- The [archive manifest](site/archives/manifest.tsv) records 205 repositories,
  79 proposals across 28 repositories, and 50 guarded Smalltalk adaptations.
  Test-only downloads are part of those proposals.
  An archive without either type of change is an observation record. Every
  diff was checked individually with both `git apply --check` and
  `git apply --cached --check` at the recorded revision. Those checks
  establish applicability, not runtime correctness.
- The [26 December archives](site/archives/2026-12-26/manifest.tsv)
  add Image 48 for Heap and VM 10 for the experimental macOS SSL option.
  Image 36 retains the original ProcessMonitor patch. Its update describes
  the separate [local change for FAST](../image-fixes/42-process-monitor-yield.st).
- The [30 December archive](site/archives/2026-12-30/manifest.tsv)
  adds [Image 49](site/bugs/image-taskit-timeout.html) for TaskIt timeouts.
  The patch includes the full PR. The mutex test compares the first PR
  revision with the correction from the review.

## Publish after a PR

1. Confirm the PR number and target repository on GitHub.
2. Update [the proposal record](review/proposals.json) as described under
   [Numbered proposals](#numbered-proposals). Keep the original evidence.
   Describe any differences between the submitted fix and the archived draft.
3. From the repository root, run these commands. Stop if a check fails.

   ```sh
   cd scripts/pharo-bugs-site
   python3 refresh_proposals.py
   python3 gen.py
   python3 gen.py --check
   python3 test_site.py
   ```

4. Preview the changes from the same directory. The local Git configuration
   stores the SSH port and destination for this checkout.

   ```sh
   port=$(git config --local --get pharoBugs.sshPort)
   destination=$(git config --local --get pharoBugs.destination)
   rsync -rcni -e "ssh -p ${port:?}" site/ "${destination:?}"
   ```

5. Check the destination and the file list. Preserve any independent edits
   on the server. Publish only the reviewed site files.

   ```sh
   rsync -rci -e "ssh -p ${port:?}" site/ "${destination:?}"
   ```

6. Open the [public index](https://www.awohl.com/pharo_bugs1/) and the
   updated report. Check the PR link and the proposal download.
   Repeat the preview to confirm that the server has the same files.

## Rendering and verification

Run these commands from the repository root with Python 3.10 or later.
The first checks the committed files without changing them. The second
checks that the index and report pages display each explanation and the
complete archived code. The third renders the site from the frozen evidence.

```sh
python3 scripts/pharo-bugs-site/gen.py --check
python3 scripts/pharo-bugs-site/test_site.py
python3 scripts/pharo-bugs-site/gen.py
```

The renderer uses the standard library. It reads the reviewed metadata in
`review/`, the dated artifacts in `site/archives/` and the Soogle
results in [docs/results](../../docs/results/). It validates
the archive manifest, outer and inner checksums, regular file paths, patch
membership and local links. It reads the focused and regression tables
directly from the archives. It does not run tests, generate new patches,
rebuild the tar files or publish anything.

When editing the problem, fix or excerpt in `review/discussion.json`, run
`python3 scripts/pharo-bugs-site/refresh_proposals.py` before rendering.
This separate command refreshes the introductions in the affected project
archives and updates their checksums and manifest. It preserves the patches,
the recorded results and the remaining text of each proposal. Render and
check the site again so all download sizes and hashes are current.

Keep the SHA-256 files with their archives. For a new review, prepare fresh
evidence and new versioned archives from the actual source checkouts. Use
independent controls when attributing a behavioral change. Update the
report metadata, date and methods together. Check the generated diff
before publishing. The [image change loader](../upstream-pr/load-pr.st),
[managed SUnit runner](../pharo-headless-test/run_sunit.st) and
[package setup](../pkg-jit-test/README.md) describe the harness.

The previous Pharo 14 generator is preserved as `gen_november.py`. It
requires the historical inputs and writes under `legacy/`. Existing
November download URLs in `site/files/` are historical material. Withdrawn
examples and obsolete patches have a short notice at their previous URL.
