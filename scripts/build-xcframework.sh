#!/bin/bash
# Build PharoVMCore.xcframework for iOS Device, Mac Catalyst, and iOS Simulator
#
# Builds arm64 and x86_64 slices for Mac Catalyst and iOS Simulator,
# then combines them with lipo into universal binaries.
#
# Uses cmake with Ninja generator (not Xcode) because cmake -G Xcode spawns
# xcodebuild for compiler identification which hangs in sandboxed environments.
# Cross-compilation uses CMAKE_SYSTEM_NAME=iOS with FORCE_XCFRAMEWORK_PLATFORM
# to select the correct xcframework slice for each platform's dependencies.
set -e

# Ensure Homebrew tools (cmake, ninja) are in PATH when run from Xcode build phases
export PATH="/opt/homebrew/bin:/usr/local/bin:$PATH"

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_DIR="$(dirname "$SCRIPT_DIR")"
cd "$PROJECT_DIR"

BUILD_BASE="$PROJECT_DIR/build/xcframework"
XCFRAMEWORK_OUTPUT="$PROJECT_DIR/build/Frameworks/PharoVMCore.xcframework"

XCFRAMEWORK_TMP="$PROJECT_DIR/build/Frameworks/PharoVMCore-tmp.xcframework"

echo "=== Building PharoVMCore.xcframework (iOS Device + Mac Catalyst + iOS Simulator) ==="

# asmjit Mac Catalyst fix is now baked into the submodule pin
# (avwohl/asmjit:iospharo-catalyst, commit 1ce3ea65 — moves
# <libkern/OSCacheControl.h> out of the TARGET_OS_OSX guard).
# `git submodule update --init` checks out the patched commit, so
# no in-place patching needed.  The Workaround block that used to
# live here was removed 2026-05-17.

# Clean previous build intermediates (but keep existing xcframework until new one is ready)
rm -rf "$BUILD_BASE"
rm -rf "$XCFRAMEWORK_TMP"
mkdir -p "$BUILD_BASE"
mkdir -p "$PROJECT_DIR/build/Frameworks"

# Helper: configure, build, and find the output library
build_slice() {
    local slice_name="$1"
    local xcfw_platform="$2"
    local sdk="$3"
    local arch="$4"
    local extra_cflags="$5"

    echo ""
    echo "=== Building for $slice_name ($arch) ==="

    local sdkpath
    sdkpath=$(xcrun --sdk "$sdk" --show-sdk-path)
    local cc
    cc=$(xcrun --sdk "$sdk" -f clang)
    local cxx
    cxx=$(xcrun --sdk "$sdk" -f clang++)
    local builddir="$BUILD_BASE/$slice_name"

    local cflags="-arch $arch -isysroot $sdkpath $extra_cflags -O2"

    mkdir -p "$builddir"

    # LTO must be OFF: xcodebuild -create-xcframework rejects archives
    # containing LLVM bitcode objects produced by -flto=thin.
    cmake -G Ninja \
        -DCMAKE_C_COMPILER="$cc" \
        -DCMAKE_CXX_COMPILER="$cxx" \
        -DCMAKE_OBJC_COMPILER="$cc" \
        -DCMAKE_ASM_COMPILER="$cc" \
        -DCMAKE_C_FLAGS="$cflags" \
        -DCMAKE_CXX_FLAGS="$cflags" \
        -DCMAKE_OBJC_FLAGS="$cflags" \
        -DCMAKE_ASM_FLAGS="$cflags" \
        -DCMAKE_OSX_ARCHITECTURES="$arch" \
        -DCMAKE_BUILD_TYPE=Release \
        -DPHARO_DISABLE_LTO=ON \
        -DCMAKE_SYSTEM_NAME=iOS \
        -DCMAKE_OSX_SYSROOT="$sdkpath" \
        -DFORCE_XCFRAMEWORK_PLATFORM="$xcfw_platform" \
        -B "$builddir" \
        -S .

    cmake --build "$builddir" -- -j$(sysctl -n hw.ncpu)

    local lib="$builddir/libPharoVMCore.a"
    if [ ! -f "$lib" ]; then
        echo "ERROR: $slice_name build failed — library not found at $lib"
        exit 1
    fi

    # Merge all third-party static libraries into PharoVMCore.a so that
    # all symbols (cairo, freetype, libgit2, etc.) are available via dlsym
    # at runtime. Without this, the Pharo image can't find them via FFI.
    local third_party_libs=()
    local thindir="$builddir/thin-libs"
    mkdir -p "$thindir"
    # Note: SDL2 is NOT merged — FFI.cpp intercepts all SDL_ calls with stubs.
    # libffi is NOT merged — it's linked separately in the Xcode project via xcframework.
    for xcf_entry in \
        "cairo:libcairo.a" \
        "freetype:libfreetype.a" \
        "pixman:libpixman-1.a" \
        "harfbuzz:libharfbuzz.a" \
        "libpng16:libpng16.a" \
        "libgit2:libgit2.a" \
        "libssl:libssl.a" \
        "libcrypto:libcrypto.a" \
        "libssh2:libssh2.a"; do
        local xcf_name="${xcf_entry%%:*}"
        local lib_file="${xcf_entry##*:}"
        local lib_path="$PROJECT_DIR/build/Frameworks/${xcf_name}.xcframework/${xcfw_platform}/${lib_file}"
        if [ -f "$lib_path" ]; then
            # Extract single-arch slice from potentially fat libraries
            local thin_path="$thindir/${xcf_name}-${lib_file}"
            if lipo -info "$lib_path" 2>&1 | grep -q "Non-fat"; then
                cp "$lib_path" "$thin_path"
            else
                lipo -thin "$arch" "$lib_path" -output "$thin_path" 2>/dev/null || cp "$lib_path" "$thin_path"
            fi
            third_party_libs+=("$thin_path")
        fi
    done

    # asmjit: the JIT's code generator, built by CMake (third_party/asmjit) into
    # the slice build dir rather than a Frameworks xcframework.  PharoVMCore
    # references asmjit only on JIT-enabled slices (Mac Catalyst), so before this
    # the app link failed with undefined asmjit::* symbols once Catalyst JIT was
    # turned on.  Merge it so PharoVMCore.a is self-contained.
    local asmjit_lib="$builddir/third_party/asmjit/libasmjit.a"
    if [ -f "$asmjit_lib" ]; then
        local asmjit_thin="$thindir/asmjit-libasmjit.a"
        if lipo -info "$asmjit_lib" 2>&1 | grep -q "Non-fat"; then
            cp "$asmjit_lib" "$asmjit_thin"
        else
            lipo -thin "$arch" "$asmjit_lib" -output "$asmjit_thin" 2>/dev/null || cp "$asmjit_lib" "$asmjit_thin"
        fi
        third_party_libs+=("$asmjit_thin")
    fi

    if [ ${#third_party_libs[@]} -gt 0 ]; then
        echo "  Merging ${#third_party_libs[@]} third-party libraries into PharoVMCore.a"
        mv "$lib" "$builddir/libPharoVMCore-vm-only.a"
        libtool -static -o "$lib" "$builddir/libPharoVMCore-vm-only.a" "${third_party_libs[@]}"
        rm "$builddir/libPharoVMCore-vm-only.a"
    fi
    rm -rf "$thindir"

    echo "$slice_name: $(lipo -info "$lib" 2>&1)"
}

# Helper: create a universal (fat) library from two single-arch libraries
make_universal() {
    local output_dir="$1"
    local lib1="$2"
    local lib2="$3"

    mkdir -p "$output_dir"
    lipo -create "$lib1" "$lib2" -output "$output_dir/libPharoVMCore.a"
    echo "Universal: $(lipo -info "$output_dir/libPharoVMCore.a" 2>&1)"
}

# --- Build all slices ---

# iOS Device (arm64 only)
build_slice "iphoneos" "ios-arm64" "iphoneos" "arm64" \
    "-mios-version-min=15.0"

# Mac Catalyst (arm64 + x86_64)
build_slice "maccatalyst-arm64" "ios-arm64_x86_64-maccatalyst" "macosx" "arm64" \
    "-target arm64-apple-ios15.0-macabi"

build_slice "maccatalyst-x86_64" "ios-arm64_x86_64-maccatalyst" "macosx" "x86_64" \
    "-target x86_64-apple-ios15.0-macabi"

# iOS Simulator (arm64 + x86_64)
build_slice "simulator-arm64" "ios-arm64_x86_64-simulator" "iphonesimulator" "arm64" \
    "-mios-simulator-version-min=15.0"

build_slice "simulator-x86_64" "ios-arm64_x86_64-simulator" "iphonesimulator" "x86_64" \
    "-mios-simulator-version-min=15.0"

# --- Create universal binaries with lipo ---
echo ""
echo "=== Creating universal binaries ==="

make_universal "$BUILD_BASE/maccatalyst-universal" \
    "$BUILD_BASE/maccatalyst-arm64/libPharoVMCore.a" \
    "$BUILD_BASE/maccatalyst-x86_64/libPharoVMCore.a"

make_universal "$BUILD_BASE/simulator-universal" \
    "$BUILD_BASE/simulator-arm64/libPharoVMCore.a" \
    "$BUILD_BASE/simulator-x86_64/libPharoVMCore.a"

# --- Create XCFramework ---
echo ""
echo "=== Creating XCFramework ==="
xcodebuild -create-xcframework \
    -library "$BUILD_BASE/iphoneos/libPharoVMCore.a" \
    -library "$BUILD_BASE/maccatalyst-universal/libPharoVMCore.a" \
    -library "$BUILD_BASE/simulator-universal/libPharoVMCore.a" \
    -output "$XCFRAMEWORK_TMP"

# Validate BEFORE the swap below, so a malformed build can never replace a
# working xcframework.  `xcodebuild -create-xcframework` can leave a directory
# behind without ever writing Info.plist -- SDL2.xcframework sat in exactly
# that state from 2026-06-02 to 2026-08-10, unusable by Xcode, and because
# build/Frameworks/ is gitignored nothing surfaced it.  Driven by the manifest rather
# than hardcoded slice names: every slice the plist declares must exist on disk
# with its library, and the count must match what we passed to xcodebuild.
validate_xcframework() {
    local fw="$1" expected="$2"
    local name
    name="$(basename "$fw")"

    if [ ! -d "$fw" ]; then
        echo "error: $name was not created" >&2
        exit 1
    fi
    if [ ! -f "$fw/Info.plist" ]; then
        echo "error: $name has no Info.plist — xcodebuild did not finish writing it." >&2
        echo "  An xcframework without a manifest cannot be consumed by Xcode." >&2
        exit 1
    fi

    local count
    count="$(plutil -extract AvailableLibraries raw -o - "$fw/Info.plist" 2>/dev/null)" || count=""
    case "$count" in
        ''|*[!0-9]*)
            echo "error: $name Info.plist unreadable, or has no AvailableLibraries array" >&2
            exit 1
            ;;
    esac
    if [ "$count" -ne "$expected" ]; then
        echo "error: $name declares $count slice(s), expected $expected" >&2
        exit 1
    fi

    local i=0 ident libpath
    while [ "$i" -lt "$count" ]; do
        ident="$(plutil -extract "AvailableLibraries.$i.LibraryIdentifier" raw -o - "$fw/Info.plist" 2>/dev/null)" || ident=""
        libpath="$(plutil -extract "AvailableLibraries.$i.LibraryPath" raw -o - "$fw/Info.plist" 2>/dev/null)" || libpath=""
        if [ -z "$ident" ] || [ -z "$libpath" ] || [ ! -f "$fw/$ident/$libpath" ]; then
            echo "error: $name declared slice '${ident:-?}' is missing ${libpath:-<library>} on disk" >&2
            exit 1
        fi
        i=$((i + 1))
    done
    echo "validated $name ($count slices)"
}

# Three -library arguments above => three slices expected.
validate_xcframework "$XCFRAMEWORK_TMP" 3

# Atomic swap: only replace the old xcframework after the new one is fully built.
# This prevents Xcode from seeing a missing xcframework if the build fails midway.
rm -rf "$XCFRAMEWORK_OUTPUT"
mv "$XCFRAMEWORK_TMP" "$XCFRAMEWORK_OUTPUT"

# Touch Info.plist so Xcode freshness check passes
touch "$XCFRAMEWORK_OUTPUT/Info.plist"

echo ""
echo "=== Done! ==="
echo "XCFramework created at: $XCFRAMEWORK_OUTPUT"
echo "Slices:"
for dir in "$XCFRAMEWORK_OUTPUT"/*/; do
    [ -f "$dir/libPharoVMCore.a" ] && echo "  $(basename "$dir"): $(lipo -info "$dir/libPharoVMCore.a" 2>&1)"
done
