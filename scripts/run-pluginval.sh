#!/usr/bin/env bash
# Validates the VST3 plugin with pluginval (Linux).
#
# Usage: scripts/run-pluginval.sh <path to "Spatial Reverb.vst3"> [strictness] [extra pluginval options...]
#
# pluginval v1.0.4 is downloaded once into $SPATIAL_DOWNLOAD_CACHE (default:
# .cache/downloads in the repository) and checked against its SHA-256.
# Without a display (DISPLAY / WAYLAND_DISPLAY unset) the GUI tests are
# skipped with --skip-gui-tests, and the script says so.

set -euo pipefail

if [[ $# -lt 1 ]]; then
    echo "usage: $0 <plugin.vst3> [strictness] [extra pluginval options...]" >&2
    exit 2
fi

plugin=$1
strictness=${2:-5}
shift
[[ $# -gt 0 ]] && shift
extra_args=("$@")

if [[ ! -e "$plugin" ]]; then
    echo "error: plugin not found: $plugin" >&2
    exit 2
fi

version=1.0.4
archive_name="pluginval-${version}-Linux.zip"
archive_url="https://github.com/Tracktion/pluginval/releases/download/v${version}/pluginval_Linux.zip"
archive_sha256=c01c49d8063965c4c2dea8324468336768f5c9139e0b1caebde14c2400b55352

repo_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cache=${SPATIAL_DOWNLOAD_CACHE:-"$repo_root/.cache/downloads"}
archive="$cache/$archive_name"
tool_dir="$cache/pluginval-${version}"
tool="$tool_dir/pluginval"

mkdir -p "$cache"

if [[ -f "$archive" ]] && ! echo "$archive_sha256  $archive" | sha256sum --check --status; then
    echo "pluginval archive has the wrong hash, downloading it again" >&2
    rm -f "$archive"
    rm -rf "$tool_dir"
fi

if [[ ! -f "$archive" ]]; then
    echo "downloading pluginval v$version" >&2
    curl --fail --location --silent --show-error --retry 3 --output "$archive.part" "$archive_url"
    if ! echo "$archive_sha256  $archive.part" | sha256sum --check --status; then
        rm -f "$archive.part"
        echo "error: downloaded pluginval does not match the expected SHA-256" >&2
        exit 1
    fi
    mv "$archive.part" "$archive"
fi

if [[ ! -x "$tool" ]]; then
    rm -rf "$tool_dir"
    mkdir -p "$tool_dir"
    unzip -q "$archive" -d "$tool_dir"
    chmod +x "$tool"
fi

gui_args=()
if [[ -z "${DISPLAY:-}" && -z "${WAYLAND_DISPLAY:-}" ]]; then
    echo "pluginval: no display, the GUI tests are skipped (--skip-gui-tests)" >&2
    gui_args=(--skip-gui-tests)
fi

echo "pluginval v$version, strictness $strictness: $plugin" >&2
exec "$tool" \
    --strictness-level "$strictness" \
    --timeout-ms 120000 \
    "${gui_args[@]}" \
    "${extra_args[@]}" \
    --validate "$plugin"
