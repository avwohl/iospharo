Run Pharo 14 or 15 on Debian 13 with the GTK 4 desktop and the command-line
VM. Both packages include the native JIT, FFI and OpenSSL support.

| System | Download |
| --- | --- |
| ARM64, including 64-bit Raspberry Pi OS based on Debian 13 | `_arm64.deb` |
| 64-bit Intel or AMD PC | `_amd64.deb` |

Download the matching package and `SHA256SUMS` into an empty directory.
From that directory, verify the download and install it.

```sh
sha256sum --check --ignore-missing SHA256SUMS && sudo apt install ./iospharo_*.deb
iospharo
```

The launcher can download an image, import a ZIP or open your own image.
Open only trusted images. Use a copy of important work with this preview.
To run an expression from a terminal, close the GUI session first.

```sh
iospharo-cli "/path/to/Pharo.image" eval "6 * 7"
```

Release checks cover native code generation, TLS, image locking, save and
reload, JIT semantics, rendering primitives, FFI and callbacks, STON and
filesystem operations. The project's 200-package Soogle comparison suite
is separate from these checks. Images and third-party test packages are
downloaded separately.
