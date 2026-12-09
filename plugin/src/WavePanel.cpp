#include "WavePanel.h"

#include "AnalysisGeometry.h"
#include "EditorTheme.h"
#include "PluginProcessor.h"

#include <spatial/WavWriter.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <span>

namespace spatial::plugin
{

namespace
{
constexpr int rowHeight = 24;
constexpr int rowGap = 2;
constexpr int headingHeight = 24;
constexpr int sidePadding = 2;
constexpr int spectrumHeight = 190;
constexpr int modeRowHeight = 15;
constexpr int modeVisibleRows = 10;
constexpr int valueRowHeight = 16;
constexpr int valueNameWidth = 132;
constexpr double spectrumRangeDb = 60.0;
constexpr int crossoverModeRadioGroup = 0x5741;
constexpr int auditionRadioGroup = 0x5742;
constexpr int decayBandRadioGroup = 0x5743;
constexpr int fieldKindRadioGroup = 0x5744;
constexpr int auditionLabelWidth = 92;
constexpr int decayPlotHeight = 150;
constexpr int decayRowHeight = 16;
constexpr int decayNameWidth = 92;
constexpr double decayRangeDb = 60.0;

const juce::Colour geometricColour { 0xff9aa3b2 };
const juce::Colour waveColour = theme::earlyPart;
const juce::Colour hybridColour = theme::accent;

juce::TextLayout makeLayout (const juce::String& text, const juce::Font& font, juce::Colour colour, float width)
{
    juce::AttributedString attributed;
    attributed.append (text, font, colour);
    attributed.setWordWrap (juce::AttributedString::byWord);
    juce::TextLayout layout;
    layout.createLayout (attributed, width);
    return layout;
}

int textHeight (const juce::String& text, const juce::Font& font, int width)
{
    if (text.isEmpty())
        return 0;
    return static_cast<int> (std::ceil (makeLayout (text, font, theme::primaryText, static_cast<float> (width)).getHeight()));
}

juce::Font detailFont()
{
    return juce::Font (uiFont (theme::smallFontHeight + 0.5f));
}

juce::Colour toneColour (WaveStatusTone tone)
{
    switch (tone)
    {
        case WaveStatusTone::off:
            return theme::secondaryText;
        case WaveStatusTone::computing:
            return theme::accent;
        case WaveStatusTone::combined:
            return theme::ready;
        case WaveStatusTone::geometric:
            return theme::warning;
        case WaveStatusTone::error:
            return theme::error;
    }
    return theme::secondaryText;
}

bool sameView (const WaveStatusView& a, const WaveStatusView& b)
{
    const auto sameProgress = a.progress.has_value() == b.progress.has_value()
                           && (! a.progress || std::abs (*a.progress - *b.progress) < 0.0005);
    return a.tone == b.tone && a.title == b.title && a.detail == b.detail && sameProgress && a.showCancel == b.showCancel
        && a.showRecalculate == b.showRecalculate && a.showComputeOverBudget == b.showComputeOverBudget;
}

juce::String kindText (RoomModeKind kind)
{
    switch (kind)
    {
        case RoomModeKind::axial:
            return ui ("軸");
        case RoomModeKind::tangential:
            return ui ("接線");
        case RoomModeKind::oblique:
            return ui ("斜め");
    }
    return {};
}

juce::String orderText (const ModeOrder& order)
{
    return "(" + juce::String (order[0]) + ", " + juce::String (order[1]) + ", " + juce::String (order[2]) + ")";
}

// "31.5 Hz", "63 Hz".
juce::String decayBandLabel (std::size_t band)
{
    const auto hertz = lowDecayNominalFrequenciesHz[band];
    return (std::abs (hertz - std::round (hertz)) > 1e-9 ? juce::String (hertz, 1) : juce::String (juce::roundToInt (hertz))) + " Hz";
}

juce::String decayBandTooltip (std::size_t band)
{
    const auto lower = lowDecayBandLowerEdgeHz (band);
    const auto upper = lowDecayExactFrequenciesHz[band] * std::pow (10.0, 0.15);
    return decayBandLabel (band) + ui (" のオクターブ帯域（") + juce::String (juce::roundToInt (lower)) + ui ("〜") + juce::String (juce::roundToInt (upper))
         + ui (" Hz。境目は隣の帯域と 1/3 オクターブ重なる）。音響分析のタブの帯域を下へ延ばしたもので、125 Hz の帯域も 0 Hz からではありません");
}

juce::String axisLabel (double frequencyHz)
{
    // juce::String (value, 0) would write every digit it needs.
    return frequencyHz >= 1000.0 ? juce::String (juce::roundToInt (frequencyHz / 1000.0)) + "k" : juce::String (juce::roundToInt (frequencyHz));
}
} // namespace

// ---- The spectra ----

class WavePanel::SpectrumPlot final : public juce::Component,
                                      public juce::SettableTooltipClient
{
public:
    explicit SpectrumPlot (WavePanel& ownerIn) : owner (ownerIn)
    {
        setTooltip (ui ("モノラルの Wet の IR（直接音を含まない）の振幅スペクトル。個別には正規化しません（0 dB は 1 m の自由音場）。"
                        "帯は遷移域、縦の線はクロスオーバー"));
    }

    [[nodiscard]] juce::Rectangle<float> lineArea() const
    {
        return getLocalBounds().toFloat().withTrimmedLeft (34.0f).withTrimmedRight (6.0f).withTrimmedTop (18.0f).withTrimmedBottom (16.0f);
    }

    void paint (juce::Graphics& g) override
    {
        const auto area = lineArea();
        g.setColour (theme::background);
        g.fillRect (area);
        const auto* display = owner.shown.get();
        if (display == nullptr || display->frequenciesHz.empty())
        {
            g.setColour (theme::grid);
            g.drawRect (area, 1.0f);
            return;
        }

        const auto lowHz = display->frequenciesHz.front();
        const auto highHz = display->frequenciesHz.back();
        auto highest = -200.0;
        for (const auto* levels : { &display->geometricDb, &display->waveDb, &display->hybridDb })
            for (const auto level : *levels)
                if (std::isfinite (level))
                    highest = std::max (highest, level);
        const auto topDb = std::ceil (highest / 10.0) * 10.0;

        // The transition band and the crossover.
        const auto crossoverHz = display->report.crossoverHz;
        if (crossoverHz > 0.0)
        {
            const auto left = frequencyToX (std::max (lowHz, crossoverTransitionLowerHz (crossoverHz)), lowHz, highHz, area);
            const auto right = frequencyToX (std::min (highHz, crossoverTransitionUpperHz (crossoverHz)), lowHz, highHz, area);
            g.setColour (theme::accent.withAlpha (0.10f));
            g.fillRect (juce::Rectangle<float> (left, area.getY(), std::max (0.0f, right - left), area.getHeight()));
        }

        // The axes.
        g.setFont (uiFont (theme::smallFontHeight - 1.0f));
        for (auto db = topDb; db >= topDb - spectrumRangeDb - 1e-9; db -= 10.0)
        {
            const auto y = decibelsToY (db, topDb, spectrumRangeDb, area);
            g.setColour (theme::grid);
            g.drawHorizontalLine (juce::roundToInt (y), area.getX(), area.getRight());
            g.setColour (theme::secondaryText);
            g.drawText (juce::String (juce::roundToInt (db)), juce::Rectangle<float> (area.getX() - 32.0f, y - 6.0f, 28.0f, 12.0f),
                        juce::Justification::centredRight);
        }
        // The unit at the right end; a frequency label that would touch it
        // is left out (its line stays).
        const auto unitBox = juce::Rectangle<float> (area.getRight() - 16.0f, area.getBottom() + 1.0f, 16.0f, 13.0f);
        for (const auto frequency : { 20.0, 50.0, 100.0, 200.0, 500.0, 1000.0 })
        {
            if (frequency < lowHz - 1e-9 || frequency > highHz + 1e-9)
                continue;
            const auto x = frequencyToX (frequency, lowHz, highHz, area);
            g.setColour (theme::grid);
            g.drawVerticalLine (juce::roundToInt (x), area.getY(), area.getBottom());
            const auto label = axisLabel (frequency);
            const auto labelWidth = 7.0f * static_cast<float> (label.length()) + 2.0f;
            const auto box = juce::Rectangle<float> (x - 0.5f * labelWidth, area.getBottom() + 1.0f, labelWidth, 13.0f);
            if (box.getRight() > unitBox.getX() - 2.0f)
                continue;
            g.setColour (theme::secondaryText);
            g.drawText (label, box, juce::Justification::centredTop);
        }
        g.setColour (theme::secondaryText);
        g.drawText ("Hz", unitBox, juce::Justification::centredRight);
        if (crossoverHz > 0.0 && crossoverHz <= highHz)
        {
            const auto x = frequencyToX (crossoverHz, lowHz, highHz, area);
            g.setColour (theme::accent.withAlpha (0.7f));
            const float dashes[] { 4.0f, 3.0f };
            g.drawDashedLine (juce::Line<float> (x, area.getY(), x, area.getBottom()), dashes, 2, 1.0f);
        }

        // The curves: the geometric IR under the others.
        g.saveState();
        g.reduceClipRegion (area.toNearestInt());
        for (const auto& [levels, colour, width] : { std::tuple { &display->geometricDb, geometricColour, 1.2f },
                                                     std::tuple { &display->waveDb, waveColour, 1.4f },
                                                     std::tuple { &display->hybridDb, hybridColour, 1.6f } })
        {
            if (levels->empty())
                continue;
            const auto points = spectrumPoints (display->frequenciesHz, *levels, lowHz, highHz, topDb, spectrumRangeDb, area);
            g.setColour (colour);
            g.strokePath (pathThrough (points), juce::PathStrokeType (width));
        }
        g.restoreState();
        g.setColour (theme::grid);
        g.drawRect (area, 1.0f);

        // The legend, above the plot.
        g.setFont (uiFont (theme::smallFontHeight));
        auto legend = getLocalBounds().toFloat().withTrimmedLeft (34.0f).removeFromTop (16.0f);
        for (const auto& [levels, colour, name] : { std::tuple { &display->geometricDb, geometricColour, ui ("幾何音響") },
                                                    std::tuple { &display->waveDb, waveColour, ui ("低域 IR") },
                                                    std::tuple { &display->hybridDb, hybridColour, ui ("合成") } })
        {
            if (levels->empty())
                continue;
            g.setColour (colour);
            g.fillRect (legend.removeFromLeft (10.0f).withSizeKeepingCentre (10.0f, 2.5f));
            legend.removeFromLeft (4.0f);
            g.drawText (name, legend.removeFromLeft (62.0f), juce::Justification::centredLeft);
        }
        g.setColour (theme::secondaryText);
        g.drawFittedText (ui ("dB（0 dB = 1 m の自由音場）"), legend.toNearestInt(), juce::Justification::centredRight, 1, 0.7f);
    }

private:
    WavePanel& owner;
};

// ---- The mode table ----

class WavePanel::ModeTable final : public juce::Component
{
public:
    explicit ModeTable (WavePanel& ownerIn) : owner (ownerIn) {}

    void paint (juce::Graphics& g) override
    {
        g.setFont (uiFont (theme::smallFontHeight));
        const auto half = getWidth() / 2;
        for (int row = 0; row < owner.modeRowCount(); ++row)
        {
            const auto y = row * modeRowHeight;
            if (row % 2 == 1)
            {
                g.setColour (theme::field.withAlpha (0.35f));
                g.fillRect (0, y, getWidth(), modeRowHeight);
            }
            g.setColour (theme::primaryText);
            g.drawText (owner.theoryCell (row), juce::Rectangle<int> (4, y, half - 8, modeRowHeight), juce::Justification::centredLeft);
            g.setColour (waveColour);
            g.drawText (owner.peakCell (row), juce::Rectangle<int> (half + 4, y, half - 8, modeRowHeight), juce::Justification::centredLeft);
        }
        g.setColour (theme::panelBorder);
        g.drawVerticalLine (half, 0.0f, static_cast<float> (getHeight()));
    }

private:
    WavePanel& owner;
};

// ---- The decay of the low bands (LF-Step 7b) ----

class WavePanel::DecayPlot final : public juce::Component,
                                   public juce::SettableTooltipClient
{
public:
    explicit DecayPlot (WavePanel& ownerIn) : owner (ownerIn)
    {
        setTooltip (ui ("選んだ帯域の EDC（シュレーダーの積分）。モノラルの Wet の IR（直接音を含まない）から、音響分析のタブと同じ方法で求めます。"
                        "どの曲線も時刻 0 で 0 dB です（レベルの違いは周波数特性で見ます）"));
    }

    [[nodiscard]] juce::Rectangle<float> lineArea() const
    {
        return getLocalBounds().toFloat().withTrimmedLeft (34.0f).withTrimmedRight (6.0f).withTrimmedTop (18.0f).withTrimmedBottom (16.0f);
    }

    void paint (juce::Graphics& g) override
    {
        const auto area = lineArea();
        g.setColour (theme::background);
        g.fillRect (area);
        const auto* display = owner.shown.get();
        const auto rows = owner.decayRows();
        const auto band = owner.selectedDecayBand;
        if (display == nullptr || rows.empty())
        {
            drawGrid (g, area);
            return;
        }

        // The time axis up to where the longest curve ends, within the IR.
        auto longest = 0.0;
        for (const auto& row : rows)
            longest = std::max (longest, static_cast<double> (row.decay->edcDb[band].size()) * row.decay->edcStepSeconds);
        const auto axisSeconds = std::min (std::max (0.1, niceCeiling (longest)), std::max (0.1, display->settings.irLengthSeconds));
        drawTimeAxis (g, area, axisSeconds);
        drawDecibelAxis (g, area, 0.0, decayRangeDb, 10.0);

        g.saveState();
        g.reduceClipRegion (area.toNearestInt());
        auto width = 1.2f;
        for (const auto& row : rows)
        {
            const auto points = edcPoints (row.decay->edcDb[band], row.decay->edcStepSeconds, axisSeconds, area, decayRangeDb);
            g.setColour (row.colour);
            g.strokePath (pathThrough (points), juce::PathStrokeType (width));
            width += 0.2f;
        }
        g.restoreState();
        drawGrid (g, area);

        g.setFont (uiFont (theme::smallFontHeight));
        auto legend = getLocalBounds().toFloat().withTrimmedLeft (34.0f).removeFromTop (16.0f);
        for (const auto& row : rows)
        {
            g.setColour (row.colour);
            g.fillRect (legend.removeFromLeft (10.0f).withSizeKeepingCentre (10.0f, 2.5f));
            legend.removeFromLeft (4.0f);
            g.drawText (row.name, legend.removeFromLeft (62.0f), juce::Justification::centredLeft);
        }
        g.setColour (theme::secondaryText);
        g.drawFittedText (decayBandLabel (band) + ui ("、dB"), legend.toNearestInt(), juce::Justification::centredRight, 1, 0.7f);
    }

private:
    WavePanel& owner;
};

// ---- WavePanel ----

WavePanel::WavePanel (SpatialReverbProcessor& processorIn)
    : processor (processorIn),
      crossover (ui ("周波数"), "Hz", "wave_crossover", 0),
      decayPlot (std::make_unique<DecayPlot> (*this)),
      spectrum (std::make_unique<SpectrumPlot> (*this)),
      modeTable (std::make_unique<ModeTable> (*this))
{
    enabled.setButtonText (ui ("低域を波動音響（FDTD）で計算する"));
    enabled.setComponentID ("wave_enabled");
    enabled.setTooltip (ui ("On にすると、低い周波数を FDTD で計算し、幾何音響の IR とクロスオーバーで合成します。変えるとすぐ計算し直します"));
    enabled.onClick = [this] { edit ([this] (WaveAcousticsSettings& settings) { settings.enabled = enabled.getToggleState(); }, true); };
    addAndMakeVisible (enabled);

    modeLabel.setText (ui ("クロスオーバー"), juce::dontSendNotification);
    modeLabel.setFont (uiFont (theme::bodyFontHeight));
    modeLabel.setColour (juce::Label::textColourId, theme::secondaryText);
    addAndMakeVisible (modeLabel);
    for (auto* button : { &automatic, &manual })
    {
        button->setClickingTogglesState (true);
        button->setRadioGroupId (crossoverModeRadioGroup);
        addAndMakeVisible (*button);
    }
    automatic.setButtonText ("Auto");
    automatic.setComponentID ("wave_auto");
    automatic.setConnectedEdges (juce::Button::ConnectedOnRight);
    automatic.setTooltip (ui ("空間から決めます（シュレーダー周波数の 2 倍、80〜500 Hz）。予算を超えるときは 80 Hz まで下げます"));
    manual.setButtonText ("Manual");
    manual.setComponentID ("wave_manual");
    manual.setConnectedEdges (juce::Button::ConnectedOnLeft);
    manual.setTooltip (ui ("下の周波数を使います。予算を超えるときは値を変えずに、幾何音響だけの IR にします"));
    automatic.onClick = [this] {
        if (automatic.getToggleState())
            edit ([] (WaveAcousticsSettings& settings) { settings.crossoverMode = CrossoverMode::automatic; }, true);
    };
    manual.onClick = [this] {
        if (manual.getToggleState())
            edit ([] (WaveAcousticsSettings& settings) { settings.crossoverMode = CrossoverMode::manual; }, true);
    };

    crossover.slider.setRange (CrossoverSettings::minFrequencyHz, CrossoverSettings::maxFrequencyHz, 1.0);
    crossover.slider.setSkewFactorFromMidPoint (200.0);
    crossover.slider.setTooltip (ui ("Manual のクロスオーバー周波数（80〜500 Hz）。最後の変更から 250 ms たってから計算します"));
    crossover.onEdit = [this] (double value) { edit ([value] (WaveAcousticsSettings& settings) { settings.crossoverHz = value; }, false); };
    addAndMakeVisible (crossover);
    automaticNote.setText (ui ("Auto では使いません"), juce::dontSendNotification);
    automaticNote.setFont (uiFont (theme::smallFontHeight));
    automaticNote.setColour (juce::Label::textColourId, theme::secondaryText);
    addChildComponent (automaticNote);

    overBudget.setButtonText (ui ("更新の回数の上限を外す"));
    overBudget.setComponentID ("wave_allow_over_budget");
    overBudget.setTooltip (ui ("1 回の計算の更新の回数の上限（3 × 10¹⁰ 回）を外します。メモリの上限（512 MiB）は外しません。"
                               "大きい部屋では数分かかることがあります。外したままにしておくと、プロジェクトに保存されます"));
    overBudget.onClick = [this] { edit ([this] (WaveAcousticsSettings& settings) { settings.allowOverBudget = overBudget.getToggleState(); }, true); };
    addAndMakeVisible (overBudget);

    cancel.setButtonText (ui ("中止"));
    cancel.setComponentID ("wave_cancel");
    cancel.setTooltip (ui ("低域の計算（か、その順番待ち）を止めて、幾何音響だけの IR にします。同じ設定では、再計算を押すまで計算しません"));
    cancel.onClick = [this] { processor.cancelWaveSimulation(); };
    recalculate.setButtonText (ui ("再計算"));
    recalculate.setComponentID ("wave_recalculate");
    recalculate.setTooltip (ui ("いまの設定で低域をもう一度計算します"));
    recalculate.onClick = [this] { processor.recalculateWave(); };
    computeOverBudget.setButtonText (ui ("予算を超えて計算する"));
    computeOverBudget.setComponentID ("wave_compute_over_budget");
    computeOverBudget.setTooltip (ui ("「更新の回数の上限を外す」を On にして計算します。メモリの上限は外しません"));
    computeOverBudget.onClick = [this] { edit ([] (WaveAcousticsSettings& settings) { settings.allowOverBudget = true; }, true); };
    for (auto* button : { &cancel, &recalculate, &computeOverBudget })
        addChildComponent (*button);

    // The audition (LF-Step 7b).
    auditionLabel.setText (ui ("聴き比べ"), juce::dontSendNotification);
    auditionLabel.setFont (uiFont (theme::bodyFontHeight));
    auditionLabel.setColour (juce::Label::textColourId, theme::secondaryText);
    addAndMakeVisible (auditionLabel);
    const auto auditionTooltip = ui ("鳴らす IR を選びます。合成と、その材料の幾何音響だけ、低域だけを聴き比べます（どれも同じ計算の結果から作り、"
                                     "個別には正規化しません）。保存はしません。オフラインの書き出しも、選んだ IR で行います。低域が入った IR が鳴っているときだけ選べます");
    for (const auto& [button, audition, text, id] : { std::tuple { &auditionHybrid, WaveAudition::hybrid, ui ("合成"), "wave_audition_hybrid" },
                                                      std::tuple { &auditionGeometric, WaveAudition::geometricOnly, ui ("幾何音響だけ"),
                                                                   "wave_audition_geometric" },
                                                      std::tuple { &auditionWave, WaveAudition::waveOnly, ui ("低域だけ"), "wave_audition_wave" } })
    {
        button->setButtonText (text);
        button->setComponentID (id);
        button->setClickingTogglesState (true);
        button->setRadioGroupId (auditionRadioGroup);
        button->setTooltip (auditionTooltip);
        button->onClick = [this, clicked = button, chosen = audition] {
            if (clicked->getToggleState())
                setAudition (chosen);
        };
        addAndMakeVisible (*button);
    }
    auditionHybrid.setConnectedEdges (juce::Button::ConnectedOnRight);
    auditionGeometric.setConnectedEdges (juce::Button::ConnectedOnLeft | juce::Button::ConnectedOnRight);
    auditionWave.setConnectedEdges (juce::Button::ConnectedOnLeft);

    // The bands of the decay (LF-Step 7b).
    for (std::size_t band = 0; band < lowDecayBandCount; ++band)
    {
        auto& button = decayBandButtons[band];
        button.setButtonText (decayBandLabel (band));
        button.setComponentID ("wave_decay_band_" + juce::String (static_cast<int> (band)));
        button.setClickingTogglesState (true);
        button.setRadioGroupId (decayBandRadioGroup);
        button.setTooltip (decayBandTooltip (band));
        button.setConnectedEdges ((band > 0 ? juce::Button::ConnectedOnLeft : 0) | (band + 1 < lowDecayBandCount ? juce::Button::ConnectedOnRight : 0));
        button.onClick = [this, band] {
            if (decayBandButtons[band].getToggleState())
                setDecayBand (band);
        };
        addChildComponent (button);
    }
    addChildComponent (*decayPlot);

    exportWave.setButtonText (ui ("低域 IR を書き出す…"));
    exportWave.setComponentID ("wave_export");
    exportWave.setTooltip (ui ("低域 IR（直接音を引いたもの。合成はしない）を 32 bit float の WAV に書き出します。チャンネルは Wet の出力と同じ"));
    exportWave.onClick = [this] { startExport(); };
    addChildComponent (exportWave);

    // The field (LF-Step 7c): the kind, the frequency, the playback and the
    // time, kept by the processor for the session.
    for (const auto& [button, kind, text, id] : { std::tuple { &fieldLevel, WaveFieldKind::level, ui ("周波数"), "wave_field_level" },
                                                  std::tuple { &fieldTime, WaveFieldKind::time, ui ("時間"), "wave_field_time" } })
    {
        button->setButtonText (text);
        button->setComponentID (id);
        button->setClickingTogglesState (true);
        button->setRadioGroupId (fieldKindRadioGroup);
        button->onClick = [this, clicked = button, chosen = kind] {
            if (clicked->getToggleState())
                changeFieldView ([chosen] (WaveFieldViewState& state) { state.kind = chosen; });
        };
        addChildComponent (*button);
    }
    fieldLevel.setConnectedEdges (juce::Button::ConnectedOnRight);
    fieldTime.setConnectedEdges (juce::Button::ConnectedOnLeft);
    fieldLevel.setTooltip (ui ("周波数ごとのレベルの分布（その周波数の定常の応答。1 m の自由音場が 0 dB）"));
    fieldTime.setTooltip (ui ("励振の中心から 200 ms までの音圧の動き（1 ms ごと）"));
    fieldFrequency.setComponentID ("wave_field_frequency");
    fieldFrequency.setTooltip (ui ("剛壁の箱の低いモード 16 個の周波数と、20 Hz から 1/6 オクターブごとの周波数（クロスオーバー周波数まで）"));
    fieldFrequency.onChange = [this] {
        const auto id = fieldFrequency.getSelectedId();
        if (id <= 0 || fieldListed == nullptr || fieldListed->slices == nullptr)
            return;
        const auto& frequencies = fieldListed->slices->request.frequencies;
        const auto q = static_cast<std::size_t> (id - 1);
        if (q < frequencies.size())
            changeFieldView ([hertz = frequencies[q].frequencyHz] (WaveFieldViewState& state) { state.frequencyHz = hertz; });
    };
    addChildComponent (fieldFrequency);
    fieldPlay.setComponentID ("wave_field_play");
    fieldPlay.setClickingTogglesState (false);
    fieldPlay.setTooltip (ui ("画面の更新 1 回（30 分の 1 秒）に 1 フレームずつ、繰り返して動かします"));
    fieldPlay.onClick = [this] { changeFieldView ([] (WaveFieldViewState& state) { state.playing = ! state.playing; }); };
    addChildComponent (fieldPlay);
    fieldTimeBar.setComponentID ("wave_field_time_slider");
    fieldTimeBar.setSliderStyle (juce::Slider::LinearHorizontal);
    fieldTimeBar.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    fieldTimeBar.setRange (0.0, 1.0, 1.0);
    fieldTimeBar.setTooltip (ui ("励振の中心からの時間"));
    fieldTimeBar.onValueChange = [this] {
        const auto frame = static_cast<std::size_t> (std::max (0.0, fieldTimeBar.getValue()));
        changeFieldView ([frame] (WaveFieldViewState& state) { state.frame = frame; });
    };
    addChildComponent (fieldTimeBar);

    addChildComponent (*spectrum);
    modeViewport.setViewedComponent (modeTable.get(), false);
    modeViewport.setScrollBarsShown (true, false);
    modeViewport.setScrollBarThickness (7);
    addChildComponent (modeViewport);

    showSettings();
    update();
}

WavePanel::~WavePanel() = default;

void WavePanel::edit (const std::function<void (WaveAcousticsSettings&)>& change, bool now)
{
    auto settings = processor.spaceSettings();
    change (settings.waveAcoustics);
    if (now)
        processor.setSpaceSettingsNow (settings);
    else
        processor.editSpaceSettings (settings);
    showSettings();
    update();
}

void WavePanel::setAudition (WaveAudition audition)
{
    auto settings = processor.spaceSettings();
    settings.audition = audition;
    // At once, as the playback mode: it only chooses among IRs made from the
    // same results.
    processor.setSpaceSettingsNow (settings);
    showSettings();
    update();
}

juce::TextButton& WavePanel::auditionButton (WaveAudition audition) noexcept
{
    switch (audition)
    {
        case WaveAudition::geometricOnly:
            return auditionGeometric;
        case WaveAudition::waveOnly:
            return auditionWave;
        case WaveAudition::hybrid:
            break;
    }
    return auditionHybrid;
}

void WavePanel::setDecayBand (std::size_t band)
{
    selectedDecayBand = std::min (band, lowDecayBandCount - 1);
    for (std::size_t b = 0; b < lowDecayBandCount; ++b)
        decayBandButtons[b].setToggleState (b == selectedDecayBand, juce::dontSendNotification);
    decayPlot->repaint();
    repaint();
}

void WavePanel::showSettings()
{
    // The audition: chosen in the space settings, available while the IR
    // that sounds has its low band: the IR the audio thread took, not the
    // one offered last (SimulationManager::soundingAudition; a review of
    // LF-Step 7b).
    const auto audition = processor.spaceSettings().audition;
    const auto available = processor.spaceSettings().waveAcoustics.enabled && processor.simulation().soundingAudition().has_value();
    for (const auto choice : { WaveAudition::hybrid, WaveAudition::geometricOnly, WaveAudition::waveOnly })
    {
        auto& button = auditionButton (choice);
        button.setToggleState (choice == audition, juce::dontSendNotification);
        button.setEnabled (available);
    }

    const auto& settings = processor.spaceSettings().waveAcoustics;
    enabled.setToggleState (settings.enabled, juce::dontSendNotification);
    automatic.setToggleState (settings.crossoverMode == CrossoverMode::automatic, juce::dontSendNotification);
    manual.setToggleState (settings.crossoverMode == CrossoverMode::manual, juce::dontSendNotification);
    if (std::abs (crossover.value() - settings.crossoverHz) > 1e-9)
        crossover.setValueQuietly (settings.crossoverHz);
    overBudget.setToggleState (settings.allowOverBudget, juce::dontSendNotification);

    const auto manualMode = settings.crossoverMode == CrossoverMode::manual;
    crossover.setEnabled (settings.enabled && manualMode);
    automaticNote.setVisible (! manualMode);
    automatic.setEnabled (settings.enabled);
    manual.setEnabled (settings.enabled);
    overBudget.setEnabled (settings.enabled);
}

void WavePanel::update()
{
    showSettings();

    auto changed = false;
    const auto newStatus = describeWaveStatus (readWaveStatus (processor));
    if (! sameView (newStatus, status))
    {
        status = newStatus;
        changed = true;
    }

    auto& simulation = processor.simulation();
    auto latest = simulation.latestWaveDisplay();
    // By generation, as the analysis: the same space makes another IR at
    // another sample rate or channel count.
    const auto older = latest != nullptr && latest->generation != simulation.offeredGeneration();
    if (latest != shown || older != shownForOlderSettings)
    {
        showDisplay (std::move (latest), older);
        return;
    }

    if (changed)
    {
        resized();
        repaint();
    }
    // The field's choices (the playback moves the time).
    showFieldChoices();
}

void WavePanel::changeFieldView (const std::function<void (WaveFieldViewState&)>& change)
{
    auto state = processor.waveFieldView();
    change (state);
    processor.setWaveFieldView (state);
    showFieldChoices();
}

void WavePanel::showFieldChoices()
{
    const auto& state = processor.waveFieldView();
    const auto* display = shown.get();
    const auto withSlices = display != nullptr && display->slices != nullptr;
    // The box lists the frequencies of the display shown.
    if (display != fieldListed)
    {
        fieldListed = display;
        fieldFrequency.clear (juce::dontSendNotification);
        if (withSlices)
            for (const auto q : waveFieldFrequencyIndexes (*display))
                fieldFrequency.addItem (waveFieldFrequencyText (display->slices->request.frequencies[q]), static_cast<int> (q) + 1);
        const auto frames = withSlices ? display->slices->frameTimesSeconds.size() : 0;
        fieldTimeBar.setRange (0.0, std::max (1.0, static_cast<double> (frames) - 1.0), 1.0);
        fieldTimeBar.setEnabled (frames > 1);
        fieldShownView.reset();
    }
    if (fieldShownView == state)
        return;
    // The kind changes the controls and the note, the frequency the note's
    // scale (its lines too, maybe): both lay the panel out again.
    const auto relaid = ! fieldShownView || fieldShownView->kind != state.kind || std::bit_cast<std::uint64_t> (fieldShownView->frequencyHz) != std::bit_cast<std::uint64_t> (state.frequencyHz);
    fieldShownView = state;
    fieldLevel.setToggleState (state.kind == WaveFieldKind::level, juce::dontSendNotification);
    fieldTime.setToggleState (state.kind == WaveFieldKind::time, juce::dontSendNotification);
    const auto frequency = withSlices ? waveFieldFrequencyIndex (*display, state.frequencyHz) : std::nullopt;
    fieldFrequency.setSelectedId (frequency ? static_cast<int> (*frequency) + 1 : 0, juce::dontSendNotification);
    fieldPlay.setButtonText (state.playing ? ui ("停止") : ui ("再生"));
    const auto frame = withSlices ? waveFieldFrameIndex (*display, state) : std::nullopt;
    fieldTimeBar.setValue (frame ? static_cast<double> (*frame) : 0.0, juce::dontSendNotification);
    if (relaid)
        resized();
    else
        repaint (fieldTimeArea);
}

bool WavePanel::fieldVisible() const
{
    return fieldLevel.isVisible();
}

juce::String WavePanel::fieldTimeText() const
{
    if (shown == nullptr || shown->slices == nullptr)
        return {};
    const auto frame = waveFieldFrameIndex (*shown, processor.waveFieldView());
    return frame ? waveFieldTimeText (shown->slices->frameTimesSeconds[*frame]) : juce::String();
}

juce::String WavePanel::fieldNote() const
{
    if (shown == nullptr)
        return {};
    if (shown->slices == nullptr)
        return shown->hasWave ? ui ("音場はありません") : ui ("音場はありません（") + missingWaveText (shown->report) + ui ("）");
    const auto& slices = *shown->slices;
    auto note = ui ("聴取者を通る 3 つの断面（") + waveFieldPositionText (slices.slices[0]) + ui ("、") + waveFieldPositionText (slices.slices[1])
              + ui ("、") + waveFieldPositionText (slices.slices[2]) + ui ("）を、部屋の図の「音場」で上面・正面・側面の図に出します。");
    const auto cells = [] (std::size_t n) {
        return n > 1 ? ui ("。") + juce::String (static_cast<int> (n)) + " × " + juce::String (static_cast<int> (n)) + ui (" セルの平均") : juce::String();
    };
    if (processor.waveFieldView().kind == WaveFieldKind::level)
    {
        const auto index = waveFieldFrequencyIndex (*shown, processor.waveFieldView().frequencyHz);
        note += ui ("色はその周波数のレベル（1 m の自由音場が 0 dB）で、3 つの断面のいちばん高い所（音源の近くを除く）から ")
              + juce::String (juce::roundToInt (waveFieldLevelSpanDb)) + ui (" dB の幅")
              + (index ? ui ("（") + waveFieldScaleText (slices, WaveFieldKind::level, *index) + ui ("）") : juce::String()) + cells (slices.levelBlock) + ui ("。");
    }
    else
        note += ui ("励振の中心から ")
              + (slices.frameTimesSeconds.empty() ? juce::String ("0 ms") : waveFieldTimeText (slices.frameTimesSeconds.back()))
              + ui (" までの音圧を 1 ms ごとに出します。正は暖色、負は寒色で、濃さは全体でいちばん大きい所（音源の近くを除く）から ")
              + juce::String (juce::roundToInt (waveFieldTimeSpanDb)) + ui (" dB の幅") + cells (slices.frameBlock) + ui ("。");
    return note;
}

void WavePanel::showDisplay (std::shared_ptr<const WaveDisplay> display, bool forOlderSettings)
{
    const auto another = display != shown;
    shown = std::move (display);
    shownForOlderSettings = forOlderSettings;
    values = shown != nullptr ? waveValueRows (*shown) : std::vector<WaveValueRow> {};
    // A new list starts at its lowest mode; the message of an export is
    // about the display it was made from.
    if (another)
    {
        modeViewport.setViewPosition (0, 0);
        exportText.clear();
    }
    modeTable->setSize (std::max (1, modeViewport.getWidth() - modeViewport.getScrollBarThickness()), std::max (1, modeRowCount() * modeRowHeight));
    // The band chosen stays, within the bands of the new display.
    if (shown != nullptr && shown->decayBandCount > 0)
        setDecayBand (std::min (selectedDecayBand, shown->decayBandCount - 1));
    showFieldChoices();
    resized();
    repaint();
    spectrum->repaint();
    decayPlot->repaint();
    modeTable->repaint();
}

std::vector<WavePanel::DecayRow> WavePanel::decayRows() const
{
    std::vector<DecayRow> rows;
    if (shown == nullptr || shown->decayBandCount == 0)
        return rows;
    rows.push_back ({ ui ("幾何音響"), geometricColour, &shown->geometricDecay });
    if (shown->waveDecay)
        rows.push_back ({ ui ("低域 IR"), waveColour, &*shown->waveDecay });
    if (shown->hybridDecay)
        rows.push_back ({ ui ("合成"), hybridColour, &*shown->hybridDecay });
    return rows;
}

int WavePanel::decayRowCount() const noexcept
{
    return static_cast<int> (decayRows().size());
}

juce::String WavePanel::decayCell (int row, int column) const
{
    const auto rows = decayRows();
    if (row < 0 || static_cast<std::size_t> (row) >= rows.size())
        return {};
    const auto& entry = rows[static_cast<std::size_t> (row)];
    const auto& decay = entry.decay->bands[selectedDecayBand];
    switch (column)
    {
        case 0:
            return entry.name;
        case 1:
            return decaySecondsText (decay.t20Seconds);
        case 2:
            return decaySecondsText (decay.t30Seconds);
        case 3:
            return decaySecondsText (decay.edtSeconds);
        default:
            return {};
    }
}

juce::Rectangle<float> WavePanel::decayPlotArea() const
{
    return decayPlot->lineArea() + decayPlot->getPosition().toFloat();
}

bool WavePanel::decayVisible() const
{
    return decayPlot->isVisible();
}

int WavePanel::modeRowCount() const noexcept
{
    if (shown == nullptr)
        return 0;
    return static_cast<int> (std::max (shown->theory.modes.size(), shown->hasPeaks ? std::max<std::size_t> (shown->peaks.size(), 1) : 1));
}

juce::String WavePanel::theoryCell (int row) const
{
    if (shown == nullptr || row < 0 || static_cast<std::size_t> (row) >= shown->theory.modes.size())
        return {};
    const auto& mode = shown->theory.modes[static_cast<std::size_t> (row)];
    return modeHertzText (mode.continuousFrequencyHz) + "  " + orderText (mode.order) + "  " + kindText (roomModeKind (mode.order));
}

juce::String WavePanel::peakCell (int row) const
{
    if (shown == nullptr || row < 0)
        return {};
    if (! shown->hasPeaks)
        return row == 0 ? ui ("—（") + missingWaveText (shown->report) + ui ("）") : juce::String();
    if (shown->peaks.empty())
        return row == 0 ? ui ("—（ピークがありません）") : juce::String();
    if (static_cast<std::size_t> (row) >= shown->peaks.size())
        return {};
    const auto& peak = shown->peaks[static_cast<std::size_t> (row)];
    return modeHertzText (peak.frequencyHz) + "  " + juce::String (peak.levelDb, 1) + " dB";
}

juce::Rectangle<float> WavePanel::spectrumPlotArea() const
{
    return spectrum->lineArea() + spectrum->getPosition().toFloat();
}

bool WavePanel::spectrumVisible() const
{
    return spectrum->isVisible();
}

int WavePanel::preferredHeight() const
{
    int height = 0;
    layout (false, height);
    return height;
}

void WavePanel::layout (bool apply, int& total) const
{
    auto* self = const_cast<WavePanel*> (this);
    const auto width = std::max (100, getWidth() - 2 * sidePadding);
    auto y = 2;
    std::vector<Heading> newHeadings;
    const auto heading = [&] (const juce::String& text, const juce::String& note = {}) {
        newHeadings.push_back ({ text, note, y });
        y += headingHeight;
    };
    const auto row = [&] (int height) {
        const auto area = juce::Rectangle<int> (sidePadding, y, width, height);
        y += height + rowGap;
        return area;
    };

    // The settings.
    heading (ui ("設定"));
    if (apply)
        self->enabled.setBounds (row (rowHeight));
    else
        row (rowHeight);
    {
        auto area = row (rowHeight);
        if (apply)
        {
            self->modeLabel.setBounds (area.removeFromLeft (92));
            self->automatic.setBounds (area.removeFromLeft (64).reduced (0, 1));
            self->manual.setBounds (area.removeFromLeft (72).reduced (0, 1));
            area.removeFromLeft (8);
            self->automaticNote.setBounds (area);
        }
    }
    if (apply)
    {
        self->crossover.setBounds (row (rowHeight));
        self->overBudget.setBounds (row (rowHeight));
    }
    else
    {
        row (rowHeight);
        row (rowHeight);
    }
    {
        auto area = row (rowHeight);
        if (apply)
        {
            self->auditionLabel.setBounds (area.removeFromLeft (auditionLabelWidth));
            self->auditionHybrid.setBounds (area.removeFromLeft (52).reduced (0, 1));
            self->auditionGeometric.setBounds (area.removeFromLeft (96).reduced (0, 1));
            self->auditionWave.setBounds (area.removeFromLeft (76).reduced (0, 1));
        }
    }

    // The state.
    heading (ui ("状態"));
    const auto detailHeight = textHeight (status.detail, detailFont(), width - 16);
    const auto statusHeight = 18 + (detailHeight > 0 ? detailHeight + 4 : 0);
    if (apply)
        statusArea = row (statusHeight);
    else
        row (statusHeight);
    if (status.progress)
    {
        if (apply)
            progressArea = row (6);
        else
            row (6);
    }
    else if (apply)
        progressArea = {};
    const auto anyButton = status.showCancel || status.showRecalculate || status.showComputeOverBudget;
    if (anyButton)
    {
        auto area = row (rowHeight);
        if (apply)
            for (auto* button : { &self->cancel, &self->recalculate, &self->computeOverBudget })
            {
                const auto shownButton = (button == &self->cancel && status.showCancel) || (button == &self->recalculate && status.showRecalculate)
                                      || (button == &self->computeOverBudget && status.showComputeOverBudget);
                button->setVisible (shownButton);
                if (shownButton)
                {
                    const auto buttonWidth = button == &self->computeOverBudget ? 150 : 72;
                    button->setBounds (area.removeFromLeft (std::min (buttonWidth, area.getWidth())).reduced (0, 1));
                    area.removeFromLeft (6);
                }
            }
    }
    else if (apply)
        for (auto* button : { &self->cancel, &self->recalculate, &self->computeOverBudget })
            button->setVisible (false);

    // The results: only with the low band on.
    const auto resultsShown = processor.spaceSettings().waveAcoustics.enabled;
    const auto hasDisplay = resultsShown && shown != nullptr;
    const auto olderNote = shownForOlderSettings ? ui ("前の設定の結果") : juce::String();
    if (apply)
    {
        self->spectrum->setVisible (hasDisplay);
        self->decayPlot->setVisible (hasDisplay && shown->decayBandCount > 0);
        for (std::size_t band = 0; band < lowDecayBandCount; ++band)
            self->decayBandButtons[band].setVisible (hasDisplay && band < shown->decayBandCount);
        self->modeViewport.setVisible (hasDisplay);
        self->exportWave.setVisible (hasDisplay);
        self->exportWave.setEnabled (hasDisplay && shown->hasWave && ! shown->waveChannels.empty());
        const auto withField = hasDisplay && shown->slices != nullptr;
        const auto timeKind = processor.waveFieldView().kind == WaveFieldKind::time;
        self->fieldLevel.setVisible (withField);
        self->fieldTime.setVisible (withField);
        self->fieldFrequency.setVisible (withField && ! timeKind);
        self->fieldPlay.setVisible (withField && timeKind);
        self->fieldTimeBar.setVisible (withField && timeKind);
        fieldNoteArea = {};
        fieldTimeArea = {};
        placeholderArea = {};
        modeNoteArea = {};
        valuesArea = {};
        exportTextArea = {};
        decayTableArea = {};
    }
    if (resultsShown && ! hasDisplay)
    {
        heading (ui ("結果"));
        if (apply)
            placeholderArea = row (36);
        else
            row (36);
    }
    if (hasDisplay)
    {
        heading (ui ("周波数特性（モノラルの Wet の IR）"), olderNote);
        if (apply)
            self->spectrum->setBounds (row (spectrumHeight));
        else
            row (spectrumHeight);

        // The decay of the low bands (LF-Step 7b).
        if (shown->decayBandCount > 0)
        {
            heading (ui ("低域の減衰（モノラルの Wet の IR）"), olderNote);
            {
                auto area = row (rowHeight);
                if (apply)
                    for (std::size_t band = 0; band < shown->decayBandCount; ++band)
                        self->decayBandButtons[band].setBounds (area.removeFromLeft (std::min (64, area.getWidth())).reduced (0, 1));
            }
            if (apply)
                self->decayPlot->setBounds (row (decayPlotHeight));
            else
                row (decayPlotHeight);
            // A header, the rows, and a line for a missing low band.
            const auto lines = 1 + decayRowCount() + (shown->waveDecay ? 0 : 1);
            if (apply)
                decayTableArea = row (lines * decayRowHeight);
            else
                row (lines * decayRowHeight);
        }

        // The field (LF-Step 7c).
        heading (ui ("音場の断面"), olderNote);
        if (shown->slices != nullptr)
        {
            {
                auto area = row (rowHeight);
                if (apply)
                {
                    self->fieldLevel.setBounds (area.removeFromLeft (64).reduced (0, 1));
                    self->fieldTime.setBounds (area.removeFromLeft (56).reduced (0, 1));
                }
            }
            auto area = row (rowHeight);
            if (apply)
            {
                if (processor.waveFieldView().kind == WaveFieldKind::time)
                {
                    self->fieldPlay.setBounds (area.removeFromLeft (64).reduced (0, 1));
                    area.removeFromLeft (8);
                    fieldTimeArea = area.removeFromRight (56);
                    self->fieldTimeBar.setBounds (area);
                }
                else
                    self->fieldFrequency.setBounds (area.removeFromLeft (std::min (320, area.getWidth())).reduced (0, 1));
            }
        }
        {
            const auto fieldText = fieldNote();
            const auto fieldHeight = textHeight (fieldText, juce::Font (uiFont (theme::smallFontHeight)), width);
            if (apply)
                fieldNoteArea = row (fieldHeight);
            else
                row (fieldHeight);
        }

        heading (ui ("モード（") + hertzText (shown->modeListHighHz) + ui (" まで）"), olderNote);
        const auto note = ui ("左は剛壁の箱の理論値（")
                        + (shown->theory.totalCount > shown->theory.modes.size()
                               ? juce::String (shown->theory.totalCount) + ui (" 個のうち低い ") + juce::String (shown->theory.modes.size()) + ui (" 個")
                               : juce::String (shown->theory.totalCount) + ui (" 個"))
                        + ui ("）、右は低域 IR のスペクトルのピーク（山の高さ 3 dB 以上")
                        + (shown->peakCount > shown->peaks.size() ? ui ("、") + juce::String (shown->peakCount) + ui (" 個のうち低い ")
                                                                         + juce::String (shown->peaks.size()) + ui (" 個")
                                                                   : juce::String())
                        + ui ("）。左右はモードと 1 対 1 には対応しません");
        const auto noteHeight = textHeight (note, juce::Font (uiFont (theme::smallFontHeight)), width);
        if (apply)
            modeNoteArea = row (noteHeight);
        else
            row (noteHeight);
        const auto visibleRows = std::clamp (modeRowCount(), 1, modeVisibleRows);
        if (apply)
        {
            self->modeViewport.setBounds (row (visibleRows * modeRowHeight + 2));
            self->modeTable->setSize (std::max (1, self->modeViewport.getWidth() - self->modeViewport.getScrollBarThickness()),
                                      std::max (1, modeRowCount() * modeRowHeight));
        }
        else
            row (visibleRows * modeRowHeight + 2);

        heading (ui ("計算の値"), olderNote);
        const auto valuesHeight = static_cast<int> (values.size()) * valueRowHeight;
        if (apply)
            valuesArea = row (valuesHeight);
        else
            row (valuesHeight);

        heading (ui ("書き出し"));
        if (apply)
        {
            auto area = row (rowHeight);
            self->exportWave.setBounds (area.removeFromLeft (std::min (170, area.getWidth())).reduced (0, 1));
            area.removeFromLeft (8);
            exportTextArea = area;
        }
        else
            row (rowHeight);
    }

    total = y + 6;
    if (apply)
        headings = std::move (newHeadings);
}

void WavePanel::resized()
{
    int total = 0;
    layout (true, total);
    if (total != lastHeight)
    {
        lastHeight = total;
        if (onHeightChanged)
            onHeightChanged();
    }
    repaint();
}

void WavePanel::paint (juce::Graphics& g)
{
    // The headings, as in the space panel.
    for (const auto& entry : headings)
    {
        g.setFont (uiFont (theme::headingFontHeight, juce::Font::bold));
        g.setColour (theme::primaryText.withAlpha (0.85f));
        g.drawText (entry.text, sidePadding, entry.y + 4, getWidth() - 2 * sidePadding, headingHeight - 6, juce::Justification::bottomLeft);
        if (entry.note.isNotEmpty())
        {
            g.setFont (uiFont (theme::smallFontHeight));
            g.setColour (theme::warning);
            g.drawText (entry.note, sidePadding, entry.y + 4, getWidth() - 2 * sidePadding, headingHeight - 6, juce::Justification::bottomRight);
        }
        g.setColour (theme::panelBorder);
        g.drawHorizontalLine (entry.y + headingHeight - 1, static_cast<float> (sidePadding), static_cast<float> (getWidth() - sidePadding));
    }

    // The state: a dot, the title and the details.
    if (! statusArea.isEmpty())
    {
        auto area = statusArea;
        auto titleRow = area.removeFromTop (18);
        g.setColour (toneColour (status.tone));
        g.fillEllipse (titleRow.removeFromLeft (16).toFloat().withSizeKeepingCentre (8.0f, 8.0f));
        g.setColour (theme::primaryText);
        g.setFont (uiFont (theme::bodyFontHeight, juce::Font::bold));
        g.drawText (status.title, titleRow, juce::Justification::centredLeft);
        if (status.detail.isNotEmpty())
        {
            area.removeFromTop (4);
            area.removeFromLeft (16);
            makeLayout (status.detail, detailFont(), theme::secondaryText, static_cast<float> (area.getWidth())).draw (g, area.toFloat());
        }
    }
    if (! progressArea.isEmpty() && status.progress)
    {
        const auto bar = progressArea.toFloat().withTrimmedLeft (16.0f);
        g.setColour (theme::field);
        g.fillRoundedRectangle (bar, 2.0f);
        g.setColour (theme::accent);
        g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * static_cast<float> (*status.progress)), 2.0f);
    }

    if (! placeholderArea.isEmpty())
    {
        g.setColour (theme::secondaryText);
        g.setFont (uiFont (theme::bodyFontHeight));
        g.drawFittedText (ui ("低域を含む IR ができると、周波数特性、低域の減衰、モードの一覧、計算の値をここに出します"), placeholderArea, juce::Justification::centredLeft, 2);
    }

    if (! modeNoteArea.isEmpty() && shown != nullptr)
    {
        const auto note = ui ("左は剛壁の箱の理論値（")
                        + (shown->theory.totalCount > shown->theory.modes.size()
                               ? juce::String (shown->theory.totalCount) + ui (" 個のうち低い ") + juce::String (shown->theory.modes.size()) + ui (" 個")
                               : juce::String (shown->theory.totalCount) + ui (" 個"))
                        + ui ("）、右は低域 IR のスペクトルのピーク（山の高さ 3 dB 以上")
                        + (shown->peakCount > shown->peaks.size() ? ui ("、") + juce::String (shown->peakCount) + ui (" 個のうち低い ")
                                                                         + juce::String (shown->peaks.size()) + ui (" 個")
                                                                   : juce::String())
                        + ui ("）。左右はモードと 1 対 1 には対応しません");
        makeLayout (note, juce::Font (uiFont (theme::smallFontHeight)), theme::secondaryText, static_cast<float> (modeNoteArea.getWidth()))
            .draw (g, modeNoteArea.toFloat());
    }

    if (! decayTableArea.isEmpty() && shown != nullptr)
    {
        auto area = decayTableArea;
        const auto columnWidth = std::max (1, (area.getWidth() - decayNameWidth) / 3);
        g.setFont (uiFont (theme::smallFontHeight));
        auto header = area.removeFromTop (decayRowHeight);
        g.setColour (theme::secondaryText);
        g.drawText (decayBandLabel (selectedDecayBand), header.removeFromLeft (decayNameWidth), juce::Justification::centredLeft);
        for (const auto* name : { "T20", "T30", "EDT" })
            g.drawText (name, header.removeFromLeft (columnWidth), juce::Justification::centredLeft);
        g.setColour (theme::panelBorder);
        g.drawHorizontalLine (area.getY(), static_cast<float> (area.getX()), static_cast<float> (area.getRight()));
        const auto rows = decayRows();
        for (int index = 0; index < static_cast<int> (rows.size()); ++index)
        {
            auto line = area.removeFromTop (decayRowHeight);
            g.setColour (rows[static_cast<std::size_t> (index)].colour);
            g.drawText (decayCell (index, 0), line.removeFromLeft (decayNameWidth), juce::Justification::centredLeft);
            g.setColour (theme::primaryText);
            for (int column = 1; column <= 3; ++column)
                g.drawText (decayCell (index, column), line.removeFromLeft (columnWidth), juce::Justification::centredLeft);
        }
        if (! shown->waveDecay)
        {
            g.setColour (theme::secondaryText);
            g.drawFittedText (ui ("低域 IR、合成: —（") + missingWaveText (shown->report) + ui ("）"), area.removeFromTop (decayRowHeight),
                              juce::Justification::centredLeft, 1, 0.8f);
        }
    }

    if (! fieldNoteArea.isEmpty())
        makeLayout (fieldNote(), juce::Font (uiFont (theme::smallFontHeight)), theme::secondaryText, static_cast<float> (fieldNoteArea.getWidth()))
            .draw (g, fieldNoteArea.toFloat());
    if (! fieldTimeArea.isEmpty())
    {
        g.setFont (uiFont (theme::bodyFontHeight));
        g.setColour (theme::primaryText);
        g.drawText (fieldTimeText(), fieldTimeArea, juce::Justification::centredRight);
    }

    if (! valuesArea.isEmpty())
    {
        auto area = valuesArea;
        for (const auto& entry : values)
        {
            auto line = area.removeFromTop (valueRowHeight);
            g.setFont (uiFont (theme::smallFontHeight));
            g.setColour (theme::secondaryText);
            g.drawText (entry.name, line.removeFromLeft (valueNameWidth), juce::Justification::centredLeft);
            g.setFont (uiFont (theme::smallFontHeight + 0.5f));
            g.setColour (theme::primaryText);
            g.drawFittedText (entry.value, line, juce::Justification::centredLeft, 1, 0.8f);
        }
    }

    if (! exportTextArea.isEmpty())
    {
        g.setFont (uiFont (theme::smallFontHeight));
        g.setColour (theme::secondaryText);
        const auto text = exportText.isNotEmpty() ? exportText
                        : (shown != nullptr && shown->hasWave) ? ui ("32 bit float の WAV（") + juce::String (shown->numChannels == 1 ? "mono" : "L, R")
                                                                     + ui ("）")
                        : (shown != nullptr && waveLeftOut (shown->report)) ? ui ("低域を入れられなかったので、書き出せません")
                                                                            : ui ("低域を計算していないので、書き出せません");
        g.drawFittedText (text, exportTextArea, juce::Justification::centredLeft, 2, 0.85f);
    }
}

juce::String WavePanel::getTooltip()
{
    const auto position = getMouseXYRelative();
    if (valuesArea.contains (position))
    {
        const auto index = static_cast<std::size_t> ((position.y - valuesArea.getY()) / valueRowHeight);
        if (index < values.size())
            return values[index].tooltip;
    }
    if (decayTableArea.contains (position))
        return ui ("選んだ帯域の残響時間（T20: −5〜−25 dB、T30: −5〜−35 dB の傾きから。EDT: 0〜−10 dB から）。"
                   "減衰の幅が足りないときは「—」です。求め方は音響分析のタブと同じ");
    if (statusArea.contains (position) && status.tone == WaveStatusTone::geometric)
        return ui ("幾何音響だけの IR でも、空間の音は鳴ります。低域（クロスオーバーより下）のモードの響きが、幾何音響の近似のままになります");
    return {};
}

bool WavePanel::writeWaveImpulseResponse (const WaveDisplay& display, const juce::File& file)
{
    if (! display.hasWave || display.waveChannels.empty())
        return false;
    std::vector<std::span<const float>> spans;
    for (const auto& channel : display.waveChannels)
        spans.emplace_back (channel);
    const auto bytes = encodeWavFloat32 (spans, display.sampleRateHz);
    if (bytes.empty())
        return false;
    // Not File::replaceWithData: it asserts when the file cannot be made (a
    // folder the user may not write to is an ordinary case here).
    juce::FileOutputStream out (file);
    if (! out.openedOk() || ! out.setPosition (0) || ! out.truncate().wasOk())
        return false;
    if (! out.write (bytes.data(), bytes.size()))
        return false;
    out.flush();
    return out.getStatus().wasOk();
}

juce::File WavePanel::exportFileFor (const juce::File& chosen)
{
    if (chosen == juce::File() || chosen.hasFileExtension ("wav"))
        return chosen;
    // Added to the whole name: a "." in it does not start an extension to
    // replace (as the preset export, docs/gui-design.md 11).
    return chosen.getSiblingFile (chosen.getFileName() + ".wav");
}

void WavePanel::startExport()
{
    if (shown == nullptr || ! shown->hasWave)
        return;
    juce::Component::SafePointer<WavePanel> safeThis (this);
    auto chosen = [safeThis, display = shown] (const juce::File& file) {
        if (safeThis != nullptr)
            safeThis->exportChosen (display, file);
    };
    if (chooseExportFile)
    {
        chooseExportFile (std::move (chosen));
        return;
    }
    chooser = std::make_unique<juce::FileChooser> (ui ("低域 IR を書き出す"),
                                                   juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("wave-ir.wav"),
                                                   "*.wav");
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::warnAboutOverwriting,
                          [writeChosen = std::move (chosen)] (const juce::FileChooser& finished) { writeChosen (finished.getResult()); });
}

void WavePanel::exportChosen (std::shared_ptr<const WaveDisplay> display, const juce::File& chosen)
{
    if (display == nullptr || chosen == juce::File())
        return;
    // The file chooser asked about the file as chosen. The file with ".wav"
    // added is another one, and is not replaced without asking (a review of
    // LF-Step 7: "take.txt" replaced take.wav without asking).
    const auto file = exportFileFor (chosen);
    if (file == chosen || ! file.exists())
    {
        exportTo (*display, file);
        return;
    }
    juce::Component::SafePointer<WavePanel> safeThis (this);
    auto answer = [safeThis, display, file] (bool overwrite) {
        if (safeThis != nullptr && overwrite)
            safeThis->exportTo (*display, file);
    };
    if (confirmOverwrite)
    {
        confirmOverwrite (file, std::move (answer));
        return;
    }
    constexpr int overwriteResult = 1;
    juce::AlertWindow::showAsync (messageBoxFrom (juce::MessageBoxOptions()
                                                      .withIconType (juce::MessageBoxIconType::QuestionIcon)
                                                      .withTitle (ui ("低域 IR を書き出す"))
                                                      .withMessage (ui ("「") + file.getFileName() + ui ("」はすでにあります。上書きしますか？"))
                                                      .withButton (ui ("上書き"), overwriteResult)
                                                      .withButton (ui ("キャンセル"), 0),
                                                  this),
                                  [replace = std::move (answer)] (int result) { replace (result == overwriteResult); });
}

void WavePanel::exportTo (const WaveDisplay& display, const juce::File& file)
{
    exportText = writeWaveImpulseResponse (display, file) ? ui ("書き出しました: ") + file.getFileName()
                                                         : ui ("書き出せませんでした: ") + file.getFullPathName();
    repaint();
}

} // namespace spatial::plugin
