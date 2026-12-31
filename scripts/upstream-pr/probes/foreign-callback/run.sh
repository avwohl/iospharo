#!/bin/bash
# Run each check in a separate image. The raw join can block the VM.
set -eu
vm=${1:?Specify the absolute path of the VM}
image=${2:?Specify the absolute path of the image}
mode=${3:-binding}
here=$(cd "$(dirname "$0")" && pwd)
runner="$here/../../../vmrun.sh"
temp=$(mktemp -d)
trap 'rm -rf "$temp"' EXIT
case $(uname -s) in
    Darwin) flags=(-dynamiclib) ;;
    Linux) flags=(-shared -fPIC) ;;
    *) echo "These checks require POSIX threads." >&2; exit 2 ;;
esac

compile_library() {
    cc -O2 -pthread "${flags[@]}" "$here/$1.c" -o "$temp/$1.lib"
}

run_check() {
    VMRUN_TIMEOUT=30 "$runner" run "$vm" "$image" st --quit "$here/$1.st"
}

case "$mode" in
    binding)
        compile_library join
        export JOIN_TEST_LIB="$temp/join.lib"
        JOIN_ON_WORKER=1 run_check join
        compile_library threadCheck
        export JOIN_TEST_LIB="$temp/threadCheck.lib"
        run_check binding
        compile_library registration
        export REGISTRATION_LIB="$temp/registration.lib"
        AFTER_RETURN=0 run_check registration
        AFTER_RETURN=1 run_check registration
        ;;
    raw-join)
        compile_library join
        export JOIN_TEST_LIB="$temp/join.lib"
        JOIN_ON_WORKER=0 run_check join
        ;;
    *) echo "Choose binding or raw-join." >&2; exit 2 ;;
esac
