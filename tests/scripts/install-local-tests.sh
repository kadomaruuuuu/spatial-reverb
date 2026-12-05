#!/usr/bin/env bash
# Tests of scripts/install-local.sh (Linux only, run by ctest).
#
# Usage: tests/scripts/install-local-tests.sh <path to scripts/install-local.sh>
#
# Installs a made-up build (a bundle folder and an executable, not the real
# plug-in) into temporary folders through SPATIAL_VST3_DIR and SPATIAL_BIN_DIR,
# and checks what is left there: after a fresh install, after replacing a
# folder and a symbolic link, with and without mv --exchange, and when a step
# fails or the script is stopped part way. mv and cp are replaced by small
# wrappers placed first in PATH to take --exchange away and to make steps fail.

set -euo pipefail

if [[ $# -ne 1 ]]; then
    echo "usage: $0 <scripts/install-local.sh>" >&2
    exit 2
fi
script=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")

work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT

real_mv=$(command -v mv)
real_cp=$(command -v cp)
failures=0

fail() {
    echo "FAILED: $*" >&2
    failures=$((failures + 1))
}

# A made-up release build whose bundle and Standalone say "$1".
make_build() {
    local build=$1 label=$2
    local artefacts="$build/plugin/SpatialReverb_artefacts/Release"
    local resources="$artefacts/VST3/Spatial Reverb.vst3/Contents/Resources"
    mkdir -p "$resources" "$artefacts/Standalone"
    printf '{\n  "Version": "%s",\n}\n' "$label" > "$resources/moduleinfo.json"
    printf '#!/bin/sh\necho %s\n' "$label" > "$artefacts/Standalone/Spatial Reverb"
    chmod +x "$artefacts/Standalone/Spatial Reverb"
}

# Wrappers: mv without --exchange (and, with FAIL_SECOND_MOVE=1, failing to
# rename the new copy to the real name; with STOP_ON_SECOND_MOVE=1, stopping
# the script with SIGTERM there), and cp that fails after copying.
wrappers="$work/wrappers"
mkdir -p "$wrappers"
cat > "$wrappers/mv" << EOF
#!/usr/bin/env bash
if [[ "\${1:-}" == --help ]]; then
    "$real_mv" --help | grep -v -- --exchange
    exit 0
fi
for argument in "\$@"; do
    if [[ "\$argument" == --exchange ]]; then
        echo "mv: unrecognized option '--exchange'" >&2
        exit 1
    fi
done
source_name=\${@: -2:1}
if [[ "\$source_name" == *.installing.* ]]; then
    if [[ "\${STOP_ON_SECOND_MOVE:-}" == 1 ]]; then
        kill -TERM "\$PPID"
        exit 1
    fi
    if [[ "\${FAIL_SECOND_MOVE:-}" == 1 ]]; then
        echo "mv: made to fail by the test" >&2
        exit 1
    fi
fi
exec "$real_mv" "\$@"
EOF
cat > "$wrappers/cp" << EOF
#!/usr/bin/env bash
"$real_cp" "\$@"
echo "cp: made to fail by the test" >&2
exit 1
EOF
mkdir -p "$work/cp-fails"
"$real_mv" "$wrappers/cp" "$work/cp-fails/cp"
# A wrapper that only watches: when the new copy is renamed to the real name,
# it notes in GAP_LOG if the real name was missing at that moment (the old
# installation already deleted or renamed away).
mkdir -p "$work/watch"
cat > "$work/watch/mv" << EOF
#!/usr/bin/env bash
if [[ \$# -ge 2 ]]; then
    source_name=\${@: -2:1}
    destination_name=\${@: -1}
    if [[ "\$source_name" == *.installing.* && ! -e "\$destination_name" && ! -L "\$destination_name" ]]; then
        echo "\$destination_name" >> "\$GAP_LOG"
    fi
fi
exec "$real_mv" "\$@"
EOF
# A wrapper whose help is cut off by a reader that stops early: it writes
# mv's help (with --exchange), waits, and writes it again, which ends it with
# SIGPIPE when the reader has already stopped (as grep -q does at the first
# match). Other calls go to the watching wrapper.
mkdir -p "$work/cut-help"
cat > "$work/cut-help/mv" << EOF
#!/usr/bin/env bash
if [[ "\${1:-}" == --help ]]; then
    "$real_mv" --help
    sleep 0.2
    "$real_mv" --help
    exit
fi
exec "$work/watch/mv" "\$@"
EOF
chmod +x "$wrappers/mv" "$work/cp-fails/cp" "$work/watch/mv" "$work/cut-help/mv"

old_build="$work/old-build"
new_build="$work/new-build"
make_build "$old_build" old
make_build "$new_build" new

# Runs the script with the destinations of case $1. Extra arguments are
# environment settings (NAME=value) for the run.
run_install() {
    local destinations=$1 build=$2
    shift 2
    env "$@" SPATIAL_VST3_DIR="$destinations/vst3" SPATIAL_BIN_DIR="$destinations/bin" \
        bash "$script" "$build" > "$destinations/output.txt" 2>&1
}

# Checks that case $1 holds the installation of build $2 and nothing else.
check_installed() {
    local destinations=$1 label=$2 what=$3
    local bundle="$destinations/vst3/Spatial Reverb.vst3"
    if [[ -L "$bundle" || ! -d "$bundle" ]]; then
        fail "$what: the bundle is not a folder"
    elif ! grep -q "\"Version\": \"$label\"" "$bundle/Contents/Resources/moduleinfo.json"; then
        fail "$what: the bundle is not the $label one"
    fi
    if [[ -e "$bundle/stale-file" ]]; then
        fail "$what: a file of the replaced bundle is left in it"
    fi
    if [[ "$("$destinations/bin/spatial-reverb")" != "$label" ]]; then
        fail "$what: the Standalone is not the $label one"
    fi
    local left
    left=$(find "$destinations/vst3" "$destinations/bin" -mindepth 1 -maxdepth 1 -name '.*' -printf '%f\n')
    if [[ -n "$left" ]]; then
        fail "$what: temporary names are left: $left"
    fi
}

# A case with the old build installed (as a folder, or as a symbolic link to
# the old build's bundle, as during development).
prepare_case() {
    local destinations=$1 kind=$2
    mkdir -p "$destinations"
    run_install "$destinations" "$old_build" || fail "$destinations: installing the old build failed"
    if [[ "$kind" == link ]]; then
        rm -rf -- "$destinations/vst3/Spatial Reverb.vst3"
        ln -s "$old_build/plugin/SpatialReverb_artefacts/Release/VST3/Spatial Reverb.vst3" \
            "$destinations/vst3/Spatial Reverb.vst3"
    else
        touch "$destinations/vst3/Spatial Reverb.vst3/stale-file"
    fi
}

# 1. A fresh install.
case_dir="$work/fresh"
mkdir -p "$case_dir"
run_install "$case_dir" "$new_build" || fail "fresh install: the script failed"
check_installed "$case_dir" new "fresh install"
grep -q "installed Spatial Reverb new" "$case_dir/output.txt" || fail "fresh install: the version is not reported"

# 2. Replacing a folder and a symbolic link, with mv --exchange where this
# system has it, and without it. With --exchange, the real name is never
# missing: the watching wrapper finds it in place when the new copy takes it.
system_can_exchange=false
if [[ "$(mv --help 2> /dev/null)" == *--exchange* ]]; then
    system_can_exchange=true
else
    echo "note: this system's mv has no --exchange; the one-step replacement was not tested" >&2
fi
for path_kind in system no-exchange; do
    for kind in folder link; do
        case_dir="$work/replace-$path_kind-$kind"
        prepare_case "$case_dir" "$kind"
        gap_log="$case_dir/gaps.txt"
        : > "$gap_log"
        if [[ "$path_kind" == no-exchange ]]; then
            extra=(PATH="$wrappers:$PATH")
        else
            extra=(PATH="$work/watch:$PATH" GAP_LOG="$gap_log")
        fi
        run_install "$case_dir" "$new_build" "${extra[@]}" || fail "replacing a $kind ($path_kind): the script failed"
        check_installed "$case_dir" new "replacing a $kind ($path_kind)"
        if [[ ! -f "$old_build/plugin/SpatialReverb_artefacts/Release/VST3/Spatial Reverb.vst3/Contents/Resources/moduleinfo.json" ]]; then
            fail "replacing a $kind ($path_kind): the target of the symbolic link was changed"
        fi
        if [[ "$path_kind" == system ]] && $system_can_exchange && [[ -s "$gap_log" ]]; then
            fail "replacing a $kind ($path_kind): the real name was missing while the new copy was put in place: $(tr '\n' ' ' < "$gap_log")"
        fi
    done
done

# 2b. mv's help is cut off by SIGPIPE after --exchange: the script still
# replaces in one step. (It used to read the help through grep -q under
# pipefail, and then took this mv for one without --exchange.)
if $system_can_exchange; then
    case_dir="$work/replace-cut-help"
    prepare_case "$case_dir" folder
    gap_log="$case_dir/gaps.txt"
    : > "$gap_log"
    run_install "$case_dir" "$new_build" PATH="$work/cut-help:$PATH" GAP_LOG="$gap_log" || fail "help cut off: the script failed"
    check_installed "$case_dir" new "help cut off"
    if [[ -s "$gap_log" ]]; then
        fail "help cut off: the real name was missing while the new copy was put in place: $(tr '\n' ' ' < "$gap_log")"
    fi
fi

# 3. Without --exchange, the second rename fails: the old installation stays.
case_dir="$work/second-move-fails"
prepare_case "$case_dir" folder
if run_install "$case_dir" "$new_build" PATH="$wrappers:$PATH" FAIL_SECOND_MOVE=1; then
    fail "second rename fails: the script did not report the failure"
fi
grep -q "the old one is kept" "$case_dir/output.txt" || fail "second rename fails: no message"
rm -f -- "$case_dir/vst3/Spatial Reverb.vst3/stale-file"
check_installed "$case_dir" old "second rename fails"

# 4. The script is stopped (SIGTERM) between the two renames: the trap puts
# the old installation back.
case_dir="$work/stopped"
prepare_case "$case_dir" folder
if run_install "$case_dir" "$new_build" PATH="$wrappers:$PATH" STOP_ON_SECOND_MOVE=1; then
    fail "stopped part way: the script did not fail"
fi
rm -f -- "$case_dir/vst3/Spatial Reverb.vst3/stale-file"
check_installed "$case_dir" old "stopped part way"

# 5. The copy fails: the destination is not touched.
case_dir="$work/copy-fails"
prepare_case "$case_dir" folder
if run_install "$case_dir" "$new_build" PATH="$work/cp-fails:$PATH"; then
    fail "copy fails: the script did not fail"
fi
rm -f -- "$case_dir/vst3/Spatial Reverb.vst3/stale-file"
check_installed "$case_dir" old "copy fails"

if [[ $failures -ne 0 ]]; then
    echo "$failures check(s) failed" >&2
    exit 1
fi
echo "install-local.sh: all checks passed"
