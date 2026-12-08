// The plug-in's state and the presets in the processor (Step 9,
// docs/architecture.md 5, docs/threading-model.md): the round trip of the
// state (the same IR and the same output), the older and newer formats,
// broken states, loading a preset, the modified mark, loads on other
// threads, and creating and destroying instances while they load.

#include "PluginProcessor.h"
#include "TestTimeLimits.h"

#include <spatial/AcousticMaterial.h>

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <thread>
#include <vector>

using namespace spatial;
using namespace spatial::plugin;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
namespace ids = spatial::plugin::parameterIds;

namespace
{

constexpr double rateHz = 48000.0;
constexpr int blockSize = 512;

SimulationManager::Options testOptions()
{
    SimulationManager::Options options;
    // Not a test of the limits (TestTimeLimits.h).
    options.timeouts.stage = spatial::test::generousLimit;
    options.timeouts.convolverPreparation = spatial::test::generousLimit;
    options.assertOnDesignErrors = false;
    return options;
}

bool sameBits (double a, double b)
{
    return std::bit_cast<std::uint64_t> (a) == std::bit_cast<std::uint64_t> (b);
}

// A space unlike the default in every item, quick to compute (Draft, 0.4 s).
SimulationSettings changedSpace()
{
    auto settings = defaultSimulationSettings();
    std::array<AcousticMaterial, faceCount> materials;
    materials.fill (*findPresetMaterial ("brick"));
    materials[faceIndex (Face::floor)] = makeCustomMaterial ("Rug", { 0.1, 0.2, 0.3, 0.4, 0.5, 0.6, 0.7 }, 0.25);
    settings.scene.room = RoomModel ({ 6.5, 5.25, 2.9 }, materials);
    settings.scene.source.positionM = { 1.5, 1.25, 1.2 };
    settings.scene.listener.positionM = { 4.75, 3.5, 1.6 };
    settings.scene.listener.orientation = { 37.5, -12.25 };
    settings.scene.medium = Medium (24.5, 35.0);
    settings.scene = applyPositionConstraints (settings.scene);
    settings.quality = SimulationQuality::draft;
    settings.customRayCount = 6000;
    settings.customMaxReflections = 40;
    settings.receiverRadiusM = 0.35;
    settings.energyThreshold = 1e-6;
    settings.irLengthSeconds = 0.4;
    settings.seed = 12345;
    settings.imageSourceOrder = 2;
    settings.stereoSeparation = 0.6;
    settings.playback = PlaybackMode::speakers;
    return settings;
}

bool sameSpace (const SimulationSettings& a, const SimulationSettings& b)
{
    return sameRayTracingInputs (a, b) && sameImpulseResponseInputs (a, b) && a.quality == b.quality && a.customRayCount == b.customRayCount
        && a.customMaxReflections == b.customMaxReflections && a.playback == b.playback;
}

bool sameRoomView (const RoomViewState& a, const RoomViewState& b)
{
    return a.view == b.view && a.layers == b.layers && sameBits (a.camera.azimuthDegrees, b.camera.azimuthDegrees)
        && sameBits (a.camera.elevationDegrees, b.camera.elevationDegrees) && sameBits (a.camera.zoom, b.camera.zoom);
}

void setParameter (SpatialReverbProcessor& processor, const char* id, float value)
{
    auto* parameter = processor.parameterState().getParameter (id);
    REQUIRE (parameter != nullptr);
    parameter->setValueNotifyingHost (parameter->convertTo0to1 (value));
}

float parameterValue (SpatialReverbProcessor& processor, const char* id)
{
    return processor.parameterState().getRawParameterValue (id)->load();
}

juce::MemoryBlock stateOf (SpatialReverbProcessor& processor)
{
    juce::MemoryBlock state;
    processor.getStateInformation (state);
    return state;
}

void load (SpatialReverbProcessor& processor, const juce::MemoryBlock& state)
{
    processor.setStateInformation (state.getData(), static_cast<int> (state.getSize()));
}

juce::MemoryBlock binaryOf (const juce::XmlElement& xml)
{
    juce::MemoryBlock data;
    juce::AudioProcessor::copyXmlToBinary (xml, data);
    return data;
}

std::unique_ptr<juce::XmlElement> xmlOf (const juce::MemoryBlock& state)
{
    return juce::AudioProcessor::getXmlFromBinary (state.getData(), static_cast<int> (state.getSize()));
}

// An offline render of an impulse at the first sample (the host's render):
// prepareToPlay waits for the IR of the processor's space.
juce::AudioBuffer<float> renderImpulse (SpatialReverbProcessor& processor, int numSamples)
{
    processor.setRateAndBufferSizeDetails (rateHz, blockSize);
    processor.setNonRealtime (true);
    processor.prepareToPlay (rateHz, blockSize);
    REQUIRE (processor.lastWaitResult() == SimulationManager::WaitResult::ready);

    juce::AudioBuffer<float> output (2, numSamples);
    juce::AudioBuffer<float> block (2, blockSize);
    juce::MidiBuffer midi;
    for (auto position = 0; position < numSamples; position += blockSize)
    {
        block.clear();
        if (position == 0)
        {
            block.setSample (0, 0, 1.0f);
            block.setSample (1, 0, 1.0f);
        }
        processor.processBlock (block, midi);
        for (auto channel = 0; channel < 2; ++channel)
            output.copyFrom (channel, position, block, channel, 0, std::min (blockSize, numSamples - position));
    }
    processor.releaseResources();
    return output;
}

bool sameSamples (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
{
    if (a.getNumChannels() != b.getNumChannels() || a.getNumSamples() != b.getNumSamples())
        return false;
    for (auto channel = 0; channel < a.getNumChannels(); ++channel)
        for (auto i = 0; i < a.getNumSamples(); ++i)
            if (std::bit_cast<std::uint32_t> (a.getSample (channel, i)) != std::bit_cast<std::uint32_t> (b.getSample (channel, i)))
                return false;
    return true;
}

void runMessageLoop (std::chrono::milliseconds duration)
{
    juce::MessageManager::getInstance()->runDispatchLoopUntil (static_cast<int> (duration.count()));
}

const SpacePreset& factoryPreset (const char* name)
{
    for (const auto& preset : PresetManager::factoryPresets())
        if (preset.name == name)
            return preset;
    FAIL ("no factory preset " << name);
    return PresetManager::factoryPresets().front();
}

} // namespace

TEST_CASE ("A new instance starts with factory preset Studio Live Room, not modified", "[plugin][state][preset]")
{
    SpatialReverbProcessor processor (testOptions());
    CHECK (processor.presetName() == "Studio Live Room");
    CHECK_FALSE (processor.isPresetModified());
    CHECK (sameSpace (processor.spaceSettings(), defaultSimulationSettings()));
    CHECK (sameRoomView (processor.roomViewState(), RoomViewState {}));
    // Host programs stay at one (requirements.md 6.3).
    CHECK (processor.getNumPrograms() == 1);
}

TEST_CASE ("The state restores the parameters, the space, the preset and the room view; the IR and the output are the same", "[plugin][state]")
{
    SpatialReverbProcessor first (testOptions());
    setParameter (first, ids::mix, 100.0f);
    setParameter (first, ids::preDelay, 35.0f);
    setParameter (first, ids::lateLevel, -3.5f);
    first.loadPreset (factoryPreset ("Concrete Garage"));
    first.setSpaceSettingsNow (changedSpace());
    const RoomViewState view { RoomView::top, { false, true, true }, { 75.0, 40.0, 1.75 } };
    first.setRoomViewState (view);
    REQUIRE (first.isPresetModified());

    const auto state = stateOf (first);
    SpatialReverbProcessor second (testOptions());
    load (second, state);

    CHECK (sameSpace (second.spaceSettings(), first.spaceSettings()));
    CHECK (sameBits (second.spaceSettings().stereoSeparation, 0.6));
    CHECK (second.presetName() == "Concrete Garage");
    CHECK (second.presetFileName().isEmpty());
    CHECK (second.isPresetModified());
    CHECK (sameRoomView (second.roomViewState(), view));
    for (const auto* id : { ids::mix, ids::preDelay, ids::lateLevel })
        CHECK (std::bit_cast<std::uint32_t> (parameterValue (second, id)) == std::bit_cast<std::uint32_t> (parameterValue (first, id)));
    // Saving the restored instance gives the same state again.
    CHECK (stateOf (second) == state);

    // The restored space is requested at once, and gives the same output.
    const auto requested = second.simulation().settings();
    REQUIRE (requested.has_value());
    CHECK (sameSpace (*requested, first.spaceSettings()));
    const auto numSamples = static_cast<int> (0.5 * rateHz);
    const auto firstOutput = renderImpulse (first, numSamples);
    const auto secondOutput = renderImpulse (second, numSamples);
    CHECK (firstOutput.getMagnitude (0, 0, numSamples) > 0.0f);
    CHECK (sameSamples (firstOutput, secondOutput));
}

TEST_CASE ("The state holds the space as JSON inside versioned XML", "[plugin][state]")
{
    SpatialReverbProcessor processor (testOptions());
    processor.setSpaceSettingsNow (changedSpace());
    const auto xml = xmlOf (stateOf (processor));
    REQUIRE (xml != nullptr);
    CHECK (xml->hasTagName ("SpatialReverbState"));
    CHECK (xml->getIntAttribute ("version") == 1);
    CHECK (xml->getChildByName ("Parameters") != nullptr);
    const auto* space = xml->getChildByName ("Space");
    REQUIRE (space != nullptr);
    CHECK (space->getAllSubText().contains ("\"format\": \"spatial-reverb-space-settings\""));
    CHECK (xml->getChildByName ("Preset") != nullptr);
    CHECK (xml->getChildByName ("RoomView") != nullptr);
}

TEST_CASE ("A state of Steps 6-8 (the parameters alone) restores the parameters and the default space", "[plugin][state]")
{
    SpatialReverbProcessor old (testOptions());
    setParameter (old, ids::mix, 55.0f);
    // What getStateInformation wrote up to Step 8.
    const auto oldXml = old.parameterState().copyState().createXml();
    REQUIRE (oldXml != nullptr);

    SpatialReverbProcessor processor (testOptions());
    processor.loadPreset (factoryPreset ("Gymnasium"));
    processor.setSpaceSettingsNow (changedSpace());
    processor.setRoomViewState ({ RoomView::side, { true, false, true }, { 10.0, 10.0, 2.0 } });
    load (processor, binaryOf (*oldXml));

    CHECK (std::abs (parameterValue (processor, ids::mix) - 55.0f) < 0.01f);
    CHECK (sameSpace (processor.spaceSettings(), defaultSimulationSettings()));
    CHECK (processor.presetName() == "Studio Live Room");
    CHECK_FALSE (processor.isPresetModified());
    CHECK (sameRoomView (processor.roomViewState(), RoomViewState {}));
}

// LF-Step 7c: the room view's field layer is saved with the other layers
// (attribute "field"); a state saved before it has no such attribute and
// keeps the layer off. The field's choices (the kind, the frequency, the
// playback and the time) are kept for the session only, never saved
// (the owner's decision, 2026-12-08).
TEST_CASE ("The room view's field layer is saved in the state, the field's choices are not", "[plugin][state][field]")
{
    SpatialReverbProcessor first (testOptions());
    const RoomViewState view { RoomView::front, { true, false, false, true }, { 30.0, 20.0, 1.25 } };
    first.setRoomViewState (view);
    const auto withDefaultChoices = stateOf (first);
    first.setWaveFieldView ({ WaveFieldKind::time, 63.0, true, 17 });
    const auto state = stateOf (first);
    CHECK (state == withDefaultChoices);

    const auto xml = xmlOf (state);
    REQUIRE (xml != nullptr);
    const auto* element = xml->getChildByName ("RoomView");
    REQUIRE (element != nullptr);
    CHECK (element->getBoolAttribute ("field", false));

    SpatialReverbProcessor second (testOptions());
    load (second, state);
    CHECK (sameRoomView (second.roomViewState(), view));
    CHECK (second.waveFieldView() == WaveFieldViewState {});

    // A state written before LF-Step 7c: the other layers as saved, the
    // field off.
    auto older = xmlOf (state);
    REQUIRE (older != nullptr);
    older->getChildByName ("RoomView")->removeAttribute ("field");
    SpatialReverbProcessor third (testOptions());
    third.setRoomViewState ({ RoomView::top, { true, true, true, true }, {} });
    load (third, binaryOf (*older));
    CHECK (sameRoomView (third.roomViewState(), { RoomView::front, { true, false, false, false }, view.camera }));
}

TEST_CASE ("A newer state is read as far as its items are known", "[plugin][state]")
{
    SpatialReverbProcessor first (testOptions());
    setParameter (first, ids::mix, 70.0f);
    first.setSpaceSettingsNow (changedSpace());
    auto xml = xmlOf (stateOf (first));
    REQUIRE (xml != nullptr);
    xml->setAttribute ("version", 2);
    xml->createNewChildElement ("SomethingNew")->setAttribute ("value", 3);
    auto* space = xml->getChildByName ("Space");
    REQUIRE (space != nullptr);
    auto text = space->getAllSubText().replace ("\"version\": 1,", "\"version\": 2,\n  \"newItem\": [1, 2],");
    space->deleteAllChildElements();
    space->addTextElement (text);

    SpatialReverbProcessor second (testOptions());
    load (second, binaryOf (*xml));
    CHECK (std::abs (parameterValue (second, ids::mix) - 70.0f) < 0.01f);
    CHECK (sameSpace (second.spaceSettings(), first.spaceSettings()));
}

TEST_CASE ("A broken state changes what it can and keeps the rest valid", "[plugin][state]")
{
    SpatialReverbProcessor first (testOptions());
    setParameter (first, ids::mix, 44.0f);
    first.setSpaceSettingsNow (changedSpace());
    auto xml = xmlOf (stateOf (first));
    REQUIRE (xml != nullptr);

    SECTION ("A space that is not JSON: the parameters and the default space")
    {
        auto* space = xml->getChildByName ("Space");
        REQUIRE (space != nullptr);
        space->deleteAllChildElements();
        space->addTextElement ("{ broken");
        SpatialReverbProcessor second (testOptions());
        second.setSpaceSettingsNow (changedSpace());
        load (second, binaryOf (*xml));
        CHECK (std::abs (parameterValue (second, ids::mix) - 44.0f) < 0.01f);
        CHECK (sameSpace (second.spaceSettings(), defaultSimulationSettings()));
        CHECK (second.presetName() == "Studio Live Room");
    }
    SECTION ("Values out of range and a bad room view are put inside their ranges")
    {
        auto* space = xml->getChildByName ("Space");
        REQUIRE (space != nullptr);
        auto text = space->getAllSubText().replace ("\"widthM\": 6.5", "\"widthM\": 1e9").replace ("\"seed\": 12345", "\"seed\": -77");
        space->deleteAllChildElements();
        space->addTextElement (text);
        auto* view = xml->getChildByName ("RoomView");
        REQUIRE (view != nullptr);
        view->setAttribute ("view", "upside-down");
        view->setAttribute ("zoom", "1e300");
        view->setAttribute ("elevationDegrees", "nan");
        SpatialReverbProcessor second (testOptions());
        load (second, binaryOf (*xml));
        CHECK (sameBits (second.spaceSettings().scene.room.dimensions().widthM, RoomModel::maxWidthM));
        CHECK (second.spaceSettings().seed == 0);
        CHECK (second.roomViewState().view == RoomView::perspective);
        CHECK (sameRoomView (second.roomViewState(), { RoomView::perspective, second.roomViewState().layers, second.roomViewState().camera.limited() }));
        CHECK (std::isfinite (second.roomViewState().camera.elevationDegrees));
    }
    SECTION ("A user preset's file name with a path in it is dropped (the name stays)")
    {
        auto* preset = xml->getChildByName ("Preset");
        REQUIRE (preset != nullptr);
        preset->setAttribute ("name", "Mine");
        SpatialReverbProcessor second (testOptions());
        for (const auto* file : { "../../elsewhere.json", "sub/Mine.json", "..\\Mine.json", ".." })
        {
            CAPTURE (file);
            preset->setAttribute ("file", file);
            load (second, binaryOf (*xml));
            CHECK (second.presetName() == "Mine");
            CHECK (second.presetFileName().isEmpty());
        }
        preset->setAttribute ("file", "Mine.json");
        load (second, binaryOf (*xml));
        CHECK (second.presetFileName() == "Mine.json");
    }
    SECTION ("Data of another plug-in, or no XML at all, changes nothing")
    {
        SpatialReverbProcessor second (testOptions());
        second.setSpaceSettingsNow (changedSpace());
        const auto before = stateOf (second);
        load (second, binaryOf (juce::XmlElement ("SomeOtherPlugin")));
        const std::vector<char> garbage (100, 'x');
        second.setStateInformation (garbage.data(), static_cast<int> (garbage.size()));
        second.setStateInformation (nullptr, 0);
        CHECK (stateOf (second) == before);
    }
}

TEST_CASE ("Loading a preset replaces the room, positions, air and IR length, and keeps the rest", "[plugin][preset]")
{
    SpatialReverbProcessor processor (testOptions());
    auto settings = changedSpace();
    settings.quality = SimulationQuality::high;
    settings.playback = PlaybackMode::headphones;
    processor.setSpaceSettingsNow (settings);
    const auto requests = processor.simulation().latestRequestedGeneration();

    const auto& preset = factoryPreset ("Concert Hall");
    processor.loadPreset (preset);
    const auto& space = processor.spaceSettings();
    CHECK (sameScene (space.scene, preset.scene));
    CHECK (sameBits (space.irLengthSeconds, preset.irLengthSeconds));
    CHECK (space.quality == SimulationQuality::high);
    CHECK (space.playback == PlaybackMode::headphones);
    CHECK (sameBits (space.stereoSeparation, settings.stereoSeparation));
    CHECK (space.customRayCount == settings.customRayCount);
    CHECK (space.customMaxReflections == settings.customMaxReflections);
    CHECK (sameBits (space.receiverRadiusM, settings.receiverRadiusM));
    CHECK (sameBits (space.energyThreshold, settings.energyThreshold));
    CHECK (space.seed == settings.seed);
    CHECK (space.imageSourceOrder == settings.imageSourceOrder);
    CHECK (processor.presetName() == "Concert Hall");
    CHECK_FALSE (processor.isPresetModified());
    // Requested at once, without the 250 ms of an edit.
    CHECK (processor.simulation().latestRequestedGeneration() > requests);
    CHECK_FALSE (processor.hasPendingSpaceRequest());
    const auto requested = processor.simulation().settings();
    REQUIRE (requested.has_value());
    CHECK (sameSpace (*requested, space));
}

TEST_CASE ("The modified mark follows the preset's part of the space", "[plugin][preset]")
{
    SpatialReverbProcessor processor (testOptions());
    processor.loadPreset (factoryPreset ("Living Room"));
    REQUIRE_FALSE (processor.isPresetModified());
    const auto loaded = processor.spaceSettings();

    // Not part of a preset: the quality and the playback mode.
    auto settings = loaded;
    settings.quality = SimulationQuality::ultra;
    settings.playback = PlaybackMode::headphones;
    processor.editSpaceSettings (settings);
    CHECK_FALSE (processor.isPresetModified());

    settings.scene.medium = Medium (30.0, 50.0);
    processor.editSpaceSettings (settings);
    CHECK (processor.isPresetModified());
    CHECK (processor.savedState().presetModified);

    // Back to the preset's values.
    settings.scene.medium = loaded.scene.medium;
    processor.editSpaceSettings (settings);
    CHECK_FALSE (processor.isPresetModified());

    settings.irLengthSeconds = 3.0;
    processor.editSpaceSettings (settings);
    CHECK (processor.isPresetModified());

    // Saved as a user preset: that is the preset now.
    processor.presetSaved ("Mine", "Mine.json");
    CHECK (processor.presetName() == "Mine");
    CHECK (processor.presetFileName() == "Mine.json");
    CHECK_FALSE (processor.isPresetModified());

    SECTION ("A state saved as modified stays modified, even when edited back")
    {
        settings.irLengthSeconds = 4.0;
        processor.editSpaceSettings (settings);
        REQUIRE (processor.isPresetModified());
        SpatialReverbProcessor second (testOptions());
        load (second, stateOf (processor));
        CHECK (second.isPresetModified());
        settings.irLengthSeconds = 3.0;
        second.editSpaceSettings (settings);
        CHECK (second.isPresetModified());
    }
    SECTION ("A state saved as not modified becomes modified by an edit")
    {
        SpatialReverbProcessor second (testOptions());
        load (second, stateOf (processor));
        CHECK (second.presetName() == "Mine");
        CHECK (second.presetFileName() == "Mine.json");
        CHECK_FALSE (second.isPresetModified());
        settings.irLengthSeconds = 4.0;
        second.editSpaceSettings (settings);
        CHECK (second.isPresetModified());
        settings.irLengthSeconds = 3.0;
        second.editSpaceSettings (settings);
        CHECK_FALSE (second.isPresetModified());
    }
}

TEST_CASE ("A state loaded on another thread is requested at once and taken by the message thread", "[plugin][state][threads]")
{
    SpatialReverbProcessor first (testOptions());
    first.loadPreset (factoryPreset ("Classroom"));
    first.setSpaceSettingsNow (changedSpace());
    first.setRoomViewState ({ RoomView::front, { true, true, true }, {} });
    const auto state = stateOf (first);

    SpatialReverbProcessor processor (testOptions());
    const auto loads = processor.loadCount();

    SECTION ("The message thread takes it at its next turn")
    {
        std::thread host ([&] { load (processor, state); });
        host.join();
        // Requested on the host's thread already.
        const auto requested = processor.simulation().settings();
        REQUIRE (requested.has_value());
        CHECK (sameSpace (*requested, first.spaceSettings()));
        // What a save now gives is the loaded state.
        CHECK (stateOf (processor) == state);
        CHECK (processor.loadCount() == loads);

        runMessageLoop (50ms);
        CHECK (processor.loadCount() == loads + 1);
        CHECK (sameSpace (processor.spaceSettings(), first.spaceSettings()));
        CHECK (processor.presetName() == "Classroom");
        CHECK (processor.isPresetModified());
        CHECK (processor.roomViewState().view == RoomView::front);
        CHECK (stateOf (processor) == state);
    }
    SECTION ("An offline render right after the load uses the loaded space, before the message thread runs")
    {
        std::thread host ([&] { load (processor, state); });
        host.join();
        processor.setRateAndBufferSizeDetails (rateHz, blockSize);
        processor.setNonRealtime (true);
        processor.prepareToPlay (rateHz, blockSize);
        CHECK (processor.lastWaitResult() == SimulationManager::WaitResult::ready);
        const auto offered = processor.simulation().offeredSettings();
        REQUIRE (offered.has_value());
        CHECK (sameImpulseResponseInputs (*offered, first.spaceSettings()));
        CHECK (processor.wetProcessor().convolution().adoptedGeneration() == processor.simulation().latestRequestedGeneration());
    }
    SECTION ("An edit waiting for its timer does not replace the loaded space")
    {
        auto edited = defaultSimulationSettings();
        edited.irLengthSeconds = 1.0;
        processor.editSpaceSettings (edited);
        REQUIRE (processor.hasPendingSpaceRequest());
        std::thread host ([&] { load (processor, state); });
        host.join();
        CHECK_FALSE (processor.hasPendingSpaceRequest());
        runMessageLoop (std::chrono::milliseconds (2 * SpatialReverbProcessor::spaceRequestDelayMilliseconds));
        CHECK (sameSpace (processor.spaceSettings(), first.spaceSettings()));
        const auto requested = processor.simulation().settings();
        REQUIRE (requested.has_value());
        CHECK (sameSpace (*requested, first.spaceSettings()));
    }
}

TEST_CASE ("The state can be saved and loaded on other threads while the message thread edits", "[plugin][state][threads]")
{
    SpatialReverbProcessor source (testOptions());
    source.setSpaceSettingsNow (changedSpace());
    const auto state = stateOf (source);

    SpatialReverbProcessor processor (testOptions());
    std::atomic<bool> stop { false };
    std::atomic<int> saves { 0 };
    std::thread saver ([&] {
        while (! stop.load())
        {
            juce::MemoryBlock data;
            processor.getStateInformation (data);
            const auto xml = xmlOf (data);
            if (xml == nullptr || ! xml->hasTagName ("SpatialReverbState"))
                return;
            saves.fetch_add (1);
        }
    });
    std::thread loader ([&] {
        for (auto index = 0; index < 20 && ! stop.load(); ++index)
        {
            load (processor, state);
            std::this_thread::sleep_for (2ms);
        }
    });

    auto settings = defaultSimulationSettings();
    for (auto index = 0; index < 40; ++index)
    {
        settings.irLengthSeconds = 0.5 + 0.01 * index;
        if (index % 3 == 0)
            processor.loadPreset (PresetManager::factoryPresets()[static_cast<std::size_t> (index % 9)]);
        else
            processor.editSpaceSettings (settings);
        processor.setRoomViewState ({ RoomView::top, { true, index % 2 == 0, false }, {} });
        runMessageLoop (2ms);
    }
    loader.join();
    stop.store (true);
    saver.join();
    CHECK (saves.load() > 0);

    // After the last load is taken, the instance is the loaded state.
    load (processor, state);
    runMessageLoop (20ms);
    CHECK (sameSpace (processor.spaceSettings(), source.spaceSettings()));
}

TEST_CASE ("100 instances can be created, loaded and destroyed, also with a load not yet taken", "[plugin][state][lifecycle]")
{
    SpatialReverbProcessor source (testOptions());
    source.setSpaceSettingsNow (changedSpace());
    const auto state = stateOf (source);

    const auto started = Clock::now();
    for (auto iteration = 0; iteration < 100; ++iteration)
    {
        auto processor = std::make_unique<SpatialReverbProcessor> (testOptions());
        if (iteration % 2 == 0)
        {
            // Loaded on the host's thread: the message thread has not taken
            // it when the instance is destroyed.
            std::thread host ([&] { load (*processor, state); });
            host.join();
        }
        else
        {
            load (*processor, state);
        }
        processor.reset();
    }
    // The updates of the destroyed instances must not run.
    runMessageLoop (20ms);
    CHECK (Clock::now() - started < spatial::test::generousLimit);
}
