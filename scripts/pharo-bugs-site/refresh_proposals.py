"""Refresh proposal introductions and submission notices in verified archives.

Only PROPOSAL.md files and checksums change. Run gen.py afterward to render
the downloadable text and the new archive sizes and checksums on report pages.
"""

import csv
import gzip
import io
import tarfile
from hashlib import sha256

import gen


def refresh_archive(path, changes, notes):
    files = gen.read_archive(path)
    updated = False
    for change, data in changes.items():
        name = f"changes/{change}/PROPOSAL.md"
        heading, body = files[name].decode().split("\n\n", 1)
        if body.startswith("## Problem\n"):
            _, body = body.split(gen.ARCHIVE_DIFF, 1)
        if "submittedPR" in data or "submittedIssue" in data:
            body = body.replace("No upstream submission or acceptance is implied. ", "")
        intro = gen.proposal_intro(data, notes[change])
        result = (heading + "\n\n" + intro + gen.ARCHIVE_DIFF + body).encode()
        if files[name] != result:
            files[name] = result
            updated = True
    if not updated:
        return None

    files["SHA256SUMS"] = "".join(
        f"{sha256(content).hexdigest()}  {name}\n" for name, content in sorted(files.items())
    ).encode()
    # Preserve member order, metadata and the exact bytes of every patch and result.
    output = io.BytesIO()
    with tarfile.open(path) as old, tarfile.open(fileobj=output, mode="w") as new:
        for item in old:
            content = files[item.name.split("/", 1)[1]]
            item.size = len(content)
            new.addfile(item, io.BytesIO(content))
    return gzip.compress(output.getvalue(), compresslevel=9, mtime=0)


def main():
    gen.load_material()
    notes = gen.load("discussion")
    for edition, group in gen.archive_sets.items():
        refresh_set(gen.S / "archives" / edition, group, notes)


def refresh_set(folder, group, notes):
    updates = {}
    for changes in group.values():
        if changes:
            path = gen.S / next(iter(changes.values()))["archive"]["path"]
            content = refresh_archive(path, changes, notes)
            if content:
                updates[path.name] = content
    if not updates:
        print("Proposal introductions are current")
        return

    manifest = folder / "manifest.tsv"
    with manifest.open(encoding="utf-8") as stream:
        rows = list(csv.DictReader(stream, delimiter="\t"))
    for row in rows:
        if row["Archive"] in updates:
            data = updates[row["Archive"]]
            row["Bytes"] = str(len(data))
            row["SHA256"] = sha256(data).hexdigest()
    for name, data in updates.items():
        (folder / name).write_bytes(data)
    manifest.write_bytes(gen.tsv(rows[0].keys(), [r.values() for r in rows]).encode())
    (folder / "SHA256SUMS").write_bytes(
        "".join(f"{r['SHA256']}  {r['Archive']}\n" for r in rows).encode()
    )
    print(f"Updated proposals in {len(updates)} archives")


if __name__ == "__main__":
    main()
