# pkg-jit-test — test the JIT against real third-party packages

The kernel SUnit suite under-covers real-world bytecode. This harness loads
third-party Pharo packages (parsers, serializers, numerics) and runs their test
suites + benchmark kernels on BOTH the custom JIT VM and stock Cog, to find JIT
correctness bugs and measure speed vs Cog.

See `docs/jit-test-packages.md` for the original ranking, load expressions, the
measured results, and the bugs found so far.

## Repeat one package run

Use a clean Pharo image. Keep the sources file for that image beside it.
Use a separate output directory for each package to isolate the Git clones.

1. Set `BASE_IMAGE` to the full path of the image.
2. Set `OURS` and `COG` to the paths of the two VM executables.
3. Set `PKG_X86` to the Intel VM path for a third run.
4. Run the commands from the root of this repository.

```bash
export BASE_IMAGE OURS COG PKG_X86
row=71
out="$PWD/work/soogle/$row"
scripts/vmrun.sh pkgs --redo "$out" "$row" "$row" "$OURS" "$COG"
scripts/vmrun.sh status
python3 scripts/pkg-jit-test/row-state.py "$out" "$row" "$row"
```

Use `--redo` after a change to a dependency, branch, or load script.
Use `--reuse` to test changes in `fixes/` with the saved image.
Keep the repositories in the output directory with that image.
The runner repeats the load if a local clone is missing or a patch
is newer than the image.
Set `PKG_PHARO_MAJOR` if the image name and the sources do not identify
the Pharo version. See `image-branches.tsv` for the upstream branches.

With `PKG_X86`, the runner also prints the Intel totals and exit code.
The `different` count compares Cog with the ARM64 VM. The `clean` flag
checks all requested VMs. See `res/<label>.arch.diff` for Intel differences.

### Check all open cases

Put each package result in the same `res` directory. Use the file names
that the runner creates. Run the check from the repository root.

```bash
python3 scripts/pkg-jit-test/recheck.py docs/results/soogle-open-2026-12-26.tsv "$out/res" > "$out/recheck.tsv"
```

The check uses the original ARM64 counts. It needs all three VM results.
It returns status 1 if a case still fails, reports an error or skips.
If a run is incomplete or the number of parameters changes, the check
stops before it writes a report. Check the log for the test name.

### Run the five live OpenAI tests on macOS

By default, the tests cannot reach external services. This optional check
makes six billable OpenAI Responses API requests per VM. It uses
`gpt-6-astra` because the upstream tests specify that model.

1. Complete the package run for row 176. Set `out` to its output directory
   and `COG` to the full path of the Cog executable. Keep the image,
   changes and sources files together.
2. Set `key_file` to the path of the OpenAI API key file under `$HOME/.ssh`.
   Keep the key itself out of shell commands and environment variables.
   The test service reads it from standard input. The VM sandbox blocks
   access to that directory and limits connections to the local service.
3. Use a new output directory for the live results. Run one VM at a time.

```bash
image="$out/img/kasperosterbye-pharoaiactions.image"
live=$(mktemp -d "$out/openai.XXXXXX")
for vm in ours cog x86; do
    bin="$vm"
    if [ "$vm" = cog ]; then bin="$COG"; fi
    env -i PATH=/opt/homebrew/bin:/usr/bin:/bin python3 -I -S \
        scripts/pkg-jit-test/openai_live.py "$bin" "$image" "$live/$vm" < "$key_file" || break
done
scripts/vmrun.sh status
```

4. Check that all three runs finished. Set `results` to the directory
   with the full set of package results from the previous section.
   Combine the results. The check still requires all original cases.

```bash
python3 scripts/pkg-jit-test/recheck.py docs/results/soogle-open-2026-12-26.tsv \
    "$results" --openai "$live" > "$live/recheck.tsv"
```

### Test resources

* The instrumentation tests run FuzzyMatcher under two profilers.
  Pharo 15 removed FuzzyMatcher in commit `6098e903`. If the package is
  missing, the runner loads it from the Pharo 14 branch. The source and
  tests there matched the last revision in Pharo 15 on December 26, 2026.
* For Pillar, put `latexmk` and the TeX tools on `PATH`. Install the fonts
  and packages for the slides. These include `sourcesans`, `textpos`,
  `wasy` and `wasysym`.
* For P3, put `postgres` and `initdb` on `PATH`. For RediStick, put
  `redis-server` on `PATH`. The runner starts an empty database on the
  loopback interface. It stops the server after the run.
  **RediStick clears its database.** Use `PKG_REDIS_TEST_URL` or
  `PKG_P3_TEST_URL` only for a disposable test database.
* For Coypu on macOS, install the Xcode command line tools. The runner
  creates a temporary MIDI connection and uses the library from Pharo Sound.
  Set `PKG_PORTMIDI_LIBRARY` to use a different library.
* For Teapot, put `openssl` on `PATH`. The local HTTPS test uses a
  temporary PEM file. The macOS VM must support a server identity in
  that format. The runner does not install the certificate in Keychain.
* For ACP, install the dependencies of the TypeScript SDK in a local clone.
  Set `PKG_ACP_AGENT` to the full path of its `src/examples/agent.ts`.
  Check that the local `tsx` command can start the example agent.
* For the macOS keyring test, use a temporary `pass` store and a temporary
  GnuPG home. Put a wrapper for `pass` on `PATH` that sets both locations.
  Set `PKG_TEST_PASS=1` only for that environment.
* For the BioSmalltalk and JSLink subprocess tests, set `PKG_GT_LIBS` to a
  directory with [libProcess.dylib](https://github.com/feenkcom/libprocess/releases)
  and [libBoxer.dylib](https://github.com/feenkcom/libboxer/releases).
  For both JITs on macOS, use `lipo -create` to combine the ARM64 and
  Intel versions of each library. For BioSmalltalk, put `cutadapt` on
  `PATH`. If it is absent, the runner installs it in a virtual environment
  in the output directory.
* For CodeParadise, put Node.js on `PATH`. The runner downloads CP-Node
  and installs Python websockets in the output directory. To use local
  copies, set `PKG_CP_NODE` to the CP-Node directory. Set `PKG_CP_PYTHON`
  to a Python executable with websockets 14 or later. Each Pharo VM writes
  its test messages and stops. The client runs the messages on loopback.
  SUnit checks the replies after the client stops.
* For Iceberg, the runner downloads ten public repositories with Git.
  Set `PKG_ICE_FIXTURES` to a directory with those bare repositories to
  reuse them. The local transfer tests do not need SSH credentials.
* PAM needs an audio output device. Its formant tests can play a
  short vowel. The runner creates ten silent WAV files for the number
  sampler. It uses the Intel libraries from the Phausto checkout for
  the Intel JIT on macOS. Install Clang and `unzip` for that run.
  The runner builds a small library that reports no default audio
  input. PortAudio still handles playback. The check affects only
  the test process.
* For JSLink, put Node.js and npm on `PATH`. The runner installs the server modules
  in a private directory. Set `PKG_JS_MODULES` to a prepared `node_modules`
  directory to reuse those dependencies.
* For ArchC, set `PKG_Z3_LIBRARY` to the full path of the Z3 library.
  For both Mac architectures, use a universal build of `libz3.dylib`.
  Run `get-pdls.sh` in the ArchC repository. Set `PKG_ARCHC_PDL_DIR` to
  the full path of the `pdl` directory. The runner loads the Z3, collection
  and PreSmalltalks packages. The full dependency also replaces the
  Smalltalk parser.
* For PharoAIActions on macOS, put `lynx` and `yt-dlp` on `PATH`.
  The local HTTP server supplies web pages and a Gemini permission error.
  It returns HTTP 403 only for the expected video request without credentials.
  The test checks the episode and the response parser offline. It does
  not check access to the video on Gemini. The runner saves public captions before
  it starts the tests. Set `PKG_CAPTIONS_DIR`
  to reuse a directory with `jrP7buPo2yA.en-orig.vtt`.
  To test the local model, start Ollama with cloud access off and
  load `llama3.2`. Set `PKG_OLLAMA_PORT` to its local port. The original
  experiments use this model. If you omit the port, these tests report
  errors. The network sandbox permits only the local HTTP server and the
  specified local model server. The runner blocks credential requests.
  Tests that require an external account still report errors.
* SeekerDebugger loads the Java and Smalltalk entities from Famix.
  The example uses the class extension from ClassNameAnalyser in
  `CNBModels`. For Pharo 15, the runner updates the class names in
  the local Seeker copy. It checks the load command and the patches
  before it reuses a saved image.
* GitProjectHealth uses `fixtures/gitlab-churn.json` for the public
  [test project](https://gitlab.com/evref-bl/test-code-churn). The fixture
  contains project data, commit history, file changes and a merge request.
  It uses a placeholder email address. A missing route fails the test.
  The importer tests do not send requests to GitLab.
* Jadeite can change projects as `SystemUser`. Configure an isolated
  GemStone server for these tests. Set `PKG_DISPOSABLE_GEMSTONE=1`
  only after you verify that Jadeite uses that server.
* PharoLink starts a second VM to test a lost connection. The runner
  reports a setup error for that suite to keep one test VM at a time.

Check the results with `row-state.py`. The summary state `ok` indicates
that the test batches finished. Check the exit codes and individual test
outcomes before you count a package as clean.

## Pharo 15 package compatibility

The runner applies package patches to a disposable clone.
After the package loads, it applies the files in `fixes/` to the test image. A package
loaded directly from GitHub does not pick up these changes.

* **CIG** passes `CXString` by value. libclang reads the second field to
  decide whether to release a buffer. The old single-pointer declaration
  lost that field on return and supplied an arbitrary value on disposal.
  The patch applies to pharo-cig revision `e714f8fd`. Reload the package
  into a fresh image to rebuild the callouts. The importer also reuses
  the node of a forward-declared class template when it reaches the
  definition in a second header.
* **GemStone Bridge** uses a mock session as its own server interface.
  Its two native traversal reports now come from the mock. Without those
  methods login recursed through the session and exhausted old space.
* **Alexandrie** resets its FreeType test resource between cases. The
  resource now drops its references and leaves cleanup to the existing
  automatic release mechanism. Explicitly freeing the library during
  teardown invalidated faces still referenced by Cairo. For pixel
  comparisons, run both VMs with the same Cairo, FreeType and HarfBuzz
  builds. Different Cairo versions can produce different reference pixels.
* **MuTalk** checks the same three filters, with a 250 ms cutoff between
  a no-op and a 500 ms wait. **MyPrecious** keeps two concurrent requests
  and checks both replies. Its response deadline is two seconds and its
  semaphore deadline is three seconds. These are test fixture changes.
  They do not change the JIT or the production transport timeouts.

When testing x86-64 on Apple silicon, check the architectures of the
libraries that Pharo locates. This includes `libharfbuzz.0.dylib` for
Alexandrie and `libclang.dylib` for CIG. A library with the correct
architecture beside the executable can satisfy a lookup when the host
path points to an ARM64-only library. Keep libclang's dependencies
accessible relative to the library. The universal copy in the Android
NDK was usable through a symlink in the Intel build directory.

Five CIG tests import the real GNU C++ `<array>` header. The upstream
configuration assumes a Linux installation under `/usr/include/c++`.
On macOS with Homebrew GCC 14 installed, export the following before
preparing the package image. Use a physical path so the expected
filename matches the absolute path returned by libclang.

```sh
export PKG_CIG_CXX_INCLUDE="$(cd "$(brew --prefix gcc@14)/include/c++/14" && pwd -P)"
export PKG_CIG_SDKROOT="$(xcrun --show-sdk-path)"
```

The package fix reads these paths at prep time. It checks the absolute
filename and the result of resolving `array` by name. Keep the header
tree and SDK available to all VMs that run the prepared image. Cold
translation can exceed the ten-second SUnit default, especially under
Rosetta. The verification run used `SUNIT_TIMEOUT_MULT=12`.

## The 200-package sweep

`packages-200.tsv` is a manifest of **200 maintained Pharo packages with tests**
(mined from the soogle index — see `soogle-mining/` for provenance, and
`docs/jit-test-packages-200.md` for the human-readable list + funnel). Columns
include the verified Metacello `load_expr`, the SUnit `test_prefix`, a `test_path`
(`sunit` headless or `gui` via `pharo-headless-test`), and a headless-load risk.

Drive the whole sweep (resumable) with `run-manifest.sh` — per package it has the
stock Cog VM Metacello-load+save a clean image, then runs the suite on both VMs
and records load status + JIT-only failures:

```
PHARO=/tmp/h3/pharo BASE_IMAGE=/tmp/h3/Pharo.image \
  CUSTOM_VM=$PWD/build/rel/test_load_image \
  scripts/pkg-jit-test/run-manifest.sh        # writes /tmp/pkg200/summary.tsv
```

Best run on the AWS build box (16 vCPU) as a long backgrounded job — the
keep-alive lease keeps the box up while a Claude drives it. The 27 `gui` packages
(Spec/Bloc/Roassal/Morphic/…) get the `pharo-headless-test` fake-GUI prelude
automatically.

## Runner output and log reading

The test code writes to stdout without a newline at the end. The runner line
can then follow other output on the same line, for example
`Resources SetUpRESULT pass=34 ...`. Our VM also echoes the image stdout with
the prefix `[IMAGE] `, and some output has CR line endings. Therefore:

- The runner prints a newline before each CLASSES, RUN, FAIL, ERR, TIMEOUT
  and RESULT line.
- The scripts do not use `grep '^RESULT'`. They use the functions in
  `lib-extract.sh`. Each function changes CR to LF, finds the line text
  with `grep -aoE` anywhere in a line, removes duplicates, and sorts with
  `LC_ALL=C`. Sort both inputs the same way before you use `comm`.
- The runner prints `RUN Class>>selector` before each test. The runner counts a test that sends
  `halt` as an ERR, because Halt is not an Error.
- When a VM gives no RESULT line, the summary shows
  `NO-RESULT last-RUN=Class>>selector exit=N`. The last RUN line is the test
  that was running when the run ended. The exit status is 124 for a timeout,
  137 for a kill (often the OOM killer) and 139 for SIGSEGV.
- `summary.tsv` has the columns `label load cog_RESULT jit_RESULT
  jit_only_fails cog_exit jit_exit`.

## Fake-GUI prelude

For `gui` packages the driver sets the env var `PKG_PRELUDE` to the path of
`setup_fake_gui.st`. The runner files the prelude in itself. Do not put the
prelude text before the runner text: Pharo 14 rejects a temp declaration that
follows a statement. If `PKG_PRELUDE` names a file that does not exist, the
runner prints `PRELUDE-MISSING <path>` and exits with a failure status.

## Load step

`run-manifest.sh` runs each package load in a scratch working directory
(`$OUT/loadwd-<label>`), and removes the directory after the load. A package
load can write files to the current directory. The load log ends with a line
`[load exit=N]`, so a load that ends with no error message still has a cause.

## Why this exists

Stock Cog loads the packages through Metacello and saves the image.
Each VM runs the loaded `TestCase` subclasses from a copy of that image.
Repeat a difference before you attribute it to the VM.
Test order, external services and timing can affect the results.

## Files

```
bench_spectrum.st     cross-VM speed spectrum (int/float/recursion/sends/
                      collections/alloc/strings) — emits `BENCH <name> <ms>` lines
run_pkg_tests.st      generic SUnit runner: runs every non-abstract TestCase
                      whose package name starts with a prefix in PKG_PREFIXES
                      (or /tmp/pkg_prefixes.txt); emits RUN lines, a RESULT line
                      and FAIL/ERR/TIMEOUT detail lines
run-pkg-jit-test.sh   driver: runs a loaded image on both VMs, diffs failures
run-manifest.sh       driver: loads and tests the packages in a manifest
run-sweep-parallel.sh driver: runs run-manifest.sh in N workers
lib-extract.sh        shell functions that read the runner lines out of a VM log
load_*.st             Metacello load scripts (run on stock pharo, eval --save)
results/              captured benchmark logs
```

## Workflow

1. Get a stock Pharo image (13.1 or 14.0) + `pharo` launcher (e.g. `curl get.pharo.org/64/140+vm | bash`; use 130 for Pharo 13.1).
2. Load a package on the stock VM and save:
   ```
   cp Pharo.image polymath.image
   pharo polymath.image eval --save "$(cat load_polymath.st)"
   ```
   (or use the raw Metacello expression from `docs/jit-test-packages.md`)
3. Run the suite on both VMs and diff:
   ```
   PHARO=./pharo CUSTOM_VM=../../build/rel/test_load_image \
     ./run-pkg-jit-test.sh ./polymath.image polymath Math-Tests
   ```
   Output: each VM's `RESULT pass=.. fail=.. err=..` line, then the JIT-only
   failures (candidate JIT regressions) and Cog-only failures (baseline).

4. Confirm a JIT-only failure is really JIT (not a VM-core or image issue) by
   re-running it with `PHARO_NO_JIT=1`; if it then passes, it is a JIT codegen
   bug. If it still fails, it is a VM-core defect (compare against Cog).
   For timing-sensitive failures, re-run under `PHARO_DET_SCHED=1` first.

## Speed

```
PHARO=./pharo ./run-pkg-jit-test.sh ...   # correctness
# speed: run bench_spectrum.st on both VMs and compare BENCH lines
pharo polymath.image eval "$(cat bench_spectrum.st)"                       # Cog
PHARO_MAX_STEPS=2000000000000 ../../build/rel/test_load_image polymath.image \
  eval "$(cat bench_spectrum.st)"                                         # custom JIT
```

For timing tests, use the Release binary in `build/rel/test_load_image`.
