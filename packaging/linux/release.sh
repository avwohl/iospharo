#!/usr/bin/env bash
# Build and check one native Debian package. The optional ZIPs allow offline runs.
set -euo pipefail
if [[ $# != 1 && $# != 3 ]]; then
    echo "usage: $0 VERSION [PHARO14.zip PHARO15.zip]" >&2
    exit 2
fi
version=$1
dpkg --validate-version "$version"
arch=$(dpkg --print-architecture)
case "$arch" in
    arm64) image_arch=arm64 ;;
    amd64) image_arch=x86_64 ;;
    *) echo "Unsupported Debian architecture $arch" >&2; exit 1 ;;
esac
archives=()
if [[ $# == 3 ]]; then
    archives=(--archive "$(realpath "$2")" --archive "$(realpath "$3")")
fi
cd "$(dirname "$0")/../.."
build=${BUILD_DIR:-build/rel}
cmake -S . -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DPHARO_DISABLE_LTO=ON \
    -DPHARO_DESKTOP=ON -DPHARO_JIT_ENABLED=1 -DPHARO_WITH_CRYPTO=ON
cmake --build "$build" --parallel "${CMAKE_BUILD_PARALLEL_LEVEL:-$(nproc)}" \
    --target iospharo iospharo-cli TestLibrary test_ssl_pem test_sista_ir test_asmjit_t1_stub
"$build/test_asmjit_t1_stub"
"$build/test_sista_ir"
python3 scripts/test_ssl_pem.py "$build/test_ssl_pem"
desktop-file-validate packaging/linux/iospharo.desktop

# Keep failed builds out of dist. Test only the files extracted from this package,
# adding the FFI test library to the temporary copy after checking its contents.
mkdir -p build/dist
temp=$(mktemp -d "$PWD/build/linux-test.XXXXXXXX")
trap 'rm -rf "$temp"' EXIT
package="iospharo_${version}_${arch}.deb"
packaging/linux/build-deb.sh "$build" "$version" "$temp"
dpkg-deb -x "$temp/$package" "$temp/runtime"
lib="$temp/runtime/usr/lib/iospharo"
test ! -e "$lib/libTestLibrary.so"
cp "$build/libTestLibrary.so" "$lib/"
mkdir "$temp/home"
env -i PATH="$PATH" HOME="$temp/home" LANG=C.UTF-8 \
    python3 scripts/test_desktop.py "$temp/runtime/usr/bin/iospharo-cli" \
    --linux-release --arch "$image_arch" "${archives[@]}"
mv "$temp/$package" build/dist/
(cd build/dist && sha256sum "$package" | tee "$package.sha256")
