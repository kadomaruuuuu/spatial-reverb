#!/usr/bin/env python3
"""Compare Spatial Reverb's simulation with pyroomacoustics (docs/validation.md).

A report, not a test: it is not run in CI and nothing passes or fails. It
needs the packages pinned in scripts/validation-requirements.txt, in a
virtual environment of its own:

    uv venv --python 3.13 .venv-validation
    VIRTUAL_ENV=$PWD/.venv-validation uv pip install -r scripts/validation-requirements.txt
    .venv-validation/bin/python -I scripts/compare-pyroomacoustics.py > report.md

Both programs get the same inputs: spatial_cli --report-json writes the room,
the absorption and scattering of each face, the positions, the speed of sound
and the air attenuation of each band, and pyroomacoustics is set up from that
file.

1. Image sources (scattering 0): every image of both programs is matched by
   position; the report gives the arrival times and the amplitudes of each
   band, without air absorption (the image source method alone) and with it
   (spatial_core sums the air attenuation over sub-bands of each band,
   pyroomacoustics uses one coefficient per band).
2. The nine listening rooms of scripts/render-listening-irs.sh, which are the
   factory presets: the mono IR of spatial_cli (speakers, with the direct
   sound) and the hybrid IR of pyroomacoustics (the same image source order,
   its ray tracer with its own defaults). T30, EDT, C80 and the band energy
   are computed from both IRs by the same function in this script; the
   values of spatial_cli's own analyser and the Sabine and Eyring values
   (from spatial_cli) are shown alongside.
"""

import argparse
import json
import math
import re
import shlex
import statistics
import subprocess
import sys
import time
from pathlib import Path

import numpy as np
import pyroomacoustics as pra
import scipy
import scipy.io.wavfile
import scipy.signal

ROOT = Path(__file__).resolve().parent.parent
FACE_TO_PRA = {"left": "west", "right": "east", "front": "south", "back": "north", "floor": "floor", "ceiling": "ceiling"}
RATE_HZ = 48000
PRA_RUNS = 3


def run_cli(cli, arguments, out, name):
    wav = out / f"{name}.wav"
    report = out / f"{name}.json"
    command = [str(cli), *arguments, "--playback", "speakers", "--mono", "--direct", "--rate", str(RATE_HZ),
               "--output", str(wav), "--report-json", str(report), "--quiet"]
    subprocess.run(command, check=True)
    rate, data = scipy.io.wavfile.read(wav)
    assert rate == RATE_HZ and data.ndim == 1
    return json.loads(report.read_text()), data.astype(np.float64)


def pra_room(report, ray_tracing, air):
    bands = report["bandsHz"]
    materials = {}
    for face in report["room"]["faces"]:
        scattering = face["scattering"]
        materials[FACE_TO_PRA[face["face"]]] = pra.Material(
            energy_absorption={"coeffs": face["absorption"], "center_freqs": bands},
            scattering={"coeffs": [scattering] * len(bands), "center_freqs": bands} if scattering > 0 else None)
    simulation = report["simulation"]
    room = pra.ShoeBox(report["room"]["sizeM"], fs=int(simulation["sampleRateHz"]), max_order=int(simulation["imageSourceOrder"]),
                       materials=materials, air_absorption=air, ray_tracing=ray_tracing)
    room.set_sound_speed(report["medium"]["speedOfSoundMetresPerSecond"])
    if air:
        # Energy attenuation in nepers per metre: 10^(-alpha d / 10) = exp(-m d).
        room.set_air_absorption([a * math.log(10) / 10 for a in report["medium"]["airAbsorptionDecibelsPerMetre"]], center_freqs=bands)
    if ray_tracing:
        # pyroomacoustics' own defaults (receiver radius 0.5 m, 4 ms bins,
        # energy threshold 1e-7); the rays run until the end of spatial_cli's
        # IR. The number of rays is its own rule's (Vorlaender: 20 hits per
        # bin on average), but at least spatial_cli's: in small rooms the rule
        # gives a few hundred.
        until = simulation["originSeconds"] + simulation["irLengthSeconds"]
        room.set_ray_tracing(time_thres=until)
        if room.rt_args["n_rays"] < simulation["rays"]:
            room.set_ray_tracing(n_rays=int(simulation["rays"]), time_thres=until)
    room.add_source(report["sourceM"])
    room.add_microphone(report["listenerM"])
    return room


# 1. Image sources -----------------------------------------------------------

IMAGE_CASES = [
    ("7 × 6 × 3.2 m、面ごとに別の材質、N_ism 6",
     ["--room", "7,6,3.2", "--left", "absorber_panel", "--right", "wood", "--front", "glass", "--back", "curtain",
      "--floor", "carpet", "--ceiling", "plasterboard", "--source", "2,2,1.5", "--listener", "5,4.2,1.2",
      "--ism-order", "6", "--length", "2"]),
    ("20 × 14 × 8 m、コンクリート、れんが、大理石、N_ism 3",
     ["--room", "20,14,8", "--material", "concrete", "--front", "brick", "--ceiling", "marble",
      "--source", "10,3,1.5", "--listener", "8,10,1.7", "--ism-order", "3", "--length", "2"]),
]


def compare_image_sources(cli, out):
    lines = ["## 1. 鏡像音源（散乱 0）", ""]
    for index, (title, arguments) in enumerate(IMAGE_CASES):
        report, _ = run_cli(cli, [*arguments, "--scattering", "0", "--quality", "draft", "--seed", "1"], out, f"images-{index + 1}")
        ours = report["imageSources"]
        listener = np.array(report["listenerM"])
        c = report["medium"]["speedOfSoundMetresPerSecond"]

        results = {}
        for air in (False, True):
            room = pra_room(report, ray_tracing=False, air=air)
            room.image_source_model()
            source = room.sources[0]
            positions = np.asarray(source.images, dtype=np.float64).T
            distance = np.linalg.norm(positions - listener, axis=1)
            amplitude = np.asarray(source.damping, dtype=np.float64) / distance
            if air:
                amplitude = amplitude * np.exp(-0.5 * np.asarray(room.air_absorption)[:, None] * distance)
            results[air] = (positions, distance, amplitude.T, np.asarray(source.orders))
        positions, distance, _, orders = results[False]

        ours_positions = np.array([image["positionM"] for image in ours])
        gap = np.linalg.norm(ours_positions[:, None, :] - positions[None, :, :], axis=2)
        nearest = gap.argmin(axis=1)
        matched = gap[np.arange(len(ours)), nearest] < 1e-3
        same_order = all(orders[nearest[i]] == ours[i]["order"] for i in range(len(ours)) if matched[i])
        path_limit = c * (report["simulation"]["originSeconds"] + report["simulation"]["irLengthSeconds"])

        time_gap = max(abs(ours[i]["arrivalSeconds"] - distance[nearest[i]] / c) for i in range(len(ours)) if matched[i])
        lines += [f"### {title}", "",
                  f"- 鏡像の数: 本実装 {len(ours)}、pyroomacoustics {len(positions)}（L_max {path_limit:.1f} m の内側は"
                  f" {int((distance <= path_limit).sum())}）、位置が 1 mm 以内で一致したもの {int(matched.sum())}。次数の一致: {'すべて' if same_order else '不一致あり'}",
                  f"- 位置の差の最大 {gap[np.arange(len(ours)), nearest][matched].max():.2e} m、到達時刻の差の最大 {time_gap * 1e6:.3f} µs"
                  f"（{time_gap * RATE_HZ:.2e} サンプル）",
                  "",
                  "| 帯域 Hz | 振幅の比の差の最大（空気吸収なし） | 空気吸収ありの差の中央値 | 空気吸収ありの差の最大 | 最大の差の経路長 m |",
                  "|---:|---:|---:|---:|---:|"]
        for band, frequency in enumerate(report["bandsHz"]):
            plain, with_air = [], []
            for i, image in enumerate(ours):
                if not matched[i]:
                    continue
                j = nearest[i]
                plain.append(results[False][2][j, band] / (image["amplitude"][band] / image["airFactor"][band]) - 1.0)
                with_air.append((results[True][2][j, band] / image["amplitude"][band] - 1.0, image["pathLengthM"]))
            worst = max(with_air, key=lambda item: abs(item[0]))
            lines.append(f"| {frequency:.0f} | {max(abs(v) for v in plain):.2e} | {statistics.median(v for v, _ in with_air):+.2e}"
                         f" | {worst[0]:+.2e} | {worst[1]:.1f} |")
        lines.append("")
    return lines


# 2. Listening rooms ---------------------------------------------------------

def listening_rooms():
    rooms = []
    text = (ROOT / "scripts" / "render-listening-irs.sh").read_text()
    for match in re.finditer(r"^render (0\d-[a-z-]+) (.*)$", text.replace("\\\n", " "), re.MULTILINE):
        rooms.append((match.group(1), shlex.split(match.group(2))))
    assert len(rooms) == 9, rooms
    return rooms


def onset_index(ir):
    # ISO 3382-1 A.3.4: where the IR first rises to 20 dB below its maximum.
    peak = np.max(np.abs(ir))
    return int(np.argmax(np.abs(ir) >= peak * 0.1))


def band_parameters(ir, onset, length, frequency):
    """T30, EDT, C80 and energy of one octave band, the same for both IRs:
    a causal Butterworth band-pass of order 3 (edges f / sqrt 2, f sqrt 2),
    Schroeder's backward integral from the onset over `length` samples, a
    least-squares line over -5..-35 dB (T30) and 0..-10 dB (EDT)."""
    sos = scipy.signal.butter(3, [frequency / math.sqrt(2), frequency * math.sqrt(2)], btype="bandpass", fs=RATE_HZ, output="sos")
    energy = scipy.signal.sosfilt(sos, ir)[onset:onset + length] ** 2
    edc = np.cumsum(energy[::-1])[::-1]
    edc_db = 10 * np.log10(np.maximum(edc / edc[0], 1e-300))
    t = np.arange(length) / RATE_HZ

    def decay_time(top, bottom):
        # Only if the bottom is reached before the last 10 % of the IR.
        inside = np.nonzero((edc_db <= top) & (edc_db >= bottom))[0]
        below = np.nonzero(edc_db < bottom)[0]
        if len(inside) < 2 or len(below) == 0 or below[0] > 0.9 * length:
            return None
        slope = np.polyfit(t[inside], edc_db[inside], 1)[0]
        return -60.0 / slope if slope < 0 else None

    split = int(round(0.080 * RATE_HZ))
    late = energy[split:].sum()
    return {
        "t30": decay_time(-5.0, -35.0),
        "edt": decay_time(0.0, -10.0),
        "c80": 10 * math.log10(energy[:split].sum() / late) if late > 0 else None,
        "energy": energy.sum(),
    }


def fmt(value, digits=2):
    return "-" if value is None else f"{value:.{digits}f}"


def relative(a, b):
    return None if a is None or b is None else 100.0 * (b / a - 1.0)


def compare_rooms(cli, out):
    lines = ["## 2. 試聴用の 9 部屋（出荷時の空間プリセット）", ""]
    summary = []
    for name, arguments in listening_rooms():
        report, ours = run_cli(cli, [*arguments, "--seed", "1"], out, name)
        start = time.monotonic()
        runs = []
        for run in range(PRA_RUNS):
            # Seeds 1, 2, 3 for its ray tracer and its IR synthesis.
            pra.random.seed(numpy=run + 1)
            room = pra_room(report, ray_tracing=True, air=True)
            room.compute_rir()
            runs.append(np.asarray(room.rir[0][0], dtype=np.float64))
        pra_seconds = (time.monotonic() - start) / PRA_RUNS
        rays = room.rt_args["n_rays"]

        # Both IRs get 0.1 s of silence in front (the filters start from
        # rest) and are cut to the same length after their onsets.
        pad = np.zeros(int(0.1 * RATE_HZ))
        signals = [np.concatenate([pad, ours])] + [np.concatenate([pad, run]) for run in runs]
        onsets = [onset_index(signal) for signal in signals]
        length = min(len(signal) - onset for signal, onset in zip(signals, onsets))

        size = "x".join(f"{v:g}" for v in report["room"]["sizeM"])
        lines += [f"### {name}（{size} m、IR {report['simulation']['irLengthSeconds']:g} 秒、比べた長さ {length / RATE_HZ:.2f} 秒）", "",
                  f"pyroomacoustics: レイ {rays} 本、シード 1〜{PRA_RUNS} の {PRA_RUNS} 回の中央値（括弧は最小〜最大）、1 回 {pra_seconds:.1f} 秒。", "",
                  "| 帯域 Hz | T30 本実装 | T30 pra | 差 % | EDT 本実装 | EDT pra | 差 % | C80 本実装 dB | C80 pra dB | エネルギー差 dB | 本実装の分析器の T30 | Sabine | Eyring |",
                  "|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|"]
        for band, frequency in enumerate(report["bandsHz"]):
            values = [band_parameters(signal, onset, length, frequency) for signal, onset in zip(signals, onsets)]
            mine, others = values[0], values[1:]

            def middle(key):
                found = [v[key] for v in others if v[key] is not None]
                if len(found) < len(others):
                    return None, ""
                return statistics.median(found), f"（{min(found):.2f}〜{max(found):.2f}）"

            t30, t30_range = middle("t30")
            edt, edt_range = middle("edt")
            c80, c80_range = middle("c80")
            energy, _ = middle("energy")
            analysed = report["analysis"]["bands"][band]
            lines.append(
                f"| {frequency:.0f} | {fmt(mine['t30'])} | {fmt(t30)}{t30_range} | {fmt(relative(mine['t30'], t30), 0)}"
                f" | {fmt(mine['edt'])} | {fmt(edt)}{edt_range} | {fmt(relative(mine['edt'], edt), 0)}"
                f" | {fmt(mine['c80'], 1)} | {fmt(c80, 1)}{c80_range} | {fmt(10 * math.log10(energy / mine['energy']), 1)}"
                f" | {fmt(analysed['t30Seconds'])} | {fmt(analysed['sabineSeconds'])} | {fmt(analysed['eyringSeconds'])} |")
            summary.append((name, frequency, mine["t30"], t30, mine["edt"], edt, mine["c80"], c80))
        lines.append("")

    lines += ["### 全部屋のまとめ", "",
              "| 帯域 Hz | T30 の差 % の中央値（範囲） | EDT の差 % の中央値（範囲） | C80 の差 dB の中央値（範囲） |",
              "|---:|---:|---:|---:|"]
    for frequency in sorted({row[1] for row in summary}):
        rows = [row for row in summary if row[1] == frequency]
        t30 = [relative(r[2], r[3]) for r in rows if relative(r[2], r[3]) is not None]
        edt = [relative(r[4], r[5]) for r in rows if relative(r[4], r[5]) is not None]
        c80 = [r[7] - r[6] for r in rows if r[6] is not None and r[7] is not None]

        def spread(values, digits):
            if not values:
                return "-"
            return f"{statistics.median(values):+.{digits}f}（{min(values):+.{digits}f}〜{max(values):+.{digits}f}）"

        lines.append(f"| {frequency:.0f} | {spread(t30, 0)} | {spread(edt, 0)} | {spread(c80, 1)} |")
    lines += ["", "差は pyroomacoustics − 本実装（% は本実装に対する比）。", ""]
    return lines


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--cli", type=Path, default=ROOT / "build" / "release" / "cli" / "spatial_cli")
    parser.add_argument("--out", type=Path, default=ROOT / "build" / "validation", help="where the IRs and JSON reports go")
    options = parser.parse_args()
    options.out.mkdir(parents=True, exist_ok=True)

    # The IR as the room gives it: pyroomacoustics' optional high-pass filter
    # is left out (spatial_core has none).
    pra.constants.set("rir_hpf_enable", False)

    physics = pra.parameters.Physics(temperature=20.0, humidity=50.0)
    own_air = physics.get_air_absorption()
    lines = ["# pyroomacoustics との比較", "",
             f"pyroomacoustics {pra.__version__}、numpy {np.__version__}、scipy {scipy.__version__}、Python {sys.version.split()[0]}。"
             f" 標本化周波数 {RATE_HZ} Hz。", "",
             "pyroomacoustics には、本実装と同じ音速と空気の減衰（帯域の中央の周波数の純音の値）を与えた。"
             f" pyroomacoustics が 20 ℃、50 % で自分で使う値は、音速 {physics.get_sound_speed():.2f} m/s、"
             "空気の減衰 " + "、".join(f"{f} Hz {m * 10 / math.log(10) * 1000:.2f}" for f, m in zip(own_air["center_freqs"], own_air["coeffs"]))
             + " dB/km（比べるのには使っていない）。", ""]
    lines += compare_image_sources(options.cli, options.out)
    lines += compare_rooms(options.cli, options.out)
    print("\n".join(lines))


if __name__ == "__main__":
    main()
