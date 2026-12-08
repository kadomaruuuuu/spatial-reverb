#pragma once

// The acoustic analysis panel (docs/gui-design.md 5). It shows the analysis
// SimulationManager published for the IR it offered last
// (SimulationManager::latestAnalysis); it computes nothing itself
// (CLAUDE.md: the GUI reads the manager's results only). Its second tab
// (LF-Step 7, gui-design.md 12) is the low band's panel, in a viewport.

#include "AnalysisGeometry.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <memory>
#include <optional>

namespace spatial::plugin
{

class SpatialReverbProcessor;
class WavePanel;

class AnalysisPanel final : public juce::Component,
                            public juce::TooltipClient
{
public:
    explicit AnalysisPanel (SpatialReverbProcessor& processor);
    ~AnalysisPanel() override;

    // Picks up a newer analysis (the editor's 30 Hz timer).
    void update();
    // Shows an analysis directly (tests). forOlderSettings: it is not the
    // analysis of the IR offered last (the panel says so).
    void showAnalysis (std::shared_ptr<const DisplayAnalysis> analysis, bool forOlderSettings = false);
    [[nodiscard]] const DisplayAnalysis* shownAnalysis() const noexcept { return shown.get(); }
    [[nodiscard]] bool showsOlderAnalysis() const noexcept { return shownForOlderSettings; }
    // True while the analysis shown is that of the IR offered last and the
    // audio thread has not taken that IR yet (the IR before sounds).
    [[nodiscard]] bool showsAnalysisBeforeItSounds() const noexcept { return shownBeforeItSounds; }
    // The note beside the tabs (the audition of the IR that sounds, the
    // older analysis, the analysis of an IR that waits, the waveform's time
    // origin), as painted.
    [[nodiscard]] juce::String captionText() const;

    enum class View
    {
        waveform,
        edc,
        spectrum
    };
    void setView (View view);
    [[nodiscard]] View view() const noexcept { return currentView; }

    // The tabs: "音響分析" and "低域".
    enum class Tab
    {
        analysis,
        wave
    };
    void setTab (Tab tab);
    [[nodiscard]] Tab tab() const noexcept { return currentTab; }
    [[nodiscard]] WavePanel& wavePanel() noexcept { return *wave; }
    [[nodiscard]] juce::Viewport& waveViewport() noexcept { return waveView; }
    [[nodiscard]] juce::TextButton& analysisTabButton() noexcept { return analysisTab; }
    [[nodiscard]] juce::TextButton& waveTabButton() noexcept { return waveTab; }
    void setWaveformScale (WaveformScale scale);
    [[nodiscard]] WaveformScale waveformScale() const noexcept { return scale; }
    // A band, or every band when empty.
    void setEdcBand (std::optional<std::size_t> band);

    // Where the plot draws its lines, in this panel's coordinates.
    [[nodiscard]] juce::Rectangle<float> plotArea() const;
    // The RT60 chart's bars and the table, in this panel's coordinates.
    [[nodiscard]] juce::Rectangle<int> rt60ChartBounds() const;
    [[nodiscard]] juce::Rectangle<int> tableBounds() const;
    // The text of a table cell (row 0 RT60, 1 EDT, 2 C80, 3 D/R, 4 Sabine,
    // 5 Eyring).
    [[nodiscard]] CellText tableCell (int row, std::size_t band) const;

    void paint (juce::Graphics& g) override;
    void resized() override;
    juce::String getTooltip() override;

    static constexpr int tableRowCount = 6;

private:
    class Plot;
    class Rt60Chart;
    class BandTable;

    void updateControls();
    void layoutWavePanel();

    SpatialReverbProcessor& processor;
    std::shared_ptr<const DisplayAnalysis> shown;
    bool shownForOlderSettings = false;
    View currentView = View::waveform;
    Tab currentTab = Tab::analysis;
    WaveformScale scale = WaveformScale::linear;
    std::optional<std::size_t> edcBand;
    bool shownBeforeItSounds = false;
    // SimulationManager::soundingAudition, read by update.
    std::optional<WaveAudition> soundingAudition;

    juce::TextButton analysisTab;
    juce::TextButton waveTab;
    juce::Viewport waveView;
    std::unique_ptr<WavePanel> wave;
    juce::TextButton waveformButton;
    juce::TextButton edcButton;
    juce::TextButton spectrumButton;
    juce::TextButton linearButton;
    juce::TextButton decibelButton;
    juce::ComboBox bandBox;
    std::unique_ptr<Plot> plot;
    std::unique_ptr<Rt60Chart> rt60Chart;
    juce::Label rt60NoteLabel;
    std::unique_ptr<BandTable> table;
    juce::Rectangle<int> summaryArea;
    juce::Rectangle<int> captionArea;
};

} // namespace spatial::plugin
