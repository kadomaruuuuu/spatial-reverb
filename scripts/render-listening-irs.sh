#!/usr/bin/env bash
# Renders the listening IRs of Step 5 (docs/development-plan.md): nine rooms
# that stand in for the space presets of Step 9, and a listener 0.1 m from a
# wall at Draft and Normal quality. Every IR is a 32-bit float stereo WAV at
# 48 kHz (early + late, without the direct sound, as the plugin convolves
# it), and the CLI's report is kept next to it as a .txt file.
#
# With --sound FILE (needs ffmpeg and ffprobe), the sound is played through
# every room instead. The IRs are rendered at the sound's sample rate, split
# into direct, early and late, and go with the reports to the subfolder ir/.
# Each NAME.wav holds the sound with the direct sound alone (as if the room
# had no walls), and from the start time on the same sound in the room
# (direct + early + late), so the level of the direct sound against the room
# keeps its physical ratio. The start time is 1 s, or for a sound of 0.9 s or
# longer the first whole second at least 0.1 s after the sound ends; gain.txt
# gives it. Each room gets its own gain, which puts its loudest peak at
# -1 dBFS (the levels between the rooms are not physical: at the same source
# power, a short clap peaked about 28 dB lower in the concert hall than in the
# vocal booth); the three files
# of 10 share one gain, and so do the three of 11. gain.txt lists the gains.
# A mono sound plays on both channels. With --downmix, a stereo sound is
# first mixed to mono ((L + R) / 2): the room has one point source.
#
# --playback headphones|speakers is passed to spatial_cli (its default is
# headphones: binaural with the HRTF; speakers: energy panning,
# docs/acoustic-model.md 5.3).
#
# With --crossover auto|HZ (LF-Step 4), every room is rendered twice: as
# above (the geometric IR alone) and as NAME-hybrid, the hybrid IR with the
# low-frequency IR of the wave simulation below the crossover frequency
# (spatial_cli --crossover; its upper edge 2 f_c) and spatial_cli's default
# weights (the late part complementary in energy). The two versions are in
# the same group, so they share one gain and keep their level difference.
# The wave simulation runs on one thread and takes minutes for the large
# rooms.
#
# With --amplitude-late as well (owner's decisions, 2026-12-06), every room
# is also rendered as NAME-hybrid-amplitude: the late part complementary in
# amplitude (spatial_cli --late-weight amplitude; docs/hybrid-ir-design.md
# 5.8), to compare. It is in the same group as NAME and NAME-hybrid. The
# wave simulation runs again for it.
#
# --crossover also takes several values separated by commas (LF-Step 8, e.g.
# --crossover 200,auto). Every room is then rendered once for each, as
# NAME-hybrid-VALUE (NAME-hybrid-200, NAME-hybrid-auto), all in the group of
# NAME. With one value the name stays NAME-hybrid. --amplitude-late needs a
# single value.
#
# --wave-over-budget passes spatial_cli --wave-over-budget to the crossovers
# given in Hz, so that a room over the budget of cell updates is computed
# anyway (as the plug-in's "compute over the budget"); auto keeps the budget
# and lowers the crossover, as the plug-in does by default. --wave-threads N
# runs the wave simulation on N threads (spatial_cli --wave-threads; the IR
# is the same, bit for bit, on any number).
#
# The rooms are provisional: box rooms with the preset materials, chosen to
# span small to very large and dry to live. They are not the Step 9 presets
# and do not model any real building.
#
# Usage: scripts/render-listening-irs.sh [--sound FILE] [--downmix] [--playback MODE]
#            [--crossover auto|HZ[,auto|HZ...] [--amplitude-late] [--wave-over-budget] [--wave-threads N]]
#            [spatial_cli] [output folder]
set -euo pipefail

sound=""
downmix=0
playback=()
crossovers=()
amplitude_late=0
over_budget=0
wave_threads=()
while [[ "${1:-}" == --* ]]; do
    case "$1" in
        --sound)
            sound="${2:?--sound needs a file}"
            shift 2
            ;;
        --downmix)
            downmix=1
            shift
            ;;
        --playback)
            playback=(--playback "${2:?--playback needs headphones or speakers}")
            shift 2
            ;;
        --crossover)
            IFS=, read -r -a crossovers <<< "${2:?--crossover needs auto or a frequency}"
            shift 2
            ;;
        --amplitude-late)
            amplitude_late=1
            shift
            ;;
        --wave-over-budget)
            over_budget=1
            shift
            ;;
        --wave-threads)
            wave_threads=(--wave-threads "${2:?--wave-threads needs a number}")
            shift 2
            ;;
        *)
            echo "unknown option $1" >&2
            exit 2
            ;;
    esac
done
for value in "${crossovers[@]}"; do
    if [[ -z "$value" ]]; then
        echo "--crossover has an empty value" >&2
        exit 2
    fi
done
if ((amplitude_late)) && ((${#crossovers[@]} != 1)); then
    echo "--amplitude-late needs --crossover with one value" >&2
    exit 2
fi
if { ((over_budget)) || ((${#wave_threads[@]})); } && ((${#crossovers[@]} == 0)); then
    echo "--wave-over-budget and --wave-threads need --crossover" >&2
    exit 2
fi
cli="${1:-build/release/cli/spatial_cli}"
out="${2:-listening/step-5}"
mkdir -p "$out"

if [[ -n "$sound" ]]; then
    for tool in ffmpeg ffprobe; do
        command -v "$tool" > /dev/null || { echo "--sound needs $tool" >&2; exit 2; }
    done
    rate=$(ffprobe -v error -select_streams a:0 -show_entries stream=sample_rate -of csv=p=0 "$sound")
    channels=$(ffprobe -v error -select_streams a:0 -show_entries stream=channels -of csv=p=0 "$sound")
    work=$(mktemp -d)
    trap 'rm -rf "$work"' EXIT
    mkdir -p "$out/ir"
    if [[ "$channels" == 1 ]]; then
        pan="pan=stereo|c0=c0|c1=c0"
    elif ((downmix)); then
        pan="pan=stereo|c0=0.5*c0+0.5*c1|c1=0.5*c0+0.5*c1"
    else
        pan="pan=stereo|c0=c0|c1=c1"
    fi
    ffmpeg -v error -y -i "$sound" -af "$pan" -c:a pcm_f32le "$work/sound.wav"
    duration=$(ffprobe -v error -show_entries format=duration -of csv=p=0 "$work/sound.wav")
    start=$(awk "BEGIN { s = int($duration + 0.1); if (s < $duration + 0.1) s++; if (s < 1) s = 1; print s }")
    finished=()
fi

# The sound through an IR, with the IR's whole tail. afir without automatic
# gain (gtype, irnorm), each channel with its own IR channel.
convolve() {
    local length
    length=$(ffprobe -v error -show_entries format=duration -of csv=p=0 "$2")
    ffmpeg -v error -y -i "$1" -i "$2" -filter_complex \
        "[0]apad=pad_dur=$length[s];[s][1]afir=gtype=none:irnorm=-1:irgain=1:precision=double" \
        -c:a pcm_f32le "$3"
}

# The spatial_cli arguments of the crossover value $1, in hybrid_args, and
# the end of the file name, in hybrid_name: hybrid with one value,
# hybrid-VALUE with several.
hybrid_args=()
hybrid_name=""
hybrid() {
    hybrid_args=(--crossover "$1" "${wave_threads[@]}")
    if ((over_budget)) && [[ "$1" != auto ]]; then
        hybrid_args+=(--wave-over-budget)
    fi
    if ((${#crossovers[@]} == 1)); then
        hybrid_name="hybrid"
    else
        hybrid_name="hybrid-$1"
    fi
}

# One room: the geometric IR, and with --crossover also the hybrid IR for
# each value (and with --amplitude-late the hybrid IR with the late part
# complementary in amplitude).
render() {
    local name="$1"
    shift
    render_one "$name" "$@"
    local value
    for value in "${crossovers[@]}"; do
        hybrid "$value"
        render_one "$name-$hybrid_name" "${hybrid_args[@]}" "$@"
    done
    if ((amplitude_late)); then
        hybrid "${crossovers[0]}"
        render_one "$name-hybrid-amplitude" "${hybrid_args[@]}" --late-weight amplitude "$@"
    fi
}

render_one() {
    local name="$1"
    shift
    if [[ -z "$sound" ]]; then
        "$cli" --output "$out/$name.wav" --seed 1 "${playback[@]}" "$@" > "$out/$name.txt"
        echo "$out/$name.wav"
        return
    fi
    local ir="$out/ir/$name"
    "$cli" --output "$ir.wav" --split --rate "$rate" --seed 1 "${playback[@]}" "$@" > "$ir.txt"
    ffmpeg -v error -y -i "$ir-direct.wav" -i "$ir-early.wav" -i "$ir-late.wav" -filter_complex \
        "[0][1][2]amix=inputs=3:normalize=0:duration=longest" -c:a pcm_f32le "$work/$name-room-ir.wav"
    convolve "$work/sound.wav" "$ir-direct.wav" "$work/$name-direct-only.wav"
    convolve "$work/sound.wav" "$work/$name-room-ir.wav" "$work/$name-room.wav"
    # The direct-only part is padded with silence up to the start time. It
    # must not be longer: the room part would then start late.
    local length
    length=$(ffprobe -v error -show_entries format=duration -of csv=p=0 "$work/$name-direct-only.wav")
    if awk "BEGIN { exit !($length > $start) }"; then
        echo "$name: the direct sound alone lasts $length s, past the start of the room part at $start s" >&2
        exit 1
    fi
    ffmpeg -v error -y -i "$work/$name-direct-only.wav" -i "$work/$name-room.wav" -filter_complex \
        "[0]apad=whole_dur=$start[a];[a][1]concat=n=2:v=0:a=1" -c:a pcm_f32le "$work/$name.wav"
    finished+=("$name")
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
# reflection FIRs on their own. With --sound, each part plays the sound alone.
studio=(--seed 1 "${playback[@]}" --room 7.0,6.0,3.2 --material wood --left absorber_panel --ceiling absorber_panel --scattering 0.3
    --source 2.0,2.0,1.5 --listener 5.0,4.2,1.5 --length 1.5)
studio_one() {
    local variant="$1"
    shift
    if [[ -z "$sound" ]]; then
        "$cli" --output "$out/$variant.wav" --split "${studio[@]}" "$@" > "$out/$variant.txt"
        ls "$out/$variant"-{direct,early,late}.wav
        return
    fi
    "$cli" --output "$out/ir/$variant.wav" --split --rate "$rate" "${studio[@]}" "$@" > "$out/ir/$variant.txt"
    local part
    for part in direct early late; do
        convolve "$work/sound.wav" "$out/ir/$variant-$part.wav" "$work/$variant-$part.wav"
        finished+=("$variant-$part")
    done
}
studio_one 11-studio-live-room
for value in "${crossovers[@]}"; do
    hybrid "$value"
    studio_one "11-studio-live-room-$hybrid_name" "${hybrid_args[@]}"
done
if ((amplitude_late)); then
    hybrid "${crossovers[0]}"
    studio_one 11-studio-live-room-hybrid-amplitude "${hybrid_args[@]}" --late-weight amplitude
fi
if [[ -z "$sound" ]]; then
    exit 0
fi

# One gain per group (the number before the first "-"): the loudest peak of
# the group at -1 dBFS.
declare -A loudest
for name in "${finished[@]}"; do
    group="${name%%-*}"
    peak=$(ffmpeg -hide_banner -i "$work/$name.wav" -af astats=measure_perchannel=none:measure_overall=Peak_level -f null - 2>&1 |
        sed -n 's/.*Peak level dB: //p')
    if [[ -z "${loudest[$group]:-}" ]] || awk "BEGIN { exit !($peak > ${loudest[$group]}) }"; then loudest[$group]="$peak"; fi
done
{
    echo "sound: $(basename "$sound") ($rate Hz, $duration s$( ((downmix)) && echo ", mixed to mono")). Files 01-10: the room part starts at $start s."
    echo "Gain on each file (the loudest peak of its group at -1 dBFS; NAME and its hybrid versions are in one group):"
} > "$out/gain.txt"
for name in "${finished[@]}"; do
    gain=$(awk "BEGIN { printf \"%.2f\", -1 - ${loudest[${name%%-*}]} }")
    ffmpeg -v error -y -i "$work/$name.wav" -af "volume=${gain}dB:precision=double" -c:a pcm_f32le "$out/$name.wav"
    printf '%-32s %7s dB\n' "$name.wav" "$gain" >> "$out/gain.txt"
    echo "$out/$name.wav"
done
cat "$out/gain.txt"
