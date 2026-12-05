#!/usr/bin/env python3
"""Throwaway check for LF-Step 0 (NOT product code): 3-D 7-point leapfrog pressure scheme on a
cell-centred box grid (walls on cell faces, one grid spacing per axis).

  free    free-field amplitude and phase of the scaled additive point source
  modes   rigid 5 x 4 x 3 m room: spectral peaks against the eigenfrequencies of the discrete system
  tube    normal-incidence reflection factor of the frequency-independent resistive wall
  decay   5 x 4 x 3 m room with the same real impedance on all walls: decay against Sabine
  table   absorption coefficient -> real normalised impedance (normal incidence and diffuse field)
  wake    free field: what is left of the direct sound when the reference run is cut at a finite time

Needs numpy only. Results are quoted in docs/fdtd-numerical-scheme.md, docs/acoustic-boundary-conditions.md and
docs/hybrid-ir-design.md.
"""
import sys
import time
import numpy as np

C = 343.0  # m/s


def make_grid(size_m, c, f_max, ppw, safety=0.95):
    target = c / (f_max * ppw)
    n = [int(np.ceil(l / target - 1e-9)) for l in size_m]
    h = [l / k for l, k in zip(size_m, n)]
    dt = safety / (c * np.sqrt(sum(1.0 / x ** 2 for x in h)))
    return n, h, dt


def trilinear(pos, h, n):
    """Weights on the 8 surrounding cell centres ((i + 1/2) h). Outside the lattice: mirror (rigid wall)."""
    base, frac = [], []
    for a in range(3):
        u = pos[a] / h[a] - 0.5
        i0 = int(np.floor(u))
        base.append(i0)
        frac.append(u - i0)
    out = []
    for dx in (0, 1):
        for dy in (0, 1):
            for dz in (0, 1):
                w = ((frac[0] if dx else 1 - frac[0]) * (frac[1] if dy else 1 - frac[1])
                     * (frac[2] if dz else 1 - frac[2]))
                idx = tuple(min(max(i + d, 0), k - 1) for i, d, k in zip(base, (dx, dy, dz), n))
                out.append((idx, w))
    return out


def simulate(n, h, dt, src, rcvs, s, steps, c=C, admittance=None, record_energy=False):
    """p[n+1] = ((2 p[n] + sum_axes lam_a^2 (neighbour differences)) - (1 - G/2) p[n-1] + source) / (1 + G/2)
    G = sum over the wall faces of the cell of lam_a * gamma_face (gamma = rho c / Z, 0 = rigid).
    Source: + 4 pi c^2 dt^2 / (cell volume) * weight * s[n], so that the free-field pressure is s(t - r/c) / r."""
    lam = [c * dt / x for x in h]
    lam2 = [x * x for x in lam]
    p = np.zeros(n)
    pm = np.zeros(n)
    g = np.zeros(n)
    if admittance is not None:
        g[0, :, :] += lam[0] * admittance[0]
        g[-1, :, :] += lam[0] * admittance[1]
        g[:, 0, :] += lam[1] * admittance[2]
        g[:, -1, :] += lam[1] * admittance[3]
        g[:, :, 0] += lam[2] * admittance[4]
        g[:, :, -1] += lam[2] * admittance[5]
    scale = 4.0 * np.pi * c * c * dt * dt / (h[0] * h[1] * h[2])
    src_w = trilinear(src, h, n)
    rcv_w = [trilinear(r, h, n) for r in rcvs]
    out = np.zeros((len(rcvs), steps))
    energy = np.zeros(steps)
    for k in range(steps):
        for j, w in enumerate(rcv_w):
            out[j, k] = sum(p[i] * ww for i, ww in w)
        rhs = 2.0 * p
        rhs[1:, :, :] += lam2[0] * (p[:-1, :, :] - p[1:, :, :])
        rhs[:-1, :, :] += lam2[0] * (p[1:, :, :] - p[:-1, :, :])
        rhs[:, 1:, :] += lam2[1] * (p[:, :-1, :] - p[:, 1:, :])
        rhs[:, :-1, :] += lam2[1] * (p[:, 1:, :] - p[:, :-1, :])
        rhs[:, :, 1:] += lam2[2] * (p[:, :, :-1] - p[:, :, 1:])
        rhs[:, :, :-1] += lam2[2] * (p[:, :, 1:] - p[:, :, :-1])
        if k < len(s):
            for i, ww in src_w:
                rhs[i] += scale * ww * s[k]
        pn = (rhs - (1.0 - 0.5 * g) * pm) / (1.0 + 0.5 * g)
        if record_energy:  # discrete energy up to a constant factor, at time step k + 1/2
            d = pn - p
            e = 0.5 * np.sum(d * d)
            for a in range(3):
                hi = [slice(None)] * 3
                lo = [slice(None)] * 3
                hi[a] = slice(1, None)
                lo[a] = slice(None, -1)
                e += 0.5 * lam2[a] * np.sum((pn[tuple(hi)] - pn[tuple(lo)]) * (p[tuple(hi)] - p[tuple(lo)]))
            energy[k] = e
        pm = p
        p = pn
    return out, energy


def lowpass_pulse(fs, fc, half_width_periods=4.0):
    """Kaiser-windowed sinc with unit sum (unit gain at 0 Hz). Returns the pulse and its centre index."""
    m = int(np.ceil(half_width_periods * fs / fc))
    k = np.arange(-m, m + 1)
    g = 2 * fc / fs * np.sinc(2 * fc / fs * k) * np.kaiser(2 * m + 1, 9.0)
    return g / g.sum(), m


def alpha_normal(xi):
    return 1 - ((xi - 1) / (xi + 1)) ** 2


def alpha_diffuse(xi):  # real normalised impedance, locally reacting wall, diffuse incidence
    return 8 / xi * (1 - 2 / xi * np.log(1 + xi) + 1 / (1 + xi))


def xi_from_alpha_normal(a):
    r = np.sqrt(1 - a)
    return (1 + r) / (1 - r)


def xi_from_alpha_diffuse(a):  # the branch xi >= 1.567 (hard side)
    lo, hi = 1.567, 1e9
    for _ in range(200):
        mid = np.sqrt(lo * hi)
        if alpha_diffuse(mid) > a:
            lo = mid
        else:
            hi = mid
    return np.sqrt(lo * hi)


def run_free():
    f_max = 400.0
    for ppw in (8, 10, 14):
        size = (9.0, 9.0, 9.0)
        n, h, dt = make_grid(size, C, f_max, ppw)
        fs = 1 / dt
        g, m = lowpass_pulse(fs, 1.2 * f_max)
        src = (4.513, 4.471, 4.532)
        d3 = 2.0 / np.sqrt(3)
        rcvs = [(src[0] + 1.0, src[1], src[2]), (src[0] + 2.0, src[1], src[2]),
                (src[0] + d3 + 0.011, src[1] + d3 - 0.007, src[2] + d3 + 0.013)]
        steps = int((2.2 / C) * fs) + 2 * m + 10  # ends before the first wall reflection of the pulse arrives
        t0 = time.time()
        out, _ = simulate(n, h, dt, src, rcvs, g, steps)
        print(f"ppw {ppw}: cells {n} h {h[0]:.4f} m fs {fs:.1f} Hz steps {steps} ({time.time() - t0:.1f} s)")
        nfft = 1 << 15
        f = np.fft.rfftfreq(nfft, dt)
        s_spec = np.fft.rfft(g, nfft)
        for k, r in enumerate(rcvs):
            d = np.linalg.norm(np.array(r) - np.array(src))
            p_spec = np.fft.rfft(out[k], nfft)
            cells = []
            for ft in (50.0, 100.0, 200.0, 400.0):
                i = np.argmin(abs(f - ft))
                ratio = p_spec[i] / (s_spec[i] * np.exp(-2j * np.pi * f[i] * d / C) / d)
                cells.append(f"{f[i]:5.1f} Hz {20 * np.log10(abs(ratio)):+.3f} dB {np.degrees(np.angle(ratio)):+.2f} deg")
            print(f"   receiver {k} at {d:.3f} m: " + " | ".join(cells))


def run_modes(f_max=200.0, ppw=10.0, duration=6.0):
    size = (5.0, 4.0, 3.0)
    n, h, dt = make_grid(size, C, f_max, ppw)
    fs = 1 / dt
    g, _ = lowpass_pulse(fs, 1.2 * f_max)
    g = np.diff(np.diff(np.concatenate(([0, 0], g))))  # two zeros at 0 Hz: no offset, no ramp
    steps = int(duration * fs)
    out, en = simulate(n, h, dt, (0.31, 0.27, 0.23), [(4.63, 3.71, 2.79)], g, steps, record_energy=True)
    after = en[len(g) + 5:]
    print(f"cells {n} h {[round(x, 4) for x in h]} fs {fs:.1f} Hz steps {steps}")
    print(f"energy after the source has stopped: min/max - 1 = {after.min() / after.max() - 1:.3e}")
    lam = [C * dt / x for x in h]
    nfft = 1 << int(np.ceil(np.log2(steps * 8)))
    spec = np.abs(np.fft.rfft(out[0] * np.hanning(steps), nfft))
    f = np.fft.rfftfreq(nfft, dt)
    modes = []
    for nx in range(0, 12):
        for ny in range(0, 10):
            for nz in range(0, 8):
                if nx + ny + nz == 0:
                    continue
                fa = C / 2 * np.sqrt((nx / size[0]) ** 2 + (ny / size[1]) ** 2 + (nz / size[2]) ** 2)
                if fa > f_max:
                    continue
                arg = np.sqrt(sum((lam[a] * np.sin(np.pi * q / (2 * n[a]))) ** 2 for a, q in enumerate((nx, ny, nz))))
                modes.append((fa, np.arcsin(arg) / (np.pi * dt), (nx, ny, nz)))
    modes.sort()
    print(" mode       continuous  discrete  (error %)  spectral peak  peak - discrete")
    for fa, fd, q in modes[:20]:
        i0 = np.argmin(abs(f - fd))
        lo = max(i0 - 6, 1)
        ip = lo + np.argmax(spec[lo:i0 + 7])
        a, b, cc = np.log(spec[ip - 1]), np.log(spec[ip]), np.log(spec[ip + 1])
        fp = f[ip] + 0.5 * (a - cc) / (a - 2 * b + cc) * (f[1] - f[0])
        print(f" {q}  {fa:9.3f}  {fd:9.3f}  ({(fd / fa - 1) * 100:+.3f})  {fp:9.3f}  {fp - fd:+.4f}")
    print(f"modes up to {f_max:.0f} Hz: {len(modes)}; largest |discrete / continuous - 1| = "
          f"{max(abs(fd / fa - 1) for fa, fd, _ in modes) * 100:.3f} %")


def run_tube():
    f_max = 400.0
    target = C / (f_max * 10)
    nx = int(np.ceil(40.0 / target))
    n = [nx, 1, 1]
    h = [40.0 / nx, target, target]
    dt = 0.95 / (C * np.sqrt(sum(1 / x ** 2 for x in h)))
    fs = 1 / dt
    g, m = lowpass_pulse(fs, 1.2 * f_max)
    g = np.diff(np.concatenate(([0.0], g, [0.0])))  # in one dimension this source radiates the time integral of s
    xs = (int(20.0 / h[0]) + 0.5) * h[0]
    xr = (int(30.0 / h[0]) + 0.5) * h[0]
    extra = 2 * (40.0 - xr)
    steps = int((xr - xs + extra + 6) / C * fs) + 2 * m
    split = int(((xr - xs) + extra / 2) / C * fs) + m
    nfft = 1 << 16
    f = np.fft.rfftfreq(nfft, dt)
    print(f"tube 40 m, h {h[0]:.4f} m, fs {fs:.1f} Hz; reflected path is {extra:.3f} m longer than the direct one")
    for xi in (1.0, 2.0, 10.0, 50.0):
        out, en = simulate(n, h, dt, (xs, h[1] / 2, h[2] / 2), [(xr, h[1] / 2, h[2] / 2)], g, steps,
                           admittance=[0, 1 / xi, 0, 0, 0, 0], record_energy=True)
        direct = np.fft.rfft(out[0, :split], nfft)
        refl = np.fft.rfft(out[0, split:], nfft) * np.exp(-2j * np.pi * f * split * dt)
        cells = []
        for ft in (50, 100, 200, 400):
            i = np.argmin(abs(f - ft))
            cells.append(f"{ft} Hz |R| {abs(refl[i] / direct[i]):.4f}")
        e = en[len(g) + 2:]
        print(f"xi {xi:5.1f}: expected R {(xi - 1) / (xi + 1):+.4f} | " + " | ".join(cells)
              + f" | energy never increases: {bool(np.all(np.diff(e) <= 1e-12 * e.max()))}")


def run_decay(alpha, duration):
    size = (5.0, 4.0, 3.0)
    n, h, dt = make_grid(size, C, 400.0, 10)
    fs = 1 / dt
    g, _ = lowpass_pulse(fs, 480.0)
    g = np.diff(np.diff(np.concatenate(([0, 0], g))))
    vol = np.prod(size)
    area = 2 * (size[0] * size[1] + size[1] * size[2] + size[0] * size[2])
    sabine = 24 * np.log(10) / C * vol / (area * alpha)
    eyring = 24 * np.log(10) / C * vol / (-area * np.log(1 - alpha))
    print(f"alpha {alpha}: Sabine {sabine:.3f} s, Eyring {eyring:.3f} s, cells {int(np.prod(n))}, fs {fs:.0f} Hz")
    steps = int(duration * fs)
    t = np.arange(steps) * dt
    nfft = 1 << int(np.ceil(np.log2(2 * steps)))
    f = np.fft.rfftfreq(nfft, dt)
    for name, xi in (("diffuse", xi_from_alpha_diffuse(alpha)), ("normal ", xi_from_alpha_normal(alpha))):
        out, en = simulate(n, h, dt, (1.1, 0.9, 1.3), [(3.7, 2.9, 1.7), (2.2, 3.1, 0.8)], g, steps,
                           admittance=[1 / xi] * 6, record_energy=True)
        e = en[len(g) + 5:]
        e_db = 10 * np.log10(e / e[0])
        m = (e_db <= -5) & (e_db >= -35)
        te = np.arange(len(e)) * dt
        total = -60 / np.polyfit(te[m], e_db[m], 1)[0]
        cells = []
        for fc in (63.0, 125.0, 250.0):
            w = 1 / np.sqrt(1 + (f / (fc * np.sqrt(2))) ** 12) / np.sqrt(1 + ((fc / np.sqrt(2)) / np.maximum(f, 1e-9)) ** 12)
            vals = []
            for k in range(out.shape[0]):
                x = np.fft.irfft(np.fft.rfft(out[k], nfft) * w, nfft)[:steps]
                edc = np.cumsum(x[::-1] ** 2)[::-1]
                d = 10 * np.log10(edc / edc[0] + 1e-300)
                mm = (d <= -5) & (d >= -25)
                vals.append(-60 / np.polyfit(t[mm], d[mm], 1)[0])
            cells.append(f"{fc:.0f} Hz T20 " + ", ".join(f"{v:.3f}" for v in vals))
        print(f"  {name} xi {xi:7.2f}: energy never increases: {bool(np.all(np.diff(e) <= 1e-12 * e.max()))}"
              f" | T from total energy (-5 to -35 dB) {total:.3f} s | " + " | ".join(cells))


def run_wake():
    """Free field in a 34 m rigid box, observed only until the first wall reflection arrives (81 ms).
    The reference for the direct-sound subtraction is the same series cut at T_ref (2 ms half-cosine fade).
    Residual = full series - cut series; both are deconvolved by the complex spectrum of the injected pulse
    (same step origin as the receiver series) inside the valid band."""
    f_max, ppw = 200.0, 10.0
    size = (34.0, 34.0, 34.0)
    n, h, dt = make_grid(size, C, f_max, ppw)
    fs = 1 / dt
    g, _ = lowpass_pulse(fs, 1.2 * f_max)
    s = np.diff(g, 2)  # two zeros at 0 Hz
    t_exc = len(s) / fs
    src = np.array((17.013, 16.971, 17.032))
    u = np.array((1.0, 1.0, 1.0)) / np.sqrt(3)
    rcvs = [src + (2.0, 0, 0), src + 2.0 * u + (0.011, -0.007, 0.013),
            src + (6.0, 0, 0), src + 6.0 * u + (0.011, -0.007, 0.013)]
    steps = int(0.0810 * fs)
    t0 = time.time()
    out, _ = simulate(n, h, dt, tuple(src), [tuple(r) for r in rcvs], s, steps)
    print(f"cells {n} h {h[0]:.4f} m fs {fs:.1f} Hz steps {steps} ({steps / fs * 1e3:.1f} ms) "
          f"pulse {len(s)} samples ({t_exc * 1e3:.1f} ms) ({time.time() - t0:.1f} s)")
    nfft = 1 << 14
    f = np.fft.rfftfreq(nfft, dt)
    s_spec = np.fft.rfft(s, nfft)

    def edge(x, lo, hi):
        return np.clip((x - lo) / (hi - lo), 0.0, 1.0)

    w = np.sin(0.5 * np.pi * edge(f, 15.0, 25.0)) ** 2 * np.cos(0.5 * np.pi * edge(f, f_max, 1.15 * f_max)) ** 2
    band = w > 0
    t = np.arange(steps) / fs

    def in_band(x):
        return np.sum(abs(np.fft.rfft(x, nfft)[band] / s_spec[band] * w[band]) ** 2)

    fade = 0.002
    for k, r in enumerate(rcvs):
        d = np.linalg.norm(r - src)
        t_end = d / C + t_exc
        cells = []
        for tau in (0.0, 0.002, 0.005, 0.010, 0.020):
            t_ref = t_end + tau
            win = np.where(t < t_ref - fade, 1.0,
                           np.where(t < t_ref, 0.5 * (1 + np.cos(np.pi * (t - (t_ref - fade)) / fade)), 0.0))
            res = out[k] * (1.0 - win)
            raw = 10 * np.log10(np.sum(res ** 2) / np.sum(out[k] ** 2) + 1e-300)
            dec = 10 * np.log10(in_band(res) / in_band(out[k]) + 1e-300)
            cells.append(f"+{tau * 1e3:.0f} ms: raw {raw:.1f} dB, in band {dec:.1f} dB")
        print(f" receiver {k} at {d:.3f} m (direct ends {t_end * 1e3:.1f} ms): " + " | ".join(cells))
        # pulse-centre check: the deconvolved peak must sit at d / c whatever the pulse delay is
        h_dec = np.fft.irfft(np.fft.rfft(out[k], nfft) / np.where(band, s_spec, 1.0) * w, nfft)
        i = int(np.argmax(abs(h_dec)))
        y0, y1, y2 = abs(h_dec[i - 1]), abs(h_dec[i]), abs(h_dec[i + 1])
        peak = (i + 0.5 * (y0 - y2) / (y0 - 2 * y1 + y2)) / fs
        print(f"    deconvolved peak at {peak * 1e3:.3f} ms, d / c = {d / C * 1e3:.3f} ms, "
              f"peak * d / (band-limited unit impulse peak) = {h_dec[i] * d / (2 * np.sum(w) / nfft):+.4f}")


def run_table():
    xs = np.linspace(1.0, 3.0, 200001)
    print(f"largest diffuse-field absorption of a real impedance: {alpha_diffuse(xs).max():.4f} at xi {xs[np.argmax(alpha_diffuse(xs))]:.3f}")
    for a in (0.01, 0.02, 0.05, 0.10, 0.17, 0.29, 0.55, 0.80, 0.90, 0.95):
        print(f"alpha {a:4.2f}: xi (normal incidence) {xi_from_alpha_normal(a):8.2f}   xi (diffuse field) {xi_from_alpha_diffuse(a):8.2f}")


if __name__ == "__main__":
    what = sys.argv[1] if len(sys.argv) > 1 else ""
    if what == "free":
        run_free()
    elif what == "modes":
        run_modes(*(float(x) for x in sys.argv[2:5]))
    elif what == "tube":
        run_tube()
    elif what == "decay":
        run_decay(float(sys.argv[2]), float(sys.argv[3]))
    elif what == "wake":
        run_wake()
    elif what == "table":
        run_table()
    else:
        print(__doc__)
