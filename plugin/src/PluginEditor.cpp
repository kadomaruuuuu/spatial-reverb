#include "PluginEditor.h"

#include "PluginProcessor.h"

#include <spatial/Version.h>

#include <cmath>

namespace spatial::plugin
{

namespace
{
constexpr int headerHeight = 46;
constexpr int stripHeight = 146;
constexpr int gap = 8;
} // namespace

SpatialReverbEditor::SpatialReverbEditor (SpatialReverbProcessor& owner)
    : AudioProcessorEditor (owner),
      reverb (owner),
      headerBar (owner),
      spacePanel (owner),
      analysisPanel (owner),
      strip (owner.parameterState())
{
    setLookAndFeel (&lookAndFeel);

    headerBar.onSettingsChanged = [this] { spacePanel.refresh(); };
    spacePanel.onHeightChanged = [this] { spacePanel.setSize (spacePanel.getWidth(), spacePanel.preferredHeight()); };
    addAndMakeVisible (headerBar);

    viewport.setViewedComponent (&spacePanel, false);
    viewport.setScrollBarsShown (true, false);
    viewport.setScrollBarThickness (8);
    addAndMakeVisible (viewport);
    addAndMakeVisible (analysisPanel);
    addAndMakeVisible (strip);

    setResizable (true, true);
    setResizeLimits (minimumWidth, minimumHeight, minimumWidth * 3, minimumHeight * 3);
    setSize (defaultWidth, defaultHeight);

    refresh();
    startTimerHz (refreshRateHz);
}

SpatialReverbEditor::~SpatialReverbEditor()
{
    stopTimer();
    setLookAndFeel (nullptr);
}

void SpatialReverbEditor::timerCallback()
{
    refresh();
}

void SpatialReverbEditor::refresh()
{
    headerBar.update();
    analysisPanel.update();

    // The Width note: the headphone playback with Width not 100 %
    // (docs/gui-design.md 4).
    const auto* width = reverb.parameterState().getRawParameterValue (parameterIds::stereoWidth);
    const auto headphones = reverb.spaceSettings().playback == PlaybackMode::headphones;
    strip.setWidthNoteVisible (headphones && width != nullptr && std::abs (width->load() - 100.0f) > 0.05f);
}

void SpatialReverbEditor::paint (juce::Graphics& g)
{
    g.fillAll (theme::background);

    drawPanel (g, spaceArea, ui ("空間設定"));

    // The room view comes in Step 8 (docs/gui-design.md 3).
    drawPanel (g, roomArea, {});
    g.setColour (theme::secondaryText);
    g.setFont (uiFont (theme::bodyFontHeight));
    auto text = roomArea.reduced (16);
    g.drawFittedText (ui ("空間エディタ（Step 8 で作ります）"), text.removeFromTop (text.getHeight() / 2 + 10).removeFromBottom (20),
                      juce::Justification::centred, 1);
    g.setFont (uiFont (theme::smallFontHeight));
    const auto versionText = juce::String ("Version ") + juce::String (SPATIAL_PLUGIN_VERSION_STRING) + "  (core "
                             + juce::String (std::string (spatial::libraryVersionString())) + ")";
    g.drawText (versionText, roomArea.reduced (10, 8).removeFromBottom (14), juce::Justification::centredRight);
}

void SpatialReverbEditor::resized()
{
    auto area = getLocalBounds();
    headerBar.setBounds (area.removeFromTop (headerHeight));
    area.reduce (gap, gap);
    strip.setBounds (area.removeFromBottom (stripHeight));
    area.removeFromBottom (gap);

    spaceArea = area.removeFromLeft (juce::jlimit (280, 340, getWidth() / 4));
    area.removeFromLeft (gap);
    analysisPanel.setBounds (area.removeFromRight (juce::jlimit (400, 520, getWidth() * 3 / 8)));
    area.removeFromRight (gap);
    roomArea = area;

    // The space panel scrolls inside its frame, below the frame's title.
    viewport.setBounds (spaceArea.withTrimmedTop (28).reduced (2, 2));
    const auto panelWidth = viewport.getWidth() - viewport.getScrollBarThickness();
    spacePanel.setSize (panelWidth, 10);
    spacePanel.setSize (panelWidth, spacePanel.preferredHeight());
}

} // namespace spatial::plugin
