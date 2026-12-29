#!/bin/bash
# Keep all branches and tags. Each test needs a specific revision.
set -eu
root=${1:?Specify a directory for the test repositories}
mkdir -p "$root"
for name in \
    test-noproject-nosource-noproperties-filetree \
    test-noproject-nosource-properties-filetree \
    test-noproject-nosource-properties-tonel \
    test-noproject-source-noproperties-filetree \
    test-noproject-source-properties-filetree \
    test-noproject-source-properties-tonel \
    test-project-nosource-properties-filetree \
    test-project-nosource-properties-tonel \
    test-project-source-properties-filetree \
    test-project-source-properties-tonel \
; do
    mirror="$root/$name.git"
    if ! git --git-dir="$mirror" rev-parse --verify HEAD >/dev/null 2>&1; then
        GIT_TERMINAL_PROMPT=0 git clone --quiet --bare "https://github.com/pharo-vcs/$name.git" "$mirror"
    fi
done
