# Soogle package repairs on December 26, 2026

The [December 28 report](soogle-repairs-2026-12-28.md) gives the new
results for the 438 open cases. This page records the earlier results.

The December 12 comparison covered 200 projects. Of these, 37 did not
finish and 43 finished with a failure, error or timeout on at least one
VM. This review covers those 80 projects. It uses the completed retries
from the earlier comparison.

**60 projects passed every test on all three VMs.** These
projects ran 26,573 SUnit cases per VM. The three runs repeat the same
cases. The count can include tests that two packages share.

| Result | Earlier test issues | Earlier incomplete runs | Total |
|---|---:|---:|---:|
| Passed | 37 | 23 | 60 |
| Platform skips | 0 | 1 | 1 |
| Node only | 0 | 1 | 1 |
| Failed | 3 | 3 | 6 |
| Open skip | 3 | 1 | 4 |
| Incomplete | 0 | 1 | 1 |
| Unavailable | 0 | 4 | 4 |
| Windows | 0 | 1 | 1 |
| Needs service | 0 | 1 | 1 |
| Needs second VM | 0 | 1 | 1 |
| Total | 43 | 37 | 80 |

The [project results](results/soogle-repairs-2026-12-26.tsv) give the
counts and the repair or remaining problem for each project.
The [open cases](results/soogle-open-2026-12-26.tsv) list every test
name with a failure, error or skip in the completed comparisons.
Each line gives the counts for that name on all three VMs.
Some names have multiple cases.
The [test runner instructions](../scripts/pkg-jit-test/README.md)
describe the setup for another run.

## All completed SUnit runs

Each VM ran 35,112 cases in 71 projects. These totals include the
projects that still have failures or skips. No case timed out in
these completed comparisons. The two JITs agreed on every case.
Only the Teapot HTTPS result differed from stock Cog.

| VM | Passed | Failed | Errors | Skipped |
|---|---:|---:|---:|---:|
| Stock Cog | 34,673 | 75 | 104 | 260 |
| ARM64 JIT | 34,674 | 75 | 103 | 260 |
| Intel JIT | 34,674 | 75 | 103 | 260 |

## Earlier failures, errors and timeouts

This comparison tracks individual cases in the 43 projects that
finished on December 12 with at least one test issue. Each VM has its
own results. The counts include each occurrence of a test name.

| VM | Previous issues | Passed | Moved | Open | Absent | No run |
|---|---:|---:|---:|---:|---:|---:|
| Stock Cog | 1,400 | 1,340 | 8 | 52 | 0 | 0 |
| ARM64 JIT | 1,410 | 1,345 | 8 | 57 | 0 | 0 |
| Intel JIT | 1,411 | 1,345 | 9 | 57 | 0 | 0 |

* **Passed** requires a pass for each previous issue with that class
  and test name. If the only other outcomes were skips, the number
  of skips must stay the same. The log does not identify the individual
  parameters of repeated tests.
* **Moved** counts cases that passed under a new class name. In Agentic
  Browser, eight approval tests moved to `AbTopicApprovalInteractorTest`.
  In MooseIDE, the Intel test for a new column now runs in
  `MiBlButterflyVisualizationTest`.
* **Open** includes each test we found again that did not pass.
* **Absent** means that the new run had fewer cases with that name.
* **No run** means that the new comparison did not finish on all three VMs.

See the project results for new failures, skips and incomplete runs.

Of the 43 projects with earlier test issues, 37 now pass every test.
Three have skips and three have failures. All earlier issues that
remain open are in Iceberg and GitProjectHealth. Teapot has a new
failure on stock Cog in an HTTPS case that used to skip.

Of the 37 earlier incomplete runs, 23 now pass every SUnit case on
all three VMs. The separate Node result is outside that count.

## What changed

The new runs used Pharo 15 build 355 on macOS. The earlier runs used
build 257. The package branches and their dependencies can also change.
The results include upstream improvements, local compatibility changes,
new test resources and retries with more time. These results alone cannot
show which change fixed a failure.

The macOS comparison used stock Cog 12.0.8 and the ARM64 and Intel
JIT builds from the December 12 verification directory. For Teapot we
rebuilt both JITs from the checkout on December 26. The earlier builds
lacked support for the test server certificate.

The runner applied local patches to the source files. Then it used
stock Cog to load each project and apply Smalltalk changes to the
test image. Each VM received a fresh copy of that image and the project
files. The changes are local to this repository.

For a project to pass, all three VMs must finish with exit code zero.
Each test must pass on all three VMs. The check includes each occurrence
of a test name. The check compares the test records with
the totals. We exclude a project from the full pass count if a test
skips or has an expected failure.

## Test runner

Iceberg groups cases in nested suites. The runner used to stop when
it treated a suite as a single test. The runner now collects the test
objects from each suite and keeps their parameters and duplicates.
The `scripts/pharo-headless-test` submodule includes the
[runner patch](upstream/pharo-headless-nested-suites.patch) in
[commit d7a2548](https://github.com/avwohl/pharo-headless-test/commit/d7a254881060c3209a95ffc0300eb8b54b1f2efc).
A fresh checkout with submodules includes the fix.

## Heap tests in the Pharo image

PharoAIActions exposed two image defects. A heap copied unused slots when
it shrank its array. Its sort used indexed access, which a heap rejects.

The [Pharo patch](upstream/pharo-heap-storage.patch) applies to Pharo 15
commit `62d432c7`. All four new tests failed on each VM before the repair.
After the repair all 152 `HeapTest` cases passed on each VM. These separate
runs do not contribute to the package totals.

The PharoAIActions tests for `isSorted` and `isSortedBy:` used to expect
an error. They now check ordered and unordered heaps. The tests still
require `at:` to signal an error. The array test checks the internal
storage and the public copy separately.

## How to read the results

* `cog` is stock Cog. `ours` is the ARM64 JIT. `x86` is the Intel JIT.
* `PreviousIssues` counts failures, errors and timeouts in the earlier run.
  Empty result fields mean that no complete comparison was available.
* `OldNamesAbsent` and `NewNames` compare the class and test names on
  ARM64. If a test name changed or disappeared, `OldIssuesAbsent`
  gives the number of earlier problems under the old name.
  A new class name can change both counts.
* In Agentic Browser, the five layout tests that the earlier run
  skipped also passed.
* UnifiedFFI ran its external tests against the implementation in the image.
  It passed 225 cases. Two cases require 32 bits and one requires Windows.
* EscapeAnalysisPharo passed 81 tests. The skipped graph case failed
  when run separately. The analysis still reports that two variables
  escape in that example.
* ArchC first passed the full suite but returned `sethi` for `nop`
  in five of 30 fresh decodes. The decoder now keeps the candidates
  separate until it can compare their operands. After this change,
  each VM passed two SPARC checks after each of 15 cache resets.
* The TypeScript project passed 78 Node unit tests outside SUnit.
* The Intel run of Myg timed out once in `testIsBoardReset`. With a
  longer limit, the test finished in 4.8 seconds. The four icon tests
  now compare each pixel.
* PAM passed 187 tests per VM. Each test directory contained ten
  silent WAV files. The Intel library supports PortAudio. It aborted
  when Pharo reported an ARM64 host under Rosetta and selected
  Core Audio. The Intel run then stalled in the device check.
  We selected PortAudio for Rosetta and disabled its default input
  in the test directory. All five audio cases used the output device.
  The tests check the synthesizer and its controls. They cannot
  establish how it sounds.

## Open items

* SeekerDebugger uses the current Spec inspector and graph fixtures.
  The tests found that a dictionary copy with a different hash table
  could compare unequal. A new regression test also checks changes
  in keys and values and dictionaries that refer to themselves.
  The old executor now waits when all workers are busy. Two earlier
  Intel runs stalled in `testMultipleExecutions`. It then passed in
  816 milliseconds.
* The remaining SeekerDebugger cases include exercises with
  `self assert: false`, a debugger stop and division by zero.
  Other cases refer to missing classes or an old Context method.
  SeekerDebugger skips eight tests for semaphores. One other case,
  `testDelayExecutionsNotFreezing`, returns before its assertions.
  SUnit reports a pass for it. We kept SeekerDebugger out of the
  full pass count.
* GitProjectHealth passed 350 cases per VM. We removed the empty
  authentication header from the public tests. The runner reused
  three public GitLab responses. The user lookups still returned
  HTTP 404 for four cases and HTTP 403 for five cases on each VM.
* Iceberg uses a temporary home directory and a noninteractive
  credential provider. We supplied no SSH credentials. The test
  `testInstallBaselineWhenSSHIsAvailableUsesSSH` checks that the
  origin starts with `git@`. Its 48 active cases failed on each VM.
  The corresponding 48 HTTPS cases passed. The upstream suite also
  skips the other 48 parameters of each transport test.
* Without the GToolkit adapter, BioSmalltalk passed 1,198 cases and
  skipped seven shell tests. With the adapter, all seven passed.
  Three other assertions failed on all three VMs. The table shows
  the run with the adapter.
* Four GitHub repositories did not provide the source for the TSF
  projects. See rows 51, 62, 66 and 135.
* OS-Windows requires the Windows APIs.
* Seven CodeParadise tests require the client image in a browser.
  We kept the server checks that block method installation.
* In an earlier MooseIDE run, stock Cog stopped in
  `FinalizationRegistry>>removeEphemeron:` after 262 cases.
  Cog reported `#previousLink was sent to nil`.
* The first PharoAIActions runs reached live tests for Mistral and
  OpenAI. The Mistral client can retrieve a shared token.
  We do not know whether a provider accepted a request or charged for it.
  We then allowed access only to the web server on this Mac.
  We did not supply a test account.
* Each VM passed 506 of the 591 PharoAIActions cases. Fourteen cases
  need live services. Forty use classes from an older diagram library,
  30 use earlier provider APIs and one expects a missing setter.
* The stock macOS SSL plugin could not use the temporary PEM file
  for the Teapot server. Both local JITs passed all 79 tests.
  The [optional Cog patch](upstream/cog-macos-openssl.patch) enables
  the OpenSSL plugin on macOS. The default plugin still uses Keychain.
  For the separate Teapot check, we built the plugin both ways.
  We used `-DSQUEAKSSL_MACOS_OPENSSL=ON` for the second build.
  We put that plugin in a copy of Cog. All 79 tests passed there.
  The stock result stays in the table. We did not build a full VM bundle.
* Soil passed 1,704 cases and skipped three coverage checks. We ran
  those checks separately on Cog. Core reached 89 percent, Serializer
  reached 83 percent and Resident reached 85 percent. Each needs 93 percent.
* Jadeite loads but its tests require a disposable GemStone database.
  PharoLink also loads. Its disconnect test starts a second VM, which
  this runner does not allow. A separate run of 46 tests passed per VM.
* The Ume suite includes long experiments and debugger stops.
  Nine coverage tests and three integer tests passed per VM in isolation.
* See the project results for the other incomplete runs and failures.
