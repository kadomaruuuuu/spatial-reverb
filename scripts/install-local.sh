#!/usr/bin/env bash
# Installs the release build for the owner of this machine (Linux only).
#
# Usage: scripts/install-local.sh [build folder]
#
# Copies the VST3 bundle to $SPATIAL_VST3_DIR (default ~/.vst3) and the
# Standalone application to $SPATIAL_BIN_DIR (default ~/.local/bin) as
# "spatial-reverb". The build folder defaults to build/release; build it first
# (cmake --preset release && cmake --build --preset release).
#
# The bundle replaces whatever is at the destination, including the symbolic
# link to build/release that was used during development: after this, a new
# build no longer changes the plug-in that the DAWs load. Each copy is made
# under a temporary name next to the destination and then renamed, so a DAW
# that scans the folder meanwhile never sees half a bundle.
#
# The build contains the RIEC HRTF data, which must not be given to others
# (docs/requirements.md 6.6): install it only on your own machine and do not
# copy the installed files elsewhere.

set -euo pipefail

if [[ "$(uname -s)" != Linux ]]; then
    echo "error: this script installs on Linux only" >&2
    exit 2
fi
if [[ $# -gt 1 ]]; then
    echo "usage: $0 [build folder]" >&2
    exit 2
fi

repository=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
build=${1:-$repository/build/release}
artefacts="$build/plugin/SpatialReverb_artefacts/Release"
bundle="$artefacts/VST3/Spatial Reverb.vst3"
standalone="$artefacts/Standalone/Spatial Reverb"
vst3_dir=${SPATIAL_VST3_DIR:-$HOME/.vst3}
bin_dir=${SPATIAL_BIN_DIR:-$HOME/.local/bin}

if [[ ! -d "$bundle" || ! -x "$standalone" ]]; then
    echo "error: no release build in $build (expected \"$bundle\" and \"$standalone\")" >&2
    exit 1
fi

# Copies $1 to $2 through a temporary name in the same folder, then replaces $2.
replace() {
    local source=$1 destination=$2
    local temporary
    temporary="$(dirname "$destination")/.$(basename "$destination").installing.$$"
    rm -rf -- "$temporary"
    cp -R -- "$source" "$temporary"
    rm -rf -- "$destination"
    mv -- "$temporary" "$destination"
}

mkdir -p -- "$vst3_dir" "$bin_dir"
replace "$bundle" "$vst3_dir/Spatial Reverb.vst3"
replace "$standalone" "$bin_dir/spatial-reverb"

version=$(sed -n 's/^  "Version": "\(.*\)",$/\1/p' "$vst3_dir/Spatial Reverb.vst3/Contents/Resources/moduleinfo.json" 2>/dev/null | head -n 1 || true)
echo "installed Spatial Reverb ${version:-(version unknown)}"
echo "  VST3:       $vst3_dir/Spatial Reverb.vst3"
echo "  Standalone: $bin_dir/spatial-reverb"
