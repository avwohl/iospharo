#!/bin/bash
# Check that Cog and iospharo can each resume a snapshot from the other VM.
# Usage: scripts/test-snapshot.sh IMAGE /absolute/path/to/Pharo [ours|x86|nojit|dbg]
set -euo pipefail
image=${1:?Specify a Pharo image}
cog=${2:?Specify the absolute path to the Cog executable}
vm=${3:-ours}
run=$(cd "$(dirname "$0")" && pwd)/vmrun.sh
scratch=$(mktemp -d "${TMPDIR:-/tmp}/iospharo-snapshot.XXXXXXXX")
trap 'rm -rf "$scratch"' EXIT
export PHARO_WORK="$scratch"

# Save a value in the first VM. Change it in the second VM after a full GC.
cat > "$scratch/save.st" <<'ST'
Smalltalk globals at: #IosPharoSnapshotTestValue put: 41!
ST
cat > "$scratch/change.st" <<'ST'
Smalltalk garbageCollect.
Smalltalk globals at: #IosPharoSnapshotTestValue put: (Smalltalk globals at: #IosPharoSnapshotTestValue) + 1!
ST
cat > "$scratch/read.st" <<'ST'
Smalltalk garbageCollect.
Smalltalk globals at: #IosPharoSnapshotTestValue
ST

"$run" prep "$vm" "$image" "$scratch/first.image" "$scratch/save.st"
"$run" prep "$cog" "$scratch/first.image" "$scratch/second.image" "$scratch/change.st"
result=$("$run" eval --image "$scratch/second.image" "$vm" "$scratch/read.st")
if [ "$result" != 42 ]; then
    printf 'Snapshot test failed. Expected 42 and got %s\n' "$result" >&2
    exit 1
fi
printf 'PASS %s saved the image, Cog changed it and %s read the change.\n' "$vm" "$vm"
