// Tests of the low band's field (LF-Step 7c, docs/gui-design.md 14): the
// frequencies and frames a display shows, why the room view does not draw
// the field, its colours and images, its texts; then with a processor that
// computes a small room's low band: the display carries the slices, the
// room view draws them in the top, front and side views (and says why it
// does not in the others), the low band's tab chooses the kind, the
// frequency and the time, and the editor's tick plays the frames.

#include "AudioThread.h"
#include "EditorTheme.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "RoomViewport.h"
#include "TestTimeLimits.h"
#include "WaveDescription.h"
#include "WaveDisplay.h"
#include "WaveFieldView.h"
#include "WavePanel.h"
#include "WaveSimulationGate.h"

#include <spatial/AcousticMaterial.h>
#include <spatial/WaveField.h>

#include <catch2/catch_test_macros.hpp>

#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

using spatial::CrossoverMode;
using spatial::Vec3;
using spatial::WaveAcousticsOutcome;
using spatial::plugin::RoomView;
using spatial::plugin::RoomViewport;
using spatial::plugin::SimulationManager;
using spatial::plugin::SimulationSettings;
using spatial::plugin::SpatialReverbProcessor;
using spatial::plugin::ui;
using spatial::plugin::WaveDisplay;
using spatial::plugin::WaveFieldAbsence;
using spatial::plugin::WaveFieldKind;
using spatial::plugin::WaveFieldViewState;
using spatial::plugin::WavePanel;
using Layer = RoomViewport::Layer;
using Stage = SimulationManager::Stage;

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

// Exactly the same value (the warnings forbid == on floating point).
bool same (double a, double b)
{
    return std::bit_cast<std::uint64_t> (a) == std::bit_cast<std::uint64_t> (b);
}

// Within a few steps of each channel.
bool nearColour (juce::Colour a, juce::Colour b, int tolerance = 3)
{
    return std::abs (a.getRed() - b.getRed()) <= tolerance && std::abs (a.getGreen() - b.getGreen()) <= tolerance
        && std::abs (a.getBlue() - b.getBlue()) <= tolerance;
}

// ---- Slices made by hand ----

// A room of 3 x 2.5 x 1 m in cells of 0.5 m (6 x 5 x 2), the planes through
// cell (2, 3, 1), maps in blocks of 2 cells (3 x 3, 3 x 1, 3 x 1), frames of
// single cells, 4 frequencies and 2 frames.
std::shared_ptr<spatial::WaveFieldSlices> handMadeSlices()
{
    auto slices = std::make_shared<spatial::WaveFieldSlices>();
    slices->request.frequencies = { { 30.0, { { 1, 0, 0 } } }, { 40.0, {} }, { 50.0, { { 0, 1, 0 }, { 1, 1, 0 } } }, { 90.0, {} } };
    slices->cellCounts = { 6, 5, 2 };
    slices->spacingM = { 0.5, 0.5, 0.5 };
    slices->throughCell = { 2, 3, 1 };
    slices->sourceCell = { 0, 0, 0 };
    slices->frameBlock = 1;
    slices->levelBlock = 2;
    const std::array<spatial::WaveFieldSlicePlane, 3> planes { spatial::WaveFieldSlicePlane::xy, spatial::WaveFieldSlicePlane::xz,
                                                               spatial::WaveFieldSlicePlane::yz };
    const std::array<std::size_t, 3> normals { 2, 1, 0 };
    const std::array<std::array<std::size_t, 2>, 3> axes { { { 0, 1 }, { 0, 2 }, { 1, 2 } } };
    slices->frameTimesSeconds = { 0.0, 0.0123 };
    slices->framePeaksPa = { 2.0f, 1.0f };
    slices->frameDisplayPeakPa = 1.0;
    slices->levelPeaksDb = { 10.0f, 0.0f, -5.0f, 3.0f };
    for (std::size_t s = 0; s < 3; ++s)
    {
        auto& slice = slices->slices[s];
        slice.plane = planes[s];
        slice.normalAxis = normals[s];
        slice.axes = axes[s];
        slice.layer = slices->throughCell[normals[s]];
        slice.positionM = (static_cast<double> (slice.layer) + 0.5) * 0.5;
        for (std::size_t side = 0; side < 2; ++side)
        {
            slice.frameCounts[side] = slices->cellCounts[axes[s][side]];
            slice.levelCounts[side] = (slices->cellCounts[axes[s][side]] + 1) / 2;
        }
        slice.frames.assign (2 * slice.frameCounts[0] * slice.frameCounts[1], 0);
        slice.levelsDb.assign (4 * slice.levelCounts[0] * slice.levelCounts[1], -20.0f);
    }
    return slices;
}

SimulationSettings lowBandSettings()
{
    auto settings = spatial::plugin::defaultSimulationSettings();
    settings.waveAcoustics.enabled = true;
    return settings;
}

// A display of the settings with the slices, its f_c 60 Hz.
std::shared_ptr<WaveDisplay> handMadeDisplay (const SimulationSettings& settings)
{
    auto display = std::make_shared<WaveDisplay> (settings);
    display->report.outcome = WaveAcousticsOutcome::combined;
    display->hasWave = true;
    display->modeListHighHz = 60.0;
    display->slices = handMadeSlices();
    return display;
}

// ---- A processor that computes a low band ----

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

// A processor at 48 kHz with the small room, its low band computed and its
// displays made.
struct ProcessorFixture
{
    ProcessorFixture() : processor (testOptions())
    {
        // The low band off until the audio settings (WavePanelTests: its
        // one simulation is that of a request with the rate).
        auto settings = smallRoomWithLowBand (processor.spaceSettings());
        settings.waveAcoustics.enabled = false;
        processor.setSpaceSettingsNow (settings);
        processor.setRateAndBufferSizeDetails (48000.0, 512);
        processor.prepareToPlay (48000.0, 512);
        settings.waveAcoustics.enabled = true;
        processor.setSpaceSettingsNow (settings);
        auto& manager = processor.simulation();
        REQUIRE (runMessageLoopUntil ([&] {
            const auto latest = manager.latestWaveDisplay();
            return manager.stage() == Stage::idle && manager.offeredGeneration() == manager.latestRequestedGeneration()
                && ! processor.hasPendingSpaceRequest() && latest != nullptr && latest->generation == manager.offeredGeneration();
        }));
        display = manager.latestWaveDisplay();
        REQUIRE (display != nullptr);
        REQUIRE (display->hasWave);
        REQUIRE (display->slices != nullptr);
    }

    SpatialReverbProcessor processor;
    std::shared_ptr<const WaveDisplay> display;
};

} // namespace

TEST_CASE ("Wave field view: the frequencies shown are those up to the crossover, the nearest is chosen", "[plugin][wave][field]")
{
    const auto display = handMadeDisplay (lowBandSettings());
    CHECK (spatial::plugin::waveFieldFrequencyIndexes (*display) == std::vector<std::size_t> { 0, 1, 2 });
    using spatial::plugin::waveFieldFrequencyIndex;
    CHECK (waveFieldFrequencyIndex (*display, 0.0) == 0u);
    CHECK (waveFieldFrequencyIndex (*display, 20.0) == 0u);
    CHECK (waveFieldFrequencyIndex (*display, 41.0) == 1u);
    CHECK (waveFieldFrequencyIndex (*display, 44.0) == 1u);
    CHECK (waveFieldFrequencyIndex (*display, 46.0) == 2u);
    // 90 Hz is above f_c: not shown.
    CHECK (waveFieldFrequencyIndex (*display, 90.0) == 2u);
    CHECK (waveFieldFrequencyIndex (*display, std::nan ("")) == 0u);

    WaveFieldViewState state;
    CHECK (spatial::plugin::waveFieldFrameIndex (*display, state) == 0u);
    state.frame = 1;
    CHECK (spatial::plugin::waveFieldFrameIndex (*display, state) == 1u);
    state.frame = 99;
    CHECK (spatial::plugin::waveFieldFrameIndex (*display, state) == 1u);

    // f_c at a frequency of the list keeps it (a relative 1e-9 allowance).
    display->modeListHighHz = 90.0;
    CHECK (spatial::plugin::waveFieldFrequencyIndexes (*display).size() == 4);

    display->slices.reset();
    CHECK (spatial::plugin::waveFieldFrequencyIndexes (*display).empty());
    CHECK_FALSE (waveFieldFrequencyIndex (*display, 40.0).has_value());
    CHECK_FALSE (spatial::plugin::waveFieldFrameIndex (*display, state).has_value());
}

TEST_CASE ("Wave field view: why the room view does not draw the field", "[plugin][wave][field]")
{
    using spatial::plugin::waveFieldAbsence;
    const auto requested = lowBandSettings();
    const auto display = handMadeDisplay (requested);
    CHECK (waveFieldAbsence (display.get(), requested, false, RoomView::top) == WaveFieldAbsence::none);
    CHECK (waveFieldAbsence (display.get(), requested, false, RoomView::front) == WaveFieldAbsence::none);
    CHECK (waveFieldAbsence (display.get(), requested, false, RoomView::side) == WaveFieldAbsence::none);
    // In the order checked.
    CHECK (waveFieldAbsence (nullptr, requested, true, RoomView::perspective) == WaveFieldAbsence::perspective);
    CHECK (waveFieldAbsence (display.get(), requested, true, RoomView::top) == WaveFieldAbsence::dragging);
    auto off = requested;
    off.waveAcoustics.enabled = false;
    CHECK (waveFieldAbsence (display.get(), off, false, RoomView::top) == WaveFieldAbsence::lowBandOff);
    CHECK (waveFieldAbsence (nullptr, requested, false, RoomView::top) == WaveFieldAbsence::waiting);
    auto moved = requested;
    moved.scene.listener.positionM.x += 0.1;
    CHECK (waveFieldAbsence (display.get(), moved, false, RoomView::top) == WaveFieldAbsence::otherSettings);
    auto otherLowBand = requested;
    otherLowBand.waveAcoustics.crossoverHz = 120.0;
    CHECK (waveFieldAbsence (display.get(), otherLowBand, false, RoomView::top) == WaveFieldAbsence::otherSettings);
    // Another audition or quality of the ray tracing keeps the field.
    auto audition = requested;
    audition.audition = spatial::plugin::WaveAudition::waveOnly;
    audition.quality = spatial::SimulationQuality::high;
    CHECK (waveFieldAbsence (display.get(), audition, false, RoomView::top) == WaveFieldAbsence::none);

    // A display without slices: why.
    auto without = handMadeDisplay (requested);
    without->slices.reset();
    without->hasWave = false;
    without->report.outcome = WaveAcousticsOutcome::overBudget;
    CHECK (waveFieldAbsence (without.get(), requested, false, RoomView::side) == WaveFieldAbsence::noField);
    CHECK (spatial::plugin::waveFieldAbsenceText (WaveFieldAbsence::noField, without.get())
           == ui ("音場はありません（") + spatial::plugin::missingWaveText (without->report) + ui ("）"));
    CHECK (spatial::plugin::waveFieldAbsenceText (WaveFieldAbsence::none, display.get()).isEmpty());
    for (const auto absence : { WaveFieldAbsence::perspective, WaveFieldAbsence::dragging, WaveFieldAbsence::lowBandOff, WaveFieldAbsence::otherSettings,
                                WaveFieldAbsence::waiting, WaveFieldAbsence::noField })
        CHECK (spatial::plugin::waveFieldAbsenceText (absence, nullptr).isNotEmpty());

    CHECK (spatial::plugin::waveFieldSliceIndex (RoomView::top) == 0u);
    CHECK (spatial::plugin::waveFieldSliceIndex (RoomView::front) == 1u);
    CHECK (spatial::plugin::waveFieldSliceIndex (RoomView::side) == 2u);
    CHECK_FALSE (spatial::plugin::waveFieldSliceIndex (RoomView::perspective).has_value());
}

TEST_CASE ("Wave field view: the colours span 30 dB of level and 40 dB of pressure", "[plugin][wave][field]")
{
    using namespace spatial::plugin;
    CHECK (same (waveFieldLevelFraction (10.0, 10.0), 1.0));
    CHECK (same (waveFieldLevelFraction (15.0, 10.0), 1.0));
    CHECK (same (waveFieldLevelFraction (-20.0, 10.0), 0.0));
    CHECK (same (waveFieldLevelFraction (-45.0, 10.0), 0.0));
    CHECK (std::abs (waveFieldLevelFraction (-5.0, 10.0) - 0.5) < 1e-12);
    CHECK (same (waveFieldLevelFraction (static_cast<double> (spatial::lowestWaveFieldLevelDb), 10.0), 0.0));

    CHECK (same (waveFieldSignedIntensity (2.0, 2.0), 1.0));
    CHECK (same (waveFieldSignedIntensity (-2.0, 2.0), -1.0));
    CHECK (same (waveFieldSignedIntensity (4.0, 2.0), 1.0));
    CHECK (std::abs (waveFieldSignedIntensity (0.2, 2.0) - 0.5) < 1e-12);
    CHECK (std::abs (waveFieldSignedIntensity (-0.2, 2.0) + 0.5) < 1e-12);
    CHECK (same (waveFieldSignedIntensity (0.02, 2.0), 0.0));
    CHECK (same (waveFieldSignedIntensity (0.0, 2.0), 0.0));
    CHECK (same (waveFieldSignedIntensity (1.0, 0.0), 0.0));

    // Dark to bright; the panel's colour at 0 pressure, warm above, cold
    // below.
    CHECK (waveFieldLevelColour (0.0).getBrightness() < 0.3f);
    CHECK (waveFieldLevelColour (1.0).getBrightness() > 0.9f);
    CHECK (waveFieldLevelColour (0.0) == waveFieldLevelColour (-1.0));
    CHECK (waveFieldLevelColour (1.0) == waveFieldLevelColour (2.0));
    for (auto step = 1; step <= 10; ++step)
        CHECK (waveFieldLevelColour (step / 10.0).getPerceivedBrightness() > waveFieldLevelColour ((step - 1) / 10.0).getPerceivedBrightness());
    CHECK (waveFieldSignedColour (0.0) == theme::panel);
    const auto warm = waveFieldSignedColour (1.0);
    const auto cold = waveFieldSignedColour (-1.0);
    CHECK (warm.getRed() > warm.getBlue());
    CHECK (cold.getBlue() > cold.getRed());
}

TEST_CASE ("Wave field view: an image has a pixel per block, coloured by its level or its pressure", "[plugin][wave][field]")
{
    using namespace spatial::plugin;
    auto slices = handMadeSlices();
    // The map of the plane xy at 30 Hz (its top 10 dB): block (0, 0) at the
    // top, block (2, 2) 30 dB below, block (1, 2) half way.
    auto& xy = slices->slices[0];
    const auto width = xy.levelCounts[0];
    xy.levelsDb[0] = 10.0f;
    xy.levelsDb[2 * width + 2] = -20.0f;
    xy.levelsDb[2 * width + 1] = -5.0f;
    auto image = waveFieldImage (*slices, 0, WaveFieldKind::level, 0);
    REQUIRE (image.isValid());
    CHECK (image.getWidth() == 3);
    CHECK (image.getHeight() == 3);
    CHECK (nearColour (image.getPixelAt (0, 0), waveFieldLevelColour (1.0)));
    CHECK (nearColour (image.getPixelAt (2, 2), waveFieldLevelColour (0.0)));
    CHECK (nearColour (image.getPixelAt (1, 2), waveFieldLevelColour (0.5)));
    // The image reaches past the room where the last block is narrower:
    // 3 blocks of 2 cells of 0.5 m along y, the room 2.5 m deep.
    const auto extent = waveFieldImageExtentM (*slices, 0, WaveFieldKind::level);
    CHECK (same (extent[0], 3.0));
    CHECK (same (extent[1], 3.0));

    // The frame 0 of the plane yz (its peak 2 Pa, the display's 1 Pa):
    // +peak warm, -peak cold, 0 the panel's colour.
    auto& yz = slices->slices[2];
    yz.frames[0] = 127;
    yz.frames[1] = -127;
    image = waveFieldImage (*slices, 2, WaveFieldKind::time, 0);
    REQUIRE (image.isValid());
    CHECK (image.getWidth() == 5);
    CHECK (image.getHeight() == 2);
    CHECK (nearColour (image.getPixelAt (0, 0), waveFieldSignedColour (1.0)));
    CHECK (nearColour (image.getPixelAt (1, 0), waveFieldSignedColour (-1.0)));
    CHECK (nearColour (image.getPixelAt (2, 0), waveFieldSignedColour (0.0)));
    const auto frameExtent = waveFieldImageExtentM (*slices, 2, WaveFieldKind::time);
    CHECK (same (frameExtent[0], 2.5));
    CHECK (same (frameExtent[1], 1.0));

    // Out of range.
    CHECK_FALSE (waveFieldImage (*slices, 0, WaveFieldKind::level, 4).isValid());
    CHECK_FALSE (waveFieldImage (*slices, 0, WaveFieldKind::time, 2).isValid());
    CHECK_FALSE (waveFieldImage (*slices, 3, WaveFieldKind::level, 0).isValid());
}

TEST_CASE ("Wave field view: the texts of the plane, the frequency, the time and the scale", "[plugin][wave][field]")
{
    using namespace spatial::plugin;
    const auto slices = handMadeSlices();
    CHECK (waveFieldPositionText (slices->slices[0]) == "z = 0.75 m");
    CHECK (waveFieldPositionText (slices->slices[1]) == "y = 1.75 m");
    CHECK (waveFieldPositionText (slices->slices[2]) == "x = 1.25 m");
    const auto& frequencies = slices->request.frequencies;
    CHECK (waveFieldFrequencyText (frequencies[0]) == modeHertzText (30.0) + ui ("（モード (1, 0, 0)）"));
    CHECK (waveFieldFrequencyText (frequencies[1]) == modeHertzText (40.0));
    CHECK (waveFieldFrequencyText (frequencies[2]) == modeHertzText (50.0) + ui ("（モード (0, 1, 0) ほか 1 個）"));
    CHECK (waveFieldTimeText (0.0123) == "12 ms");
    CHECK (waveFieldTimeText (0.0) == "0 ms");
    CHECK (waveFieldScaleText (*slices, WaveFieldKind::level, 0) == "-20" + ui ("〜") + "10 dB");
    CHECK (waveFieldScaleText (*slices, WaveFieldKind::level, 2) == "-35" + ui ("〜") + "-5 dB");
    CHECK (waveFieldScaleText (*slices, WaveFieldKind::time, 0).contains ("40 dB"));
    CHECK (waveFieldScaleText (*slices, WaveFieldKind::level, 9).isEmpty());
}

TEST_CASE ("Plugin: the low band's display carries the field's slices through the listener", "[plugin][wave][field]")
{
    ProcessorFixture fixture;
    const auto& display = *fixture.display;
    const auto& slices = *display.slices;
    const auto& settings = fixture.processor.spaceSettings();
    // The frequencies up to f_c (f_max x 0.5): the lowest modes and the
    // series; all of them shown.
    REQUIRE (display.report.crossoverHz > 0.0);
    const auto expected = spatial::waveFieldSliceFrequencies (settings.scene.room.dimensions(), settings.scene.medium.speedOfSound(), display.report.crossoverHz);
    REQUIRE (slices.request.frequencies.size() == expected.size());
    for (std::size_t q = 0; q < expected.size(); ++q)
    {
        CHECK (same (slices.request.frequencies[q].frequencyHz, expected[q].frequencyHz));
        CHECK (slices.request.frequencies[q].modes == expected[q].modes);
    }
    CHECK (spatial::plugin::waveFieldFrequencyIndexes (display).size() == slices.request.frequencies.size());
    // 200 frames from the excitation's centre, 1 ms apart (to the step).
    REQUIRE (slices.frameTimesSeconds.size() == 200);
    CHECK (same (slices.frameTimesSeconds.front(), 0.0));
    CHECK (std::abs (slices.frameTimesSeconds.back() - 0.199) < 0.001);
    // The planes through the listener's cell.
    const auto& listener = settings.scene.listener.positionM;
    const std::array<double, 3> position { listener.x, listener.y, listener.z };
    for (std::size_t axis = 0; axis < 3; ++axis)
        CHECK (slices.throughCell[axis] == static_cast<std::size_t> (std::floor (position[axis] / slices.spacingM[axis])));
}

TEST_CASE ("Plugin: the room view draws the field in the top, front and side views, and says why not otherwise", "[plugin][wave][field][roomview]")
{
    ProcessorFixture fixture;
    auto& processor = fixture.processor;
    spatial::plugin::EditorLookAndFeel lookAndFeel;
    RoomViewport view (processor);
    view.setLookAndFeel (&lookAndFeel);
    view.setSize (640, 480);
    view.update();
    const auto& slices = *fixture.display->slices;

    // Only the field, so that no line hides it.
    view.setLayerVisible (Layer::direct, false);
    view.setLayerVisible (Layer::early, false);
    // Off by default: no line of the legend.
    CHECK_FALSE (view.isLayerVisible (Layer::field));
    CHECK (view.fieldLegendLines() == 0);
    CHECK (view.fieldArea().isEmpty());
    const auto textWithout = view.legendTextArea();
    view.setView (RoomView::top);
    const auto without = view.createComponentSnapshot (view.getLocalBounds(), true, 1.0f);

    view.layerButton (Layer::field).onClick();
    REQUIRE (view.isLayerVisible (Layer::field));
    CHECK (processor.roomViewState().layers[3]);
    CHECK (view.fieldLegendLines() >= 1);
    CHECK (view.legendTextArea().getBottom() == textWithout.getBottom());
    CHECK (view.drawingArea().getBottom() < view.fieldLegendArea().getY());
    REQUIRE (view.fieldAbsence() == WaveFieldAbsence::none);
    REQUIRE (view.fieldIndex() == 0u);

    // Top: the plane xy over the room's floor plan.
    const auto geometry = view.geometry();
    const auto& room = processor.spaceSettings().scene.room.dimensions();
    const auto& xy = slices.slices[0];
    const auto corner = geometry.project ({ 0.0, 0.0, xy.positionM });
    const auto opposite = geometry.project ({ room.widthM, room.depthM, xy.positionM });
    const auto area = view.fieldArea();
    CHECK (std::abs (area.getX() - static_cast<float> (std::min (corner.x, opposite.x))) < 0.01f);
    CHECK (std::abs (area.getRight() - static_cast<float> (std::max (corner.x, opposite.x))) < 0.01f);
    CHECK (std::abs (area.getY() - static_cast<float> (std::min (corner.y, opposite.y))) < 0.01f);
    CHECK (std::abs (area.getBottom() - static_cast<float> (std::max (corner.y, opposite.y))) < 0.01f);
    const auto legend = view.fieldLegendText();
    CHECK (legend.contains (spatial::plugin::waveFieldPositionText (xy)));
    CHECK (legend.contains (spatial::plugin::waveFieldFrequencyText (slices.request.frequencies[0])));
    CHECK (legend.contains (spatial::plugin::waveFieldScaleText (slices, WaveFieldKind::level, 0)));

    // On the image: at the centre of a block away from the icons, the
    // block's colour, opaque (the image is drawn smoothly between the
    // blocks' centres; JUCE draws an image with the opacity of the colour
    // set last, which drew the field at the faces' 7 % until this check);
    // outside the room, as without the field.
    const auto with = view.createComponentSnapshot (view.getLocalBounds(), true, 1.0f);
    const auto n = static_cast<double> (slices.levelBlock);
    const auto a = std::size_t { 0 };
    const auto b = xy.levelCounts[1] - 1 > 1 ? std::size_t { 1 } : std::size_t { 0 };
    const auto centre = geometry.project ({ (static_cast<double> (a) + 0.5) * n * slices.spacingM[0], (static_cast<double> (b) + 0.5) * n * slices.spacingM[1],
                                            xy.positionM });
    const auto level = static_cast<double> (xy.levelsDb[b * xy.levelCounts[0] + a]);
    const auto expected = spatial::plugin::waveFieldLevelColour (spatial::plugin::waveFieldLevelFraction (level, static_cast<double> (slices.levelPeaksDb[0])));
    const auto x = juce::roundToInt (centre.x);
    const auto y = juce::roundToInt (centre.y);
    CAPTURE (x, y, level, with.getPixelAt (x, y).toString(), expected.toString(), without.getPixelAt (x, y).toString());
    CHECK (nearColour (with.getPixelAt (x, y), expected, 12));
    const auto outsideX = view.drawingArea().getX() + 3;
    const auto outsideY = view.drawingArea().getY() + 3;
    CHECK (with.getPixelAt (outsideX, outsideY) == without.getPixelAt (outsideX, outsideY));

    // Front and side: the planes xz and yz.
    view.setView (RoomView::front);
    CHECK (view.fieldAbsence() == WaveFieldAbsence::none);
    CHECK (view.fieldLegendText().contains (spatial::plugin::waveFieldPositionText (slices.slices[1])));
    CHECK_FALSE (view.fieldArea().isEmpty());
    view.setView (RoomView::side);
    CHECK (view.fieldLegendText().contains (spatial::plugin::waveFieldPositionText (slices.slices[2])));

    // The time: the frame chosen.
    processor.setWaveFieldView ({ WaveFieldKind::time, 0.0, false, 10 });
    view.update();
    CHECK (view.fieldIndex() == 10u);
    CHECK (view.fieldLegendText().contains ("t = " + spatial::plugin::waveFieldTimeText (slices.frameTimesSeconds[10])));
    view.createComponentSnapshot (view.getLocalBounds(), true, 1.0f);

    // Not drawn in the perspective view; the legend says why.
    view.setView (RoomView::perspective);
    CHECK (view.fieldAbsence() == WaveFieldAbsence::perspective);
    CHECK_FALSE (view.fieldIndex().has_value());
    CHECK (view.fieldArea().isEmpty());
    CHECK (view.fieldLegendText() == spatial::plugin::waveFieldAbsenceText (WaveFieldAbsence::perspective, nullptr));

    // Another listener's position: the field is of the settings before.
    view.setView (RoomView::top);
    auto moved = processor.spaceSettings();
    moved.scene.listener.positionM.x -= 0.3;
    processor.editSpaceSettings (moved);
    view.update();
    CHECK (view.fieldAbsence() == WaveFieldAbsence::otherSettings);
    CHECK (view.fieldArea().isEmpty());

    // The low band off.
    auto off = processor.spaceSettings();
    off.waveAcoustics.enabled = false;
    processor.setSpaceSettingsNow (off);
    view.update();
    CHECK (view.fieldAbsence() == WaveFieldAbsence::lowBandOff);
    CHECK (view.fieldLegendText() == spatial::plugin::waveFieldAbsenceText (WaveFieldAbsence::lowBandOff, nullptr));

    // The layer off again: the legend as before.
    view.layerButton (Layer::field).onClick();
    CHECK (view.fieldLegendLines() == 0);
    CHECK (view.legendTextArea() == textWithout);
    view.setLookAndFeel (nullptr);
}

TEST_CASE ("Plugin: the field's legend is drawn whole at the room view's smallest size", "[plugin][wave][field][roomview]")
{
    SpatialReverbProcessor processor (testOptions());
    RoomViewport view (processor);
    view.setLayerVisible (Layer::field, true);
    // The room view at the editor's minimum and default sizes.
    for (const auto& [width, height] : { std::pair { 246, 380 }, std::pair { 416, 520 } })
    {
        CAPTURE (width);
        view.setSize (width, height);
        CHECK (view.fieldLegendLines() >= 1);
        CHECK (view.fieldLegendLines() <= RoomViewport::maxLegendTextLines);
        CHECK (view.getLocalBounds().contains (view.fieldLegendArea()));
        CHECK (view.fieldLegendArea().getBottom() <= view.legendTextArea().getY());
        CHECK (view.drawingArea().getHeight() > 100);
    }
    view.setSize (246, 380);
    CHECK (view.fieldLegendLines() >= 2);
}

TEST_CASE ("Plugin: the low band's tab chooses the field's kind, frequency and time; the editor's tick plays it", "[plugin][wave][field][panel]")
{
    ProcessorFixture fixture;
    auto& processor = fixture.processor;
    const auto& slices = *fixture.display->slices;
    WavePanel panel (processor);
    panel.setSize (420, 2400);
    panel.update();
    REQUIRE (panel.shownDisplay() == fixture.display.get());
    REQUIRE (panel.fieldVisible());

    // The frequencies of the display, the lowest chosen.
    auto& box = panel.fieldFrequencyBox();
    const auto shown = spatial::plugin::waveFieldFrequencyIndexes (*fixture.display);
    REQUIRE (box.getNumItems() == static_cast<int> (shown.size()));
    for (std::size_t i = 0; i < shown.size(); ++i)
    {
        CHECK (box.getItemId (static_cast<int> (i)) == static_cast<int> (shown[i]) + 1);
        CHECK (box.getItemText (static_cast<int> (i)) == spatial::plugin::waveFieldFrequencyText (slices.request.frequencies[shown[i]]));
    }
    CHECK (box.getSelectedId() == 1);
    CHECK (box.isVisible());
    CHECK_FALSE (panel.fieldPlayButton().isVisible());
    CHECK (panel.fieldNote().contains (spatial::plugin::waveFieldScaleText (slices, WaveFieldKind::level, 0)));

    box.setSelectedId (3, juce::sendNotificationSync);
    CHECK (same (processor.waveFieldView().frequencyHz, slices.request.frequencies[2].frequencyHz));
    CHECK (panel.fieldNote().contains (spatial::plugin::waveFieldScaleText (slices, WaveFieldKind::level, 2)));

    // The time.
    panel.fieldKindButton (WaveFieldKind::time).setToggleState (true, juce::sendNotificationSync);
    CHECK (processor.waveFieldView().kind == WaveFieldKind::time);
    CHECK_FALSE (box.isVisible());
    CHECK (panel.fieldPlayButton().isVisible());
    CHECK (panel.fieldTimeSlider().isVisible());
    CHECK (same (panel.fieldTimeSlider().getMaximum(), 199.0));
    CHECK (panel.fieldTimeText() == spatial::plugin::waveFieldTimeText (slices.frameTimesSeconds[0]));

    panel.fieldTimeSlider().setValue (50.0, juce::sendNotificationSync);
    CHECK (processor.waveFieldView().frame == 50);
    CHECK (panel.fieldTimeText() == spatial::plugin::waveFieldTimeText (slices.frameTimesSeconds[50]));

    // Playing: a frame per tick, looping; paused: none.
    panel.fieldPlayButton().onClick();
    CHECK (processor.waveFieldView().playing);
    CHECK (panel.fieldPlayButton().getButtonText() == ui ("停止"));
    for (auto tick = 0; tick < 3; ++tick)
        spatial::plugin::advanceWaveFieldPlayback (processor);
    CHECK (processor.waveFieldView().frame == 53);
    panel.update();
    CHECK (same (panel.fieldTimeSlider().getValue(), 53.0));
    auto state = processor.waveFieldView();
    state.frame = 199;
    processor.setWaveFieldView (state);
    spatial::plugin::advanceWaveFieldPlayback (processor);
    CHECK (processor.waveFieldView().frame == 0);
    panel.fieldPlayButton().onClick();
    CHECK_FALSE (processor.waveFieldView().playing);
    spatial::plugin::advanceWaveFieldPlayback (processor);
    CHECK (processor.waveFieldView().frame == 0);

    // The frequencies do not play.
    processor.setWaveFieldView ({ WaveFieldKind::level, 0.0, true, 5 });
    spatial::plugin::advanceWaveFieldPlayback (processor);
    CHECK (processor.waveFieldView().frame == 5);

    // The editor's 30 Hz timer plays the frames.
    processor.setWaveFieldView ({ WaveFieldKind::time, 0.0, true, 0 });
    {
        std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditorAndMakeActive());
        REQUIRE (editor != nullptr);
        CHECK (runMessageLoopUntil ([&] { return processor.waveFieldView().frame >= 3; }));
        processor.editorBeingDeleted (editor.get());
    }

    // A display without slices: no choices, the note says why.
    auto withoutSlices = std::make_shared<WaveDisplay> (*fixture.display);
    withoutSlices->slices.reset();
    panel.showDisplay (withoutSlices);
    CHECK_FALSE (panel.fieldVisible());
    CHECK (panel.fieldNote() == ui ("音場はありません"));
}
