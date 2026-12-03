#!/usr/bin/env bash
# Checks that dependencies given as local copies are used without any
# download: source trees (-DFETCHCONTENT_SOURCE_DIR_<NAME>=<path>) and the
# HRTF data set (-DSPATIAL_HRTF_SOFA_SOURCE=<file>).
#
# Usage: scripts/check-local-sources.sh --hrtf <SOFA file> <Catch2 source tree> [<JUCE source tree>]
#
# The SOFA file is RIEC_hrir_subject_080.sofa (docs/references.md 3), for
# example the one in the download cache. Every configure needs it, since the
# HRTF data is part of every build.
#
# Every configure below runs with an empty download cache and with all
# downloads sent to a closed local port, so any attempt to download fails.
#   1. Without local copies, configuring must fail. This shows that downloads
#      are really blocked.
#   2. With the Catch2 tree but without the SOFA file, configuring must fail
#      at the download of the HRTF data set.
#   3. With the Catch2 tree and a file of the wrong content as the SOFA file,
#      configuring must fail at its SHA-256.
#   4. With the Catch2 tree and the SOFA file (spatial_core and its tests, no
#      JUCE), configuring must succeed and leave the download cache empty.
#   5. With the JUCE tree and the SOFA file (plugin, no tests), the same.
#      Skipped when no JUCE tree is given. This step builds JUCE's helper tool
#      and takes about 15 seconds.

set -euo pipefail

usage() {
    echo "usage: $0 --hrtf <SOFA file> <Catch2 source tree> [<JUCE source tree>]" >&2
    exit 2
}

[[ $# -ge 3 && $1 == --hrtf ]] || usage
[[ $# -le 4 ]] || usage
sofa_file=$(realpath "$2")
shift 2

catch2_source=$(realpath "$1")
juce_source=""
[[ $# -eq 2 ]] && juce_source=$(realpath "$2")

if [[ ! -f "$sofa_file" ]]; then
    echo "error: not a file: $sofa_file" >&2
    exit 2
fi
for tree in "$catch2_source" $juce_source; do
    if [[ ! -f "$tree/CMakeLists.txt" ]]; then
        echo "error: not a source tree: $tree" >&2
        exit 2
    fi
done

repo_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

# Port 9 (discard) has no listener here: a download fails at once.
blocked_proxy=http://127.0.0.1:9
export http_proxy=$blocked_proxy https_proxy=$blocked_proxy all_proxy=$blocked_proxy
export HTTP_PROXY=$blocked_proxy HTTPS_PROXY=$blocked_proxy ALL_PROXY=$blocked_proxy
unset no_proxy NO_PROXY SPATIAL_DOWNLOAD_CACHE

configure() {
    local name=$1
    shift
    mkdir -p "$work/$name/cache"
    cmake -S "$repo_root" -B "$work/$name/build" -G Ninja \
        -DSPATIAL_DOWNLOAD_CACHE="$work/$name/cache" "$@" > "$work/$name/log" 2>&1
}

cache_is_empty() {
    [[ -z "$(ls -A "$work/$1/cache")" ]]
}

# CMake wraps long error messages over lines: compare with runs of spaces and
# line breaks made into one space.
log_has() {
    tr -s ' \n' '  ' < "$work/$1/log" | grep -qF -- "$2"
}

failures=0

if configure blocked -DSPATIAL_BUILD_PLUGIN=OFF; then
    echo "FAIL: configuring without local copies succeeded, so downloads are not blocked" >&2
    failures=$((failures + 1))
else
    echo "ok: without local copies the download is attempted and fails (downloads are blocked)"
fi

if configure hrtf-blocked -DSPATIAL_BUILD_PLUGIN=OFF -DFETCHCONTENT_SOURCE_DIR_CATCH2="$catch2_source"; then
    echo "FAIL: configuring without the SOFA file succeeded, so the HRTF data set does not need a download" >&2
    failures=$((failures + 1))
elif log_has hrtf-blocked "could not download https://www.riec.tohoku.ac.jp/pub/hrtf/data/RIEC_hrir_subject_080.sofa"; then
    echo "ok: without the SOFA file the HRTF data set is downloaded, which fails"
else
    echo "FAIL: configuring without the SOFA file failed, but not at the download of the HRTF data set" >&2
    tail -n 20 "$work/hrtf-blocked/log" >&2
    failures=$((failures + 1))
fi

printf 'not the HRTF data set\n' > "$work/wrong.sofa"
if configure hrtf-wrong -DSPATIAL_BUILD_PLUGIN=OFF -DFETCHCONTENT_SOURCE_DIR_CATCH2="$catch2_source" \
    -DSPATIAL_HRTF_SOFA_SOURCE="$work/wrong.sofa"; then
    echo "FAIL: a SOFA file of the wrong content was accepted" >&2
    failures=$((failures + 1))
elif log_has hrtf-wrong "(SPATIAL_HRTF_SOFA_SOURCE) has the SHA-256"; then
    echo "ok: a SOFA file of the wrong content is refused at its SHA-256"
else
    echo "FAIL: a SOFA file of the wrong content was refused, but not at its SHA-256" >&2
    tail -n 20 "$work/hrtf-wrong/log" >&2
    failures=$((failures + 1))
fi

if configure catch2 -DSPATIAL_BUILD_PLUGIN=OFF -DFETCHCONTENT_SOURCE_DIR_CATCH2="$catch2_source" \
    -DSPATIAL_HRTF_SOFA_SOURCE="$sofa_file" && cache_is_empty catch2; then
    echo "ok: Catch2 from $catch2_source and the HRTF data set from $sofa_file, nothing downloaded"
else
    echo "FAIL: Catch2 from a local source tree with the local SOFA file" >&2
    tail -n 20 "$work/catch2/log" >&2
    failures=$((failures + 1))
fi

if [[ -n "$juce_source" ]]; then
    if configure juce -DSPATIAL_BUILD_TESTS=OFF -DFETCHCONTENT_SOURCE_DIR_JUCE="$juce_source" \
        -DSPATIAL_HRTF_SOFA_SOURCE="$sofa_file" && cache_is_empty juce; then
        echo "ok: JUCE from $juce_source and the HRTF data set from $sofa_file, nothing downloaded"
    else
        echo "FAIL: JUCE from a local source tree with the local SOFA file" >&2
        tail -n 20 "$work/juce/log" >&2
        failures=$((failures + 1))
    fi
else
    echo "skipped: JUCE (no source tree given)"
fi

exit $((failures > 0 ? 1 : 0))
