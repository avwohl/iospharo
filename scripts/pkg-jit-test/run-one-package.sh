#!/bin/bash
#
# run-one-package.sh -- load ONE package of the manifest on stock Cog, then run
# its tests on stock Cog and on our VM with the sweep runner (run_sunit.st).
#
#   run-one-package.sh <outdir> <row>          row 1 is the first package
#
# Start this script through scripts/vmrun.sh (subcommand pkgs): the script
# starts VMs one after the other and has no lock and no memory guard of its
# own.
#
# Steps for the package of the row:
#   1. Copy the pristine base image.  Stock Cog loads the package with the
#      load expression of the manifest and saves the image (a download from
#      GitHub; LOAD_TIMEOUT seconds).
#   2. Stock Cog files in setup_fake_gui.st, pharo-image-fixes.st and the
#      fixes of the package (scripts/pkg-jit-test/fixes/<label>.st, entries in
#      the form of scripts/image-fixes/), and saves.
#   3. Stock Cog writes the list of the test classes of the package
#      (pkg_classes.st: the classes in the packages of the repository, and
#      the classes that the test_prefix column of the manifest names).
#   4. Stock Cog runs the classes with run_sunit.st, on a copy of the image
#      in a directory of its own.
#   5. Our VM does the same, on another copy of the same image.
#   6. One line goes to <outdir>/summary.tsv.
#
# A package can have these files in this directory:
#   patches/L.patch   a git diff of the repository of the package.  The load
#                     then comes from a local clone with the patch (for a
#                     defect that stops the load)
#   locks/L.txt       dependencies that need the patch of another row.  Each
#                     line: the baseline name of the dependency and the label
#                     of that row.  The load takes the dependency from a
#                     local clone with the patch (a Metacello lock)
#   fixes/L.st        entries in the form of scripts/image-fixes/, filed in
#                     after the load (for a defect in the code or in a test)
#   fixtures/L.txt    names of test classes that are fixtures: another test
#                     runs them, and some fail on purpose.  One name for each
#                     line; a line that starts with # has the proof.  A test
#                     class in a package with TestResources in its name is a
#                     fixture with no entry here.  res/L.list_fixtures.txt
#                     has the classes that the list left out.
#
# Files of a package with the label L:
#   <outdir>/img/L.image, L.changes   the image with the package.  Deleted when
#                                     all tests pass on the two VMs (KEEP_IMAGES)
#   <outdir>/img/pharo-local/         the clones of all packages (Iceberg)
#   <outdir>/log/L.load.log, L.prep.log, L.cog.log, L.ours.log
#   <outdir>/res/L.classes.txt        the test classes
#   <outdir>/res/L.cog_test_results.txt, L.cog_test_detail.txt   (and L.ours_*)
#   <outdir>/res/L.cog.status, L.ours.status   one line for each test
#   <outdir>/res/L.diff               the tests that differ between the VMs
#
# Columns of summary.tsv:
#   label  state  classes  cog  ours  different  cog_exit  ours_exit
# state: ok (the two VMs ran the full class list), COG-INCOMPLETE,
# OURS-INCOMPLETE, BOTH-INCOMPLETE (a VM stopped in the middle), LOAD-FAIL,
# PATCH-FAIL, PREP-FAIL, CLASS-LIST-FAIL, NO-TEST-CLASSES, and the states of
# a run that was stopped from outside and runs again at the next call:
# KILLED, SETUP-FAIL, MEMORY.
# "different" is the number of tests with a status that is not the same on the
# two VMs, or that only one VM ran.  It has a value only for the state ok.
#
# Environment:
#   MANIFEST      default scripts/pkg-jit-test/packages-200.tsv
#   COG           stock VM binary (default /tmp/harness14/pharo-vm/.../Pharo)
#   OURS          our VM binary (default build/rel/test_load_image)
#   BASE_IMAGE    pristine image (default /tmp/harness14/Pharo.image)
#   LOAD_TIMEOUT  seconds for the load (default 900)
#   TEST_TIMEOUT  seconds for one test run of one VM (default 1800)
#   PKG_FIXES_FILE  another fixes file for the row (default
#                 scripts/pkg-jit-test/fixes/<label>.st); for a run of one
#                 row with an earlier state of its fixes
#   PKG_REDO      1 = run a package again that has a row in summary.tsv
#   PKG_REUSE_LOAD 1 = with PKG_REDO: start from the image that the load of an
#                 earlier run left (no download)
#   PKG_X86       optional path to the Intel VM. Results go to <label>.x86.*.
#   KEEP_IMAGES   nonpass (default): keep the image of a package when a test
#                 does not pass or the VMs differ; all; none
set -u
# The VMs of this script run the code of other people (the package and its
# tests).  That code gets a small environment: no key, token or password of
# the user.  Measured 2026-11-17: the tests of one package (row 75) read an
# API key from the environment of the caller and sent requests with the key
# to the service of the key.  The script starts again with only the
# variables of the list below.
if [ -z "${PKG_CLEAN_ENV:-}" ]; then
    keep=(PKG_CLEAN_ENV=1)
    for v in PATH HOME USER LOGNAME SHELL TMPDIR LANG LC_ALL LC_CTYPE \
             MANIFEST COG OURS BASE_IMAGE LOAD_TIMEOUT TEST_TIMEOUT KEEP_IMAGES \
             $(compgen -e | grep -E '^(PKG_|VMRUN_|PHARO_|SUNIT_)'); do
        [ -n "${!v+x}" ] && keep+=("$v=${!v}")
    done
    exec env -i "${keep[@]}" /bin/bash "$0" "$@"
fi
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
OUT=${1:?usage: run-one-package.sh <outdir> <row>}
ROW=${2:?row}
MANIFEST=${MANIFEST:-$HERE/packages-200.tsv}
COG=${COG:-/tmp/harness14/pharo-vm/Pharo.app/Contents/MacOS/Pharo}
OURS=${OURS:-$REPO/build/rel/test_load_image}
BASE_IMAGE=${BASE_IMAGE:-/tmp/harness14/Pharo.image}
LOAD_TIMEOUT=${LOAD_TIMEOUT:-900}
TEST_TIMEOUT=${TEST_TIMEOUT:-1800}
KEEP_IMAGES=${KEEP_IMAGES:-nonpass}
RUNNER_EXPR="'$REPO/scripts/pharo-headless-test/run_sunit.st' asFileReference fileIn"
export PHARO_MAX_STEPS=${PHARO_MAX_STEPS:-4000000000000}
export PHARO_CODE_ZONE_MB=${PHARO_CODE_ZONE_MB:-192}
export PHARO_MAX_OLD_SPACE_MB=${PHARO_MAX_OLD_SPACE_MB:-6144}
# Stock Cog gets the old-space limit of our VM.  With no limit, a recursion
# with no end (a MuTalk test) made stock Cog use 13 GB in 12 seconds.
COG_MEM=--maxOldSpaceSize=${PHARO_MAX_OLD_SPACE_MB}M
# When stock Cog stops with a VM error, it prints the stack of each process.
# For a recursion with no end that was some million lines (500 MB in 10
# minutes, and the VM was not done).
COG_FRAMES=--maxFramesToLog=200

mkdir -p "$OUT/img" "$OUT/log" "$OUT/res" "$OUT/run" || exit 2
OUT=$(cd "$OUT" && pwd)
SUMMARY=$OUT/summary.tsv
[ -f "$SUMMARY" ] || printf 'label\tstate\tclasses\tcog\tours\tdifferent\tcog_exit\tours_exit\n' > "$SUMMARY"

line=$(tail -n +2 "$MANIFEST" | sed -n "${ROW}p")
[ -n "$line" ] || { echo "no row $ROW in $MANIFEST"; exit 3; }
label=$(printf '%s' "$line" | cut -f1)
owner=$(printf '%s' "$line" | cut -f2)
repo=$(printf '%s' "$line" | cut -f3)
branch=$(printf '%s' "$line" | cut -f4)
test_prefix=$(printf '%s' "$line" | cut -f12)
load_expr=$(printf '%s' "$line" | cut -f15)
[ -n "$label" ] && [ -n "$load_expr" ] || { echo "row $ROW has no label or no load expression"; exit 3; }

# Use the upstream branch for the image version when the project has one.
if [ -f "$HERE/image-branches.tsv" ]; then
    major=${PKG_PHARO_MAJOR:-}
    if [ -z "$major" ] && [[ ${BASE_IMAGE##*/} =~ ^Pharo([0-9]+)[.] ]]; then
        major=${BASH_REMATCH[1]}
    fi
    if [ -z "$major" ]; then
        for sources in "$(dirname "$BASE_IMAGE")"/Pharo*.sources; do
            [ -f "$sources" ] || continue
            version=${sources##*/Pharo}; version=${version%%.*}
            if [ -n "$major" ] && [ "$major" != "$version" ]; then
                major=""
                break
            fi
            major=$version
        done
    fi
    version_branch=$(awk -F'\t' -v name="$label" -v version="$major" '$1==name && $2==version {print $3}' "$HERE/image-branches.tsv")
    if [ -n "$version_branch" ]; then
        load_expr=${load_expr//${owner}\/${repo}:${branch}/${owner}\/${repo}:${version_branch}}
        branch=$version_branch
    fi
fi

# A row is final when the package got a result.  A row of a run that was
# stopped from outside (KILLED, SETUP-FAIL, MEMORY) is not final.
old_state=$(awk -F'\t' -v l="$label" '$1 == l { s = $2 } END { print s }' "$SUMMARY")
if [ -n "$old_state" ]; then
    case "$old_state" in
        KILLED*|SETUP-FAIL*|MEMORY*) redo=1 ;;
        *) redo=${PKG_REDO:-0} ;;
    esac
    if [ "$redo" != 1 ]; then echo "[$ROW] $label: done before ($old_state)"; exit 0; fi
    awk -F'\t' -v l="$label" '$1 != l' "$SUMMARY" > "$SUMMARY.new" && mv "$SUMMARY.new" "$SUMMARY"
fi

ROW_DONE=0
row_out() {     # $1 = state, then the 6 other columns.  One row for one run.
    [ "$ROW_DONE" = 1 ] && return 0
    ROW_DONE=1
    printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n' "$label" "$1" "${2:--}" "${3:--}" "${4:--}" "${5:--}" "${6:--}" "${7:--}" >> "$SUMMARY"
}
fail_setup() { row_out "SETUP-FAIL $1"; echo "[$ROW] $label: SETUP-FAIL $1"; exit 2; }

# RediStick clears its database. P3 creates and deletes tables.
# Start a private database for these tests unless the caller supplied a test URL.
service=""
case "$label" in
    kasperosterbye-pharoaiactions) [ -n "${PKG_READER_PORT:-}" ] || service=web ;;
    moosetechnology-gitprojecthealth) export PKG_CHURN_DATA="$HERE/fixtures/gitlab-churn.json" ;;
    zeroflag-teapot) [ -n "${PKG_TEAPOT_PEM:-}" ] || service=https ;;
    mumez-redistick) [ -n "${PKG_REDIS_TEST_URL:-}" ] || service=redis ;;
    svenvc-p3) [ -n "${PKG_P3_TEST_URL:-}" ] || service=postgres ;;
    lucretiomsp-coypu)
        if [ "$(uname -s)" = Darwin ] && [ -z "${PKG_MIDI_LOOPBACK:-}" ]; then service=midi; fi ;;
esac
if [ -n "$service" ]; then
    python3 "$HERE/with-test-service.py" "$service" "$OUT/log/service-$label.log" /bin/bash "$0" "$@"
    rc=$?
    if [ "$rc" = 88 ]; then
        row_out "SETUP-FAIL $service"
        echo "[$ROW] $label: cannot start the $service test service"
        exit 0
    fi
    exit "$rc"
fi

# A stop from outside (the time limit of vmrun.sh) stops the VM of the
# current step and leaves a row.  Each VM runs in the background and the
# script waits for it: bash runs a trap at once only during a wait.
VM_PID=""
on_stop() {
    [ -n "$VM_PID" ] && kill "$VM_PID" 2>/dev/null
    row_out KILLED
    echo "[$ROW] $label: KILLED"
    exit 143
}
trap on_stop TERM INT HUP

# Before each VM start: the memory check of vmrun.sh (VMRUN_CHECK is the path
# of vmrun.sh when vmrun.sh started this script).
memory_ok() {
    [ -z "${VMRUN_CHECK:-}" ] && return 0
    "$VMRUN_CHECK" check && return 0
    row_out "MEMORY refused before $1"
    echo "[$ROW] $label: the memory check refused the start of a VM ($1)"
    exit 4
}

base_dir=$(cd "$(dirname "$BASE_IMAGE")" && pwd)
ls "$OUT/img"/*.sources >/dev/null 2>&1 || cp "$base_dir"/*.sources "$OUT/img/" || fail_setup "no .sources file beside $BASE_IMAGE"
img=$OUT/img/$label.image
cp -f "$BASE_IMAGE" "$img" && cp -f "${BASE_IMAGE%.image}.changes" "${img%.image}.changes" || fail_setup "copy of the base image"
rm -f "$OUT/res/$label".* "$OUT/log/$label".*

# A scratch directory as the current directory of a VM: a load and a test can
# write files there.  Our VM puts the startup.st of an eval there too.
scratch() { local d=$OUT/run/$label.$1; rm -rf "$d"; mkdir -p "$d" || fail_setup "mkdir $d"; SCRATCH=$d
    # Keep histories and credentials out of the tests that use local profiles.
    case "$label" in
        pharo-vcs-iceberg|kasperosterbye-pharoaiactions|mumez-pharo-agentic-browser|mumez-pharo-acp|punt-labs-*|newapplesho-google-cloud-smalltalk)
            export HOME="$d" ;;
    esac
}

# A log above 20 MB keeps its first 5 MB and its last 1 MB.
trim_log() {
    local f=$1 n
    [ -f "$f" ] || return 0
    n=$(wc -c < "$f")
    [ "$n" -gt 20000000 ] || return 0
    { head -c 5000000 "$f"; printf '\n[... %s bytes cut by run-one-package.sh ...]\n' "$((n - 6000000))"; tail -c 1000000 "$f"; } > "$f.cut" && mv "$f.cut" "$f"
}

# The totals of a results file of run_sunit.st, in one line.
totals() {
    [ -f "$1" ] || { echo "NO-RESULT"; return; }
    local t
    t=$(awk '/^Total:/ && NF > 2 { t += $2
                for (i = 3; i <= NF; i++) { split($i, kv, ":"); n[kv[1]] += kv[2] } }
             END { printf "tests=%d P=%d F=%d E=%d S=%d T=%d X=%d", t, n["P"], n["F"], n["E"], n["S"], n["T"], n["X"] }' "$1")
    if grep -q '=== BATCH COMPLETE ===' "$1"; then echo "$t"; else echo "INCOMPLETE $t"; fi
}
# The number of results in the class totals that are not a pass.  This count
# has the errors that have no line in the detail file (a class whose
# buildSuite fails).
nonpass_total() {
    [ -f "$1" ] || { echo 0; return; }
    awk '/^Total:/ && NF > 2 { for (i = 3; i <= NF; i++) { split($i, kv, ":"); if (kv[1] != "P") n += kv[2] } } END { print n + 0 }' "$1"
}
# One line for each test of a detail file of run_sunit.st: Class>>test STATUS
status_list() {
    [ -f "$1" ] || return 0
    awk -F'\t' 'NF == 5 && $4 ~ /^(PASS|FAIL|ERROR|SKIP|TIMEOUT|XFAIL)$/ { print $2 ">>" $3 " " $4 }' "$1" | LC_ALL=C sort
}

# A load in a headless image must not wait for an answer.  Metacello gives a
# warning to its default action when the load expression has no onWarning:
# block.  The default action of MCMergeOrLoadWarning (the image has changes
# in a package, and the load has another version of that package) opens a
# dialog and waits: the load of Hyperspace, which loads Zinc from GitHub,
# stopped there until the time limit.  With this block the load takes the
# incoming version (the answer true), as onConflict: useIncoming does, and
# each other warning goes to the log.
#   headless_load <load expression>
headless_load() {
    printf '%s' "$1" | sed 's/; *load\([:.]\)/; onWarning: [ :w | Stdio stdout nextPutAll: #WARNING; nextPut: Character space; nextPutAll: w class name; nextPut: Character space; nextPutAll: w messageText asString utf8Encoded; lf; flush. (w class name = #MCMergeOrLoadWarning) ifTrue: [ w resume: true ] ifFalse: [ w resume ] ]; load\1/g'
}
# A baseline of a repository can name the repository itself for another
# baseline of it.  In the clone, such a reference names the clone, so each
# part of the package comes from the patched code.
#   self_references <owner> <repo> <branch> <directory>
self_references() {
    local f
    grep -rl --include='*.st' "github://$1/$2:$3" "$4" 2>/dev/null | while IFS= read -r f; do
        sed -i '' "s|github://$1/$2:$3|gitlocal://$4|g" "$f" || return 1
    done
}
# A local clone of a repository that has a patch of this directory as a
# commit.  The name of the directory is the name of the Iceberg repository.
#   patched_clone <label of the patch file> <owner> <repo> <branch> <directory>
patched_clone() {
    rm -rf "$5"
    git clone -q --branch "$4" "https://github.com/$2/$3.git" "$5" >> "$OUT/log/$label.patch.log" 2>&1 \
        && { git -C "$5" symbolic-ref -q HEAD >/dev/null || git -C "$5" checkout -q -b soogle-compat; } \
        && git -C "$5" apply "$HERE/patches/$1.patch" >> "$OUT/log/$label.patch.log" 2>&1 \
        && { [ "$1" != maxwills-seekerdebugger ] || [ "${major:-0}" -lt 15 ] ||
             python3 "$HERE/patches/$1.py" "$5" >> "$OUT/log/$label.patch.log" 2>&1; } \
        && self_references "$2" "$3" "$4" "$5" \
        && git -C "$5" add -A >> "$OUT/log/$label.patch.log" 2>&1 \
        && git -C "$5" commit -q -m "Apply the local compatibility patch for $1" -m "Co-authored-by: Codex <267193182+codex@users.noreply.github.com>" >> "$OUT/log/$label.patch.log" 2>&1
}
# 1. Keep the repositories that match the saved image. A fresh clone
# can have a different revision, even if the branch name is the same.
loaded=$OUT/img/$label.loaded.image
manifest_load=$load_expr
reuse_load() {
    local patch="$HERE/patches/$label.patch" locks="$HERE/locks/$label.txt"
    local clones="$OUT/patched/$label" baseline dependency user repository rest
    [ "${PKG_REUSE_LOAD:-0}" = 1 ] && [ -f "$loaded" ] && [ -f "${loaded%.image}.changes" ] || return 1
    # Previous images can lack the diagram library or the Famix example.
    if [[ "$label" = kasperosterbye-pharoaiactions || "$label" = maxwills-seekerdebugger ]]; then
        [ -f "$loaded.load" ] && [ "$(cat "$loaded.load")" = "$load_expr" ] || return 1
    fi
    if [ "$label" = maxwills-seekerdebugger ]; then
        [ "$loaded" -nt "$HERE/patches/$label.py" ] || return 1
    fi
    if [ -f "$patch" ]; then
        [ "$loaded" -nt "$patch" ] && [ -d "$clones/$repo/.git" ] || return 1
    fi
    if [ -f "$locks" ]; then
        [ "$loaded" -nt "$locks" ] || return 1
        while read -r baseline dependency user repository rest; do
            case "$baseline" in ''|'#'*) continue ;; esac
            if [ -z "$user" ]; then
                repository=$(awk -F'\t' -v l="$dependency" '$1 == l {print $3; exit}' "$MANIFEST")
            fi
            patch="$HERE/patches/$dependency.patch"
            [ -n "$repository" ] && [ -d "$clones/$repository/.git" ] &&
                [ -f "$patch" ] && [ "$loaded" -nt "$patch" ] || return 1
        done < "$locks"
    fi
    return 0
}
if [ "$label" = shingarov-pharo-archc ]; then
    if [ -n "${PKG_ARCHC_PDL_DIR:-}" ]; then export ARCHC_PDL_DIR="${PKG_ARCHC_PDL_DIR%/}/"; fi
    if [ -n "${PKG_Z3_LIBRARY:-}" ]; then export Z3_LIBRARY_PATH="$PKG_Z3_LIBRARY"; fi
fi
if reuse_load; then
    echo "[$ROW] $label: the load of an earlier run ($(date +%H:%M:%S))"
    cp -f "$loaded" "$img" && cp -f "${loaded%.image}.changes" "${img%.image}.changes" || fail_setup "copy of the loaded image"
    load_rc=0
else
if [ -f "$HERE/patches/$label.patch" ] || [ -f "$HERE/locks/$label.txt" ]; then
    rm -rf "$OUT/patched/$label"; mkdir -p "$OUT/patched/$label"
    : > "$OUT/log/$label.patch.log"
fi

# A package with a patch file (patches/<label>.patch, a git diff of its
# repository) is loaded from a local clone that has the patch as a commit.
# The patch repairs a defect of the package that stops the load.
if [ -f "$HERE/patches/$label.patch" ]; then
    # pkg_classes.st looks for the repository by the name of the manifest.
    pdir=$OUT/patched/$label/$repo
    if patched_clone "$label" "$owner" "$repo" "$branch" "$pdir"; then
        load_expr=$(printf '%s' "$load_expr" | sed "s|github://$owner/$repo:$branch|gitlocal://$pdir|g")
        case "$load_expr" in
            *"gitlocal://$pdir"*) ;;
            *) row_out "PATCH-FAIL load-expression"; echo "[$ROW] $label: the load expression does not name github://$owner/$repo:$branch"; exit 0 ;;
        esac
    else
        row_out "PATCH-FAIL"
        echo "[$ROW] $label: the patch does not apply (log/$label.patch.log)"
        exit 0
    fi
fi

# A package with a locks file (locks/<label>.txt) has a dependency that needs
# a patch.  The load starts with the load of the dependency from a local
# clone with the patch and a Metacello lock of its baseline.  The load of the
# package then keeps that dependency.  A line has one of two forms:
#   <baseline> <label>
#       the dependency is the row <label> of the manifest, with the patch of
#       that row
#   <baseline> <patch-label> <owner> <repository> <branch> <directory> [group]
#       the dependency is not a row.  <directory> is the directory of the
#       repository that has the code (/source, /src, or - for the top), and
#       the patch is patches/<patch-label>.patch
lock_expr=""
if [ -f "$HERE/locks/$label.txt" ]; then
    while read -r lock_baseline lock_label lock_owner lock_repo lock_branch lock_sub lock_group _; do
        case "$lock_baseline" in ''|'#'*) continue ;; esac
        if [ -n "$lock_owner" ]; then
            # The long form: a dependency that is not a row of the manifest.
            # The line names its repository, and the patch is
            # patches/<lock_label>.patch.
            downer=$lock_owner; drepo=$lock_repo; dbranch=$lock_branch
            dsub=$lock_sub; [ "$dsub" = "-" ] && dsub=""
            dline="x"
            if [ -n "$lock_group" ]; then dloadtext="Metacello new baseline: '$lock_baseline'; repository: 'gitlocal://$OUT/patched/$label/$drepo$dsub'; onConflict: [:e | e useIncoming]; load: #('$lock_group')."
            else dloadtext="Metacello new baseline: '$lock_baseline'; repository: 'gitlocal://$OUT/patched/$label/$drepo$dsub'; onConflict: [:e | e useIncoming]; load."
            fi
        else
            dline=$(tail -n +2 "$MANIFEST" | awk -F'\t' -v l="$lock_label" '$1 == l' | head -1)
            downer=$(printf '%s' "$dline" | cut -f2)
            drepo=$(printf '%s' "$dline" | cut -f3)
            dbranch=$(printf '%s' "$dline" | cut -f4)
            # The directory of the repository that has the code (for example /source).
            dsub=$(printf '%s' "$dline" | cut -f15 | sed -n "s|.*github://$downer/$drepo:$dbranch\([^']*\)'.*|\1|p")
            dloadtext=$(printf '%s' "$dline" | cut -f15 | sed "s|github://$downer/$drepo:$dbranch|gitlocal://$OUT/patched/$label/$drepo|g")
        fi
        ddir=$OUT/patched/$label/$drepo
        if [ -n "$dline" ] && [ -f "$HERE/patches/$lock_label.patch" ] \
            && patched_clone "$lock_label" "$downer" "$drepo" "$dbranch" "$ddir"; then
            # Metacello does not load a locked project that is not in the
            # image.  The dependency is loaded first (with the load
            # expression of its own row, or of the long form), and then
            # locked.
            dload=$(headless_load "$dloadtext")
            if [ "$label" = badetitou-casino ]; then
                dload=$(printf '%s' "$dload" | sed 's/; *load\([:.]\)/; onLock: [ :event | event honor ]; load\1/g')
            fi
            lock_expr="$lock_expr $dload Metacello new baseline: '$lock_baseline'; repository: 'gitlocal://$ddir$dsub'; lock."
        else
            row_out "PATCH-FAIL lock=$lock_label"
            echo "[$ROW] $label: no clone of $lock_label with its patch (log/$label.patch.log)"
            exit 0
        fi
    done < "$HERE/locks/$label.txt"
    # The load takes the locked repository and gives no warning.
    load_expr=$(printf '%s' "$load_expr" | sed 's/; *load\([:.]\)/; onLock: [ :lockEvent | lockEvent honor ]; load\1/g')
fi

load_expr=$(headless_load "$load_expr")
# Changes that must run before the load or before the next image startup.
preload=""
afterload=""
case "$label" in
    shingarov-pharo-archc)
        preload="'$HERE/before-load/archc.st' asFileReference fileIn." ;;
    badetitou-casino)
        preload="'$HERE/before-load/casino.st' asFileReference fileIn." ;;
    koendehondt-hera-for-pharo|exercism-pharo-smalltalk-test-runner)
        preload="'$HERE/before-load/calypso.st' asFileReference fileIn." ;;
esac
case "$label" in
    zeroflag-teapot|kentbeck-smalltalkgenie|ba-st-hyperspace|mumez-ripple|erikonbike-codeparadise|ba-st-stargate|ba-st-superluminal)
        afterload=". ZnOptions resetGlobalDefault"
        ;;
esac

echo "[$ROW] $label: load ($(date +%H:%M:%S))"
scratch load
memory_ok load
# Iceberg tries an SSH clone first and falls back to HTTPS after an
# authentication error.  The load asks for HTTPS at once.
# GitHub asks for a name and a password when a repository is private or does
# not exist.  Iceberg then opens a dialog and waits (row 51, a repository
# that is gone, held the load until the time limit).  With the
# non-interactive provider the load stops with an error at once.
( cd "$SCRATCH" && exec timeout -k 10 "$LOAD_TIMEOUT" "$COG" --headless "$COG_MEM" "$COG_FRAMES" "$img" eval --save \
    "Iceberg remoteTypeSelector: #httpsUrl. IceCredentialsProvider providerType: IceNonInteractiveCredentialsProvider. $preload $lock_expr ${load_expr%.}$afterload" ) > "$OUT/log/$label.load.log" 2>&1 < /dev/null &
VM_PID=$!; wait "$VM_PID"; load_rc=$?; VM_PID=""
trim_log "$OUT/log/$label.load.log"
echo "[load exit=$load_rc]" >> "$OUT/log/$label.load.log"
rm -rf "$SCRATCH"
load_state=ok
# A load that fails ends with an exit status that is not 0.  The second test
# is for an error that the load printed and went past: a line that starts
# with the name of an exception class.
if [ "$load_rc" -ne 0 ]; then load_state="LOAD-FAIL rc=$load_rc"
elif grep -aqE '^(.\[[0-9;]*m)?[A-Za-z]*(Error|NotUnderstood|NotFound|Exception)[: ]' "$OUT/log/$label.load.log"; then load_state="LOAD-FAIL error-in-log"
fi
if [ "$load_state" != ok ]; then
    row_out "$load_state"
    echo "[$ROW] $label: $load_state (log/$label.load.log)"
    rm -f "$img" "${img%.image}.changes"
    exit 0
fi
cp -f "$img" "$loaded" && cp -f "${img%.image}.changes" "${loaded%.image}.changes"
if [[ "$label" = kasperosterbye-pharoaiactions || "$label" = maxwills-seekerdebugger ]]; then
    printf '%s\n' "$manifest_load" > "$loaded.load" || fail_setup "save load expression"
fi
fi

# 2. fake GUI, image fixes, and the fixes of this package if it has a file
scratch prep
if [ "$label" = erikonbike-codeparadise ]; then
    # Prepare the tiny client. The server cannot install client methods.
    command -v node >/dev/null || fail_setup "Node.js"
    cp_node=${PKG_CP_NODE:-$OUT/CP-Node}
    if [ ! -e "$cp_node/client-environment.image" ]; then
        GIT_TERMINAL_PROMPT=0 git clone --quiet --depth=1 https://github.com/ErikOnBike/CP-Node.git "$cp_node" || fail_setup "CP-Node"
    fi
    cp_python=${PKG_CP_PYTHON:-$OUT/cp-python/bin/python}
    if [ ! -x "$cp_python" ]; then
        python3 -m venv "$OUT/cp-python" || fail_setup "CodeParadise virtual environment"
        "$cp_python" -m pip install --quiet 'websockets>=14' || fail_setup "Python websockets"
    fi
    export PKG_CP_RESULTS="$SCRATCH/client-replies"
fi
if [ "$label" = hernanmd-biosmalltalk ] && ! command -v cutadapt >/dev/null; then
    if [ ! -x "$OUT/bio-python/bin/cutadapt" ]; then
        python3 -m venv "$OUT/bio-python" || fail_setup "BioSmalltalk virtual environment"
        "$OUT/bio-python/bin/python" -m pip install --quiet cutadapt || fail_setup "cutadapt"
    fi
    export PATH="$OUT/bio-python/bin:$PATH"
fi
if [ "$label" = apptivegrid-soil ] || [ "$label" = maxwills-seekerdebugger ]; then
    # Soil measures coverage across suites. Seeker repeats each thread schedule.
    export SUNIT_TIMEOUT_MULT=${SUNIT_TIMEOUT_MULT:-60}
fi
if [ "$label" = pharo-vcs-iceberg ]; then
    export PKG_ICE_FIXTURES=${PKG_ICE_FIXTURES:-$OUT/iceberg-fixtures}
    bash "$HERE/fixtures/iceberg-mirrors.sh" "$PKG_ICE_FIXTURES" || fail_setup "Iceberg mirrors"
fi
pkgfix=""
fixes_file=${PKG_FIXES_FILE:-$HERE/fixes/$label.st}
if [ -f "$fixes_file" ]; then
    python3 "$REPO/scripts/gen-image-fixes.py" --one "$fixes_file" "$SCRATCH/pkgfix.st" || fail_setup "$fixes_file"
    pkgfix="'$SCRATCH/pkgfix.st' asFileReference fileIn. "
fi
case "$label" in
    hernanmd-biosmalltalk|feenkcom-jslink)
        shared="$HERE/fixes/gt-subprocess.st"
        python3 "$REPO/scripts/gen-image-fixes.py" --one "$shared" "$SCRATCH/gt.st" || fail_setup "$shared"
        pkgfix="'$SCRATCH/gt.st' asFileReference fileIn. $pkgfix" ;;
    pillar-markup-microdown|kasperosterbye-pharoaiactions)
        shared="$HERE/fixes/microdown-annotated-paragraph.st"
        python3 "$REPO/scripts/gen-image-fixes.py" --one "$shared" "$SCRATCH/paragraph.st" || fail_setup "$shared"
        pkgfix="'$SCRATCH/paragraph.st' asFileReference fileIn. $pkgfix" ;;
esac
isolation=(/usr/bin/env)
if [ "$label" = kasperosterbye-pharoaiactions ]; then
    # The live tests can use credentials that the package fetches at run time.
    [ -x /usr/bin/sandbox-exec ] || fail_setup "PharoAIActions requires a network sandbox"
    [[ "$PKG_READER_PORT" =~ ^[0-9]+$ ]] || fail_setup "Invalid web reader port"
    policy="(version 1)(allow default)(deny network*)(allow network-outbound (remote ip \"localhost:$PKG_READER_PORT\"))"
    if [ -n "${PKG_OLLAMA_PORT:-}" ]; then
        [[ "$PKG_OLLAMA_PORT" =~ ^[1-9][0-9]{0,4}$ ]] && [ "$PKG_OLLAMA_PORT" -le 65535 ] || fail_setup "Invalid Ollama port"
        policy+="(allow network-outbound (remote ip \"localhost:$PKG_OLLAMA_PORT\"))"
        export SUNIT_TIMEOUT_MULT=${SUNIT_TIMEOUT_MULT:-12}
    fi
    unset PKG_CAPTIONS_READY
    captions=${PKG_CAPTIONS_DIR:-$OUT/captions}
    if command -v yt-dlp >/dev/null && python3 "$HERE/fixtures/prepare-captions.py" "$captions" > "$OUT/log/$label.captions.log" 2>&1; then
        export PKG_CAPTIONS_READY=1
    else
        echo "[$ROW] Public captions unavailable. The subtitle test will report the error."
    fi
    isolation=(/usr/bin/sandbox-exec -p "$policy")
    pkgfix="'$HERE/before-load/pharoaiactions-test.st' asFileReference fileIn. $pkgfix"
fi
memory_ok prep
( cd "$SCRATCH" && exec timeout -k 10 600 "${isolation[@]}" "$COG" --headless "$COG_MEM" "$COG_FRAMES" "$img" eval --save \
    "'$REPO/scripts/pharo-headless-test/setup_fake_gui.st' asFileReference fileIn. '$REPO/scripts/pharo-image-fixes.st' asFileReference fileIn. ${pkgfix}1" ) \
    > "$OUT/log/$label.prep.log" 2>&1 < /dev/null &
VM_PID=$!; wait "$VM_PID"; prep_rc=$?; VM_PID=""
echo "[prep exit=$prep_rc]" >> "$OUT/log/$label.prep.log"
if [ "$prep_rc" -ne 0 ]; then
    row_out "PREP-FAIL rc=$prep_rc"
    echo "[$ROW] $label: PREP-FAIL rc=$prep_rc (log/$label.prep.log)"
    rm -rf "$SCRATCH"
    exit 0
fi

# 3. class list
classes=$OUT/res/$label.classes.txt
memory_ok class-list
fixtures=""
[ -f "$HERE/fixtures/$label.txt" ] && fixtures=$(grep -v '^#' "$HERE/fixtures/$label.txt" | awk 'NF { printf "%s%s", sep, $1; sep = "," }')
( cd "$SCRATCH" && SUNIT_PREFIX="$OUT/res/$label.list" PKG_PREFIXES="$test_prefix" PKG_REPO="$repo" PKG_FIXTURES="$fixtures" exec timeout -k 10 300 "${isolation[@]}" "$COG" --headless "$COG_MEM" "$COG_FRAMES" "$img" eval \
    "'$HERE/pkg_classes.st' asFileReference fileIn" ) >> "$OUT/log/$label.prep.log" 2>&1 < /dev/null &
VM_PID=$!; wait "$VM_PID"; VM_PID=""
rm -rf "$SCRATCH"
if [ ! -f "$OUT/res/$label.list_class_names.txt" ]; then
    row_out "CLASS-LIST-FAIL"
    echo "[$ROW] $label: no class list (log/$label.prep.log)"
    exit 0
fi
mv "$OUT/res/$label.list_class_names.txt" "$classes"
nclasses=$(awk 'NF { n++ } END { print n + 0 }' "$classes")
npackages=$(awk 'NF { n++ } END { print n + 0 }' "$OUT/res/$label.list_packages.txt" 2>/dev/null)
if [ "$nclasses" -eq 0 ]; then
    # 0 packages: the repository was not found in the image, or the lookup
    # failed (res/<label>.list_error.txt, res/<label>.list_repos.txt).
    row_out "NO-TEST-CLASSES packages=${npackages:-0}" 0
    echo "[$ROW] $label: no test class in the ${npackages:-0} loaded packages of the repository '$repo' and none with the package prefix '$test_prefix'"
    exit 0
fi

# Jadeite logs in as SystemUser and can unload projects.
# PharoLink launches a second VM outside the vmrun lock.
case "$label" in
    gemtalk-jadeiteforpharo)
        if [ "${PKG_DISPOSABLE_GEMSTONE:-0}" != 1 ]; then
            fail_setup "Jadeite needs a disposable GemStone server"
        fi ;;
    feenkcom-pharolink)
        if grep -qx PharoLinkObserverTest "$classes"; then
            fail_setup "PharoLinkObserverTest starts a second VM"
        fi ;;
esac

# 4. and 5. the tests, each VM on its own copy of the image
run_vm() {      # $1 = cog|ours
    local kind=$1 pre=$OUT/res/$label.$1 d s rc
    local executable=$OURS
    if [ "$kind" = x86 ]; then executable=$PKG_X86; fi
    scratch "$kind"; d=$SCRATCH
    cp "$img" "$d/pkg.image" && cp "${img%.image}.changes" "$d/pkg.changes" || fail_setup "copy of the package image"
    if [ "$label" = kasperosterbye-pharoaiactions ] && [ "${PKG_CAPTIONS_READY:-}" = 1 ]; then
        cp "$captions/captions.json" "$d/captions.json" || fail_setup "copy of the captions"
    fi
    for s in "$OUT/img"/*.sources; do ln "$s" "$d/" 2>/dev/null || cp "$s" "$d/" || fail_setup "copy of the sources file"; done
    # The clones of the load (the tests of a package can read files of its
    # repository).  Each VM gets a copy, so a test that writes there on one VM
    # does not change the start state of the other VM.  cp -c makes an APFS
    # clone, which takes no time and no space.
    if [ -d "$OUT/img/pharo-local" ]; then
        cp -cR "$OUT/img/pharo-local" "$d/pharo-local" 2>/dev/null || cp -R "$OUT/img/pharo-local" "$d/pharo-local" || fail_setup "copy of pharo-local"
    fi
    if [ "$label" = feenkcom-jslink ] || [ "$label" = hernanmd-biosmalltalk ]; then
        if [ -n "${PKG_GT_LIBS:-}" ]; then
            for lib in libProcess.dylib libBoxer.dylib; do
                cp "$PKG_GT_LIBS/$lib" "$d/" || fail_setup "copy of $lib"
            done
        fi
    fi
    if [ "$label" = feenkcom-jslink ]; then
        # Run the server only on the loopback interface. Keep a separate
        # runtime for each VM. The tests write into this directory.
        local runtime="$d/pharo-local/iceberg/$owner/$repo/js"
        cp -R "$runtime" "$d/js" || fail_setup "JSLink runtime"
        python3 - "$d/js/src/jslink/jslink_server.js" <<'PYTHON' || fail_setup "JSLink listen address"
import sys
from pathlib import Path
server = Path(sys.argv[1])
source = server.read_text()
call = "this.app.listen(this.listenPort, function"
if source.count(call) != 1:
    sys.exit("Check the JSLink listen address")
server.write_text(source.replace(call, "this.app.listen(this.listenPort, '127.0.0.1', function"))
PYTHON
        if [ -n "${PKG_JS_MODULES:-}" ]; then
            cp -cR "$PKG_JS_MODULES" "$d/js/node_modules" 2>/dev/null ||
                cp -R "$PKG_JS_MODULES" "$d/js/node_modules" || fail_setup "JSLink modules"
        else
            (cd "$d/js" && npm install --omit=dev --ignore-scripts --no-fund --no-audit) ||
                fail_setup "JSLink modules"
        fi
        PKG_NODE=$(command -v node) || fail_setup "Node.js"
        export PKG_NODE
    fi
    if [ "$label" = driolar-soccertheory-pharo ]; then
        cp "$d/pharo-local/iceberg/$owner/$repo/socxml/soccerML.dtd" "$d/" || fail_setup "SoccerML DTD"
    fi
    if [ "$label" = neerja-1984-pam-gsoc-25-project ]; then
        # Phausto installs the libraries for the VM that loads the image.
        # Its checkout also has the Intel build for the second JIT.
        local phaus="$d/pharo-local/iceberg/lucretiomsp/phausto"
        if [ -d "$OUT/img/TurboSamples" ]; then
            cp -R "$OUT/img/TurboSamples" "$d/" || fail_setup "PAM samples"
        fi
        if [ "$kind" = x86 ] && [ "$(uname -s)" = Darwin ]; then
            mkdir -p "$d/librariesBundle" || fail_setup "PAM Intel library directory"
            unzip -q "$phaus/librariesBundle_mac_intel.zip" 'lib*.dylib' 'faustLibs/*' \
                -d "$d/librariesBundle" || fail_setup "PAM Intel libraries"
            local bundle="$d/librariesBundle"
            mkdir "$bundle/native" && mv "$bundle/libportaudio.dylib" "$bundle/native/" &&
                clang -arch x86_64 -dynamiclib -Wall -Wextra \
                    -Wl,-reexport_library,"$bundle/native/libportaudio.dylib" \
                    -Wl,-rpath,@loader_path/native -install_name @loader_path/libportaudio.dylib \
                    "$HERE/pam-output.c" -o "$bundle/libportaudio.dylib" ||
                fail_setup "PAM output device"
        elif [ -d "$OUT/img/librariesBundle" ]; then
            cp -R "$OUT/img/librariesBundle" "$d/" || fail_setup "PAM libraries"
        fi
        # The stereo test needs ten valid WAV files. Keep them in the test directory.
        python3 - "$d" <<'PYTHON' || fail_setup "PAM number samples"
from pathlib import Path
import sys
import wave

directory = Path(sys.argv[1]) / "numbers"
directory.mkdir()
for index in range(10):
    with wave.open(str(directory / f"{index}.wav"), "wb") as sample:
        sample.setparams((1, 2, 44100, 0, "NONE", "NONE"))
        sample.writeframes(bytes(8820))
PYTHON
    fi
    if [ "$label" = erikonbike-codeparadise ]; then
        # Each VM encodes its own messages. Stop it before the client starts.
        local server=("$executable")
        if [ "$kind" = cog ]; then server=("$COG" --headless "$COG_MEM" "$COG_FRAMES"); fi
        export PKG_CP_RESULTS="$d/client-replies"
        local packets="$d/client-messages" log="$OUT/log/$label.$kind.client.log"
        memory_ok "$kind-encode"
        ( cd "$d" && PKG_ROUNDTRIP="$packets" exec timeout 90 "${server[@]}" "$d/pkg.image" eval \
            "'$HERE/fixtures/codeparadise-messages.st' asFileReference fileIn" ) > "$log" 2>&1 || fail_setup "CodeParadise messages"
        memory_ok "$kind-client"
        ( cd "$d" && exec timeout 60 "$cp_python" "$HERE/fixtures/codeparadise-client" \
            "$cp_node/client-environment.image" "$cp_node/cp-node.js" "$packets" "$PKG_CP_RESULTS" ) >> "$log" 2>&1 || fail_setup "CodeParadise client"
    fi
    cp "$classes" "${pre}_class_names.txt" || fail_setup "copy of the class list"
    memory_ok "$kind"
    if [ "$kind" = cog ]; then
        ( cd "$d" && SUNIT_PREFIX="$pre" exec timeout -k 10 "$TEST_TIMEOUT" "${isolation[@]}" "$COG" --headless "$COG_MEM" "$COG_FRAMES" "$d/pkg.image" eval "$RUNNER_EXPR" ) \
            > "$OUT/log/$label.cog.log" 2>&1 < /dev/null &
    else
        ( cd "$d" && SUNIT_PREFIX="$pre" PHARO_EVAL_NO_SUNIT_MARKER=1 exec timeout -k 10 "$TEST_TIMEOUT" "${isolation[@]}" "$executable" "$d/pkg.image" eval "$RUNNER_EXPR" ) \
            > "$OUT/log/$label.$kind.log" 2>&1 < /dev/null &
    fi
    VM_PID=$!; wait "$VM_PID"; rc=$?; VM_PID=""
    trim_log "$OUT/log/$label.$kind.log"
    echo "[exit=$rc]" >> "$OUT/log/$label.$kind.log"
    rm -rf "$d"
    VM_RC=$rc
}
echo "[$ROW] $label: $nclasses test classes, stock Cog ($(date +%H:%M:%S))"
run_vm cog;  cog_rc=$VM_RC
echo "[$ROW] $label: our VM ($(date +%H:%M:%S))"
run_vm ours; ours_rc=$VM_RC

if [ -n "${PKG_X86:-}" ]; then
    echo "[$ROW] $label: x86_64 ($(date +%H:%M:%S))"
    run_vm x86; x86_rc=$VM_RC
    status_list "$OUT/res/$label.x86_test_detail.txt" > "$OUT/res/$label.x86.status"
    x86_total=$(totals "$OUT/res/$label.x86_test_results.txt")
    echo "[exit=$x86_rc] $x86_total" > "$OUT/res/$label.x86.totals"
fi

# 6. summary
c=$(totals "$OUT/res/$label.cog_test_results.txt"); o=$(totals "$OUT/res/$label.ours_test_results.txt")
status_list "$OUT/res/$label.cog_test_detail.txt"  > "$OUT/res/$label.cog.status"
status_list "$OUT/res/$label.ours_test_detail.txt" > "$OUT/res/$label.ours.status"
LC_ALL=C comm -3 "$OUT/res/$label.cog.status" "$OUT/res/$label.ours.status" > "$OUT/res/$label.diff"
# The state is "ok" only when the two VMs ran the full list.  A VM that
# stopped in the middle gives no comparison.
state=ok
case "$c" in INCOMPLETE*|NO-RESULT) state="COG-INCOMPLETE" ;; esac
case "$o" in INCOMPLETE*|NO-RESULT) [ "$state" = ok ] && state="OURS-INCOMPLETE" || state="BOTH-INCOMPLETE" ;; esac
clean=no
if [ "$state" = ok ]; then
    d=$(sed 's/^	//' "$OUT/res/$label.diff" | awk '{ print $1 }' | LC_ALL=C sort -u | awk 'END { print NR }')
    nonpass=$(( $(nonpass_total "$OUT/res/$label.cog_test_results.txt") + $(nonpass_total "$OUT/res/$label.ours_test_results.txt") ))
    [ "$d" -eq 0 ] && [ "$nonpass" -eq 0 ] && [ "$cog_rc" -eq 0 ] && [ "$ours_rc" -eq 0 ] && clean=yes
else
    d=-
fi
if [ -n "${PKG_X86:-}" ]; then
    LC_ALL=C comm -3 "$OUT/res/$label.ours.status" "$OUT/res/$label.x86.status" > "$OUT/res/$label.arch.diff"
    case "$x86_total" in INCOMPLETE*|NO-RESULT) state=X86-INCOMPLETE ;; esac
    if [ "$x86_rc" -ne 0 ] || [ -s "$OUT/res/$label.arch.diff" ] || [ "$state" != ok ] \
        || [ "$x86_total" != "$o" ]; then
        clean=no
    fi
fi
# Do not discard the image if a detail file or completion marker is missing.
if [ "$clean" = yes ]; then
    python3 "$HERE/row-state.py" --check-row "$OUT" "$label" "$state" "$nclasses" \
        "$c" "$o" "$d" "$cog_rc" "$ours_rc" || clean=no
fi
row_out "$state" "$nclasses" "$c" "$o" "$d" "$cog_rc" "$ours_rc"
intel_result=""
if [ -n "${PKG_X86:-}" ]; then
    intel_result=" x86[$x86_total exit=$x86_rc]"
fi
echo "[$ROW] $label: $state cog[$c] ours[$o]$intel_result different=$d clean=$clean ($(date +%H:%M:%S))"

case "$KEEP_IMAGES" in
    all)  ;;
    none) rm -f "$img" "${img%.image}.changes" "$loaded" "${loaded%.image}.changes" ;;
    *)    [ "$clean" = yes ] && rm -f "$img" "${img%.image}.changes" "$loaded" "${loaded%.image}.changes" ;;
esac
exit 0
