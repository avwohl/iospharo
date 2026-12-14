# Pharo maintenance reports

The [public review](https://www.awohl.com/pharo_bugs1/) is the contents of
`site/`. The [project index](https://www.awohl.com/pharo_bugs1/projects.html)
links to the per-repository archives. The [methods and results](https://www.awohl.com/pharo_bugs1/methods.html)
describe what was exercised and which conclusions the tests support.

## Numbered proposals

The [VM](https://www.awohl.com/pharo_bugs1/vm.html) and
[image](https://www.awohl.com/pharo_bugs1/image.html) lists use stable IDs from
[`review/numbering.json`](review/numbering.json). For example, [VM 2](https://www.awohl.com/pharo_bugs1/vm.html#vm-2)
identifies the SocketPlugin bind and listen proposal. Keep these numbers when
reordering reports. Give new proposals unused numbers. Use the repository
heading to distinguish Pharo itself from other projects in the image.

The VM list links to companion image drafts by their image numbers. Check
the scope of each link before using a patch. Some refer only to a test.
The renderer extracts individual patches unchanged from the project archives
and adapts the proposal text to refer to the individual download names.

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

## Rendering and verification

Run these commands from the repository root with Python 3.10 or later.
The first checks the committed files without changing them. The second
renders the HTML and summary TSV files from the frozen evidence.

```sh
python3 scripts/pharo-bugs-site/gen.py --check
python3 scripts/pharo-bugs-site/gen.py
```

The renderer uses the standard library. It reads the reviewed metadata in
`review/` and the dated artifacts in `site/archives/`. It validates
the archive manifest, outer and inner checksums, regular file paths, patch
membership and local links. It reads the focused and regression tables
directly from the archives. It does not run tests, generate new patches,
rebuild the tar files or publish anything.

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
