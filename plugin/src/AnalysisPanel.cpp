#include "AnalysisPanel.h"

#include "EditorTheme.h"
#include "PluginProcessor.h"
#include "WavePanel.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace spatial::plugin
{

namespace
{
constexpr int viewRadioGroup = 0x4156;
constexpr int scaleRadioGroup = 0x4157;
constexpr int tabRadioGroup = 0x4158;
constexpr int analysisTabWidth = 76;
constexpr int waveTabWidth = 52;
constexpr int allBandsItemId = 100;
constexpr double edcRangeDb = 80.0;
constexpr double spectrumRangeDb = 60.0;
constexpr double spectrumMinHz = 20.0;
constexpr double spectrumMaxHz = 20000.0;
constexpr int tableLabelWidth = 84;
constexpr int tableRowHeight = 16;

juce::Colour bandColour (std::size_t band)
{
    // From blue (125 Hz) to red (16 kHz).
    const auto position = static_cast<float> (band) / static_cast<float> (simulationBandCount - 1);
    return juce::Colour::fromHSV (0.6f - 0.6f * position, 0.65f, 0.95f, 1.0f);
}

juce::String secondsText (double seconds)
{
    if (seconds < 1.0)
        return juce::String (juce::roundToInt (seconds * 1000.0)) + " ms";
    return juce::String (seconds, seconds < 10.0 && std::abs (seconds - std::round (seconds)) > 1e-9 ? 1 : 0) + " s";
}

void drawGrid (juce::Graphics& g, juce::Rectangle<float> area)
{
    g.setColour (theme::grid);
    g.drawRect (area, 1.0f);
}

void drawTimeAxis (juce::Graphics& g, juce::Rectangle<float> area, double axisSeconds)
{
    if (axisSeconds <= 0.0)
        return;
    const auto step = niceStep (axisSeconds, 5);
    g.setFont (uiFont (theme::smallFontHeight - 1.0f));
    for (auto seconds = 0.0; seconds <= axisSeconds * (1.0 + 1e-9); seconds += step)
    {
        const auto x = timeToX (seconds, axisSeconds, area);
        g.setColour (theme::grid);
        g.drawVerticalLine (juce::roundToInt (x), area.getY(), area.getBottom());
        g.setColour (theme::secondaryText);
        g.drawText (secondsText (seconds), juce::Rectangle<float> (x - 30.0f, area.getBottom() + 1.0f, 60.0f, 13.0f),
                    juce::Justification::centredTop);
    }
}

void drawDecibelAxis (juce::Graphics& g, juce::Rectangle<float> area, double topDb, double rangeDb, double stepDb)
{
    g.setFont (uiFont (theme::smallFontHeight - 1.0f));
    for (auto db = topDb; db >= topDb - rangeDb - 1e-9; db -= stepDb)
    {
        const auto y = decibelsToY (db, topDb, rangeDb, area);
        g.setColour (theme::grid);
        g.drawHorizontalLine (juce::roundToInt (y), area.getX(), area.getRight());
        g.setColour (theme::secondaryText);
        g.drawText (juce::String (juce::roundToInt (db)), juce::Rectangle<float> (area.getX() - 34.0f, y - 6.0f, 30.0f, 12.0f),
                    juce::Justification::centredRight);
    }
}
} // namespace

// ---- The plot: the waveform, the EDC or the spectrum ----

class AnalysisPanel::Plot final : public juce::Component
{
public:
    explicit Plot (AnalysisPanel& ownerIn) : owner (ownerIn) {}

    [[nodiscard]] juce::Rectangle<float> lineArea() const
    {
        return getLocalBounds().toFloat().withTrimmedLeft (36.0f).withTrimmedRight (8.0f).withTrimmedTop (4.0f).withTrimmedBottom (16.0f);
    }

    void paint (juce::Graphics& g) override
    {
        const auto area = lineArea();
        g.setColour (theme::background);
        g.fillRect (area);

        const auto* analysis = owner.shown.get();
        if (analysis == nullptr)
        {
            g.setColour (theme::secondaryText);
            g.setFont (uiFont (theme::bodyFontHeight));
            g.drawFittedText (ui ("IR ができると、ここに分析を表示します"), area.toNearestInt(), juce::Justification::centred, 2);
            drawGrid (g, area);
            return;
        }

        switch (owner.currentView)
        {
            case View::waveform:
                paintWaveform (g, *analysis, area);
                break;
            case View::edc:
                paintEdc (g, *analysis, area);
                break;
            case View::spectrum:
                paintSpectrum (g, *analysis, area);
                break;
        }
        drawGrid (g, area);
    }

private:
    void paintWaveform (juce::Graphics& g, const DisplayAnalysis& analysis, juce::Rectangle<float> area)
    {
        const auto axisSeconds = analysis.lengthSeconds();
        drawTimeAxis (g, area, axisSeconds);
        if (owner.scale == WaveformScale::decibels)
            drawDecibelAxis (g, area, 0.0, waveformRangeDb, 20.0);
        else
        {
            g.setColour (theme::grid);
            g.drawHorizontalLine (juce::roundToInt (area.getCentreY()), area.getX(), area.getRight());
        }

        std::vector<WaveformEnvelope> all = analysis.early;
        all.insert (all.end(), analysis.late.begin(), analysis.late.end());
        const auto peak = waveformPeak (all);
        if (! (peak > 0.0f))
            return;

        // The right channel first and lighter, the left one on top; in each
        // channel the late part first and the early part on top.
        for (auto channel = analysis.numChannels - 1; channel >= 0; --channel)
        {
            const auto alpha = channel == 0 ? 0.95f : 0.5f;
            const auto index = static_cast<std::size_t> (channel);
            for (const auto& [envelope, colour] : { std::pair { &analysis.late[index], theme::latePart },
                                                    std::pair { &analysis.early[index], theme::earlyPart } })
            {
                g.setColour (colour.withAlpha (alpha));
                for (const auto& span : waveformSpans (*envelope, area, peak, owner.scale))
                    g.drawLine (span.x, span.yTop, span.x, std::max (span.yBottom, span.yTop + 1.0f), 1.0f);
            }
        }

        // The legend and the peak the display scales to.
        g.setFont (uiFont (theme::smallFontHeight));
        auto legend = area.reduced (6.0f, 3.0f).removeFromTop (14.0f);
        g.setColour (theme::earlyPart);
        g.drawText (ui ("初期反射"), legend.removeFromLeft (60.0f), juce::Justification::centredLeft);
        g.setColour (theme::latePart);
        g.drawText (ui ("後期残響"), legend.removeFromLeft (60.0f), juce::Justification::centredLeft);
        g.setColour (theme::secondaryText);
        if (analysis.numChannels == 2)
            g.drawText (ui ("L 濃く、R 薄く"), legend.removeFromLeft (90.0f), juce::Justification::centredLeft);
        const auto peakText = owner.scale == WaveformScale::decibels
                                  ? ui ("0 dB = ピーク ") + juce::String (20.0 * std::log10 (static_cast<double> (peak)), 1) + " dBFS"
                                  : ui ("縦軸 ±") + juce::String (peak, 4);
        g.drawText (peakText, legend, juce::Justification::centredRight);
    }

    void paintEdc (juce::Graphics& g, const DisplayAnalysis& analysis, juce::Rectangle<float> area)
    {
        const auto axisSeconds = analysis.lengthSeconds();
        drawTimeAxis (g, area, axisSeconds);
        drawDecibelAxis (g, area, 0.0, edcRangeDb, 20.0);
        const auto& decay = analysis.acoustic.decay;
        for (std::size_t band = 0; band < simulationBandCount; ++band)
        {
            if (owner.edcBand && *owner.edcBand != band)
                continue;
            const auto points = edcPoints (decay.edcDb[band], decay.edcStepSeconds, axisSeconds, area, edcRangeDb);
            g.setColour (owner.edcBand ? theme::accent : bandColour (band));
            g.strokePath (pathThrough (points), juce::PathStrokeType (1.5f));
        }

        g.setFont (uiFont (theme::smallFontHeight));
        auto legend = area.reduced (6.0f, 3.0f).removeFromTop (14.0f);
        if (owner.edcBand)
        {
            g.setColour (theme::accent);
            g.drawText (bandLabel (*owner.edcBand) + " Hz", legend, juce::Justification::centredRight);
            return;
        }
        for (auto band = simulationBandCount; band-- > 0;)
        {
            g.setColour (bandColour (band));
            g.drawText (bandLabel (band), legend.removeFromRight (26.0f), juce::Justification::centredRight);
        }
    }

    void paintSpectrum (juce::Graphics& g, const DisplayAnalysis& analysis, juce::Rectangle<float> area)
    {
        const auto& levels = analysis.acoustic.thirdOctaveLevelsDb;
        const auto& frequencies = analysis.acoustic.thirdOctaveFrequenciesHz;
        auto highest = -200.0;
        for (const auto level : levels)
            if (std::isfinite (level))
                highest = std::max (highest, level);
        const auto topDb = std::ceil (highest / 10.0) * 10.0;
        drawDecibelAxis (g, area, topDb, spectrumRangeDb, 10.0);

        g.setFont (uiFont (theme::smallFontHeight - 1.0f));
        for (const auto [frequency, label] : { std::pair { 100.0, "100" }, std::pair { 1000.0, "1k" }, std::pair { 10000.0, "10k" } })
        {
            const auto x = frequencyToX (frequency, spectrumMinHz, spectrumMaxHz, area);
            g.setColour (theme::grid);
            g.drawVerticalLine (juce::roundToInt (x), area.getY(), area.getBottom());
            g.setColour (theme::secondaryText);
            g.drawText (juce::String (label) + " Hz", juce::Rectangle<float> (x - 30.0f, area.getBottom() + 1.0f, 60.0f, 13.0f),
                        juce::Justification::centredTop);
        }

        const auto points = spectrumPoints (frequencies, levels, spectrumMinHz, spectrumMaxHz, topDb, spectrumRangeDb, area);
        g.setColour (theme::accent);
        g.strokePath (pathThrough (points), juce::PathStrokeType (1.5f));
        for (const auto& point : points)
            g.fillEllipse (juce::Rectangle<float> (3.0f, 3.0f).withCentre (point));

        g.setColour (theme::secondaryText);
        g.setFont (uiFont (theme::smallFontHeight));
        g.drawText (ui ("1/3 オクターブ、直接音を含む IR [dB]"), area.reduced (6.0f, 3.0f).removeFromTop (14.0f), juce::Justification::centredRight);
    }

    AnalysisPanel& owner;
};

// ---- The RT60 chart ----

class AnalysisPanel::Rt60Chart final : public juce::Component,
                                       public juce::TooltipClient
{
public:
    explicit Rt60Chart (AnalysisPanel& ownerIn) : owner (ownerIn) {}

    [[nodiscard]] juce::Rectangle<float> barArea() const
    {
        return getLocalBounds().toFloat().withTrimmedLeft (static_cast<float> (tableLabelWidth)).withTrimmedTop (12.0f).withTrimmedBottom (2.0f);
    }

    [[nodiscard]] juce::Rectangle<float> bandColumn (std::size_t band) const
    {
        const auto area = barArea();
        const auto width = area.getWidth() / static_cast<float> (simulationBandCount);
        return { area.getX() + width * static_cast<float> (band), area.getY(), width, area.getHeight() };
    }

    void paint (juce::Graphics& g) override
    {
        const auto area = barArea();
        g.setColour (theme::secondaryText);
        g.setFont (uiFont (theme::smallFontHeight));
        g.drawText (ui ("RT60 [秒]"), getLocalBounds().withWidth (tableLabelWidth - 6).withTrimmedTop (10), juce::Justification::topLeft);

        const auto* analysis = owner.shown.get();
        if (analysis == nullptr)
            return;

        auto maxSeconds = 0.0;
        for (const auto& decay : analysis->acoustic.decay.bands)
            if (const auto rt = reverberationTimeSeconds (decay))
                maxSeconds = std::max (maxSeconds, *rt);
        const auto top = niceCeiling (maxSeconds);

        g.setColour (theme::grid);
        g.drawHorizontalLine (juce::roundToInt (area.getBottom()), area.getX(), area.getRight());
        g.setColour (theme::secondaryText);
        g.setFont (uiFont (theme::smallFontHeight - 1.0f));
        g.drawText (juce::String (top, top < 1.0 ? 1 : 0), juce::Rectangle<float> (area.getX() - 40.0f, area.getY() - 6.0f, 36.0f, 12.0f),
                    juce::Justification::centredRight);
        g.setColour (theme::grid);
        g.drawHorizontalLine (juce::roundToInt (area.getY()), area.getX(), area.getRight());

        for (std::size_t band = 0; band < simulationBandCount; ++band)
        {
            const auto column = bandColumn (band);
            const auto cell = rt60Cell (analysis->acoustic.decay.bands[band], band);
            if (const auto rt = reverberationTimeSeconds (analysis->acoustic.decay.bands[band]))
            {
                const auto y = valueToY (*rt, top, area);
                const auto bar = juce::Rectangle<float> (column.getX() + column.getWidth() * 0.2f, y, column.getWidth() * 0.6f, area.getBottom() - y);
                g.setColour (cell.mark.isEmpty() ? theme::accent : theme::warning.withAlpha (0.85f));
                g.fillRect (bar);
                if (cell.mark.isNotEmpty())
                {
                    g.setFont (uiFont (theme::smallFontHeight - 1.5f, juce::Font::bold));
                    g.drawText (cell.mark, juce::Rectangle<float> (column.getX(), std::max (0.0f, y - 12.0f), column.getWidth(), 11.0f),
                                juce::Justification::centredBottom);
                }
            }
            else
            {
                g.setColour (theme::secondaryText);
                g.setFont (uiFont (theme::bodyFontHeight));
                g.drawText (cell.text, column.withTrimmedTop (column.getHeight() - 16.0f), juce::Justification::centredBottom);
            }
        }
    }

    juce::String getTooltip() override
    {
        const auto* analysis = owner.shown.get();
        if (analysis == nullptr)
            return {};
        const auto position = getMouseXYRelative().toFloat();
        for (std::size_t band = 0; band < simulationBandCount; ++band)
            if (bandColumn (band).withY (0.0f).withHeight (static_cast<float> (getHeight())).contains (position))
                return rt60Cell (analysis->acoustic.decay.bands[band], band).tooltip;
        return rt60Note();
    }

private:
    AnalysisPanel& owner;
};

// ---- The band table ----

class AnalysisPanel::BandTable final : public juce::Component,
                                       public juce::TooltipClient
{
public:
    explicit BandTable (AnalysisPanel& ownerIn) : owner (ownerIn) {}

    [[nodiscard]] juce::Rectangle<float> cellBounds (int row, std::size_t band) const
    {
        const auto width = static_cast<float> (getWidth() - tableLabelWidth) / static_cast<float> (simulationBandCount);
        return { static_cast<float> (tableLabelWidth) + width * static_cast<float> (band), static_cast<float> ((row + 1) * tableRowHeight), width,
                 static_cast<float> (tableRowHeight) };
    }

    void paint (juce::Graphics& g) override
    {
        static const std::array<const char*, tableRowCount> rowNames { "RT60 [秒]", "EDT [秒]", "C80 [dB]", "D/R [dB]", "Sabine（参考）",
                                                                        "Eyring（参考）" };
        g.setFont (uiFont (theme::smallFontHeight));
        g.setColour (theme::secondaryText);
        g.drawText (ui ("帯域 [Hz]"), juce::Rectangle<int> (0, 0, tableLabelWidth, tableRowHeight), juce::Justification::centredLeft);
        for (std::size_t band = 0; band < simulationBandCount; ++band)
            g.drawText (bandLabel (band), cellBounds (-1, band), juce::Justification::centred);
        g.setColour (theme::grid);
        g.drawHorizontalLine (tableRowHeight, 0.0f, static_cast<float> (getWidth()));

        for (int row = 0; row < tableRowCount; ++row)
        {
            const auto reference = row >= 4;
            g.setColour (reference ? theme::reference : theme::secondaryText);
            g.drawText (ui (rowNames[static_cast<std::size_t> (row)]), juce::Rectangle<int> (0, (row + 1) * tableRowHeight, tableLabelWidth, tableRowHeight),
                        juce::Justification::centredLeft);
            if (owner.shown == nullptr)
                continue;
            for (std::size_t band = 0; band < simulationBandCount; ++band)
            {
                const auto cell = owner.tableCell (row, band);
                g.setColour (! cell.measured ? theme::secondaryText
                             : reference      ? theme::reference
                             : cell.mark.isNotEmpty() ? theme::warning
                                                      : theme::primaryText);
                g.drawText (cell.text, cellBounds (row, band), juce::Justification::centred);
            }
        }
    }

    juce::String getTooltip() override
    {
        if (owner.shown == nullptr)
            return {};
        const auto position = getMouseXYRelative().toFloat();
        for (int row = 0; row < tableRowCount; ++row)
            for (std::size_t band = 0; band < simulationBandCount; ++band)
                if (cellBounds (row, band).contains (position))
                    return owner.tableCell (row, band).tooltip;
        if (position.y >= static_cast<float> (5 * tableRowHeight))
            return ui ("Sabine 式と Eyring 式の値は参考です（拡散音場の近似式。IR からは測っていません）");
        return {};
    }

private:
    AnalysisPanel& owner;
};

// ---- AnalysisPanel ----

AnalysisPanel::AnalysisPanel (SpatialReverbProcessor& processorIn)
    : processor (processorIn),
      wave (std::make_unique<WavePanel> (processorIn)),
      plot (std::make_unique<Plot> (*this)),
      rt60Chart (std::make_unique<Rt60Chart> (*this)),
      table (std::make_unique<BandTable> (*this))
{
    const auto setUpRadio = [this] (juce::TextButton& button, const juce::String& text, const juce::String& id, int group) {
        button.setButtonText (text);
        button.setComponentID (id);
        button.setClickingTogglesState (true);
        button.setRadioGroupId (group);
        addAndMakeVisible (button);
    };
    setUpRadio (analysisTab, ui ("音響分析"), "tab_analysis", tabRadioGroup);
    setUpRadio (waveTab, ui ("低域"), "tab_wave", tabRadioGroup);
    analysisTab.setConnectedEdges (juce::Button::ConnectedOnRight);
    waveTab.setConnectedEdges (juce::Button::ConnectedOnLeft);
    waveTab.setTooltip (ui ("低域の波動音響（FDTD）の設定、状態、周波数特性、モード、計算の値"));
    analysisTab.onClick = [this] { if (analysisTab.getToggleState()) setTab (Tab::analysis); };
    waveTab.onClick = [this] { if (waveTab.getToggleState()) setTab (Tab::wave); };
    waveView.setViewedComponent (wave.get(), false);
    waveView.setScrollBarsShown (true, false);
    waveView.setScrollBarThickness (8);
    wave->onHeightChanged = [this] { layoutWavePanel(); };
    addChildComponent (waveView);

    setUpRadio (waveformButton, ui ("IR 波形"), "view_waveform", viewRadioGroup);
    setUpRadio (edcButton, "EDC", "view_edc", viewRadioGroup);
    setUpRadio (spectrumButton, ui ("周波数特性"), "view_spectrum", viewRadioGroup);
    setUpRadio (linearButton, ui ("直線"), "scale_linear", scaleRadioGroup);
    setUpRadio (decibelButton, "dB", "scale_decibels", scaleRadioGroup);
    waveformButton.setConnectedEdges (juce::Button::ConnectedOnRight);
    edcButton.setConnectedEdges (juce::Button::ConnectedOnLeft | juce::Button::ConnectedOnRight);
    spectrumButton.setConnectedEdges (juce::Button::ConnectedOnLeft);
    linearButton.setConnectedEdges (juce::Button::ConnectedOnRight);
    decibelButton.setConnectedEdges (juce::Button::ConnectedOnLeft);
    edcButton.setTooltip (ui ("減衰曲線（Schroeder の逆積分）。帯域ごと、0 dB は時刻 0 の値"));

    waveformButton.onClick = [this] { if (waveformButton.getToggleState()) setView (View::waveform); };
    edcButton.onClick = [this] { if (edcButton.getToggleState()) setView (View::edc); };
    spectrumButton.onClick = [this] { if (spectrumButton.getToggleState()) setView (View::spectrum); };
    linearButton.onClick = [this] { if (linearButton.getToggleState()) setWaveformScale (WaveformScale::linear); };
    decibelButton.onClick = [this] { if (decibelButton.getToggleState()) setWaveformScale (WaveformScale::decibels); };

    bandBox.setComponentID ("edc_band");
    bandBox.addItem (ui ("全帯域"), allBandsItemId);
    for (std::size_t band = 0; band < simulationBandCount; ++band)
        bandBox.addItem (bandLabel (band) + " Hz", static_cast<int> (band) + 1);
    bandBox.onChange = [this] {
        const auto id = bandBox.getSelectedId();
        setEdcBand (id == allBandsItemId || id < 1 ? std::nullopt : std::optional<std::size_t> (static_cast<std::size_t> (id - 1)));
    };
    addAndMakeVisible (bandBox);

    addAndMakeVisible (*plot);
    addAndMakeVisible (*rt60Chart);
    rt60NoteLabel.setText (rt60Note(), juce::dontSendNotification);
    rt60NoteLabel.setFont (uiFont (theme::smallFontHeight));
    rt60NoteLabel.setColour (juce::Label::textColourId, theme::secondaryText);
    rt60NoteLabel.setJustificationType (juce::Justification::topLeft);
    rt60NoteLabel.setMinimumHorizontalScale (0.85f);
    rt60NoteLabel.setTooltip (ui ("帯域の境の前後で、合成と分析の帯域フィルタが重なるため（known-limitations.md 2.4 節）。"
                                  "例: 2 kHz が 0.89 秒、4 kHz が 0.23 秒の部屋で、IR の 4 kHz の値は 0.73 秒"));
    addAndMakeVisible (rt60NoteLabel);
    addAndMakeVisible (*table);

    updateControls();
    update();
}

AnalysisPanel::~AnalysisPanel() = default;

void AnalysisPanel::update()
{
    if (currentTab == Tab::wave)
        wave->update();
    auto latest = processor.simulation().latestAnalysis();
    // By generation, not by the space settings: the same space makes another
    // IR at another sample rate or channel count.
    const auto older = latest != nullptr && latest->generation != processor.simulation().offeredGeneration();
    if (latest != shown || older != shownForOlderSettings)
        showAnalysis (std::move (latest), older);
}

void AnalysisPanel::showAnalysis (std::shared_ptr<const DisplayAnalysis> analysis, bool forOlderSettings)
{
    shown = std::move (analysis);
    shownForOlderSettings = forOlderSettings;
    repaint();
}

void AnalysisPanel::setView (View newView)
{
    currentView = newView;
    updateControls();
    resized();
    repaint();
}

void AnalysisPanel::setTab (Tab newTab)
{
    currentTab = newTab;
    if (currentTab == Tab::wave)
        wave->update();
    updateControls();
    resized();
    repaint();
}

void AnalysisPanel::layoutWavePanel()
{
    const auto width = std::max (1, waveView.getWidth() - waveView.getScrollBarThickness());
    if (wave->getWidth() != width)
        wave->setSize (width, std::max (1, wave->getHeight()));
    const auto height = std::max (1, wave->preferredHeight());
    if (wave->getHeight() != height)
        wave->setSize (width, height);
}

void AnalysisPanel::setWaveformScale (WaveformScale newScale)
{
    scale = newScale;
    updateControls();
    plot->repaint();
}

void AnalysisPanel::setEdcBand (std::optional<std::size_t> band)
{
    edcBand = band;
    updateControls();
    plot->repaint();
}

void AnalysisPanel::updateControls()
{
    waveformButton.setToggleState (currentView == View::waveform, juce::dontSendNotification);
    edcButton.setToggleState (currentView == View::edc, juce::dontSendNotification);
    spectrumButton.setToggleState (currentView == View::spectrum, juce::dontSendNotification);
    linearButton.setToggleState (scale == WaveformScale::linear, juce::dontSendNotification);
    decibelButton.setToggleState (scale == WaveformScale::decibels, juce::dontSendNotification);
    bandBox.setSelectedId (edcBand ? static_cast<int> (*edcBand) + 1 : allBandsItemId, juce::dontSendNotification);
    analysisTab.setToggleState (currentTab == Tab::analysis, juce::dontSendNotification);
    waveTab.setToggleState (currentTab == Tab::wave, juce::dontSendNotification);
    const auto analysing = currentTab == Tab::analysis;
    for (auto* component : std::initializer_list<juce::Component*> { &waveformButton, &edcButton, &spectrumButton, plot.get(), rt60Chart.get(),
                                                                     &rt60NoteLabel, table.get() })
        component->setVisible (analysing);
    linearButton.setVisible (analysing && currentView == View::waveform);
    decibelButton.setVisible (analysing && currentView == View::waveform);
    bandBox.setVisible (analysing && currentView == View::edc);
    waveView.setVisible (! analysing);
}

juce::Rectangle<float> AnalysisPanel::plotArea() const
{
    return plot->lineArea() + plot->getPosition().toFloat();
}

juce::Rectangle<int> AnalysisPanel::rt60ChartBounds() const
{
    return rt60Chart->getBounds();
}

juce::Rectangle<int> AnalysisPanel::tableBounds() const
{
    return table->getBounds();
}

CellText AnalysisPanel::tableCell (int row, std::size_t band) const
{
    if (shown == nullptr || band >= simulationBandCount)
        return {};
    const auto& acoustic = shown->acoustic;
    const auto& decay = acoustic.decay.bands[band];
    switch (row)
    {
        case 0:
            return rt60Cell (decay, band);
        case 1:
            return edtCell (decay, band);
        case 2:
            return c80Cell (decay, band);
        case 3:
            return directToReverberantCell (acoustic.directToReverberantBandsDb[band], band);
        case 4:
            return referenceCell (shown->sabineSeconds[band], true, band);
        case 5:
            return referenceCell (shown->eyringSeconds[band], false, band);
        default:
            return {};
    }
}

void AnalysisPanel::paint (juce::Graphics& g)
{
    // The tabs stand for the title.
    drawPanel (g, getLocalBounds(), {});
    if (currentTab == Tab::wave)
        return;

    if (shown != nullptr && shownForOlderSettings)
    {
        g.setColour (theme::warning);
        g.setFont (uiFont (theme::smallFontHeight));
        g.drawText (ui ("前の設定の IR の分析"), captionArea, juce::Justification::centredRight);
    }
    else if (shown != nullptr && currentView == View::waveform)
    {
        g.setColour (theme::secondaryText);
        g.setFont (uiFont (theme::smallFontHeight));
        g.drawText (ui ("Wet の IR（時刻 0 は直接音の到達。直接音は Dry 側）"), captionArea, juce::Justification::centredRight);
    }

    // The broadband values.
    if (shown == nullptr)
        return;
    const auto& acoustic = shown->acoustic;
    const std::array<std::pair<juce::String, CellText>, 4> items { {
        { "C80", broadbandC80Cell (acoustic.c80Db) },
        { "D/R", broadbandDirectToReverberantCell (acoustic.directToReverberantDb) },
        { ui ("初期反射"), firstReflectionCell (acoustic.firstReflectionSeconds) },
        { ui ("IR 長"), CellText { juce::String (shown->settings.irLengthSeconds, 2) + ui (" 秒"), {}, {}, true } },
    } };
    auto area = summaryArea;
    const auto width = area.getWidth() / static_cast<int> (items.size());
    for (const auto& [name, cell] : items)
    {
        auto item = area.removeFromLeft (width);
        g.setColour (theme::secondaryText);
        g.setFont (uiFont (theme::smallFontHeight));
        g.drawText (name, item.removeFromTop (13), juce::Justification::centredLeft);
        g.setColour (cell.measured ? theme::primaryText : theme::secondaryText);
        g.setFont (uiFont (theme::bodyFontHeight + 1.0f, juce::Font::bold));
        g.drawText (cell.text, item, juce::Justification::centredLeft);
    }
}

juce::String AnalysisPanel::getTooltip()
{
    if (shown == nullptr || currentTab == Tab::wave)
        return {};
    const auto position = getMouseXYRelative();
    if (! summaryArea.contains (position))
        return {};
    const auto& acoustic = shown->acoustic;
    const auto index = (position.x - summaryArea.getX()) * 4 / std::max (1, summaryArea.getWidth());
    switch (index)
    {
        case 0:
            return broadbandC80Cell (acoustic.c80Db).tooltip;
        case 1:
            return broadbandDirectToReverberantCell (acoustic.directToReverberantDb).tooltip;
        case 2:
            return firstReflectionCell (acoustic.firstReflectionSeconds).tooltip;
        default:
            return ui ("IR の長さ（詳細設定）。分析 ") + juce::String (juce::roundToInt (shown->analysisSeconds * 1000.0)) + ui (" ms");
    }
}

void AnalysisPanel::resized()
{
    auto area = getLocalBounds().reduced (10, 6);
    auto tabs = area.removeFromTop (20);
    analysisTab.setBounds (tabs.removeFromLeft (analysisTabWidth));
    waveTab.setBounds (tabs.removeFromLeft (waveTabWidth));
    captionArea = tabs.withTrimmedLeft (8);
    area.removeFromTop (4);

    // The low band's tab takes all of the panel below the tabs.
    waveView.setBounds (area.withTrimmedRight (-6));
    layoutWavePanel();

    auto controls = area.removeFromTop (24);
    waveformButton.setBounds (controls.removeFromLeft (72));
    edcButton.setBounds (controls.removeFromLeft (52));
    spectrumButton.setBounds (controls.removeFromLeft (84));
    controls.removeFromLeft (8);
    decibelButton.setBounds (controls.removeFromRight (40));
    linearButton.setBounds (controls.removeFromRight (48));
    bandBox.setBounds (controls.removeFromRight (std::min (110, controls.getWidth())));
    area.removeFromTop (4);

    summaryArea = area.removeFromBottom (32);
    area.removeFromBottom (6);
    table->setBounds (area.removeFromBottom ((tableRowCount + 1) * tableRowHeight));
    area.removeFromBottom (4);
    rt60NoteLabel.setBounds (area.removeFromBottom (28));
    rt60Chart->setBounds (area.removeFromBottom (std::clamp (area.getHeight() / 3, 56, 90)));
    area.removeFromBottom (4);
    plot->setBounds (area);
}

} // namespace spatial::plugin
