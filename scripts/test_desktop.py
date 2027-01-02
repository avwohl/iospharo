"""Test an extracted desktop runtime against disposable copies of stock images."""
import argparse
import os
from pathlib import Path
import platform
import shutil
import subprocess
import tempfile
import zipfile

# A red subpixel on opaque black. FreeType uses this four-argument primitive
# during Morphic startup, before an image can load any startup script.
SUBPIXEL = """| src dst blt |
src := Form extent: 1@1 depth: 32.
src bits at: 1 put: 16rFFFF0000.
dst := Form extent: 1@1 depth: 32.
dst bits at: 1 put: 16rFF000000.
blt := BitBlt destForm: dst sourceForm: src halftoneForm: nil combinationRule: 41
    destOrigin: 0@0 sourceOrigin: 0@0 extent: 1@1 clipRect: dst boundingBox.
blt copyBitsColor: 16rFF0000 alpha: 255 gammaTable: nil ungammaTable: nil.
dst bits first"""

SUITES = """| results |
{load}
results := #({classes}) collect: [ :name |
    | result |
    result := (Smalltalk at: name) suite run.
    Stdio stdout nextPutAll: name; nextPutAll: ' '; print: result; lf; flush.
    result skipped do: [ :test | Stdio stdout nextPutAll: 'SKIP '; print: test; lf ].
    result failures do: [ :test | Stdio stdout print: test; lf ].
    result errors do: [ :test | Stdio stdout print: test; lf ].
    result passed isNotEmpty and: [result failures isEmpty and: [result errors isEmpty]] ].
results allSatisfy: #yourself"""


def check(cli, arch, temp, archive, linux_release=False):
    with zipfile.ZipFile(archive) as files:
        for info in files.infolist():
            if Path(info.filename).suffix in (".image", ".changes", ".sources"):
                files.extract(info, temp)
    image, = temp.rglob("*.image")
    print(f"{platform.platform()} {platform.machine()} / {cli} / {image.name}", flush=True)

    def run(expected, *args, locked=False, trace=False):
        env = os.environ.copy()
        if trace:
            env["PHARO_TRACE_VM"] = "1"
        result = subprocess.run([cli, image, "eval", *args], cwd=image.parent, timeout=120,
                                capture_output=True, encoding="utf-8", errors="replace", env=env)
        print(result.stdout.strip(), flush=True)
        if locked:
            if result.returncode and "Cannot lock" in result.stderr:
                return
        elif result.returncode == 0 and result.stdout.strip().splitlines()[-1:] == [expected]:
            return result.stderr
        raise RuntimeError(f"Expected {expected!r}, exit {result.returncode}\n{result.stderr[-3000:]}")

    with open(str(image) + ".lock", "w") as lock:
        if os.name != "nt":
            import fcntl
            fcntl.flock(lock, fcntl.LOCK_EX)
        run("image locked", "1", locked=True)
    run("'aarch64'" if arch == "arm64" else "'x86_64'", "Smalltalk vm architectureName")
    run(str(0xFFFE0000), SUBPIXEL)
    run("#desktopSessionProbe", "--save", "Object class compile: 'desktopSessionProbe ^ 42'")
    files = ["test_jit_semantics.st", "test_warpblt.st"]
    classes = "JITSemanticsTest WarpBltTest FFICalloutAPITest TFCallbacksTest"
    if linux_release:
        stderr = run("42", "Stdio stderr nextPutAll: 'probe'; lf; flush. Object desktopSessionProbe")
        if stderr.strip() != "probe":
            raise RuntimeError(f"Unexpected CLI diagnostics: {stderr[-1000:]}")
        if "[JIT] Initialized:" not in run("42", "Object desktopSessionProbe", trace=True):
            raise RuntimeError("The packaged VM did not initialize its JIT")
        run("true", "LGitLibrary uniqueInstance isAvailable")
        files += ["test_bitblt_depth_matrix.st", "test_pointsto.st", "test_directory_enumeration.st"]
        classes += " BitBltDepthMatrixTest ObjectPointsToTest DirectoryEnumerationTest"
        classes += " STONReaderTest STONWriterTest STONWriteReadTest STONJSONTest"
    else:
        run("42", "Object desktopSessionProbe")
    for test in files:
        shutil.copyfile(Path(__file__).with_name(test), image.parent / test)
    load = "\n".join(f"'{test}' asFileReference fileIn." for test in files)
    run("true", SUITES.format(load=load, classes=classes))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path, help="iospharo-cli with TestLibrary alongside")
    parser.add_argument("--arch", choices=("arm64", "x86_64"), required=True)
    parser.add_argument("--archive", type=Path, action="append", help="offline Pharo image ZIP")
    parser.add_argument("--linux-release", action="store_true",
                        help="require a working JIT and check Linux CLI streams and additional suites")
    args = parser.parse_args()
    for item in args.archive or [14, 15]:
        with tempfile.TemporaryDirectory(prefix="Pharo ü ") as folder:
            temp = Path(folder)
            if isinstance(item, int):
                url = f"https://files.pharo.org/get-files/{item}0/pharoImage-{args.arch}.zip"
                item = temp / "stock.zip"
                subprocess.run(["curl", "-fsSL", "--retry", "3", "-o", item, url], check=True)
            check(args.cli.resolve(), args.arch, temp, item, args.linux_release)
