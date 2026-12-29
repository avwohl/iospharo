# Graphics package testing

A queue of large Smalltalk graphics packages used to stress the VM
beyond the kernel SUnit classes.  Each package is loaded into a fresh
Pharo image via stock-Cog Metacello, snapshotted, then re-run on our
VM with the existing `run_sunit_tests.st` harness — so the same fork /
timeout / classifier infrastructure used for kernel tests applies.

## Why these packages

The 4-class / 20-class curated SUnit runs exercise collections,
strings, contexts, and blocks but barely touch the graphics stack
(BitBlt, Form, Athens canvas, font rendering, OSWindow).  Real Pharo
apps spend most of their cycles there, so getting these suites green
is a much better proxy for "VM is production-ready" than 99.6% on
StringTest.

## Queue (ordered by ratio of bug-isolation to setup cost)

1. **Roassal3** — visualization engine.  Pharo 13 ships it
   preinstalled: 99 test classes, 879 tests (RS-prefixed).  No
   Metacello required.  Headless-friendly: tests render `RSCanvas` to
   `Form`, we can PNG-dump for visual diff.

       "Already in Pharo.image — list:"
       (Smalltalk globals values select: [:c |
         c isClass and: [(c inheritsFrom: TestCase) and: [c name beginsWith: 'RS']]])

2. **Spec2** — Pharo's UI presenter framework.  Preinstalled: 204
   test classes, 3505 tests (Sp-prefixed).  Largest preinstalled UI
   surface.  Reuses `setup_fake_gui.st` shims for `openWithSpec`.

3. **Athens** — vector-graphics layer (canvas, paint, path, transform).
   ~300 tests, very focused.  Best for isolating canvas/transform/path
   bugs from the viz layer above.  Loaded transitively by Roassal3, so
   if Roassal3 surfaces Athens failures, run this in isolation.

       Metacello new
         baseline: 'Athens';
         repository: 'github://pharo-graphics/Athens/src';
         load.

4. **Bloc** — newer graphics framework (replacement for Morphic).
   ~1-2 K tests.  Lower-level than Roassal3 — surfaces VM bugs in
   `Form bitsPerPixel:`, BitBlt blits, glyph layout that the
   higher-level viz suite may mask.

       Metacello new
         baseline: 'Bloc';
         repository: 'github://pharo-graphics/Bloc:dev/src';
         load.

5. **PolyMath** — numerical computing + Roassal3 plotting.  ~1 K tests.
   Stresses FP arithmetic alongside rendering — useful angle on the
   `Float>>cos` JIT skip (commit `5c870c75`) and any other FP
   regressions.

       Metacello new
         baseline: 'PolyMath';
         repository: 'github://PolyMathOrg/PolyMath:dev/src';
         load.

## Workflow per package

For **preinstalled** packages (Roassal3, Spec2), reuse the existing
`Pharo-ws.image` (already has `SUnitRunner` + `setup_fake_gui.st`
applied) and just swap the class-name filter file.  Building a
separate Pharo-<pkg>.image from a clean Pharo.image with WorldMorph
init enabled triggers a BitBlt SIGSEGV in `bitBltField + 304` during
graphics-startup before SUnitRunner can fire (see "Known issues"
below).

    # Preinstalled-package workflow:
    cp /tmp/<pkg>_test_classes.txt /tmp/sunit_class_names.txt
    rm -f /tmp/sunit_test_results.txt /tmp/sunit_test_detail.txt
    ./build/rel/test_load_image /tmp/harness/Pharo-ws.image

For **Metacello-loaded** packages (Athens, Bloc, PolyMath):

    # 1. Fresh image
    cd /tmp/harness && cp Pharo.image Pharo-<pkg>.image \
                       && cp Pharo.changes Pharo-<pkg>.changes

    # 2. Install via stock Cog (Metacello needs network + stable VM)
    timeout 600 /tmp/harness/pharo /tmp/harness/Pharo-<pkg>.image eval --save \
      "Metacello new baseline: 'Athens'; \
        repository: 'github://pharo-graphics/Athens/src'; load"

    # 3. Install runner + GUI shims
    /tmp/harness/pharo /tmp/harness/Pharo-<pkg>.image eval --save \
      "'$PWD/scripts/pharo-headless-test/setup_fake_gui.st' asFileReference fileIn.
       '$PWD/scripts/pharo-headless-test/run_sunit_tests.st' asFileReference fileIn"

    # 4. List the package's test classes for the runner's filter
    /tmp/harness/pharo /tmp/harness/Pharo-roassal.image eval --save \
      "FileLocator imageDirectory / 'sunit_class_names.txt' writeStreamDo: [:s |
         ((RPackage organizer packages select: [:p | p name beginsWith: 'Roassal']) \
            flatCollect: [:p | p definedClasses select: [:c | c inheritsFrom: TestCase]]) \
              asSortedCollection do: [:c | s nextPutAll: c name; lf]]"
    cp /tmp/harness/sunit_class_names.txt /tmp/

    # 5. Run on our VM
    rm -f /tmp/sunit_test_results.txt /tmp/sunit_test_detail.txt
    ./build/rel/test_load_image /tmp/harness/Pharo-roassal.image

    # 6. Baseline on stock Cog (separate image — graphics packages tend
    #    to have version drift between VMs)
    timeout 1800 /tmp/harness/pharo /tmp/harness/Pharo-roassal-cog.image eval \
      "'$PWD/scripts/pharo-headless-test/run_sunit_cog.st' asFileReference fileIn"

    # 7. Diff
    scripts/classify-sunit.py cog.txt ours.txt > docs/results-roassal3.md

## Headless graphics gotchas

* `OSWindow` / `OSSDL2Driver` — Roassal3 tests open windows by default.
  Our VM has SDL2 stubs (commit see CLAUDE.md "GUI verified working
  2026-02-24"), but stock Cog still wants a real display.  Run stock
  with `-headless` flag where supported, or patch
  `Smalltalk session>>isInteractiveGraphic` to `^ false` during
  Metacello load.
* Tests that depend on `World` or `currentHand` — `setup_fake_gui.st`
  already installs the shims needed for Spec tests; reuse it here.
* PNG capture: `RSCanvas asForm` → `PNGReadWriter putForm: f onStream: s`
  is the canonical path.  Save under
  `/tmp/sunit_graphics/<TestClass>_<selector>.png`.
* Athens-Cairo backend is C plugin — our VM doesn't load Cairo, so
  Roassal3 will fall back to the Athens-Morphic backend.  That's fine
  for testing, but pixel-diff against stock Cog (which uses Cairo) will
  show benign anti-aliasing differences — compare by structural
  similarity (SSIM) not exact bytes.

## Known issues

* **`bitBltField + 304` SIGSEGV on fresh-image WorldMorph startup** —
  a Roassal-only image with `WorldMorph class>>startUp:` re-enabled
  crashes in our `bitBltField` C helper with `x19 = 0x8867...`
  (clearly a garbage pointer).  Workaround: run on the
  `Pharo-ws.image` snapshot that already has the kernel runner
  installed but never opened a world.  Root cause TBD — likely a
  `BitBlt class>>copyBits` overload our VM mis-dispatches when the
  destination form is the live display surface.
* **Metacello `Character>>bitShift:` regression** — **FIXED**
  2026-05-28 via `scripts/patches/character_numeric_coercion.st`.
  Adds `Character>>{bitShift,bitAnd,bitOr,bitXor}:` and
  `adaptTo{Integer,Float,Number}:andSend:`.  See
  `docs/image_issues.md`.  PolyMath now installs cleanly (309
  classes).

## Status

Queue tracked in TaskList:

       task  package      classes  tests   preinstalled  status
       #4    Roassal3     99       879     yes           done — 32 PASS / 3 ERROR / 0 FAIL, then SIGSEGV at test 35
       #9    Spec2        204      3505    yes           done — 363 PASS / 19 FAIL / 318 ERROR / 2 TIMEOUT at 716/3505 (wall-cap)
       #5    Athens       8        ~64     yes           in progress (queue)
       #13   Cairo        2        ~16     yes           queued (bundled)
       #13   Color/Form   3        ~50     yes           queued (bundled)
       #13   Morph        5        ~40     yes           queued (bundled)
       #6    Bloc         0        0       no            deleted — not preinstalled (was substring false-match)
       #12   Plot/Chart   —        —       n/a           deleted — RS-subset of Roassal3 task #4
       #7    PolyMath     101      ~3500   no, Metacello yes   done — 11 PASS then primitiveFloatAdd SIGSEGV
       #8    Render       —        —       —             pending (cross-cutting)

All preinstalled-package class lists are pre-extracted to
`/tmp/<pkg>_test_classes.txt`.

Results land in `docs/results-<package>.md` (one per package, same
shape as `docs/test-results.md` for kernel SUnit).

## Colour fidelity: what counts as a defect, and what does not

Carried over from the `main` branch on 2026-08-17. This is the methodology that
turned "seven colour-fidelity gaps" into zero defects, and it is the reason
`scripts/test_bitblt_depth_matrix.st` asserts what it does.

The trap: comparing `Form>>colorAt:` against BitBlt's own conversion. `colorAt:`
scales a 5-bit component by /31; a depth change zero-fills it to `n<<3`. Both are
right in their own terms and they disagree by construction, so any test that
mixes them reports failures on a perfectly correct VM. Compare pixel VALUES, and
put both sides through the same machinery.

Three properties of the reference algorithm that look like bugs and are not:

  - **Widening 5 bits to 8 zero-fills.** 31 becomes 248, not 255, so a 16->32
    conversion returns 0.9717 rather than 1.0. That is `rgbMap16To32:`, and it is
    what `rgbMap:from:to:` means by "Expand to more bits by zero-fill". The golden
    PNGs in the image agree: they carry an `sBIT` chunk of `5 5 5 1` declaring the
    low three bits padding, and their red channel is 248.
  - **Black at 16bpp is pixel value 1, not 0.** Zero means transparent, so
    `mapPixel:flags:` refuses to let a visible colour reduce to it. Widening that
    1 gives blue = 8, so black round-trips as (0, 0, 0.031). Also correct.
  - **Five bits cannot hold 0.5.** `Color gray` quantises to 16/31 = 0.516, not
    15/31 = 0.484. That is image-side rounding in `Color>>pixelValueForDepth:`,
    not VM behaviour at all.

Two layout facts, each established by writing known values through
`pixelValueAt:put:` and reading the raw `bits` rather than by reading code:

  - Depth 8 is MSB-first within each 32-bit word: 1..8 gives `16r01020304
    16r05060708`.
  - Depth 16 is too: 1..4 gives `16r00010002 16r00030004`.

The pre-existing `16->16` handler treats its bits as a little-endian `uint16`
array, which disagrees with both. It survives only because it reads and writes
with the same wrong convention, so the error cancels. Nothing cross-depth can
rely on that — and the same cancellation is exactly why the negated-depth tests
missed the raw-order bug fixed on 2026-08-17. When a test writes and reads
through the same path, it cannot see an error that path makes symmetrically.
