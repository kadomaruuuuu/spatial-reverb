#!/usr/bin/env bash
# Renders the listening IRs of Step 5 (docs/development-plan.md): nine rooms
# that stand in for the space presets of Step 9, and a listener 0.1 m from a
# wall at Draft and Normal quality. Every IR is a 32-bit float stereo WAV at
# 48 kHz (early + late, without the direct sound, as the plugin convolves
# it), and the CLI's report is kept next to it as a .txt file.
#
# The rooms are provisional: box rooms with the preset materials, chosen to
# span small to very large and dry to live. They are not the Step 9 presets
# and do not model any real building.
#
# Usage: scripts/render-listening-irs.sh [spatial_cli] [output folder]
set -euo pipefail

cli="${1:-build/release/cli/spatial_cli}"
out="${2:-listening/step-5}"
mkdir -p "$out"

render() {
    local name="$1"
    shift
    "$cli" --output "$out/$name.wav" --seed 1 "$@" > "$out/$name.txt"
    echo "$out/$name.wav"
}

# name, size W,D,H, materials, scattering, source and listener, IR length.
# With the preset materials' own scattering (0.02-0.10), a box room whose
# absorption sits on one pair of faces keeps sound running between the other
# faces, and its T30 comes out 2-4 times the Sabine value. The rooms meant to
# sound diffuse (halls, church) therefore set --scattering 0.3-0.5.
render 01-vocal-booth --room 2.0,1.8,2.4 --material absorber_panel --floor carpet \
    --source 1.0,1.2,1.6 --listener 1.0,0.6,1.6 --length 0.6
render 02-living-room --room 5.0,4.0,2.5 --material plasterboard --left curtain --back curtain --front glass --floor carpet \
    --source 1.5,1.5,1.2 --listener 3.6,2.8,1.2 --length 1.2
render 03-studio-live-room --room 7.0,6.0,3.2 --material wood --left absorber_panel --ceiling absorber_panel --scattering 0.3 \
    --source 2.0,2.0,1.5 --listener 5.0,4.2,1.5 --length 1.5
render 04-classroom --room 9.0,7.0,3.0 --material plasterboard --front glass --back absorber_panel --floor wood --ceiling absorber_panel \
    --scattering 0.4 --source 4.5,1.2,1.6 --listener 3.0,5.5,1.2 --length 1.5
render 05-concrete-garage --room 6.0,6.0,3.0 --material concrete --front wood --ceiling plasterboard --scattering 0.2 \
    --source 1.5,1.5,1.5 --listener 4.4,4.0,1.5 --length 4.0
render 06-chamber-hall --room 20.0,14.0,8.0 --material wood --back curtain --floor carpet --ceiling plasterboard --scattering 0.4 \
    --source 10.0,3.0,1.5 --listener 8.0,10.0,1.5 --length 3.0
render 07-concert-hall --room 40.0,25.0,16.0 --material plasterboard --left wood --right wood --floor absorber_panel --scattering 0.5 \
    --source 20.0,4.0,1.5 --listener 16.0,17.0,1.5 --length 4.0
render 08-stone-church --room 12.0,30.0,14.0 --material brick --floor carpet --ceiling plasterboard --scattering 0.4 \
    --source 6.0,4.0,1.5 --listener 5.0,20.0,1.5 --length 8.0
render 09-gymnasium --room 40.0,30.0,12.0 --material concrete --floor wood --ceiling absorber_panel --scattering 0.3 \
    --source 15.0,10.0,1.5 --listener 26.0,19.0,1.5 --length 7.0

# The listener 0.1 m from the right wall (x = W, plasterboard) of the living
# room, at Draft and at Normal, and 1 m from it at Normal for comparison
# (the spikes of the diffuse contributions next to a wall, acoustic-model.md
# 4.7 condition 5). The listener faces the source.
for quality in draft normal; do
    render "10-wall-0.1m-$quality" --room 5.0,4.0,2.5 --material plasterboard --left curtain --back curtain --front glass --floor carpet \
        --source 1.5,2.0,1.5 --listener 4.9,2.0,1.2 --length 1.2 --quality "$quality"
done
render 10-wall-1.0m-normal --room 5.0,4.0,2.5 --material plasterboard --left curtain --back curtain --front glass --floor carpet \
    --source 1.5,2.0,1.5 --listener 4.0,2.0,1.2 --length 1.2

# The studio live room split into direct, early and late, to hear the early
# reflection FIRs on their own.
"$cli" --output "$out/11-studio-live-room.wav" --split --seed 1 --room 7.0,6.0,3.2 --material wood --left absorber_panel --ceiling absorber_panel --scattering 0.3 \
    --source 2.0,2.0,1.5 --listener 5.0,4.2,1.5 --length 1.5 > "$out/11-studio-live-room.txt"
ls "$out"/11-studio-live-room-*.wav
