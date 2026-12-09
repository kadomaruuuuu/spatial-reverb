#!/usr/bin/env python3
"""Compare the project's low-frequency FDTD solver with PFFDTD (LF-Step 8).

A report, not a test: it is not run in CI and nothing passes or fails
(owner's decision 4 of LF-Step 8, docs/development-plan.md 6.13). PFFDTD is
B. Hamilton's FDTD code for room acoustics (https://github.com/bsxfun/pffdtd,
MIT license); this script was written against commit
aa319f6c86517cb95aabfae8656277da62c3ead5 (2021-07-25).

The two cases, both a closed box 5 x 4 x 3 m with c = 343 m/s on cubic cells
of h = 0.1 m:
  A: six rigid walls. The frequencies of the isolated low modes, found as
     spectral peaks, against each other, the continuous modes and each
     scheme's discrete eigenfrequencies.
  B: six walls of the same real specific impedance (xi = 9, normal-incidence
     reflection coefficient 0.8). Schroeder decay curves (EDT, T20, T30) in
     octave bands, against each other and against Sabine and Eyring.
Both codes get a unit sample at the source at step 0 and record the pressure
at the same grid nodes; everything after that (spectra, filters, decay
curves) is done by the same functions in this script for both codes.

Steps:
  0. PFFDTD at the pinned commit, outside the repository (the script stops
     when the clone is at another commit):
       git clone https://github.com/bsxfun/pffdtd <clone>
       git -C <clone> checkout aa319f6c86517cb95aabfae8656277da62c3ead5
  1. Our side (writes the receiver signals and ours-meta.json):
       SPATIAL_PFFDTD_OUT=<ours> build/<preset>/tests/spatial_core_bench "[report][pffdtd]"
     (tests/bench/PffdtdComparisonBenchmarks.cpp describes the files).
  2. PFFDTD's CPU engine in double precision, built outside the clone (the
     Makefile's cpu_double target, with the system's HDF5):
       gcc -I<pffdtd>/c_cuda -Wall -Wextra -Wundef -Wpedantic -std=c99 -O3 \\
           <pffdtd>/c_cuda/fdtd_main.c -o <build>/fdtd_main_cpu_double.x \\
           -DPRECISION=2 -DUSING_CUDA=false -fopenmp -lgomp -lm -lhdf5
  3. A virtual environment of its own, with Python 3.9 and the packages of
     scripts/pffdtd-requirements.txt (its header says why these versions):
       python3.9 -m venv <venv>
       <venv>/bin/python -I -m pip install -r scripts/pffdtd-requirements.txt
  4. <venv>/bin/python -I scripts/compare-pffdtd.py --pffdtd <clone> \\
         --engine <build>/fdtd_main_cpu_double.x --ours <ours> --out <folder>

PFFDTD is set up here with the same calls, in the same order, as its
python/sim_setup.py, except that the grid spacing is given directly
(SimConsts(h=...)) instead of from fmax and PPW. Its model input is the JSON
that its Sketchup exporter writes; the box is written here as 12 triangles
with outward normals and the material on the back (inner) side, as in the
example models (sides = 1). The wall material of case B is the
frequency-independent impedance file that PFFDTD's
materials/adm_funcs.write_freq_ind_mat_from_Zn writes (DEF = [[0, xi, 0]]);
it is written here with h5py, because that module imports matplotlib.

Besides the two cases, a third PFFDTD run, "B-saf-faces", repeats B with
PFFDTD's surface-area correction factors (saf_bn in vox_out.h5) replaced by
the number of cut faces of each boundary node (the uncorrected area). It is a
diagnostic of where the two codes differ, not a configuration PFFDTD offers.

The script does not import anything from the repository's build tree.
"""

import argparse
import contextlib
import fcntl
import json
import math
import os
import pty
import re
import shutil
import struct
import subprocess
import sys
import termios
import time
from pathlib import Path

import h5py
import numpy as np
import scipy.signal as sps

PFFDTD_COMMIT = "aa319f6c86517cb95aabfae8656277da62c3ead5"
# PFFDTD's speed of sound is 343.2 sqrt(Tc / 20) (python/fdtd/sim_consts.py);
# the temperature is chosen to give c of ours-meta.json.
PFFDTD_REFERENCE_SPEED = 343.2
# PFFDTD's grid has this many cells of halo around the scene's bounding box
# (sim_setup.py: CartGrid(offset=3.5)).
PFFDTD_GRID_OFFSET_CELLS = 3.5
RELATIVE_HUMIDITY = 50.0  # used by PFFDTD only for air absorption in post-processing, which is not used here

# Case A: modes up to this frequency are listed; a mode is compared when no
# other mode of either discrete spectrum or of the continuous one lies within
# ISOLATION_HZ and when its mode shapes at the source and receiver multiply to
# at least MIN_COUPLING in magnitude (1 is the largest).
MODE_MAX_HZ = 150.0
ISOLATION_HZ = 2.0
MIN_COUPLING = 0.1
# Half width of the peak search around the continuous frequency.
SEARCH_HALF_WIDTH_HZ = 1.0

# Case B: octave bands (base-2 edges around the nominal centres) and the
# band covering both.
DECAY_BANDS = [("63 Hz", 62.5), ("125 Hz", 125.0), ("63+125 Hz", None)]
DECAY_FILTER_ORDER = 3  # Butterworth band pass of order 6, applied time-reversed
# The constant that a unit-sample source leaves in a closed room is taken as
# the mean of the last SETTLED_SECONDS of the record. The last
# DISCARDED_END_SECONDS of the filtered signal (where the time-reversed filter
# starts, on the record's abrupt end) are left out of the Schroeder integral.
SETTLED_SECONDS = 0.25
DISCARDED_END_SECONDS = 0.25
# The level of the last FLOOR_SECONDS of the integrated range, relative to
# the band's whole energy, is reported as the floor of the decay curve.
FLOOR_SECONDS = 0.5


def say(text=""):
    print(text, flush=True)


# ---------------------------------------------------------------- our side


def load_ours(folder):
    meta = json.loads((folder / "ours-meta.json").read_text())
    assert meta["format"] == "spatial-pffdtd-comparison 1", meta["format"]
    receivers = len(meta["receivers"])
    signals = {}
    for run in meta["runs"]:
        data = np.fromfile(folder / run["file"], dtype="<f8")
        assert data.size == receivers * run["samples"], (run["file"], data.size)
        signals[run["name"]] = data.reshape(receivers, run["samples"])
    return meta, signals


def run_by_name(meta, name):
    return next(run for run in meta["runs"] if run["name"] == name)


# ---------------------------------------------------------------- PFFDTD inputs


def box_triangles(size):
    """The 8 corners and 12 triangles of the box [0, W] x [0, D] x [0, H],
    each triangle's normal (b - a) x (c - a) pointing out of the box."""
    w, d, h = size
    pts = [[0, 0, 0], [w, 0, 0], [w, d, 0], [0, d, 0], [0, 0, h], [w, 0, h], [w, d, h], [0, d, h]]
    tris = [
        [0, 2, 1], [0, 3, 2],  # floor z = 0, normal -z
        [4, 5, 6], [4, 6, 7],  # ceiling z = H, normal +z
        [0, 7, 3], [0, 4, 7],  # x = 0, normal -x
        [1, 2, 6], [1, 6, 5],  # x = W, normal +x
        [0, 1, 5], [0, 5, 4],  # y = 0, normal -y
        [3, 7, 6], [3, 6, 2],  # y = D, normal +y
    ]
    p = np.array(pts, dtype=np.float64)
    centre = 0.5 * np.array(size, dtype=np.float64)
    for tri in tris:
        a, b, c = p[tri[0]], p[tri[1]], p[tri[2]]
        normal = np.cross(b - a, c - a)
        assert np.dot(normal, (a + b + c) / 3.0 - centre) > 0.0, tri
    return [[float(v) for v in row] for row in pts], tris


def write_model_json(path, size, material, source_xyz, receivers_xyz):
    """PFFDTD's model input, in the format of ruby_SU/RoomExporter.
    material None: every triangle is unlabelled ('_RIGID', sides 0)."""
    pts, tris = box_triangles(size)
    if material is None:
        name, sides = "_RIGID", 0
    else:
        name, sides = material, 1  # the material is on the back side, which faces the inside
    model = {
        "mats_hash": {name: {"tris": tris, "pts": pts, "color": [200, 200, 200], "sides": [sides] * len(tris)}},
        "sources": [{"xyz": [float(v) for v in source_xyz], "name": "S"}],
        "receivers": [{"xyz": [float(v) for v in xyz], "name": f"R{i + 1}"} for i, xyz in enumerate(receivers_xyz)],
        "export_datetime": "written by scripts/compare-pffdtd.py",
    }
    path.write_text(json.dumps(model, indent=1))


def write_resistive_material(path, specific_impedance):
    """What materials/adm_funcs.write_freq_ind_mat_from_Zn writes: one
    branch with D = F = 0 and E = the specific impedance."""
    with h5py.File(path, "w") as h5f:
        h5f.create_dataset("DEF", data=np.atleast_2d(np.array([0.0, specific_impedance, 0.0])))


def pffdtd_node_positions(pffdtd_modules, size, h, cells):
    """The PFFDTD grid nodes that coincide with our cell centres
    ((i + 1/2) h, ...), taken from PFFDTD's own CartGrid so that the
    positions written to the model JSON equal its node coordinates exactly."""
    CartGrid = pffdtd_modules["CartGrid"]
    with open(os.devnull, "w") as quiet, contextlib.redirect_stdout(quiet):
        grid = CartGrid(h=h, offset=PFFDTD_GRID_OFFSET_CELLS, bmin=np.zeros(3), bmax=np.array(size, dtype=np.float64), fcc=False)
    axes = [grid.xv, grid.yv, grid.zv]
    positions, indices = [], []
    for cell in cells:
        xyz, ixyz = [], []
        for axis in range(3):
            target = (cell[axis] + 0.5) * h
            index = int(np.argmin(np.abs(axes[axis] - target)))
            assert abs(axes[axis][index] - target) < 1e-9 * h, (cell, axis)
            xyz.append(float(axes[axis][index]))
            ixyz.append(index)
        positions.append(xyz)
        indices.append(ixyz)
    return positions, indices, (grid.Nx, grid.Ny, grid.Nz)


def import_pffdtd(pffdtd_folder):
    sys.path.insert(0, str(pffdtd_folder / "python"))
    from common.room_geo import RoomGeo
    from voxelizer.cart_grid import CartGrid
    from voxelizer.vox_grid import VoxGrid
    from voxelizer.vox_scene import VoxScene
    from fdtd.sim_comms import SimComms
    from fdtd.sim_consts import SimConsts
    from fdtd.sim_mats import SimMats
    from fdtd.rotate_sim_data import rotate_sim_data, sort_sim_data
    return dict(RoomGeo=RoomGeo, CartGrid=CartGrid, VoxGrid=VoxGrid, VoxScene=VoxScene, SimComms=SimComms,
                SimConsts=SimConsts, SimMats=SimMats, rotate_sim_data=rotate_sim_data, sort_sim_data=sort_sim_data)


def setup_pffdtd_case(m, case_dir, model_json, mat_folder, mat_files, temperature, h, duration, nprocs):
    """sim_setup.py's sequence with the grid spacing given directly. Returns
    what the checks and the report need."""
    case_dir = Path(case_dir).resolve()
    room_geo = m["RoomGeo"](str(model_json), az_el=[0.0, 0.0])
    room_geo.print_stats()
    source_xyz = room_geo.Sxyz[0]
    receivers_xyz = room_geo.Rxyz

    sim_consts = m["SimConsts"](Tc=temperature, rh=RELATIVE_HUMIDITY, h=h, fcc=False)
    sim_consts.save(case_dir)

    sim_mats = m["SimMats"](save_folder=case_dir)
    sim_mats.package(mat_files_dict=mat_files, mat_list=room_geo.mat_str, read_folder=mat_folder)

    cart_grid = m["CartGrid"](h=sim_consts.h, offset=PFFDTD_GRID_OFFSET_CELLS, bmin=room_geo.bmin, bmax=room_geo.bmax, fcc=False)
    cart_grid.print_stats()
    cart_grid.save(case_dir)

    sim_comms = m["SimComms"](save_folder=case_dir)
    sim_comms.prepare_source_pts(source_xyz)
    sim_comms.prepare_receiver_pts(receivers_xyz)
    sim_comms.prepare_source_signals(duration, sig_type="impulse")
    in_alpha = sim_comms.in_alpha.copy()
    out_alpha = sim_comms.out_alpha.copy()
    sim_comms.save()

    vox_grid = m["VoxGrid"](room_geo, cart_grid, Nvox_est=None, Nh=None)
    vox_grid.fill(Nprocs=nprocs)
    vox_grid.print_stats()

    vox_scene = m["VoxScene"](room_geo, cart_grid, vox_grid, fcc=False)
    vox_scene.calc_adj(Nprocs=nprocs)
    vox_scene.check_adj_full()
    vox_scene.save(case_dir)

    sim_comms.check_for_clashes(vox_scene.bn_ixyz)

    # sim_setup.py with save_folder_gpu == save_folder: the data the C
    # engines read (rotated so that Nx is the largest dimension, and sorted).
    m["rotate_sim_data"](case_dir)
    m["sort_sim_data"](case_dir)
    return dict(source_xyz=source_xyz, receivers_xyz=receivers_xyz, in_alpha=in_alpha, out_alpha=out_alpha,
                bmin=room_geo.bmin, bmax=room_geo.bmax, c=sim_consts.c, Ts=sim_consts.Ts, l=sim_consts.l, l2=sim_consts.l2,
                grid_counts=(cart_grid.Nx, cart_grid.Ny, cart_grid.Nz))


def run_engine(engine, case_dir, threads, log_path):
    """Runs PFFDTD's C engine in case_dir (it reads and writes the .h5 files
    of the current folder). Its progress display asks the terminal for its
    width through standard input (ioctl TIOCGWINSZ), so standard input is a
    pseudo-terminal of 0 columns; the output goes to log_path."""
    env = dict(os.environ)
    env["OMP_NUM_THREADS"] = str(threads)
    master, slave = pty.openpty()
    try:
        fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", 24, 0, 0, 0))
        with open(log_path, "w") as log:
            start = time.perf_counter()
            subprocess.run([str(engine)], cwd=case_dir, stdin=slave, stdout=log, stderr=subprocess.STDOUT, env=env, check=True)
            seconds = time.perf_counter() - start
    finally:
        os.close(master)
        os.close(slave)
    total = re.findall(r"Combined \(total\): ([0-9.]+)s, ([0-9.]+) Mvox/s", Path(log_path).read_text(errors="replace"))
    return seconds, (float(total[-1][0]), float(total[-1][1])) if total else (math.nan, math.nan)


def read_pffdtd_outputs(case_dir):
    """The receivers' signals: PFFDTD records the 8 nodes of each receiver's
    trilinear interpolation; they are summed with out_alpha as in its
    fdtd/process_outputs.py (initial_process), without its filters."""
    with h5py.File(case_dir / "sim_outs.h5", "r") as h5f:
        u_out = h5f["u_out"][...]
    with h5py.File(case_dir / "comms_out.h5", "r") as h5f:
        out_alpha = h5f["out_alpha"][...]
    with h5py.File(case_dir / "sim_consts.h5", "r") as h5f:
        consts = {key: h5f[key][()] for key in ("c", "h", "Ts", "SR", "l", "l2")}
    assert u_out.shape[0] == out_alpha.size
    signals = np.sum((u_out * out_alpha.flat[:][:, None]).reshape((*out_alpha.shape, -1)), axis=1)
    return signals, consts


def voxel_stats(case_dir, h):
    """Boundary nodes of PFFDTD's voxelization: how many links each has cut
    (1 face, 2 edge, 3 corner), and the surface-area factors of the lossy ones."""
    with h5py.File(case_dir / "vox_out.h5", "r") as h5f:
        adj_bn = h5f["adj_bn"][...]
        mat_bn = h5f["mat_bn"][...]
        saf_bn = h5f["saf_bn"][...]
    cut = np.sum(~adj_bn, axis=1)
    lossy = mat_bn >= 0
    stats = {"boundary_nodes": int(adj_bn.shape[0]), "lossy_nodes": int(np.sum(lossy)), "classes": []}
    for faces in sorted(set(cut[lossy].tolist())):
        sel = lossy & (cut == faces)
        stats["classes"].append({"cut_faces": int(faces), "nodes": int(np.sum(sel)), "saf_min": float(saf_bn[sel].min()),
                                 "saf_max": float(saf_bn[sel].max()), "saf_sum": float(saf_bn[sel].sum())})
    stats["area_corrected_m2"] = float(np.sum(saf_bn[lossy]) * h * h)
    stats["area_cut_faces_m2"] = float(np.sum(cut[lossy]) * h * h)
    return stats


def replace_saf_with_cut_faces(case_dir):
    with h5py.File(case_dir / "vox_out.h5", "r+") as h5f:
        adj_bn = h5f["adj_bn"][...]
        h5f["saf_bn"][...] = np.sum(~adj_bn, axis=1).astype(np.float64)


# ---------------------------------------------------------------- analysis


def hann_windowed(x):
    n = np.arange(x.size)
    return x * (0.5 - 0.5 * np.cos(2.0 * np.pi * n / (x.size - 1)))


def dtft_power(windowed, n, fs, f):
    value = np.dot(windowed, np.exp(-2j * np.pi * f / fs * n))
    return value.real ** 2 + value.imag ** 2


def spectral_peak_hz(x, fs, low, high):
    """The frequency of the largest |DTFT|^2 of the Hann-windowed signal in
    [low, high]: the coarse maximum of a zero-padded FFT (at least 8 times
    the length), then golden-section search within one bin (the method of
    spatial::findSpectralPeakHz, written again here for both codes)."""
    windowed = hann_windowed(x)
    n = np.arange(x.size)
    size = 1 << math.ceil(math.log2(8 * x.size))
    spectrum = np.fft.rfft(windowed, size)
    bin_hz = fs / size
    first = math.ceil(low / bin_hz)
    last = min(math.floor(high / bin_hz), size // 2)
    best = first + int(np.argmax(np.abs(spectrum[first:last + 1]) ** 2))
    centre = best * bin_hz
    a, b = max(low, centre - bin_hz), min(high, centre + bin_hz)
    ratio = 0.5 * (math.sqrt(5.0) - 1.0)
    c, d = b - ratio * (b - a), a + ratio * (b - a)
    pc, pd = dtft_power(windowed, n, fs, c), dtft_power(windowed, n, fs, d)
    for _ in range(200):
        if b - a <= 1e-12 * fs:
            break
        if pc > pd:
            b, d, pd = d, c, pc
            c = b - ratio * (b - a)
            pc = dtft_power(windowed, n, fs, c)
        else:
            a, c, pc = c, d, pd
            d = a + ratio * (b - a)
            pd = dtft_power(windowed, n, fs, d)
    return 0.5 * (a + b)


def discrete_mode_hz(order, counts, courant_squared, ts):
    """The eigenfrequency of mode `order` of the cell-centred 7-point scheme
    with rigid walls (docs/fdtd-numerical-scheme.md 5.3), for cubic cells:
    f = arcsin(sqrt(lambda^2 sum_a sin^2(m_a pi / (2 N_a)))) / (pi dt)."""
    s = sum(math.sin(m * math.pi / (2 * n)) ** 2 for m, n in zip(order, counts))
    return math.asin(math.sqrt(courant_squared * s)) / (math.pi * ts)


def mode_coupling(order, counts, source_cell, receiver_cell):
    """Product of the discrete mode shape cos(m pi (i + 1/2) / N) at the
    source and the receiver (cells), each normalised to 1 at its largest."""
    value = 1.0
    for m, n, i, j in zip(order, counts, source_cell, receiver_cell):
        value *= math.cos(m * math.pi * (i + 0.5) / n) * math.cos(m * math.pi * (j + 0.5) / n)
    return value


def octave_edges(centre):
    return centre / math.sqrt(2.0), centre * math.sqrt(2.0)


def band_edges(name, centre):
    if centre is not None:
        return octave_edges(centre)
    return octave_edges(62.5)[0], octave_edges(125.0)[1]


def schroeder_decay(x, fs, low, high):
    """EDT, T20 and T30 (s) of one band: the settled value (the constant
    pressure that a unit-sample source leaves in a closed room) is
    subtracted, the signal is filtered time-reversed by a Butterworth band
    pass, the end is cut off (see DISCARDED_END_SECONDS), and the Schroeder
    curve is fitted by least squares between 0 / -10 dB, -5 / -25 dB and
    -5 / -35 dB (first crossings). Also the floor (dB, see FLOOR_SECONDS)."""
    y = x - np.mean(x[-int(round(SETTLED_SECONDS * fs)):])
    sos = sps.butter(DECAY_FILTER_ORDER, [low, high], btype="bandpass", fs=fs, output="sos")
    y = sps.sosfilt(sos, y[::-1])[::-1]
    y = y[:y.size - int(round(DISCARDED_END_SECONDS * fs))]
    energy = np.cumsum((y ** 2)[::-1])[::-1]
    floor_db = 10.0 * math.log10(energy[y.size - int(round(FLOOR_SECONDS * fs))] / energy[0])
    edc = 10.0 * np.log10(np.maximum(energy / energy[0], 1e-300))
    t = np.arange(y.size) / fs

    def fit(top, bottom):
        i0 = int(np.argmax(edc <= top))
        i1 = int(np.argmax(edc <= bottom))
        if i1 <= i0:
            return math.nan
        slope = np.polyfit(t[i0:i1 + 1], edc[i0:i1 + 1], 1)[0]
        return -60.0 / slope

    return {"EDT": fit(0.0, -10.0), "T20": fit(-5.0, -25.0), "T30": fit(-5.0, -35.0), "floor dB": floor_db}


def diffuse_absorption_real(xi):
    """Diffuse-incidence absorption of a locally reacting wall of real
    specific impedance xi (Paris formula; R36 eq. (2) in docs/references.md)."""
    return 8.0 / xi * (1.0 + 1.0 / (1.0 + xi) - 2.0 / xi * math.log(1.0 + xi))


def relative_differences(ours, theirs):
    n = min(ours.size, theirs.size)
    d = ours[:n] - theirs[:n]
    return (float(np.max(np.abs(d)) / np.max(np.abs(theirs[:n]))),
            float(np.sqrt(np.mean(d ** 2)) / np.sqrt(np.mean(theirs[:n] ** 2))))


def second_difference(x):
    return x[2:] - 2.0 * x[1:-1] + x[:-2]


# ---------------------------------------------------------------- report


class Report:
    def __init__(self, path):
        self.lines = []
        self.path = path

    def __call__(self, text=""):
        self.lines.append(text)
        say(text)

    def table(self, header, rows):
        self("| " + " | ".join(header) + " |")
        self("|" + "|".join("---:" if i else "---" for i in range(len(header))) + "|")
        for row in rows:
            self("| " + " | ".join(row) + " |")
        self()

    def save(self):
        self.path.write_text("\n".join(self.lines) + "\n")


def fmt(value, digits=4):
    if value is None or (isinstance(value, float) and math.isnan(value)):
        return "-"
    return f"{value:.{digits}f}"


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--pffdtd", type=Path, required=True, help="the PFFDTD clone (commit %s)" % PFFDTD_COMMIT[:7])
    parser.add_argument("--engine", type=Path, required=True, help="PFFDTD's CPU engine in double precision (fdtd_main_cpu_double.x)")
    parser.add_argument("--ours", type=Path, required=True, help="the folder spatial_core_bench \"[report][pffdtd]\" wrote")
    parser.add_argument("--out", type=Path, required=True, help="output folder (PFFDTD's data and logs, report.md, results.json)")
    parser.add_argument("--threads", type=int, default=8, help="OMP_NUM_THREADS of PFFDTD's engine (default 8)")
    parser.add_argument("--nprocs", type=int, default=1, help="processes of PFFDTD's voxelizer (default 1)")
    parser.add_argument("--reuse", action="store_true", help="reuse PFFDTD's outputs already in --out (skip setup and runs)")
    args = parser.parse_args()

    pffdtd = args.pffdtd.resolve()
    head = subprocess.run(["git", "-C", str(pffdtd), "rev-parse", "HEAD"], capture_output=True, text=True)
    if head.returncode != 0 or head.stdout.strip() != PFFDTD_COMMIT:
        sys.exit(f"{pffdtd} is not a PFFDTD clone at commit {PFFDTD_COMMIT} "
                 f"(git rev-parse HEAD: {head.stdout.strip() or head.stderr.strip()})")
    engine = args.engine.resolve()
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    meta, ours = load_ours(args.ours.resolve())
    report = Report(out / "report.md")
    results = {"pffdtd_commit": PFFDTD_COMMIT}

    c = meta["speedOfSoundMetresPerSecond"]
    size = meta["roomM"]
    counts = meta["cellCounts"]
    h = meta["spacingM"][0]
    assert all(abs(s - h) < 1e-15 for s in meta["spacingM"])
    source_cell = meta["source"]["cell"]
    receiver_cells = [r["cell"] for r in meta["receivers"]]
    temperature = 20.0 * (c / PFFDTD_REFERENCE_SPEED) ** 2

    runs_a = [run for run in meta["runs"] if run["case"] == "A"]
    runs_b = [run for run in meta["runs"] if run["case"] == "B"]
    xi = runs_b[0]["specificImpedance"]
    duration = {"A": runs_a[0]["durationSeconds"], "B": runs_b[0]["durationSeconds"]}

    # ------------------------------------------------------------ PFFDTD runs
    os.chdir(out)  # PFFDTD's voxelizer writes temporary files into ./mmap_dat
    m = import_pffdtd(pffdtd)
    node_xyz, node_index, pffdtd_counts = pffdtd_node_positions(m, size, h, [source_cell] + receiver_cells)
    mat_folder = out / "materials"
    mat_folder.mkdir(exist_ok=True)
    write_resistive_material(mat_folder / "resistive.h5", xi)
    cases = {
        "A": dict(material=None, mat_files={}, duration=duration["A"]),
        "B": dict(material="Walls", mat_files={"Walls": "resistive.h5"}, duration=duration["B"]),
    }
    pffdtd_info = {}
    for name, case in cases.items():
        case_dir = out / f"pffdtd-{name}"
        info_path = case_dir / "driver-info.json"
        if not args.reuse:
            if case_dir.exists():
                shutil.rmtree(case_dir)
            case_dir.mkdir()
            model_json = case_dir / "model_export.json"
            write_model_json(model_json, size, case["material"], node_xyz[0], node_xyz[1:])
            say(f"PFFDTD {name}: setup (log in {case_dir / 'setup.log'})")
            start = time.perf_counter()
            with open(case_dir / "setup.log", "w") as log, contextlib.redirect_stdout(log), contextlib.redirect_stderr(log):
                setup = setup_pffdtd_case(m, case_dir, model_json, mat_folder, case["mat_files"], temperature, h, case["duration"],
                                          args.nprocs)
            setup_seconds = time.perf_counter() - start
            assert np.array_equal(setup["source_xyz"], np.array(node_xyz[0]))
            assert np.array_equal(setup["receivers_xyz"], np.array(node_xyz[1:]))
            assert np.array_equal(setup["bmin"], np.zeros(3)) and np.array_equal(setup["bmax"], np.array(size, dtype=np.float64))
            say(f"PFFDTD {name}: engine ({args.threads} threads, log in {case_dir / 'engine.log'})")
            engine_seconds, engine_total = run_engine(engine, case_dir, args.threads, case_dir / "engine.log")
            corrected = re.findall(r"mat: (\S+), original: ([-0-9.]+)% over, corrected: ([-0-9.]+)% over",
                                   (case_dir / "setup.log").read_text(errors="replace"))
            info = dict(setup_seconds=setup_seconds, engine_seconds=engine_seconds, engine_reported_seconds=engine_total[0],
                        engine_reported_mvox=engine_total[1], in_alpha_max=float(np.max(setup["in_alpha"])),
                        out_alpha_max=[float(v) for v in np.max(setup["out_alpha"], axis=1)], c=float(setup["c"]),
                        grid_counts=[int(v) for v in setup["grid_counts"]],
                        area_report=[{"material": mat, "uncorrected_over_percent": float(a), "corrected_over_percent": float(b)}
                                     for mat, a, b in corrected])
            info_path.write_text(json.dumps(info, indent=1))
            if name == "B":
                diag_dir = out / "pffdtd-B-saf-faces"
                if diag_dir.exists():
                    shutil.rmtree(diag_dir)
                shutil.copytree(case_dir, diag_dir, ignore=shutil.ignore_patterns("sim_outs.h5", "*.log", "driver-info.json"))
                replace_saf_with_cut_faces(diag_dir)
                say(f"PFFDTD B-saf-faces: engine ({args.threads} threads)")
                diag_seconds, diag_total = run_engine(engine, diag_dir, args.threads, diag_dir / "engine.log")
                (diag_dir / "driver-info.json").write_text(json.dumps(dict(engine_seconds=diag_seconds,
                                                                             engine_reported_seconds=diag_total[0]), indent=1))
        pffdtd_info[name] = json.loads(info_path.read_text())
    pffdtd_info["B-saf-faces"] = json.loads((out / "pffdtd-B-saf-faces" / "driver-info.json").read_text())

    theirs, consts = {}, {}
    for name in ("A", "B", "B-saf-faces"):
        theirs[name], consts[name] = read_pffdtd_outputs(out / f"pffdtd-{name}")
    vox_b = voxel_stats(out / "pffdtd-B", h)

    # ------------------------------------------------------------ parameters
    report(f"# PFFDTD comparison (PFFDTD {PFFDTD_COMMIT})")
    report()
    report("## Parameters")
    report()
    k = consts["A"]
    rows = []
    for run in meta["runs"]:
        rows.append([f"ours {run['name']}", fmt(run["courantNumber"], 6), f"{run['timeStepSeconds']:.6e}", fmt(run["sampleRateHz"], 3),
                     str(run["samples"]), fmt(run["durationSeconds"], 2)])
    for name in ("A", "B", "B-saf-faces"):
        k = consts[name]
        rows.append([f"PFFDTD {name}", fmt(float(k["l"]), 6), f"{float(k['Ts']):.6e}", fmt(float(k["SR"]), 3), str(theirs[name].shape[1]),
                     fmt(duration[name[0]], 2)])
    report.table(["run", "Courant number", "dt (s)", "fs (Hz)", "samples", "duration (s)"], rows)
    report(f"- Speed of sound: ours {c} m/s; PFFDTD {float(consts['A']['c']):.15g} m/s (Tc = {temperature:.12g} degC).")
    report(f"- Cell size h = {h} m on both sides. Ours: {counts[0]} x {counts[1]} x {counts[2]} cells, walls on the cell faces. "
           f"PFFDTD: grid of {pffdtd_counts[0]} x {pffdtd_counts[1]} x {pffdtd_counts[2]} nodes (3.5 cells of halo around the box), "
           f"node coordinates (k - 3.5) h + bmin, so the walls lie half way between nodes, as ours.")
    report(f"- Source cell {source_cell}, PFFDTD node {node_index[0]}, position {node_xyz[0]} m; "
           f"PFFDTD in_alpha max {pffdtd_info['A']['in_alpha_max']!r}; ours largest weight {meta['source']['largestWeight']!r}.")
    for i, cell in enumerate(receiver_cells):
        report(f"- Receiver R{i + 1} cell {cell}, PFFDTD node {node_index[i + 1]}, position {node_xyz[i + 1]} m; "
               f"PFFDTD out_alpha max {pffdtd_info['A']['out_alpha_max'][i]!r}; ours largest weight {meta['receivers'][i]['largestWeight']!r}.")
    report(f"- Case B walls: real specific impedance xi = {xi} (gamma = {1.0 / xi:.12g}); "
           f"normal-incidence R = {(xi - 1) / (xi + 1):.6g}. Ours: BoundaryAdmittance conductance 1/xi on all six faces. "
           f"PFFDTD: one material, DEF = [[0, {xi}, 0]], on the inner side of all 12 triangles.")
    report(f"- PFFDTD case B voxelization: {vox_b['boundary_nodes']} boundary nodes, {vox_b['lossy_nodes']} lossy.")
    for cls in vox_b["classes"]:
        report(f"  - lossy nodes with {cls['cut_faces']} cut face(s): {cls['nodes']}, saf from {cls['saf_min']:.6g} to {cls['saf_max']:.6g} "
               f"(sum {cls['saf_sum']:.6g})")
    report(f"  - absorbing area: corrected (sum of saf times h^2) {vox_b['area_corrected_m2']:.6g} m^2, "
           f"uncorrected (cut faces times h^2) {vox_b['area_cut_faces_m2']:.6g} m^2, box surface {2 * (size[0] * size[1] + size[0] * size[2] + size[1] * size[2])} m^2.")
    for entry in pffdtd_info["B"]["area_report"]:
        report(f"  - PFFDTD's own report for '{entry['material']}': original {entry['uncorrected_over_percent']}% over, "
               f"corrected {entry['corrected_over_percent']}% over.")
    report()
    results["vox_b"] = vox_b
    results["pffdtd_info"] = pffdtd_info

    # ------------------------------------------------------------ same Courant number
    report("## Same Courant number: ours (0.999/sqrt(3)) / (4 pi) against PFFDTD, sample by sample")
    report()
    report("Relative differences max|d| / max|PFFDTD| and rms(d) / rms(PFFDTD) over the whole record, on the raw "
           "signals and on their second differences (which remove the constant and the ramp a unit-sample source "
           "leaves in a closed room).")
    report()
    rows = []
    same = {}
    for ours_name, their_name in (("A-courant-0.999", "A"), ("B-courant-0.999", "B"), ("B-courant-0.999", "B-saf-faces")):
        run = run_by_name(meta, ours_name)
        assert abs(run["sampleRateHz"] - float(consts[their_name]["SR"])) < 1e-9 * run["sampleRateHz"]
        for r in range(len(receiver_cells)):
            a = ours[ours_name][r] / (4.0 * math.pi)
            b = theirs[their_name][r]
            raw = relative_differences(a, b)
            dd = relative_differences(second_difference(a), second_difference(b))
            same[f"{ours_name} vs {their_name} R{r + 1}"] = dict(raw=raw, second_difference=dd)
            rows.append([f"{ours_name} vs PFFDTD {their_name}", f"R{r + 1}", f"{raw[0]:.3e}", f"{raw[1]:.3e}", f"{dd[0]:.3e}", f"{dd[1]:.3e}"])
    report.table(["pair", "receiver", "max (raw)", "rms (raw)", "max (2nd diff)", "rms (2nd diff)"], rows)
    results["same_courant"] = same

    # ------------------------------------------------------------ case A
    report("## Case A: rigid walls, mode frequencies (receiver R1)")
    report()
    prod = run_by_name(meta, "A-production")
    matched = run_by_name(meta, "A-courant-0.999")
    k = consts["A"]
    # The lists run to 160 Hz (ours-meta.json), so that the gaps of the
    # modes near MODE_MAX_HZ count their neighbours above it.
    modes = prod["modes"]
    disc_theirs = {tuple(mode["order"]): discrete_mode_hz(mode["order"], counts, float(k["l2"]), float(k["Ts"])) for mode in modes}
    disc_matched = {tuple(mode["order"]): mode["discreteHz"] for mode in matched["modes"]}
    formula_vs_ours = max(abs(disc_theirs[o] - disc_matched[o]) for o in disc_theirs)
    disc_prod = {tuple(mode["order"]): mode["discreteHz"] for mode in modes}
    cont = {tuple(mode["order"]): mode["continuousHz"] for mode in modes}
    all_lists = [cont, disc_prod, disc_theirs]
    listed = [order for order in cont if cont[order] <= MODE_MAX_HZ]
    selected = []
    for order in listed:
        gaps = [min(abs(lst[order] - lst[other]) for other in lst if other != order) for lst in all_lists]
        coupling = mode_coupling(order, counts, source_cell, receiver_cells[0])
        if min(gaps) >= ISOLATION_HZ and abs(coupling) >= MIN_COUPLING:
            selected.append((order, min(gaps), coupling))
    report(f"{len(listed)} modes up to {MODE_MAX_HZ:g} Hz; {len(selected)} compared (no other mode within {ISOLATION_HZ:g} Hz in "
           f"the continuous or either discrete spectrum, |shape(S) shape(R1)| >= {MIN_COUPLING:g}). Peaks searched within "
           f"+-{SEARCH_HALF_WIDTH_HZ:g} Hz (at most half the gap) of the continuous frequency, Hann window over the whole "
           f"record ({duration['A']:g} s). Discrete frequencies: ours from spatial::rigidRoomModes (ours-meta.json); "
           f"PFFDTD's from the same formula with its Ts and l^2 (largest difference from rigidRoomModes on our "
           f"0.999 grid: {formula_vs_ours:.3e} Hz).")
    report()
    rows_a = []
    table_a = []
    for order, gap, coupling in selected:
        f0 = cont[order]
        half = min(SEARCH_HALF_WIDTH_HZ, 0.5 * gap)
        lo, hi = f0 - half, f0 + half
        f_prod = spectral_peak_hz(ours["A-production"][0], prod["sampleRateHz"], lo, hi)
        f_match = spectral_peak_hz(ours["A-courant-0.999"][0], matched["sampleRateHz"], lo, hi)
        f_theirs = spectral_peak_hz(theirs["A"][0], float(k["SR"]), lo, hi)
        entry = dict(order=list(order), continuous=f0, discrete_ours=disc_prod[order], discrete_pffdtd=disc_theirs[order],
                     peak_ours=f_prod, peak_ours_0999=f_match, peak_pffdtd=f_theirs, coupling=coupling, gap=gap)
        table_a.append(entry)
        rows_a.append([str(tuple(order)), fmt(f0), fmt(disc_prod[order]), fmt(f_prod), fmt(disc_theirs[order]), fmt(f_theirs),
                       fmt(f_match), f"{f_theirs - f_prod:+.4f}", f"{100 * (f_theirs - f_prod) / f_prod:+.3f}",
                       f"{f_prod - disc_prod[order]:+.1e}", f"{f_theirs - disc_theirs[order]:+.1e}", f"{f_theirs - f_match:+.1e}"])
    report.table(["mode", "continuous", "discrete ours", "peak ours", "discrete PFFDTD", "peak PFFDTD", "peak ours 0.999",
                  "PFFDTD - ours (Hz)", "(%)", "ours - its discrete", "PFFDTD - its discrete", "PFFDTD - ours 0.999"], rows_a)
    rows = []
    for entry in table_a:
        rows.append([str(tuple(entry["order"])), f"{100 * (entry['peak_ours'] - entry['continuous']) / entry['continuous']:+.3f}",
                     f"{100 * (entry['peak_pffdtd'] - entry['continuous']) / entry['continuous']:+.3f}",
                     f"{100 * (entry['discrete_ours'] - entry['continuous']) / entry['continuous']:+.3f}",
                     f"{100 * (entry['discrete_pffdtd'] - entry['continuous']) / entry['continuous']:+.3f}"])
    report("Against the continuous modes (%):")
    report()
    report.table(["mode", "peak ours", "peak PFFDTD", "discrete ours", "discrete PFFDTD"], rows)
    other = {}
    for r in range(1, len(receiver_cells)):
        worst = {"PFFDTD - ours 0.999": 0.0, "PFFDTD - its discrete": 0.0, "ours - its discrete": 0.0, "compared": 0}
        for order, gap, _ in selected:
            if abs(mode_coupling(order, counts, source_cell, receiver_cells[r])) < MIN_COUPLING:
                continue
            f0 = cont[order]
            half = min(SEARCH_HALF_WIDTH_HZ, 0.5 * gap)
            f_prod = spectral_peak_hz(ours["A-production"][r], prod["sampleRateHz"], f0 - half, f0 + half)
            f_match = spectral_peak_hz(ours["A-courant-0.999"][r], matched["sampleRateHz"], f0 - half, f0 + half)
            f_theirs = spectral_peak_hz(theirs["A"][r], float(k["SR"]), f0 - half, f0 + half)
            worst["PFFDTD - ours 0.999"] = max(worst["PFFDTD - ours 0.999"], abs(f_theirs - f_match))
            worst["PFFDTD - its discrete"] = max(worst["PFFDTD - its discrete"], abs(f_theirs - disc_theirs[order]))
            worst["ours - its discrete"] = max(worst["ours - its discrete"], abs(f_prod - disc_prod[order]))
            worst["compared"] += 1
        other[f"R{r + 1}"] = worst
        report(f"- R{r + 1}: {worst['compared']} of the modes above (coupling >= {MIN_COUPLING:g} there); largest |PFFDTD - ours 0.999| "
               f"{worst['PFFDTD - ours 0.999']:.2e} Hz, |PFFDTD - its discrete| {worst['PFFDTD - its discrete']:.2e} Hz, "
               f"|ours - its discrete| {worst['ours - its discrete']:.2e} Hz.")
    report()
    results["case_a"] = dict(modes=table_a, other_receivers=other, discrete_formula_vs_rigidRoomModes=formula_vs_ours)

    # ------------------------------------------------------------ case B
    report(f"## Case B: resistive walls (xi = {xi}), decay")
    report()
    volume = size[0] * size[1] * size[2]
    surface = 2 * (size[0] * size[1] + size[0] * size[2] + size[1] * size[2])
    alpha_d = diffuse_absorption_real(xi)
    alpha_n = 1.0 - ((xi - 1) / (xi + 1)) ** 2
    sabine = 24.0 * math.log(10.0) * volume / (c * surface * alpha_d)
    eyring = 24.0 * math.log(10.0) * volume / (-c * surface * math.log(1.0 - alpha_d))
    s_eff = vox_b["area_corrected_m2"]
    sabine_eff = 24.0 * math.log(10.0) * volume / (c * s_eff * alpha_d)
    eyring_eff = 24.0 * math.log(10.0) * volume / (-c * s_eff * math.log(1.0 - alpha_d))
    report(f"Diffuse-incidence absorption of xi = {xi} (Paris formula): {alpha_d:.4f}; normal incidence {alpha_n:.4f}. "
           f"V = {volume} m^3, S = {surface} m^2: Sabine {sabine:.4f} s, Eyring {eyring:.4f} s. With PFFDTD's corrected "
           f"absorbing area {s_eff:.4g} m^2: Sabine {sabine_eff:.4f} s, Eyring {eyring_eff:.4f} s.")
    report()
    report(f"Bands: Butterworth band pass of order {2 * DECAY_FILTER_ORDER}, applied time-reversed, after the mean of the "
           f"last {SETTLED_SECONDS:g} s (the constant a unit-sample source leaves in a closed room) is subtracted. Schroeder "
           f"integration to {DISCARDED_END_SECONDS:g} s before the end of the record ({duration['B']:g} s), leaving out the "
           f"time-reversed filter's start on the record's end. 'floor dB': the decay curve's level {FLOOR_SECONDS:g} s before "
           f"the end of the integration.")
    report()
    sources = [("ours", "B-production", ours["B-production"], run_by_name(meta, "B-production")["sampleRateHz"]),
               ("ours 0.999", "B-courant-0.999", ours["B-courant-0.999"], run_by_name(meta, "B-courant-0.999")["sampleRateHz"]),
               ("PFFDTD", "B", theirs["B"], float(consts["B"]["SR"])),
               ("PFFDTD saf=faces", "B-saf-faces", theirs["B-saf-faces"], float(consts["B-saf-faces"]["SR"]))]
    decay = {}
    for band_name, centre in DECAY_BANDS:
        low, high = band_edges(band_name, centre)
        rows = []
        for label, key, data, fs in sources:
            values = [schroeder_decay(data[r], fs, low, high) for r in range(data.shape[0])]
            decay[f"{band_name} {label}"] = values
            for metric in ("EDT", "T20", "T30", "floor dB"):
                per = [v[metric] for v in values]
                digits = 1 if metric == "floor dB" else 4
                rows.append([label, metric] + [fmt(v, digits) for v in per] + [fmt(float(np.mean(per)), digits)])
        report(f"### {band_name} ({low:.2f} to {high:.2f} Hz), seconds (floor in dB)")
        report()
        report.table(["code", "metric"] + [f"R{r + 1}" for r in range(len(receiver_cells))] + ["mean"], rows)
        rows = []
        for metric in ("EDT", "T20", "T30"):
            ref = [v[metric] for v in decay[f"{band_name} ours"]]
            cells = []
            for label in ("ours 0.999", "PFFDTD", "PFFDTD saf=faces"):
                per = [v[metric] for v in decay[f"{band_name} {label}"]]
                cells.append(" / ".join(f"{100 * (p - q) / q:+.2f}" for p, q in zip(per, ref)))
            rows.append([metric] + cells)
        report("Relative to ours (production), % per receiver R1 / R2 / R3:")
        report()
        report.table(["metric", "ours 0.999", "PFFDTD", "PFFDTD saf=faces"], rows)
    results["case_b"] = dict(decay=decay, alpha_diffuse=alpha_d, alpha_normal=alpha_n, sabine=sabine, eyring=eyring,
                             sabine_pffdtd_area=sabine_eff, eyring_pffdtd_area=eyring_eff)

    # ------------------------------------------------------------ times
    report("## Run times")
    report()
    rows = [[f"ours {run['name']}", f"{run['solverSeconds']:.3f}", f"FdtdParallelSolver, {run['solverThreads']} threads, "
             f"{counts[0] * counts[1] * counts[2]} cells"] for run in meta["runs"]]
    npts = pffdtd_counts[0] * pffdtd_counts[1] * pffdtd_counts[2]
    for name in ("A", "B"):
        info = pffdtd_info[name]
        rows.append([f"PFFDTD {name} setup", f"{info['setup_seconds']:.3f}", f"Python voxelizer and data, {args.nprocs} process(es)"])
        rows.append([f"PFFDTD {name} engine", f"{info['engine_seconds']:.3f}", f"C CPU engine, double, {args.threads} threads, {npts} nodes "
                     f"(engine's own total {info['engine_reported_seconds']} s)"])
    info = pffdtd_info["B-saf-faces"]
    rows.append(["PFFDTD B-saf-faces engine", f"{info['engine_seconds']:.3f}", f"engine's own total {info['engine_reported_seconds']} s"])
    report.table(["run", "seconds", "notes"], rows)

    (out / "results.json").write_text(json.dumps(results, indent=1, default=float))
    report.save()
    say(f"Wrote {out / 'report.md'} and {out / 'results.json'}")


if __name__ == "__main__":
    main()
