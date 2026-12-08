#pragma once

// The low band's tab of the analysis panel (LF-Step 7; docs/gui-design.md
// 12): the settings of the low-frequency wave simulation, its state and why
// the IR is the geometric one, Cancel and Recalculate, the spectra of the
// geometric, low-frequency and hybrid IRs, the mode list, the values of the
// computation and the export of the low-frequency IR. LF-Step 7b
// (gui-design.md 13) added the audition and the decay of the low bands,
// LF-Step 7c (gui-design.md 14) the choices of the field that the room view
// draws (the kind, the frequency, the playback and the time). It shows what
// SimulationManager published (the offered report and the WaveDisplay) and
// computes nothing itself (CLAUDE.md: the GUI reads the manager's results
// only). The panel scrolls inside a viewport of the analysis panel.

#include "SpacePanel.h"
#include "WaveDescription.h"
#include "WaveFieldView.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace spatial::plugin
{

class SpatialReverbProcessor;

class WavePanel final : public juce::Component,
                        public juce::TooltipClient
{
public:
    explicit WavePanel (SpatialReverbProcessor& processor);
    ~WavePanel() override;

    // Reads the settings, the state and the latest display (the editor's
    // 30 Hz timer); lays out and repaints what changed.
    void update();
    // Shows a display directly (tests). forOlderSettings: it is not the
    // display of the IR offered last (the panel says so).
    void showDisplay (std::shared_ptr<const WaveDisplay> display, bool forOlderSettings = false);
    [[nodiscard]] const WaveDisplay* shownDisplay() const noexcept { return shown.get(); }
    [[nodiscard]] bool showsOlderDisplay() const noexcept { return shownForOlderSettings; }
    [[nodiscard]] const WaveStatusView& statusView() const noexcept { return status; }
    [[nodiscard]] const std::vector<WaveValueRow>& valueRows() const noexcept { return values; }

    // Called when preferredHeight changed.
    std::function<void()> onHeightChanged;
    // The height the panel needs at its width.
    [[nodiscard]] int preferredHeight() const;

    // For tests.
    [[nodiscard]] juce::ToggleButton& enabledToggle() noexcept { return enabled; }
    [[nodiscard]] juce::TextButton& autoButton() noexcept { return automatic; }
    [[nodiscard]] juce::TextButton& manualButton() noexcept { return manual; }
    [[nodiscard]] NumberRow& crossoverRow() noexcept { return crossover; }
    [[nodiscard]] juce::ToggleButton& overBudgetToggle() noexcept { return overBudget; }
    [[nodiscard]] juce::TextButton& cancelButton() noexcept { return cancel; }
    [[nodiscard]] juce::TextButton& recalculateButton() noexcept { return recalculate; }
    [[nodiscard]] juce::TextButton& computeOverBudgetButton() noexcept { return computeOverBudget; }
    [[nodiscard]] juce::TextButton& exportButton() noexcept { return exportWave; }
    [[nodiscard]] juce::TextButton& auditionButton (WaveAudition audition) noexcept;
    // The decay of the low bands (LF-Step 7b): the band buttons (one per
    // low-frequency decay band; those of the display's bands are shown), the
    // band shown, where the EDC plot draws, and the table.
    [[nodiscard]] juce::TextButton& decayBandButton (std::size_t band) noexcept { return decayBandButtons[band]; }
    void setDecayBand (std::size_t band);
    [[nodiscard]] std::size_t decayBand() const noexcept { return selectedDecayBand; }
    [[nodiscard]] juce::Rectangle<float> decayPlotArea() const;
    [[nodiscard]] bool decayVisible() const;
    // The rows of the decay table (the IRs that have a decay) and their
    // cells: column 0 the IR, 1 T20, 2 T30, 3 EDT, for the band shown.
    [[nodiscard]] int decayRowCount() const noexcept;
    [[nodiscard]] juce::String decayCell (int row, int column) const;
    // Where the spectrum plot draws its lines, in this panel's coordinates.
    [[nodiscard]] juce::Rectangle<float> spectrumPlotArea() const;
    [[nodiscard]] bool spectrumVisible() const;
    // The rows of the mode table (theory, peaks) and their texts.
    [[nodiscard]] int modeRowCount() const noexcept;
    [[nodiscard]] juce::String theoryCell (int row) const;
    [[nodiscard]] juce::String peakCell (int row) const;
    [[nodiscard]] const juce::String& exportMessage() const noexcept { return exportText; }
    // The field's choices (LF-Step 7c): shown with the display; the kind
    // buttons, the frequencies of the display (the box's items are their
    // indexes + 1), the playback and the time.
    [[nodiscard]] bool fieldVisible() const;
    [[nodiscard]] juce::TextButton& fieldKindButton (WaveFieldKind kind) noexcept { return kind == WaveFieldKind::level ? fieldLevel : fieldTime; }
    [[nodiscard]] juce::ComboBox& fieldFrequencyBox() noexcept { return fieldFrequency; }
    [[nodiscard]] juce::TextButton& fieldPlayButton() noexcept { return fieldPlay; }
    [[nodiscard]] juce::Slider& fieldTimeSlider() noexcept { return fieldTimeBar; }
    // The text under the choices (what the colours mean, or why there is no
    // field), and the time shown.
    [[nodiscard]] juce::String fieldNote() const;
    [[nodiscard]] juce::String fieldTimeText() const;

    // Chooses the file to export to and calls back with it (an empty file:
    // cancelled). It asks before it chooses a file that exists. Null: an
    // asynchronous juce::FileChooser. Tests set it.
    std::function<void (std::function<void (const juce::File&)>)> chooseExportFile;
    // Asks whether to replace the file, which exists, and calls back with
    // the answer: for the file written when it is not the one chosen
    // (exportFileFor). Null: JUCE's asynchronous dialog. Tests set it.
    std::function<void (const juce::File&, std::function<void (bool)>)> confirmOverwrite;
    // The file written for the file chosen: the chosen one when its name
    // ends in ".wav" (in any case), otherwise one with ".wav" added to the
    // whole name ("take.txt" gives "take.txt.wav", "St. Mary" "St. Mary.wav";
    // docs/gui-design.md 12.7).
    [[nodiscard]] static juce::File exportFileFor (const juce::File& chosen);
    // Writes the display's low-frequency IR to the file as a 32-bit float
    // WAV (the channels of the Wet output at the host's rate, as the CLI's
    // --wave-ir). False when there is none or the file cannot be written.
    [[nodiscard]] static bool writeWaveImpulseResponse (const WaveDisplay& display, const juce::File& file);

    void paint (juce::Graphics& g) override;
    void resized() override;
    juce::String getTooltip() override;

private:
    class SpectrumPlot;
    class ModeTable;
    class DecayPlot;

    // A row of the decay table.
    struct DecayRow
    {
        juce::String name;
        juce::Colour colour;
        const DecayAnalysis* decay = nullptr;
    };
    [[nodiscard]] std::vector<DecayRow> decayRows() const;

    struct Heading
    {
        juce::String text;
        juce::String note;
        int y = 0;
    };

    void layout (bool apply, int& height) const;
    // Shows the processor's field choices in the controls; fills the
    // frequency box again for another display.
    void showFieldChoices();
    void changeFieldView (const std::function<void (WaveFieldViewState&)>& change);
    void edit (const std::function<void (WaveAcousticsSettings&)>& change, bool now);
    void setAudition (WaveAudition audition);
    void showSettings();
    void startExport();
    void exportChosen (std::shared_ptr<const WaveDisplay> display, const juce::File& chosen);
    void exportTo (const WaveDisplay& display, const juce::File& file);

    SpatialReverbProcessor& processor;
    std::shared_ptr<const WaveDisplay> shown;
    bool shownForOlderSettings = false;
    WaveStatusView status;
    std::vector<WaveValueRow> values;
    juce::String exportText;
    int lastHeight = 0;

    juce::ToggleButton enabled;
    juce::Label modeLabel;
    juce::TextButton automatic;
    juce::TextButton manual;
    NumberRow crossover;
    juce::Label automaticNote;
    juce::ToggleButton overBudget;
    juce::TextButton cancel;
    juce::TextButton recalculate;
    juce::TextButton computeOverBudget;
    juce::TextButton exportWave;
    juce::Label auditionLabel;
    juce::TextButton auditionHybrid;
    juce::TextButton auditionGeometric;
    juce::TextButton auditionWave;
    std::array<juce::TextButton, lowDecayBandCount> decayBandButtons;
    std::size_t selectedDecayBand = 0;
    std::unique_ptr<DecayPlot> decayPlot;
    std::unique_ptr<SpectrumPlot> spectrum;
    std::unique_ptr<ModeTable> modeTable;
    juce::Viewport modeViewport;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::TextButton fieldLevel;
    juce::TextButton fieldTime;
    juce::ComboBox fieldFrequency;
    juce::TextButton fieldPlay;
    juce::Slider fieldTimeBar;
    // What the controls show: the display whose frequencies the box lists,
    // and the choices.
    const WaveDisplay* fieldListed = nullptr;
    std::optional<WaveFieldViewState> fieldShownView;

    // Where the layout put what the panel paints itself.
    mutable std::vector<Heading> headings;
    mutable juce::Rectangle<int> statusArea;
    mutable juce::Rectangle<int> progressArea;
    mutable juce::Rectangle<int> placeholderArea;
    mutable juce::Rectangle<int> modeNoteArea;
    mutable juce::Rectangle<int> valuesArea;
    mutable juce::Rectangle<int> exportTextArea;
    mutable juce::Rectangle<int> decayTableArea;
    mutable juce::Rectangle<int> fieldNoteArea;
    mutable juce::Rectangle<int> fieldTimeArea;
};

} // namespace spatial::plugin
