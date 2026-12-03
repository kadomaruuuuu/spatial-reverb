// Tests of the editor's behaviour (Step 7, docs/gui-design.md 2 to 6): the
// widgets of the 11 DSP parameters, the space settings and their requests,
// the header's choices, and that the analysis panel draws from the analysis.
// They need no window: the components are driven directly and painted into
// images.

#include "AnalysisPanel.h"
#include "EditorTheme.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "TestTimeLimits.h"

#include <spatial/AcousticMaterial.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <string_view>

using Catch::Approx;
using spatial::Face;
using spatial::plugin::HeaderBar;
using spatial::plugin::ParameterStrip;
using spatial::plugin::SpacePanel;
using spatial::plugin::SpatialReverbEditor;
using spatial::plugin::SpatialReverbProcessor;
using namespace std::chrono_literals;

namespace
{
// Deletes the editor the way a plugin host does.
void deleteEditor (SpatialReverbProcessor& processor, std::unique_ptr<juce::AudioProcessorEditor>& editor)
{
    processor.editorBeingDeleted (editor.get());
    editor.reset();
}

bool runMessageLoopUntil (const std::function<bool()>& condition, std::chrono::milliseconds timeout)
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

void runMessageLoopFor (std::chrono::milliseconds duration)
{
    runMessageLoopUntil ([] { return false; }, duration);
}

// The first descendant of `root` with this component ID and type.
template <typename Type>
Type* find (juce::Component& root, const juce::String& id)
{
    for (auto* child : root.getChildren())
    {
        if (child->getComponentID() == id)
            if (auto* typed = dynamic_cast<Type*> (child))
                return typed;
        if (auto* found = find<Type> (*child, id))
            return found;
    }
    return nullptr;
}

struct EditorFixture
{
    EditorFixture() : editor (processor.createEditorAndMakeActive())
    {
        REQUIRE (editor != nullptr);
        view = dynamic_cast<SpatialReverbEditor*> (editor.get());
        REQUIRE (view != nullptr);
    }

    ~EditorFixture() { deleteEditor (processor, editor); }

    juce::Slider& slider (const char* id)
    {
        auto* found = find<juce::Slider> (*editor, id);
        REQUIRE (found != nullptr);
        return *found;
    }

    [[nodiscard]] std::uint64_t requests() { return processor.simulation().latestRequestedGeneration(); }

    SpatialReverbProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor;
    SpatialReverbEditor* view = nullptr;
};

int itemOfPreset (std::string_view id)
{
    const auto presets = spatial::presetMaterials();
    for (std::size_t index = 0; index < presets.size(); ++index)
        if (presets[index].id == id)
            return static_cast<int> (index) + 1;
    FAIL ("no such preset");
    return 0;
}

double separationM (const spatial::Vec3& a, const spatial::Vec3& b)
{
    return std::sqrt ((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z));
}
} // namespace

TEST_CASE ("The plugin plays for speakers by default; the CLI stays with headphones", "[plugin][editor]")
{
    // The owner's decision for the plugin (Step 7).
    CHECK (spatial::plugin::defaultSimulationSettings().playback == spatial::PlaybackMode::speakers);
    SpatialReverbProcessor processor;
    CHECK (processor.spaceSettings().playback == spatial::PlaybackMode::speakers);
    const auto requested = processor.simulation().settings();
    REQUIRE (requested.has_value());
    CHECK (requested->playback == spatial::PlaybackMode::speakers);
}

TEST_CASE ("Every DSP parameter has a widget, and both move the same value", "[plugin][editor]")
{
    EditorFixture fixture;
    auto& state = fixture.processor.parameterState();

    // The 11 parameters, no more, no fewer.
    CHECK (fixture.processor.getParameters().size() == static_cast<int> (ParameterStrip::knobIds.size() + ParameterStrip::switchIds.size()));

    for (const auto* id : ParameterStrip::knobIds)
    {
        INFO (id);
        auto* parameter = state.getParameter (id);
        REQUIRE (parameter != nullptr);
        auto& slider = fixture.slider (id);

        // The host (or automation) moves the knob.
        parameter->setValueNotifyingHost (0.25f);
        CHECK (slider.getValue() == Approx (parameter->convertFrom0to1 (parameter->getValue())).margin (1e-4));

        // The knob moves the parameter.
        const auto target = parameter->convertFrom0to1 (0.75f);
        slider.setValue (target, juce::sendNotificationSync);
        CHECK (parameter->getValue() == Approx (0.75f).margin (1e-3));

        // The value box shows the unit.
        if (parameter->getLabel().isNotEmpty())
            CHECK (slider.getTextFromValue (slider.getValue()).endsWith (parameter->getLabel()));

        // Typing a number sets it.
        const auto typed = slider.getValueFromText (slider.getTextFromValue (parameter->convertFrom0to1 (0.5f)));
        CHECK (typed == Approx (parameter->convertFrom0to1 (0.5f)).margin (std::abs (parameter->convertFrom0to1 (0.5f)) * 0.01 + 0.05));
    }

    for (const auto* id : ParameterStrip::switchIds)
    {
        INFO (id);
        auto* parameter = state.getParameter (id);
        REQUIRE (parameter != nullptr);
        auto* button = find<juce::Button> (*fixture.editor, id);
        REQUIRE (button != nullptr);

        parameter->setValueNotifyingHost (1.0f);
        CHECK (button->getToggleState());
        button->setToggleState (false, juce::sendNotificationSync);
        CHECK (parameter->getValue() < 0.5f);
    }
}

TEST_CASE ("A space edit is requested once, 250 ms after the last edit", "[plugin][editor]")
{
    EditorFixture fixture;
    const auto before = fixture.requests();
    auto& width = fixture.slider ("room_width");

    width.setValue (8.0, juce::sendNotificationSync);
    width.setValue (8.5, juce::sendNotificationSync);
    width.setValue (9.0, juce::sendNotificationSync);
    // Kept at once, requested later.
    CHECK (fixture.processor.spaceSettings().scene.room.dimensions().widthM == Approx (9.0));
    CHECK (fixture.processor.hasPendingSpaceRequest());
    CHECK (fixture.requests() == before);

    // 150 ms after an edit nothing is requested.
    runMessageLoopFor (150ms);
    CHECK (fixture.requests() == before);
    // Another edit starts the 250 ms again.
    width.setValue (9.5, juce::sendNotificationSync);
    runMessageLoopFor (150ms);
    CHECK (fixture.requests() == before);

    REQUIRE (runMessageLoopUntil ([&] { return fixture.requests() > before; }, 10s));
    runMessageLoopFor (600ms);
    CHECK (fixture.requests() == before + 1);
    CHECK_FALSE (fixture.processor.hasPendingSpaceRequest());
    const auto requested = fixture.processor.simulation().settings();
    REQUIRE (requested.has_value());
    CHECK (requested->scene.room.dimensions().widthM == Approx (9.5));
}

TEST_CASE ("A space request never comes earlier than 250 ms after the last edit", "[plugin][editor]")
{
    // JUCE's timer can call back early (its thread counts down from its own
    // last wake-up, before startTimer); the editor's 30 Hz timer keeps that
    // thread waking. The time is read here after the count, so a request
    // seen before 250 ms is a request made before 250 ms.
    EditorFixture fixture;
    auto& width = fixture.slider ("room_width");
    for (auto round = 0; round < 6; ++round)
    {
        INFO ("round " << round);
        const auto before = fixture.requests();
        const auto edited = std::chrono::steady_clock::now();
        width.setValue (8.0 + 0.1 * round, juce::sendNotificationSync);
        auto early = false;
        // A different wait in each round, so the edit falls at a different
        // point of the timer thread's cycle.
        runMessageLoopFor (std::chrono::milliseconds (7 * round));
        while (std::chrono::steady_clock::now() - edited < 600ms)
        {
            juce::MessageManager::getInstance()->runDispatchLoopUntil (1);
            const auto count = fixture.requests();
            if (std::chrono::steady_clock::now() - edited < 250ms && count != before)
                early = true;
        }
        CHECK_FALSE (early);
        CHECK (fixture.requests() == before + 1);
    }
}

TEST_CASE ("Positions are kept inside the constraints, and the panel shows where they went", "[plugin][editor]")
{
    EditorFixture fixture;
    const auto scene = [&]() -> const spatial::SimulationScene& { return fixture.processor.spaceSettings().scene; };

    SECTION ("a smaller room moves the listener inside")
    {
        // Room 03 is 7 m wide with the listener at x = 5 m.
        fixture.slider ("room_width").setValue (3.0, juce::sendNotificationSync);
        CHECK (scene().room.dimensions().widthM == Approx (3.0));
        CHECK (scene().listener.positionM.x <= 3.0 - spatial::minDistanceFromFaceM + 1e-9);
        auto& listenerX = fixture.slider ("listener_x");
        CHECK (listenerX.getValue() == Approx (scene().listener.positionM.x));
        // The slider's range is the allowed range.
        CHECK (listenerX.getMaximum() == Approx (3.0 - spatial::minDistanceFromFaceM));
    }
    SECTION ("the listener cannot sit on the source")
    {
        const auto source = scene().source.positionM;
        fixture.slider ("listener_x").setValue (source.x, juce::sendNotificationSync);
        fixture.slider ("listener_y").setValue (source.y, juce::sendNotificationSync);
        fixture.slider ("listener_z").setValue (source.z, juce::sendNotificationSync);
        CHECK (separationM (scene().source.positionM, scene().listener.positionM) >= spatial::minSourceListenerDistanceM - 1e-9);
        // The source did not move; the panel shows both as they are.
        CHECK (separationM (scene().source.positionM, source) < 1e-12);
        CHECK (fixture.slider ("listener_x").getValue() == Approx (scene().listener.positionM.x));
        CHECK (fixture.slider ("listener_y").getValue() == Approx (scene().listener.positionM.y));
        CHECK (fixture.slider ("listener_z").getValue() == Approx (scene().listener.positionM.z));
        CHECK (fixture.slider ("source_x").getValue() == Approx (source.x));
    }
}

TEST_CASE ("Detail settings make the quality Custom; choosing a quality restores its counts at once", "[plugin][editor]")
{
    EditorFixture fixture;
    auto& header = fixture.view->header();
    CHECK (header.qualityBox().getSelectedId() == 2);
    CHECK (fixture.slider ("ray_count").getValue() == Approx (16384.0));

    fixture.slider ("ray_count").setValue (5000.0, juce::sendNotificationSync);
    CHECK (spatial::plugin::hasCustomQuality (fixture.processor.spaceSettings()));
    fixture.view->refresh();
    CHECK (header.qualityBox().getSelectedId() == HeaderBar::customItemId);
    CHECK (header.qualityBox().getText() == "Custom");

    // The header's choice is requested at once, together with the waiting edit.
    const auto before = fixture.requests();
    header.qualityBox().setSelectedId (3, juce::sendNotificationSync);
    CHECK (fixture.requests() == before + 1);
    CHECK_FALSE (fixture.processor.hasPendingSpaceRequest());
    const auto& settings = fixture.processor.spaceSettings();
    CHECK (settings.quality == spatial::SimulationQuality::high);
    CHECK_FALSE (settings.customRayCount.has_value());
    CHECK_FALSE (settings.customMaxReflections.has_value());
    CHECK (fixture.slider ("ray_count").getValue() == Approx (65536.0));

    // The other details are kept by the request.
    fixture.slider ("ir_length").setValue (3.0, juce::sendNotificationSync);
    fixture.slider ("receiver_radius").setValue (0.5, juce::sendNotificationSync);
    fixture.processor.flushSpaceSettings();
    const auto requested = fixture.processor.simulation().settings();
    REQUIRE (requested.has_value());
    CHECK (requested->irLengthSeconds == Approx (3.0));
    CHECK (requested->receiverRadiusM == Approx (0.5));
    CHECK (fixture.processor.getTailLengthSeconds() >= 3.0);
}

TEST_CASE ("The playback switch requests at once; the separation and the Width note follow it", "[plugin][editor]")
{
    EditorFixture fixture;
    auto& header = fixture.view->header();
    auto& separation = fixture.slider ("stereo_separation");
    CHECK (header.speakersButton().getToggleState());
    CHECK_FALSE (header.headphonesButton().getToggleState());
    CHECK (separation.isEnabled());

    auto* width = fixture.processor.parameterState().getParameter (spatial::plugin::parameterIds::stereoWidth);
    REQUIRE (width != nullptr);
    width->setValueNotifyingHost (width->convertTo0to1 (50.0f));
    fixture.view->refresh();
    // Speakers: no note.
    CHECK_FALSE (fixture.view->parameterStrip().isWidthNoteVisible());

    const auto before = fixture.requests();
    header.headphonesButton().triggerClick();
    REQUIRE (runMessageLoopUntil ([&] { return fixture.processor.spaceSettings().playback == spatial::PlaybackMode::headphones; }, 5s));
    CHECK (fixture.requests() == before + 1);
    CHECK_FALSE (separation.isEnabled());
    fixture.view->refresh();
    CHECK (fixture.view->parameterStrip().isWidthNoteVisible());

    width->setValueNotifyingHost (width->convertTo0to1 (100.0f));
    fixture.view->refresh();
    CHECK_FALSE (fixture.view->parameterStrip().isWidthNoteVisible());

    header.speakersButton().triggerClick();
    REQUIRE (runMessageLoopUntil ([&] { return fixture.processor.spaceSettings().playback == spatial::PlaybackMode::speakers; }, 5s));
    CHECK (separation.isEnabled());
}

TEST_CASE ("Materials: presets, and the custom material with its 7 bands and scattering", "[plugin][editor]")
{
    EditorFixture fixture;
    auto& space = fixture.view->space();
    const auto material = [&] { return fixture.processor.spaceSettings().scene.room.material (Face::floor); };

    // Room 03 uses custom materials (scattering 0.3), shown as custom.
    auto* box = space.materialBox (Face::floor);
    CHECK (box->getSelectedId() == SpacePanel::customMaterialItemId);
    CHECK_FALSE (space.customEditorVisible());

    box->setSelectedId (itemOfPreset ("concrete"), juce::sendNotificationSync);
    CHECK (material().id == "concrete");
    const auto concrete = material();

    // Custom: starts from the current values, and the editor opens.
    box->setSelectedId (SpacePanel::customMaterialItemId, juce::sendNotificationSync);
    CHECK (material().id == spatial::customMaterialId);
    CHECK (material().absorption == concrete.absorption);
    CHECK (space.customEditorVisible());
    REQUIRE (space.row ("absorption_3") != nullptr);
    CHECK (space.row ("absorption_3")->isVisible());

    fixture.slider ("absorption_3").setValue (0.5, juce::sendNotificationSync);
    fixture.slider ("scattering").setValue (0.8, juce::sendNotificationSync);
    CHECK (material().absorption[3] == Approx (0.5));
    CHECK (material().absorption[2] == Approx (concrete.absorption[2]));
    CHECK (material().scattering == Approx (0.8));
    // Other faces are untouched.
    CHECK (fixture.processor.spaceSettings().scene.room.material (Face::ceiling).absorption
           == spatial::plugin::defaultSimulationSettings().scene.room.material (Face::ceiling).absorption);

    // The edit button closes the editor; the panel's height follows.
    const auto openHeight = space.getHeight();
    space.customEditButton (Face::floor)->triggerClick();
    REQUIRE (runMessageLoopUntil ([&] { return ! space.customEditorVisible(); }, 5s));
    CHECK (space.getHeight() < openHeight);
    CHECK_FALSE (space.row ("absorption_3")->isVisible());
}

TEST_CASE ("The editor can be opened and closed repeatedly while the processor runs", "[plugin][editor][lifecycle]")
{
    SpatialReverbProcessor processor;
    auto quick = processor.spaceSettings();
    quick.quality = spatial::SimulationQuality::draft;
    quick.irLengthSeconds = 0.3;
    processor.setSpaceSettingsNow (quick);
    processor.prepareToPlay (48000.0, 256);

    // The IR and its analysis arrive while editors come and go.
    for (auto round = 0; round < 12; ++round)
    {
        std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditorAndMakeActive());
        REQUIRE (editor != nullptr);
        auto& view = dynamic_cast<SpatialReverbEditor&> (*editor);
        if (round % 3 == 1)
            view.setSize (SpatialReverbEditor::minimumWidth, SpatialReverbEditor::minimumHeight);
        runMessageLoopFor (40ms);
        view.analysis().setView (static_cast<spatial::plugin::AnalysisPanel::View> (round % 3));
        CHECK (editor->createComponentSnapshot (editor->getLocalBounds()).isValid());
        deleteEditor (processor, editor);
    }

    REQUIRE (runMessageLoopUntil ([&] { return processor.simulation().analysisCount() >= 1; }, spatial::test::generousLimit));
    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditorAndMakeActive());
    auto& view = dynamic_cast<SpatialReverbEditor&> (*editor);
    view.refresh();
    CHECK (view.analysis().shownAnalysis() == processor.simulation().latestAnalysis().get());
    for (const auto analysisView : { spatial::plugin::AnalysisPanel::View::waveform, spatial::plugin::AnalysisPanel::View::edc,
                                     spatial::plugin::AnalysisPanel::View::spectrum })
    {
        view.analysis().setView (analysisView);
        CHECK (editor->createComponentSnapshot (editor->getLocalBounds()).isValid());
    }
    deleteEditor (processor, editor);
    processor.releaseResources();
}

// ---- The analysis panel draws from the analysis ----

namespace
{
// An analysis with known values: an EDC falling 60 dB per second in every
// band, and one early-reflection column at the middle of the waveform.
std::shared_ptr<const spatial::plugin::DisplayAnalysis> knownAnalysis()
{
    auto analysis = std::make_shared<spatial::plugin::DisplayAnalysis> (spatial::plugin::defaultSimulationSettings());
    analysis->sampleRateHz = 48000.0;
    analysis->numChannels = 1;
    analysis->lengthSamples = 48000;
    spatial::plugin::WaveformEnvelope silent;
    silent.minimum.assign (400, 0.0f);
    silent.maximum.assign (400, 0.0f);
    auto early = silent;
    early.maximum[200] = 1.0f;
    analysis->early.push_back (early);
    analysis->late.push_back (silent);
    for (auto& edc : analysis->acoustic.decay.edcDb)
        for (auto i = 0; i <= 1000; ++i)
            edc.push_back (static_cast<float> (-0.06 * i));
    analysis->acoustic.decay.bands[2].t30Seconds = 1.0;
    analysis->acoustic.decay.bands[2].decayRangeDb = 60.0;
    analysis->acoustic.decay.bands[5].t20Seconds = 0.4;
    analysis->acoustic.decay.bands[5].decayRangeDb = 40.0;
    return analysis;
}

// True when a pixel within 2 pixels of (x, y) has about this colour.
bool hasColourNear (const juce::Image& image, float x, float y, juce::Colour colour)
{
    for (auto dy = -2; dy <= 2; ++dy)
        for (auto dx = -2; dx <= 2; ++dx)
        {
            const auto pixel = image.getPixelAt (juce::roundToInt (x) + dx, juce::roundToInt (y) + dy);
            if (std::abs (pixel.getRed() - colour.getRed()) < 40 && std::abs (pixel.getGreen() - colour.getGreen()) < 40
                && std::abs (pixel.getBlue() - colour.getBlue()) < 40)
                return true;
        }
    return false;
}
} // namespace

TEST_CASE ("The analysis panel marks the analysis of an older IR, also when only the audio settings changed", "[plugin][editor][display]")
{
    using Stage = spatial::plugin::SimulationManager::Stage;
    std::atomic<bool> failAnalysis { false };
    spatial::plugin::SimulationManager::Options options;
    options.timeouts.stage = spatial::test::generousLimit;
    options.timeouts.convolverPreparation = spatial::test::generousLimit;
    options.stageHook = [&] (Stage stage, const spatial::plugin::SimulationManager::StageContext&) {
        return ! (stage == Stage::analysis && failAnalysis.load());
    };
    SpatialReverbProcessor processor (std::move (options));
    auto settings = processor.spaceSettings();
    settings.quality = spatial::SimulationQuality::draft;
    settings.irLengthSeconds = 0.3;
    processor.setSpaceSettingsNow (settings);
    processor.setNonRealtime (true);
    processor.setRateAndBufferSizeDetails (48000.0, 512);
    processor.prepareToPlay (48000.0, 512);
    REQUIRE (processor.lastWaitResult() == spatial::plugin::SimulationManager::WaitResult::ready);
    auto& manager = processor.simulation();
    REQUIRE (runMessageLoopUntil ([&] { return manager.analysisCount() == 1 && manager.stage() == Stage::idle; }, spatial::test::generousLimit));
    const auto first = manager.latestAnalysis();

    spatial::plugin::AnalysisPanel panel (processor);
    panel.update();
    CHECK (panel.shownAnalysis() == first.get());
    CHECK_FALSE (panel.showsOlderAnalysis());

    // Another sample rate: the same space, another IR, whose analysis fails.
    failAnalysis = true;
    processor.setRateAndBufferSizeDetails (44100.0, 512);
    processor.prepareToPlay (44100.0, 512);
    REQUIRE (processor.lastWaitResult() == spatial::plugin::SimulationManager::WaitResult::ready);
    REQUIRE (runMessageLoopUntil ([&] { return manager.stage() == Stage::idle; }, spatial::test::generousLimit));
    REQUIRE (manager.offeredGeneration() > first->generation);
    const auto offered = manager.offeredSettings();
    REQUIRE (offered.has_value());
    // The settings alone would not tell.
    CHECK (spatial::plugin::sameImpulseResponseInputs (*offered, first->settings));
    panel.update();
    CHECK (panel.shownAnalysis() == first.get());
    CHECK (panel.showsOlderAnalysis());

    // The next IR's analysis is current again.
    failAnalysis = false;
    settings.irLengthSeconds = 0.4;
    processor.setSpaceSettingsNow (settings);
    REQUIRE (runMessageLoopUntil ([&] { return manager.analysisCount() == 2 && manager.stage() == Stage::idle; }, spatial::test::generousLimit));
    panel.update();
    CHECK (panel.shownAnalysis() == manager.latestAnalysis().get());
    CHECK_FALSE (panel.showsOlderAnalysis());
}

TEST_CASE ("The analysis panel draws its lines where the analysis values put them", "[plugin][editor][display]")
{
    SpatialReverbProcessor processor;
    spatial::plugin::AnalysisPanel panel (processor);
    spatial::plugin::EditorLookAndFeel lookAndFeel;
    panel.setLookAndFeel (&lookAndFeel);
    panel.setSize (440, 520);
    panel.showAnalysis (knownAnalysis());

    SECTION ("the EDC of one band")
    {
        panel.setView (spatial::plugin::AnalysisPanel::View::edc);
        panel.setEdcBand (3);
        const auto image = panel.createComponentSnapshot (panel.getLocalBounds(), true, 1.0f);
        const auto area = panel.plotArea();
        // t = 0.25 s is -15 dB; t = 0.75 s is -45 dB.
        for (const auto seconds : { 0.25, 0.75 })
        {
            const auto x = spatial::plugin::timeToX (seconds, 1.0, area);
            const auto y = spatial::plugin::decibelsToY (-60.0 * seconds, 0.0, 80.0, area);
            CHECK (hasColourNear (image, x, y, spatial::plugin::theme::accent));
            // Nothing in that colour well below the line.
            CHECK_FALSE (hasColourNear (image, x, y + 20.0f, spatial::plugin::theme::accent));
        }
    }
    SECTION ("the waveform")
    {
        panel.setView (spatial::plugin::AnalysisPanel::View::waveform);
        const auto image = panel.createComponentSnapshot (panel.getLocalBounds(), true, 1.0f);
        const auto area = panel.plotArea();
        // Column 200 of 400 is half way; its maximum is the peak: from the
        // centre line up to the top.
        const auto x = area.getX() + std::floor (area.getWidth() * 0.5f) + 0.5f;
        CHECK (hasColourNear (image, x, area.getY() + area.getHeight() * 0.25f, spatial::plugin::theme::earlyPart));
        CHECK_FALSE (hasColourNear (image, area.getX() + area.getWidth() * 0.25f, area.getY() + area.getHeight() * 0.25f,
                                    spatial::plugin::theme::earlyPart));
    }
    SECTION ("the table")
    {
        CHECK (panel.tableCell (0, 2).text == "1.00");
        CHECK (panel.tableCell (0, 5).text == "0.40");
        CHECK (panel.tableCell (0, 5).mark == "T20");
        CHECK (panel.tableCell (0, 0).text == spatial::plugin::ui ("—"));
        CHECK (panel.tableCell (4, 0).tooltip.contains ("Sabine"));
    }
    panel.setLookAndFeel (nullptr);
}

TEST_CASE ("The header shows the state of the processor's simulation", "[plugin][editor]")
{
    EditorFixture fixture;
    fixture.view->refresh();
    // No audio settings yet: the IR cannot be made.
    const auto kind = fixture.view->header().shownStatus().kind;
    CHECK ((kind == spatial::plugin::StatusKind::waitingForAudio || kind == spatial::plugin::StatusKind::computing));

    fixture.slider ("room_depth").setValue (9.0, juce::sendNotificationSync);
    fixture.view->refresh();
    CHECK (fixture.view->header().shownStatus().kind == spatial::plugin::StatusKind::computing);
}
