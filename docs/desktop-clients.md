# Linux and Windows desktop previews

Use `iospharo` to open a Pharo 14 or 15 image. Start it without an argument
to reopen the last image, choose a local file, import an image ZIP or
download a fresh image. Use `iospharo-cli` to run an image command.

```sh
iospharo "/path to/Pharo.image"
iospharo-cli "/path to/Pharo.image" eval "6 * 7"
```

Only open images from trusted sources. A Smalltalk image runs code with
your user account's permissions. Keep the image, matching changes file
and sources together in a writable folder. Downloads and imports create a
new folder under Documents/Pharo. Opening an existing image works in place.
A second desktop process cannot write to the same image while the first
holds its sibling `.lock` file. The file stays on disk after the OS releases
the lock. Other VMs may use different locking conventions.

The GUI changes to the image directory and runs the image's interactive
Morphic session. Closing the window requests a normal Pharo quit, including
its save prompt. The CLI keeps the caller's working directory. Both use
the [same VM session](../src/desktop/Session.cpp). The Apple apps retain
their existing launchers. The diagnostic `test_load_image` target remains
available for development.

## Linux

Download the package for your CPU and `SHA256SUMS` from the
[Linux preview](https://github.com/avwohl/iospharo/releases/tag/linux-v0.2.0-preview1).
The packages target Debian 13, including 64-bit Raspberry Pi OS based on
Debian 13. Run these commands in the download directory.

```sh
package="iospharo_0.2.0-preview1_$(dpkg --print-architecture).deb"
grep -F "  $package" SHA256SUMS | sha256sum --check - && sudo apt install "./$package"
iospharo
```

Open an existing image or choose **Download Pharo 14** or **Download Pharo 15**.
The package leaves your images in your own folders. To enable VM startup and
scheduler diagnostics, set `PHARO_TRACE_VM=1` when starting either executable.

### Build and test a Linux package

Build from a recursive clone on Debian or Ubuntu. Use an amd64 host for
the x86-64 package and an arm64 host for ARM64, including 64-bit Raspberry
Pi OS. Both enable the native JIT. GTK 4 uses Wayland or X11.

```sh
git submodule update --init --recursive
sudo apt-get install build-essential cmake ninja-build pkg-config libffi-dev libsdl2-dev \
    libssl-dev libgtk-4-dev libcurl4-openssl-dev libminizip-dev dpkg-dev \
    desktop-file-utils python3 openssl curl ca-certificates libgit2-1.9
./packaging/linux/release.sh '0.2.0~preview1'
sudo apt install "./build/dist/iospharo_0.2.0~preview1_$(dpkg --print-architecture).deb"
```

Use your distribution's libgit2 package if its version differs from Debian 13.
The script runs native code generation, Sista IR and TLS tests. It extracts
the new package, checks JIT startup, Iceberg's Git library, CLI streams and image persistence,
then runs the desktop suites plus STON, BitBlt, object reference and directory
tests. For an offline run, pass the Pharo 14 and 15 image ZIPs as the second
and third arguments. The package and its checksum go in `build/dist`.

The [Linux packages workflow](../.github/workflows/linux-release.yml) runs
on native GitHub runners in Debian 13 containers. A manual run builds and
tests both packages. Pushing a tag of the form `linux-v0.2.0-preview1`
also publishes a GitHub prerelease after both packages pass. Debian uses
`~preview1` for the version so a later stable release sorts higher.

The package installs the two executables, a desktop entry and an optional
handler for `.image` files. Rebuild on the oldest distribution you plan to
support, since the package records library requirements from the build
system. For a headless build without GTK, run `./scripts/build-linux.sh`.

## Windows

Build separately in [MSYS2](https://www.msys2.org/docs/environments/).
Use CLANG64 on Intel or AMD and CLANGARM64 on Windows on Arm. Use current
packages on both machines. Each runtime needs native DLLs for its own CPU.

```sh
git submodule update --init --recursive
pacman -S --needed "$MINGW_PACKAGE_PREFIX"-{clang,llvm,llvm-tools,cmake,ninja,pkgconf,python,libffi,dlfcn,openssl,minizip,cairo,harfbuzz}
./scripts/build-windows.sh
```

The x64 runtime is in `build/win/runtime/x64`. It uses the x86-64 JIT.
The ARM64 runtime is in `build/win-arm64/runtime/arm64`. It runs natively
with the interpreter by default. For experimental ARM64 JIT checks use
`PHARO_JIT_ENABLED=1 BUILD_DIR=build/win-arm64-jit ./scripts/build-windows.sh`.
Keep that build separate until broader exception, GC and callback tests pass.

Copy the entire runtime folder to a Windows machine and launch
`iospharo.exe` from Explorer, or use `iospharo-cli.exe` from PowerShell.
[Staging](../packaging/windows/stage.py) follows native imports, includes
the graphics libraries that the image loads dynamically and adds a marker
for SDL2, which the VM implements internally. Use a normal Windows shell
for image tests so Pharo sees the Windows profile and temporary directory.

### One download for both Windows CPUs

Windows [selects the applicable architecture from an MSIX bundle](https://learn.microsoft.com/en-us/windows/apps/package-and-deploy/deploy-overview#architecture-considerations-x64-arm64).
Each executable has a single native architecture. [Arm64X](https://learn.microsoft.com/en-us/windows/arm/arm64x-pe)
addresses compatibility between ARM64 and Arm64EC on Windows on Arm.
The standalone x64 runtime is also useful on Windows 11 Arm when an
external FFI library only exists as an x64 DLL.

Place the two clean runtime folders under a single directory named
`build\runtime`, with `build\runtime\x64\iospharo.exe` and `build\runtime\arm64\iospharo.exe`.
On a machine with the Windows SDK, rehearse packaging in Windows PowerShell.

```powershell
.\packaging\windows\build-msixbundle.ps1 -Version 0.2.0.1 -Staging .\build\runtime
```

The unsigned bundle in `build/dist` is for inspection. Use the portable folders
for the first tests. The beta manifest declares the `.image` association and
the `iospharo-cli.exe` console alias. Keep its identity separate from any
Store submission. To package the x64 runtime with NSIS, run
`packaging\windows\build-installer.ps1 -NoSign`.

For an authorized beta, set `IOSPHARO_SIGNING_KIT` to the existing beta
signing kit directory containing `sign.ps1` and `IOSPHARO_PUBLISHER` to
the exact subject of the signing certificate. Keep credentials on the
signing host. Use a new four-part version for each release. Add `-Sign`
to [the bundle command](../packaging/windows/build-msixbundle.ps1) to sign
the outer bundle once, require verification and a timestamp, and record
the SHA-256 digest. The script refuses to overwrite an existing bundle.

## Checks before a beta

The [desktop workflow](../.github/workflows/desktop.yml) builds natively
on all four targets. [The smoke test](../scripts/test_desktop.py) uses
temporary copies of both stock images, verifies the VM architecture,
locking and subpixel rendering, then compiles a method, saves, reloads and
runs it. It exercises JIT semantics, WarpBlt, FFI and callback suites.
The test runtime includes the build's TestLibrary fixture. Leave this
fixture out of distributed packages. Use repeated `--archive` options for
offline tests with local image ZIPs.

For a beta, also run the full SUnit and package checks from
[test runs](test-runs.md). Test the installed app on both CPU families,
including the same signed Windows bundle on each. Verify shell launch,
file associations, Unicode paths and clipboard, input methods, multiple
resizes, save, cancel, discard and reopen. Check native FFI dependencies
and TLS without developer tools on PATH. Upgrade and uninstall with a
saved image outside the application folder and verify the edit survives.

## Preview verification on 17 December 2026

The [first native CI run](https://github.com/avwohl/iospharo/actions/runs/50036539396)
built Linux x86-64, Linux ARM64, Windows x64 and Windows ARM64 from the
same commit. Both images passed the save and reload check on each CPU.
Per image the four suites reported 45 passes and two skips on Linux, and
44 passes and three skips on Windows. The skips are excluded from the pass
counts. These checks cover a small subset of the full suite.

A Raspberry Pi 5 running 64-bit Debian 13 also ran the extracted ARM64
package. It opened both images on an isolated X11 display and downloaded
and opened Pharo 14 from the chooser. A separate Linux check used Weston
for Wayland. Windows 11 on Arm displayed both images using native ARM64
and emulated x64 runtimes. The Windows SDK built an unsigned bundle with
both architectures. Signing, installation and upgrade remain release checks.
