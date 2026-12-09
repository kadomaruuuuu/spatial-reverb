#!/usr/bin/env bash
# Tests of scripts/render-listening-irs.sh without --sound (run by ctest).
#
# Usage: tests/scripts/render-listening-irs-tests.sh <path to scripts/render-listening-irs.sh>
#
# The script runs with a made-up spatial_cli that writes empty files and
# logs its arguments, one call per line. The tests check which files the
# script asks for and with which arguments: one crossover and several
# (LF-Step 8), --wave-over-budget only on the crossovers in Hz,
# --wave-threads on every hybrid IR, --amplitude-late, and the arguments it
# refuses.

set -euo pipefail

if [[ $# -ne 1 ]]; then
    echo "usage: $0 <scripts/render-listening-irs.sh>" >&2
    exit 2
fi
script=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")

work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
failures=0

fail() {
    echo "FAILED: $*" >&2
    failures=$((failures + 1))
}

# The made-up CLI: --output FILE (with --split, FILE-direct, -early and
# -late) becomes an empty file, and the arguments go to $CLI_LOG.
cli="$work/spatial_cli"
cat > "$cli" << 'EOF'
#!/usr/bin/env bash
printf '%s\n' "$*" >> "$CLI_LOG"
output=""
split=0
while (($#)); do
    case "$1" in
        --output) output="$2"; shift 2 ;;
        --split) split=1; shift ;;
        *) shift ;;
    esac
done
if ((split)); then
    for part in direct early late; do : > "${output%.wav}-$part.wav"; done
else
    : > "$output"
fi
EOF
chmod +x "$cli"

# Runs the script with the options "$@" into a new folder; the log is then
# in $log and the status in $status.
run=0
run_script() {
    run=$((run + 1))
    out="$work/out-$run"
    log="$work/log-$run"
    : > "$log"
    status=0
    CLI_LOG="$log" bash "$script" "$@" "$cli" "$out" > "$work/stdout-$run" 2> "$work/stderr-$run" || status=$?
}

# The logged call that writes the file $1.wav.
call_of() {
    grep -- "--output $out/$1.wav " "$log" || true
}

calls() {
    wc -l < "$log" | tr -d ' '
}

expect_status() {
    if [[ "$status" != "$1" ]]; then
        fail "$2: exit status $status, expected $1 ($(cat "$work/stderr-$run"))"
    fi
}

expect_call() {
    local name=$1
    shift
    local call
    call=$(call_of "$name")
    if [[ -z "$call" ]]; then
        fail "run $run: no call writes $name.wav"
        return
    fi
    local word
    for word in "$@"; do
        if [[ " $call " != *" $word "* ]]; then
            fail "run $run: the call for $name.wav lacks '$word': $call"
        fi
    done
}

expect_no_word() {
    local name=$1 word=$2
    local call
    call=$(call_of "$name")
    if [[ " $call " == *" $word "* ]]; then
        fail "run $run: the call for $name.wav has '$word': $call"
    fi
}

expect_no_call() {
    if [[ -n "$(call_of "$1")" ]]; then
        fail "run $run: a call writes $1.wav"
    fi
}

rooms=(01-vocal-booth 02-living-room 03-studio-live-room 04-classroom 05-concrete-garage 06-chamber-hall 07-concert-hall 08-stone-church
    09-gymnasium 10-wall-0.1m-draft 10-wall-0.1m-normal 10-wall-1.0m-normal)

# Without options: the geometric IR of the 12 rooms and the split studio.
run_script
expect_status 0 "no options"
[[ "$(calls)" == 13 ]] || fail "run $run: $(calls) calls, expected 13"
if grep -q -- "--crossover" "$log"; then fail "run $run: a call has --crossover"; fi
[[ -f "$out/11-studio-live-room-late.wav" ]] || fail "run $run: the split studio is missing"

# One crossover: NAME-hybrid, as before LF-Step 8, without the new options.
run_script --crossover 200
expect_status 0 "one crossover"
[[ "$(calls)" == 26 ]] || fail "run $run: $(calls) calls, expected 26"
for room in "${rooms[@]}"; do
    expect_call "$room"
    expect_no_word "$room" --crossover
    expect_call "$room-hybrid" --crossover 200
    expect_no_word "$room-hybrid" --wave-over-budget
    expect_no_word "$room-hybrid" --wave-threads
done
expect_call 08-stone-church-hybrid --room 12.0,30.0,14.0 --length 8.0
expect_no_call 08-stone-church-hybrid-200
[[ -f "$out/11-studio-live-room-hybrid-early.wav" ]] || fail "run $run: the split hybrid studio is missing"

# Several crossovers, over the budget, on 4 threads: NAME-hybrid-VALUE, the
# budget lifted only for the crossovers in Hz, the threads for all.
run_script --crossover 200,auto --wave-over-budget --wave-threads 4
expect_status 0 "two crossovers"
[[ "$(calls)" == 39 ]] || fail "run $run: $(calls) calls, expected 39"
for room in "${rooms[@]}"; do
    expect_call "$room"
    expect_no_word "$room" --wave-threads
    expect_call "$room-hybrid-200" --crossover 200 --wave-over-budget --wave-threads 4
    expect_call "$room-hybrid-auto" --crossover auto --wave-threads 4
    expect_no_word "$room-hybrid-auto" --wave-over-budget
    expect_no_call "$room-hybrid"
done
expect_call 07-concert-hall-hybrid-auto --room 40.0,25.0,16.0 --scattering 0.5
for part in direct early late; do
    [[ -f "$out/11-studio-live-room-hybrid-200-$part.wav" ]] || fail "run $run: 11-studio-live-room-hybrid-200-$part.wav is missing"
    [[ -f "$out/11-studio-live-room-hybrid-auto-$part.wav" ]] || fail "run $run: 11-studio-live-room-hybrid-auto-$part.wav is missing"
done

# --amplitude-late with one crossover.
run_script --crossover auto --amplitude-late --wave-threads 2
expect_status 0 "amplitude late"
[[ "$(calls)" == 39 ]] || fail "run $run: $(calls) calls, expected 39"
expect_call 03-studio-live-room-hybrid --crossover auto --wave-threads 2
expect_no_word 03-studio-live-room-hybrid --late-weight
expect_call 03-studio-live-room-hybrid-amplitude --crossover auto --wave-threads 2 --late-weight amplitude

# Refused, before any call.
for refused in "--crossover 200,auto --amplitude-late" "--wave-over-budget" "--wave-threads 2" "--crossover 200,,auto" \
    "--crossover ,200"; do
    read -r -a arguments <<< "$refused"
    run_script "${arguments[@]}"
    expect_status 2 "$refused"
    [[ "$(calls)" == 0 ]] || fail "run $run ($refused): $(calls) calls, expected none"
done

if ((failures)); then
    echo "$failures check(s) failed" >&2
    exit 1
fi
echo "all checks passed"
