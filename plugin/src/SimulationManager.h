#pragma once

// The management of the simulation (docs/threading-model.md): one management
// thread per instance takes the latest request, traces the rays on the shared
// pool, simulates the low band when it is on (LF-Step 6: one simulation at a
// time in the process, WaveSimulationGate), generates the IR, prepares a
// convolution slot and offers it to the audio thread. Generations decide which results may still sound
// (threading-model.md 3); the offline wait (5) lets an offline render wait for
// the IR of the latest request. The interface has no JUCE types.

#include "ConvolutionEngine.h"
#include "DisplayAnalysis.h"
#include "DisplayPaths.h"
#include "RayTracingPool.h"
#include "SimulationSettings.h"
#include "WaveDisplay.h"
#include "WaveSimulationGate.h"

#include <spatial/Hrtf.h>
#include <spatial/WaveAcousticsEngine.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

namespace spatial::plugin
{

class SimulationManager
{
public:
    // What the management thread is doing (docs/threading-model.md 5,
    // "処理段階と生存通知").
    enum class Stage : int
    {
        idle,
        // Between taking a request and its first stage.
        starting,
        rayTracing,
        // The low band (LF-Step 6): waiting for the turn of the process's
        // one simulation (its heartbeat follows the running one), then the
        // simulation itself (with progress). A result from the cache skips
        // both.
        waitingForWaveSimulation,
        waveSimulation,
        // The HRTF (once per sample rate), the image sources and the IR, and
        // the combination with the low band.
        impulseResponse,
        // Waiting until fewer than maxExistingSlots slots exist.
        waitingForSlot,
        convolverPreparation,
        // The display analysis, after the slot has been offered (Step 7).
        analysis
    };

    enum class Status : int
    {
        computing,
        ready,
        error
    };

    // What kind of request (docs/threading-model.md 3, "ドラッグ中の要求"). A
    // drag request (Step 8: the room view while a pointer drags) does not
    // stop a drag request that is being computed: the newer one waits until
    // that one has been offered, so that the sound follows the drag
    // (development-plan.md 4, risk 20). Its IR is not analysed. Any other
    // request stops what is being computed, as before.
    enum class RequestKind : int
    {
        normal,
        drag
    };

    // Why the status is error (shown by the editor, docs/gui-design.md 6).
    enum class ErrorReason : int
    {
        none,
        // The scene breaks the position constraints (acoustic-model.md 1.1);
        // the editor keeps them, so this is a design error.
        sceneRejected,
        rayTracingFailed,
        hrtfUnavailable,
        // NaN or Inf in the IR (docs/dsp-design.md 6).
        impulseResponseNotFinite,
        outOfMemory,
        // Another exception on the management thread.
        unexpectedError,
        // A stage hook made the stage fail (tests).
        stageFailed,
        // The offline wait: the heartbeat stopped (condition d) or nothing
        // was being computed (condition c).
        stalled,
        noRequest
    };

    enum class WaitResult
    {
        // Condition a: the IR of the latest request has been adopted.
        ready,
        // Condition b: the latest request ended in an error.
        failed,
        // Condition c: no request is being worked on and none has produced
        // a result.
        noRequest,
        // Condition d: the heartbeat stopped for longer than the stage's
        // limit.
        stalled,
        // releaseResources was called during the wait.
        interrupted,
        // Condition e.
        shuttingDown
    };

    // The time the heartbeat may stand still per stage (condition d).
    struct Timeouts
    {
        std::chrono::milliseconds stage { 10'000 };
        // One preparation of a juce::dsp::Convolution cannot report
        // progress. Measured in Step 6: at most 0.11 s for a 10 s IR at
        // 96 kHz (docs/performance.md 11.2); 30 s leaves a wide margin for a
        // loaded machine and for 192 kHz.
        std::chrono::milliseconds convolverPreparation { 30'000 };
    };

    // For tests: called on the management thread at the start of each stage
    // except idle and starting. heartbeat reports progress; shouldStop is
    // true when the job must end (a newer request, or shutdown). Returning
    // false makes the stage fail.
    struct StageContext
    {
        std::function<void()> heartbeat;
        std::function<bool()> shouldStop;
    };
    using StageHook = std::function<bool (Stage, const StageContext&)>;

    struct Options
    {
        Timeouts timeouts;
        StageHook stageHook;
        // The pool to trace on; null takes RayTracingPool::shared().
        std::shared_ptr<RayTracingPool> pool;
        // In debug builds condition c asserts (a design error,
        // docs/threading-model.md 5). Tests that cause it on purpose turn it
        // off.
        bool assertOnDesignErrors = true;
        // Tests: called on the management thread at every point where a
        // display analysis may stop (makeDisplayAnalysis's shouldStop).
        std::function<void()> analysisStopPointHook;
        // The low band (LF-Step 6). The gate of the turns; null takes
        // WaveSimulationGate::shared().
        std::shared_ptr<WaveSimulationGate> waveGate;
        // The budget of one simulation (tests make it small).
        WaveFieldBudget waveBudget;
        // The threads of one simulation; 0 takes defaultWaveThreadCount().
        std::size_t waveThreadCount = 0;
        // Tests: called on the management thread with every progress report
        // of a running simulation.
        std::function<void (double)> waveProgressHook;
        // Tests: called on the management thread with the low band of a
        // request (simulated or from the cache) before it is combined with
        // the geometric IR; it may change it (a low band the combination
        // refuses).
        std::function<void (WaveAcousticsLowBand&)> waveLowBandHook;
        // Tests: called on the management thread with the IR of each slot
        // (the hybrid one when the low band is combined) and its request's
        // generation, before the slot is made.
        std::function<void (const ImpulseResponse&, std::uint64_t)> impulseResponseHook;
    };

    // Durations of the last request that produced a slot, in seconds (0 for
    // a stage that was skipped).
    struct Timings
    {
        double rayTracingSeconds = 0.0;
        // The low band: waiting for the turn, and the simulation (or the IR
        // from the cache) after it.
        double waveWaitingSeconds = 0.0;
        double waveSimulationSeconds = 0.0;
        double impulseResponseSeconds = 0.0;
        double convolverPreparationSeconds = 0.0;
        // From the request until the slot was offered.
        double totalSeconds = 0.0;
    };

    // Slots that may exist at once (docs/threading-model.md 4).
    static constexpr int maxExistingSlots = 4;

    // The threads of one low-frequency simulation: half the logical cores,
    // at least 1 and at most 8 (docs/threading-model.md 1; owner's decision
    // 2026-12-07, from docs/wave-acoustics-benchmark.md 10.2).
    [[nodiscard]] static std::size_t defaultWaveThreadCount() noexcept;

    // The host's rate the low band is planned at before the audio settings
    // are known: only the IR made from the simulation depends on it, and
    // that IR is made again from the cache when they come.
    static constexpr double nominalSampleRateHz = 48000.0;

    // Starts the management thread. Nothing is computed until the first
    // setSettings.
    explicit SimulationManager (ConvolutionEngine& engine);
    SimulationManager (ConvolutionEngine& engine, Options options);
    // shutdown().
    ~SimulationManager();

    SimulationManager (const SimulationManager&) = delete;
    SimulationManager& operator= (const SimulationManager&) = delete;

    // ---- Requests (the message thread, or the host's thread in prepareToPlay) ----

    // The space and simulation settings. Without audio settings yet, only
    // the ray tracing runs (stage 1 of the offline wait).
    void setSettings (const SimulationSettings& settings, RequestKind kind = RequestKind::normal);
    // New audio settings (prepareToPlay with another sample rate, block size
    // or channel count): minValid moves past every earlier request, and the
    // IR is made again from the cached ray tracing. Also ends an
    // interruption of the waits.
    void setAudioSpec (const AudioSpec& spec);
    // Ends an interruption of the waits (prepareToPlay with the same audio
    // settings).
    void resumeWaits() noexcept;

    // ---- The low band's Cancel and Recalculate (the message thread; LF-Step 7) ----

    // Gives up the low band of the request being computed: its simulation,
    // or its wait for the turn, stops, and its IR is the geometric one (the
    // report's outcome is cancelled). Later requests with the same
    // low-frequency inputs (sameWaveInputs) do not compute it either, until
    // recalculateWave (for this session: it is not saved). Nothing happens
    // when no request with the low band on is being computed.
    void cancelWaveSimulation();
    // Ends a cancel and requests the latest settings again. The IR is made
    // again also when it is the same as the one offered last, if that one
    // has no low band because of a cancel, the simulation's threads or a
    // failure of the low-frequency IR or the combination.
    void recalculateWave();
    // True when the settings' low band is not computed because of a cancel.
    [[nodiscard]] bool waveCancelledFor (const SimulationSettings& settings) const;
    // Makes a running and every later wait return (releaseResources), until
    // resumeWaits or setAudioSpec.
    void interruptWaits() noexcept;
    // Steps 1 to 3 of docs/threading-model.md 5: waits return, the
    // management thread stops and is joined, the slots it holds and those in
    // the hand-over and the return queue are destroyed. Called by the
    // destructor; audio processing must have stopped.
    void shutdown();

    // Empty before the first setSettings.
    [[nodiscard]] std::optional<SimulationSettings> settings() const;
    [[nodiscard]] std::optional<AudioSpec> audioSpec() const;

    // ---- The audio side (processBlock, or prepareToPlay while audio is stopped) ----

    [[nodiscard]] std::uint64_t minValidGeneration() const noexcept { return minValid.load(); }
    // Condition a without taking the offer.
    [[nodiscard]] bool impulseResponseIsCurrent() const noexcept;
    // The offline wait (docs/threading-model.md 5): every 1 ms takes the
    // offered slot into the engine and checks conditions a to e. Only when
    // the host renders offline.
    [[nodiscard]] WaitResult waitForImpulseResponse();

    // ---- State (any thread) ----

    [[nodiscard]] Stage stage() const noexcept { return currentStage.load(); }
    [[nodiscard]] Status status() const noexcept { return currentStatus.load(); }
    [[nodiscard]] ErrorReason errorReason() const noexcept { return currentErrorReason.load(); }
    // The share of the ray groups traced by the running ray tracing (0 to
    // 1); 1 when the cached result is used.
    [[nodiscard]] double rayTracingProgress() const noexcept
    {
        return static_cast<double> (tracedGroups.load()) / static_cast<double> (RayTracingSettings::groupCount);
    }
    [[nodiscard]] std::uint64_t latestRequestedGeneration() const noexcept { return latestRequested.load(); }
    // True when the latest request is a drag request (RequestKind).
    [[nodiscard]] bool latestRequestIsDrag() const noexcept { return latestIsDrag.load(); }
    [[nodiscard]] std::uint64_t completedGeneration() const noexcept { return completed.load(); }
    [[nodiscard]] std::uint64_t failedGeneration() const noexcept { return failed.load(); }
    [[nodiscard]] int existingSlotCount() const noexcept { return slotCount.load(); }
    [[nodiscard]] int builtSlotCount() const noexcept { return slotsBuilt.load(); }
    [[nodiscard]] int rayTracingCount() const noexcept { return traceRuns.load(); }
    // The low-frequency simulations started (not those the cache gave).
    [[nodiscard]] int waveSimulationCount() const noexcept { return waveRuns.load(); }
    // The share of the running low-frequency simulation done (0 to 1).
    [[nodiscard]] double waveSimulationProgress() const noexcept { return waveFraction.load(); }
    // When the current low-frequency stage (the wait for the turn, or the
    // simulation) began. Stored before the stage, so a thread that reads the
    // stage first sees its own start.
    [[nodiscard]] std::chrono::steady_clock::time_point waveStageStart() const noexcept;
    [[nodiscard]] std::size_t waveThreadCount() const noexcept { return waveEngine.threadCount(); }
    // The budget of one simulation (without allowOverBudget).
    [[nodiscard]] const WaveFieldBudget& waveBudget() const noexcept { return waveEngine.budget(); }
    // The speed of the last simulation in the process that ran to the end
    // (WaveSimulationGate::lastSpeed), in cell updates per second.
    [[nodiscard]] std::optional<double> lastWaveSpeed() const noexcept { return waveGate->lastSpeed(); }
    [[nodiscard]] std::chrono::steady_clock::time_point lastHeartbeat() const noexcept;
    [[nodiscard]] Timings lastTimings() const;
    // The settings of the last slot offered (empty before the first).
    [[nodiscard]] std::optional<SimulationSettings> offeredSettings() const;
    // The generation of the request whose slot was offered last (0 before
    // the first). A request with the same IR offers nothing and keeps it.
    [[nodiscard]] std::uint64_t offeredGeneration() const noexcept { return offeredGenerationValue.load(); }
    // What became of the low band of the last slot offered (the crossover
    // used, the lowering, the cache, the threads, why the IR is the
    // geometric one); empty when its settings had the low band off. For the
    // screen of LF-Step 7.
    [[nodiscard]] std::optional<WaveAcousticsReport> offeredWaveReport() const;
    // Which IR the last slot offered is, when its low band is in it (the
    // audition of LF-Step 7b: the hybrid IR, the geometric IR alone or the
    // low-frequency IR alone); empty when the low band is not in it (off, or
    // the geometric IR for a reason). Kept with offeredWaveReport.
    [[nodiscard]] std::optional<WaveAudition> offeredAudition() const;
    // The generation of the slot the audio thread adopted last (0: none
    // yet): the IR that sounds. Below offeredGeneration while the slot
    // offered last waits to be taken: until the next block, and up to
    // 100 ms more while an earlier slot rings out (ConvolutionEngine::process).
    [[nodiscard]] std::uint64_t soundingGeneration() const noexcept { return engine.adoptedGeneration(); }
    // Which IR sounds (the audition of LF-Step 7b): offeredAudition as it
    // was for the slot of soundingGeneration, so the slot before while the
    // one offered last waits. Empty when the low band is not in that IR
    // and before any slot has been adopted. Kept however many slots are
    // offered while no audio is processed.
    [[nodiscard]] std::optional<WaveAudition> soundingAudition() const;

    // ---- The display analysis (the message thread) ----

    // The analysis of the last IR that was analysed, or null. An analysis is
    // skipped when a newer request is waiting (made later if that request
    // asks for the same IR) and may fail, so it can be older than the IR
    // that sounds; its generation, compared with offeredGeneration, tells.
    [[nodiscard]] std::shared_ptr<const DisplayAnalysis> latestAnalysis() const;
    // Counts the analyses published, for cheap polling.
    [[nodiscard]] std::uint64_t analysisCount() const noexcept { return analysesPublished.load(); }
    // Analyses that threw (for example out of memory). The IR still sounds.
    [[nodiscard]] int failedAnalysisCount() const noexcept { return analysesFailed.load(); }
    // Display analyses stopped part way because a newer request came
    // (docs/threading-model.md 2, Step 10).
    [[nodiscard]] int stoppedAnalysisCount() const noexcept { return analysesStopped.load(); }
    // The low band's display (LF-Step 7) of the last IR with the low band on
    // that was analysed, or null; made with its display analysis, so their
    // generations tell the same.
    [[nodiscard]] std::shared_ptr<const WaveDisplay> latestWaveDisplay() const;
    [[nodiscard]] std::uint64_t waveDisplayCount() const noexcept { return waveDisplaysPublished.load(); }

    // ---- The paths of the room view (the message thread) ----

    // The paths of the last ray tracing (or of the cached one a request
    // used), or null. Published after the ray tracing, before the IR, so
    // also before prepareToPlay; their generation is the request's.
    [[nodiscard]] std::shared_ptr<const DisplayPaths> latestPaths() const;
    // Counts the paths published, for cheap polling.
    [[nodiscard]] std::uint64_t pathsCount() const noexcept { return pathsPublished.load(); }

private:
    struct Request
    {
        std::uint64_t generation = 0;
        SimulationSettings settings;
        std::optional<AudioSpec> spec;
        std::chrono::steady_clock::time_point time;
        RequestKind kind = RequestKind::normal;
    };

    struct TracedResult
    {
        SimulationSettings settings;
        RayTracingSettings rayTracing;
        EnergyHistogram histogram;
        std::vector<RayPath> samplePaths;
    };

    struct OfferedContent
    {
        SimulationSettings settings;
        AudioSpec spec;
        std::uint64_t generation = 0;
        // Kept while the analysis of this IR was skipped for a newer
        // request, or not made for a drag request, so that a request for the
        // same IR can still make it.
        std::shared_ptr<const ImpulseResponse> unanalysed;
        // The paths of this IR's ray tracing: shown again when a request
        // for the same IR comes after other paths were published.
        std::shared_ptr<const DisplayPaths> paths;
        // The low band of this IR, when its settings had it on. A request
        // for the same IR makes it again when the threads of the simulation
        // could not be started (the IR is the geometric one then), or after
        // recalculateWave.
        std::optional<WaveAcousticsReport> wave;
        // What the low band's display is made from, kept with `unanalysed`.
        std::optional<WaveDisplayInputs> unanalysedWave;
    };

    enum class AnalysisOutcome
    {
        published,
        // A newer request was waiting.
        skipped,
        failed
    };

    enum class TraceOutcome
    {
        done,
        cancelled,
        // The scene breaks the position constraints.
        rejected,
        failed
    };

    enum class WaveOutcome
    {
        // The low band (or why it is not there) is in `low`.
        done,
        // A request changed the low band, or shutdown: nothing for this one.
        stopped,
        // A stage hook made the stage fail (tests).
        hookFailed
    };

    void submitLocked();
    void run();
    void process (const Request& request);
    TraceOutcome trace (const SimulationSettings& settings);
    WaveOutcome simulateLowBand (const SimulationScene& scene, const WaveAcousticsPlan& plan, WaveAcousticsLowBand& low, Timings& times);
    bool runHook (Stage stage, const std::function<bool()>& shouldStop);
    void fail (const Request& request, ErrorReason reason);
    AnalysisOutcome analyse (const SimulationSettings& settings, std::uint64_t generation, const ImpulseResponse& response, const AudioSpec& spec,
                             const std::function<bool()>& isStale, const WaveDisplayInputs* wave);
    void finishIdle() noexcept;
    void setStage (Stage stage) noexcept;
    void heartbeat() noexcept;
    void destroy (ConvolutionSlotPtr slot) noexcept;
    void destroyReturnedSlots() noexcept;
    // Publishes the paths of the traced result for the request; null if
    // they could not be made (the sound does not depend on them).
    std::shared_ptr<const DisplayPaths> publishPaths (const Request& request);
    void publish (std::shared_ptr<const DisplayPaths> drawn);
    [[nodiscard]] bool noRequestInProgress (std::uint64_t latest) const noexcept;

    ConvolutionEngine& engine;
    Options options;
    std::shared_ptr<RayTracingPool> pool;

    // Requests: the latest one only (docs/threading-model.md 4).
    mutable std::mutex requestMutex;
    std::condition_variable_any requestReady;
    std::optional<Request> pending;
    std::optional<SimulationSettings> currentSettings;
    std::optional<AudioSpec> currentSpec;
    RequestKind currentKind = RequestKind::normal;
    // The settings and kind of the request being computed (under
    // requestMutex).
    std::optional<SimulationSettings> tracingSettings;
    RequestKind tracingKind = RequestKind::normal;
    std::uint64_t tracingGeneration = 0;
    // True when the latest request is a drag request, and the generation of
    // the latest ordinary request (0: none). Stored before latestRequested,
    // so that a thread that sees the newer number also sees them.
    std::atomic<bool> latestIsDrag { false };
    std::atomic<std::uint64_t> latestNormalRequested { 0 };

    std::atomic<std::uint64_t> latestRequested { 0 };
    std::atomic<std::uint64_t> minValid { 0 };
    std::atomic<std::uint64_t> completed { 0 };
    std::atomic<std::uint64_t> failed { 0 };
    // The generation of the request the management thread took last.
    std::atomic<std::uint64_t> handled { 0 };
    std::atomic<Stage> currentStage { Stage::idle };
    std::atomic<Status> currentStatus { Status::computing };
    std::atomic<ErrorReason> currentErrorReason { ErrorReason::none };
    std::atomic<std::size_t> tracedGroups { 0 };
    std::atomic<std::uint64_t> offeredGenerationValue { 0 };
    std::atomic<std::uint64_t> analysesPublished { 0 };
    std::atomic<int> analysesFailed { 0 };
    std::atomic<int> analysesStopped { 0 };
    std::atomic<std::int64_t> heartbeatNanoseconds { 0 };
    std::atomic<bool> cancelRayTracing { false };
    // Set when a request changes the low band of the one being computed
    // (sameWaveInputs): the simulation, or the wait for its turn, stops. A
    // request that keeps it lets it finish into the cache.
    std::atomic<bool> cancelWave { false };
    std::atomic<int> waveRuns { 0 };
    std::atomic<double> waveFraction { 0.0 };
    std::atomic<std::int64_t> waveStageStartNanoseconds { 0 };
    // The low-frequency inputs the user cancelled (under requestMutex), and
    // the generation from which a request makes an IR again that lacks its
    // low band (recalculateWave).
    std::optional<SimulationSettings> cancelledWave;
    std::atomic<std::uint64_t> waveRetryGeneration { 0 };
    std::atomic<bool> shuttingDown { false };
    std::atomic<bool> waitsInterrupted { false };
    std::atomic<int> slotCount { 0 };
    std::atomic<int> slotsBuilt { 0 };
    std::atomic<int> traceRuns { 0 };

    mutable std::mutex timingsMutex;
    Timings timings;
    std::optional<SimulationSettings> offered;
    std::optional<WaveAcousticsReport> offeredWave;
    std::optional<WaveAudition> offeredAuditionValue;
    // The audition of the slot adopted and of the slots offered after it,
    // oldest first (at most maximumOfferedAuditions: the one adopted and
    // the last ones offered), for soundingAudition. One is added before its
    // slot is offered, so the slot the audio thread adopts has one.
    struct OfferedAudition
    {
        std::uint64_t generation = 0;
        std::optional<WaveAudition> audition;
    };
    static constexpr std::size_t maximumOfferedAuditions = 4;
    std::vector<OfferedAudition> offeredAuditions;

    // The display analysis (docs/threading-model.md 4: a shared_ptr to a
    // const result, swapped under a mutex; the audio thread never touches it).
    mutable std::mutex analysisMutex;
    std::shared_ptr<const DisplayAnalysis> analysis;
    std::shared_ptr<const WaveDisplay> waveDisplay;
    std::atomic<std::uint64_t> waveDisplaysPublished { 0 };

    // The paths of the room view, the same way.
    mutable std::mutex pathsMutex;
    std::shared_ptr<const DisplayPaths> paths;
    std::atomic<std::uint64_t> pathsPublished { 0 };

    // The management thread's own state.
    std::optional<TracedResult> traced;
    std::optional<OfferedContent> lastOffered;
    double hrtfSampleRateHz = 0.0;
    std::shared_ptr<const BinauralHrtf> hrtf;
    // The low band's decisions and its cache (one per instance: 4 results,
    // 32 MiB; docs/wave-acoustics-design.md 7).
    std::shared_ptr<WaveSimulationGate> waveGate;
    WaveAcousticsEngine waveEngine;

    // Set by shutdown(): the manager thread finishes. A plain flag instead of
    // std::jthread's stop_token, which Apple's libc++ before LLVM 20 offers
    // only with -fexperimental-library.
    std::atomic<bool> threadStopRequested { false };

    // Last: started when everything above exists.
    std::thread thread;
};

} // namespace spatial::plugin
