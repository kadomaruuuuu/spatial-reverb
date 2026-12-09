#pragma once

// The editor (docs/gui-design.md 2): the header, the space settings on the
// left, the room view in the middle, the acoustic analysis on the right and
// the 11 DSP parameters at the bottom. It runs on the message
// thread only and reads the simulation's state with a 30 Hz timer
// (docs/threading-model.md 2).

#include "AnalysisPanel.h"
#include "EditorTheme.h"
#include "HeaderBar.h"
#include "ParameterStrip.h"
#include "RoomViewport.h"
#include "SpacePanel.h"

#include <juce_audio_processors/juce_audio_processors.h>

namespace spatial::plugin
{

class SpatialReverbProcessor;

class SpatialReverbEditor final : public juce::AudioProcessorEditor,
                                  private juce::Timer
{
public:
    explicit SpatialReverbEditor (SpatialReverbProcessor& owner);
    ~SpatialReverbEditor() override;

    void paint (juce::Graphics& g) override;
    void resized() override;

    static constexpr int defaultWidth = 1200;
    static constexpr int defaultHeight = 760;
    static constexpr int minimumWidth = 960;
    static constexpr int minimumHeight = 620;
    static constexpr int refreshRateHz = 30;

    // For tests.
    [[nodiscard]] HeaderBar& header() noexcept { return headerBar; }
    [[nodiscard]] SpacePanel& space() noexcept { return spacePanel; }
    [[nodiscard]] AnalysisPanel& analysis() noexcept { return analysisPanel; }
    [[nodiscard]] RoomViewport& room() noexcept { return roomView; }
    [[nodiscard]] ParameterStrip& parameterStrip() noexcept { return strip; }
    [[nodiscard]] juce::Viewport& spaceViewport() noexcept { return viewport; }
    // Runs what the timer runs (the status, the analysis, the room view's
    // paths, the Width note).
    void refresh();

private:
    void timerCallback() override;

    SpatialReverbProcessor& reverb;
    // Declared first, so it outlives the components that use it. Shared by
    // the open editors, and JUCE's default look while one is open, so that
    // the menus and dialogs JUCE makes take it too (SpatialReverbEditor's
    // constructor).
    juce::SharedResourcePointer<EditorLookAndFeel> lookAndFeel;
    juce::TooltipWindow tooltipWindow { this, 500 };
    HeaderBar headerBar;
    SpacePanel spacePanel;
    juce::Viewport viewport;
    RoomViewport roomView;
    AnalysisPanel analysisPanel;
    ParameterStrip strip;
    // The processor's loadCount when the panels last showed its space and
    // its room view state (a state or a preset loaded since: refresh).
    std::uint64_t shownLoads = 0;
    juce::Rectangle<int> spaceArea;
    juce::Rectangle<int> roomArea;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SpatialReverbEditor)
};

} // namespace spatial::plugin
