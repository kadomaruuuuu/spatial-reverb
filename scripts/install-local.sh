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
# build no longer changes the plug-in that the DAWs load.
#
# How a DAW that scans the folder meanwhile sees it: each copy is made under a
# temporary name next to the destination (".<name>.installing.<pid>"), so the
# scan never sees half a copy under the real name. The copy then takes the
# place of what was there in one step, with mv --exchange (GNU coreutils 9.5
# and later; renameat2 with RENAME_EXCHANGE), so the real name always holds
# either the old or the new installation. Where mv cannot exchange, the old
# one is first renamed to ".<name>.previous.<pid>" and the copy renamed to the
# real name: between those two renames (no copying) the name is missing, and
# if the second one fails, the old one is put back. Only then is the old one
# deleted. When anything fails, the destination keeps the old installation
# and the temporary names are removed.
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

# The names of the copy being installed. When the script stops part way, the
# trap puts the old installation back under the real name if it was renamed
# away, and removes the temporary copy.
destination=
temporary=
previous=
exists() {
    [[ -e "$1" || -L "$1" ]]
}
cleanup() {
    if [[ -n "$previous" ]] && exists "$previous" && ! exists "$destination"; then
        mv -T -- "$previous" "$destination" || true
    fi
    if [[ -n "$temporary" ]]; then
        rm -rf -- "$temporary"
    fi
}
trap cleanup EXIT

# The help is read whole before it is searched. Piped into grep -q under
# pipefail, mv could be ended by SIGPIPE when grep stopped at the first match
# before mv had written the rest (the help is longer than one pipe write),
# and the pipeline then failed although this mv has --exchange.
can_exchange=false
if [[ "$(mv --help 2> /dev/null)" == *--exchange* ]]; then
    can_exchange=true
fi

# Copies $1 to $2 through a temporary name in the same folder, then puts the
# copy in place of $2 (see the top of this file).
replace() {
    local source=$1 folder name
    destination=$2
    folder=$(dirname "$destination")
    name=$(basename "$destination")
    temporary="$folder/.$name.installing.$$"
    previous="$folder/.$name.previous.$$"
    rm -rf -- "$temporary" "$previous"
    cp -R -- "$source" "$temporary"

    if ! exists "$destination"; then
        mv -T -- "$temporary" "$destination"
        temporary=
        return
    fi
    # One step: the real name holds the new copy, the temporary name the old one.
    if $can_exchange && mv -T --exchange -- "$temporary" "$destination" 2> /dev/null; then
        rm -rf -- "$temporary"
        temporary=
        return
    fi
    # Two steps, putting the old one back if the second fails.
    mv -T -- "$destination" "$previous"
    if ! mv -T -- "$temporary" "$destination"; then
        mv -T -- "$previous" "$destination"
        previous=
        echo "error: could not put the new copy in place of $destination; the old one is kept" >&2
        exit 1
    fi
    rm -rf -- "$previous"
    previous=
    temporary=
}

mkdir -p -- "$vst3_dir" "$bin_dir"
replace "$bundle" "$vst3_dir/Spatial Reverb.vst3"
replace "$standalone" "$bin_dir/spatial-reverb"

version=$(sed -n 's/^  "Version": "\(.*\)",$/\1/p' "$vst3_dir/Spatial Reverb.vst3/Contents/Resources/moduleinfo.json" 2>/dev/null | head -n 1 || true)
echo "installed Spatial Reverb ${version:-(version unknown)}"
echo "  VST3:       $vst3_dir/Spatial Reverb.vst3"
echo "  Standalone: $bin_dir/spatial-reverb"
