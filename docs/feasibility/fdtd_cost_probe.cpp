// Throwaway feasibility benchmark (NOT product code): cost of one 3-D 7-point leapfrog pressure update.
// Rigid box, cell-centred grid with one layer of ghost cells (mirror), no source, no receiver, no boundary filter.
// usage: fdtd_cost_probe NX NY NZ STEPS THREADS [f|d]
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

template <typename Real>
static double run(int nx, int ny, int nz, int steps, int threads)
{
    const size_t sx = size_t(nx) + 2, sy = size_t(ny) + 2, sz = size_t(nz) + 2;
    const size_t total = sx * sy * sz;
    std::vector<Real> a(total, Real(0)), b(total, Real(0));
    auto idx = [=](size_t i, size_t j, size_t k) { return (k * sy + j) * sx + i; };
    a[idx(sx / 2, sy / 2, sz / 2)] = Real(1);
    const Real l2 = Real(0.95 * 0.95 / 3.0);
    const Real centre = Real(2) - Real(6) * l2;
    Real* cur = a.data();
    Real* old = b.data();
    auto slab = [&](int k0, int k1) {
        for (int k = k0; k < k1; ++k)
            for (size_t j = 1; j <= size_t(ny); ++j) {
                const Real* c = cur + idx(0, j, size_t(k));
                Real* o = old + idx(0, j, size_t(k));
                const ptrdiff_t dj = ptrdiff_t(sx), dk = ptrdiff_t(sx * sy);
                for (size_t i = 1; i <= size_t(nx); ++i)
                    o[i] = centre * c[i] + l2 * (c[i - 1] + c[i + 1] + c[ptrdiff_t(i) - dj] + c[ptrdiff_t(i) + dj] + c[ptrdiff_t(i) - dk] + c[ptrdiff_t(i) + dk]) - o[i];
            }
    };
    auto mirror = [&](Real* p) { // rigid walls: ghost cell = neighbouring interior cell
        for (size_t k = 1; k <= size_t(nz); ++k)
            for (size_t j = 1; j <= size_t(ny); ++j) { p[idx(0, j, k)] = p[idx(1, j, k)]; p[idx(sx - 1, j, k)] = p[idx(sx - 2, j, k)]; }
        for (size_t k = 1; k <= size_t(nz); ++k)
            for (size_t i = 1; i <= size_t(nx); ++i) { p[idx(i, 0, k)] = p[idx(i, 1, k)]; p[idx(i, sy - 1, k)] = p[idx(i, sy - 2, k)]; }
        for (size_t j = 1; j <= size_t(ny); ++j)
            for (size_t i = 1; i <= size_t(nx); ++i) { p[idx(i, j, 0)] = p[idx(i, j, 1)]; p[idx(i, j, sz - 1)] = p[idx(i, j, sz - 2)]; }
    };
    const auto t0 = std::chrono::steady_clock::now();
    for (int n = 0; n < steps; ++n) {
        mirror(cur);
        if (threads <= 1) slab(1, nz + 1);
        else {
            std::vector<std::thread> pool;
            for (int t = 0; t < threads; ++t) {
                const int k0 = 1 + int((long long)nz * t / threads), k1 = 1 + int((long long)nz * (t + 1) / threads);
                pool.emplace_back(slab, k0, k1);
            }
            for (auto& th : pool) th.join();
        }
        std::swap(cur, old);
    }
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    double sum = 0; for (size_t i = 0; i < total; ++i) sum += double(cur[i]) * double(cur[i]);
    std::printf("%s %dx%dx%d cells=%zu steps=%d threads=%d  %.3f s  %.1f M updates/s  (%.2f ns/update)  check=%.6e  mem=%.1f MiB\n",
                sizeof(Real) == 4 ? "float " : "double", nx, ny, nz, size_t(nx) * ny * nz, steps, threads, seconds,
                double(nx) * ny * nz * steps / seconds / 1e6, seconds * 1e9 / (double(nx) * ny * nz * steps), sum, 2.0 * total * sizeof(Real) / 1048576.0);
    return seconds;
}

int main(int argc, char** argv)
{
    if (argc < 6) { std::puts("usage: fdtd_cost_probe NX NY NZ STEPS THREADS [f|d]"); return 1; }
    const int nx = std::atoi(argv[1]), ny = std::atoi(argv[2]), nz = std::atoi(argv[3]), steps = std::atoi(argv[4]), threads = std::atoi(argv[5]);
    const bool useFloat = argc > 6 && argv[6][0] == 'f';
    if (useFloat) run<float>(nx, ny, nz, steps, threads); else run<double>(nx, ny, nz, steps, threads);
    return 0;
}
