#include "EditorTheme.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <cmath>

namespace spatial::plugin
{

const juce::String& editorTypefaceName()
{
    static const juce::String name = [] {
        const auto available = juce::Font::findAllTypefaceNames();
        for (const auto* candidate : { "Noto Sans CJK JP", "Noto Sans JP", "Source Han Sans JP", "Source Han Sans", "IPAexGothic", "IPAGothic",
                                       "TakaoGothic", "VL Gothic", "Yu Gothic UI", "Meiryo UI", "Meiryo", "Hiragino Sans",
                                       "Hiragino Kaku Gothic ProN" })
            if (available.contains (candidate))
                return juce::String (candidate);
        return juce::String();
    }();
    return name;
}

juce::FontOptions uiFont (float height, int styleFlags)
{
    const auto& name = editorTypefaceName();
    const auto options = name.isEmpty() ? juce::FontOptions (height, styleFlags) : juce::FontOptions (name, height, styleFlags);
    // In points: the size of the main font stays as it was, and the glyphs
    // of a fallback font get the same em size (JUCE scales a font given by
    // its height to its own ascent + descent, which made the Japanese
    // glyphs of the fallback font about 20 % smaller than the Latin ones).
    return options.withPointHeight (juce::Font (options).getHeightInPoints());
}

juce::Font withEditorTypeface (juce::Font font)
{
    const auto& name = editorTypefaceName();
    if (name.isNotEmpty() && font.getTypefaceName() == juce::Font::getDefaultSansSerifFontName())
        font.setTypefaceName (name);
    return font.withPointHeight (font.getHeightInPoints());
}

juce::Component* popupParentFor (juce::Component& from)
{
    if (auto* editor = dynamic_cast<juce::AudioProcessorEditor*> (&from))
        return editor;
    return from.findParentComponentOfClass<juce::AudioProcessorEditor>();
}

juce::MessageBoxOptions messageBoxFrom (juce::MessageBoxOptions options, juce::Component* owner)
{
    if (auto* parent = owner != nullptr ? popupParentFor (*owner) : nullptr)
        return options.withParentComponent (parent);
    return options.withAssociatedComponent (owner);
}

namespace
{
// As LookAndFeel_V2 lays out a tooltip, with the editor's font.
juce::TextLayout layoutTooltip (const juce::String& text, juce::Colour colour)
{
    constexpr float maxWidth = 420.0f;
    juce::AttributedString string;
    string.setWordWrap (juce::AttributedString::WordWrap::byChar);
    string.setJustification (juce::Justification::centredLeft);
    string.append (text, uiFont (theme::tooltipFontHeight), colour);
    juce::TextLayout layout;
    layout.createLayoutWithBalancedLineLengths (string, maxWidth);
    return layout;
}
} // namespace

EditorLookAndFeel::EditorLookAndFeel()
{
    setColourScheme ({ theme::background, theme::panel, theme::field, theme::panelBorder, theme::primaryText, theme::accent,
                       theme::primaryText, theme::accent, theme::primaryText });
    // JUCE's own text in JUCE's default font (the "?" of a message box's
    // icon) in the editor's font while this look is JUCE's default (JUCE
    // looks a font up through the default look). Under Wine, JUCE's default
    // font on Windows drew no "?".
    if (editorTypefaceName().isNotEmpty())
        setDefaultSansSerifTypefaceName (editorTypefaceName());

    setColour (juce::ResizableWindow::backgroundColourId, theme::background);
    setColour (juce::Label::textColourId, theme::primaryText);
    setColour (juce::Slider::textBoxTextColourId, theme::primaryText);
    setColour (juce::Slider::textBoxBackgroundColourId, theme::field);
    setColour (juce::Slider::textBoxOutlineColourId, theme::panelBorder);
    setColour (juce::Slider::trackColourId, theme::accent);
    setColour (juce::Slider::backgroundColourId, theme::field);
    setColour (juce::Slider::thumbColourId, theme::primaryText);
    setColour (juce::Slider::rotarySliderFillColourId, theme::accent);
    setColour (juce::Slider::rotarySliderOutlineColourId, theme::field);
    setColour (juce::ComboBox::backgroundColourId, theme::field);
    setColour (juce::ComboBox::outlineColourId, theme::panelBorder);
    setColour (juce::ComboBox::textColourId, theme::primaryText);
    setColour (juce::ComboBox::arrowColourId, theme::secondaryText);
    setColour (juce::PopupMenu::backgroundColourId, theme::panel);
    setColour (juce::PopupMenu::highlightedBackgroundColourId, theme::accent.withAlpha (0.35f));
    setColour (juce::TextButton::buttonColourId, theme::field);
    setColour (juce::TextButton::buttonOnColourId, theme::accent.withAlpha (0.75f));
    setColour (juce::TextButton::textColourOffId, theme::primaryText);
    setColour (juce::TextButton::textColourOnId, juce::Colours::white);
    setColour (juce::TextEditor::backgroundColourId, theme::field);
    setColour (juce::TextEditor::textColourId, theme::primaryText);
    setColour (juce::TextEditor::highlightColourId, theme::accent.withAlpha (0.4f));
    setColour (juce::TextEditor::outlineColourId, theme::panelBorder);
    setColour (juce::TooltipWindow::backgroundColourId, juce::Colour (0xff2e333d));
    setColour (juce::TooltipWindow::textColourId, theme::primaryText);
    setColour (juce::TooltipWindow::outlineColourId, theme::panelBorder);
    setColour (juce::ScrollBar::thumbColourId, theme::panelBorder.brighter (0.3f));
}

void EditorLookAndFeel::drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height, float sliderPos, float startAngle,
                                          float endAngle, juce::Slider& slider)
{
    const auto bounds = juce::Rectangle<float> (static_cast<float> (x), static_cast<float> (y), static_cast<float> (width),
                                                static_cast<float> (height))
                            .reduced (4.0f);
    const auto radius = std::min (bounds.getWidth(), bounds.getHeight()) / 2.0f;
    const auto centre = bounds.getCentre();
    const auto lineWidth = std::max (2.0f, radius * 0.16f);
    const auto arcRadius = radius - lineWidth * 0.5f;
    const auto angle = startAngle + sliderPos * (endAngle - startAngle);

    juce::Path track;
    track.addCentredArc (centre.x, centre.y, arcRadius, arcRadius, 0.0f, startAngle, endAngle, true);
    g.setColour (theme::field.brighter (0.15f));
    g.strokePath (track, juce::PathStrokeType (lineWidth, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    if (slider.isEnabled())
    {
        juce::Path value;
        value.addCentredArc (centre.x, centre.y, arcRadius, arcRadius, 0.0f, startAngle, angle, true);
        g.setColour (theme::accent);
        g.strokePath (value, juce::PathStrokeType (lineWidth, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    const auto pointerLength = arcRadius * 0.55f;
    const juce::Point<float> tip (centre.x + std::sin (angle) * pointerLength, centre.y - std::cos (angle) * pointerLength);
    g.setColour (theme::primaryText);
    g.drawLine ({ centre, tip }, 2.0f);
}

juce::Component* EditorLookAndFeel::getParentComponentForMenuOptions (const juce::PopupMenu::Options& options)
{
    if (auto* parent = options.getParentComponent())
        return parent;
    if (auto* target = options.getTargetComponent())
        return popupParentFor (*target);
    return nullptr;
}

juce::PopupMenu::Options EditorLookAndFeel::getOptionsForComboBoxPopupMenu (juce::ComboBox& box, juce::Label& label)
{
    auto options = LookAndFeel_V4::getOptionsForComboBoxPopupMenu (box, label);
    if (auto* parent = popupParentFor (box))
    {
        const auto spaceBelow = parent->getHeight() - parent->getLocalArea (&box, box.getLocalBounds()).getBottom();
        // One row more than the items, for separators and the menu's border.
        const auto menuHeight = (box.getNumItems() + 1) * label.getHeight();
        if (menuHeight <= spaceBelow)
            return options.withItemThatMustBeVisible (0); // No item lined up with the box.
    }
    return options;
}

juce::Font EditorLookAndFeel::getLabelFont (juce::Label& label)
{
    return withEditorTypeface (label.getFont());
}

juce::Font EditorLookAndFeel::getComboBoxFont (juce::ComboBox&)
{
    return uiFont (theme::bodyFontHeight);
}

juce::Font EditorLookAndFeel::getTextButtonFont (juce::TextButton&, int buttonHeight)
{
    return uiFont (std::min (theme::bodyFontHeight, static_cast<float> (buttonHeight) * 0.6f));
}

juce::Font EditorLookAndFeel::getPopupMenuFont()
{
    return uiFont (theme::bodyFontHeight + 1.0f);
}

juce::Font EditorLookAndFeel::getAlertWindowTitleFont()
{
    return uiFont (theme::headingFontHeight + 2.0f, juce::Font::bold);
}

juce::Font EditorLookAndFeel::getAlertWindowMessageFont()
{
    return uiFont (theme::bodyFontHeight + 1.0f);
}

juce::Font EditorLookAndFeel::getAlertWindowFont()
{
    return uiFont (theme::bodyFontHeight);
}

juce::Rectangle<int> EditorLookAndFeel::getTooltipBounds (const juce::String& tipText, juce::Point<int> screenPos, juce::Rectangle<int> parentArea)
{
    const auto layout = layoutTooltip (tipText, juce::Colours::black);
    const auto width = static_cast<int> (layout.getWidth() + 16.0f);
    const auto height = static_cast<int> (layout.getHeight() + 10.0f);
    return juce::Rectangle<int> (screenPos.x > parentArea.getCentreX() ? screenPos.x - (width + 12) : screenPos.x + 24,
                                 screenPos.y > parentArea.getCentreY() ? screenPos.y - (height + 6) : screenPos.y + 6, width, height)
        .constrainedWithin (parentArea);
}

void EditorLookAndFeel::drawTooltip (juce::Graphics& g, const juce::String& text, int width, int height)
{
    g.fillAll (findColour (juce::TooltipWindow::backgroundColourId));
    g.setColour (findColour (juce::TooltipWindow::outlineColourId));
    g.drawRect (0, 0, width, height, 1);
    layoutTooltip (text, findColour (juce::TooltipWindow::textColourId))
        .draw (g, juce::Rectangle<float> (static_cast<float> (width), static_cast<float> (height)).reduced (8.0f, 5.0f));
}

void drawPanel (juce::Graphics& g, juce::Rectangle<int> area, const juce::String& title)
{
    g.setColour (theme::panel);
    g.fillRoundedRectangle (area.toFloat(), 4.0f);
    g.setColour (theme::panelBorder);
    g.drawRoundedRectangle (area.toFloat().reduced (0.5f), 4.0f, 1.0f);
    if (title.isNotEmpty())
    {
        g.setColour (theme::secondaryText);
        g.setFont (uiFont (theme::headingFontHeight, juce::Font::bold));
        g.drawText (title, area.reduced (10, 6).removeFromTop (18), juce::Justification::centredLeft);
    }
}

} // namespace spatial::plugin
