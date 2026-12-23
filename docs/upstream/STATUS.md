# Pharo 15 proposal status

This list tracks our submissions for the December 2026 review. Each proposal counts once, even if it has a companion PR.
The links show the current review and merge status on GitHub. Other contributors’ PRs do not count as our submissions.

[How to update this list](../../scripts/pharo-bugs-site/README.md#numbered-proposals)

| Area | PR submitted | Issue only | Unsubmitted | Total |
|---|---:|---:|---:|---:|
| VM | 2 | 1 | 6 | 9 |
| Image | 1 | 0 | 46 | 47 |
| Package | 0 | 0 | 23 | 23 |
| Total | 3 | 1 | 75 | 79 |

## PR submitted (3)

| Proposal | Repository and notes |
|---|---|
| [VM 7 · Handle callbacks from another thread in the same-thread runner](../../scripts/pharo-bugs-site/site/proposals/vm-7-cog-same-thread-runner-callback-from-other-thread.txt) | [Submitted · PR #1246](https://github.com/pharo-project/pharo-vm/pull/1246) |
| [VM 8 · Preserve socket option values in SocketPlugin](../../scripts/pharo-bugs-site/site/proposals/vm-8-cog-socket-option-values.txt) | [Submitted · PR #1247](https://github.com/pharo-project/pharo-vm/pull/1247)<br>[Companion · PR #20714](https://github.com/pharo-project/pharo/pull/20714)<br>The companion PR moves the two socket tests to TCPSocketTest in Pharo 15. Remove the expectedFailure pragmas once the VM includes the fix. |
| [Image 1 · Preserve wakeups for waiting AtomicSharedQueue readers](../../scripts/pharo-bugs-site/site/proposals/image-1-atomic-shared-queue-wakeups.txt) | [Submitted · PR #20569](https://github.com/pharo-project/pharo/pull/20569) |

## Issue only (1)

| Proposal | Repository and notes |
|---|---|
| [VM 3 · Find the local IPv4 address across network interfaces](../../scripts/pharo-bugs-site/site/proposals/vm-3-socket-local-address-any-interface.txt) | [Reported · Issue #1257](https://github.com/pharo-project/pharo-vm/issues/1257)<br>We reported the IPv4 lookup bug. The patch is experimental. It can select the wrong interface when several are active. |

## Unsubmitted (75)

| Proposal | Repository and notes |
|---|---|
| [VM 1 · Apply the store check when Cogit follows a literal](../../scripts/pharo-bugs-site/site/proposals/vm-1-cogit-indexforselector-store-check.txt) | pharo-project/pharo-vm |
| [VM 2 · Report bind and listen failures in SocketPlugin](../../scripts/pharo-bugs-site/site/proposals/vm-2-socket-listen-bind-result.txt) | pharo-project/pharo-vm |
| [VM 4 · Signal low space when Spur cannot grow old space](../../scripts/pharo-bugs-site/site/proposals/vm-4-spur-low-space-before-limit.txt) | [Related PR by another contributor](https://github.com/pharo-project/pharo-vm/pull/1175) |
| [VM 5 · Prevent typed stores from writing to read-only objects](../../scripts/pharo-bugs-site/site/proposals/vm-5-typed-stores-write-barrier.txt) | pharo-project/pharo-vm |
| [VM 6 · Return the correct error for a missing named primitive](../../scripts/pharo-bugs-site/site/proposals/vm-6-cog-named-primitive-not-found.txt) | pharo-project/pharo-vm |
| [VM 9 · Check buffers and file handles in NewFilePlugin](../../scripts/pharo-bugs-site/site/proposals/vm-9-cog-newfile-plugin-buffer-and-handle-checks.txt) | pharo-project/pharo-vm |
| [Image 2 · Round fractional milliseconds up in Duration>>asDelay](../../scripts/pharo-bugs-site/site/proposals/image-2-duration-asdelay-rounds-up.txt) | pharo-project/pharo |
| [Image 3 · Preserve method timestamps when Monticello loads code](../../scripts/pharo-bugs-site/site/proposals/image-3-mc-load-method-stamp.txt) | pharo-project/pharo |
| [Image 4 · Handle saved settings that refer to removed instance variables](../../scripts/pharo-bugs-site/site/proposals/image-4-settings-ston-stale-variable.txt) | pharo-project/pharo |
| [Image 5 · Check the receiver of typed stores and extend WriteBarrierTest](../../scripts/pharo-bugs-site/site/proposals/image-5-write-barrier-typed-store-tests.txt) | pharo-project/pharo |
| [Image 6 · Compare ZnUrl query fields independently of key order](../../scripts/pharo-bugs-site/site/proposals/image-6-znurl-equals-query-order.txt) | pharo-project/pharo |
| [Image 7 · Exercise the skipped BlockClosure on:fork: tests](../../scripts/pharo-bugs-site/site/proposals/image-7-blockclosuretest.txt) | pharo-project/pharo |
| [Image 8 · Make Clap option precedence consistent for shouting and whispering](../../scripts/pharo-bugs-site/site/proposals/image-8-claphellotest.txt) | pharo-project/pharo |
| [Image 9 · Test Calypso result contents during an asynchronous rebuild](../../scripts/pharo-bugs-site/site/proposals/image-9-cly-async-results.txt) | pharo-project/pharo |
| [Image 10 · Check query-specific scope and result expectations in Calypso](../../scripts/pharo-bugs-site/site/proposals/image-10-cly-misc-queries.txt) | pharo-project/pharo |
| [Image 11 · Check wrapped Calypso queries across scopes](../../scripts/pharo-bugs-site/site/proposals/image-11-cly-wrapper-queries.txt) | pharo-project/pharo |
| [Image 12 · Revise debugger stepping and enable the missing-primitive test](../../scripts/pharo-bugs-site/site/proposals/image-12-debugger-kernel-skips.txt) | pharo-project/pharo |
| [Image 13 · Enable the NaN comparison test](../../scripts/pharo-bugs-site/site/proposals/image-13-floattest.txt) | pharo-project/pharo |
| [Image 14 · Run Fuel tests with clean blocks enabled](../../scripts/pharo-bugs-site/site/proposals/image-14-fuel-cleanblock.txt) | pharo-project/pharo |
| [Image 15 · Preserve wide-character global names in Fuel streams](../../scripts/pharo-bugs-site/site/proposals/image-15-fuel-widestring-globals.txt) | pharo-project/pharo |
| [Image 16 · Open the Calypso query browser when browsing implementors](../../scripts/pharo-bugs-site/site/proposals/image-16-navigationinteractiontest.txt) | [Related PR by another contributor](https://github.com/pharo-project/pharo/pull/20228) |
| [Image 17 · Account for stack depth in nested dynamic arrays](../../scripts/pharo-bugs-site/site/proposals/image-17-ocarrayliteraltest.txt) | [Related PR by another contributor](https://github.com/pharo-project/pharo/pull/20132) |
| [Image 18 · Assert parse failures and recovered syntax for malformed input](../../scripts/pharo-bugs-site/site/proposals/image-18-ocparsertest.txt) | pharo-project/pharo |
| [Image 19 · Select the assignment node near the assignment operator](../../scripts/pharo-bugs-site/site/proposals/image-19-ocprogramnodetest.txt) | pharo-project/pharo |
| [Image 20 · Test definition lookup for block arguments](../../scripts/pharo-bugs-site/site/proposals/image-20-ocrenginetest.txt) | pharo-project/pharo |
| [Image 21 · Revisit Ring class and trait tests](../../scripts/pharo-bugs-site/site/proposals/image-21-rgmcclasstest.txt) | pharo-project/pharo |
| [Image 22 · Handle reflective links around suspended execution](../../scripts/pharo-bugs-site/site/proposals/image-22-reflectivityonstacktest.txt) | pharo-project/pharo |
| [Image 23 · Exercise drawing embedded anchors in Rubric](../../scripts/pharo-bugs-site/site/proposals/image-23-rubric-anchors.txt) | pharo-project/pharo |
| [Image 24 · Enable long-duration runner tests](../../scripts/pharo-bugs-site/site/proposals/image-24-runnerlongdurationtest.txt) | pharo-project/pharo |
| [Image 25 · Check layout propagation after rebuilding a superclass](../../scripts/pharo-bugs-site/site/proposals/image-25-sloterrorstest.txt) | pharo-project/pharo |
| [Image 26 · Run UnixResolver tests on macOS](../../scripts/pharo-bugs-site/site/proposals/image-26-platform-unix-resolver.txt) | pharo-project/pharo |
| [Image 27 · Restore the low-space watcher for tests and remove a stale dependency](../../scripts/pharo-bugs-site/site/proposals/image-27-defects-the-standard-runner-shows.txt) | pharo-project/pharo |
| [Image 28 · Update the executable example for tallyInstructions:](../../scripts/pharo-bugs-site/site/proposals/image-28-stale-executable-comment.txt) | pharo-project/pharo |
| [Image 29 · Handle a pending task during TaskIt worker shutdown](../../scripts/pharo-bugs-site/site/proposals/image-29-taskit-worker-pool-race.txt) | pharo-project/pharo |
| [Image 30 · Distinguish task completion order from callback order in tests](../../scripts/pharo-bugs-site/site/proposals/image-30-taskit-first-complete-tests.txt) | pharo-project/pharo |
| [Image 31 · Preserve comments when formatting code snippets](../../scripts/pharo-bugs-site/site/proposals/image-31-simple-formatter-comments.txt) | pharo-project/pharo |
| [Image 32 · Exercise skipped CodeImporter snippets](../../scripts/pharo-bugs-site/site/proposals/image-32-code-importer-snippets.txt) | pharo-project/pharo |
| [Image 33 · Review the removal order for object-specific metalinks](../../scripts/pharo-bugs-site/site/proposals/image-33-metalink-uninstall-order.txt) | pharo-project/pharo |
| [Image 34 · Compare process identities in TaskIt runner tests](../../scripts/pharo-bugs-site/site/proposals/image-34-taskit-newprocess-runner-tests.txt) | pharo-project/pharo |
| [Image 35 · Limit the Zinc buffered stream test guard to Pharo 7](../../scripts/pharo-bugs-site/site/proposals/image-35-znbuffered-build-guard.txt) | pharo-project/pharo |
| [Image 36 · Allow worker processes to terminate before SUnit cleanup](../../scripts/pharo-bugs-site/site/proposals/image-36-process-monitor-yield.txt) | pharo-project/pharo |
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
| [Package · alkalinan/pharo-openapi-generator](../../scripts/pharo-bugs-site/site/proposals/package-alkalinan-pharo-openapi-generator.txt) | The visitor test sends visit: to a mock that never dispatches to visitOpenAPI:, so it cannot check real traversal. |
| [Package · ba-st-dependencies/Teapot](../../scripts/pharo-bugs-site/site/proposals/package-ba-st-dependencies-teapot.txt) | The baseline’s Teapot-Tests rule for recent Pharo releases stops at Pharo 13. |
| [Package · ba-st/Buoy](../../scripts/pharo-bugs-site/site/proposals/package-ba-st-buoy.txt) | Buoy adds a global Symbol>>argumentCount extension just to check how many arguments a selector takes. |
| [Package · ba-st/Kepler](../../scripts/pharo-bugs-site/site/proposals/package-ba-st-kepler.txt) | Subscription sends argumentCount to a selector that may lack that extension. |
| [Package · ba-st/Launchpad](../../scripts/pharo-bugs-site/site/proposals/package-ba-st-launchpad.txt) | Launchpad uses subcommand and option methods removed in Pharo 14. |
| [Package · ba-st/Stardust](../../scripts/pharo-bugs-site/site/proposals/package-ba-st-stardust.txt) | Validating a creation selector depends on the optional argumentCount extension. |
| [Package · bouraqadi/PharoMisc](../../scripts/pharo-bugs-site/site/proposals/package-bouraqadi-pharomisc.txt) | Three baseline references point to the root of the pharo12 branch, above its Pharo sources. |
| [Package · chicoary/PharoWiki](../../scripts/pharo-bugs-site/site/proposals/package-chicoary-pharowiki.txt) | The repository advertises FileTree metadata for sources stored in Tonel format. |
| [Package · JavierLarre/pharo-test-analysis](../../scripts/pharo-bugs-site/site/proposals/package-javierlarre-pharo-test-analysis.txt) | The baseline omits a debugger dependency and refers to the wrong test package. |
| [Package · KendrickOrg/kendrick](../../scripts/pharo-bugs-site/site/proposals/package-kendrickorg-kendrick.txt) | Kendrick-Core does not declare all the packages it needs to load. |
| [Package · moosetechnology/Famix-Fortran](../../scripts/pharo-bugs-site/site/proposals/package-moosetechnology-famix-fortran.txt) | The Fortran UDT packages can load before their Fortran77 entities and generator. |
| [Package · NathanFrund/blenny](../../scripts/pharo-bugs-site/site/proposals/package-nathanfrund-blenny.txt) | The baseline closes the configuration block before the Tests and Datastar groups. |
| [Package · NathanFrund/Conduit](../../scripts/pharo-bugs-site/site/proposals/package-nathanfrund-conduit.txt) | The baseline asks for ConduitCore-Tests, but the package is named Conduit-Tests. |
| [Package · omarabedelkader/HeuristicCompletion-Benchmarks](../../scripts/pharo-bugs-site/site/proposals/package-omarabedelkader-heuristiccompletion-benchmarks.txt) | The baseline comments out the test dependency and omits the model package. |
| [Package · OpenSmock/Iconography](../../scripts/pharo-bugs-site/site/proposals/package-opensmock-iconography.txt) | Icon test cleanup can try to remove methods before the first export has created them. |
| [Package · pharo-cig/pharo-cig](../../scripts/pharo-bugs-site/site/proposals/package-pharo-cig-pharo-cig.txt) | The binding models libclang’s CXString as an external object, losing the flags that travel with its data pointer. |
| [Package · pharo-contributions/mutalk](../../scripts/pharo-bugs-site/site/proposals/package-pharo-contributions-mutalk.txt) | A deliberately recursive mutant can exhaust the heap before the fixture’s normal timeout. |
| [Package · pharo-graphics/Alexandrie](../../scripts/pharo-bugs-site/site/proposals/package-pharo-graphics-alexandrie.txt) | Fixture cleanup can free FreeType faces and their library while Cairo still refers to them. |
| [Package · reugalabf/OpenWeatherAPI4Pharo](../../scripts/pharo-bugs-site/site/proposals/package-reugalabf-openweatherapi4pharo.txt) | OpenWeatherMap tests use DatasetUtilities without declaring it in the baseline. |
| [Package · seandenigris/Pharo-Enhancements](../../scripts/pharo-bugs-site/site/proposals/package-seandenigris-pharo-enhancements.txt) | Lepiter detection looks up packages through the obsolete RPackageOrganizer class. |
| [Package · SmalltalkWeb/MyPrecious](../../scripts/pharo-bugs-site/site/proposals/package-smalltalkweb-myprecious.txt) | A short read after the peer disconnects can leave the receiver looping on a closed socket. |
| [Package · terryc321/Pharo-Advent-Of-Code](../../scripts/pharo-bugs-site/site/proposals/package-terryc321-pharo-advent-of-code.txt) | The baseline requests a single AdventOfCode package, but the repository splits the code by year. |
| [Package · unicompute/GemStone-Pharo-Bridge](../../scripts/pharo-bugs-site/site/proposals/package-unicompute-gemstone-pharo-bridge.txt) | The mock session cannot answer capability queries for native storage and materialization traversal. |
