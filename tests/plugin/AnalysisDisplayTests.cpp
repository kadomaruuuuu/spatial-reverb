// Tests of what the editor shows, without the editor (Step 7,
// docs/gui-design.md 5 and 6): the waveform envelope and the analysis made
// for the editor, the value to pixel mappings of the plots, the texts of the
// band table, and the state shown in the header.

#include "AnalysisGeometry.h"
#include "DisplayAnalysis.h"
#include "EditorTheme.h"
#include "StatusDescription.h"

#include <spatial/AcousticAnalyzer.h>
#include <spatial/ImpulseResponseGenerator.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

using Catch::Approx;
using spatial::plugin::ui;
using spatial::plugin::WaveformEnvelope;
using spatial::plugin::WaveformScale;

namespace
{
WaveformEnvelope envelopeOf (std::vector<float> minimum, std::vector<float> maximum)
{
    WaveformEnvelope envelope;
    envelope.minimum = std::move (minimum);
    envelope.maximum = std::move (maximum);
    return envelope;
}

// Room 03 at Draft with a 0.3 s IR (no HRTF).
spatial::plugin::SimulationSettings quickSettings()
{
    auto settings = spatial::plugin::defaultSimulationSettings();
    settings.quality = spatial::SimulationQuality::draft;
    settings.irLengthSeconds = 0.3;
    settings.playback = spatial::PlaybackMode::speakers;
    return settings;
}
} // namespace

// ---- The analysis for the editor ----

TEST_CASE ("Waveform envelope: each column holds the minimum and maximum of its samples", "[plugin][display]")
{
    const std::vector<float> samples { 1.0f, -2.0f, 3.0f, -4.0f, 5.0f, -6.0f };

    SECTION ("whole columns")
    {
        const auto envelope = spatial::plugin::makeWaveformEnvelope (samples, samples.size(), 3);
        REQUIRE (envelope.columnCount() == 3);
        CHECK (envelope.minimum == std::vector<float> { -2.0f, -4.0f, -6.0f });
        CHECK (envelope.maximum == std::vector<float> { 1.0f, 3.0f, 5.0f });
    }
    SECTION ("samples past the end count as 0")
    {
        const auto envelope = spatial::plugin::makeWaveformEnvelope (samples, 8, 4);
        REQUIRE (envelope.columnCount() == 4);
        CHECK (envelope.minimum[3] == Approx (0.0));
        CHECK (envelope.maximum[3] == Approx (0.0));
        CHECK (envelope.minimum[2] == Approx (-6.0));
    }
    SECTION ("columns of unequal length: floor(c N / C)")
    {
        const std::vector<float> ramp { 0.0f, 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f, 8.0f, 9.0f };
        const auto envelope = spatial::plugin::makeWaveformEnvelope (ramp, ramp.size(), 3);
        // Samples 0-2, 3-5 and 6-9.
        CHECK (envelope.minimum == std::vector<float> { 0.0f, 3.0f, 6.0f });
        CHECK (envelope.maximum == std::vector<float> { 2.0f, 5.0f, 9.0f });
    }
    SECTION ("more columns than samples: one column per sample")
    {
        const auto envelope = spatial::plugin::makeWaveformEnvelope (samples, samples.size(), 100);
        CHECK (envelope.columnCount() == samples.size());
        CHECK (envelope.maximum[4] == Approx (5.0));
    }
    SECTION ("nothing to show")
    {
        CHECK (spatial::plugin::makeWaveformEnvelope (samples, 0, 10).columnCount() == 0);
        CHECK (spatial::plugin::makeWaveformEnvelope (samples, samples.size(), 0).columnCount() == 0);
    }
}

TEST_CASE ("The analysis for the editor is the core analysis of the IR, with the waveform of the Wet channels", "[plugin][display]")
{
    const auto settings = quickSettings();
    spatial::ImpulseResponseSettings irSettings;
    irSettings.sampleRateHz = 48000.0;
    irSettings.playback = settings.playback;
    const auto response = spatial::simulateImpulseResponse (settings.scene, spatial::plugin::makeRayTracingSettings (settings), irSettings);
    REQUIRE (response.accepted);

    const auto expected = spatial::analyzeImpulseResponse (response, spatial::IrChannel::mono);
    const auto analysis = spatial::plugin::makeDisplayAnalysis (response, settings, 2, 7, 512);

    CHECK (analysis.generation == 7);
    CHECK (analysis.numChannels == 2);
    CHECK (analysis.sampleRateHz == Approx (48000.0));
    CHECK (analysis.rayCounts.rayCount == spatial::qualityPreset (spatial::SimulationQuality::draft).rayCount);

    // The same numbers as the core analysis (the editor computes nothing).
    CHECK (analysis.acoustic.c80Db == expected.c80Db);
    CHECK (analysis.acoustic.directToReverberantDb == expected.directToReverberantDb);
    CHECK (analysis.acoustic.firstReflectionSeconds == expected.firstReflectionSeconds);
    CHECK (analysis.acoustic.thirdOctaveLevelsDb == expected.thirdOctaveLevelsDb);
    for (std::size_t band = 0; band < spatial::simulationBandCount; ++band)
    {
        CHECK (analysis.acoustic.decay.bands[band].t30Seconds == expected.decay.bands[band].t30Seconds);
        CHECK (analysis.acoustic.decay.bands[band].edtSeconds == expected.decay.bands[band].edtSeconds);
        CHECK (analysis.acoustic.decay.edcDb[band] == expected.decay.edcDb[band]);
    }
    const auto sabine = spatial::sabineReverberationTimeSeconds (settings.scene.room, settings.scene.medium);
    const auto eyring = spatial::eyringReverberationTimeSeconds (settings.scene.room, settings.scene.medium);
    CHECK (analysis.sabineSeconds == sabine);
    CHECK (analysis.eyringSeconds == eyring);

    // The waveform: left and right, early and late, on one time axis.
    using spatial::IrChannel;
    using spatial::channelIndex;
    std::size_t length = 0;
    for (const auto channel : { IrChannel::left, IrChannel::right })
        length = std::max ({ length, response.early[channelIndex (channel)].size(), response.late[channelIndex (channel)].size() });
    CHECK (analysis.lengthSamples == length);
    CHECK (analysis.lengthSeconds() == Approx (static_cast<double> (length) / 48000.0));
    REQUIRE (analysis.early.size() == 2);
    REQUIRE (analysis.late.size() == 2);
    const auto left = spatial::plugin::makeWaveformEnvelope (response.early[channelIndex (IrChannel::left)], length, 512);
    CHECK (analysis.early[0].minimum == left.minimum);
    CHECK (analysis.early[0].maximum == left.maximum);
    const auto rightLate = spatial::plugin::makeWaveformEnvelope (response.late[channelIndex (IrChannel::right)], length, 512);
    CHECK (analysis.late[1].maximum == rightLate.maximum);

    // A mono output shows the mono IR.
    const auto mono = spatial::plugin::makeDisplayAnalysis (response, settings, 1, 7, 512);
    REQUIRE (mono.numChannels == 1);
    REQUIRE (mono.late.size() == 1);
    const auto monoLate = spatial::plugin::makeWaveformEnvelope (response.late[channelIndex (IrChannel::mono)], mono.lengthSamples, 512);
    CHECK (mono.late[0].maximum == monoLate.maximum);
}

// ---- Values and pixels ----

TEST_CASE ("Plot axes: values map to the expected pixels", "[plugin][display]")
{
    const juce::Rectangle<float> area (10.0f, 20.0f, 200.0f, 100.0f);

    CHECK (spatial::plugin::timeToX (0.0, 2.0, area) == Approx (10.0));
    CHECK (spatial::plugin::timeToX (0.5, 2.0, area) == Approx (60.0));
    CHECK (spatial::plugin::timeToX (2.0, 2.0, area) == Approx (210.0));

    CHECK (spatial::plugin::decibelsToY (0.0, 0.0, 80.0, area) == Approx (20.0));
    CHECK (spatial::plugin::decibelsToY (-30.0, 0.0, 80.0, area) == Approx (57.5));
    // Below the range: on the bottom edge; above: on the top edge.
    CHECK (spatial::plugin::decibelsToY (-200.0, 0.0, 80.0, area) == Approx (120.0));
    CHECK (spatial::plugin::decibelsToY (6.0, 0.0, 80.0, area) == Approx (20.0));
    CHECK (spatial::plugin::decibelsToY (-40.0, -10.0, 60.0, area) == Approx (70.0));

    const juce::Rectangle<float> wide (0.0f, 0.0f, 300.0f, 10.0f);
    CHECK (spatial::plugin::frequencyToX (20.0, 20.0, 20000.0, wide) == Approx (0.0));
    CHECK (spatial::plugin::frequencyToX (200.0, 20.0, 20000.0, wide) == Approx (100.0));
    CHECK (spatial::plugin::frequencyToX (2000.0, 20.0, 20000.0, wide) == Approx (200.0));

    const juce::Rectangle<float> tall (0.0f, 0.0f, 10.0f, 100.0f);
    CHECK (spatial::plugin::valueToY (1.5, 2.0, tall) == Approx (25.0));
    CHECK (spatial::plugin::valueToY (3.0, 2.0, tall) == Approx (0.0));

    CHECK (spatial::plugin::niceCeiling (0.73) == Approx (1.0));
    CHECK (spatial::plugin::niceCeiling (1.0) == Approx (1.0));
    CHECK (spatial::plugin::niceCeiling (2.3) == Approx (5.0));
    CHECK (spatial::plugin::niceCeiling (12.0) == Approx (20.0));
    CHECK (spatial::plugin::niceStep (2.0, 5) == Approx (0.5));
    CHECK (spatial::plugin::niceStep (10.0, 5) == Approx (2.0));
}

TEST_CASE ("Waveform display: the spans come from the envelope values", "[plugin][display]")
{
    const juce::Rectangle<float> area (0.0f, 0.0f, 4.0f, 100.0f);
    const auto envelope = envelopeOf ({ -0.5f, 0.0f, -1.0f, -0.01f }, { 1.0f, 0.0f, 0.25f, 0.01f });

    SECTION ("linear: the maximum above and the minimum below the centre line, the peak at the edges")
    {
        const auto spans = spatial::plugin::waveformSpans (envelope, area, 1.0f, WaveformScale::linear);
        // Column 1 is silent and has no span.
        REQUIRE (spans.size() == 3);
        CHECK (spans[0].x == Approx (0.5));
        CHECK (spans[0].yTop == Approx (0.0));
        CHECK (spans[0].yBottom == Approx (75.0));
        CHECK (spans[1].x == Approx (2.5));
        CHECK (spans[1].yTop == Approx (37.5));
        CHECK (spans[1].yBottom == Approx (100.0));
    }
    SECTION ("decibels: the level below the peak, 80 dB over the height")
    {
        const auto spans = spatial::plugin::waveformSpans (envelope, area, 1.0f, WaveformScale::decibels);
        REQUIRE (spans.size() == 3);
        CHECK (spans[0].yTop == Approx (0.0));
        CHECK (spans[0].yBottom == Approx (100.0));
        // 0.01 = -40 dB: half way down.
        CHECK (spans[2].x == Approx (3.5));
        CHECK (spans[2].yTop == Approx (50.0));
    }
    SECTION ("fewer pixels than columns: the columns of a pixel are combined")
    {
        const juce::Rectangle<float> narrow (0.0f, 0.0f, 2.0f, 100.0f);
        const auto spans = spatial::plugin::waveformSpans (envelope, narrow, 1.0f, WaveformScale::linear);
        REQUIRE (spans.size() == 2);
        // Columns 0 and 1: max 1, min -0.5.
        CHECK (spans[0].yTop == Approx (0.0));
        CHECK (spans[0].yBottom == Approx (75.0));
        // Columns 2 and 3: max 0.25, min -1.
        CHECK (spans[1].yTop == Approx (37.5));
        CHECK (spans[1].yBottom == Approx (100.0));
    }
    SECTION ("the peak of the envelopes")
    {
        CHECK (spatial::plugin::waveformPeak ({ envelope, envelopeOf ({ -2.0f }, { 0.5f }) }) == Approx (2.0));
        CHECK (spatial::plugin::waveformSpans (envelope, area, 0.0f, WaveformScale::linear).empty());
    }
}

TEST_CASE ("EDC and spectrum display: the points come from the analysis values", "[plugin][display]")
{
    // A straight decay of 60 dB per second, every 1 ms, for 1 s.
    std::vector<float> edc;
    for (auto i = 0; i <= 1000; ++i)
        edc.push_back (static_cast<float> (-0.06 * i));
    const juce::Rectangle<float> area (0.0f, 0.0f, 100.0f, 80.0f);

    const auto points = spatial::plugin::edcPoints (edc, 0.001, 1.0, area, 80.0);
    REQUIRE (points.size() == 101);
    // t = 0.5 s: x at the middle, -30 dB at 30/80 of the height.
    CHECK (points[50].x == Approx (50.0));
    CHECK (points[50].y == Approx (30.0));
    CHECK (points.back().x == Approx (100.0));
    CHECK (points.back().y == Approx (60.0));

    // An EDC shorter than the axis ends where it ends.
    const std::vector<float> half (edc.begin(), edc.begin() + 501);
    const auto shorter = spatial::plugin::edcPoints (half, 0.001, 1.0, area, 80.0);
    CHECK (shorter.back().x == Approx (50.0));
    CHECK (shorter.back().y == Approx (30.0));

    // The spectrum: bands outside 20 Hz to 20 kHz are left out.
    const auto spectrum = spatial::plugin::spectrumPoints ({ 10.0, 200.0, 2000.0, 30000.0 }, { -5.0, -10.0, -40.0, -3.0 }, 20.0, 20000.0, 0.0,
                                                           60.0, juce::Rectangle<float> (0.0f, 0.0f, 300.0f, 60.0f));
    REQUIRE (spectrum.size() == 2);
    CHECK (spectrum[0].x == Approx (100.0));
    CHECK (spectrum[0].y == Approx (10.0));
    CHECK (spectrum[1].x == Approx (200.0));
    CHECK (spectrum[1].y == Approx (40.0));
}

// ---- The band table ----

TEST_CASE ("Band table: RT60 shows T30, T20 marked, or a dash with the reason", "[plugin][display]")
{
    spatial::BandDecay decay;
    decay.decayRangeDb = 52.0;
    decay.t30Seconds = 0.734;
    decay.t20Seconds = 0.70;

    auto cell = spatial::plugin::rt60Cell (decay, 3);
    CHECK (cell.measured);
    CHECK (cell.text == "0.73");
    CHECK (cell.mark.isEmpty());
    CHECK (cell.tooltip.contains ("1k Hz"));
    CHECK (cell.tooltip.contains ("T30"));
    // The note of risk 18 is in every RT60 tooltip.
    CHECK (cell.tooltip.contains (ui ("短いほうの帯域")));

    decay.decayRangeDb = 40.0;
    decay.t30Seconds.reset();
    cell = spatial::plugin::rt60Cell (decay, 0);
    CHECK (cell.measured);
    CHECK (cell.text == "0.70");
    CHECK (cell.mark == "T20");
    CHECK (cell.tooltip.contains ("40.0 dB"));
    CHECK (cell.tooltip.contains ("45 dB"));

    decay.decayRangeDb = 20.0;
    decay.t20Seconds.reset();
    cell = spatial::plugin::rt60Cell (decay, 7);
    CHECK_FALSE (cell.measured);
    CHECK (cell.text == ui ("—"));
    CHECK (cell.tooltip.contains ("20.0 dB"));
    CHECK (cell.tooltip.contains ("35 dB"));
    CHECK (cell.tooltip.contains ("16k Hz"));

    decay.decayRangeDb = 0.0;
    CHECK (spatial::plugin::rt60Cell (decay, 7).tooltip.contains (ui ("減衰する部分が見つからず")));
    CHECK_FALSE (spatial::reverberationTimeSeconds (decay).has_value());
}

TEST_CASE ("Band table: EDT, C80, D/R and the reference values", "[plugin][display]")
{
    spatial::BandDecay decay;
    decay.decayRangeDb = 15.0;
    auto edt = spatial::plugin::edtCell (decay, 2);
    CHECK (edt.text == ui ("—"));
    CHECK (edt.tooltip.contains ("20 dB"));
    decay.edtSeconds = 0.512;
    CHECK (spatial::plugin::edtCell (decay, 2).text == "0.51");

    CHECK (spatial::plugin::c80Cell (decay, 2).text == ui ("—"));
    decay.c80Db = 12.34;
    CHECK (spatial::plugin::c80Cell (decay, 2).text == "12.3");

    CHECK (spatial::plugin::directToReverberantCell (std::nullopt, 1).text == ui ("—"));
    CHECK (spatial::plugin::directToReverberantCell (-6.94, 1).text == "-6.9");

    const auto sabine = spatial::plugin::referenceCell (0.823, true, 0);
    CHECK (sabine.text == "0.82");
    CHECK (sabine.tooltip.contains ("Sabine"));
    CHECK (sabine.tooltip.contains (ui ("参考")));
    CHECK (spatial::plugin::referenceCell (0.0, false, 0).text == ui ("—"));

    CHECK (spatial::plugin::firstReflectionCell (0.0031).text == "3.1 ms");
    CHECK (spatial::plugin::firstReflectionCell (std::nullopt).text == ui ("—"));
    CHECK (spatial::plugin::broadbandC80Cell (17.26).text == "17.3 dB");
    CHECK (spatial::plugin::broadbandDirectToReverberantCell (std::nullopt).text == ui ("—"));

    CHECK (spatial::plugin::bandLabel (0) == "125");
    CHECK (spatial::plugin::bandLabel (3) == "1k");
    CHECK (spatial::plugin::bandLabel (7) == "16k");
    CHECK (spatial::plugin::rt60Note().isNotEmpty());
}

// ---- The state in the header ----

TEST_CASE ("Header state: each state of the simulation has its text", "[plugin][display]")
{
    using spatial::plugin::describeStatus;
    using spatial::plugin::StatusInputs;
    using spatial::plugin::StatusKind;
    using Manager = spatial::plugin::SimulationManager;

    SECTION ("waiting for the audio settings")
    {
        StatusInputs inputs;
        inputs.status = Manager::Status::computing;
        inputs.stage = Manager::Stage::idle;
        CHECK (describeStatus (inputs).kind == StatusKind::waitingForAudio);
    }
    SECTION ("an edit that waits for its request")
    {
        StatusInputs inputs;
        inputs.status = Manager::Status::ready;
        inputs.hasAudioSettings = true;
        inputs.editPending = true;
        const auto view = describeStatus (inputs);
        CHECK (view.kind == StatusKind::computing);
        CHECK_FALSE (view.progress.has_value());
    }
    SECTION ("the ray tracing, with its progress")
    {
        StatusInputs inputs;
        inputs.status = Manager::Status::computing;
        inputs.stage = Manager::Stage::rayTracing;
        inputs.hasAudioSettings = true;
        inputs.rayTracingProgress = 0.42;
        const auto view = describeStatus (inputs);
        CHECK (view.kind == StatusKind::computing);
        REQUIRE (view.progress.has_value());
        CHECK (*view.progress == Approx (0.42));
        CHECK (view.detail.contains ("42 %"));
    }
    SECTION ("a later stage has no progress bar")
    {
        StatusInputs inputs;
        inputs.status = Manager::Status::computing;
        inputs.stage = Manager::Stage::convolverPreparation;
        inputs.hasAudioSettings = true;
        const auto view = describeStatus (inputs);
        CHECK (view.kind == StatusKind::computing);
        CHECK_FALSE (view.progress.has_value());
        CHECK (view.detail.isNotEmpty());
    }
    SECTION ("the hand-over to the audio thread")
    {
        StatusInputs inputs;
        inputs.status = Manager::Status::ready;
        inputs.hasAudioSettings = true;
        inputs.offerPending = true;
        CHECK (describeStatus (inputs).kind == StatusKind::updating);
        inputs.offerPending = false;
        inputs.switching = true;
        CHECK (describeStatus (inputs).kind == StatusKind::updating);
    }
    SECTION ("ready: quality, rays and time")
    {
        StatusInputs inputs;
        inputs.status = Manager::Status::ready;
        inputs.hasAudioSettings = true;
        auto settings = spatial::plugin::defaultSimulationSettings();
        inputs.offered = settings;
        inputs.timings.totalSeconds = 1.234;
        auto view = describeStatus (inputs);
        CHECK (view.kind == StatusKind::ready);
        CHECK (view.detail.contains ("Normal"));
        CHECK (view.detail.contains ("16,384"));
        CHECK (view.detail.contains ("1.23"));

        settings.customRayCount = 5000;
        inputs.offered = settings;
        view = describeStatus (inputs);
        CHECK (view.detail.contains ("Custom"));
        CHECK (view.detail.contains ("5,000"));
    }
    SECTION ("errors: the reason, and the muted Wet after a failed offline wait")
    {
        StatusInputs inputs;
        inputs.status = Manager::Status::error;
        inputs.errorReason = Manager::ErrorReason::impulseResponseNotFinite;
        auto view = describeStatus (inputs);
        CHECK (view.kind == StatusKind::error);
        CHECK (view.detail == spatial::plugin::errorText (Manager::ErrorReason::impulseResponseNotFinite));
        CHECK (view.detail.contains ("NaN"));

        inputs.errorReason = Manager::ErrorReason::stalled;
        inputs.lastWait = Manager::WaitResult::stalled;
        inputs.wetMutedAfterFailedWait = true;
        view = describeStatus (inputs);
        CHECK (view.detail.contains ("Wet"));
    }
    SECTION ("every error reason has a text")
    {
        using Reason = Manager::ErrorReason;
        for (const auto reason : { Reason::sceneRejected, Reason::rayTracingFailed, Reason::hrtfUnavailable, Reason::impulseResponseNotFinite,
                                   Reason::outOfMemory, Reason::unexpectedError, Reason::stageFailed, Reason::stalled, Reason::noRequest })
            CHECK (spatial::plugin::errorText (reason).isNotEmpty());
        CHECK (spatial::plugin::errorText (Reason::none).isEmpty());
    }
}

TEST_CASE ("Quality names and grouped numbers", "[plugin][display]")
{
    auto settings = spatial::plugin::defaultSimulationSettings();
    CHECK (spatial::plugin::qualityName (settings) == "Normal");
    settings.quality = spatial::SimulationQuality::ultra;
    CHECK (spatial::plugin::qualityName (settings) == "Ultra");
    // The preset's own count is not a custom quality.
    settings.customRayCount = spatial::qualityPreset (spatial::SimulationQuality::ultra).rayCount;
    CHECK_FALSE (spatial::plugin::hasCustomQuality (settings));
    CHECK (spatial::plugin::qualityName (settings) == "Ultra");
    settings.customMaxReflections = 100;
    CHECK (spatial::plugin::hasCustomQuality (settings));
    CHECK (spatial::plugin::qualityName (settings) == "Custom");
    CHECK (spatial::plugin::effectiveRayCounts (settings).maxReflections == 100);

    CHECK (spatial::plugin::groupedNumber (0) == "0");
    CHECK (spatial::plugin::groupedNumber (999) == "999");
    CHECK (spatial::plugin::groupedNumber (16384) == "16,384");
    CHECK (spatial::plugin::groupedNumber (1234567) == "1,234,567");
}
