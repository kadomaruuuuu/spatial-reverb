#include "SimulationManager.h"

#include <spatial/ImpulseResponseGenerator.h>
#include <spatial/ReflectionRenderer.h>
#include <spatial/RiecKemar080.h>

#include <juce_core/juce_core.h>

#include <algorithm>
#include <cmath>
#include <exception>
#include <new>
#include <vector>

namespace spatial::plugin
{

namespace
{
using Clock = std::chrono::steady_clock;

std::int64_t toNanoseconds (Clock::time_point time) noexcept
{
    return std::chrono::duration_cast<std::chrono::nanoseconds> (time.time_since_epoch()).count();
}

double secondsBetween (Clock::time_point start, Clock::time_point end) noexcept
{
    return std::chrono::duration<double> (end - start).count();
}

// One ray tracing, shared by the management thread and the pool's tasks. A
// task holds it until it returns, so a job that was given up (a newer
// request, shutdown) stays valid while its last groups stop.
struct TraceJob
{
    TraceJob (const SimulationScene& scene, const RayTracingSettings& settings)
        : tracer (scene, settings),
          accumulator (tracer)
    {
    }

    RayTracer tracer;
    std::atomic<bool> cancelled { false };
    std::atomic<std::size_t> nextGroup { 0 };

    std::mutex mutex;
    std::condition_variable done;
    RayGroupAccumulator accumulator;
    std::size_t finishedGroups = 0;
    bool failed = false;
};

// A task of the pool: traces groups of the job until none is left. The
// tracer checks keepGoing before every 256 rays (docs/threading-model.md 3).
void traceGroups (TraceJob& job, RayTracingPool& pool)
{
    for (;;)
    {
        if (job.cancelled.load (std::memory_order_relaxed))
            return;
        const auto group = job.nextGroup.fetch_add (1);
        if (group >= RayTracingSettings::groupCount)
            return;

        try
        {
            auto result = job.tracer.traceGroup (group, [&] {
                pool.beat();
                return ! job.cancelled.load (std::memory_order_relaxed);
            });
            pool.beat();
            if (! result.completed)
                return;

            const std::scoped_lock lock (job.mutex);
            job.accumulator.add (group, std::move (result));
            ++job.finishedGroups;
        }
        catch (...)
        {
            const std::scoped_lock lock (job.mutex);
            job.failed = true;
        }
        job.done.notify_all();
    }
}

// The Wet IR of the convolution: the early reflections (the direct sound is
// the Dry signal, acoustic-model.md 5.5) and the late part, per output
// channel (docs/dsp-design.md 2: the mono IR for a mono output, the left and
// right IRs for a stereo output).
WetImpulseResponse makeWetImpulseResponse (const ImpulseResponse& response, int numChannels)
{
    WetImpulseResponse ir;
    const auto channels = numChannels == 1 ? std::vector<IrChannel> { IrChannel::mono } : std::vector<IrChannel> { IrChannel::left, IrChannel::right };
    for (const auto channel : channels)
    {
        ir.early.push_back (combineParts (response, channel, false, true, false));
        ir.late.push_back (combineParts (response, channel, false, false, true));
    }
    return ir;
}
} // namespace

SimulationManager::SimulationManager (ConvolutionEngine& engineIn)
    : SimulationManager (engineIn, Options {})
{
}

SimulationManager::SimulationManager (ConvolutionEngine& engineIn, Options optionsIn)
    : engine (engineIn),
      options (std::move (optionsIn)),
      pool (options.pool != nullptr ? options.pool : RayTracingPool::shared()),
      waveGate (options.waveGate != nullptr ? options.waveGate : WaveSimulationGate::shared()),
      waveEngine (options.waveBudget, options.waveThreadCount > 0 ? options.waveThreadCount : defaultWaveThreadCount())
{
    heartbeat();
    thread = std::thread ([this] { run(); });
}

SimulationManager::~SimulationManager()
{
    shutdown();
}

void SimulationManager::shutdown()
{
    shuttingDown.store (true);
    if (thread.joinable())
    {
        threadStopRequested.store (true);
        {
            // Taking the lock once makes sure that a thread that has just
            // checked the flag is already waiting when it is notified.
            const std::scoped_lock lock (requestMutex);
        }
        requestReady.notify_all();
        thread.join();
    }
    destroyReturnedSlots();
    destroy (engine.withdrawOffer());
}

void SimulationManager::setSettings (const SimulationSettings& settings, RequestKind kind)
{
    {
        const std::scoped_lock lock (requestMutex);
        currentSettings = settings;
        currentKind = kind;
        submitLocked();
    }
    requestReady.notify_one();
}

void SimulationManager::setAudioSpec (const AudioSpec& spec)
{
    {
        const std::scoped_lock lock (requestMutex);
        currentSpec = spec;
        // Slots made before this point are for the old settings
        // (docs/threading-model.md 3).
        minValid.store (latestRequested.load() + 1);
        // Before the first settings there is nothing to compute; the first
        // setSettings then submits generation minValid.
        if (currentSettings)
            submitLocked();
    }
    waitsInterrupted.store (false);
    requestReady.notify_one();
}

void SimulationManager::cancelWaveSimulation()
{
    const std::scoped_lock lock (requestMutex);
    if (! tracingSettings || ! tracingSettings->waveAcoustics.enabled)
        return;
    cancelledWave = *tracingSettings;
    cancelWave.store (true);
}

void SimulationManager::recalculateWave()
{
    {
        const std::scoped_lock lock (requestMutex);
        cancelledWave.reset();
        if (! currentSettings)
            return;
        // The request submitted now, and any after it.
        waveRetryGeneration.store (latestRequested.load() + 1);
        currentKind = RequestKind::normal;
        submitLocked();
    }
    requestReady.notify_one();
}

bool SimulationManager::waveCancelledFor (const SimulationSettings& settings) const
{
    const std::scoped_lock lock (requestMutex);
    return settings.waveAcoustics.enabled && cancelledWave && sameWaveInputs (*cancelledWave, settings);
}

void SimulationManager::resumeWaits() noexcept
{
    waitsInterrupted.store (false);
}

void SimulationManager::interruptWaits() noexcept
{
    waitsInterrupted.store (true);
}

std::optional<SimulationSettings> SimulationManager::settings() const
{
    const std::scoped_lock lock (requestMutex);
    return currentSettings;
}

std::optional<AudioSpec> SimulationManager::audioSpec() const
{
    const std::scoped_lock lock (requestMutex);
    return currentSpec;
}

std::size_t SimulationManager::defaultWaveThreadCount() noexcept
{
    const auto cores = static_cast<std::size_t> (std::thread::hardware_concurrency());
    return std::clamp<std::size_t> (cores / 2, 1, 8);
}

void SimulationManager::submitLocked()
{
    const auto generation = latestRequested.load() + 1;

    // The running ray tracing is still useful when the new request traces
    // the same: a request that only changes the audio settings or the
    // playback mode keeps it (docs/architecture.md 5.1). A drag request lets
    // a drag request finish, unless an ordinary request came after that one
    // (RequestKind, docs/threading-model.md 3).
    const auto lettingDragFinish = currentKind == RequestKind::drag && tracingKind == RequestKind::drag
                                && latestNormalRequested.load() < tracingGeneration;
    if (tracingSettings && ! lettingDragFinish && ! sameRayTracingInputs (*tracingSettings, *currentSettings))
        cancelRayTracing.store (true);
    // The low band of the request being computed is still useful when the
    // new request has the same (a request that only changes the quality, the
    // playback mode or the audio settings): it finishes into the cache. A
    // drag request has none (dragRequestSettings), so it stops one.
    if (tracingSettings && ! sameWaveInputs (*tracingSettings, *currentSettings))
        cancelWave.store (true);

    pending = Request { generation, *currentSettings, currentSpec, Clock::now(), currentKind };
    // Before the number (latestIsDrag, latestNormalRequested).
    latestIsDrag.store (currentKind == RequestKind::drag);
    if (currentKind == RequestKind::normal)
        latestNormalRequested.store (generation);
    // After the request is in place, so that a waiter that sees the new
    // number also sees the request (noRequestInProgress).
    latestRequested.store (generation);
}

std::chrono::steady_clock::time_point SimulationManager::lastHeartbeat() const noexcept
{
    return Clock::time_point (std::chrono::nanoseconds (heartbeatNanoseconds.load()));
}

std::chrono::steady_clock::time_point SimulationManager::waveStageStart() const noexcept
{
    return Clock::time_point (std::chrono::nanoseconds (waveStageStartNanoseconds.load()));
}

SimulationManager::Timings SimulationManager::lastTimings() const
{
    const std::scoped_lock lock (timingsMutex);
    return timings;
}

std::optional<SimulationSettings> SimulationManager::offeredSettings() const
{
    const std::scoped_lock lock (timingsMutex);
    return offered;
}

std::optional<WaveAcousticsReport> SimulationManager::offeredWaveReport() const
{
    const std::scoped_lock lock (timingsMutex);
    return offeredWave;
}

std::optional<WaveAudition> SimulationManager::offeredAudition() const
{
    const std::scoped_lock lock (timingsMutex);
    return offeredAuditionValue;
}

std::optional<WaveAudition> SimulationManager::soundingAudition() const
{
    const auto adopted = engine.adoptedGeneration();
    const std::scoped_lock lock (timingsMutex);
    const auto found = std::find_if (offeredAuditions.begin(), offeredAuditions.end(),
                                     [adopted] (const OfferedAudition& entry) { return entry.generation == adopted; });
    return found != offeredAuditions.end() ? found->audition : std::nullopt;
}

std::shared_ptr<const DisplayAnalysis> SimulationManager::latestAnalysis() const
{
    const std::scoped_lock lock (analysisMutex);
    return analysis;
}

std::shared_ptr<const WaveDisplay> SimulationManager::latestWaveDisplay() const
{
    const std::scoped_lock lock (analysisMutex);
    return waveDisplay;
}

std::shared_ptr<const DisplayPaths> SimulationManager::latestPaths() const
{
    const std::scoped_lock lock (pathsMutex);
    return paths;
}

void SimulationManager::publish (std::shared_ptr<const DisplayPaths> drawn)
{
    if (drawn == nullptr)
        return;
    {
        const std::scoped_lock lock (pathsMutex);
        paths = std::move (drawn);
    }
    pathsPublished.fetch_add (1);
}

std::shared_ptr<const DisplayPaths> SimulationManager::publishPaths (const Request& request)
{
    try
    {
        // The image sources the IR is made from (the same function), and the
        // rays the ray tracing followed.
        const auto images = impulseResponseImageSources (request.settings.scene, traced->rayTracing);
        auto drawn = std::make_shared<const DisplayPaths> (
            makeDisplayPaths (request.settings, images, traced->samplePaths, traced->rayTracing.timeFrame, request.generation));
        publish (drawn);
        return drawn;
    }
    catch (const std::exception&)
    {
        // The room view keeps the older paths and draws them faintly
        // (pathsState); the sound does not depend on them.
        return nullptr;
    }
}

void SimulationManager::heartbeat() noexcept
{
    heartbeatNanoseconds.store (toNanoseconds (Clock::now()));
}

void SimulationManager::setStage (Stage stage) noexcept
{
    heartbeat();
    currentStage.store (stage);
}

void SimulationManager::finishIdle() noexcept
{
    // completed or failed is stored before this (noRequestInProgress).
    setStage (Stage::idle);
}

void SimulationManager::destroy (ConvolutionSlotPtr slot) noexcept
{
    if (slot == nullptr)
        return;
    slot.reset();
    slotCount.fetch_sub (1);
}

void SimulationManager::destroyReturnedSlots() noexcept
{
    while (auto slot = engine.takeReturned())
        destroy (std::move (slot));
}

void SimulationManager::fail (const Request& request, ErrorReason reason)
{
    currentErrorReason.store (reason);
    failed.store (request.generation);
    currentStatus.store (Status::error);
    finishIdle();
}

bool SimulationManager::runHook (Stage stage, const std::function<bool()>& shouldStop)
{
    if (! options.stageHook)
        return true;
    const StageContext context { [this] { heartbeat(); }, shouldStop };
    return options.stageHook (stage, context);
}

void SimulationManager::run()
{
    while (! threadStopRequested.load())
    {
        std::optional<Request> request;
        {
            std::unique_lock lock (requestMutex);
            // Wakes every 50 ms when idle to destroy the slots the audio
            // thread has returned.
            const auto woken = requestReady.wait_for (lock, std::chrono::milliseconds (50), [this] { return pending.has_value() || threadStopRequested.load(); });
            if (! woken || ! pending.has_value())
            {
                lock.unlock();
                destroyReturnedSlots();
                continue;
            }
            request.emplace (std::move (*pending));
            pending.reset();
            // In this order: a waiter that sees `handled` at the latest
            // generation also sees that the thread is busy with it.
            currentStage.store (Stage::starting);
            handled.store (request->generation);
            tracingSettings = request->settings;
            tracingKind = request->kind;
            tracingGeneration = request->generation;
            cancelRayTracing.store (false);
            cancelWave.store (false);
        }

        try
        {
            process (*request);
        }
        catch (const std::bad_alloc&)
        {
            fail (*request, ErrorReason::outOfMemory);
        }
        catch (const std::exception&)
        {
            fail (*request, ErrorReason::unexpectedError);
        }

        const std::scoped_lock lock (requestMutex);
        tracingSettings.reset();
    }
}

void SimulationManager::process (const Request& request)
{
    heartbeat();
    destroyReturnedSlots();

    // A newer request exists.
    const auto superseded = [&] { return threadStopRequested.load() || request.generation != latestRequested.load(); };
    // This request's result is no longer wanted: a newer request exists,
    // unless this is a drag request and every request after it is a drag
    // request too (RequestKind). An ordinary request in between (the pointer
    // went up, another edit) ends it for good, even when a drag request
    // follows (drag, ordinary, drag). latestRequested is read before
    // latestNormalRequested (submitLocked stores them the other way round).
    const auto isStale = [&] {
        if (threadStopRequested.load())
            return true;
        if (request.generation == latestRequested.load())
            return false;
        return ! (request.kind == RequestKind::drag && latestNormalRequested.load() < request.generation);
    };
    const auto analysed = request.kind == RequestKind::normal;

    // The same IR as the one offered last: no slot, no switch
    // (docs/dsp-design.md 3.4). Not when that IR lacks its low band because
    // the simulation's threads could not be started: it is tried again. Nor,
    // after recalculateWave, when it lacks it because of a cancel or a
    // failure (LF-Step 7).
    const auto lowBandToRetry = [&] {
        if (! lastOffered || ! lastOffered->wave)
            return false;
        const auto outcome = lastOffered->wave->outcome;
        if (outcome == WaveAcousticsOutcome::threadsUnavailable)
            return true;
        const auto retryable = outcome == WaveAcousticsOutcome::cancelled || outcome == WaveAcousticsOutcome::waveFailed
                            || outcome == WaveAcousticsOutcome::hybridFailed || outcome == WaveAcousticsOutcome::notFinite;
        return retryable && lastOffered->generation < waveRetryGeneration.load() && request.generation >= waveRetryGeneration.load();
    }();
    if (request.spec && lastOffered && lastOffered->generation >= minValid.load() && lastOffered->spec == *request.spec
        && sameImpulseResponseInputs (lastOffered->settings, request.settings) && ! lowBandToRetry)
    {
        currentErrorReason.store (ErrorReason::none);
        completed.store (request.generation);
        currentStatus.store (Status::ready);
        // Paths of another ray tracing may have been shown since (a drag
        // request that was stopped): show this IR's again.
        if (lastOffered->paths != nullptr && latestPaths() != lastOffered->paths)
            publish (lastOffered->paths);
        // The analysis of that IR was skipped for an earlier request: it is
        // made now (under the offered IR's generation).
        if (analysed && lastOffered->unanalysed
            && analyse (lastOffered->settings, lastOffered->generation, *lastOffered->unanalysed, lastOffered->spec, superseded,
                        lastOffered->unanalysedWave ? &*lastOffered->unanalysedWave : nullptr)
                   != AnalysisOutcome::skipped)
        {
            lastOffered->unanalysed.reset();
            lastOffered->unanalysedWave.reset();
        }
        finishIdle();
        return;
    }

    currentStatus.store (Status::computing);
    Timings times;

    // The ray tracing, unless the cached result is for the same inputs: the
    // audio settings and the playback mode do not change it.
    if (traced && sameRayTracingInputs (traced->settings, request.settings))
        tracedGroups.store (RayTracingSettings::groupCount);
    else
    {
        traced.reset();
        const auto start = Clock::now();
        setStage (Stage::rayTracing);
        if (! runHook (Stage::rayTracing, [&] { return threadStopRequested.load() || cancelRayTracing.load(); }))
        {
            fail (request, ErrorReason::stageFailed);
            return;
        }
        const auto outcome = trace (request.settings);
        if (outcome == TraceOutcome::cancelled)
        {
            finishIdle();
            return;
        }
        if (outcome == TraceOutcome::rejected)
        {
            fail (request, ErrorReason::sceneRejected);
            return;
        }
        if (outcome == TraceOutcome::failed)
        {
            fail (request, ErrorReason::rayTracingFailed);
            return;
        }
        times.rayTracingSeconds = secondsBetween (start, Clock::now());
    }

    // The paths of the room view: before the IR, so that they also show
    // before prepareToPlay and while the IR is made.
    const auto drawn = publishPaths (request);

    // The low band (LF-Step 6), also before the audio settings: the
    // simulation does not depend on the host's rate, so its result waits in
    // the cache for them (an offline render that starts at once waits less).
    // A request that is no longer the latest still computes it when the
    // latest has the same low band (cancelWave says otherwise).
    std::optional<WaveAcousticsPlan> wavePlan;
    WaveAcousticsLowBand lowBand;
    // The user cancelled the low band of these inputs (LF-Step 7): the IR is
    // the geometric one.
    auto waveCancelled = false;
    if (request.settings.waveAcoustics.enabled)
    {
        wavePlan = waveEngine.plan (request.settings.scene, request.settings.irLengthSeconds, request.settings.waveAcoustics,
                                    request.spec ? request.spec->sampleRateHz : nominalSampleRateHz);
        heartbeat();
        if (wavePlan->proceeds && waveCancelledFor (request.settings))
            waveCancelled = true;
        else if (wavePlan->proceeds)
        {
            const auto outcome = simulateLowBand (request.settings.scene, *wavePlan, lowBand, times);
            if (outcome == WaveOutcome::hookFailed)
            {
                fail (request, ErrorReason::stageFailed);
                return;
            }
            if (outcome == WaveOutcome::stopped)
            {
                // A newer request (or shutdown) ends this one; a cancel
                // alone goes on with the geometric IR (a newer request
                // finds the cancel too).
                if (superseded() || ! waveCancelledFor (request.settings))
                {
                    finishIdle();
                    return;
                }
                waveCancelled = true;
                lowBand = {};
            }
        }
    }

    // Without audio settings the IR waits for prepareToPlay.
    if (! request.spec || isStale())
    {
        finishIdle();
        return;
    }
    const auto spec = *request.spec;

    // The IR.
    const auto irStart = Clock::now();
    setStage (Stage::impulseResponse);
    if (! runHook (Stage::impulseResponse, isStale))
    {
        fail (request, ErrorReason::stageFailed);
        return;
    }
    if (isStale())
    {
        finishIdle();
        return;
    }

    ImpulseResponseSettings irSettings;
    irSettings.sampleRateHz = spec.sampleRateHz;
    irSettings.playback = request.settings.playback;
    if (request.settings.playback == PlaybackMode::headphones)
    {
        // Once per sample rate (docs/architecture.md 5.1).
        const auto rate = clampSampleRate (spec.sampleRateHz);
        if (hrtf == nullptr || std::abs (hrtfSampleRateHz - rate) > 0.0)
        {
            hrtf.reset();
            auto prepared = prepareBinauralHrtf (hrtfdata::riecKemar080(), rate);
            heartbeat();
            if (! prepared)
            {
                fail (request, ErrorReason::hrtfUnavailable);
                return;
            }
            hrtf = std::make_shared<const BinauralHrtf> (std::move (*prepared));
            hrtfSampleRateHz = rate;
        }
        irSettings.hrtf = hrtf;
    }

    auto response = std::make_shared<const ImpulseResponse> (
        generateImpulseResponse (request.settings.scene, traced->rayTracing, traced->histogram, irSettings));
    heartbeat();
    if (! response->accepted)
    {
        fail (request, ErrorReason::sceneRejected);
        return;
    }

    // The hybrid IR, or the geometric one with the reason
    // (docs/wave-acoustics-design.md 8: the low band never makes the request
    // fail, apart from running out of memory).
    std::optional<WaveAcousticsReport> waveReport;
    std::optional<WaveDisplayInputs> waveInputs;
    std::shared_ptr<const ImpulseResponse> hybrid;
    std::optional<WaveAudition> audition;
    if (wavePlan)
    {
        const auto geometric = response;
        if (waveCancelled)
        {
            waveReport = wavePlan->report;
            waveReport->outcome = WaveAcousticsOutcome::cancelled;
        }
        else
        {
            // Planned at the request's own rate (a request without audio
            // settings ended above).
            if (options.waveLowBandHook)
                options.waveLowBandHook (lowBand);
            auto combined = WaveAcousticsEngine::combine (*wavePlan, *response, lowBand);
            heartbeat();
            waveReport = combined.report;
            if (combined.report.outcome == WaveAcousticsOutcome::combined)
            {
                hybrid = std::make_shared<const ImpulseResponse> (std::move (combined.response));
                response = hybrid;
                // The audition (LF-Step 7b): the IR offered, made from the
                // same geometric IR and low band as the hybrid one.
                audition = request.settings.audition;
                if (*audition == WaveAudition::geometricOnly)
                    response = geometric;
                else if (*audition == WaveAudition::waveOnly)
                {
                    auto alone = makeWaveOnlyImpulseResponse (*geometric, lowBand.wave.response);
                    heartbeat();
                    // It needs what the combination needed, which it had.
                    if (alone.accepted)
                        response = std::make_shared<const ImpulseResponse> (std::move (alone));
                    else
                        audition = WaveAudition::hybrid;
                }
            }
        }
        // What the low band's display is made from (LF-Step 7): the
        // low-frequency IR only when it is in the IR offered
        // (docs/gui-design.md 12.4: a low band left out shows as none).
        std::shared_ptr<const WaveImpulseResponse> wave;
        if (waveReport->outcome == WaveAcousticsOutcome::combined && lowBand.wave.response.accepted)
            wave = std::make_shared<const WaveImpulseResponse> (std::move (lowBand.wave.response));
        waveInputs = WaveDisplayInputs { *waveReport, geometric, std::move (wave), hybrid, audition, times.waveWaitingSeconds,
                                         times.waveSimulationSeconds };
    }

    if (options.impulseResponseHook)
        options.impulseResponseHook (*response, request.generation);
    const auto wetIr = makeWetImpulseResponse (*response, spec.numChannels);
    if (! isFinite (wetIr))
    {
        // docs/dsp-design.md 6: never offered.
        fail (request, ErrorReason::impulseResponseNotFinite);
        return;
    }
    times.impulseResponseSeconds = secondsBetween (irStart, Clock::now());
    if (isStale())
    {
        finishIdle();
        return;
    }

    // Room for one more slot (docs/threading-model.md 4).
    setStage (Stage::waitingForSlot);
    if (! runHook (Stage::waitingForSlot, isStale))
    {
        fail (request, ErrorReason::stageFailed);
        return;
    }
    for (;;)
    {
        destroyReturnedSlots();
        if (slotCount.load() < maxExistingSlots)
            break;
        // Any newer request ends this wait, a drag request too: the newer
        // position is computed while the audio frees a slot
        // (docs/threading-model.md 3).
        if (superseded())
        {
            finishIdle();
            return;
        }
        heartbeat();
        std::this_thread::sleep_for (std::chrono::milliseconds (1));
    }

    // The convolutions.
    const auto convolverStart = Clock::now();
    setStage (Stage::convolverPreparation);
    if (! runHook (Stage::convolverPreparation, isStale))
    {
        fail (request, ErrorReason::stageFailed);
        return;
    }
    slotCount.fetch_add (1);
    ConvolutionSlotPtr slot;
    try
    {
        slot = makeConvolutionSlot (wetIr, SlotSpec { spec.sampleRateHz, spec.maximumBlockSize, spec.numChannels }, request.generation,
                                    [this] { heartbeat(); });
    }
    catch (...)
    {
        slotCount.fetch_sub (1);
        throw;
    }
    slotsBuilt.fetch_add (1);
    times.convolverPreparationSeconds = secondsBetween (convolverStart, Clock::now());

    // The last check before the hand-over (docs/threading-model.md 3).
    if (isStale())
    {
        destroy (std::move (slot));
        finishIdle();
        return;
    }

    {
        // Before the offer: the slot the audio thread adopts has its
        // audition. Those below the slot adopted can sound no more. When
        // the list is full (slots offered while no audio is processed), the
        // oldest slot not adopted goes: it was replaced by a later offer and
        // can no longer be taken, and the one adopted sounds until the audio
        // thread takes another.
        const std::scoped_lock lock (timingsMutex);
        const auto adopted = engine.adoptedGeneration();
        std::erase_if (offeredAuditions, [adopted] (const OfferedAudition& entry) { return entry.generation < adopted; });
        if (offeredAuditions.size() >= maximumOfferedAuditions)
            offeredAuditions.erase (std::find_if (offeredAuditions.begin(), offeredAuditions.end(),
                                                  [adopted] (const OfferedAudition& entry) { return entry.generation != adopted; }));
        offeredAuditions.push_back ({ request.generation, audition });
    }
    destroy (engine.offer (std::move (slot)));
    lastOffered = OfferedContent { request.settings, spec, request.generation, {}, drawn, waveReport, {} };
    offeredGenerationValue.store (request.generation);
    times.totalSeconds = secondsBetween (request.time, Clock::now());
    {
        const std::scoped_lock lock (timingsMutex);
        timings = times;
        offered = request.settings;
        offeredWave = waveReport;
        offeredAuditionValue = audition;
    }
    currentErrorReason.store (ErrorReason::none);
    completed.store (request.generation);
    currentStatus.store (Status::ready);

    // The display analysis comes after the hand-over, so it never delays the
    // sound; skipped when a newer request waits, and never made for a drag
    // request (docs/threading-model.md 2). The IR is kept then, in case a
    // request asks for the same IR. The low band's display is made with it.
    if (! analysed
        || analyse (request.settings, request.generation, *response, spec, superseded, waveInputs ? &*waveInputs : nullptr)
               == AnalysisOutcome::skipped)
    {
        lastOffered->unanalysed = response;
        lastOffered->unanalysedWave = std::move (waveInputs);
    }
    finishIdle();
}

SimulationManager::AnalysisOutcome SimulationManager::analyse (const SimulationSettings& settings, std::uint64_t generation,
                                                               const ImpulseResponse& response, const AudioSpec& spec,
                                                               const std::function<bool()>& isStale, const WaveDisplayInputs* wave)
{
    if (isStale())
        return AnalysisOutcome::skipped;
    setStage (Stage::analysis);
    if (! runHook (Stage::analysis, isStale))
        return isStale() ? AnalysisOutcome::skipped : AnalysisOutcome::failed;
    if (isStale())
        return AnalysisOutcome::skipped;

    try
    {
        // Stops part way when a newer request comes, so that the request
        // does not wait for the whole analysis (Step 10). The IR is then
        // kept as unanalysed, like a skipped analysis.
        const auto shouldStop = [&] {
            if (options.analysisStopPointHook)
                options.analysisStopPointHook();
            heartbeat();
            return isStale();
        };
        auto made = makeDisplayAnalysis (response, settings, spec.numChannels, generation, shouldStop);
        if (! made)
        {
            analysesStopped.fetch_add (1);
            return AnalysisOutcome::skipped;
        }
        made->audition = wave != nullptr ? wave->audition : std::nullopt;
        // The low band's display (LF-Step 7), published with the analysis.
        std::shared_ptr<const WaveDisplay> waveResult;
        if (wave != nullptr)
        {
            auto waveMade = makeWaveDisplay (settings, generation, *wave, response, spec.numChannels, shouldStop);
            if (! waveMade)
            {
                analysesStopped.fetch_add (1);
                return AnalysisOutcome::skipped;
            }
            waveResult = std::make_shared<const WaveDisplay> (std::move (*waveMade));
        }
        auto result = std::make_shared<const DisplayAnalysis> (std::move (*made));
        heartbeat();
        {
            const std::scoped_lock lock (analysisMutex);
            analysis = std::move (result);
            if (waveResult != nullptr)
                waveDisplay = std::move (waveResult);
        }
        if (wave != nullptr)
            waveDisplaysPublished.fetch_add (1);
        analysesPublished.fetch_add (1);
        return AnalysisOutcome::published;
    }
    catch (const std::exception&)
    {
        // The IR sounds anyway; the editor keeps the older analysis and marks
        // it as older (its generation is not the offered one).
        heartbeat();
        analysesFailed.fetch_add (1);
        return AnalysisOutcome::failed;
    }
}

SimulationManager::WaveOutcome SimulationManager::simulateLowBand (const SimulationScene& scene, const WaveAcousticsPlan& plan,
                                                                   WaveAcousticsLowBand& low, Timings& times)
{
    const auto stopped = [this] { return threadStopRequested.load() || cancelWave.load(); };
    auto hookFailed = false;
    // Held while the simulation runs; released when it returns (also when
    // it throws).
    std::optional<WaveSimulationGate::Turn> turn;
    auto start = Clock::now();

    // Set when the simulation started (the cache did not give the result).
    auto ran = false;
    // Called only when the cache does not give the result.
    const auto beforeSimulation = [&] {
        waveStageStartNanoseconds.store (toNanoseconds (Clock::now()));
        setStage (Stage::waitingForWaveSimulation);
        if (! runHook (Stage::waitingForWaveSimulation, stopped))
        {
            hookFailed = true;
            return false;
        }
        if (stopped())
            return false;
        const auto waitStart = Clock::now();
        // Alive while the running simulation (of any instance) works.
        turn = waveGate->acquire (stopped, [this] {
            heartbeatNanoseconds.store (std::max (heartbeatNanoseconds.load(), toNanoseconds (waveGate->lastBeat())));
        });
        times.waveWaitingSeconds += secondsBetween (waitStart, Clock::now());
        start = Clock::now();
        if (! turn || stopped())
            return false;

        waveFraction.store (0.0);
        waveStageStartNanoseconds.store (toNanoseconds (start));
        setStage (Stage::waveSimulation);
        waveRuns.fetch_add (1);
        ran = true;
        if (! runHook (Stage::waveSimulation, stopped))
        {
            hookFailed = true;
            return false;
        }
        waveGate->beat();
        return true;
    };
    const auto keepGoing = [&] { return ! stopped(); };
    const auto progress = [&] (double fraction) {
        waveFraction.store (fraction);
        heartbeat();
        waveGate->beat();
        if (options.waveProgressHook)
            options.waveProgressHook (fraction);
    };

    low = waveEngine.simulate (scene, plan, beforeSimulation, keepGoing, progress);
    turn.reset();
    heartbeat();
    const auto seconds = secondsBetween (start, Clock::now());
    times.waveSimulationSeconds += seconds;
    // The speed the screen estimates a request over the budget with
    // (LF-Step 7): a simulation that ran to the end, with its IR.
    if (ran && ! low.stopped && low.wave.response.accepted && ! low.wave.fromCache && plan.report.estimate && seconds > 0.0)
        waveGate->recordSpeed (static_cast<double> (plan.report.estimate->cellUpdates) / seconds);
    if (hookFailed)
        return WaveOutcome::hookFailed;
    if (low.stopped)
        return WaveOutcome::stopped;
    return WaveOutcome::done;
}

SimulationManager::TraceOutcome SimulationManager::trace (const SimulationSettings& settings)
{
    tracedGroups.store (0);
    auto job = std::make_shared<TraceJob> (settings.scene, makeRayTracingSettings (settings));
    if (! job->tracer.accepted())
        return TraceOutcome::rejected;
    traceRuns.fetch_add (1);

    const auto taskCount = std::min<std::size_t> (pool->threadCount(), RayTracingSettings::groupCount);
    for (std::size_t i = 0; i < taskCount; ++i)
        pool->post ([job, poolPointer = pool.get()] { traceGroups (*job, *poolPointer); });

    std::unique_lock lock (job->mutex);
    for (;;)
    {
        if (job->failed)
        {
            job->cancelled.store (true);
            return TraceOutcome::failed;
        }
        tracedGroups.store (job->finishedGroups);
        if (job->finishedGroups == RayTracingSettings::groupCount)
            break;
        if (threadStopRequested.load() || cancelRayTracing.load())
        {
            // The tasks stop within 256 rays and release the job.
            job->cancelled.store (true);
            return TraceOutcome::cancelled;
        }
        job->done.wait_for (lock, std::chrono::milliseconds (5));
        // Alive while the pool works, also on other instances' jobs that
        // run before this one.
        heartbeatNanoseconds.store (std::max (heartbeatNanoseconds.load(), toNanoseconds (pool->lastBeat())));
    }

    auto result = job->accumulator.take();
    traced = TracedResult { settings, job->tracer.settings(), std::move (result.histogram), std::move (result.samplePaths) };
    return TraceOutcome::done;
}

bool SimulationManager::noRequestInProgress (std::uint64_t latest) const noexcept
{
    // In this order (run): if `handled` is the latest generation, the
    // thread took that request, and an idle stage after that means it has
    // finished with it.
    if (handled.load() != latest)
        return false;
    if (currentStage.load() != Stage::idle)
        return false;
    return completed.load() != latest && failed.load() != latest;
}

bool SimulationManager::impulseResponseIsCurrent() const noexcept
{
    const auto latest = latestRequested.load();
    return latest != 0 && completed.load() == latest && (! engine.hasOffer() || engine.offerWaitsForRoom())
        && engine.adoptedGeneration() >= minValid.load();
}

SimulationManager::WaitResult SimulationManager::waitForImpulseResponse()
{
    for (;;)
    {
        if (shuttingDown.load())
            return WaitResult::shuttingDown;
        if (waitsInterrupted.load())
            return WaitResult::interrupted;

        // The offline wait takes the slot itself (no 100 ms interval while
        // no slot rings out, docs/threading-model.md 5).
        engine.adoptOffer (minValid.load());
        if (impulseResponseIsCurrent())
            return WaitResult::ready;

        const auto latest = latestRequested.load();
        if (latest != 0 && failed.load() == latest)
            return WaitResult::failed;

        if (latest == 0 || noRequestInProgress (latest))
        {
            // A design error: nothing will complete (condition c).
            jassert (! options.assertOnDesignErrors);
            currentErrorReason.store (ErrorReason::noRequest);
            currentStatus.store (Status::error);
            return WaitResult::noRequest;
        }

        const auto stage = currentStage.load();
        if (stage != Stage::idle)
        {
            const auto limit = stage == Stage::convolverPreparation ? options.timeouts.convolverPreparation : options.timeouts.stage;
            if (Clock::now() - lastHeartbeat() > limit)
            {
                currentErrorReason.store (ErrorReason::stalled);
                currentStatus.store (Status::error);
                return WaitResult::stalled;
            }
        }

        std::this_thread::sleep_for (std::chrono::milliseconds (1));
    }
}

} // namespace spatial::plugin
