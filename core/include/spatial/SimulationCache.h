#pragma once

#include "spatial/WaveField.h"

#include <cstddef>
#include <list>
#include <vector>

namespace spatial
{

// The results of the wave simulation kept for reuse
// (docs/wave-acoustics-design.md 7; LF-Step 5b, owner's decision
// 2026-12-07). Separate from the results of the ray tracing.
//
// A result is kept with its request and found again by an equal request:
// the room, the materials' identifiers and absorption coefficients, the
// speed of sound, the source and receiver positions, the maximum frequency,
// the points per wavelength, the duration, the free-field reference with
// its tail multiple and the slices (LF-Step 7c: their point, frames, limits
// and frequencies), all compared exactly. The thread count and the budget
// are not compared: they do not change the result. Nor are the host rate,
// the lower edge f_low, the crossover and the DSP: they act after the
// simulation (buildWaveImpulseResponse and the combination redo them from
// the result). A result is kept only when it is complete and of this code's
// waveFieldSolverVersion.
//
// At most maxEntries results and maxBytes bytes (resultBytes); the least
// recently used go first. In memory only (projects compute again when they
// are opened). Not thread-safe: one thread uses it (in the plug-in, the
// management thread; LF-Step 6).
class SimulationCache
{
public:
    // 4 results, 48 MiB (owner's decisions, 2026-12-07 and, with the
    // slices, 2026-12-08). A result of a 10 s IR at 1 kHz is about 3.5 MB
    // (the formula; wave-acoustics-design.md 7), and its slices at most
    // 8 MiB (WaveFieldSliceRequest's limits).
    static constexpr std::size_t defaultMaxEntries = 4;
    static constexpr std::size_t defaultMaxBytes = std::size_t { 48 } * 1024 * 1024;

    explicit SimulationCache (std::size_t maxEntries = defaultMaxEntries, std::size_t maxBytes = defaultMaxBytes);

    // The result kept for an equal request, which becomes the most recently
    // used; null when there is none. Valid until the next store or clear:
    // find and maximumFrequenciesHz do not move or drop results.
    [[nodiscard]] const WaveFieldResult* find (const WaveFieldRequest& request);

    // The maximum frequencies of the results kept for requests equal to
    // this one in every compared field but the maximum frequency, the
    // duration (which follows the grid's rate; makeWaveFieldRequest) and the
    // slices' frequencies (which follow the maximum frequency), in
    // ascending order. For the reuse when the crossover is lowered
    // (generateCachedWaveImpulseResponse).
    [[nodiscard]] std::vector<double> maximumFrequenciesHz (const WaveFieldRequest& request) const;

    // Keeps the result as the most recently used (in place of one kept for
    // an equal request), then drops the least recently used ones beyond the
    // limits. False, keeping nothing new, when the result is not complete, is
    // of another solver version, or alone is larger than maxBytes.
    bool store (const WaveFieldRequest& request, WaveFieldResult result);

    void clear() noexcept;
    [[nodiscard]] std::size_t size() const noexcept { return entries.size(); }
    [[nodiscard]] std::size_t bytes() const noexcept { return totalBytes; }

    // The bytes counted for a result: 8 per sample of the receiver signals,
    // the free-field signals and the excitation, and the slices'
    // WaveFieldSlices::bytes. The rest (the walls' fits, the summaries) is a
    // few kilobytes and is left out.
    [[nodiscard]] static std::size_t resultBytes (const WaveFieldResult& result) noexcept;

private:
    struct Entry
    {
        WaveFieldRequest request;
        WaveFieldResult result;
        std::size_t bytes = 0;
    };

    std::size_t maxEntries;
    std::size_t maxBytes;
    std::size_t totalBytes = 0;
    // The least recently used first. A list, so that find marks an entry
    // used by moving its node (splice), and the results stay where they are.
    std::list<Entry> entries;
};

} // namespace spatial
