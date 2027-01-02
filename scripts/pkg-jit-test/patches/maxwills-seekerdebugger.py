"""Use the Pharo 15 class names for Seeker and its Tonel extensions."""

from pathlib import Path
import re
import sys


def update_classes(package):
    names = {"RBProgramNode": "OCProgramNode", "StInspector": "StInspectorPresenter"}
    references = re.compile(r"\b(RBProgramNode|StInspector)\b")
    for path in package.glob("*.st"):
        source = path.read_text()
        updated = references.sub(lambda m: names[m[0]], source)
        if source != updated:
            path.write_text(updated)
    for old, new in names.items():
        extension = package / f"{old}.extension.st"
        if extension.exists():
            target = package / f"{new}.extension.st"
            if target.exists():
                raise FileExistsError(target)
            extension.rename(target)


if __name__ == "__main__":
    update_classes(Path(sys.argv[1]) / "Seeker")
