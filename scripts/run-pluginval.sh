#!/usr/bin/env bash
# Validates the VST3 plugin with pluginval (Linux, Windows with Git Bash, macOS).
#
# Usage: scripts/run-pluginval.sh <path to "Spatial Reverb.vst3"> [strictness] [extra pluginval options...]
#
# pluginval v1.0.4 for the running system is downloaded once into
# $SPATIAL_DOWNLOAD_CACHE (default: .cache/downloads in the repository) and
# checked against its SHA-256. The checks of DISPLAY below apply on Linux
# only: pluginval and the plugin use JUCE, which draws through X11 there
# (XWayland on a Wayland desktop). Without DISPLAY the GUI tests are skipped with
# --skip-gui-tests, and the script says so. When DISPLAY is set but no X
# server answers, the script stops with an error instead of letting the GUI
# tests run without a window. With SPATIAL_REQUIRE_DISPLAY=1 (set in CI) a
# missing DISPLAY is an error too, so the GUI tests cannot be left out
# without anyone noticing.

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
case "$(uname -s)" in
    Linux)
        system=Linux
        archive_sha256=c01c49d8063965c4c2dea8324468336768f5c9139e0b1caebde14c2400b55352
        tool_name=pluginval
        ;;
    Darwin)
        system=macOS
        archive_sha256=3c4c533bda0c5059eea3ddaea752d757ee2025041f0f47e6bcb0e87f6082b29f
        tool_name=pluginval.app/Contents/MacOS/pluginval
        ;;
    MINGW* | MSYS* | CYGWIN*)
        system=Windows
        archive_sha256=c08e61ce3b96db41636f8ec7e76f4c7e2c13ebdac7fa1b5a1f52b4f32ec715ab
        tool_name=pluginval.exe
        ;;
    *)
        echo "error: no pluginval for this system: $(uname -s)" >&2
        exit 2
        ;;
esac
archive_name="pluginval-${version}-${system}.zip"
archive_url="https://github.com/Tracktion/pluginval/releases/download/v${version}/pluginval_${system}.zip"

repo_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cache=${SPATIAL_DOWNLOAD_CACHE:-"$repo_root/.cache/downloads"}
archive="$cache/$archive_name"
tool_dir="$cache/pluginval-${version}-${system}"
tool="$tool_dir/$tool_name"

# True when FILE has the SHA-256 HASH. The hash is computed and compared here
# rather than with --check: recent macOS has a BSD sha256sum that does not take
# GNU's --status, so macOS uses shasum (Perl, always there). The file is read
# from standard input: GNU sha256sum puts a backslash before the hash when the
# file name has one (a Windows path, as SPATIAL_DOWNLOAD_CACHE is in CI).
has_sha256() {
    local hash=$1 file=$2 line
    if [[ "$(uname -s)" != Darwin ]] && command -v sha256sum > /dev/null 2>&1; then
        line=$(sha256sum < "$file") || return 1
    else
        line=$(shasum -a 256 < "$file") || return 1
    fi
    [[ "${line%% *}" == "$hash" ]]
}

mkdir -p "$cache"

if [[ -f "$archive" ]] && ! has_sha256 "$archive_sha256" "$archive"; then
    echo "pluginval archive has the wrong hash, downloading it again" >&2
    rm -f "$archive"
    rm -rf "$tool_dir"
fi

if [[ ! -f "$archive" ]]; then
    echo "downloading pluginval v$version" >&2
    curl --fail --location --silent --show-error --retry 3 --output "$archive.part" "$archive_url"
    if ! has_sha256 "$archive_sha256" "$archive.part"; then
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

# True when the X server named by DISPLAY answers.
display_answers() {
    if command -v xprop > /dev/null 2>&1; then
        xprop -root > /dev/null 2>&1
    elif command -v python3 > /dev/null 2>&1; then
        python3 -I - <<'PYTHON'
import ctypes
import ctypes.util
import sys

name = ctypes.util.find_library("X11")
if not name:
    sys.exit(1)
x11 = ctypes.CDLL(name)
x11.XOpenDisplay.restype = ctypes.c_void_p
x11.XOpenDisplay.argtypes = [ctypes.c_char_p]
x11.XCloseDisplay.argtypes = [ctypes.c_void_p]
display = x11.XOpenDisplay(None)
if not display:
    sys.exit(1)
x11.XCloseDisplay(display)
PYTHON
    else
        echo "error: cannot check DISPLAY (needs xprop or python3)" >&2
        return 1
    fi
}

gui_args=()
if [[ $system != Linux ]]; then
    : # Windows and macOS draw without an X server.
elif [[ -z "${DISPLAY:-}" && "${SPATIAL_REQUIRE_DISPLAY:-}" == "1" ]]; then
    echo "error: DISPLAY is not set, but SPATIAL_REQUIRE_DISPLAY=1 requires the GUI tests." >&2
    exit 2
elif [[ -z "${DISPLAY:-}" ]]; then
    echo "pluginval: DISPLAY is not set, the GUI tests are skipped (--skip-gui-tests)" >&2
    gui_args=(--skip-gui-tests)
elif ! display_answers; then
    echo "error: DISPLAY=$DISPLAY is set, but the X server cannot be reached." >&2
    echo "       Unset DISPLAY to validate without the GUI tests." >&2
    exit 2
fi

# pluginval.exe takes a Windows path.
if [[ $system == Windows ]] && command -v cygpath > /dev/null 2>&1; then
    plugin=$(cygpath -w "$plugin")
fi

echo "pluginval v$version ($system), strictness $strictness: $plugin" >&2
# ${array[@]+"${array[@]}"}: the bash 3.2 of macOS stops at an empty array
# under set -u.
exec "$tool" \
    --strictness-level "$strictness" \
    --timeout-ms 120000 \
    ${gui_args[@]+"${gui_args[@]}"} \
    ${extra_args[@]+"${extra_args[@]}"} \
    --validate "$plugin"
