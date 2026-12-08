#pragma once

// The texts of the low band's tab (LF-Step 7; docs/gui-design.md 12): the
// state and why the IR is the geometric one, and the values of the
// computation. Pure functions of a snapshot, so that the mapping can be
// tested without threads or components (like StatusDescription).

#include "SimulationManager.h"
#include "WaveDisplay.h"

#include <juce_core/juce_core.h>

#include <optional>
#include <vector>

namespace spatial::plugin
{

class SpatialReverbProcessor;

// ---- Numbers ----

// "200 Hz" (whole hertz from 100 Hz), "42.9 Hz" below; the number alone.
[[nodiscard]] juce::String hertzText (double frequencyHz);
[[nodiscard]] juce::String hertzValueText (double frequencyHz);
// "34.3 Hz": one decimal (the mode list).
[[nodiscard]] juce::String modeHertzText (double frequencyHz);
// "16,384" up to 10^5, "4.1 × 10¹⁰" from there.
[[nodiscard]] juce::String countText (double value);
// "512 MiB", "2.1 MiB", "340 KiB".
[[nodiscard]] juce::String bytesText (std::uint64_t bytes);
// "3.2 秒", "約 2 分 5 秒" style for durations (whole seconds from 10 s).
[[nodiscard]] juce::String durationText (double seconds);

// ---- The state ----

// The remaining time of a simulation from its progress: elapsed (1 - p) / p,
// as "約 12 秒"; "—" during its first second or without progress.
inline constexpr double remainingTimeAfterSeconds = 1.0;
[[nodiscard]] juce::String remainingTimeText (double elapsedSeconds, double progress);

// The time a simulation of the estimate would take at the speed of the last
// one that ran to the end in the process (cell updates per second); empty
// without that speed.
[[nodiscard]] std::optional<double> estimatedSimulationSeconds (const WaveFieldEstimate& estimate, std::optional<double> cellUpdatesPerSecond);

// "245 → 225 Hz（3 段）" when Auto lowered f_c for the budget; empty
// otherwise.
[[nodiscard]] juce::String loweringText (const WaveAcousticsReport& report);

// Why the IR is the geometric one (empty for combined and off).
[[nodiscard]] juce::String waveOutcomeText (WaveAcousticsOutcome outcome);

// Why a display has no low-frequency IR, for its empty cells:
// "低域を入れられませんでした" when one was computed but left out
// (waveLeftOut), otherwise "低域を計算していません".
[[nodiscard]] juce::String missingWaveText (const WaveAcousticsReport& report);

// The name of an audition (LF-Step 7b): "合成", "幾何音響だけ", "低域だけ".
[[nodiscard]] juce::String auditionName (WaveAudition audition);

// The note beside the analysis panel's tabs while the IR that sounds is not
// the hybrid one: "聴き比べ: 低域だけ" (docs/gui-design.md 13.1). Empty for
// the hybrid IR and when the low band is not in the IR.
[[nodiscard]] juce::String auditionNote (std::optional<WaveAudition> sounding);

// The note of the acoustic analysis tab for the IR it analysed: "聴き比べ:
// 低域だけの IR の分析" when it is not the hybrid one, else empty.
[[nodiscard]] juce::String analysedAuditionNote (std::optional<WaveAudition> analysed);

// A decay time of the low-frequency decay table: "0.42 秒", or "—" when it
// could not be measured.
[[nodiscard]] juce::String decaySecondsText (std::optional<double> seconds);

// The estimate against the budget: which limit, the cell updates and the
// memory with their limits, and the estimated time (labelled with what it
// comes from), on separate lines.
[[nodiscard]] juce::String overBudgetText (const WaveFieldEstimate& estimate, const WaveFieldBudget& budget, std::optional<double> cellUpdatesPerSecond);

struct WaveStatusInputs
{
    // The settings the user chose (the processor's space).
    WaveAcousticsSettings settings;
    SimulationManager::Stage stage = SimulationManager::Stage::idle;
    SimulationManager::Status status = SimulationManager::Status::computing;
    double progress = 0.0;
    // Since the current low-frequency stage began.
    double stageElapsedSeconds = 0.0;
    // An edit waits for its request (the 250 ms after the last edit).
    bool editPending = false;
    // The report of the IR offered last; empty when it had the low band off
    // or none has been offered.
    std::optional<WaveAcousticsReport> offered;
    // True when the IR offered last was made from the settings shown (the
    // same IR inputs).
    bool offeredIsCurrent = false;
    std::optional<double> lastSpeed;
    // Which IR was offered last, when its low band is in it (the audition,
    // LF-Step 7b; SimulationManager::offeredAudition).
    std::optional<WaveAudition> offeredAudition;
    // False while the audio thread has not taken the IR offered last: the
    // IR before still sounds (SimulationManager::soundingGeneration).
    bool offeredSounds = true;
};

enum class WaveStatusTone
{
    off,
    computing,
    combined,
    geometric,
    error
};

struct WaveStatusView
{
    WaveStatusTone tone = WaveStatusTone::off;
    juce::String title;
    juce::String detail;
    // 0 to 1 while the simulation runs.
    std::optional<double> progress;
    bool showCancel = false;
    bool showRecalculate = false;
    // "予算を超えて計算する": over the limit of the cell updates, which the
    // user may lift (allowOverBudget).
    bool showComputeOverBudget = false;
};

[[nodiscard]] WaveStatusView describeWaveStatus (const WaveStatusInputs& inputs);

// The state of a processor (the message thread).
[[nodiscard]] WaveStatusInputs readWaveStatus (SpatialReverbProcessor& processor);

// ---- The values ----

struct WaveValueRow
{
    juce::String name;
    juce::String value;
    juce::String tooltip;
};

// The values of the computation the display was made for: the crossover
// (and Auto's estimate and lowering), the transition band, the valid band,
// f_max, the points per wavelength, the grid, the internal rate, the steps,
// the cell updates and the memory with their limits, the cache, the
// threads, the times, the length, and the walls' assumptions (the limit
// 0.951 and the extrapolation below 125 Hz).
[[nodiscard]] std::vector<WaveValueRow> waveValueRows (const WaveDisplay& display);

// "x × y × z = n セル".
[[nodiscard]] juce::String gridText (const WaveFieldGridSummary& grid);

} // namespace spatial::plugin
