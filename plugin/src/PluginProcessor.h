#pragma once

#include "SimulationManager.h"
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

// The reverb with the 11 DSP parameters (Step 6) and the space the editor
// edits (Step 7). The space starts as room 03 of the listening set
// (defaultSimulationSettings); it is not saved with the state until Step 9.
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

    // The parameter values only, as the XML of the parameter tree. The full
    // state (the space, its format version) comes in Step 9
    // (docs/architecture.md 5).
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

    // ---- A drag in the room view (the message thread, docs/threading-model.md 2) ----

    // While a drag moves the source or the listener, the position is
    // requested as a drag request at most every this many milliseconds.
    static constexpr int dragRequestIntervalMilliseconds = 30;
    // A drag request's IR is at most this long (the owner's decision in
    // Step 8, 2026-12-04; development-plan.md 4, risks 7 and 15).
    static constexpr double dragMaxIrLengthSeconds = 2.0;
    // What a drag request computes: Draft quality with its own rays and
    // reflections (custom counts do not apply), the IR at most
    // dragMaxIrLengthSeconds long. Everything else as in the settings.
    [[nodiscard]] static SimulationSettings dragRequestSettings (const SimulationSettings& settings);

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
    [[nodiscard]] SimulationSettings requestedSpaceSettings() const { return dragging ? dragRequestSettings (space) : space; }

private:
    [[nodiscard]] WetParameters readParameters() const noexcept;
    void handleWaitResult (SimulationManager::WaitResult result) noexcept;

    // Requests `space` (the message thread).
    void requestSpace();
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
    RequestTimer requestTimer { *this };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SpatialReverbProcessor)
};

} // namespace spatial::plugin
