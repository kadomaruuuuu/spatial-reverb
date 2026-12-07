#include "StatusDescription.h"

#include "EditorTheme.h"
#include "PluginProcessor.h"

namespace spatial::plugin
{

juce::String groupedNumber (std::uint64_t value)
{
    auto digits = juce::String (static_cast<juce::uint64> (value));
    juce::String result;
    const auto length = digits.length();
    for (int i = 0; i < length; ++i)
    {
        if (i > 0 && (length - i) % 3 == 0)
            result << ",";
        result << digits.substring (i, i + 1);
    }
    return result;
}

juce::String qualityName (const SimulationSettings& settings)
{
    if (hasCustomQuality (settings))
        return "Custom";
    switch (settings.quality)
    {
        case SimulationQuality::draft:
            return "Draft";
        case SimulationQuality::normal:
            return "Normal";
        case SimulationQuality::high:
            return "High";
        case SimulationQuality::ultra:
            return "Ultra";
    }
    return "Normal";
}

juce::String errorText (SimulationManager::ErrorReason reason)
{
    using Reason = SimulationManager::ErrorReason;
    switch (reason)
    {
        case Reason::none:
            return {};
        case Reason::sceneRejected:
            return ui ("音源か聴取者の位置が制約を満たしていません");
        case Reason::rayTracingFailed:
            return ui ("レイトレーシングに失敗しました");
        case Reason::hrtfUnavailable:
            return ui ("HRTF を準備できませんでした");
        case Reason::impulseResponseNotFinite:
            return ui ("IR に異常な値（NaN か Inf）が含まれていました");
        case Reason::outOfMemory:
            return ui ("メモリが足りません");
        case Reason::unexpectedError:
            return ui ("計算中に予期しないエラーが起きました");
        case Reason::stageFailed:
            return ui ("計算の段階が失敗しました");
        case Reason::stalled:
            return ui ("書き出しの待機で、計算が止まったと判断しました");
        case Reason::noRequest:
            return ui ("書き出しの待機で、計算する要求がありませんでした");
    }
    return {};
}

namespace
{
juce::String stageText (SimulationManager::Stage stage)
{
    using Stage = SimulationManager::Stage;
    switch (stage)
    {
        case Stage::idle:
        case Stage::starting:
            return {};
        case Stage::rayTracing:
            return ui ("レイトレーシング");
        case Stage::waitingForWaveSimulation:
            return ui ("低域の計算の順番を待っています");
        case Stage::waveSimulation:
            return ui ("低域の計算");
        case Stage::impulseResponse:
            return ui ("IR を生成");
        case Stage::waitingForSlot:
            return ui ("コンボルバの空きを待っています");
        case Stage::convolverPreparation:
            return ui ("コンボルバを準備");
        case Stage::analysis:
            return ui ("分析");
    }
    return {};
}

bool waitFailed (const std::optional<SimulationManager::WaitResult>& result) noexcept
{
    using WaitResult = SimulationManager::WaitResult;
    return result && (*result == WaitResult::failed || *result == WaitResult::noRequest || *result == WaitResult::stalled);
}
} // namespace

// The state without the drag's mark.
static StatusView describeSimulation (const StatusInputs& inputs)
{
    using Status = SimulationManager::Status;
    using Stage = SimulationManager::Stage;
    StatusView view;

    // During a drag the edit waiting for the chosen quality is the drag's
    // last position; the simulation computes the drag requests.
    if (inputs.editPending && ! inputs.dragging)
    {
        view.kind = StatusKind::computing;
        view.title = ui ("計算中");
        view.detail = ui ("変更の入力が終わるのを待っています");
        return view;
    }

    if (inputs.status == Status::error)
    {
        view.kind = StatusKind::error;
        view.title = ui ("エラー");
        view.detail = errorText (inputs.errorReason);
        if (inputs.wetMutedAfterFailedWait && waitFailed (inputs.lastWait))
            view.detail << ui ("。新しい IR ができるまで Wet を無音にしています");
        return view;
    }

    if (inputs.status == Status::computing)
    {
        if (! inputs.hasAudioSettings && (inputs.stage == Stage::idle))
        {
            view.kind = StatusKind::waitingForAudio;
            view.title = ui ("待機中");
            view.detail = ui ("オーディオの設定を待っています（再生を始めると IR を作ります）");
            return view;
        }

        view.kind = StatusKind::computing;
        view.title = ui ("計算中");
        view.detail = stageText (inputs.stage);
        if (inputs.stage == Stage::rayTracing || inputs.stage == Stage::waveSimulation)
        {
            const auto fraction = inputs.stage == Stage::rayTracing ? inputs.rayTracingProgress : inputs.waveSimulationProgress;
            view.progress = juce::jlimit (0.0, 1.0, fraction);
            view.detail << " " << juce::String (juce::roundToInt (*view.progress * 100.0)) << " %";
        }
        return view;
    }

    if (inputs.offerPending || inputs.switching)
    {
        view.kind = StatusKind::updating;
        view.title = ui ("IR を切り替え中");
        if (inputs.offerPending && ! inputs.switching)
            view.detail = ui ("オーディオの処理が IR を受け取るのを待っています");
        return view;
    }

    view.kind = StatusKind::ready;
    view.title = ui ("準備完了");
    if (inputs.offered)
    {
        const auto counts = effectiveRayCounts (*inputs.offered);
        view.detail << qualityName (*inputs.offered) << ui ("、レイ ") << groupedNumber (counts.rayCount) << ui (" 本、計算 ")
                    << juce::String (inputs.timings.totalSeconds, 2) << ui (" 秒");
    }
    return view;
}

StatusView describeStatus (const StatusInputs& inputs)
{
    auto view = describeSimulation (inputs);
    if (inputs.dragging && view.kind != StatusKind::error && view.kind != StatusKind::waitingForAudio)
        view.detail = view.detail.isEmpty() ? ui ("ドラッグ中（Draft で計算）") : ui ("ドラッグ中（Draft で計算）: ") + view.detail;
    return view;
}

StatusInputs readStatus (SpatialReverbProcessor& processor)
{
    auto& simulation = processor.simulation();
    auto& engine = processor.wetProcessor().convolution();

    StatusInputs inputs;
    // The status first: a stage read after it is at least as new.
    inputs.status = simulation.status();
    inputs.stage = simulation.stage();
    inputs.errorReason = simulation.errorReason();
    inputs.rayTracingProgress = simulation.rayTracingProgress();
    inputs.waveSimulationProgress = simulation.waveSimulationProgress();
    inputs.hasAudioSettings = simulation.audioSpec().has_value();
    inputs.editPending = processor.hasPendingSpaceRequest();
    inputs.dragging = processor.isDraggingSpace();
    inputs.offerPending = engine.hasOffer();
    inputs.switching = engine.isSwitching();
    inputs.wetMutedAfterFailedWait = processor.isWetMutedAfterFailedWait();
    inputs.lastWait = processor.lastWaitResult();
    inputs.offered = simulation.offeredSettings();
    inputs.timings = simulation.lastTimings();
    return inputs;
}

} // namespace spatial::plugin
