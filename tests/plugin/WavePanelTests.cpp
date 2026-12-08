// Tests of the low band's tab (LF-Step 7, docs/gui-design.md 12): the texts
// of its state and values, its settings and their requests, Cancel,
// Recalculate and "予算を超えて計算する", the tabs of the analysis panel, and
// the export of the low-frequency IR. They need no window: the components
// are driven directly.

#include "AnalysisPanel.h"
#include "AudioThread.h"
#include "EditorTheme.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "TestTemporaryFolder.h"
#include "TestTimeLimits.h"
#include "WaveDescription.h"
#include "WaveDisplay.h"
#include "WavePanel.h"
#include "WaveSimulationGate.h"

#include <spatial/AcousticMaterial.h>
#include <spatial/WavWriter.h>

#include <juce_audio_formats/juce_audio_formats.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <span>
#include <thread>
#include <vector>

using spatial::CrossoverMode;
using spatial::WaveAcousticsOutcome;
using spatial::plugin::SimulationManager;
using spatial::plugin::SimulationSettings;
using spatial::plugin::SpatialReverbProcessor;
using spatial::plugin::ui;
using spatial::plugin::WaveAudition;
using spatial::plugin::WavePanel;
using spatial::plugin::WaveStatusInputs;
using spatial::plugin::WaveStatusTone;
using Stage = SimulationManager::Stage;
using Status = SimulationManager::Status;
using namespace std::chrono_literals;

namespace
{
bool runMessageLoopUntil (const std::function<bool()>& condition, std::chrono::milliseconds timeout = spatial::test::generousLimit)
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (! condition())
    {
        if (std::chrono::steady_clock::now() > deadline)
            return false;
        juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
    }
    return true;
}

bool same (double a, double b)
{
    return std::bit_cast<std::uint64_t> (a) == std::bit_cast<std::uint64_t> (b);
}

// The small room of the plug-in's low-frequency tests (3.1 x 2.4 x 2.2 m,
// plasterboard, Draft, 0.25 s), the low band at 80 Hz Manual.
SimulationSettings smallRoomWithLowBand (const SimulationSettings& base)
{
    auto settings = base;
    std::array<spatial::AcousticMaterial, spatial::faceCount> materials;
    materials.fill (*spatial::findPresetMaterial ("plasterboard"));
    settings.scene = spatial::applyPositionConstraints (
        spatial::SimulationScene { spatial::RoomModel ({ 3.1, 2.4, 2.2 }, materials), settings.scene.source, settings.scene.listener, settings.scene.medium });
    settings.scene.source.positionM = { 0.8, 0.7, 1.2 };
    settings.scene.listener.positionM = { 2.2, 1.5, 1.2 };
    settings.quality = spatial::SimulationQuality::draft;
    settings.irLengthSeconds = 0.25;
    settings.playback = spatial::PlaybackMode::speakers;
    settings.waveAcoustics.enabled = true;
    settings.waveAcoustics.crossoverMode = CrossoverMode::manual;
    settings.waveAcoustics.crossoverHz = 80.0;
    return settings;
}

SimulationManager::Options testOptions()
{
    SimulationManager::Options options;
    options.timeouts.stage = spatial::test::generousLimit;
    options.timeouts.convolverPreparation = spatial::test::generousLimit;
    options.waveGate = std::make_shared<spatial::plugin::WaveSimulationGate>();
    options.waveThreadCount = 2;
    return options;
}

// A processor at 48 kHz (stereo) with the small room and its low band.
struct ProcessorFixture
{
    explicit ProcessorFixture (SimulationManager::Options options = testOptions()) : processor (std::move (options))
    {
        processor.setSpaceSettingsNow (smallRoomWithLowBand (processor.spaceSettings()));
    }

    void prepare()
    {
        processor.setRateAndBufferSizeDetails (48000.0, 512);
        processor.prepareToPlay (48000.0, 512);
    }

    // The low band off until the audio settings, then on: its one
    // simulation is that of a request with the rate, never one that a
    // request before them left in the cache (with the low band on from the
    // start, either may make the IR: a review of LF-Step 7).
    void prepareThenTurnLowBandOn()
    {
        auto settings = processor.spaceSettings();
        settings.waveAcoustics.enabled = false;
        processor.setSpaceSettingsNow (settings);
        prepare();
        settings.waveAcoustics.enabled = true;
        processor.setSpaceSettingsNow (settings);
    }

    // Until the IR of the latest request is offered and its displays are
    // made. No block runs: the audio thread has not taken the IR, the IR
    // before sounds.
    bool offered()
    {
        auto& manager = processor.simulation();
        return runMessageLoopUntil ([&] {
            return manager.stage() == Stage::idle && manager.offeredGeneration() == manager.latestRequestedGeneration()
                && ! processor.hasPendingSpaceRequest();
        });
    }

    // One block of silence on the audio thread.
    void processBlock()
    {
        block.clear();
        spatial::test::runAsAudioThread ([&] { processor.processBlock (block, midi); });
    }

    // Blocks until the audio thread has taken the IR offered last (the next
    // block, or after the 100 ms fade of an IR that still rings out).
    // Returns the blocks run.
    int takeOffer()
    {
        auto& manager = processor.simulation();
        auto blocks = 0;
        while (manager.soundingGeneration() < manager.offeredGeneration() && blocks < 1000)
        {
            processBlock();
            ++blocks;
        }
        return blocks;
    }

    // Offered, and taken by the audio thread: the IR sounds.
    bool settled()
    {
        if (! offered())
            return false;
        takeOffer();
        return processor.simulation().soundingGeneration() == processor.simulation().offeredGeneration();
    }

    SpatialReverbProcessor processor;
    juce::AudioBuffer<float> block { 2, 512 };
    juce::MidiBuffer midi;
};

WaveStatusInputs offeredInputs (WaveAcousticsOutcome outcome)
{
    WaveStatusInputs inputs;
    inputs.settings.enabled = true;
    inputs.status = Status::ready;
    inputs.stage = Stage::idle;
    inputs.offeredIsCurrent = true;
    spatial::WaveAcousticsReport report;
    report.outcome = outcome;
    report.crossoverMode = CrossoverMode::manual;
    report.requestedCrossoverHz = 200.0;
    report.crossoverHz = 200.0;
    inputs.offered = report;
    return inputs;
}

spatial::WaveFieldEstimate estimateOf (std::uint64_t cellUpdates, std::size_t memoryBytes, spatial::WaveFieldBudgetCheck check)
{
    spatial::WaveFieldEstimate estimate;
    estimate.cellUpdates = cellUpdates;
    estimate.memoryBytes = memoryBytes;
    estimate.budgetCheck = check;
    return estimate;
}
} // namespace

// ---- The display's spectra (docs/acoustic-model.md 8.13) ----

TEST_CASE ("Wave display: log points, and the power average of the bins between them", "[plugin][wave][panel]")
{
    using namespace spatial::plugin;
    using Catch::Matchers::WithinAbs;
    using Catch::Matchers::WithinRel;

    const auto points = logFrequencies (20.0, 400.0, 480);
    REQUIRE (points.size() == 480);
    CHECK_THAT (points.front(), WithinAbs (20.0, 0.0));
    CHECK_THAT (points.back(), WithinAbs (400.0, 0.0));
    for (std::size_t index = 1; index < points.size(); ++index)
        CHECK_THAT (points[index] / points[index - 1], WithinRel (std::pow (20.0, 1.0 / 479.0), 1.0e-12));
    CHECK (logFrequencies (20.0, 20.0, 10).empty());
    CHECK (logFrequencies (0.0, 100.0, 10).empty());
    CHECK (logFrequencies (20.0, 100.0, 1).empty());

    // A flat spectrum stays flat.
    spatial::LevelSpectrum flat;
    flat.binHz = 1.0;
    flat.levelsDb.assign (500, -6.0);
    for (const auto level : levelsAtFrequencies (flat, points))
        CHECK_THAT (level, WithinAbs (-6.0, 1.0e-9));

    // Bin k has the power k + 1. The point 4 Hz takes the bins from
    // sqrt(2 * 4) = 2.83 Hz up to sqrt(4 * 8) = 5.66 Hz: 3, 4 and 5 (powers 4,
    // 5 and 6, mean 5). The first point starts at itself (bin 2), the last
    // ends at itself, included (bins 6, 7 and 8).
    spatial::LevelSpectrum steps;
    steps.binHz = 1.0;
    for (int bin = 0; bin < 11; ++bin)
        steps.levelsDb.push_back (10.0 * std::log10 (bin + 1.0));
    const auto levels = levelsAtFrequencies (steps, { 2.0, 4.0, 8.0 });
    REQUIRE (levels.size() == 3);
    CHECK_THAT (levels[0], WithinAbs (10.0 * std::log10 (3.0), 1.0e-12));
    CHECK_THAT (levels[1], WithinAbs (10.0 * std::log10 (5.0), 1.0e-12));
    CHECK_THAT (levels[2], WithinAbs (10.0 * std::log10 (8.0), 1.0e-12));

    // No bin between the neighbours: the bin nearest the point.
    const auto dense = levelsAtFrequencies (steps, { 2.0, 2.1, 2.2 });
    REQUIRE (dense.size() == 3);
    CHECK_THAT (dense[1], WithinAbs (steps.levelsDb[2], 0.0));
    CHECK (levelsAtFrequencies (spatial::LevelSpectrum {}, points).empty());
}

// ---- The texts ----

TEST_CASE ("Wave panel texts: numbers, sizes and durations", "[plugin][wave][panel]")
{
    using namespace spatial::plugin;
    CHECK (hertzText (200.0) == "200 Hz");
    CHECK (hertzText (245.4) == "245 Hz");
    CHECK (hertzText (42.875) == "42.9 Hz");
    CHECK (hertzValueText (225.0) == "225");
    CHECK (modeHertzText (34.3) == "34.3 Hz");
    CHECK (countText (16384.0) == "16,384");
    CHECK (countText (99999.0) == "99,999");
    CHECK (countText (4.1e10) == ui ("4.1 × 10¹⁰"));
    CHECK (countText (3.0e10) == ui ("3.0 × 10¹⁰"));
    CHECK (countText (9.96e10) == ui ("1.0 × 10¹¹"));
    CHECK (countText (123456.0) == ui ("1.2 × 10⁵"));
    CHECK (bytesText (std::size_t { 512 } * 1024 * 1024) == "512 MiB");
    CHECK (bytesText (2202010) == "2.1 MiB");
    CHECK (bytesText (340 * 1024) == "340 KiB");
    CHECK (bytesText (10) == "1 KiB");
    CHECK (durationText (3.24) == ui ("3.2 秒"));
    CHECK (durationText (42.3) == ui ("43 秒"));
    CHECK (durationText (125.0) == ui ("2 分 5 秒"));
    CHECK (durationText (-1.0) == ui ("—"));
}

TEST_CASE ("Wave panel texts: the remaining time comes from the progress after the first second", "[plugin][wave][panel]")
{
    using namespace spatial::plugin;
    CHECK (remainingTimeText (0.5, 0.3) == ui ("—"));
    CHECK (remainingTimeText (0.999, 0.5) == ui ("—"));
    CHECK (remainingTimeText (2.0, 0.0) == ui ("—"));
    // elapsed (1 - p) / p.
    CHECK (remainingTimeText (2.0, 0.5) == ui ("約 2.0 秒"));
    CHECK (remainingTimeText (10.0, 0.2) == ui ("約 40 秒"));
    CHECK (remainingTimeText (3.0, 1.0) == ui ("約 0.0 秒"));

    const auto estimate = estimateOf (60'000'000'000ULL, 0, spatial::WaveFieldBudgetCheck::overCellUpdates);
    CHECK_FALSE (estimatedSimulationSeconds (estimate, std::nullopt).has_value());
    CHECK_FALSE (estimatedSimulationSeconds (estimate, 0.0).has_value());
    const auto seconds = estimatedSimulationSeconds (estimate, 2.0e9);
    REQUIRE (seconds.has_value());
    CHECK (same (*seconds, 30.0));
}

TEST_CASE ("Wave panel texts: Auto's lowering and the reasons for the geometric IR", "[plugin][wave][panel]")
{
    using namespace spatial::plugin;
    spatial::WaveAcousticsReport report;
    report.crossoverMode = CrossoverMode::automatic;
    report.requestedCrossoverHz = 245.0;
    report.crossoverHz = 225.0;
    report.loweredSteps = 3;
    CHECK (loweringText (report) == ui ("245 → 225 Hz（3 段）"));
    report.loweredSteps = 0;
    CHECK (loweringText (report).isEmpty());
    report.loweredSteps = 3;
    report.crossoverMode = CrossoverMode::manual;
    CHECK (loweringText (report).isEmpty());

    CHECK (waveOutcomeText (WaveAcousticsOutcome::off).isEmpty());
    CHECK (waveOutcomeText (WaveAcousticsOutcome::combined).isEmpty());
    for (const auto outcome : { WaveAcousticsOutcome::overBudget, WaveAcousticsOutcome::noCrossoverFits, WaveAcousticsOutcome::notComputable,
                                WaveAcousticsOutcome::stopped, WaveAcousticsOutcome::cancelled, WaveAcousticsOutcome::threadsUnavailable,
                                WaveAcousticsOutcome::waveFailed, WaveAcousticsOutcome::hybridFailed, WaveAcousticsOutcome::notFinite })
        CHECK (waveOutcomeText (outcome).isNotEmpty());
    CHECK (waveOutcomeText (WaveAcousticsOutcome::cancelled).contains (ui ("再計算")));
}

TEST_CASE ("Wave panel texts: over the budget the limit, the values and the time estimate are named", "[plugin][wave][panel]")
{
    using namespace spatial::plugin;
    const spatial::WaveFieldBudget budget;
    const auto overUpdates = estimateOf (60'000'000'000ULL, 300 * 1024 * 1024, spatial::WaveFieldBudgetCheck::overCellUpdates);
    auto text = overBudgetText (overUpdates, budget, std::nullopt);
    CHECK (text.contains (ui ("更新の回数の上限を超えます")));
    CHECK (text.contains (ui ("6.0 × 10¹⁰ 回（上限 3.0 × 10¹⁰ 回）")));
    CHECK (text.contains (ui ("メモリ 300 MiB（上限 512 MiB）")));
    CHECK (text.contains (ui ("低域を 1 回計算すると出せます")));
    text = overBudgetText (overUpdates, budget, 2.0e9);
    CHECK (text.contains (ui ("推定時間 約 30 秒")));
    CHECK (text.contains (ui ("最後に終わった低域の計算の速さ 2.0 × 10⁹ 回/秒から")));

    const auto overMemory = estimateOf (1'000'000'000ULL, std::size_t { 600 } * 1024 * 1024, spatial::WaveFieldBudgetCheck::overMemory);
    auto lifted = budget;
    lifted.maxCellUpdates = spatial::WaveFieldBudget::unlimited().maxCellUpdates;
    text = overBudgetText (overMemory, lifted, std::nullopt);
    CHECK (text.contains (ui ("メモリの上限を超えます（この上限は外せません）")));
    CHECK (text.contains (ui ("上限なし（外しています）")));
}

TEST_CASE ("Wave panel texts: each state has its title, details and buttons", "[plugin][wave][panel]")
{
    using namespace spatial::plugin;

    SECTION ("off")
    {
        WaveStatusInputs inputs;
        const auto view = describeWaveStatus (inputs);
        CHECK (view.tone == WaveStatusTone::off);
        CHECK (view.title == ui ("低域の計算は Off です"));
        CHECK_FALSE (view.showCancel);
    }
    SECTION ("waiting for the turn, and simulating with progress: Cancel")
    {
        WaveStatusInputs inputs;
        inputs.settings.enabled = true;
        inputs.status = Status::computing;
        inputs.stage = Stage::waitingForWaveSimulation;
        inputs.stageElapsedSeconds = 2.5;
        auto view = describeWaveStatus (inputs);
        CHECK (view.tone == WaveStatusTone::computing);
        CHECK (view.title == ui ("低域の計算の順番を待っています"));
        CHECK (view.detail.contains (ui ("経過 2.5 秒")));
        CHECK (view.showCancel);
        CHECK_FALSE (view.progress.has_value());

        inputs.stage = Stage::waveSimulation;
        inputs.progress = 0.42;
        inputs.stageElapsedSeconds = 0.4;
        view = describeWaveStatus (inputs);
        CHECK (view.title == ui ("低域を計算中 42 %"));
        REQUIRE (view.progress.has_value());
        CHECK (same (*view.progress, 0.42));
        CHECK (view.detail.contains (ui ("残り —")));
        CHECK (view.detail.contains (ui ("前の IR が鳴っています")));
        CHECK (view.showCancel);
        inputs.stageElapsedSeconds = 4.2;
        CHECK (describeWaveStatus (inputs).detail.contains (ui ("残り 約 5.8 秒")));
    }
    SECTION ("another stage, an edit waiting, or an IR of other settings: computing, no button")
    {
        auto inputs = offeredInputs (WaveAcousticsOutcome::combined);
        inputs.status = Status::computing;
        inputs.stage = Stage::rayTracing;
        auto view = describeWaveStatus (inputs);
        CHECK (view.title == ui ("計算中"));
        CHECK_FALSE (view.showCancel);
        inputs = offeredInputs (WaveAcousticsOutcome::combined);
        inputs.editPending = true;
        CHECK (describeWaveStatus (inputs).title == ui ("計算中"));
        inputs = offeredInputs (WaveAcousticsOutcome::combined);
        inputs.offeredIsCurrent = false;
        CHECK (describeWaveStatus (inputs).title == ui ("計算中"));
    }
    SECTION ("combined, with Auto's lowering and the cache")
    {
        auto inputs = offeredInputs (WaveAcousticsOutcome::combined);
        auto view = describeWaveStatus (inputs);
        CHECK (view.tone == WaveStatusTone::combined);
        CHECK (view.title == ui ("低域を含む IR が鳴っています"));
        CHECK (view.detail == ui ("クロスオーバー 200 Hz（Manual）"));
        inputs.offered->crossoverMode = CrossoverMode::automatic;
        inputs.offered->requestedCrossoverHz = 245.0;
        inputs.offered->crossoverHz = 225.0;
        inputs.offered->loweredSteps = 3;
        inputs.offered->fromCache = true;
        view = describeWaveStatus (inputs);
        CHECK (view.detail.contains (ui ("クロスオーバー 225 Hz（Auto）")));
        CHECK (view.detail.contains (ui ("245 → 225 Hz（3 段）")));
        CHECK (view.detail.contains (ui ("キャッシュ")));
        CHECK_FALSE (view.showRecalculate);
    }
    SECTION ("Manual over the limit of the cell updates: the button, unless lifted")
    {
        auto inputs = offeredInputs (WaveAcousticsOutcome::overBudget);
        inputs.offered->estimate = estimateOf (60'000'000'000ULL, 1024, spatial::WaveFieldBudgetCheck::overCellUpdates);
        auto view = describeWaveStatus (inputs);
        CHECK (view.tone == WaveStatusTone::geometric);
        CHECK (view.title == ui ("幾何音響だけの IR が鳴っています"));
        CHECK (view.detail.contains (ui ("更新の回数の上限を超えます")));
        CHECK (view.showComputeOverBudget);
        CHECK_FALSE (view.showRecalculate);
        inputs.settings.allowOverBudget = true;
        CHECK_FALSE (describeWaveStatus (inputs).showComputeOverBudget);

        // Over the memory: no button (that limit stays).
        inputs = offeredInputs (WaveAcousticsOutcome::overBudget);
        inputs.offered->estimate = estimateOf (1000, std::size_t { 600 } * 1024 * 1024, spatial::WaveFieldBudgetCheck::overMemory);
        view = describeWaveStatus (inputs);
        CHECK (view.detail.contains (ui ("メモリの上限を超えます")));
        CHECK_FALSE (view.showComputeOverBudget);

        // Auto over it at 80 Hz: no button either.
        inputs = offeredInputs (WaveAcousticsOutcome::noCrossoverFits);
        inputs.offered->estimate = estimateOf (60'000'000'000ULL, 1024, spatial::WaveFieldBudgetCheck::overCellUpdates);
        view = describeWaveStatus (inputs);
        CHECK (view.detail.contains (ui ("80 Hz の見積もり")));
        CHECK_FALSE (view.showComputeOverBudget);
    }
    SECTION ("a cancel and the failures offer Recalculate")
    {
        for (const auto outcome : { WaveAcousticsOutcome::cancelled, WaveAcousticsOutcome::threadsUnavailable, WaveAcousticsOutcome::waveFailed,
                                    WaveAcousticsOutcome::hybridFailed, WaveAcousticsOutcome::notFinite })
        {
            const auto view = describeWaveStatus (offeredInputs (outcome));
            CHECK (view.tone == WaveStatusTone::geometric);
            CHECK (view.detail == waveOutcomeText (outcome));
            CHECK (view.showRecalculate);
            CHECK_FALSE (view.showCancel);
        }
        const auto view = describeWaveStatus (offeredInputs (WaveAcousticsOutcome::notComputable));
        CHECK_FALSE (view.showRecalculate);
        CHECK_FALSE (view.showComputeOverBudget);
    }
    SECTION ("an error")
    {
        auto inputs = offeredInputs (WaveAcousticsOutcome::combined);
        inputs.status = Status::error;
        CHECK (describeWaveStatus (inputs).tone == WaveStatusTone::error);
    }
}

// ---- The panel ----

TEST_CASE ("Wave panel: the settings edit the space, on and off and the mode at once, the frequency after 250 ms", "[plugin][wave][panel]")
{
    SpatialReverbProcessor processor (testOptions());
    auto& manager = processor.simulation();
    auto small = smallRoomWithLowBand (processor.spaceSettings());
    small.waveAcoustics.enabled = false;
    processor.setSpaceSettingsNow (small);
    WavePanel panel (processor);
    panel.setSize (400, 900);
    CHECK_FALSE (panel.enabledToggle().getToggleState());
    CHECK_FALSE (panel.crossoverRow().isEnabled());
    CHECK (panel.statusView().tone == WaveStatusTone::off);

    auto requests = manager.latestRequestedGeneration();
    panel.enabledToggle().setToggleState (true, juce::sendNotificationSync);
    CHECK (processor.spaceSettings().waveAcoustics.enabled);
    CHECK (manager.latestRequestedGeneration() == requests + 1);
    CHECK_FALSE (processor.hasPendingSpaceRequest());
    REQUIRE (manager.settings().has_value());
    CHECK (manager.settings()->waveAcoustics.enabled);
    CHECK (panel.crossoverRow().isEnabled());

    requests = manager.latestRequestedGeneration();
    panel.autoButton().setToggleState (true, juce::sendNotificationSync);
    CHECK (processor.spaceSettings().waveAcoustics.crossoverMode == CrossoverMode::automatic);
    CHECK (manager.latestRequestedGeneration() == requests + 1);
    CHECK_FALSE (panel.crossoverRow().isEnabled());
    CHECK_FALSE (panel.manualButton().getToggleState());

    panel.manualButton().setToggleState (true, juce::sendNotificationSync);
    CHECK (processor.spaceSettings().waveAcoustics.crossoverMode == CrossoverMode::manual);
    requests = manager.latestRequestedGeneration();
    panel.crossoverRow().slider.setValue (150.0, juce::sendNotificationSync);
    CHECK (same (processor.spaceSettings().waveAcoustics.crossoverHz, 150.0));
    CHECK (processor.hasPendingSpaceRequest());
    CHECK (manager.latestRequestedGeneration() == requests);
    REQUIRE (runMessageLoopUntil ([&] { return manager.latestRequestedGeneration() > requests; }, 10s));
    CHECK (same (manager.settings()->waveAcoustics.crossoverHz, 150.0));

    requests = manager.latestRequestedGeneration();
    panel.overBudgetToggle().setToggleState (true, juce::sendNotificationSync);
    CHECK (processor.spaceSettings().waveAcoustics.allowOverBudget);
    CHECK (manager.latestRequestedGeneration() == requests + 1);

    // A change made elsewhere (a state, the host) shows on the next update.
    auto settings = processor.spaceSettings();
    settings.waveAcoustics.enabled = false;
    settings.waveAcoustics.allowOverBudget = false;
    processor.setSpaceSettingsNow (settings);
    panel.update();
    CHECK_FALSE (panel.enabledToggle().getToggleState());
    CHECK_FALSE (panel.overBudgetToggle().getToggleState());
    CHECK_FALSE (panel.overBudgetToggle().isEnabled());
}

TEST_CASE ("Wave panel: a computed low band shows its spectra, modes and values, and exports its IR", "[plugin][wave][panel]")
{
    ProcessorFixture fixture;
    auto& processor = fixture.processor;
    auto& manager = processor.simulation();
    fixture.prepareThenTurnLowBandOn();
    REQUIRE (fixture.settled());
    REQUIRE (runMessageLoopUntil ([&] { return manager.waveDisplayCount() == 1 && manager.stage() == Stage::idle; }));
    REQUIRE (manager.waveSimulationCount() == 1);
    const auto display = manager.latestWaveDisplay();
    REQUIRE (display != nullptr);
    REQUIRE (display->report.outcome == WaveAcousticsOutcome::combined);
    REQUIRE_FALSE (display->report.fromCache);

    WavePanel panel (processor);
    spatial::plugin::EditorLookAndFeel lookAndFeel;
    panel.setLookAndFeel (&lookAndFeel);
    panel.setSize (400, 100);
    panel.update();
    CHECK (panel.shownDisplay() == display.get());
    CHECK_FALSE (panel.showsOlderDisplay());
    CHECK (panel.statusView().tone == WaveStatusTone::combined);
    CHECK (panel.statusView().title == ui ("低域を含む IR が鳴っています"));
    CHECK (panel.spectrumVisible());
    CHECK (panel.preferredHeight() > 600);
    panel.setSize (400, panel.preferredHeight());

    // The mode list: theory on the left, the peaks on the right.
    REQUIRE (! display->theory.modes.empty());
    CHECK (panel.modeRowCount() >= static_cast<int> (display->theory.modes.size()));
    CHECK (panel.theoryCell (0).startsWith (spatial::plugin::modeHertzText (display->theory.modes[0].continuousFrequencyHz)));
    CHECK (panel.theoryCell (0).contains ("(1, 0, 0)"));
    if (display->peaks.empty())
        CHECK (panel.peakCell (0) == ui ("—（ピークがありません）"));
    else
        CHECK (panel.peakCell (0).startsWith (spatial::plugin::modeHertzText (display->peaks[0].frequencyHz)));

    // The values.
    const auto& rows = panel.valueRows();
    const auto valueOf = [&] (const char* name) {
        for (const auto& row : rows)
            if (row.name == ui (name))
                return row.value;
        FAIL ("no row " << name);
        return juce::String();
    };
    CHECK (valueOf ("クロスオーバー") == ui ("80.0 Hz（Manual）"));
    // (2 - sqrt 2) 80 Hz and sqrt(2) 80 Hz.
    CHECK (valueOf ("遷移域") == ui ("46.9 Hz〜113 Hz"));
    CHECK (valueOf ("上限周波数 f_max") == ui ("160 Hz（2 × f_c）"));
    CHECK (valueOf ("1 波長あたりの点数") == ui ("8 点"));
    CHECK (valueOf ("格子") == spatial::plugin::gridText (display->report.grid));
    CHECK (valueOf ("キャッシュ") == ui ("新しく計算しました"));
    CHECK (valueOf ("スレッド") == "2");
    CHECK (valueOf ("計算する長さ") == ui ("0.25 秒（IR の長さ）"));
    CHECK (valueOf ("125 Hz より下の吸音率").contains (ui ("外挿")));
    CHECK (valueOf ("吸音率の頭打ち") == ui ("なし"));
    CHECK (valueOf ("更新の回数").contains (ui ("上限 3.0 × 10¹⁰ 回")));
    CHECK (valueOf ("メモリ").contains (ui ("上限 512 MiB")));

    // It paints without assertions.
    const auto image = panel.createComponentSnapshot (panel.getLocalBounds(), true, 1.0f);
    CHECK (image.isValid());

    // The export: the Wet channels of the low-frequency IR, as a 32-bit
    // float WAV at the host's rate.
    spatial::test::TemporaryFolder temporary ("wave-export");
    REQUIRE (temporary.folder.createDirectory());
    const auto target = temporary.folder.getChildFile ("low");
    panel.chooseExportFile = [&] (std::function<void (const juce::File&)> chosen) { chosen (target); };
    REQUIRE (panel.exportButton().isEnabled());
    panel.exportButton().onClick();
    const auto written = target.withFileExtension ("wav");
    REQUIRE (written.existsAsFile());
    CHECK (panel.exportMessage().contains ("low.wav"));
    std::vector<std::span<const float>> channels;
    for (const auto& channel : display->waveChannels)
        channels.emplace_back (channel);
    const auto expected = spatial::encodeWavFloat32 (channels, 48000.0);
    juce::MemoryBlock bytes;
    REQUIRE (written.loadFileAsData (bytes));
    REQUIRE (bytes.getSize() == expected.size());
    CHECK (std::memcmp (bytes.getData(), expected.data(), expected.size()) == 0);
    juce::WavAudioFormat format;
    std::unique_ptr<juce::AudioFormatReader> reader (format.createReaderFor (written.createInputStream().release(), true));
    REQUIRE (reader != nullptr);
    CHECK (reader->numChannels == 2);
    CHECK (reader->bitsPerSample == 32);
    CHECK (reader->usesFloatingPointData);
    CHECK (same (reader->sampleRate, 48000.0));
    CHECK (reader->lengthInSamples == static_cast<juce::int64> (display->waveChannels[0].size()));

    // A file that cannot be written says so.
    const auto blocked = temporary.folder.getChildFile ("missing-folder").getChildFile ("x.wav");
    panel.chooseExportFile = [&] (std::function<void (const juce::File&)> chosen) { chosen (blocked); };
    panel.exportButton().onClick();
    CHECK (panel.exportMessage().startsWith (ui ("書き出せませんでした")));
    CHECK_FALSE (WavePanel::writeWaveImpulseResponse (spatial::plugin::WaveDisplay (display->settings), written));

    // Another quality keeps the low band: the cache gives it, and the
    // display says so; the message of the last export goes with the old
    // display.
    auto other = processor.spaceSettings();
    other.quality = spatial::SimulationQuality::normal;
    processor.setSpaceSettingsNow (other);
    REQUIRE (fixture.settled());
    REQUIRE (runMessageLoopUntil ([&] { return manager.waveDisplayCount() == 2 && manager.stage() == Stage::idle; }));
    CHECK (manager.waveSimulationCount() == 1);
    panel.update();
    REQUIRE (panel.shownDisplay() != nullptr);
    CHECK (panel.shownDisplay()->report.fromCache);
    CHECK (valueOf ("キャッシュ") == ui ("キャッシュの結果を使いました"));
    CHECK (panel.exportMessage().isEmpty());

    // Turned off: the results go.
    auto settings = processor.spaceSettings();
    settings.waveAcoustics.enabled = false;
    processor.setSpaceSettingsNow (settings);
    panel.update();
    CHECK_FALSE (panel.spectrumVisible());
    CHECK (panel.statusView().tone == WaveStatusTone::off);
    panel.setLookAndFeel (nullptr);
}

TEST_CASE ("Wave panel: the export adds .wav to the name, and asks before it replaces a file the chooser did not ask about", "[plugin][wave][panel]")
{
    // The file for the file chosen: ".wav" added to the whole name.
    spatial::test::TemporaryFolder temporary ("wave-export-name");
    REQUIRE (temporary.folder.createDirectory());
    const auto in = [&] (const char* name) { return temporary.folder.getChildFile (name); };
    CHECK (WavePanel::exportFileFor (in ("low")) == in ("low.wav"));
    CHECK (WavePanel::exportFileFor (in ("take.txt")) == in ("take.txt.wav"));
    CHECK (WavePanel::exportFileFor (in ("St. Mary")) == in ("St. Mary.wav"));
    CHECK (WavePanel::exportFileFor (in ("room.wav")) == in ("room.wav"));
    CHECK (WavePanel::exportFileFor (in ("ROOM.WAV")) == in ("ROOM.WAV"));
    CHECK (WavePanel::exportFileFor (juce::File()) == juce::File());

    ProcessorFixture fixture;
    auto& processor = fixture.processor;
    auto& manager = processor.simulation();
    fixture.prepare();
    REQUIRE (fixture.settled());
    REQUIRE (runMessageLoopUntil ([&] { return manager.waveDisplayCount() >= 1 && manager.stage() == Stage::idle; }));
    WavePanel panel (processor);
    panel.setSize (400, 900);
    panel.update();
    REQUIRE (panel.shownDisplay() != nullptr);
    REQUIRE (panel.exportButton().isEnabled());

    auto asked = 0;
    auto agree = false;
    juce::File askedAbout;
    panel.confirmOverwrite = [&] (const juce::File& file, std::function<void (bool)> answer) {
        ++asked;
        askedAbout = file;
        answer (agree);
    };
    const auto exportAs = [&] (const juce::File& chosen) {
        panel.chooseExportFile = [chosen] (std::function<void (const juce::File&)> callback) { callback (chosen); };
        panel.exportButton().onClick();
    };
    const auto take = in ("take.wav");
    REQUIRE (take.replaceWithText ("keep"));

    // "take.txt" (the chooser asked about it) writes take.txt.wav, which
    // does not exist: no question, and take.wav stays.
    exportAs (in ("take.txt"));
    CHECK (asked == 0);
    CHECK (in ("take.txt.wav").existsAsFile());
    CHECK (panel.exportMessage() == ui ("書き出しました: take.txt.wav"));
    CHECK (take.loadFileAsString() == "keep");

    // "take" writes take.wav, which exists: asked; declined, nothing is
    // written.
    exportAs (in ("take"));
    CHECK (asked == 1);
    CHECK (askedAbout == take);
    CHECK (take.loadFileAsString() == "keep");

    // Agreed: written.
    agree = true;
    exportAs (in ("take"));
    CHECK (asked == 2);
    CHECK (take.getSize() == in ("take.txt.wav").getSize());
    CHECK (panel.exportMessage() == ui ("書き出しました: take.wav"));

    // A name ending in .wav is the file the chooser asked about: no second
    // question.
    agree = false;
    exportAs (take);
    CHECK (asked == 2);
    CHECK (take.getSize() == in ("take.txt.wav").getSize());
}

TEST_CASE ("Wave panel: a low band the combination leaves out shows as none, beside the geometric spectrum", "[plugin][wave][panel]")
{
    for (const auto outcome : { WaveAcousticsOutcome::hybridFailed, WaveAcousticsOutcome::notFinite })
    {
        // The low band is computed; the hook makes the combination refuse it
        // (two sample rates) or the hybrid IR hold NaN.
        auto options = testOptions();
        options.waveLowBandHook = [outcome] (spatial::WaveAcousticsLowBand& low) {
            auto& response = low.wave.response;
            if (outcome == WaveAcousticsOutcome::hybridFailed)
                response.sampleRateHz *= 2.0;
            else
                for (auto& signal : response.internalSignals)
                    if (! signal.empty())
                        signal[signal.size() / 2] = std::numeric_limits<double>::quiet_NaN();
        };
        ProcessorFixture fixture (std::move (options));
        auto& processor = fixture.processor;
        auto& manager = processor.simulation();
        fixture.prepare();
        REQUIRE (fixture.settled());
        REQUIRE (runMessageLoopUntil ([&] { return manager.waveDisplayCount() >= 1 && manager.stage() == Stage::idle; }));
        REQUIRE (manager.offeredWaveReport().has_value());
        CHECK (manager.offeredWaveReport()->outcome == outcome);

        // The display has the geometric spectrum and the theory only
        // (docs/gui-design.md 12.4).
        const auto display = manager.latestWaveDisplay();
        REQUIRE (display != nullptr);
        CHECK (display->report.outcome == outcome);
        CHECK (spatial::plugin::waveLeftOut (display->report));
        CHECK (display->geometricDb.size() == spatial::plugin::waveSpectrumPointCount);
        CHECK (display->waveDb.empty());
        CHECK (display->hybridDb.empty());
        CHECK_FALSE (display->hasWave);
        CHECK_FALSE (display->hasPeaks);
        CHECK (display->peaks.empty());
        CHECK (display->waveChannels.empty());
        CHECK (display->theory.totalCount > 0);
        // The decay: the geometric IR's only; no audition (LF-Step 7b).
        CHECK (display->decayBandCount == 2);
        CHECK_FALSE (display->waveDecay.has_value());
        CHECK_FALSE (display->hybridDecay.has_value());
        CHECK_FALSE (display->audition.has_value());
        CHECK_FALSE (manager.offeredAudition().has_value());

        // The panel: the geometric IR's state, nothing of the low band to
        // show or export.
        WavePanel panel (processor);
        spatial::plugin::EditorLookAndFeel lookAndFeel;
        panel.setLookAndFeel (&lookAndFeel);
        panel.setSize (400, 900);
        panel.update();
        CHECK (panel.shownDisplay() == display.get());
        CHECK (panel.statusView().tone == WaveStatusTone::geometric);
        CHECK (panel.statusView().showRecalculate);
        CHECK (panel.spectrumVisible());
        CHECK (panel.peakCell (0) == ui ("—（低域を入れられませんでした）"));
        CHECK_FALSE (panel.exportButton().isEnabled());
        CHECK_FALSE (panel.auditionButton (WaveAudition::waveOnly).isEnabled());
        CHECK (panel.decayVisible());
        CHECK (panel.decayRowCount() == 1);
        CHECK (panel.decayCell (0, 0) == ui ("幾何音響"));
        auto band = false;
        for (const auto& row : panel.valueRows())
            if (row.name == ui ("有効帯域"))
            {
                band = true;
                CHECK (row.value == ui ("—（低域を入れられませんでした）"));
            }
        CHECK (band);
        const auto image = panel.createComponentSnapshot (panel.getLocalBounds(), true, 1.0f);
        CHECK (image.isValid());
        panel.setLookAndFeel (nullptr);
    }
}

TEST_CASE ("Wave panel: Cancel gives the geometric IR, Recalculate computes the low band again", "[plugin][wave][panel][cancel]")
{
    std::atomic<bool> holding { true };
    auto options = testOptions();
    options.waveProgressHook = [&] (double) {
        // The first run waits until it is released.
        while (holding.load())
            std::this_thread::sleep_for (1ms);
    };
    ProcessorFixture fixture (std::move (options));
    auto& processor = fixture.processor;
    auto& manager = processor.simulation();
    WavePanel panel (processor);
    panel.setSize (400, 900);
    fixture.prepare();
    REQUIRE (runMessageLoopUntil ([&] { return manager.stage() == Stage::waveSimulation; }));
    panel.update();
    CHECK (panel.statusView().showCancel);
    CHECK (panel.cancelButton().isVisible());
    CHECK (panel.statusView().title.startsWith (ui ("低域を計算中")));

    panel.cancelButton().onClick();
    holding.store (false);
    REQUIRE (fixture.settled());
    REQUIRE (manager.offeredWaveReport().has_value());
    CHECK (manager.offeredWaveReport()->outcome == WaveAcousticsOutcome::cancelled);
    panel.update();
    CHECK (panel.statusView().tone == WaveStatusTone::geometric);
    CHECK (panel.statusView().showRecalculate);
    CHECK (panel.recalculateButton().isVisible());
    CHECK_FALSE (panel.cancelButton().isVisible());

    const auto simulations = manager.waveSimulationCount();
    panel.recalculateButton().onClick();
    REQUIRE (fixture.settled());
    CHECK (manager.waveSimulationCount() == simulations + 1);
    CHECK (manager.offeredWaveReport()->outcome == WaveAcousticsOutcome::combined);
    panel.update();
    CHECK (panel.statusView().tone == WaveStatusTone::combined);
    CHECK_FALSE (panel.recalculateButton().isVisible());
}

TEST_CASE ("Wave panel: over the limit of the cell updates the button lifts it and computes", "[plugin][wave][panel][budget]")
{
    auto options = testOptions();
    options.waveBudget.maxCellUpdates = 1000;
    ProcessorFixture fixture (std::move (options));
    auto& processor = fixture.processor;
    auto& manager = processor.simulation();
    fixture.prepare();
    REQUIRE (fixture.settled());
    REQUIRE (manager.offeredWaveReport()->outcome == WaveAcousticsOutcome::overBudget);

    WavePanel panel (processor);
    panel.setSize (400, 900);
    panel.update();
    CHECK (panel.statusView().showComputeOverBudget);
    CHECK (panel.computeOverBudgetButton().isVisible());
    CHECK (panel.statusView().detail.contains (ui ("上限 1,000 回")));
    CHECK (panel.peakCell (0) == ui ("—（低域を計算していません）"));
    CHECK_FALSE (panel.exportButton().isEnabled());
    // No simulation has run in this process's gate: no time estimate.
    CHECK (panel.statusView().detail.contains (ui ("低域を 1 回計算すると出せます")));

    panel.computeOverBudgetButton().onClick();
    CHECK (processor.spaceSettings().waveAcoustics.allowOverBudget);
    CHECK (panel.overBudgetToggle().getToggleState());
    REQUIRE (fixture.settled());
    CHECK (manager.offeredWaveReport()->outcome == WaveAcousticsOutcome::combined);
    panel.update();
    CHECK_FALSE (panel.computeOverBudgetButton().isVisible());
    CHECK (panel.statusView().tone == WaveStatusTone::combined);

    // Back over the limit: the estimate now has the speed of that run.
    auto settings = processor.spaceSettings();
    settings.waveAcoustics.allowOverBudget = false;
    processor.setSpaceSettingsNow (settings);
    REQUIRE (fixture.settled());
    panel.update();
    CHECK (panel.statusView().detail.contains (ui ("推定時間 約 ")));
}

// ---- The audition and the decay of the low bands (LF-Step 7b, docs/gui-design.md 13) ----

TEST_CASE ("Wave panel texts: the audition's names and notes, and the decay times", "[plugin][wave][panel][audition]")
{
    using namespace spatial::plugin;
    CHECK (auditionName (WaveAudition::hybrid) == ui ("合成"));
    CHECK (auditionName (WaveAudition::geometricOnly) == ui ("幾何音響だけ"));
    CHECK (auditionName (WaveAudition::waveOnly) == ui ("低域だけ"));
    CHECK (auditionNote (std::nullopt).isEmpty());
    CHECK (auditionNote (WaveAudition::hybrid).isEmpty());
    CHECK (auditionNote (WaveAudition::waveOnly) == ui ("聴き比べ: 低域だけ"));
    CHECK (auditionNote (WaveAudition::geometricOnly) == ui ("聴き比べ: 幾何音響だけ"));
    CHECK (analysedAuditionNote (std::nullopt).isEmpty());
    CHECK (analysedAuditionNote (WaveAudition::hybrid).isEmpty());
    CHECK (analysedAuditionNote (WaveAudition::waveOnly) == ui ("聴き比べ: 低域だけの IR の分析"));
    CHECK (decaySecondsText (0.4237) == ui ("0.42 秒"));
    CHECK (decaySecondsText (std::nullopt) == ui ("—"));
    CHECK (decaySecondsText (std::numeric_limits<double>::infinity()) == ui ("—"));

    // The state of a combined IR names the IR that sounds.
    auto inputs = offeredInputs (WaveAcousticsOutcome::combined);
    CHECK (describeWaveStatus (inputs).title == ui ("低域を含む IR が鳴っています"));
    inputs.offeredAudition = WaveAudition::hybrid;
    auto view = describeWaveStatus (inputs);
    CHECK (view.title == ui ("低域を含む IR が鳴っています"));
    CHECK_FALSE (view.detail.contains (ui ("「合成」に戻す")));
    inputs.offeredAudition = WaveAudition::waveOnly;
    view = describeWaveStatus (inputs);
    CHECK (view.tone == WaveStatusTone::combined);
    CHECK (view.title == ui ("聴き比べ: 低域だけの IR が鳴っています"));
    CHECK (view.detail.contains (ui ("「合成」に戻すと、低域を含む IR が鳴ります")));
    inputs.offeredAudition = WaveAudition::geometricOnly;
    CHECK (describeWaveStatus (inputs).title == ui ("聴き比べ: 幾何音響だけの IR が鳴っています"));

    // Until the audio thread takes it, the IR offered does not sound,
    // whatever it is (a review of LF-Step 7b).
    for (const auto outcome : { WaveAcousticsOutcome::combined, WaveAcousticsOutcome::overBudget })
    {
        auto waiting = offeredInputs (outcome);
        waiting.offeredAudition = WaveAudition::waveOnly;
        waiting.offeredSounds = false;
        view = describeWaveStatus (waiting);
        CHECK (view.tone == WaveStatusTone::computing);
        CHECK (view.title == ui ("IR を切り替え中"));
        CHECK (view.detail == ui ("オーディオの処理が新しい IR を受け取るのを待っています。それまでは前の IR が鳴っています"));
        CHECK_FALSE (view.showRecalculate);
        CHECK_FALSE (view.showComputeOverBudget);
        CHECK_FALSE (view.showCancel);
    }
}

TEST_CASE ("Wave panel: the audition switches the IR at once, both tabs say so, and the decay shows the three IRs", "[plugin][wave][panel][audition]")
{
    ProcessorFixture fixture;
    auto& processor = fixture.processor;
    auto& manager = processor.simulation();
    // Before the low band: the audition cannot be chosen.
    auto off = processor.spaceSettings();
    off.waveAcoustics.enabled = false;
    processor.setSpaceSettingsNow (off);
    fixture.prepare();
    REQUIRE (fixture.settled());
    // Until the analysis of the IR offered is made.
    const auto analysed = [&] {
        return runMessageLoopUntil ([&] {
            const auto latest = manager.latestAnalysis();
            return manager.stage() == Stage::idle && latest != nullptr && latest->generation == manager.offeredGeneration();
        });
    };
    const auto waveformNote = ui ("Wet の IR（時刻 0 は直接音の到達。直接音は Dry 側）");
    REQUIRE (analysed());

    spatial::plugin::AnalysisPanel analysis (processor);
    spatial::plugin::EditorLookAndFeel lookAndFeel;
    analysis.setLookAndFeel (&lookAndFeel);
    analysis.setSize (520, 560);
    analysis.update();
    auto& panel = analysis.wavePanel();
    panel.update();
    for (const auto audition : { WaveAudition::hybrid, WaveAudition::geometricOnly, WaveAudition::waveOnly })
        CHECK_FALSE (panel.auditionButton (audition).isEnabled());
    CHECK (panel.auditionButton (WaveAudition::hybrid).getToggleState());
    CHECK (analysis.captionText() == waveformNote);

    // With the low band: offered, the three cannot be chosen yet, since the
    // IR without it still sounds (a review of LF-Step 7b); once the audio
    // thread has taken the IR, they can, and the hybrid IR sounds.
    auto on = processor.spaceSettings();
    on.waveAcoustics.enabled = true;
    processor.setSpaceSettingsNow (on);
    REQUIRE (fixture.offered());
    REQUIRE (runMessageLoopUntil ([&] { return manager.waveDisplayCount() == 1 && manager.stage() == Stage::idle; }));
    REQUIRE (analysed());
    panel.update();
    CHECK (manager.offeredAudition() == WaveAudition::hybrid);
    CHECK_FALSE (manager.soundingAudition().has_value());
    for (const auto audition : { WaveAudition::hybrid, WaveAudition::geometricOnly, WaveAudition::waveOnly })
        CHECK_FALSE (panel.auditionButton (audition).isEnabled());
    CHECK (fixture.takeOffer() >= 1);
    panel.update();
    analysis.update();
    for (const auto audition : { WaveAudition::hybrid, WaveAudition::geometricOnly, WaveAudition::waveOnly })
        CHECK (panel.auditionButton (audition).isEnabled());
    CHECK (manager.offeredAudition() == WaveAudition::hybrid);
    CHECK (analysis.captionText() == waveformNote);

    // The decay: 31.5 and 63 Hz below f_c = 80 Hz, the three IRs.
    panel.setSize (400, panel.preferredHeight());
    REQUIRE (panel.shownDisplay() != nullptr);
    const auto* display = panel.shownDisplay();
    CHECK (display->decayBandCount == 2);
    CHECK (panel.decayVisible());
    CHECK (panel.decayBandButton (0).isVisible());
    CHECK (panel.decayBandButton (1).isVisible());
    CHECK_FALSE (panel.decayBandButton (2).isVisible());
    CHECK (panel.decayBandButton (0).getButtonText() == "31.5 Hz");
    CHECK (panel.decayBandButton (1).getButtonText() == "63 Hz");
    CHECK (panel.decayBand() == 0);
    CHECK (panel.decayBandButton (0).getToggleState());
    CHECK (panel.decayPlotArea().getWidth() > 200.0f);
    REQUIRE (panel.decayRowCount() == 3);
    CHECK (panel.decayCell (0, 0) == ui ("幾何音響"));
    CHECK (panel.decayCell (1, 0) == ui ("低域 IR"));
    CHECK (panel.decayCell (2, 0) == ui ("合成"));
    CHECK (panel.decayCell (1, 2) == spatial::plugin::decaySecondsText (display->waveDecay->bands[0].t30Seconds));
    panel.decayBandButton (1).setToggleState (true, juce::sendNotificationSync);
    CHECK (panel.decayBand() == 1);
    CHECK (panel.decayCell (0, 1) == spatial::plugin::decaySecondsText (display->geometricDecay.bands[1].t20Seconds));
    CHECK (panel.decayCell (2, 3) == spatial::plugin::decaySecondsText (display->hybridDecay->bands[1].edtSeconds));
    CHECK (panel.decayCell (3, 0).isEmpty());
    CHECK (panel.createComponentSnapshot (panel.getLocalBounds(), true, 1.0f).isValid());

    // 低域だけ: a request at once, then the IR alone sounds; the state,
    // both tabs' note and the analysis say so.
    const auto simulations = manager.waveSimulationCount();
    const auto traced = manager.rayTracingCount();
    panel.auditionButton (WaveAudition::waveOnly).setToggleState (true, juce::sendNotificationSync);
    CHECK (processor.spaceSettings().audition == WaveAudition::waveOnly);
    CHECK_FALSE (processor.hasPendingSpaceRequest());
    REQUIRE (fixture.settled());
    REQUIRE (analysed());
    CHECK (manager.offeredAudition() == WaveAudition::waveOnly);
    CHECK (manager.waveSimulationCount() == simulations);
    CHECK (manager.rayTracingCount() == traced);
    panel.update();
    analysis.update();
    CHECK (panel.auditionButton (WaveAudition::waveOnly).getToggleState());
    CHECK (panel.statusView().title == ui ("聴き比べ: 低域だけの IR が鳴っています"));
    CHECK (analysis.tab() == spatial::plugin::AnalysisPanel::Tab::analysis);
    CHECK (analysis.captionText() == ui ("聴き比べ: 低域だけの IR の分析"));
    analysis.waveTabButton().setToggleState (true, juce::sendNotificationSync);
    CHECK (analysis.captionText() == ui ("聴き比べ: 低域だけ"));
    // The band chosen stays with the new display.
    panel.update();
    CHECK (panel.decayBand() == 1);
    CHECK (analysis.createComponentSnapshot (analysis.getLocalBounds(), true, 1.0f).isValid());

    // 幾何音響だけ: the note on both tabs.
    panel.auditionButton (WaveAudition::geometricOnly).setToggleState (true, juce::sendNotificationSync);
    CHECK (processor.spaceSettings().audition == WaveAudition::geometricOnly);
    REQUIRE (fixture.settled());
    REQUIRE (analysed());
    analysis.update();
    CHECK (analysis.captionText() == ui ("聴き比べ: 幾何音響だけ"));
    analysis.analysisTabButton().setToggleState (true, juce::sendNotificationSync);
    CHECK (analysis.captionText() == ui ("聴き比べ: 幾何音響だけの IR の分析"));

    // Back to 合成: no note.
    panel.auditionButton (WaveAudition::hybrid).setToggleState (true, juce::sendNotificationSync);
    REQUIRE (fixture.settled());
    REQUIRE (analysed());
    analysis.update();
    panel.update();
    CHECK (manager.offeredAudition() == WaveAudition::hybrid);
    CHECK (panel.statusView().title == ui ("低域を含む IR が鳴っています"));
    CHECK (analysis.captionText() == waveformNote);

    // Low band off with 低域だけ chosen: the geometric IR, no note, the
    // buttons disabled.
    panel.auditionButton (WaveAudition::waveOnly).setToggleState (true, juce::sendNotificationSync);
    REQUIRE (fixture.settled());
    panel.enabledToggle().setToggleState (false, juce::sendNotificationSync);
    REQUIRE (fixture.settled());
    REQUIRE (analysed());
    panel.update();
    analysis.update();
    CHECK (processor.spaceSettings().audition == WaveAudition::waveOnly);
    CHECK_FALSE (manager.offeredAudition().has_value());
    CHECK_FALSE (manager.latestAnalysis()->audition.has_value());
    CHECK_FALSE (panel.auditionButton (WaveAudition::waveOnly).isEnabled());
    CHECK (analysis.captionText() == waveformNote);
    analysis.setLookAndFeel (nullptr);
}

TEST_CASE ("Wave panel: until the audio thread takes the IR, the note, the status and the analysis stay with the IR that sounds", "[plugin][wave][panel][audition]")
{
    // A review of LF-Step 7b: the IR offered sounds once the audio thread
    // has taken it, at its next block, or while an earlier IR rings out,
    // after that IR has faded out over 100 ms.
    ProcessorFixture fixture;
    auto& processor = fixture.processor;
    auto& manager = processor.simulation();
    fixture.prepareThenTurnLowBandOn();
    REQUIRE (fixture.settled());
    const auto analysed = [&] {
        return runMessageLoopUntil ([&] {
            const auto latest = manager.latestAnalysis();
            return manager.stage() == Stage::idle && latest != nullptr && latest->generation == manager.offeredGeneration();
        });
    };
    REQUIRE (analysed());
    // Past the IR's length (0.25 s): nothing rings out.
    for (int block = 0; block < 50; ++block)
        fixture.processBlock();

    spatial::plugin::AnalysisPanel analysis (processor);
    spatial::plugin::EditorLookAndFeel lookAndFeel;
    analysis.setLookAndFeel (&lookAndFeel);
    analysis.setSize (520, 560);
    auto& panel = analysis.wavePanel();
    const auto refresh = [&] {
        analysis.update();
        panel.update();
    };
    const auto analysisTabNote = [&] {
        analysis.analysisTabButton().setToggleState (true, juce::sendNotificationSync);
        return analysis.captionText();
    };
    const auto waveTabNote = [&] {
        analysis.waveTabButton().setToggleState (true, juce::sendNotificationSync);
        return analysis.captionText();
    };
    refresh();
    REQUIRE (manager.soundingAudition() == WaveAudition::hybrid);
    CHECK (panel.statusView().title == ui ("低域を含む IR が鳴っています"));
    CHECK (analysisTabNote() == ui ("Wet の IR（時刻 0 は直接音の到達。直接音は Dry 側）"));

    // 低域だけ, offered and analysed: the hybrid IR sounds until the next
    // block, and nothing says otherwise.
    panel.auditionButton (WaveAudition::waveOnly).setToggleState (true, juce::sendNotificationSync);
    REQUIRE (fixture.offered());
    REQUIRE (analysed());
    refresh();
    CHECK (manager.offeredAudition() == WaveAudition::waveOnly);
    CHECK (manager.soundingAudition() == WaveAudition::hybrid);
    CHECK (panel.statusView().title == ui ("IR を切り替え中"));
    CHECK_FALSE (panel.statusView().showRecalculate);
    // The hybrid IR that sounds has the low band: the three can be chosen.
    for (const auto audition : { WaveAudition::hybrid, WaveAudition::geometricOnly, WaveAudition::waveOnly })
        CHECK (panel.auditionButton (audition).isEnabled());
    CHECK (analysis.showsAnalysisBeforeItSounds());
    CHECK (analysisTabNote() == ui ("切り替え待ちの IR の分析"));
    CHECK (waveTabNote().isEmpty());
    CHECK (fixture.takeOffer() == 1);
    refresh();
    CHECK (panel.statusView().title == ui ("聴き比べ: 低域だけの IR が鳴っています"));
    CHECK (waveTabNote() == ui ("聴き比べ: 低域だけ"));
    CHECK (analysisTabNote() == ui ("聴き比べ: 低域だけの IR の分析"));
    CHECK_FALSE (analysis.showsAnalysisBeforeItSounds());

    // 幾何音響だけ while the hybrid IR still rings out: the offer waits for
    // its fade, and 低域だけ sounds meanwhile.
    panel.auditionButton (WaveAudition::geometricOnly).setToggleState (true, juce::sendNotificationSync);
    REQUIRE (fixture.offered());
    REQUIRE (analysed());
    fixture.processBlock();
    CHECK (processor.wetProcessor().convolution().offerWaitsForRoom());
    refresh();
    CHECK (manager.soundingAudition() == WaveAudition::waveOnly);
    CHECK (panel.statusView().title == ui ("IR を切り替え中"));
    CHECK (analysisTabNote() == ui ("聴き比べ: 低域だけ・切り替え待ちの IR の分析"));
    CHECK (waveTabNote() == ui ("聴き比べ: 低域だけ"));
    CHECK (analysis.createComponentSnapshot (analysis.getLocalBounds(), true, 1.0f).isValid());
    CHECK (fixture.takeOffer() > 1);
    refresh();
    CHECK (manager.soundingAudition() == WaveAudition::geometricOnly);
    CHECK (panel.statusView().title == ui ("聴き比べ: 幾何音響だけの IR が鳴っています"));
    CHECK (waveTabNote() == ui ("聴き比べ: 幾何音響だけ"));
    CHECK (analysisTabNote() == ui ("聴き比べ: 幾何音響だけの IR の分析"));

    // No more blocks, as when the audio stops: the IR taken last has the
    // low band, so the three can still be chosen. Each choice waits, and the
    // note stays with the IR that sounds, however many choices there are.
    for (const auto audition : { WaveAudition::hybrid, WaveAudition::waveOnly, WaveAudition::hybrid, WaveAudition::waveOnly, WaveAudition::hybrid })
    {
        panel.auditionButton (audition).setToggleState (true, juce::sendNotificationSync);
        REQUIRE (fixture.offered());
        refresh();
        CHECK (manager.offeredAudition() == audition);
        CHECK (panel.statusView().title == ui ("IR を切り替え中"));
        CHECK (waveTabNote() == ui ("聴き比べ: 幾何音響だけ"));
        for (const auto choice : { WaveAudition::hybrid, WaveAudition::geometricOnly, WaveAudition::waveOnly })
            CHECK (panel.auditionButton (choice).isEnabled());
    }
    // Blocks again: the last choice sounds.
    CHECK (fixture.takeOffer() >= 1);
    refresh();
    CHECK (manager.soundingAudition() == WaveAudition::hybrid);
    CHECK (panel.statusView().title == ui ("低域を含む IR が鳴っています"));
    CHECK (waveTabNote().isEmpty());
    analysis.setLookAndFeel (nullptr);
}

TEST_CASE ("Wave panel: the analysis panel has the two tabs, and the low band's tab scrolls", "[plugin][wave][panel]")
{
    SpatialReverbProcessor processor (testOptions());
    auto small = smallRoomWithLowBand (processor.spaceSettings());
    small.waveAcoustics.enabled = false;
    processor.setSpaceSettingsNow (small);
    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditorAndMakeActive());
    REQUIRE (editor != nullptr);
    // The editor's minimum size.
    editor->setSize (spatial::plugin::SpatialReverbEditor::minimumWidth, spatial::plugin::SpatialReverbEditor::minimumHeight);
    spatial::plugin::AnalysisPanel* found = nullptr;
    for (auto* child : editor->getChildren())
        if (auto* analysis = dynamic_cast<spatial::plugin::AnalysisPanel*> (child))
            found = analysis;
    REQUIRE (found != nullptr);
    auto& panel = *found;
    CHECK (panel.tab() == spatial::plugin::AnalysisPanel::Tab::analysis);
    CHECK (panel.analysisTabButton().getToggleState());
    CHECK_FALSE (panel.waveViewport().isVisible());

    panel.waveTabButton().setToggleState (true, juce::sendNotificationSync);
    CHECK (panel.tab() == spatial::plugin::AnalysisPanel::Tab::wave);
    CHECK (panel.waveViewport().isVisible());
    INFO ("the tab's viewport: " << panel.waveViewport().getWidth() << " x " << panel.waveViewport().getHeight());
    CHECK (panel.waveViewport().getWidth() >= 380);
    CHECK (panel.waveViewport().getHeight() >= 330);
    // The panel fills the viewport's width and is as high as it needs.
    auto& wave = panel.wavePanel();
    CHECK (wave.getWidth() == panel.waveViewport().getWidth() - panel.waveViewport().getScrollBarThickness());
    CHECK (wave.getHeight() == wave.preferredHeight());
    wave.enabledToggle().setToggleState (true, juce::sendNotificationSync);
    panel.update();
    CHECK (wave.getHeight() == wave.preferredHeight());

    panel.analysisTabButton().setToggleState (true, juce::sendNotificationSync);
    CHECK (panel.tab() == spatial::plugin::AnalysisPanel::Tab::analysis);
    CHECK_FALSE (panel.waveViewport().isVisible());
    CHECK (panel.plotArea().getWidth() > 0.0f);

    processor.editorBeingDeleted (editor.get());
    editor.reset();
}
