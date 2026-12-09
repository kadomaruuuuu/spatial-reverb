#pragma once

// Colours, fonts and the look of the editor (docs/gui-design.md 1: a dark
// theme that puts readable numbers first).

#include <juce_gui_basics/juce_gui_basics.h>

namespace spatial::plugin
{

// Text in the source files is UTF-8. juce::String's const char* constructor
// takes ASCII only (it asserts otherwise), so every text with Japanese goes
// through this.
[[nodiscard]] inline juce::String ui (const char* utf8)
{
    return juce::String::fromUTF8 (utf8);
}

namespace theme
{
inline const juce::Colour background { 0xff16181d };
inline const juce::Colour panel { 0xff1d2027 };
inline const juce::Colour panelBorder { 0xff2c313b };
inline const juce::Colour field { 0xff262a33 };
inline const juce::Colour primaryText { 0xffe6e8ec };
inline const juce::Colour secondaryText { 0xff8b919c };
inline const juce::Colour accent { 0xff4fa3ff };
inline const juce::Colour grid { 0xff2a2e37 };
inline const juce::Colour warning { 0xffe8b04a };
inline const juce::Colour error { 0xffe5534b };
inline const juce::Colour ready { 0xff5cc98a };
// The waveform: the early part and the late part (docs/gui-design.md 5),
// the right channel lighter than the left.
inline const juce::Colour earlyPart { 0xfff2a33a };
inline const juce::Colour latePart { 0xff4fa3ff };
// Reference values (Sabine, Eyring).
inline const juce::Colour reference { 0xff9c8cd9 };

inline constexpr float bodyFontHeight = 13.0f;
inline constexpr float smallFontHeight = 11.5f;
inline constexpr float headingFontHeight = 13.5f;
inline constexpr float tooltipFontHeight = 13.0f;
} // namespace theme

// The family of the editor's text: a font with Japanese glyphs if JUCE
// lists one of the usual ones (no font is bundled). Empty otherwise (JUCE on
// Linux lists only .ttf and .otf files, so not the .ttc of Noto Sans CJK),
// and the text uses JUCE's default sans-serif font, whose fallback (through
// fontconfig on Linux) draws the Japanese glyphs.
[[nodiscard]] const juce::String& editorTypefaceName();
// The editor's font: the family above, sized in points (see uiFont in the
// .cpp file).
[[nodiscard]] juce::FontOptions uiFont (float height, int styleFlags = juce::Font::plain);
// The font with the editor's family if it uses the default sans-serif one,
// sized in points.
[[nodiscard]] juce::Font withEditorTypeface (juce::Font font);

// The component that the editor's menus and dialogs are shown in: the
// plugin editor that `from` is in, so that they are children of the editor
// and not windows of their own (they take the editor's look and font, and
// no separate window or its drop shadow reaches the window manager). Null if
// `from` is in no editor; JUCE then opens a window of its own.
[[nodiscard]] juce::Component* popupParentFor (juce::Component& from);

// The options of a message box shown inside the editor that `owner` is in,
// centred in it (popupParentFor), or, in no editor, in a window of its own
// around `owner`. A box inside the editor gets no associated component:
// JUCE centres a box around that component in screen coordinates before the
// box joins its parent, which put the boxes above the editor's top.
[[nodiscard]] juce::MessageBoxOptions messageBoxFrom (juce::MessageBoxOptions options, juce::Component* owner);

class EditorLookAndFeel final : public juce::LookAndFeel_V4
{
public:
    EditorLookAndFeel();

    // Menus that use this look (combo boxes, and the editor's own menus)
    // open inside the editor (popupParentFor).
    juce::Component* getParentComponentForMenuOptions (const juce::PopupMenu::Options& options) override;
    // A combo box's menu that fits below the box opens there. JUCE lines the
    // ticked item up with the box, and inside the editor a menu cannot reach
    // above the editor's top, so a box near the top (the quality) had the
    // items above the ticked one scrolled out of sight.
    juce::PopupMenu::Options getOptionsForComboBoxPopupMenu (juce::ComboBox& box, juce::Label& label) override;

    void drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height, float sliderPosProportional, float rotaryStartAngle,
                           float rotaryEndAngle, juce::Slider& slider) override;
    juce::Font getLabelFont (juce::Label& label) override;
    juce::Font getComboBoxFont (juce::ComboBox& box) override;
    juce::Font getTextButtonFont (juce::TextButton& button, int buttonHeight) override;
    juce::Font getPopupMenuFont() override;
    juce::Font getAlertWindowTitleFont() override;
    juce::Font getAlertWindowMessageFont() override;
    juce::Font getAlertWindowFont() override;
    juce::Rectangle<int> getTooltipBounds (const juce::String& tipText, juce::Point<int> screenPos, juce::Rectangle<int> parentArea) override;
    void drawTooltip (juce::Graphics& g, const juce::String& text, int width, int height) override;
};

// A heading drawn on a panel.
void drawPanel (juce::Graphics& g, juce::Rectangle<int> area, const juce::String& title);

} // namespace spatial::plugin
