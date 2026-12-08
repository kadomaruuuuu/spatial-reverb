#include "WaveDescription.h"

#include "EditorTheme.h"
#include "PluginProcessor.h"
#include "SpacePanel.h"
#include "StatusDescription.h"

#include <spatial/AcousticImpedanceModel.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>

namespace spatial::plugin
{

namespace
{
using Clock = std::chrono::steady_clock;

juce::String superscript (int value)
{
    static const std::array<const char*, 10> digits { "⁰", "¹", "²", "³", "⁴", "⁵", "⁶", "⁷", "⁸", "⁹" };
    juce::String text;
    const auto digitsText = juce::String (std::abs (value));
    if (value < 0)
        text << ui ("⁻");
    for (const auto character : digitsText)
        text << ui (digits[static_cast<std::size_t> (character - '0')]);
    return text;
}

juce::String secondsValue (double seconds)
{
    return juce::String (seconds, seconds < 10.0 ? 2 : 1) + ui (" 秒");
}

bool sameFrequency (double a, double b) noexcept
{
    return std::abs (a - b) <= 1e-9 * std::max (std::abs (a), std::abs (b));
}

juce::String budgetCheckText (WaveFieldBudgetCheck check)
{
    switch (check)
    {
        case WaveFieldBudgetCheck::withinBudget:
            return ui ("予算に収まります");
        case WaveFieldBudgetCheck::overMemory:
            return ui ("メモリの上限を超えます（この上限は外せません）");
        case WaveFieldBudgetCheck::overCellUpdates:
            return ui ("更新の回数の上限を超えます");
    }
    return {};
}

juce::String cellUpdatesLimitText (const WaveFieldBudget& budget)
{
    if (budget.maxCellUpdates == WaveFieldBudget::unlimited().maxCellUpdates)
        return ui ("上限なし（外しています）");
    return ui ("上限 ") + countText (static_cast<double> (budget.maxCellUpdates)) + ui (" 回");
}
} // namespace

// ---- Numbers ----

juce::String hertzValueText (double frequencyHz)
{
    if (! std::isfinite (frequencyHz))
        return ui ("—");
    if (frequencyHz >= 100.0)
        return juce::String (juce::roundToInt (frequencyHz));
    return juce::String (frequencyHz, 1);
}

juce::String hertzText (double frequencyHz)
{
    return std::isfinite (frequencyHz) ? hertzValueText (frequencyHz) + " Hz" : ui ("—");
}

juce::String modeHertzText (double frequencyHz)
{
    return std::isfinite (frequencyHz) ? juce::String (frequencyHz, 1) + " Hz" : ui ("—");
}

juce::String countText (double value)
{
    if (! std::isfinite (value) || value < 0.0)
        return ui ("—");
    if (value < 1e5)
        return groupedNumber (static_cast<std::uint64_t> (std::llround (value)));
    auto exponent = static_cast<int> (std::floor (std::log10 (value)));
    auto mantissa = value / std::pow (10.0, exponent);
    // 9.96e10 rounds to 10.0 × 10^10: written 1.0 × 10^11.
    if (std::round (mantissa * 10.0) >= 100.0)
    {
        mantissa /= 10.0;
        ++exponent;
    }
    return juce::String (mantissa, 1) + ui (" × 10") + superscript (exponent);
}

juce::String bytesText (std::uint64_t bytes)
{
    constexpr double kibibyte = 1024.0;
    constexpr double mebibyte = 1024.0 * 1024.0;
    const auto value = static_cast<double> (bytes);
    if (value < mebibyte)
        return juce::String (juce::jmax (1, juce::roundToInt (value / kibibyte))) + " KiB";
    const auto mebibytes = value / mebibyte;
    // juce::String (value, 0) would write every digit it needs.
    return (mebibytes < 10.0 ? juce::String (mebibytes, 1) : juce::String (juce::roundToInt (mebibytes))) + " MiB";
}

juce::String durationText (double seconds)
{
    if (! std::isfinite (seconds) || seconds < 0.0)
        return ui ("—");
    if (seconds < 10.0)
        return juce::String (seconds, 1) + ui (" 秒");
    const auto whole = static_cast<long long> (std::ceil (seconds));
    if (whole < 60)
        return juce::String (whole) + ui (" 秒");
    const auto minutes = whole / 60;
    const auto rest = whole % 60;
    return juce::String (minutes) + ui (" 分 ") + juce::String (rest) + ui (" 秒");
}

// ---- The state ----

juce::String remainingTimeText (double elapsedSeconds, double progress)
{
    if (! (elapsedSeconds >= remainingTimeAfterSeconds) || ! (progress > 0.0) || ! std::isfinite (elapsedSeconds))
        return ui ("—");
    const auto remaining = elapsedSeconds * (1.0 - std::min (progress, 1.0)) / progress;
    return ui ("約 ") + durationText (remaining);
}

std::optional<double> estimatedSimulationSeconds (const WaveFieldEstimate& estimate, std::optional<double> cellUpdatesPerSecond)
{
    if (! cellUpdatesPerSecond || ! (*cellUpdatesPerSecond > 0.0))
        return std::nullopt;
    return static_cast<double> (estimate.cellUpdates) / *cellUpdatesPerSecond;
}

juce::String loweringText (const WaveAcousticsReport& report)
{
    if (report.crossoverMode != CrossoverMode::automatic || report.loweredSteps == 0)
        return {};
    return hertzValueText (report.requestedCrossoverHz) + ui (" → ") + hertzText (report.crossoverHz) + ui ("（") + juce::String (report.loweredSteps)
         + ui (" 段）");
}

juce::String missingWaveText (const WaveAcousticsReport& report)
{
    return waveLeftOut (report) ? ui ("低域を入れられませんでした") : ui ("低域を計算していません");
}

juce::String auditionName (WaveAudition audition)
{
    switch (audition)
    {
        case WaveAudition::hybrid:
            return ui ("合成");
        case WaveAudition::geometricOnly:
            return ui ("幾何音響だけ");
        case WaveAudition::waveOnly:
            return ui ("低域だけ");
    }
    return {};
}

juce::String auditionNote (std::optional<WaveAudition> sounding)
{
    if (! sounding || *sounding == WaveAudition::hybrid)
        return {};
    return ui ("聴き比べ: ") + auditionName (*sounding);
}

juce::String analysedAuditionNote (std::optional<WaveAudition> analysed)
{
    if (! analysed || *analysed == WaveAudition::hybrid)
        return {};
    return ui ("聴き比べ: ") + auditionName (*analysed) + ui ("の IR の分析");
}

juce::String decaySecondsText (std::optional<double> seconds)
{
    if (! seconds || ! std::isfinite (*seconds))
        return ui ("—");
    return juce::String (*seconds, 2) + ui (" 秒");
}

juce::String waveOutcomeText (WaveAcousticsOutcome outcome)
{
    switch (outcome)
    {
        case WaveAcousticsOutcome::off:
        case WaveAcousticsOutcome::combined:
            return {};
        case WaveAcousticsOutcome::overBudget:
            return ui ("予算を超えるので、低域を計算していません");
        case WaveAcousticsOutcome::noCrossoverFits:
            return ui ("80 Hz まで下げても予算を超えるので、低域を計算していません");
        case WaveAcousticsOutcome::notComputable:
            return ui ("この空間では低域の計算を組み立てられません（格子が大きすぎるか、位置の制約を満たしません）");
        case WaveAcousticsOutcome::stopped:
            return ui ("低域の計算が止まりました");
        case WaveAcousticsOutcome::cancelled:
            return ui ("低域の計算を中止しました。同じ設定では、再計算を押すまで計算しません");
        case WaveAcousticsOutcome::threadsUnavailable:
            return ui ("低域の計算のスレッドを作れませんでした");
        case WaveAcousticsOutcome::waveFailed:
            return ui ("低域 IR を作れませんでした");
        case WaveAcousticsOutcome::hybridFailed:
            return ui ("低域 IR と幾何音響の IR を合成できませんでした");
        case WaveAcousticsOutcome::notFinite:
            return ui ("合成した IR に異常な値（NaN か Inf）が含まれました");
    }
    return {};
}

juce::String overBudgetText (const WaveFieldEstimate& estimate, const WaveFieldBudget& budget, std::optional<double> cellUpdatesPerSecond)
{
    juce::String text;
    text << budgetCheckText (estimate.budgetCheck) << "\n";
    text << ui ("更新の回数 ") << countText (static_cast<double> (estimate.cellUpdates)) << ui (" 回（") << cellUpdatesLimitText (budget) << ui ("）、メモリ ")
         << bytesText (estimate.memoryBytes) << ui ("（上限 ") << bytesText (budget.maxMemoryBytes) << ui ("）") << "\n";
    if (const auto seconds = estimatedSimulationSeconds (estimate, cellUpdatesPerSecond))
        text << ui ("推定時間 約 ") << durationText (*seconds) << ui ("（このプロセスで最後に終わった低域の計算の速さ ") << countText (*cellUpdatesPerSecond)
             << ui (" 回/秒から）");
    else
        text << ui ("推定時間は、このプロセスで低域を 1 回計算すると出せます");
    return text;
}

WaveStatusView describeWaveStatus (const WaveStatusInputs& inputs)
{
    using Stage = SimulationManager::Stage;
    using Status = SimulationManager::Status;
    WaveStatusView view;

    if (! inputs.settings.enabled)
    {
        view.tone = WaveStatusTone::off;
        view.title = ui ("低域の計算は Off です");
        view.detail = ui ("On にすると、低い周波数を波動音響（FDTD）で計算して、幾何音響の IR と合成します。部屋と周波数によっては数秒から数十秒かかります");
        return view;
    }

    if (inputs.status == Status::computing && inputs.stage == Stage::waitingForWaveSimulation)
    {
        view.tone = WaveStatusTone::computing;
        view.title = ui ("低域の計算の順番を待っています");
        view.detail = ui ("ほかのインスタンスの低域の計算が終わるのを待っています（経過 ") + durationText (inputs.stageElapsedSeconds)
                    + ui ("）。それまでは前の IR が鳴っています");
        view.showCancel = true;
        return view;
    }

    if (inputs.status == Status::computing && inputs.stage == Stage::waveSimulation)
    {
        const auto progress = juce::jlimit (0.0, 1.0, inputs.progress);
        view.tone = WaveStatusTone::computing;
        view.progress = progress;
        view.title = ui ("低域を計算中 ") + juce::String (juce::roundToInt (progress * 100.0)) + " %";
        view.detail = ui ("経過 ") + durationText (inputs.stageElapsedSeconds) + ui ("、残り ") + remainingTimeText (inputs.stageElapsedSeconds, progress)
                    + ui ("（進捗からの見込み）。それまでは前の IR が鳴っています");
        view.showCancel = true;
        return view;
    }

    if (inputs.status == Status::error)
    {
        view.tone = WaveStatusTone::error;
        view.title = ui ("エラー");
        view.detail = ui ("計算がエラーで終わりました（理由はヘッダーに出ています）");
        return view;
    }

    if (inputs.editPending || inputs.status == Status::computing || ! inputs.offeredIsCurrent || ! inputs.offered)
    {
        view.tone = WaveStatusTone::computing;
        view.title = ui ("計算中");
        view.detail = ui ("新しい IR ができると、ここに結果を出します。それまでは前の IR が鳴っています");
        return view;
    }

    // Made, but not taken by the audio thread yet: nothing below may say
    // that it sounds (a review of LF-Step 7b).
    if (! inputs.offeredSounds)
    {
        view.tone = WaveStatusTone::computing;
        view.title = ui ("IR を切り替え中");
        view.detail = ui ("オーディオの処理が新しい IR を受け取るのを待っています。それまでは前の IR が鳴っています");
        return view;
    }

    const auto& report = *inputs.offered;
    if (report.outcome == WaveAcousticsOutcome::combined)
    {
        view.tone = WaveStatusTone::combined;
        // The audition (LF-Step 7b): the IR offered may be one of the two the
        // hybrid IR is made from.
        const auto audition = inputs.offeredAudition.value_or (WaveAudition::hybrid);
        view.title = audition == WaveAudition::geometricOnly ? ui ("聴き比べ: 幾何音響だけの IR が鳴っています")
                   : audition == WaveAudition::waveOnly      ? ui ("聴き比べ: 低域だけの IR が鳴っています")
                                                             : ui ("低域を含む IR が鳴っています");
        view.detail = ui ("クロスオーバー ") + hertzText (report.crossoverHz)
                    + (report.crossoverMode == CrossoverMode::automatic ? ui ("（Auto）") : ui ("（Manual）"));
        if (const auto lowered = loweringText (report); lowered.isNotEmpty())
            view.detail << ui ("。予算に収めるため下げました: ") << lowered;
        if (report.fromCache)
            view.detail << ui ("。キャッシュの結果から作りました");
        if (audition != WaveAudition::hybrid)
            view.detail << ui ("。「合成」に戻すと、低域を含む IR が鳴ります");
        return view;
    }

    view.tone = WaveStatusTone::geometric;
    view.title = ui ("幾何音響だけの IR が鳴っています");
    view.detail = waveOutcomeText (report.outcome);
    switch (report.outcome)
    {
        case WaveAcousticsOutcome::overBudget:
        case WaveAcousticsOutcome::noCrossoverFits:
            if (report.estimate)
            {
                view.detail << ui ("。") << (report.outcome == WaveAcousticsOutcome::noCrossoverFits ? ui ("80 Hz の見積もり: ") : ui ("見積もり: "))
                            << overBudgetText (*report.estimate, report.budget, inputs.lastSpeed);
                // Manual only: Auto over its budget at 80 Hz would, with the
                // limit lifted, compute at its estimate, not at 80 Hz.
                view.showComputeOverBudget = report.outcome == WaveAcousticsOutcome::overBudget
                                          && report.estimate->budgetCheck == WaveFieldBudgetCheck::overCellUpdates && ! inputs.settings.allowOverBudget;
            }
            break;
        case WaveAcousticsOutcome::cancelled:
        case WaveAcousticsOutcome::threadsUnavailable:
        case WaveAcousticsOutcome::waveFailed:
        case WaveAcousticsOutcome::hybridFailed:
        case WaveAcousticsOutcome::notFinite:
            view.showRecalculate = true;
            break;
        case WaveAcousticsOutcome::off:
        case WaveAcousticsOutcome::combined:
        case WaveAcousticsOutcome::notComputable:
        case WaveAcousticsOutcome::stopped:
            break;
    }
    return view;
}

WaveStatusInputs readWaveStatus (SpatialReverbProcessor& processor)
{
    auto& simulation = processor.simulation();
    WaveStatusInputs inputs;
    inputs.settings = processor.spaceSettings().waveAcoustics;
    // The status first: a stage read after it is at least as new, and the
    // stage's start is stored before the stage.
    inputs.status = simulation.status();
    inputs.stage = simulation.stage();
    inputs.progress = simulation.waveSimulationProgress();
    inputs.stageElapsedSeconds = std::max (0.0, std::chrono::duration<double> (Clock::now() - simulation.waveStageStart()).count());
    inputs.editPending = processor.hasPendingSpaceRequest();
    // The generation offered before the one adopted: a slot adopted after
    // the first read is at least as new.
    const auto offeredGeneration = simulation.offeredGeneration();
    inputs.offeredSounds = simulation.soundingGeneration() >= offeredGeneration;
    inputs.offered = simulation.offeredWaveReport();
    const auto offered = simulation.offeredSettings();
    inputs.offeredIsCurrent = offered && sameImpulseResponseInputs (*offered, processor.spaceSettings());
    inputs.lastSpeed = simulation.lastWaveSpeed();
    inputs.offeredAudition = simulation.offeredAudition();
    return inputs;
}

// ---- The values ----

juce::String gridText (const WaveFieldGridSummary& grid)
{
    return juce::String (grid.cellCounts[0]) + ui (" × ") + juce::String (grid.cellCounts[1]) + ui (" × ") + juce::String (grid.cellCounts[2]) + " = "
         + countText (static_cast<double> (grid.cellCount)) + ui (" セル");
}

std::vector<WaveValueRow> waveValueRows (const WaveDisplay& display)
{
    const auto& report = display.report;
    const auto automatic = report.crossoverMode == CrossoverMode::automatic;
    const auto crossover = report.crossoverHz;
    std::vector<WaveValueRow> rows;

    rows.push_back ({ ui ("クロスオーバー"), hertzText (crossover) + (automatic ? ui ("（Auto）") : ui ("（Manual）")),
                      ui ("この周波数のあたりで、低域 IR と幾何音響の IR を入れ替えます") });
    if (automatic && report.automatic)
    {
        const auto& estimate = *report.automatic;
        rows.push_back ({ ui ("Auto の推定"),
                          hertzText (estimate.crossoverHz) + ui ("（シュレーダー周波数 ") + hertzText (estimate.schroederFrequencyHz) + ui (" × ")
                              + juce::String (estimate.multiplier, 1) + ui ("）"),
                          ui ("シュレーダー周波数 f_S = 2000 √(T60 / V)。T60 ") + juce::String (estimate.reverberationTimeSeconds, 2)
                              + ui (" 秒（125 Hz と 250 Hz の Eyring の残響時間の平均）、V ") + juce::String (estimate.volumeM3, 1)
                              + ui (" m³。80〜500 Hz に収めます") });
        if (report.loweredSteps > 0)
            rows.push_back ({ ui ("予算での縮退"), loweringText (report), ui ("予算に収めるため、1/24 オクターブずつ下げました") });
    }
    rows.push_back ({ ui ("遷移域"), hertzText (crossoverTransitionLowerHz (crossover)) + ui ("〜") + hertzText (crossoverTransitionUpperHz (crossover)),
                      ui ("低域 IR から幾何音響の IR へ移る範囲（(2 − √2) f_c〜√2 f_c）") });
    if (display.hasWave)
        rows.push_back ({ ui ("有効帯域"), hertzText (display.band.lowerHz) + ui ("〜") + hertzText (display.band.flatUpperHz),
                          ui ("低域 IR が平らな範囲。下端は高域通過の −3 dB、上端は f_max × 2^(−1/3)。f_max より上は残しません") });
    else
        rows.push_back ({ ui ("有効帯域"), ui ("—（") + missingWaveText (report) + ui ("）"), {} });

    const auto fromKept = report.maximumFrequencyHz > 0.0 && ! sameFrequency (report.maximumFrequencyHz, defaultWaveMaximumFrequency (crossover));
    rows.push_back ({ ui ("上限周波数 f_max"), hertzText (display.highHz) + (fromKept ? ui ("（キャッシュの結果のもの）") : ui ("（2 × f_c）")),
                      ui ("格子はこの周波数の波長に 8 点を置きます。クロスオーバーを下げたときは、キャッシュにある高い f_max の結果を使います") });
    rows.push_back ({ ui ("1 波長あたりの点数"), ui ("8 点"), ui ("f_max の波長あたりの格子点の数（固定）") });

    const auto& estimate = report.estimate;
    const auto grid = report.grid.cellCount > 0 ? report.grid : (estimate ? estimate->grid : WaveFieldGridSummary {});
    if (grid.cellCount > 0)
    {
        rows.push_back ({ ui ("格子"), gridText (grid), ui ("部屋の格子のセルの数（x × y × z）") });
        rows.push_back ({ ui ("格子間隔"),
                          "x " + juce::String (grid.spacingM[0] * 100.0, 1) + ui ("、y ") + juce::String (grid.spacingM[1] * 100.0, 1) + ui ("、z ")
                              + juce::String (grid.spacingM[2] * 100.0, 1) + " cm",
                          ui ("各軸の長さをセルの数で割った値") });
    }
    const auto internalRate = display.hasWave ? display.internalSampleRateHz : (estimate ? estimate->sampleRateHz : 0.0);
    if (internalRate > 0.0)
        rows.push_back ({ ui ("内部サンプルレート"), groupedNumber (static_cast<std::uint64_t> (std::llround (internalRate))) + " Hz",
                          ui ("FDTD の時間刻みの逆数") });
    if (estimate)
    {
        rows.push_back ({ ui ("ステップ数"),
                          ui ("部屋 ") + countText (static_cast<double> (estimate->steps)) + ui ("、参照解 ")
                              + countText (static_cast<double> (estimate->referenceSteps)),
                          ui ("参照解は、直接音を引くための自由音場の計算（参照解の格子 ") + countText (static_cast<double> (estimate->referenceGrid.cellCount))
                              + ui (" セル）") });
        rows.push_back ({ ui ("更新の回数"), countText (static_cast<double> (estimate->cellUpdates)) + ui (" 回（") + cellUpdatesLimitText (report.budget) + ui ("）"),
                          ui ("セル数 × ステップ数の、部屋と参照解の和（見積もり）") });
        rows.push_back ({ ui ("メモリ"), bytesText (estimate->memoryBytes) + ui ("（上限 ") + bytesText (report.budget.maxMemoryBytes) + ui ("）"),
                          ui ("計算の作業領域の見積もり。この上限は外せません") });
    }
    if (display.hasWave)
        rows.push_back ({ ui ("キャッシュ"), report.fromCache ? ui ("キャッシュの結果を使いました") : ui ("新しく計算しました"),
                          ui ("低域の結果は、インスタンスごとに 4 件（32 MiB まで）残します。サンプルレート、品質、再生の方式を変えても計算し直しません") });
    rows.push_back ({ ui ("スレッド"), juce::String (report.threadCount), ui ("1 回の計算が使うスレッド（論理コア数の半分、1〜8）。計算はプロセスの中で 1 つずつです") });
    rows.push_back ({ ui ("時間"), ui ("順番待ち ") + secondsValue (display.waitingSeconds) + ui ("、計算 ") + secondsValue (display.simulationSeconds),
                      ui ("計算は、順番を得てから低域 IR ができるまで。キャッシュの結果を使ったときは、低域 IR を作る時間") });
    rows.push_back ({ ui ("計算する長さ"), juce::String (display.settings.irLengthSeconds, 2) + ui (" 秒（IR の長さ）"), ui ("IR の長さに合わせます（固定）") });
    if (display.hasWave && display.lengthTooShort)
        rows.push_back ({ ui ("低域 IR の末尾"), ui ("長さが足りません（末尾 ") + juce::String (display.tailDecayDb, 1) + " dB）",
                          ui ("IR の長さのうちに低域の響きが −60 dB まで下がらず、末尾のフェードで切れています") });

    rows.push_back ({ ui ("125 Hz より下の吸音率"), ui ("125 Hz の値を使っています（外挿）"),
                      ui ("材質のデータは 125 Hz からなので、それより下の壁は 125 Hz の吸音率で当てはめます") });
    juce::String limited;
    for (std::size_t face = 0; face < faceCount; ++face)
    {
        const auto& bands = display.limitedBandsHz[face];
        if (bands.empty())
            continue;
        juce::String list;
        for (const auto band : bands)
            list << (list.isEmpty() ? juce::String() : ui ("、")) << (band >= 1000.0 ? juce::String (juce::roundToInt (band / 1000.0)) + " kHz" : juce::String (juce::roundToInt (band)) + " Hz");
        limited << (limited.isEmpty() ? juce::String() : ui ("。")) << faceName (static_cast<Face> (face)) << ui ("（") << list << ui ("）");
    }
    const auto limit = juce::String (absorptionLimit, 3);
    rows.push_back ({ ui ("吸音率の頭打ち"), limited.isEmpty() ? ui ("なし") : limited,
                      limit + ui (" を超える吸音率は ") + limit + ui (" として壁を当てはめます（125 Hz〜1 kHz の帯域。局所反応の壁の限界）") });
    return rows;
}

} // namespace spatial::plugin
