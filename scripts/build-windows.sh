#!/usr/bin/env bash
# Run from MSYS2 CLANG64 or CLANGARM64. Optionally pass a single CMake target
# for development. With no arguments produce a self-contained desktop runtime.
set -euo pipefail
case "${MSYSTEM:-}" in
    CLANG64) arch=x64; jit=1; default_build=build-win ;;
    CLANGARM64) arch=arm64; jit=0; default_build=build-win-arm64 ;;
    *) echo "Use an MSYS2 CLANG64 or CLANGARM64 shell." >&2; exit 2 ;;
esac

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
build=${BUILD_DIR:-$root/$default_build}
cmake -G Ninja -B "$build" -S "$root" \
    -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
    -DCMAKE_BUILD_TYPE="${BUILD_TYPE:-RelWithDebInfo}" \
    -DPHARO_JIT_ENABLED="${PHARO_JIT_ENABLED:-$jit}" \
    -DPHARO_WITH_CRYPTO=ON -DPHARO_DESKTOP=ON -DPHARO_DISABLE_LTO=ON
if (( $# )); then
    cmake --build "$build" --target "$@"
    exit
fi

cmake --build "$build" --target iospharo iospharo-cli
# Derive the DLL set from actual imports. Always use an empty directory so a
# toolchain upgrade cannot leave a stale DLL in a package.
tmp=$(mktemp -d "$build/runtime.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT
python3 "$root/packaging/windows/stage.py" --arch "$arch" --build "$build" --out "$tmp" --bin "$MINGW_PREFIX/bin"
mkdir -p "$build/runtime"
if [ -d "$build/runtime/$arch" ]; then
    mv "$build/runtime/$arch" "$tmp.old"
fi
mv "$tmp" "$build/runtime/$arch"
rm -rf "$tmp.old"
echo "Desktop runtime in $build/runtime/$arch"
