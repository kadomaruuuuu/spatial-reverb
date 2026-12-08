#pragma once

#include "PluginState.h"
#include "PresetManager.h"
#include "SimulationManager.h"
#include "SpaceState.h"
#include "WaveFieldView.h"
#include "WetProcessor.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <optional>

namespace spatial::plugin
{

// The parameter IDs (docs/dsp-design.md 5). Fixed once published.
namespace parameterIds
{
inline constexpr const char* mix = "mix";
inline constexpr const char* inputGain = "input_gain";
inline constexpr const char* outputGain = "output_gain";
inline constexpr const char* preDelay = "pre_delay";
inline constexpr const char* earlyLevel = "early_level";
inline constexpr const char* lateLevel = "late_level";
inline constexpr const char* lowCut = "low_cut";
inline constexpr const char* highCut = "high_cut";
inline constexpr const char* stereoWidth = "stereo_width";
inline constexpr const char* bypass = "bypass";
inline constexpr const char* wetSolo = "wet_solo";
} // namespace parameterIds

// The reverb with the 11 DSP parameters (Step 6), the space the editor
// edits (Step 7) and the presets and the state (Step 9). The space starts as
// room 03 of the listening set (defaultSimulationSettings, the factory
// preset "Studio Live Room").
//
// Supported bus layouts (docs/dsp-design.md section 2):
//   mono in -> mono out, mono in -> stereo out, stereo in -> stereo out.
class SpatialReverbProcessor final : public juce::AudioProcessor
{
public:
    SpatialReverbProcessor();
    // For tests: the simulation's time limits, stage hooks and pool.
    explicit SpatialReverbProcessor (SimulationManager::Options simulationOptions);
    ~SpatialReverbProcessor() override;

    void prepareToPlay (double sampleRate, int maximumExpectedSamplesPerBlock) override;
    void releaseResources() override;

    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;

    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;
    using juce::AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override;

    const juce::String getName() const override;
    bool acceptsMidi() const override;
    bool producesMidi() const override;
    bool isMidiEffect() const override;
    // The IR length plus the pre-delay.
    double getTailLengthSeconds() const override;

    // The Bypass parameter is the host's bypass (docs/dsp-design.md 1).
    juce::AudioProcessorParameter* getBypassParameter() const override;

    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram (int index) override;
    const juce::String getProgramName (int index) override;
    void changeProgramName (int index, const juce::String& newName) override;

    // The state (PluginState.h, docs/architecture.md 5.2). Both may be
    // called on any thread. A loaded space is requested at once.
    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    [[nodiscard]] static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

    juce::AudioProcessorValueTreeState& parameterState() noexcept { return parameters; }
    SimulationManager& simulation() noexcept { return simulationManager; }
    WetProcessor& wetProcessor() noexcept { return wet; }

    // The last offline wait's result (for tests and the status display).
    [[nodiscard]] std::optional<SimulationManager::WaitResult> lastWaitResult() const noexcept;
    // True while the Wet is silent after a failed offline wait (any thread).
    [[nodiscard]] bool isWetMutedAfterFailedWait() const noexcept { return wetMutedForDisplay.load (std::memory_order_relaxed); }

    // ---- The space (the message thread, docs/threading-model.md 2) ----

    // The delay from the last edit of the space panel to its request.
    static constexpr int spaceRequestDelayMilliseconds = 250;

    // The settings the editor shows: the last ones edited, requested or not.
    [[nodiscard]] const SimulationSettings& spaceSettings() const noexcept { return space; }
    // An edit of the space or detail panel: kept at once, requested
    // spaceRequestDelayMilliseconds after the last edit, with the chosen
    // quality. The positions are put inside the constraints first
    // (acoustic-model.md 1.1).
    void editSpaceSettings (const SimulationSettings& settings);
    // A choice in the header (quality, playback mode): requested at once,
    // together with an edit that is still waiting.
    void setSpaceSettingsNow (const SimulationSettings& settings);
    // Requests a waiting edit now.
    void flushSpaceSettings();
    // True while an edit waits for its request (any thread). Also true
    // during a drag: its last position still waits for the chosen quality.
    [[nodiscard]] bool hasPendingSpaceRequest() const noexcept { return spaceEditWaiting.load(); }

    // ---- The low band's Cancel and Recalculate (the message thread; LF-Step 7) ----

    // Gives up the low band being computed (SimulationManager::cancelWaveSimulation).
    void cancelWaveSimulation();
    // Requests an edit that is still waiting, then has the manager compute
    // the low band of the space again (SimulationManager::recalculateWave).
    void recalculateWave();

    // ---- A drag in the room view (the message thread, docs/threading-model.md 2) ----

    // While a drag moves the source or the listener, the position is
    // requested as a drag request at most every this many milliseconds.
    static constexpr int dragRequestIntervalMilliseconds = 30;
    // A drag request's IR is at most this long at 48 kHz and below (the
    // owner's decision in Step 8, 2026-12-04; development-plan.md 4, risks 7
    // and 15). Above 48 kHz it is at most as many samples as that at 48 kHz:
    // 1 s at 96 kHz (the owner's decision in Step 10, 2026-12-04;
    // development-plan.md 3.11).
    static constexpr double dragMaxIrLengthSeconds = 2.0;
    static constexpr double dragMaxIrLengthReferenceRateHz = 48000.0;
    // The longest IR of a drag request at a sample rate; dragMaxIrLengthSeconds
    // when the rate is not known yet (0, before prepareToPlay).
    [[nodiscard]] static double dragMaxIrLengthSecondsAt (double sampleRateHz) noexcept;
    // What a drag request computes: Draft quality with its own rays and
    // reflections (custom counts do not apply), the IR at most
    // dragMaxIrLengthSecondsAt (sampleRateHz) long, no low band (LF-Step 6).
    // Everything else as in the settings.
    [[nodiscard]] static SimulationSettings dragRequestSettings (const SimulationSettings& settings, double sampleRateHz);

    void beginSpaceDrag();
    // A position moved by the drag, already inside the constraints
    // (applyDragConstraints): kept at once, and requested as a drag request
    // (SimulationManager::RequestKind::drag) now or when
    // dragRequestIntervalMilliseconds have passed since the last one.
    void dragSpaceSettings (const SimulationSettings& settings);
    // The pointer went up: the last position is requested at once with the
    // chosen quality (no 250 ms delay), if the drag moved anything.
    void endSpaceDrag();
    [[nodiscard]] bool isDraggingSpace() const noexcept { return dragging; }
    // The settings the space is computed with now, or once its edit is
    // requested: during a drag the drag request's (dragRequestSettings),
    // else the space settings. The room view compares its paths with them.
    [[nodiscard]] SimulationSettings requestedSpaceSettings() const { return dragging ? dragRequestSettings (space, simulationSampleRateHz()) : space; }
    // The sample rate the IRs are made for (the simulation manager's audio
    // settings), or 0 before prepareToPlay.
    [[nodiscard]] double simulationSampleRateHz() const;

    // ---- The presets and the state (the message thread unless noted) ----

    [[nodiscard]] PresetManager& presets() noexcept { return presetManager; }

    // The last preset loaded (empty: none), and whether the space differs
    // from it since (samePresetContents).
    [[nodiscard]] const juce::String& presetName() const noexcept { return currentPresetName; }
    // For a user preset, the name of its file in the user's folder; empty for
    // a factory preset (or none). A user preset may have a factory preset's
    // name, and two files may hold presets of the same name: the menu and
    // ◀ ▶ tell them apart by the file.
    [[nodiscard]] const juce::String& presetFileName() const noexcept { return currentPresetFileName; }
    [[nodiscard]] bool isPresetModified() const;
    // Replaces the preset's part of the space (applyPreset) and requests it
    // at once. The quality, the playback mode and the details stay.
    // `userFileName`: the user preset's file name (empty: a factory preset).
    void loadPreset (const SpacePreset& preset, const juce::String& userFileName = {});
    // The space was saved as a user preset of this name, in the file of this
    // name: it is now the one loaded.
    void presetSaved (const juce::String& name, const juce::String& userFileName);

    [[nodiscard]] const RoomViewState& roomViewState() const noexcept { return roomView; }
    void setRoomViewState (const RoomViewState& state);

    // The choices of the low band's field (LF-Step 7c, WaveFieldView.h):
    // kept for the session while the editor is closed, never saved (the
    // owner's decision, 2026-12-08). Message thread.
    [[nodiscard]] const WaveFieldViewState& waveFieldView() const noexcept { return fieldView; }
    void setWaveFieldView (const WaveFieldViewState& state) { fieldView = state; }

    // Counts the loads of a state or a preset; the editor then reads the
    // space and the room view state again.
    [[nodiscard]] std::uint64_t loadCount() const noexcept { return loads; }

    // What getStateInformation saves besides the parameters (any thread).
    [[nodiscard]] SavedState savedState() const;

private:
    [[nodiscard]] WetParameters readParameters() const noexcept;
    void handleWaitResult (SimulationManager::WaitResult result) noexcept;

    // Requests `space` (the message thread).
    void requestSpace();
    // Copies what getStateInformation saves (the message thread, after every
    // change of the space, the preset or the room view).
    void updateSavedState();
    // A loaded state: requested at once, on the calling thread; the message
    // thread then takes it (takeLoadedState).
    void loadSavedState (SavedState state);
    void takeLoadedState();
    // Requests `space` as a drag request (the message thread).
    void requestDrag();
    // Requests an edit that is still waiting, from the thread of an offline
    // render (prepareToPlay or processBlock), so the render uses the
    // settings the editor shows (docs/threading-model.md 5). Takes a lock and
    // copies the settings: never in real time.
    void requestWaitingEditForOfflineRender();

    juce::AudioProcessorValueTreeState parameters;

    struct RawParameters
    {
        std::atomic<float>* mix = nullptr;
        std::atomic<float>* inputGain = nullptr;
        std::atomic<float>* outputGain = nullptr;
        std::atomic<float>* preDelay = nullptr;
        std::atomic<float>* earlyLevel = nullptr;
        std::atomic<float>* lateLevel = nullptr;
        std::atomic<float>* lowCut = nullptr;
        std::atomic<float>* highCut = nullptr;
        std::atomic<float>* stereoWidth = nullptr;
        std::atomic<float>* bypass = nullptr;
        std::atomic<float>* wetSolo = nullptr;
    } raw;

    // Declared before the manager, which uses its convolution engine: the
    // manager stops first.
    WetProcessor wet;
    SimulationManager simulationManager;

    std::atomic<double> irLengthSeconds { 0.0 };
    std::optional<AudioSpec> preparedSpec;

    // Audio side: after a failed offline wait the Wet stays silent while
    // this generation is the adopted one (docs/threading-model.md 5).
    std::optional<std::uint64_t> wetMutedWhileAdopted;
    std::atomic<int> lastWait { -1 };
    std::atomic<bool> wetMutedForDisplay { false };

    // The space (message thread). The timer is declared after the manager,
    // so it stops before the manager does.
    class RequestTimer final : public juce::Timer
    {
    public:
        explicit RequestTimer (SpatialReverbProcessor& ownerIn) : owner (ownerIn) {}
        ~RequestTimer() override { stopTimer(); }
        void timerCallback() override;

    private:
        SpatialReverbProcessor& owner;
    };

    SimulationSettings space = defaultSimulationSettings();
    std::chrono::steady_clock::time_point lastSpaceEdit {};
    // The edit waiting for its request, for an offline render on another
    // thread. Every request of the space is sent under this lock, so requests
    // from the two threads keep their order.
    std::mutex spaceRequestMutex;
    std::optional<SimulationSettings> waitingEdit;
    std::atomic<bool> spaceEditWaiting { false };
    // The drag (message thread).
    bool dragging = false;
    bool dragRequestWaiting = false;
    std::chrono::steady_clock::time_point lastDragRequest {};
    // Counts the requests of the space (under spaceRequestMutex): a loaded
    // state is asked for again when the message thread requested something
    // between its request and takeLoadedState.
    std::uint64_t spaceRequests = 0;
    RequestTimer requestTimer { *this };

    // The presets and the state (message thread).
    PresetManager presetManager;
    juce::String currentPresetName { defaultSpacePresetName };
    juce::String currentPresetFileName;
    // The space when the preset was loaded or saved; empty when the state
    // said it was modified (it then stays modified until the next preset).
    std::optional<SimulationSettings> presetBaseline;
    RoomViewState roomView;
    WaveFieldViewState fieldView;
    std::uint64_t loads = 0;

    // What getStateInformation saves (any thread), and a loaded state that
    // the message thread has not taken yet.
    mutable std::mutex savedMutex;
    SavedState saved = defaultSavedState();
    bool loadedStateWaiting = false;
    std::uint64_t requestsAtLoad = 0;

    class LoadedStateUpdater final : public juce::AsyncUpdater
    {
    public:
        explicit LoadedStateUpdater (SpatialReverbProcessor& ownerIn) : owner (ownerIn) {}
        ~LoadedStateUpdater() override { cancelPendingUpdate(); }
        void handleAsyncUpdate() override { owner.takeLoadedState(); }

    private:
        SpatialReverbProcessor& owner;
    };
    LoadedStateUpdater loadedStateUpdater { *this };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SpatialReverbProcessor)
};

} // namespace spatial::plugin
