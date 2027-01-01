#!/bin/bash
# Exercise a rebuilt Cog VM in fresh images. Run all cases even on a hanging base.
set -eu
vm=${1:?Specify the absolute path to the Pharo executable}
image=${2:?Specify the absolute path to the Pharo image}
here=$(cd "$(dirname "$0")" && pwd)
runner="$here/../../../../vmrun.sh"
temp=$(mktemp -d)
trap 'rm -rf "$temp"' EXIT

export WORKER_PROBE_LIB="$temp/worker.dylib"
cc -std=c11 -O2 -Wall -Wextra -pthread -dynamiclib "$here/worker.c" "$here/../join.c" -o "$WORKER_PROBE_LIB"

failed=0
for scenario in nested registration suite join stored; do
    echo "=== $scenario ==="
    script=worker.st
    if [ "$scenario" = suite ]; then script=suite.st; fi
    rc=0
    WORKER_PROBE_CASE="$scenario" VMRUN_TIMEOUT=30 \
        "$runner" run "$vm" "$image" st --quit "$here/$script" || rc=$?
    echo "$scenario exit $rc"
    if [ "$rc" -ne 0 ]; then failed=1; fi
done
exit "$failed"
