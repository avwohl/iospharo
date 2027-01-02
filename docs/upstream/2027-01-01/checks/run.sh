#!/bin/bash
# Run one check on macOS with a copy of a Pharo 15 image.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../../../.." && pwd)
probe="$repo/scripts/upstream-pr/probes/foreign-callback/worker-return"
caseName=${1:?Specify concurrent or linger}
vm=${2:?Specify the absolute path to the Pharo executable}
image=${3:?Specify the absolute path to a Pharo 15 image}
temp=$(mktemp -d)
trap 'rm -rf "$temp"' EXIT

case "$caseName" in
    concurrent)
        export WORKER_PROBE_LIB="$temp/worker.dylib"
        cc -std=c11 -Wall -Wextra -O2 -pthread -dynamiclib "$probe/worker.c" \
            "$probe/../join.c" "$here/concurrent.c" -o "$WORKER_PROBE_LIB"
        ;;
    linger)
        export CHECK_LIB="$temp/check.dylib"
        cc -Wall -Wextra -O2 -dynamiclib "$here/linger.c" -o "$CHECK_LIB"
        ;;
    *) echo "Specify concurrent or linger." >&2; exit 2 ;;
esac

VMRUN_TIMEOUT=${VMRUN_TIMEOUT:-15} "$repo/scripts/vmrun.sh" run \
    "$vm" "$image" st --quit "$here/$caseName.st"
