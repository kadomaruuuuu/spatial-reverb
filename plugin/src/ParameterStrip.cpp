#include "ParameterStrip.h"

#include "EditorTheme.h"

#include <string_view>

namespace spatial::plugin
{

ParameterStrip::ParameterStrip (juce::AudioProcessorValueTreeState& state)
{
    for (std::size_t index = 0; index < knobIds.size(); ++index)
    {
        auto& knob = knobs[index];
        auto* parameter = state.getParameter (knobIds[index]);
        jassert (parameter != nullptr);

        // The name the host shows (docs/gui-design.md: the knobs are named
        // like the host parameters).
        knob.name.setText (parameter->getName (64), juce::dontSendNotification);
        knob.name.setFont (uiFont (theme::bodyFontHeight));
        knob.name.setJustificationType (juce::Justification::centredBottom);
        knob.name.setColour (juce::Label::textColourId, theme::secondaryText);
        knob.name.setMinimumHorizontalScale (0.8f);
        addAndMakeVisible (knob.name);

        knob.slider.setComponentID (knobIds[index]);
        knob.slider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        knob.slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 84, 20);
        const auto unit = parameter->getLabel();
        if (unit.isNotEmpty())
            knob.slider.setTextValueSuffix (" " + unit);
        knob.attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (state, knobIds[index], knob.slider);
        addAndMakeVisible (knob.slider);
    }

    for (std::size_t index = 0; index < switchIds.size(); ++index)
    {
        auto& entry = switches[index];
        auto* parameter = state.getParameter (switchIds[index]);
        jassert (parameter != nullptr);
        entry.button.setButtonText (parameter->getName (32));
        entry.button.setComponentID (switchIds[index]);
        entry.button.setClickingTogglesState (true);
        entry.attachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (state, switchIds[index], entry.button);
        addAndMakeVisible (entry.button);
    }

    widthNote.setText (ui ("ヘッドホン: 100 % 以外では方向の手がかりも変わります"), juce::dontSendNotification);
    widthNote.setFont (uiFont (theme::smallFontHeight));
    widthNote.setColour (juce::Label::textColourId, theme::warning);
    widthNote.setJustificationType (juce::Justification::centred);
    widthNote.setTooltip (ui ("ヘッドホン用の IR は HRTF で左右の時間差とレベル差を作ります。Width を 100 % 以外にすると、その差も変わり、音の方向が崩れます"));
    addChildComponent (widthNote);
}

ParameterStrip::~ParameterStrip() = default;

void ParameterStrip::setWidthNoteVisible (bool visible)
{
    if (widthNote.isVisible() != visible)
        widthNote.setVisible (visible);
}

void ParameterStrip::paint (juce::Graphics& g)
{
    drawPanel (g, getLocalBounds(), {});
}

void ParameterStrip::resized()
{
    auto area = getLocalBounds().reduced (8, 6);
    // The note sits on its own line at the bottom, under Width.
    auto noteLine = area.removeFromBottom (16);

    auto switchArea = area.removeFromRight (juce::jlimit (90, 130, area.getWidth() / 10));
    const auto knobWidth = area.getWidth() / static_cast<int> (knobs.size());
    for (std::size_t index = 0; index < knobs.size(); ++index)
    {
        auto column = area.removeFromLeft (knobWidth);
        knobs[index].name.setBounds (column.removeFromTop (30));
        knobs[index].slider.setBounds (column);
        if (std::string_view (knobIds[index]) == "stereo_width")
            widthNote.setBounds (noteLine.withX (column.getCentreX() - 170).withWidth (340));
    }

    switchArea.removeFromTop (30);
    const auto buttonHeight = std::min (30, switchArea.getHeight() / 2 - 4);
    for (auto& entry : switches)
    {
        entry.button.setBounds (switchArea.removeFromTop (buttonHeight).reduced (6, 0));
        switchArea.removeFromTop (6);
    }
}

} // namespace spatial::plugin
