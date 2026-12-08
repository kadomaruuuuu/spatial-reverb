#pragma once

// What the low band's tab shows (LF-Step 7; docs/gui-design.md 12): made on
// the management thread in the analysis stage, after the IR's slot has been
// offered, for the IRs whose settings have the low band on (never for a drag
// request, which has it off), and handed to the editor as a shared,
// read-only object like DisplayAnalysis. No JUCE types.

#include "SimulationSettings.h"

#include <spatial/AcousticAnalyzer.h>
#include <spatial/ImpulseResponseGenerator.h>
#include <spatial/ModalAnalyzer.h>
#include <spatial/WaveAcousticsEngine.h>
#include <spatial/WaveImpulseResponseGenerator.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace spatial::plugin
{

// The lower end of the spectra and of the mode list: the lower edge of the
// low-frequency IR (WaveImpulseResponseSettings::defaultLowerEdgeHz).
inline constexpr double waveDisplayLowHz = WaveImpulseResponseSettings::defaultLowerEdgeHz;
// The points of the spectra on their log axis (about one per pixel column of
// the widest panel).
inline constexpr std::size_t waveSpectrumPointCount = 480;
// The most rows of each column of the mode list (owner's decision,
// 2026-12-07).
inline constexpr std::size_t maxModeRows = 200;

// The level at log-spaced frequencies: point i is the mean power of the bins
// of `spectrum` between the geometric means of f_i and its neighbours
// (f_0 and f_last are the ends), in dB; when no bin falls there, the level
// of the nearest bin. Empty when the spectrum is empty.
[[nodiscard]] std::vector<double> levelsAtFrequencies (const LevelSpectrum& spectrum, const std::vector<double>& frequenciesHz);

// N frequencies from lowHz to highHz, equally spaced on a log axis (both
// ends included). Empty unless 0 < lowHz < highHz and N >= 2.
[[nodiscard]] std::vector<double> logFrequencies (double lowHz, double highHz, std::size_t count);

// What the low-frequency display is made from: the report of the IR, the
// geometric IR, the low-frequency IR (null when none was made) and the
// hybrid IR (null unless the report says combined). The low-frequency IR is
// used only when the report says combined: one the combination refused, or
// whose hybrid IR held NaN or Inf, is not shown (docs/gui-design.md 12.4).
// The IR offered is one of the three (the audition, LF-Step 7b).
struct WaveDisplayInputs
{
    WaveAcousticsReport report;
    std::shared_ptr<const ImpulseResponse> geometric;
    std::shared_ptr<const WaveImpulseResponse> wave;
    std::shared_ptr<const ImpulseResponse> hybrid;
    // Which of them was offered, when the low band is in it
    // (SimulationManager::offeredAudition); empty otherwise.
    std::optional<WaveAudition> audition;
    // The times of the request (SimulationManager::Timings).
    double waitingSeconds = 0.0;
    double simulationSeconds = 0.0;
};

struct WaveDisplay
{
    explicit WaveDisplay (SimulationSettings settingsIn) : settings (std::move (settingsIn)) {}

    // The request whose IR this is.
    std::uint64_t generation = 0;
    SimulationSettings settings;
    WaveAcousticsReport report;
    // The host's rate and the Wet output's channels (1 or 2).
    double sampleRateHz = 0.0;
    int numChannels = 0;
    double waitingSeconds = 0.0;
    double simulationSeconds = 0.0;
    // Which IR was offered, when the low band is in it (the audition).
    std::optional<WaveAudition> audition;

    // The spectra of the mono Wet IRs (no direct sound), without a scale of
    // their own: 0 dB is the 1 m free field (levelSpectrum). On
    // waveSpectrumPointCount frequencies from waveDisplayLowHz to highHz
    // (f_max of the simulation, or 2 f_c when none was made).
    double highHz = 0.0;
    std::vector<double> frequenciesHz;
    std::vector<double> geometricDb;
    // Empty unless the IR offered has the low band (hasWave).
    std::vector<double> waveDb;
    // Empty unless the low band is in the IR (the report says combined).
    std::vector<double> hybridDb;

    // The decay of the low bands (LF-Step 7b, docs/gui-design.md 13) of the
    // same mono Wet IRs: analyzeLowDecay for the low-frequency decay bands 0
    // .. decayBandCount - 1 (those whose lower edge is below f_c,
    // lowDecayBandCountBelow); the later bands of each analysis are empty.
    // The low-frequency and the hybrid ones only when their spectra are
    // there.
    std::size_t decayBandCount = 0;
    DecayAnalysis geometricDecay;
    std::optional<DecayAnalysis> waveDecay;
    std::optional<DecayAnalysis> hybridDecay;

    // The mode list up to f_c: the modes of the rigid box (theory; the
    // lowest maxModeRows) and the peaks of the low-frequency IR's mono
    // spectrum (prominence modalPeakProminenceDb; the lowest maxModeRows of
    // peakCount). The two do not correspond one to one.
    double modeListHighHz = 0.0;
    RoomModeList theory;
    bool hasPeaks = false;
    std::vector<SpectralPeak> peaks;
    std::size_t peakCount = 0;

    // The low-frequency IR's facts (when it is in the IR offered).
    bool hasWave = false;
    WaveBand band;
    double internalSampleRateHz = 0.0;
    WaveFieldGridSummary referenceGrid;
    bool lengthTooShort = false;
    double tailDecayDb = 0.0;
    // The octave bands (125 Hz to 1 kHz, the bands of the wall fit) whose
    // absorption the wall fit limits to absorptionLimit (0.951), per face in
    // the order of Face.
    std::array<std::vector<double>, faceCount> limitedBandsHz;

    // The low-frequency IR's Wet channels at the host's rate (the mono one
    // for a mono output, left and right for a stereo one), as the CLI's
    // --wave-ir writes them. Empty unless hasWave.
    std::vector<std::vector<float>> waveChannels;

    // The slices of the field (LF-Step 7c; docs/gui-design.md 14), shared
    // with the cache. Null unless hasWave.
    std::shared_ptr<const WaveFieldSlices> slices;

    // The time it took on the management thread.
    double analysisSeconds = 0.0;
};

// The low band was computed, but the IR offered is the geometric one: the
// combination refused it, or the hybrid IR held NaN or Inf
// (docs/gui-design.md 12.4).
[[nodiscard]] bool waveLeftOut (const WaveAcousticsReport& report) noexcept;

// Makes the display. numChannels is the number of Wet output channels;
// `offered` is the IR offered (its sample rate and time frame are those of
// the three). Stops, and returns nothing, once shouldStop returns true
// (asked between the parts).
[[nodiscard]] std::optional<WaveDisplay> makeWaveDisplay (const SimulationSettings& settings, std::uint64_t generation, const WaveDisplayInputs& inputs,
                                                          const ImpulseResponse& offered, int numChannels,
                                                          const AnalysisStopCheck& shouldStop = {});

} // namespace spatial::plugin
