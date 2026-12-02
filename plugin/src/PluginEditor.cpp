#include "PluginEditor.h"

#include "PluginProcessor.h"

#include <spatial/Version.h>

namespace spatial::plugin
{

namespace
{
const juce::Colour backgroundColour { 0xff16181d };
const juce::Colour primaryTextColour { 0xffe6e8ec };
const juce::Colour secondaryTextColour { 0xff8b919c };
} // namespace

SpatialReverbEditor::SpatialReverbEditor (SpatialReverbProcessor& owner)
    : AudioProcessorEditor (owner)
{
    setResizable (true, true);
    setResizeLimits (minimumWidth, minimumHeight, minimumWidth * 3, minimumHeight * 3);
    setSize (defaultWidth, defaultHeight);
}

SpatialReverbEditor::~SpatialReverbEditor() = default;

void SpatialReverbEditor::paint (juce::Graphics& g)
{
    g.fillAll (backgroundColour);

    auto area = getLocalBounds().reduced (24);

    g.setColour (primaryTextColour);
    g.setFont (juce::FontOptions (28.0f, juce::Font::bold));
    g.drawText ("Spatial Reverb", area.removeFromTop (40), juce::Justification::centredLeft);

    g.setColour (secondaryTextColour);
    g.setFont (juce::FontOptions (15.0f));
    const auto versionText = juce::String ("Version ") + juce::String (SPATIAL_PLUGIN_VERSION_STRING)
                           + "  (core " + juce::String (std::string (spatial::libraryVersionString())) + ")";
    g.drawText (versionText, area.removeFromTop (24), juce::Justification::centredLeft);
    g.drawText ("Step 1: audio passes through unchanged.", area.removeFromTop (24), juce::Justification::centredLeft);
}

void SpatialReverbEditor::resized()
{
}

} // namespace spatial::plugin
