#!/usr/bin/env bash
# Package an existing native PHARO_DESKTOP build. Run inside the target distribution.
set -euo pipefail
umask 022
build=${1:?usage: build-deb.sh BUILD VERSION [OUT]}
version=${2:?missing package version}
out=${3:-build/dist}
root=$(cd "$(dirname "$0")/../.." && pwd)
arch=$(dpkg --print-architecture)
dpkg --validate-version "$version"
case $arch in
    arm64) cpu=AArch64 ;;
    amd64) cpu=X86-64 ;;
    *) echo "Unsupported Debian architecture $arch" >&2; exit 1 ;;
esac
temp=$(mktemp -d)
trap 'rm -rf "$temp"' EXIT
stage=$temp/debian/iospharo
mkdir -p "$stage"/{DEBIAN,usr/bin,usr/lib/iospharo,usr/share/doc/iospharo} "$out"
for binary in iospharo iospharo-cli libtty.so; do
    LC_ALL=C readelf -h "$build/$binary" | grep -F "$cpu" >/dev/null
    install -m755 "$build/$binary" "$stage/usr/lib/iospharo/"
done
for app in iospharo iospharo-cli; do
    ln -s "../lib/iospharo/$app" "$stage/usr/bin/$app"
done
install -Dm644 "$root/packaging/linux/iospharo.desktop" "$stage/usr/share/applications/iospharo.desktop"
install -Dm644 "$root/packaging/linux/iospharo.xml" "$stage/usr/share/mime/packages/iospharo.xml"
install -Dm644 "$root/iospharo/Assets.xcassets/AppIcon.appiconset/icon_256x256.png" \
    "$stage/usr/share/icons/hicolor/256x256/apps/iospharo.png"
cat "$root/LICENSE" "$root/THIRD_PARTY_LICENSES" > "$stage/usr/share/doc/iospharo/copyright"
# Use the distribution's shared-library metadata for direct imports. Pharo
# discovers SDL2, Cairo, FreeType and Iceberg's libgit2 at runtime.
touch "$temp/debian/control"
deps=$(cd "$temp" && dpkg-shlibdeps -O debian/iospharo/usr/lib/iospharo/* | sed -n 's/^shlibs:Depends=//p')
test -n "$deps"
cat > "$stage/DEBIAN/control" <<END
Package: iospharo
Version: $version
Section: devel
Priority: optional
Architecture: $arch
Maintainer: iospharo contributors <avwohl@users.noreply.github.com>
Depends: $deps, libsdl2-2.0-0, libcairo2, libfreetype6, libfontconfig1, libgit2-1.9 | libgit2-1.8 | libgit2-1.7 | libgit2-1.6 | libgit2-1.5, ca-certificates, fonts-dejavu-core
Description: Pharo Smalltalk desktop and console
 Open, download or import Pharo images and run Smalltalk scripts.
END
dpkg-deb --root-owner-group --build "$stage" "$out/iospharo_${version}_${arch}.deb"
