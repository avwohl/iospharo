# Mac checks for iospharo on January 2, 2027

I tested the local changes to `6f410f30` on an Apple M4 with macOS 27.3.1.
I used the same Pharo 15 build 418 (`ec166ad12f`) as in the January 1 run.
I compared the two runs by class, method and parameters.
The Intel build ran under Rosetta. I ran one VM at a time.

## VM changes

Pharo 15 searches the Mac `Plugins` directory for two libraries.
CMake creates relative links to `libTestLibrary.dylib` and
`libtty.dylib` in that directory. The original files stay beside the VM.
The previous run had 165 errors and two timeouts in the affected classes.

The interpreter and the ARM64 JIT now take copied values off the stack
before they take the block receiver. The interpreter stores `nil` if
the bytecode specifies no outer context. Primitive 60 now reports the
reason for a failed read. Primitive 38 still reads the two words of a
float. The [VM tests](../scripts/test_jit_semantics.st) check the order
of two copied values, the outer context and the result of each read.

## Image tests

On the original image, the three block tests and the primitive test
failed on the local VMs. They passed on stock Cog. Six Iceberg tests
and two Spec tests failed on all four VMs in headless sessions.
I used the [local fixes](image_issues.md#pharo-15-build-418-2027-01-02)
to answer specific prompts and run the UI tests on the Morphic process.

I checked the [Iceberg draft](upstream/2027-01-02/iceberg-test-prompts.patch)
against `pharo-vcs/iceberg` at `93428f4e` and the
[Spec draft](upstream/2027-01-02/spec-test-process.patch) against
`pharo-spec/Spec` at `7ef18874`. On a clean image with stock Cog
`58b42c943`, eight tests failed and six controls passed. When I
installed the methods from the drafts, all 14 passed. I then changed
the expected package state and forced a UI assertion to fail. The six
Iceberg cases and that UI case failed. The other seven cases passed.

The [Calypso draft](upstream/2027-01-02/calypso-implementors.patch)
applies to `pharo-project/pharo` at `43e3f921`. The test and browser
source match build 418. The original method test skipped. The two tests
for class names passed. After the change, all three passed on ARM64
and stock Cog.

I also changed the expected status to an incorrect symbol. On stock
Cog, the method test failed and both class tests still passed.

## VM results

All seven native programs and 17 PEM tests passed in each of the
four builds. They ran on ARM64 in Release, Debug and interpreter mode
and on x86-64 in Release mode. All four builds passed the 15 focused
image cases and the 12 tests in `JITSemanticsTest`.

Stock Cog passed all three new tests. It failed one of the nine
previous tests, `testLazyOuterContextReadsLiveValues`, on both the
original file and the revised file. A separate probe read 14 from
the second temporary variable on both VMs while the method was active.
After the return, iospharo kept 14 and Cog returned `nil`.
The [iospharo context design](lazy-contexts.md) specifies this behavior
for iospharo. The test still checks that value.

The ARM64 Release runs overlap. The following counts describe each
run separately.

- The VM battery passed 512 cases. The image lacks `ColorFormTest`.
- Of 1,035 regression cases, 1,032 passed. Three integer tests require
  a 32-bit VM. The image lacks `FFICompilerPluginTest`.
- All 174 callback tests, 33 integration tests and seven BitBlt depth
  tests passed. Cog changed a value in an iospharo snapshot from 41
  to 42. The local VM then read 42.
- In the 26 add-on groups, 5,883 tests passed. One key mapping test
  applies to Windows and Unix. The [group lists](results/mac-missing-2027-01-02.tsv)
  refer to 231 absent classes 235 times. No class in `NumericInterpolator-Tests` was present.

I checked the regression runner with five temporary tests and an
absent class. It reported one pass, one failure, one error, one skip,
one expected failure and one missing class. The old runner counted
a skip as a pass and could count one error twice.

## Full SUnit run

The ARM64 Release VM ran the image with the headless display, the
local image fixes and `SUNIT_TIMEOUT_MULT=12`. Both runs covered the
same 43,719 cases in 2,568 classes. All 52 batches finished.

- January 1 had 43,427 passes, 12 failures, 165 errors, two timeouts
  and 113 skips.
- January 2 had 43,607 passes and 112 skips. There were no failures,
  errors, timeouts or expected failures.

I matched each result by class, selector and parameters. The
[case list](results/mac-sunit-2027-01-02.tsv) shows the last result
for each of the 292 cases that did not pass on January 1.
All 179 failures, errors and timeouts became passes. The Calypso
test also passed.

Of the 112 skips, 29 passed in an interactive session that passed
all 144 cases. Another 20 passed in a separate run with the
[Iceberg package fixes](../scripts/pkg-jit-test/fixes/pharo-vcs-iceberg.st).
That run covered 50 cases on ARM64 and stock Cog. I kept these results
separate from the full run.

The other 63 skips include 29 tests for Windows, 32-bit systems or
other platforms. The other 34 are fixtures. They include deliberate
failures, timeouts and tests that must run in a specific order.

## Soogle packages

The [December review](soogle-repairs-2026-12-28.md) covered 438 cases
that had failed, given errors or skipped. I verified its totals against
the saved test logs for ARM64, Intel and stock Cog. Each VM had 433
passes, two errors and three skips.

I repeated [45 of those cases](results/soogle-recheck-2027-01-02.tsv)
on each VM. These included all five cases that did not pass in the
December review. Of these 45 cases, 42 passed and three skipped.
The other 393 passes come from the December logs. The combined
result per VM is 435 passes and three skips.

- All 131 SeekerDebugger tests passed on each VM. They included
  41 of the 45 cases. I loaded the package from source on build 418.
  The runner now loads Famix and the `Class` extension from
  [ClassNameAnalyser](https://github.com/moosetechnology/ClassNameAnalyser/blob/ddb956c0683628fa1f6a250fc53cf7e303170533/src/CNBModels/Class.extension.st).
  The test compares `rootAccordingTo:` with a separate search
  of the superclass chain. Both found `MooseObject`.
- QuickWrap checks for a browser adapter that Pharo 15 removed.
  The Seeker extensions now load on `OCProgramNode` and
  `StInspectorPresenter`. ClassNameAnalyser could not load two methods
  because the image lacks `FamixJavaParameterizedType`.
  The Seeker example uses neither method.
- In the saved PharoAIActions image, the members-only episode and
  three response tests passed. A local server returned HTTP 403 for
  the expected video request. The test used the original episode
  method and Gemini response parser. It did not contact Gemini or
  use credentials. The runner also passed all 25 Python tests.
- The three UnifiedFFI tests still skipped. Two require a 32-bit VM.
  The third checks the Windows `TMP` directory.

I did not repeat the five paid OpenAI tests or the full set of 200
projects. See the [December project list](results/soogle-repairs-2026-12-26.tsv)
for other gaps in Ume, Jadeite, PharoLink, four TSF
repositories and the Windows package.
