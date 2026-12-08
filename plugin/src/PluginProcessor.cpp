#include "PluginProcessor.h"

#include "PluginEditor.h"

#include <algorithm>
#include <cmath>
#include <memory>

namespace spatial::plugin
{

namespace
{
std::unique_ptr<juce::AudioParameterFloat> makeFloat (const char* id, const char* name, juce::NormalisableRange<float> range, float defaultValue,
                                                      const char* unit)
{
    return std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { id, 1 }, name, range, defaultValue,
                                                        juce::AudioParameterFloatAttributes().withLabel (unit));
}

juce::NormalisableRange<float> logarithmicRange (float lowHz, float highHz)
{
    juce::NormalisableRange<float> range (lowHz, highHz, 0.1f);
    range.setSkewForCentre (std::sqrt (lowHz * highHz));
    return range;
}
} // namespace

juce::AudioProcessorValueTreeState::ParameterLayout SpatialReverbProcessor::createParameterLayout()
{
    // Ranges from docs/dsp-design.md 5; defaults chosen in Step 6.
    juce::AudioProcessorValueTreeState::ParameterLayout layout;
    layout.add (makeFloat (parameterIds::mix, "Mix", { 0.0f, 100.0f, 0.1f }, 30.0f, "%"));
    layout.add (makeFloat (parameterIds::inputGain, "Input Gain", { -24.0f, 24.0f, 0.1f }, 0.0f, "dB"));
    layout.add (makeFloat (parameterIds::outputGain, "Output Gain", { -24.0f, 24.0f, 0.1f }, 0.0f, "dB"));
    layout.add (makeFloat (parameterIds::preDelay, "Pre-Delay", { 0.0f, 500.0f, 0.1f }, 0.0f, "ms"));
    layout.add (makeFloat (parameterIds::earlyLevel, "Early Reflections Level", { -60.0f, 12.0f, 0.1f }, 0.0f, "dB"));
    layout.add (makeFloat (parameterIds::lateLevel, "Late Reverb Level", { -60.0f, 12.0f, 0.1f }, 0.0f, "dB"));
    layout.add (makeFloat (parameterIds::lowCut, "Low Cut", logarithmicRange (20.0f, 1000.0f), 20.0f, "Hz"));
    layout.add (makeFloat (parameterIds::highCut, "High Cut", logarithmicRange (1000.0f, 20000.0f), 20000.0f, "Hz"));
    layout.add (makeFloat (parameterIds::stereoWidth, "Stereo Width", { 0.0f, 200.0f, 0.1f }, 100.0f, "%"));
    layout.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { parameterIds::bypass, 1 }, "Bypass", false));
    layout.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { parameterIds::wetSolo, 1 }, "Wet Solo", false));
    return layout;
}

SpatialReverbProcessor::SpatialReverbProcessor()
    : SpatialReverbProcessor (SimulationManager::Options {})
{
}

SpatialReverbProcessor::SpatialReverbProcessor (SimulationManager::Options simulationOptions)
    : AudioProcessor (BusesProperties()
                          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      parameters (*this, nullptr, "Parameters", createParameterLayout()),
      simulationManager (wet.convolution(), std::move (simulationOptions))
{
    raw.mix = parameters.getRawParameterValue (parameterIds::mix);
    raw.inputGain = parameters.getRawParameterValue (parameterIds::inputGain);
    raw.outputGain = parameters.getRawParameterValue (parameterIds::outputGain);
    raw.preDelay = parameters.getRawParameterValue (parameterIds::preDelay);
    raw.earlyLevel = parameters.getRawParameterValue (parameterIds::earlyLevel);
    raw.lateLevel = parameters.getRawParameterValue (parameterIds::lateLevel);
    raw.lowCut = parameters.getRawParameterValue (parameterIds::lowCut);
    raw.highCut = parameters.getRawParameterValue (parameterIds::highCut);
    raw.stereoWidth = parameters.getRawParameterValue (parameterIds::stereoWidth);
    raw.bypass = parameters.getRawParameterValue (parameterIds::bypass);
    raw.wetSolo = parameters.getRawParameterValue (parameterIds::wetSolo);

    // Stage 1 of the offline wait (docs/threading-model.md 5): the ray
    // tracing starts before the sample rate is known.
    requestSpace();
    // The default room is the factory preset "Studio Live Room".
    presetBaseline = space;
    updateSavedState();
}

void SpatialReverbProcessor::requestSpace()
{
    requestTimer.stopTimer();
    const std::scoped_lock lock (spaceRequestMutex);
    waitingEdit.reset();
    spaceEditWaiting.store (false);
    irLengthSeconds.store (space.irLengthSeconds);
    simulationManager.setSettings (space);
    ++spaceRequests;
}

void SpatialReverbProcessor::requestWaitingEditForOfflineRender()
{
    if (! spaceEditWaiting.load())
        return;
    const std::scoped_lock lock (spaceRequestMutex);
    if (waitingEdit)
    {
        irLengthSeconds.store (waitingEdit->irLengthSeconds);
        simulationManager.setSettings (*waitingEdit);
        waitingEdit.reset();
        ++spaceRequests;
    }
    spaceEditWaiting.store (false);
}

void SpatialReverbProcessor::requestDrag()
{
    lastDragRequest = std::chrono::steady_clock::now();
    dragRequestWaiting = false;
    // Under the lock, like every request of the space. The edit stays
    // waiting: the chosen quality is requested when the drag ends (or by an
    // offline render).
    const std::scoped_lock lock (spaceRequestMutex);
    simulationManager.setSettings (dragRequestSettings (space, simulationSampleRateHz()), SimulationManager::RequestKind::drag);
    ++spaceRequests;
}

double SpatialReverbProcessor::dragMaxIrLengthSecondsAt (double sampleRateHz) noexcept
{
    if (! (sampleRateHz > dragMaxIrLengthReferenceRateHz))
        return dragMaxIrLengthSeconds;
    return dragMaxIrLengthSeconds * dragMaxIrLengthReferenceRateHz / sampleRateHz;
}

SimulationSettings SpatialReverbProcessor::dragRequestSettings (const SimulationSettings& settings, double sampleRateHz)
{
    auto result = settings;
    result.quality = SimulationQuality::draft;
    result.customRayCount.reset();
    result.customMaxReflections.reset();
    result.irLengthSeconds = std::min (result.irLengthSeconds, dragMaxIrLengthSecondsAt (sampleRateHz));
    // No low band during a drag (docs/wave-acoustics-design.md 11, item 8;
    // owner's decision 2026-12-07): the geometric IR follows the pointer,
    // and the request after the drag switches once to the IR with the low
    // band.
    result.waveAcoustics.enabled = false;
    return result;
}

double SpatialReverbProcessor::simulationSampleRateHz() const
{
    const auto spec = simulationManager.audioSpec();
    return spec ? spec->sampleRateHz : 0.0;
}

void SpatialReverbProcessor::beginSpaceDrag()
{
    dragging = true;
    dragRequestWaiting = false;
    // The first move is requested at once.
    lastDragRequest = {};
}

void SpatialReverbProcessor::dragSpaceSettings (const SimulationSettings& settings)
{
    if (! dragging)
        beginSpaceDrag();
    space = settings;
    {
        const std::scoped_lock lock (spaceRequestMutex);
        waitingEdit = space;
        spaceEditWaiting.store (true);
    }
    updateSavedState();
    const auto now = std::chrono::steady_clock::now();
    lastSpaceEdit = now;
    dragRequestWaiting = true;
    const auto waited = std::chrono::duration_cast<std::chrono::milliseconds> (now - lastDragRequest);
    const auto rest = dragRequestIntervalMilliseconds - static_cast<int> (std::min<std::int64_t> (waited.count(), dragRequestIntervalMilliseconds));
    if (rest <= 0)
    {
        requestTimer.stopTimer();
        requestDrag();
        return;
    }
    // Restarted on every move: it calls back when the interval since the
    // last drag request has passed (also replacing a 250 ms wait of an
    // earlier edit, which the drag's requests now carry).
    requestTimer.startTimer (rest);
}

void SpatialReverbProcessor::endSpaceDrag()
{
    if (! dragging)
        return;
    dragging = false;
    dragRequestWaiting = false;
    requestTimer.stopTimer();
    if (spaceEditWaiting.load())
        requestSpace();
}

void SpatialReverbProcessor::RequestTimer::timerCallback()
{
    // JUCE's timer can call back early: its thread counts down from its own
    // last wake-up, so when that thread runs late, the time before
    // startTimer counts too. Every request waits for its full delay.
    if (owner.dragging)
    {
        if (! owner.dragRequestWaiting)
        {
            stopTimer();
            return;
        }
        const auto sinceRequest = std::chrono::duration_cast<std::chrono::milliseconds> (std::chrono::steady_clock::now() - owner.lastDragRequest);
        const auto restOfInterval = dragRequestIntervalMilliseconds - static_cast<int> (std::min<std::int64_t> (sinceRequest.count(), dragRequestIntervalMilliseconds));
        if (restOfInterval > 0)
        {
            startTimer (restOfInterval);
            return;
        }
        stopTimer();
        owner.requestDrag();
        return;
    }

    const auto waited = std::chrono::duration_cast<std::chrono::milliseconds> (std::chrono::steady_clock::now() - owner.lastSpaceEdit);
    const auto rest = spaceRequestDelayMilliseconds - static_cast<int> (waited.count());
    if (rest > 0)
    {
        startTimer (rest);
        return;
    }
    stopTimer();
    // An offline render may have requested the edit already.
    if (owner.spaceEditWaiting.load())
        owner.requestSpace();
}

void SpatialReverbProcessor::editSpaceSettings (const SimulationSettings& settings)
{
    space = settings;
    space.scene = applyPositionConstraints (space.scene);
    {
        const std::scoped_lock lock (spaceRequestMutex);
        waitingEdit = space;
        spaceEditWaiting.store (true);
    }
    updateSavedState();
    // Restarted by every edit: one request after the last edit.
    lastSpaceEdit = std::chrono::steady_clock::now();
    requestTimer.startTimer (spaceRequestDelayMilliseconds);
}

void SpatialReverbProcessor::setSpaceSettingsNow (const SimulationSettings& settings)
{
    space = settings;
    space.scene = applyPositionConstraints (space.scene);
    requestSpace();
    updateSavedState();
}

// ---- The presets and the state ----

bool SpatialReverbProcessor::isPresetModified() const
{
    return currentPresetName.isNotEmpty() && (! presetBaseline || ! samePresetContents (*presetBaseline, space));
}

void SpatialReverbProcessor::loadPreset (const SpacePreset& preset, const juce::String& userFileName)
{
    dragging = false;
    dragRequestWaiting = false;
    space = applyPreset (space, preset);
    space.scene = applyPositionConstraints (space.scene);
    currentPresetName = preset.name;
    currentPresetFileName = userFileName;
    presetBaseline = space;
    requestSpace();
    ++loads;
    updateSavedState();
}

void SpatialReverbProcessor::presetSaved (const juce::String& name, const juce::String& userFileName)
{
    currentPresetName = name;
    currentPresetFileName = userFileName;
    presetBaseline = space;
    updateSavedState();
}

void SpatialReverbProcessor::setRoomViewState (const RoomViewState& state)
{
    roomView = state;
    updateSavedState();
}

void SpatialReverbProcessor::updateSavedState()
{
    const std::scoped_lock lock (savedMutex);
    // A state loaded on another thread stays until the message thread takes
    // it (it replaces the space then).
    if (loadedStateWaiting)
        return;
    saved.settings = space;
    saved.presetName = currentPresetName;
    saved.presetFileName = currentPresetFileName;
    saved.presetModified = isPresetModified();
    saved.roomView = roomView;
}

SavedState SpatialReverbProcessor::savedState() const
{
    const std::scoped_lock lock (savedMutex);
    return saved;
}

void SpatialReverbProcessor::loadSavedState (SavedState state)
{
    state.settings.scene = applyPositionConstraints (state.settings.scene);
    {
        // The lock order: spaceRequestMutex, then savedMutex.
        const std::scoped_lock lock (spaceRequestMutex);
        waitingEdit.reset();
        spaceEditWaiting.store (false);
        irLengthSeconds.store (state.settings.irLengthSeconds);
        // At once: an offline render right after the load uses this space
        // (docs/threading-model.md 5).
        simulationManager.setSettings (state.settings);
        ++spaceRequests;

        const std::scoped_lock savedLock (savedMutex);
        saved = std::move (state);
        loadedStateWaiting = true;
        requestsAtLoad = spaceRequests;
    }
    if (juce::MessageManager::existsAndIsCurrentThread())
    {
        loadedStateUpdater.cancelPendingUpdate();
        takeLoadedState();
    }
    else
    {
        loadedStateUpdater.triggerAsyncUpdate();
    }
}

void SpatialReverbProcessor::takeLoadedState()
{
    std::optional<SavedState> state;
    auto askAgain = false;
    {
        const std::scoped_lock lock (spaceRequestMutex);
        const std::scoped_lock savedLock (savedMutex);
        if (! loadedStateWaiting)
            return;
        loadedStateWaiting = false;
        state = saved;
        // The message thread requested something (an edit's timer, a drag)
        // after the load: the loaded space is asked for again. Otherwise the
        // load's own request stands.
        askAgain = spaceRequests != requestsAtLoad;
    }
    requestTimer.stopTimer();
    dragging = false;
    dragRequestWaiting = false;
    space = state->settings;
    currentPresetName = state->presetName;
    currentPresetFileName = state->presetFileName;
    presetBaseline.reset();
    if (! state->presetModified)
        presetBaseline = space;
    roomView = state->roomView;
    ++loads;
    if (askAgain)
        requestSpace();
    updateSavedState();
}

void SpatialReverbProcessor::flushSpaceSettings()
{
    if (spaceEditWaiting.load())
        requestSpace();
}

void SpatialReverbProcessor::cancelWaveSimulation()
{
    simulationManager.cancelWaveSimulation();
}

void SpatialReverbProcessor::recalculateWave()
{
    flushSpaceSettings();
    // Under the lock, like every request of the space, so that an offline
    // render's request keeps its order with it.
    const std::scoped_lock lock (spaceRequestMutex);
    simulationManager.recalculateWave();
    ++spaceRequests;
}

SpatialReverbProcessor::~SpatialReverbProcessor()
{
    // Waits return, the management thread stops before the engine goes.
    simulationManager.shutdown();
}

WetParameters SpatialReverbProcessor::readParameters() const noexcept
{
    WetParameters result;
    result.mixPercent = raw.mix->load();
    result.inputGainDecibels = raw.inputGain->load();
    result.outputGainDecibels = raw.outputGain->load();
    result.preDelayMilliseconds = raw.preDelay->load();
    result.earlyLevelDecibels = raw.earlyLevel->load();
    result.lateLevelDecibels = raw.lateLevel->load();
    result.lowCutHz = raw.lowCut->load();
    result.highCutHz = raw.highCut->load();
    result.stereoWidthPercent = raw.stereoWidth->load();
    result.bypass = raw.bypass->load() >= 0.5f;
    result.wetSolo = raw.wetSolo->load() >= 0.5f;
    return result;
}

void SpatialReverbProcessor::prepareToPlay (double sampleRate, int maximumExpectedSamplesPerBlock)
{
    const auto numInputs = std::max (1, getTotalNumInputChannels());
    const auto numOutputs = std::max (1, getTotalNumOutputChannels());
    const AudioSpec spec { sampleRate, std::max (1, maximumExpectedSamplesPerBlock), numOutputs };

    // An offline render does not wait for the 250 ms after the last edit
    // (the timer needs the message thread, which the host may keep busy).
    if (isNonRealtime())
        requestWaitingEditForOfflineRender();

    wet.prepare (sampleRate, spec.maximumBlockSize, numInputs, numOutputs, readParameters());
    wetMutedWhileAdopted.reset();
    wetMutedForDisplay.store (false, std::memory_order_relaxed);

    // Other audio settings: the IR is made again (docs/dsp-design.md 7).
    if (! preparedSpec || ! (*preparedSpec == spec))
    {
        simulationManager.setAudioSpec (spec);
        preparedSpec = spec;
    }
    else
    {
        simulationManager.resumeWaits();
    }

    setLatencySamples (wet.latencySamples());

    // Stage 2 of the offline wait: outside the audio callback.
    if (isNonRealtime())
        handleWaitResult (simulationManager.waitForImpulseResponse());
}

void SpatialReverbProcessor::releaseResources()
{
    // A wait in progress returns (docs/threading-model.md 5).
    simulationManager.interruptWaits();
}

bool SpatialReverbProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto input = layouts.getMainInputChannelSet();
    const auto output = layouts.getMainOutputChannelSet();

    const auto mono = juce::AudioChannelSet::mono();
    const auto stereo = juce::AudioChannelSet::stereo();

    return (input == mono && output == mono)
        || (input == mono && output == stereo)
        || (input == stereo && output == stereo);
}

void SpatialReverbProcessor::handleWaitResult (SimulationManager::WaitResult result) noexcept
{
    using WaitResult = SimulationManager::WaitResult;
    lastWait.store (static_cast<int> (result));
    switch (result)
    {
        case WaitResult::ready:
            wetMutedWhileAdopted.reset();
            wetMutedForDisplay.store (false, std::memory_order_relaxed);
            break;
        case WaitResult::failed:
        case WaitResult::noRequest:
        case WaitResult::stalled:
            // Wet stays silent until the next IR (docs/threading-model.md 5,
            // "失敗したとき").
            wetMutedWhileAdopted = wet.convolution().adoptedGeneration();
            wetMutedForDisplay.store (true, std::memory_order_relaxed);
            break;
        case WaitResult::interrupted:
        case WaitResult::shuttingDown:
            break;
    }
}

std::optional<SimulationManager::WaitResult> SpatialReverbProcessor::lastWaitResult() const noexcept
{
    const auto value = lastWait.load();
    if (value < 0)
        return std::nullopt;
    return static_cast<SimulationManager::WaitResult> (value);
}

void SpatialReverbProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused (midiMessages);
    const juce::ScopedNoDenormals noDenormals;

    // Stage 3 of the offline wait: the only wait allowed in processBlock,
    // and only when rendering offline (CLAUDE.md, docs/threading-model.md 5).
    // An edit still waiting for its request is requested first, so the
    // render uses the settings the editor shows.
    if (isNonRealtime())
    {
        requestWaitingEditForOfflineRender();
        if (! simulationManager.impulseResponseIsCurrent())
            handleWaitResult (simulationManager.waitForImpulseResponse());
    }

    if (wetMutedWhileAdopted && wet.convolution().adoptedGeneration() != *wetMutedWhileAdopted)
        wetMutedWhileAdopted.reset();
    wetMutedForDisplay.store (wetMutedWhileAdopted.has_value(), std::memory_order_relaxed);

    // The buffer is processed in place: the input channels hold the input,
    // and the processor writes every output channel.
    wet.process (buffer.getArrayOfWritePointers(), buffer.getNumSamples(), readParameters(), simulationManager.minValidGeneration(),
                 ! wetMutedWhileAdopted.has_value());
}

juce::AudioProcessorEditor* SpatialReverbProcessor::createEditor()
{
    return new SpatialReverbEditor (*this);
}

bool SpatialReverbProcessor::hasEditor() const
{
    return true;
}

const juce::String SpatialReverbProcessor::getName() const
{
    return "Spatial Reverb";
}

bool SpatialReverbProcessor::acceptsMidi() const
{
    return false;
}

bool SpatialReverbProcessor::producesMidi() const
{
    return false;
}

bool SpatialReverbProcessor::isMidiEffect() const
{
    return false;
}

double SpatialReverbProcessor::getTailLengthSeconds() const
{
    return irLengthSeconds.load() + static_cast<double> (raw.preDelay->load()) / 1000.0;
}

juce::AudioProcessorParameter* SpatialReverbProcessor::getBypassParameter() const
{
    return parameters.getParameter (parameterIds::bypass);
}

int SpatialReverbProcessor::getNumPrograms()
{
    return 1;
}

int SpatialReverbProcessor::getCurrentProgram()
{
    return 0;
}

void SpatialReverbProcessor::setCurrentProgram (int index)
{
    juce::ignoreUnused (index);
}

const juce::String SpatialReverbProcessor::getProgramName (int index)
{
    juce::ignoreUnused (index);
    return {};
}

void SpatialReverbProcessor::changeProgramName (int index, const juce::String& newName)
{
    juce::ignoreUnused (index, newName);
}

void SpatialReverbProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    // copyState and savedState take their own locks: any thread.
    if (const auto xml = makeStateXml (parameters.copyState(), savedState()))
        copyXmlToBinary (*xml, destData);
}

void SpatialReverbProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (data == nullptr || sizeInBytes <= 0)
        return;
    const auto xml = getXmlFromBinary (data, sizeInBytes);
    if (xml == nullptr)
        return;
    auto loaded = readStateXml (*xml, parameters.state.getType());
    if (! loaded)
        return;
    if (loaded->parameters)
        parameters.replaceState (*loaded->parameters);
    loadSavedState (std::move (loaded->state));
}

} // namespace spatial::plugin

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new spatial::plugin::SpatialReverbProcessor();
}
