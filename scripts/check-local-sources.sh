#!/usr/bin/env bash
# Checks that a dependency given as a local source tree
# (-DFETCHCONTENT_SOURCE_DIR_<NAME>=<path>) is used without any download.
#
# Usage: scripts/check-local-sources.sh <Catch2 source tree> [<JUCE source tree>]
#
# Every configure below runs with an empty download cache and with all
# downloads sent to a closed local port, so any attempt to download fails.
#   1. Without a local source tree, configuring must fail. This shows that
#      downloads are really blocked.
#   2. With the Catch2 tree (spatial_core and its tests, no JUCE), configuring
#      must succeed and leave the download cache empty.
#   3. With the JUCE tree (plugin, no tests), the same. Skipped when no JUCE
#      tree is given. This step builds JUCE's helper tool and takes about
#      15 seconds.

set -euo pipefail

if [[ $# -lt 1 || $# -gt 2 ]]; then
    echo "usage: $0 <Catch2 source tree> [<JUCE source tree>]" >&2
    exit 2
fi

catch2_source=$(realpath "$1")
juce_source=""
[[ $# -eq 2 ]] && juce_source=$(realpath "$2")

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

failures=0

if configure blocked -DSPATIAL_BUILD_PLUGIN=OFF; then
    echo "FAIL: configuring without a local source tree succeeded, so downloads are not blocked" >&2
    failures=$((failures + 1))
else
    echo "ok: without a local source tree the download is attempted and fails (downloads are blocked)"
fi

if configure catch2 -DSPATIAL_BUILD_PLUGIN=OFF -DFETCHCONTENT_SOURCE_DIR_CATCH2="$catch2_source" && cache_is_empty catch2; then
    echo "ok: Catch2 from $catch2_source, nothing downloaded"
else
    echo "FAIL: Catch2 from a local source tree" >&2
    tail -n 20 "$work/catch2/log" >&2
    failures=$((failures + 1))
fi

if [[ -n "$juce_source" ]]; then
    if configure juce -DSPATIAL_BUILD_TESTS=OFF -DFETCHCONTENT_SOURCE_DIR_JUCE="$juce_source" && cache_is_empty juce; then
        echo "ok: JUCE from $juce_source, nothing downloaded"
    else
        echo "FAIL: JUCE from a local source tree" >&2
        tail -n 20 "$work/juce/log" >&2
        failures=$((failures + 1))
    fi
else
    echo "skipped: JUCE (no source tree given)"
fi

exit $((failures > 0 ? 1 : 0))
