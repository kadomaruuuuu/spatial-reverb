#pragma once

// The acoustic analysis that the editor shows (docs/gui-design.md 5): made
// on the management thread after the IR's slot has been offered, so it never
// delays the sound (docs/threading-model.md 2), and handed to the editor as
// a shared, read-only object. No JUCE types.

#include "SimulationSettings.h"

#include <spatial/AcousticAnalyzer.h>
#include <spatial/FrequencyBands.h>
#include <spatial/ImpulseResponseGenerator.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace spatial::plugin
{

// The smallest and the largest sample of each column of a waveform, for
// drawing it at any width without the whole IR.
struct WaveformEnvelope
{
    std::vector<float> minimum;
    std::vector<float> maximum;

    [[nodiscard]] std::size_t columnCount() const noexcept { return minimum.size(); }
};

// The envelope of samples on an axis of totalSamples samples (samples past
// the end of `samples` count as 0). Column c covers the samples
// floor(c N / C) up to floor((c + 1) N / C) - 1, with N = totalSamples and
// C = min(columns, N): every column covers at least one sample. Empty when N
// or columns is 0.
[[nodiscard]] WaveformEnvelope makeWaveformEnvelope (std::span<const float> samples, std::size_t totalSamples, std::size_t columns);

// The columns of the waveform display: more than the widest panel has
// pixels at the default size (docs/gui-design.md 1), few enough to be small.
inline constexpr std::size_t displayColumnCount = 2048;

struct DisplayAnalysis
{
    explicit DisplayAnalysis (SimulationSettings settingsIn) : settings (std::move (settingsIn)) {}

    // The request whose IR this is.
    std::uint64_t generation = 0;
    SimulationSettings settings;
    double sampleRateHz = 0.0;

    // The Wet IR as the convolution uses it (docs/dsp-design.md 2): one
    // channel for a mono output (the mono IR), two for a stereo output (left
    // and right), each split into the early part and the late part. Time 0
    // is the arrival of the direct sound, which is the Dry signal and not
    // part of the Wet IR.
    int numChannels = 0;
    std::size_t lengthSamples = 0;
    std::vector<WaveformEnvelope> early;
    std::vector<WaveformEnvelope> late;

    // The analysis of the mono IR, direct sound included (the same in both
    // playback modes): EDC, T30, T20, EDT, C80, D/R per band, the broadband
    // C80 and D/R, the first reflection, the 1/3-octave spectrum.
    AcousticAnalysis acoustic;

    // Diffuse-field estimates, shown as a reference only.
    SimulationBands sabineSeconds {};
    SimulationBands eyringSeconds {};

    // The ray count and reflection limit the IR was traced with.
    QualityPreset rayCounts;

    // Which IR this is when its low band is in it (the audition of LF-Step
    // 7b, SimulationManager::offeredAudition); empty otherwise. Set by the
    // manager: the analysis itself only sees the IR.
    std::optional<WaveAudition> audition;

    // The time the analysis took on the management thread.
    double analysisSeconds = 0.0;

    [[nodiscard]] double lengthSeconds() const noexcept
    {
        return sampleRateHz > 0.0 ? static_cast<double> (lengthSamples) / sampleRateHz : 0.0;
    }
};

// Makes the display analysis of an accepted IR. numChannels is the number of
// Wet output channels (1 or 2).
[[nodiscard]] DisplayAnalysis makeDisplayAnalysis (const ImpulseResponse& response, const SimulationSettings& settings, int numChannels,
                                                   std::uint64_t generation, std::size_t columns = displayColumnCount);

// makeDisplayAnalysis that stops part way, and returns nothing, once
// shouldStop returns true (asked between the waveform envelopes and between
// the parts of the core analysis; docs/threading-model.md 2, Step 10).
[[nodiscard]] std::optional<DisplayAnalysis> makeDisplayAnalysis (const ImpulseResponse& response, const SimulationSettings& settings,
                                                                  int numChannels, std::uint64_t generation,
                                                                  const AnalysisStopCheck& shouldStop, std::size_t columns = displayColumnCount);

} // namespace spatial::plugin
