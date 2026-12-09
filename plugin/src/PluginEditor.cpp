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
// The line below the room view (the version).
constexpr int versionHeight = 22;
// The editors that are open (all on the message thread). JUCE's default look
// is theirs while one is.
int openEditors = 0;
} // namespace

SpatialReverbEditor::SpatialReverbEditor (SpatialReverbProcessor& owner)
    : AudioProcessorEditor (owner),
      reverb (owner),
      headerBar (owner),
      spacePanel (owner),
      roomView (owner),
      analysisPanel (owner),
      strip (owner.parameterState())
{
    setLookAndFeel (&lookAndFeel.get());
    // JUCE makes the menus and dialogs with the default look before they
    // join the editor (their text is measured then), and finds a menu's
    // parent through it (EditorLookAndFeel::getParentComponentForMenuOptions).
    juce::LookAndFeel::setDefaultLookAndFeel (&lookAndFeel.get());
    ++openEditors;
    // paint fills the whole editor with an opaque colour. Saying so lets JUCE
    // skip what lies behind it, and is required on Windows for a window with
    // a native title bar (the window tests put the editor in one).
    setOpaque (true);

    headerBar.onSettingsChanged = [this] {
        spacePanel.refresh();
        refresh();
    };
    shownLoads = owner.loadCount();
    spacePanel.onHeightChanged = [this] { spacePanel.setSize (spacePanel.getWidth(), spacePanel.preferredHeight()); };
    addAndMakeVisible (headerBar);

    viewport.setViewedComponent (&spacePanel, false);
    viewport.setScrollBarsShown (true, false);
    viewport.setScrollBarThickness (8);
    addAndMakeVisible (viewport);

    // The room view: a drag shows in the space panel at once, and a face's
    // menu lists and chooses the same items as the panel's material box.
    roomView.onSpaceChanged = [this] { spacePanel.refresh(); };
    roomView.materialItems = [this] (Face face) {
        std::vector<RoomViewport::MaterialItem> items;
        if (auto* box = spacePanel.materialBox (face))
            for (auto index = 0; index < box->getNumItems(); ++index)
            {
                const auto itemId = box->getItemId (index);
                items.push_back ({ itemId, box->getItemText (index), itemId == box->getSelectedId() });
            }
        return items;
    };
    roomView.onMaterialChosen = [this] (Face face, int itemId) {
        spacePanel.chooseMaterial (face, itemId);
        spacePanel.refresh();
    };
    addAndMakeVisible (roomView);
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
    if (--openEditors == 0)
        juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
}

void SpatialReverbEditor::timerCallback()
{
    refresh();
}

void SpatialReverbEditor::refresh()
{
    // A state loaded by the host, or a preset: the panels show the new space.
    if (reverb.loadCount() != shownLoads)
    {
        shownLoads = reverb.loadCount();
        spacePanel.refresh();
        roomView.showState (reverb.roomViewState());
    }
    headerBar.update();
    // The low band's field plays one frame per tick (LF-Step 7c).
    advanceWaveFieldPlayback (reverb);
    roomView.update();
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

    drawPanel (g, roomArea, {});
    // Below the room view: the version.
    g.setColour (theme::secondaryText);
    g.setFont (uiFont (theme::smallFontHeight));
    const auto versionText = juce::String ("Version ") + juce::String (SPATIAL_PLUGIN_VERSION_STRING) + "  (core "
                             + juce::String (std::string (spatial::libraryVersionString())) + ")";
    g.drawText (versionText, roomArea.reduced (10, 6).removeFromBottom (14), juce::Justification::centredRight);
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
    roomView.setBounds (roomArea.reduced (1).withTrimmedBottom (versionHeight));

    // The space panel scrolls inside its frame, below the frame's title.
    viewport.setBounds (spaceArea.withTrimmedTop (28).reduced (2, 2));
    const auto panelWidth = viewport.getWidth() - viewport.getScrollBarThickness();
    spacePanel.setSize (panelWidth, 10);
    spacePanel.setSize (panelWidth, spacePanel.preferredHeight());
}

} // namespace spatial::plugin
