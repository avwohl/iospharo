# Pharo 15 proposal status

This list tracks our Pharo submissions since December 2026. Each proposal counts once, even if it has a companion PR.
The links show the current review and merge status on GitHub. Other contributors’ PRs do not count as our submissions.

[1 January review](2027-01-01/README.md) · [31 December review](review-2026-12-31.md) · [Review procedure](review-checklist.md) · [Soogle repositories](#soogle-repositories) · [How to update this list](../../scripts/pharo-bugs-site/README.md#numbered-proposals)

Submission counts include archived drafts. A retired or withdrawn draft stays in the archive under its original number.

| Area | PR submitted | Issue only | Unsubmitted | Total |
|---|---:|---:|---:|---:|
| VM | 4 | 1 | 6 | 11 |
| Pharo image | 3 | 0 | 47 | 50 |
| Soogle repositories | 0 | 0 | 23 | 23 |
| Total | 7 | 1 | 76 | 84 |

## PR submitted (7)

| Proposal | Repository and notes |
|---|---|
| [VM 2 · Report bind and listen failures in SocketPlugin](../../scripts/pharo-bugs-site/site/proposals/vm-2-socket-listen-bind-result.txt) | **Local review** Gabriel approved the fix. Linux permits UDP port reuse on both revisions.<br>[Submitted · PR #1261](https://github.com/pharo-project/pharo-vm/pull/1261)<br>The PR checks both TCP listen paths. The archived draft checks only the path that also binds the socket. The PR description includes two SUnit tests for Pharo 15. With the fix, all 75 tests in Network-Tests passed on macOS ARM64. Linux can accept both UDP binds with SO_REUSEADDR. The PR reports errors from the OS and keeps the reuse policy unchanged. |
| [VM 7 · Handle callbacks from another thread in the same-thread runner](../../scripts/pharo-bugs-site/site/proposals/vm-7-cog-same-thread-runner-callback-from-other-thread.txt) | **Local review** Hold. The same-thread join still hangs. [VM #1300](https://github.com/pharo-project/pharo-vm/pull/1300) covers the worker case.<br>[Submitted · PR #1246](https://github.com/pharo-project/pharo-vm/pull/1246)<br>On hold. A same-thread call can hang if C joins a child that calls Pharo. VM 11 covers the separate worker case. |
| [VM 8 · Preserve socket option values in SocketPlugin](../../scripts/pharo-bugs-site/site/proposals/vm-8-cog-socket-option-values.txt) | **Local review** Check the three tests on Windows and Linux. Remove the temporary expectations when CI uses the fixed VM.<br>[Submitted · PR #1247](https://github.com/pharo-project/pharo-vm/pull/1247)<br>[Companion · PR #20714](https://github.com/pharo-project/pharo/pull/20714)<br>The archived draft uses native SO_LINGER. Revision 285d6c455 uses SO_LINGER_SEC where available. On macOS, a native read confirmed 500 ticks for five seconds. Pharo #20714 now checks decimal 65536, hexadecimal 0x800 and both linger setter results. The Windows test can pass even with a zero timeout. With the revised plugin and temporary expectations removed, 79 network tests passed on macOS arm64. One resolver test skipped. |
| [VM 11 · Return foreign callbacks directly when a worker waits for its child](../../scripts/pharo-bugs-site/site/proposals/vm-11-cog-worker-callback-return.txt) | [Submitted · PR #1300](https://github.com/pharo-project/pharo-vm/pull/1300)<br>The patch matches PR #1300 at 4e431f355. It leaves the same-thread join in #1246 open. The worker must stay alive until the callbacks return. A joined child still cannot call its blocked worker synchronously.<br>The base timed out on the first join. The revision passed 20 joined calls and 40 calls with a stored callback. With direct returns alone, all 13 concurrent runs timed out. With the lock, all 13 passed. |
| [Image 1 · Preserve wakeups for waiting AtomicSharedQueue readers](../../scripts/pharo-bugs-site/site/proposals/image-1-atomic-shared-queue-wakeups.txt) | **Local review** Hold. If [#20906](https://github.com/pharo-project/pharo/pull/20906) lands, keep the [two flush cases](review-2026-12-31.md#queue-flush).<br>[Submitted · PR #20569](https://github.com/pharo-project/pharo/pull/20569) |
| [Image 49 · Limit each TaskIt timeout to its own task](../../scripts/pharo-bugs-site/site/proposals/image-49-taskit-timeout.txt) | **Local review** Hold for the Monitor fix. The local test passed with the Monitor methods from [#18105](https://github.com/pharo-project/pharo/pull/18105).<br>[Submitted · PR #20798](https://github.com/pharo-project/pharo/pull/20798)<br>The download includes the complete PR through dcaa1cf693. That commit corrects the early mutex release in c75a9dcc92. The PR remains on hold. A timeout before Monitor entry still allows a third process to enter early. The local test passed with the Monitor changes from Pharo #18105.<br>The mutex test failed in all 12 runs on the first PR revision. It passed in all 60 runs after the correction. |
| [Image 50 · Restart a stopped TaskIt worker before reuse](../../scripts/pharo-bugs-site/site/proposals/image-50-taskit-worker-return.txt) | [Submitted · PR #20797](https://github.com/pharo-project/pharo/pull/20797)<br>The full patch includes the process termination test and the correction in ebc4e76e28. This PR concerns TKTWorkerPool. Image 29 covers a separate problem in the common queue pool.<br>The base failed the test for a handled error. The first PR revision failed the process termination test. Both passed with the correction. All 112 TaskIt tests passed. |

## Issue only (1)

| Proposal | Repository and notes |
|---|---|
| [VM 3 · Find the local IPv4 address across network interfaces](../../scripts/pharo-bugs-site/site/proposals/vm-3-socket-local-address-any-interface.txt) | [Reported · Issue #1257](https://github.com/pharo-project/pharo-vm/issues/1257)<br>We reported the IPv4 lookup bug. The patch is experimental. It can select the wrong interface when several are active. |

## Unsubmitted (76)

### VM

| Proposal | Repository and notes |
|---|---|
| [VM 1 · Apply the store check when Cogit follows a literal](../../scripts/pharo-bugs-site/site/proposals/vm-1-cogit-indexforselector-store-check.txt) | pharo-project/pharo-vm |
| [VM 4 · Signal low space when Spur cannot grow old space](../../scripts/pharo-bugs-site/site/proposals/vm-4-spur-low-space-before-limit.txt) | **Local review** Compare the trigger for low space with VM PR #1175 first.<br>[Related PR by another contributor](https://github.com/pharo-project/pharo-vm/pull/1175) |
| [VM 5 · Prevent typed stores from writing to read-only objects](../../scripts/pharo-bugs-site/site/proposals/vm-5-typed-stores-write-barrier.txt) | **Local review** Use [#1258](https://github.com/pharo-project/pharo-vm/pull/1258) with [Image 5](review-2026-12-31.md#typed-stores). Hold our VM draft.<br>pharo-project/pharo-vm |
| [VM 6 · Return the correct error for a missing named primitive](../../scripts/pharo-bugs-site/site/proposals/vm-6-cog-named-primitive-not-found.txt) | **Local review** Next review. Compare direct calls with simulation for success and two different errors.<br>pharo-project/pharo-vm |
| [VM 9 · Check buffers and file handles in NewFilePlugin](../../scripts/pharo-bugs-site/site/proposals/vm-9-cog-newfile-plugin-buffer-and-handle-checks.txt) | **Local review** Separate mapping reuse from file handle and buffer checks.<br>pharo-project/pharo-vm |
| [VM 10 · Allow PEM certificates in the macOS SSL plugin](../../scripts/pharo-bugs-site/site/proposals/vm-10-cog-macos-openssl.txt) | pharo-project/pharo-vm<br>Experimental compatibility option. With the OpenSSL plugin, all 79 Teapot tests passed. This check does not establish a VM regression.<br>[Soogle row 89 · zeroflag/Teapot](../results/soogle-repairs-2026-12-26.tsv) |

### Pharo image

[pharo-project/pharo](https://github.com/pharo-project/pharo) (36) · [pharo-spec/NewTools](https://github.com/pharo-spec/NewTools) (5) · [pharo-spec/Spec](https://github.com/pharo-spec/Spec) (5) · [pharo-contributions/Geometry](https://github.com/pharo-contributions/Geometry) (1)

| Proposal | Repository and notes |
|---|---|
| [Image 2 · Round fractional milliseconds up in Duration>>asDelay](../../scripts/pharo-bugs-site/site/proposals/image-2-duration-asdelay-rounds-up.txt) | **Local review** Next review. Include exact, zero, negative and fractional milliseconds.<br>pharo-project/pharo |
| [Image 3 · Preserve method timestamps when Monticello loads code](../../scripts/pharo-bugs-site/site/proposals/image-3-mc-load-method-stamp.txt) | pharo-project/pharo |
| [Image 4 · Handle saved settings that refer to removed instance variables](../../scripts/pharo-bugs-site/site/proposals/image-4-settings-ston-stale-variable.txt) | pharo-project/pharo |
| [Image 5 · Check the receiver of typed stores and extend WriteBarrierTest](../../scripts/pharo-bugs-site/site/proposals/image-5-write-barrier-typed-store-tests.txt) | **Local review** Keep the companion draft. [All six tests passed](review-2026-12-31.md#typed-stores) with both Image 5 and VM #1258.<br>pharo-project/pharo |
| [Image 6 · Compare ZnUrl query fields independently of key order](../../scripts/pharo-bugs-site/site/proposals/image-6-znurl-equals-query-order.txt) | pharo-project/pharo |
| [Image 7 · Exercise the skipped BlockClosure on:fork: tests](../../scripts/pharo-bugs-site/site/proposals/image-7-blockclosuretest.txt) | pharo-project/pharo |
| [Image 8 · Make Clap option precedence consistent for shouting and whispering](../../scripts/pharo-bugs-site/site/proposals/image-8-claphellotest.txt) | pharo-project/pharo |
| [Image 9 · Test Calypso result contents during an asynchronous rebuild](../../scripts/pharo-bugs-site/site/proposals/image-9-cly-async-results.txt) | pharo-project/pharo |
| [Image 10 · Check query-specific scope and result expectations in Calypso](../../scripts/pharo-bugs-site/site/proposals/image-10-cly-misc-queries.txt) | pharo-project/pharo |
| [Image 11 · Check wrapped Calypso queries across scopes](../../scripts/pharo-bugs-site/site/proposals/image-11-cly-wrapper-queries.txt) | pharo-project/pharo |
| [Image 12 · Revise debugger stepping and enable the missing-primitive test](../../scripts/pharo-bugs-site/site/proposals/image-12-debugger-kernel-skips.txt) | pharo-project/pharo |
| [Image 13 · Enable the NaN comparison test](../../scripts/pharo-bugs-site/site/proposals/image-13-floattest.txt) | pharo-project/pharo |
| [Image 14 · Run Fuel tests with clean blocks enabled](../../scripts/pharo-bugs-site/site/proposals/image-14-fuel-cleanblock.txt) | pharo-project/pharo |
| [Image 15 · Preserve wide-character global names in Fuel streams](../../scripts/pharo-bugs-site/site/proposals/image-15-fuel-widestring-globals.txt) | **Local review** Retired. All five original cases passed after [#20821](https://github.com/pharo-project/pharo/pull/20821).<br>pharo-project/pharo |
| [Image 16 · Open the Calypso query browser when browsing implementors](../../scripts/pharo-bugs-site/site/proposals/image-16-navigationinteractiontest.txt) | **Local review** Withdrawn. [#20603](https://github.com/pharo-project/pharo/pull/20603) removed the query browser. The original test still skips.<br>[Related PR by another contributor](https://github.com/pharo-project/pharo/pull/20228) |
| [Image 17 · Account for stack depth in nested dynamic arrays](../../scripts/pharo-bugs-site/site/proposals/image-17-ocarrayliteraltest.txt) | [Related PR by another contributor](https://github.com/pharo-project/pharo/pull/20132) |
| [Image 18 · Assert parse failures and recovered syntax for malformed input](../../scripts/pharo-bugs-site/site/proposals/image-18-ocparsertest.txt) | pharo-project/pharo |
| [Image 19 · Select the assignment node near the assignment operator](../../scripts/pharo-bugs-site/site/proposals/image-19-ocprogramnodetest.txt) | **Local review** Retired. The original case passed after [#20945](https://github.com/pharo-project/pharo/pull/20945).<br>pharo-project/pharo |
| [Image 20 · Test definition lookup for block arguments](../../scripts/pharo-bugs-site/site/proposals/image-20-ocrenginetest.txt) | pharo-project/pharo |
| [Image 21 · Revisit Ring class and trait tests](../../scripts/pharo-bugs-site/site/proposals/image-21-rgmcclasstest.txt) | pharo-project/pharo |
| [Image 22 · Handle reflective links around suspended execution](../../scripts/pharo-bugs-site/site/proposals/image-22-reflectivityonstacktest.txt) | pharo-project/pharo |
| [Image 23 · Exercise drawing embedded anchors in Rubric](../../scripts/pharo-bugs-site/site/proposals/image-23-rubric-anchors.txt) | pharo-project/pharo |
| [Image 24 · Enable long-duration runner tests](../../scripts/pharo-bugs-site/site/proposals/image-24-runnerlongdurationtest.txt) | pharo-project/pharo |
| [Image 25 · Check layout propagation after rebuilding a superclass](../../scripts/pharo-bugs-site/site/proposals/image-25-sloterrorstest.txt) | pharo-project/pharo |
| [Image 26 · Run UnixResolver tests on macOS](../../scripts/pharo-bugs-site/site/proposals/image-26-platform-unix-resolver.txt) | pharo-project/pharo |
| [Image 27 · Restore the low-space watcher for tests and remove a stale dependency](../../scripts/pharo-bugs-site/site/proposals/image-27-defects-the-standard-runner-shows.txt) | pharo-project/pharo |
| [Image 28 · Update the executable example for tallyInstructions:](../../scripts/pharo-bugs-site/site/proposals/image-28-stale-executable-comment.txt) | pharo-project/pharo |
| [Image 29 · Handle a pending task during TaskIt worker shutdown](../../scripts/pharo-bugs-site/site/proposals/image-29-taskit-worker-pool-race.txt) | **Local review** Hold. Test shutdown and resize with the TaskIt worker and timeout changes.<br>pharo-project/pharo |
| [Image 30 · Distinguish task completion order from callback order in tests](../../scripts/pharo-bugs-site/site/proposals/image-30-taskit-first-complete-tests.txt) | pharo-project/pharo |
| [Image 31 · Preserve comments when formatting code snippets](../../scripts/pharo-bugs-site/site/proposals/image-31-simple-formatter-comments.txt) | pharo-project/pharo |
| [Image 32 · Exercise skipped CodeImporter snippets](../../scripts/pharo-bugs-site/site/proposals/image-32-code-importer-snippets.txt) | pharo-project/pharo |
| [Image 33 · Review the removal order for object-specific metalinks](../../scripts/pharo-bugs-site/site/proposals/image-33-metalink-uninstall-order.txt) | pharo-project/pharo |
| [Image 34 · Compare process identities in TaskIt runner tests](../../scripts/pharo-bugs-site/site/proposals/image-34-taskit-newprocess-runner-tests.txt) | **Local review** Use the [one-test draft](2026-12-31/image-34-taskit-newprocess-runner-tests.patch) after [#20763](https://github.com/pharo-project/pharo/pull/20763).<br>pharo-project/pharo |
| [Image 35 · Limit the Zinc buffered stream test guard to Pharo 7](../../scripts/pharo-bugs-site/site/proposals/image-35-znbuffered-build-guard.txt) | pharo-project/pharo |
| [Image 36 · Allow worker processes to terminate before SUnit cleanup](../../scripts/pharo-bugs-site/site/proposals/image-36-process-monitor-yield.txt) | pharo-project/pharo<br>FAST uses a cleanup hook that does not implement state. The local image fix checks for this method first. All 57 FAST tests passed on each VM with other fixes in place. The earlier patch covers only the extra yield.<br>[Local image fix](../../scripts/image-fixes/42-process-monitor-yield.st)<br>[Soogle row 138 · moosetechnology/FAST](../results/soogle-repairs-2026-12-26.tsv) |
| [Image 37 · Check the size and position of replacement windows](../../scripts/pharo-bugs-site/site/proposals/image-37-cavwindowstrategytest.txt) | pharo-spec/NewTools |
| [Image 38 · Revisit debugger description and inspector tests](../../scripts/pharo-bugs-site/site/proposals/image-38-stdebugger-skips.txt) | pharo-spec/NewTools |
| [Image 39 · Test the transcript window size with the inspector enabled](../../scripts/pharo-bugs-site/site/proposals/image-39-stobjecttranscriptpresentertest.txt) | pharo-spec/NewTools |
| [Image 40 · Check how the settings browser populates categories](../../scripts/pharo-bugs-site/site/proposals/image-40-stsettingsbrowsertest.txt) | pharo-spec/NewTools |
| [Image 41 · Refresh the Spotter preview once after a list update](../../scripts/pharo-bugs-site/site/proposals/image-41-spotter-preview.txt) | pharo-spec/NewTools |
| [Image 42 · Update the code presenter environment and browsing tests](../../scripts/pharo-bugs-site/site/proposals/image-42-spcodepresentertest.txt) | pharo-spec/Spec |
| [Image 43 · Align Easy list and tree presenters with adapter tests](../../scripts/pharo-bugs-site/site/proposals/image-43-speasy-skips.txt) | pharo-spec/Spec |
| [Image 44 · Exercise the radio button that owns the widget](../../scripts/pharo-bugs-site/site/proposals/image-44-spradiobuttoninteractiontest.txt) | pharo-spec/Spec |
| [Image 45 · Test selection and clearing in both tree adapters](../../scripts/pharo-bugs-site/site/proposals/image-45-sptree-selection-skips.txt) | pharo-spec/Spec |
| [Image 46 · Revisit the expected failure for code presenter width](../../scripts/pharo-bugs-site/site/proposals/image-46-spec-code-width.txt) | pharo-spec/Spec |
| [Image 47 · Find intersections between ellipses and arcs](../../scripts/pharo-bugs-site/site/proposals/image-47-geometry-intersections.txt) | pharo-contributions/Geometry |
| [Image 48 · Trim and sort heaps without invalid indexed access](../../scripts/pharo-bugs-site/site/proposals/image-48-heap-storage.txt) | **Local review** Separate heap trimming from sorting. Check copies and the next insertion.<br>pharo-project/pharo<br>All four new tests reproduced the errors on each VM. After the change, all 152 HeapTest cases passed on each VM.<br>[Soogle row 176 · kasperosterbye/PharoAIActions](../results/soogle-repairs-2026-12-26.tsv) |

### Soogle repositories

The [Soogle index](../../scripts/pharo-bugs-site/site/soogle.html) lists 200 projects and two dependencies.
The [26 December review](../soogle-repairs-2026-12-26.md) covers 80 projects.
The [test results](../results/soogle-repairs-2026-12-26.tsv) include local changes and retries.
See Image 48 for Heap, Image 36 for ProcessMonitor and VM 10 for macOS SSL.

| Proposal | Repository and notes |
|---|---|
| [Soogle · alkalinan/pharo-openapi-generator](../../scripts/pharo-bugs-site/site/proposals/package-alkalinan-pharo-openapi-generator.txt) | The visitor test sends visit: to a mock that never dispatches to visitOpenAPI:, so it cannot check real traversal. |
| [Soogle · ba-st-dependencies/Teapot](../../scripts/pharo-bugs-site/site/proposals/package-ba-st-dependencies-teapot.txt) | **Local review** Withdrawn for current sources. The archived patch no longer applies. See the [package review](review-2026-12-31.md#package-loads).<br>Dependency only. We checked the source.<br>The baseline’s Teapot-Tests rule for recent Pharo releases stops at Pharo 13. |
| [Soogle · ba-st/Buoy](../../scripts/pharo-bugs-site/site/proposals/package-ba-st-buoy.txt) | **Local review** Withdrawn for current sources. The archived patch no longer applies. See the [package review](review-2026-12-31.md#package-loads).<br>Buoy adds a global Symbol>>argumentCount extension just to check how many arguments a selector takes. |
| [Soogle · ba-st/Kepler](../../scripts/pharo-bugs-site/site/proposals/package-ba-st-kepler.txt) | **Local review** Withdrawn for current sources. The archived patch no longer applies. See the [package review](review-2026-12-31.md#package-loads).<br>Subscription sends argumentCount to a selector that may lack that extension. |
| [Soogle · ba-st/Launchpad](../../scripts/pharo-bugs-site/site/proposals/package-ba-st-launchpad.txt) | **Local review** Withdrawn for current sources. The archived patch no longer applies. See the [package review](review-2026-12-31.md#package-loads).<br>Launchpad uses subcommand and option methods removed in Pharo 14. |
| [Soogle · ba-st/Stardust](../../scripts/pharo-bugs-site/site/proposals/package-ba-st-stardust.txt) | **Local review** Withdrawn for current sources. The archived patch no longer applies. See the [package review](review-2026-12-31.md#package-loads).<br>Validating a creation selector depends on the optional argumentCount extension. |
| [Soogle · bouraqadi/PharoMisc](../../scripts/pharo-bugs-site/site/proposals/package-bouraqadi-pharomisc.txt) | Three baseline references point to the root of the pharo12 branch, above its Pharo sources. |
| [Soogle · chicoary/PharoWiki](../../scripts/pharo-bugs-site/site/proposals/package-chicoary-pharowiki.txt) | The repository advertises FileTree metadata for sources stored in Tonel format. |
| [Soogle · JavierLarre/pharo-test-analysis](../../scripts/pharo-bugs-site/site/proposals/package-javierlarre-pharo-test-analysis.txt) | The baseline omits a debugger dependency and refers to the wrong test package. |
| [Soogle · KendrickOrg/kendrick](../../scripts/pharo-bugs-site/site/proposals/package-kendrickorg-kendrick.txt) | Kendrick-Core does not declare all the packages it needs to load. |
| [Soogle · moosetechnology/Famix-Fortran](../../scripts/pharo-bugs-site/site/proposals/package-moosetechnology-famix-fortran.txt) | Dependency only. We checked the source.<br>The Fortran UDT packages can load before their Fortran77 entities and generator. |
| [Soogle · NathanFrund/blenny](../../scripts/pharo-bugs-site/site/proposals/package-nathanfrund-blenny.txt) | The baseline closes the configuration block before the Tests and Datastar groups. |
| [Soogle · NathanFrund/Conduit](../../scripts/pharo-bugs-site/site/proposals/package-nathanfrund-conduit.txt) | The baseline asks for ConduitCore-Tests, but the package is named Conduit-Tests. |
| [Soogle · omarabedelkader/HeuristicCompletion-Benchmarks](../../scripts/pharo-bugs-site/site/proposals/package-omarabedelkader-heuristiccompletion-benchmarks.txt) | The baseline comments out the test dependency and omits the model package. |
| [Soogle · OpenSmock/Iconography](../../scripts/pharo-bugs-site/site/proposals/package-opensmock-iconography.txt) | Icon test cleanup can try to remove methods before the first export has created them. |
| [Soogle · pharo-cig/pharo-cig](../../scripts/pharo-bugs-site/site/proposals/package-pharo-cig-pharo-cig.txt) | The binding models libclang’s CXString as an external object, losing the flags that travel with its data pointer. |
| [Soogle · pharo-contributions/mutalk](../../scripts/pharo-bugs-site/site/proposals/package-pharo-contributions-mutalk.txt) | A deliberately recursive mutant can exhaust the heap before the fixture’s normal timeout. |
| [Soogle · pharo-graphics/Alexandrie](../../scripts/pharo-bugs-site/site/proposals/package-pharo-graphics-alexandrie.txt) | Fixture cleanup can free FreeType faces and their library while Cairo still refers to them. |
| [Soogle · reugalabf/OpenWeatherAPI4Pharo](../../scripts/pharo-bugs-site/site/proposals/package-reugalabf-openweatherapi4pharo.txt) | OpenWeatherMap tests use DatasetUtilities without declaring it in the baseline. |
| [Soogle · seandenigris/Pharo-Enhancements](../../scripts/pharo-bugs-site/site/proposals/package-seandenigris-pharo-enhancements.txt) | **Local review** Retired on 28 December. The runner uses the upstream source.<br>Lepiter detection looks up packages through the obsolete RPackageOrganizer class. |
| [Soogle · SmalltalkWeb/MyPrecious](../../scripts/pharo-bugs-site/site/proposals/package-smalltalkweb-myprecious.txt) | A short read after the peer disconnects can leave the receiver looping on a closed socket. |
| [Soogle · terryc321/Pharo-Advent-Of-Code](../../scripts/pharo-bugs-site/site/proposals/package-terryc321-pharo-advent-of-code.txt) | The baseline requests a single AdventOfCode package, but the repository splits the code by year. |
| [Soogle · unicompute/GemStone-Pharo-Bridge](../../scripts/pharo-bugs-site/site/proposals/package-unicompute-gemstone-pharo-bridge.txt) | The mock session cannot answer capability queries for native storage and materialization traversal. |
