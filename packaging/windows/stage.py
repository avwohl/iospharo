"""Stage only the selected architecture's desktop client and runtime imports."""
import argparse
import re
import shutil
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SYSTEM = set("""
advapi32 bcrypt cabinet cfgmgr32 comctl32 comdlg32 crypt32 dbghelp dnsapi dwrite
gdi32 imm32 iphlpapi kernel32 mpr msimg32 msvcrt ncrypt netapi32 normaliz ntdll
ole32 oleaut32 powrprof psapi rpcrt4 secur32 setupapi shell32 shlwapi user32
userenv usp10 ucrtbase urlmon uuid version winhttp wininet winmm winspool
ws2_32 wtsapi32
""".split())
# Pharo loads these by name via FFI, outside the executable's import table.
GRAPHICS = ["libfreetype-6.dll", "libcairo-2.dll", "libfontconfig-1.dll", "libharfbuzz-0.dll"]


def stage(build, output, arch, folders, objdump):
    if output.exists() and any(output.iterdir()):
        raise ValueError(f"Use an empty staging directory: {output}")
    binaries = {}
    for folder in folders:
        for path in folder.glob("*.dll"):
            binaries.setdefault(path.name.lower(), path)
    pending = [build / "iospharo.exe", build / "iospharo-cli.exe"]
    pending.extend(binaries[name] for name in GRAPHICS)
    machine = {"arm64": "coff-arm64", "x64": "coff-x86-64"}[arch]
    files = {}
    while pending:
        src = pending.pop()
        if src.name.lower() in files:
            continue
        report = subprocess.check_output([objdump, "-p", str(src)], text=True, errors="replace")
        # LLVM-MinGW ships Arm64X runtime DLLs with a native ARM64 slice.
        expected = machine + ("x?" if arch == "arm64" and src.suffix.lower() == ".dll" else "")
        if not re.search(r"file format\s+" + expected + r"\b", report):
            raise ValueError(f"{src} is not {arch}")
        files[src.name.lower()] = src
        for name in re.findall(r"DLL Name:\s*(\S+)", report.lower(), flags=re.I):
            if name.startswith(("api-ms-", "ext-ms-")) or Path(name).stem in SYSTEM:
                continue
            if name not in binaries:
                raise ValueError(f"{src.name} needs {name} in {folders}")
            pending.append(binaries[name])

    output.mkdir(parents=True, exist_ok=True)
    for src in files.values():
        shutil.copyfile(src, output / src.name)
    # FFIWindowsLibraryFinder checks for existence before consulting VM stubs.
    (output / "SDL2.dll").write_text("iospharo implements SDL2 inside the VM. This is a marker.\n")
    shutil.copyfile(ROOT / "LICENSE", output / "LICENSE.txt")
    with (output / "THIRD-PARTY-LICENSES.txt").open("wb") as licenses:
        licenses.write((ROOT / "THIRD_PARTY_LICENSES").read_bytes())
        for folder in folders:
            for package in ("brotli bzip2 cairo dlfcn expat fontconfig freetype gettext-runtime "
                            "glib2 graphite2 harfbuzz libffi libiconv libpng lzo2 minizip openssl "
                            "pcre2 pixman zlib libc++ libunwind winpthreads").split():
                for doc in sorted((folder.parent / "share/licenses" / package).rglob("*")):
                    if doc.is_file():
                        licenses.write(f"\n\n{package} / {doc.name}\n".encode())
                        licenses.write(doc.read_bytes())
    (output / "README.txt").write_text(
        f"iospharo for Windows {arch}\nOpen iospharo.exe to choose or download an image.\n"
        'Console example: iospharo-cli.exe Pharo.image eval "3 + 4"\n'
        "Keep your image, changes and sources in a writable folder.\n"
        "Open only images you trust. Images can run code on your computer.\n"
        "https://github.com/avwohl/iospharo\n")
    print(f"Staged {len(files)} {arch} executables and libraries in {output}")


if __name__ == "__main__":
    args = argparse.ArgumentParser(description=__doc__)
    args.add_argument("--arch", choices=["x64", "arm64"], required=True)
    args.add_argument("--build", type=Path, required=True)
    args.add_argument("--out", type=Path, required=True)
    args.add_argument("--bin", type=Path, action="append", required=True)
    args.add_argument("--objdump", default="llvm-objdump")
    a = args.parse_args()
    stage(a.build, a.out, a.arch, a.bin, a.objdump)
