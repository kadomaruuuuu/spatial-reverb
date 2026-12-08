#include "spatial/SimulationCache.h"

#include <algorithm>
#include <utility>

namespace spatial
{
namespace
{
// What simulateWaveField reads of a material (its walls carry the
// identifier and the fit of the absorption coefficients).
bool sameMaterials (const WaveFieldRequest& a, const WaveFieldRequest& b)
{
    for (std::size_t face = 0; face < faceCount; ++face)
        if (a.materials[face].id != b.materials[face].id || a.materials[face].absorption != b.materials[face].absorption)
            return false;
    return true;
}

// The slices' settings but their frequencies (which the plug-in derives
// from the maximum frequency, as the duration; LF-Step 7c).
bool sameSliceSettings (const WaveFieldRequest& a, const WaveFieldRequest& b)
{
    if (a.slices.has_value() != b.slices.has_value())
        return false;
    if (! a.slices)
        return true;
    const auto& x = *a.slices;
    const auto& y = *b.slices;
    return x.throughM == y.throughM && x.frameIntervalSeconds == y.frameIntervalSeconds && x.frameEndSeconds == y.frameEndSeconds
           && x.maxFrameBytes == y.maxFrameBytes && x.maxLevelBytes == y.maxLevelBytes;
}

// Every compared field but the maximum frequency, the duration and the
// slices' frequencies.
bool sameScene (const WaveFieldRequest& a, const WaveFieldRequest& b)
{
    return a.room == b.room && sameMaterials (a, b) && a.speedOfSoundMetresPerSecond == b.speedOfSoundMetresPerSecond
           && a.sourcePositionM == b.sourcePositionM && a.receiverPositionsM == b.receiverPositionsM
           && a.pointsPerWavelength == b.pointsPerWavelength && a.freeFieldReference == b.freeFieldReference
           && a.freeFieldTailMultiple == b.freeFieldTailMultiple && sameSliceSettings (a, b);
}

bool sameRequest (const WaveFieldRequest& a, const WaveFieldRequest& b)
{
    return sameScene (a, b) && a.maximumFrequencyHz == b.maximumFrequencyHz && a.durationSeconds == b.durationSeconds
           && (! a.slices || a.slices->frequencies == b.slices->frequencies);
}
} // namespace

SimulationCache::SimulationCache (std::size_t maxEntryCount, std::size_t maxByteCount)
    : maxEntries (maxEntryCount), maxBytes (maxByteCount)
{
}

const WaveFieldResult* SimulationCache::find (const WaveFieldRequest& request)
{
    const auto found = std::find_if (entries.begin(), entries.end(), [&request] (const Entry& entry) { return sameRequest (entry.request, request); });
    if (found == entries.end())
        return nullptr;
    // The most recently used goes last. splice moves the node only: the
    // result stays at its address, and pointers find gave before still
    // point to their own results.
    entries.splice (entries.end(), entries, found);
    return &entries.back().result;
}

std::vector<double> SimulationCache::maximumFrequenciesHz (const WaveFieldRequest& request) const
{
    std::vector<double> frequencies;
    for (const auto& entry : entries)
        if (sameScene (entry.request, request))
            frequencies.push_back (entry.request.maximumFrequencyHz);
    std::sort (frequencies.begin(), frequencies.end());
    return frequencies;
}

bool SimulationCache::store (const WaveFieldRequest& request, WaveFieldResult result)
{
    const auto size = resultBytes (result);
    if (! result.completed || result.solverVersion != waveFieldSolverVersion || size > maxBytes || maxEntries == 0)
        return false;

    const auto equal = std::find_if (entries.begin(), entries.end(), [&request] (const Entry& entry) { return sameRequest (entry.request, request); });
    if (equal != entries.end())
    {
        totalBytes -= equal->bytes;
        entries.erase (equal);
    }
    while (! entries.empty() && (entries.size() + 1 > maxEntries || totalBytes + size > maxBytes))
    {
        totalBytes -= entries.front().bytes;
        entries.pop_front();
    }
    entries.push_back ({ request, std::move (result), size });
    totalBytes += size;
    return true;
}

void SimulationCache::clear() noexcept
{
    entries.clear();
    totalBytes = 0;
}

std::size_t SimulationCache::resultBytes (const WaveFieldResult& result) noexcept
{
    std::size_t samples = result.excitation.size();
    for (const auto& signal : result.receiverSignals)
        samples += signal.size();
    for (const auto& signal : result.freeFieldSignals)
        samples += signal.size();
    return samples * sizeof (double) + (result.slices != nullptr ? result.slices->bytes() : 0);
}

} // namespace spatial
