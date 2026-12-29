# Test runs: one VM at a time

Each VM for a test starts through `scripts/vmrun.sh`.  The script has a lock,
so only one VM runs on the machine.  The script checks the free memory
before each start and stops a VM that uses too much memory.  No VM is left
when a run ends.  The header of the script has all options.

`<vm>` is `ours` (the tree `build/rel`), `nojit`, `x86`, `dbg`, `cog` (stock
Cog for Pharo 14), `cog13`, or `cogp` (stock Cog with the changes of
`docs/upstream/`).

    scripts/vmrun.sh status
    scripts/vmrun.sh stop
    scripts/vmrun.sh build build/rel

## One class or one test

    scripts/vmrun.sh test ours ZdcSocketStreamTest
    scripts/vmrun.sh test cog  FloatTest testNaNCompare
    scripts/vmrun.sh test --repeat 25 ours ZdcSocketStreamTest

Each test gives one line: `PASS`, `FAIL`, `ERROR`, `SKIP` or `TIMEOUT`, the
name and the time.  `--repeat N` runs the class N times, each time in a new
VM, and prints the count of each line.  `--interactive` gives the test an
interactive session.  `--image <path>` uses another image.

## An expression file

    scripts/vmrun.sh eval ours scripts/cogdiff/taskit_pool_stress.st

The file is one Smalltalk expression sequence.  The printed result is the
answer of its last statement.  The image is not saved.

## Exchange snapshots with Cog

Use the path to a Pharo image and the absolute path to the Cog executable.
The [test script](../scripts/test-snapshot.sh) works on temporary copies.

    scripts/test-snapshot.sh /path/to/Pharo.image /path/to/Pharo.app/Contents/MacOS/Pharo ours

To test another build, replace `ours` with `x86`, `nojit` or `dbg`.
The test saves the value 41 in iospharo. Cog loads the image, changes the
value to 42 and saves the image. Then iospharo checks the new value.

## The image for the test runs

The test image is a pristine Pharo image with the fake GUI and the image
fixes.  It has no runner inside.

    scripts/vmrun.sh prep ours <pristine.image> <out.image> \
        scripts/pharo-headless-test/setup_fake_gui.st scripts/pharo-image-fixes.st

Use `cog` in place of `ours` for the image of the stock VM.  The script
prints the number of `FIXED`, `ADDED` and `SKIP` lines of the image fixes.
A generator writes `scripts/pharo-image-fixes.st`: edit the files in
`scripts/image-fixes/`, then run `python3 scripts/gen-image-fixes.py`.

## The full suite

    scripts/vmrun.sh sweep ours <test.image> <outdir>
    scripts/vmrun.sh sweep cogp <test.image> <outdir>
    scripts/vmrun.sh interactive ours <test.image> <outdir>

A sweep runs all test classes of the image in batches of 50 classes, with
the runner `scripts/pharo-headless-test/run_sunit.st`
([sunit-runner.md](sunit-runner.md)).  The totals are at the end of
`<outdir>/sweep.log`.  `<outdir>/all_detail.txt` has one line for each test.
A sweep of our VM takes about 8 minutes on an M4 Mac.  `interactive` runs
the classes of `scripts/interactive-classes.txt` in an interactive session.

To run a part of the class list again (for a batch that stopped):

    scripts/vmrun.sh sweep --from 1301 --to 1400 ours <test.image> <outdir>

This form has no retry pass and no interactive pass, so a batch that stops
shows as stopped (`rc=139` for a segmentation fault).

## The 200 packages

    scripts/vmrun.sh pkgs <outdir> <first-row> [last-row]
    scripts/vmrun.sh pkgs --redo  <outdir> <row>
    scripts/vmrun.sh pkgs --reuse <outdir> <row>

A row is a line of `scripts/pkg-jit-test/packages-200.tsv`.  For each row:

1. Stock Cog loads the package from GitHub with Metacello and saves the
   image.
2. Stock Cog files in the fake GUI, the image fixes and the fixes file of
   the package.
3. Stock Cog writes the list of the test classes of the package.
4. Stock Cog runs the list.  Our VM runs the same list on a copy of the same
   image.

`<outdir>/summary.tsv` has one line for each package: the state, the totals
of each VM, and the number of tests that differ between the VMs.
`<outdir>/res/<label>.diff` has the tests that differ.  A package with a
final line does not run again.  `--redo` runs the package again with a new
load.  `--reuse` runs the package again from the image of the earlier load,
with no download.

A package that has a defect can have these files in `scripts/pkg-jit-test/`:

- `patches/<label>.patch`: a git diff of the repository of the package.  The
  load then comes from a local clone with the patch.
- `locks/<label>.txt`: dependencies that need the patch of another row.  Each
  line has the baseline name of the dependency and the label of that row.
  The load takes the dependency from a local clone with the patch.
- `fixes/<label>.st`: entries in the form of `scripts/image-fixes/`.
- `fixtures/<label>.txt`: the names of test classes that are fixtures of
  other tests.

The record of the package repairs is
[upstream/package-repairs.md](upstream/package-repairs.md).

## Pharo 15 build 257 verification, December 13, 2026

Both macOS Release builds ran the JIT with cryptography enabled on an
Apple M4. The ARM64 build ran natively and the x86-64 build ran under
Rosetta. Each VM prepared its own copy of image revision `0428306` with
the headless setup and [image fixes](image_issues.md). The full sweep used
`SUNIT_TIMEOUT_MULT=12`. The Intel check for shadowed variables alone
took 116 seconds.

Each architecture completed 42,259 cases across 2,442 classes with no
unexpected failures, errors or timeouts. ARM64 passed 42,146 and skipped
112. Intel passed 42,150 and skipped 108. The one expected failure on
each was the intentional `ClyTestedClassMockTest>>testExpectedFailure`.

On December 28, [fix 44](image_issues.md#pharo-15-build-360-2026-12-28)
made that test check the deliberate failure. On Pharo 15 build 360,
the same 62 cases in the Calypso SUnit query package ran before and
after the change. The result went from 61 passes and one expected
failure to 62 passes. The totals above describe the December 13 run.

The full sweeps preceded the final AppKit menu change. After that change
each build passed all seven native executables, 537 VM regression cases,
33 integration tests and 136 interactive tests. Three relaunch cycles
completed without caught AppKit exceptions on each build. The separate
BitBlt depth check passed. This image had no `ColorFormTest`.

The 26 bundled add-on groups overlap the full suite. Each build passed
5,860 cases and skipped 235, including 234 missing class references.

The initial third-party run completed 162 of 200 packages on both Mac
builds. Of those, 115 had no failures, errors or timeouts on either build.
Only six packages were reloaded and retested after the repairs. Each Mac
build and stock Cog had the same results on those six packages.

- CIG passed 318 and skipped 24 with GNU C++ 14 headers. A cold Intel
  import exceeded the default ten-second SUnit limit.
- Alexandrie passed 302 and skipped three. ARM64 used Cog's graphics
  libraries for the pixel comparisons.
- GemStone Bridge passed 1,329 and skipped 53.
- Iconography passed all 32 cases. MuTalk passed all 337 and MyPrecious
  passed all 111 with the revised test deadlines.

See the [package setup](../scripts/pkg-jit-test/README.md) for native
dependencies and the changes made to disposable test images.

The Windows x64 console build passed nine JIT, ten WarpBlt and 33
integration checks under x64 emulation in Windows 11 ARM with Parallels.
The full Windows suites, physical Intel hardware, signed installers and
store releases remain unverified.
