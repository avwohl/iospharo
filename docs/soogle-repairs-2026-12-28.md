# Package test results on December 28, 2026

The [December 26 report](soogle-repairs-2026-12-26.md) listed
[open cases](results/soogle-open-2026-12-26.tsv) in 10 packages on
the ARM64 VM. The [new results](results/soogle-recheck-2026-12-28.tsv)
show the outcome for each test on ARM64, stock Cog and Intel.
All three VMs ran Pharo 15 on this Mac. Intel ran under Rosetta.

## Results for the 438 cases

| December 26 | Cases | Passed | Failed | Errors | Skipped |
|---|---:|---:|---:|---:|---:|
| Failures | 75 | 75 | 0 | 0 | 0 |
| Errors | 103 | 101 | 0 | 2 | 0 |
| Skips | 260 | 257 | 0 | 0 | 3 |
| Total per VM | 438 | 433 | 0 | 2 | 3 |

The count covers 314 combinations of project, class and method.
Some tests run with several sets of parameters. In Iceberg, one method
can have both failures and skips. The report counts each original
outcome separately. The check also requires a result for each parameter
that passed on December 26. It rejects a partial run.

These results cover the original 438 cases. The review did not repeat
all 200 packages or the store tests. A pass can reflect a repair to
package code, a test, or its environment. The package runner applies the
[local changes](../scripts/pkg-jit-test/fixes) to the test images.
The results do not establish that upstream has accepted the changes.

## Full package checks

All tests ran in six packages. Each VM column shows how many passed
in the full run, before the separate OpenAI tests.
These totals include the cases from those packages in the first table.

| Package | Tests | ARM64 | Cog | Intel |
|---|---:|---:|---:|---:|
| BioSmalltalk | 1,205 | 1,205 | 1,205 | 1,205 |
| CodeParadise | 33 | 33 | 33 | 33 |
| EscapeAnalysisPharo | 82 | 82 | 82 | 82 |
| GitProjectHealth | 359 | 359 | 359 | 359 |
| PharoAIActions | 592 | 586 | 586 | 586 |
| SeekerDebugger | 131 | 130 | 130 | 130 |

The checks for Iceberg, MooseIDE, Soil and UnifiedFFI focused on
the affected tests. Soil also ran the component suites to measure
coverage. The report does not count those nested runs again.

## Live OpenAI tests

The full PharoAIActions run blocked external services. Each VM then
ran the five OpenAI tests again. All five passed on each VM. The
combined count for PharoAIActions is 591 of 592 per VM. The table
for the 438 cases and the results file include these five passes.
With the network request blocked, all five tests failed on ARM64.

The [test service](../scripts/pkg-jit-test/openai_live.py) sent 18
requests to the OpenAI Responses API across the three VMs. It used
`gpt-6-astra` because the upstream tests specify that model. Only the
service read the key. The service set `store` to `false`. For the tool
test, it required a call to `executePharoExpression` and allowed only
the specified arithmetic. Each VM evaluated `2 + 3 * 4` in Smalltalk
and returned `20` to the model in a second request.

## Open cases

- In PharoAIActions, `AIAYouTubeEpisodeTest>>testMembersOnlyEpisode`
  expects `nil` when Gemini cannot access a video that requires membership.
  The test has no access to Gemini. The separate test for an HTTP 403
  response, `AilienApiTest>>testYouTubePermissionDenied`, passed on
  all three VMs with a sample response.
- SeekerDebugger needs the original image for
  `GeneralSeekerTests>>testFamixJavaclass`. The [original example](https://github.com/maxwills/SeekerDebugger/blob/bc65f9b18db928a0c4fb756d6a80a4a7dcb24c83/Seeker/GeneralSeekerTests.class.st) calls
  `FamixJavaClass rootAccordingTo: Object` to reproduce a recursion
  problem. The package lacks that extension. A search of the local
  Famix and Moose Git histories found no implementation. The test
  reports an error when the class or method is absent.
- Two UnifiedFFI tests check offsets and sizes on a 32-bit VM.
  A third checks the Windows temporary directory. All three tests
  remain active for those platforms. They skip on this 64-bit Mac.

## Changes and test limits

| Package | Cases | What the checks cover |
|---|---:|---|
| EscapeAnalysisPharo | 1 | The analyzer follows object creation and synchronous graph operations. The two local variables must stay inside the method. |
| BioSmalltalk | 3 | The command lookup uses the POSIX shell and the installed executable. |
| Soil | 3 | The coverage tests run four component suites. The 93 percent threshold still applies. A lock test waits for contention. |
| CodeParadise | 7 | Each VM sends its own encoded classes, methods and objects to a CP-Node client. The client runs the code and returns seven replies. |
| Iceberg | 164 | Tests cover initial commits, tags, conflicts and transport selection. A local clone uses ten public Git mirrors. The tests simulate SSH availability and check the origin URL and fallback. They do not verify live SSH access. |
| MooseIDE | 122 | Tests cover settings, changes to tags, events and package dependencies. For unavailable features, the tests check that the command is disabled. |
| GitProjectHealth | 9 | An importer handles a missing creator ID. Tests use a local copy of the public GitLab project and its history. The tests reject unknown requests. |
| UnifiedFFI | 3 | The platform requirements still apply. |
| PharoAIActions | 85 | Diagram tests use the drawing objects on the current MicroSequenceDiagram development branch. Provider tests use sample responses for parser and comment checks. The local model and subtitle tests use real data. |
| SeekerDebugger | 41 | The tests check execution, reversal and exceptions. The original debugger exercises remain available as examples. The legacy executor handles a delay in one worker. |

The local tests used Ollama 0.40.26 with `llama3.2`, the model in the original
experiments. They use separate histories and check whole names.
The former text completion tests now supply a completion instruction
when the chat prompt is empty. A different model can give other answers.
The availability test sends a text question to the local provider.

The subtitle test uses public WebVTT data from the specified episode.
The runner downloads the captions before the tests. It uses the local
copy inside the sandbox.

In Seeker, a change to the cache could give the debugger a variable
and a scope from different syntax trees. The debugger now reads a local
variable in the scope of its assignment. The tests also check that a
delay waits again when the debugger restarts the program.

The [SUnit patch](upstream/pharo-headless-errors.patch) reports the
exception from a worker when the test fails in a separate process.
If an object cannot print its error message, the runner records both
error types and continues to the next test.

See the [package runner instructions](../scripts/pkg-jit-test/README.md)
for the test resources and the result check.
