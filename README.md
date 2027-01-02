# iospharo

A Pharo Smalltalk VM written in C++ for iOS, macOS, Linux and Windows.

## Overview

iospharo runs standard Pharo 13 and Pharo 14 images on iOS devices and on
the Mac (through Catalyst).  It is a new implementation, not a port of the
Cog VM.  It has an interpreter and a JIT compiler for the Sista V1 bytecode
set, FFI with callbacks, and the standard VM plugins.

**Note:** Pharo 12 and earlier use a different class table layout.  The VM
does not support them.

## Status

- Of the 438 open package cases from December 26, 433 now pass on each
  VM. The [December 28 report](docs/soogle-repairs-2026-12-28.md)
  covers the five live OpenAI tests, two errors and three platform skips.
- The [28 December 2026 review](docs/upstream/review-2026-12-28.md)
  covers Pharo 15, the latest upstream changes and the local fixes.
- [Linux and Windows desktop previews](docs/desktop-clients.md) run Pharo
  14 and 15 on x86-64 and ARM64. The results below predate the desktop ports.
- The full Pharo 14 SUnit suite (2154 classes, 28412 tests): 28198 pass
  and 219 skip.  Pharo 13 (2047 classes, 28077 tests): 27930 pass and 182
  skip.  The tests that do not pass are a live network query and
  timing-dependent tests (docs/WIP.md).
- Package tests on Pharo 14 (200 packages, 151 load, 144 give a result on
  the two VMs): 37637 passes, against 37634 on the Cog VM.  The remaining
  differences are package defects and races (docs/WIP.md).
- Speed: about the same as Cog on large programs.  See
  [docs/benchmarking.md](docs/benchmarking.md).
- GUI: Metal rendering, menus, touch-to-mouse events, hardware keyboard,
  and an image library.

## Install from the App Store

Available for iPad, iPhone, and Mac:

[Download on the App Store](https://apps.apple.com/us/app/pharosmalltalk/id6759073615)

**Requirements:**
- iPad (5th gen / 2017 or newer) or iPhone (6s / 2015 or newer) or Mac (Apple Silicon or Intel)
- iOS / iPadOS 15.0 or later, macOS 14.0 or later
- ~150 MB free storage (app + image + sources)

Pharo images are downloaded in-app (no separate download needed).

## Beta Testing (TestFlight)

There may be a newer pre-release version available via TestFlight:

1. Install **TestFlight** from the App Store (free, ~30 MB)
2. Open this invite link on your iPad or iPhone: [Join the Beta](https://testflight.apple.com/join/kGmPQFr9)
3. Tap "Accept" then "Install" — the app appears on your home screen

TestFlight builds expire after 90 days but auto-update when new builds
are published.

## Install on Linux

The [Linux preview](https://github.com/avwohl/iospharo/releases/tag/linux-v0.2.0-preview1)
includes the GTK desktop, the command-line VM and the native JIT. Choose
`arm64` for 64-bit Raspberry Pi OS or `amd64` for an Intel or AMD PC.
See [Linux installation and testing](docs/desktop-clients.md#linux) for details.

## Build

The full build (xcframeworks, third-party libraries, the app) is in
[docs/building.md](docs/building.md).  When steps 1 and 2 there are done,
this builds a command-line VM for the Mac:

```
cmake -B build/rel -DCMAKE_BUILD_TYPE=Release
cmake --build build/rel
./build/rel/test_load_image /path/to/Pharo.image
```

## Documentation

- [docs/building.md](docs/building.md): prerequisites and build steps
- [docs/architecture.md](docs/architecture.md): project structure,
  architecture, configuration
- [docs/benchmarking.md](docs/benchmarking.md): benchmarks against Cog
- [docs/WIP.md](docs/WIP.md): the current state of the work
- [docs/test-runs.md](docs/test-runs.md): how to run tests, sweeps and the package run
- [docs/deferred.md](docs/deferred.md): known gaps and deferred work
- [docs/vm-compat-bugs.md](docs/vm-compat-bugs.md): VM defects, open and
  fixed
- [docs/sdl2-stubs.md](docs/sdl2-stubs.md): the SDL2 stub layer and its rules
- [docs/pinned-forwarders.md](docs/pinned-forwarders.md): forwarders that a pin leaves in object slots
- [docs/image_issues.md](docs/image_issues.md): Pharo image defects
- [docs/sdl3.md](docs/sdl3.md): the SDL3 library for the PharoSDL3 package
- [docs/credits.md](docs/credits.md): credits and acknowledgements

## Related

- **[pharo-headless-test](https://github.com/avwohl/pharo-headless-test)** —
  Run the full Pharo SUnit test suite headless with a fake GUI (click menus,
  press buttons, take screenshots — no display needed). Extracted from this
  project but works with any Spur VM. Included here as a submodule at
  `scripts/pharo-headless-test/`.

## License

MIT — see [LICENSE](LICENSE) and [THIRD_PARTY_LICENSES](THIRD_PARTY_LICENSES).

## Credits

This VM uses the architecture of the Pharo and Squeak projects and many
open-source libraries.  See [docs/credits.md](docs/credits.md).
