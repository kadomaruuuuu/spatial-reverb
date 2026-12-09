// The editor's menus and dialogs open inside the editor, not in windows of
// their own (docs/gui-design.md 15): JUCE's default look is the editor's
// while an editor is open, the editor's look puts a menu in the editor, a
// combo box's menu that fits below its box opens there, and the presets'
// dialogs are given the editor as their parent. In a window of its own, a
// menu was blurred by the window manager under Wine (behind its drop
// shadow's window), and JUCE's default font drew no Japanese there.

#include "DisplayConnection.h"
#include "EditorTheme.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "TestTemporaryFolder.h"
#include "TestTimeLimits.h"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <functional>
#include <memory>
#include <optional>

using namespace spatial;
using namespace spatial::plugin;
using spatial::test::DisplayConnection;

namespace
{

bool defaultLookIsTheEditors()
{
    return dynamic_cast<EditorLookAndFeel*> (&juce::LookAndFeel::getDefaultLookAndFeel()) != nullptr;
}

// Deletes the editor the way a plugin host does (the processor is told first).
void deleteEditor (SpatialReverbProcessor& processor, std::unique_ptr<juce::AudioProcessorEditor>& editor)
{
    processor.editorBeingDeleted (editor.get());
    editor.reset();
}

bool runMessageLoopUntil (const std::function<bool()>& condition, std::chrono::milliseconds timeout)
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (! condition())
    {
        if (std::chrono::steady_clock::now() > deadline)
            return false;
        juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
    }
    return true;
}

// Closes the menus and dialogs a test left open (also when a check failed).
void closePopups()
{
    juce::PopupMenu::dismissAllActiveMenus();
    juce::ModalComponentManager::getInstance()->cancelAllModalComponents();
    runMessageLoopUntil ([] { return juce::Component::getCurrentlyModalComponent() == nullptr; }, test::generousLimit);
    // A closed menu or box is deleted by a later message.
    juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
}

// An editor in a window of its own, as a host shows it, whose user presets
// live in a temporary folder. The popups are closed before the editor goes.
struct ShownEditor
{
    ShownEditor()
    {
        processor.presets().setUserDirectory (temporary.folder.getChildFile ("presets"));
        editor.reset (processor.createEditorAndMakeActive());
        REQUIRE (editor != nullptr);
        view = dynamic_cast<SpatialReverbEditor*> (editor.get());
        REQUIRE (view != nullptr);
        editor->addToDesktop (juce::ComponentPeer::windowHasTitleBar);
        editor->setVisible (true);
    }

    ~ShownEditor()
    {
        closePopups();
        deleteEditor (processor, editor);
    }

    // The menu or dialog just opened: the modal component (JUCE's message
    // boxes come with a later message), inside the editor and not on the
    // desktop.
    juce::Component& popupInside()
    {
        REQUIRE (runMessageLoopUntil ([] { return juce::Component::getCurrentlyModalComponent() != nullptr; }, test::generousLimit));
        auto* popup = juce::Component::getCurrentlyModalComponent();
        REQUIRE (popup != nullptr);
        CHECK (popup->getParentComponent() == editor.get());
        CHECK_FALSE (popup->isOnDesktop());
        CHECK (juce::Desktop::getInstance().getNumComponents() == windows);
        CHECK (editor->getLocalBounds().contains (popup->getBounds()));
        return *popup;
    }

    spatial::test::TemporaryFolder temporary { "spatial-editor-popup-test" };
    SpatialReverbProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor;
    SpatialReverbEditor* view = nullptr;
    int windows = 0;
};

// The dialog's buttons are as wide as their text needs, measured with the
// look they are drawn with (JUCE measures them when they are added, before
// the dialog joins the editor).
void checkButtonsFitTheirText (juce::Component& dialog)
{
    auto buttons = 0;
    for (auto* child : dialog.getChildren())
        if (auto* button = dynamic_cast<juce::TextButton*> (child))
        {
            ++buttons;
            CAPTURE (button->getButtonText());
            CHECK (&button->getLookAndFeel() == &juce::LookAndFeel::getDefaultLookAndFeel());
            CHECK (button->getWidth() >= button->getBestWidthForHeight (button->getHeight()));
        }
    CHECK (buttons > 0);
}

} // namespace

TEST_CASE ("While an editor is open JUCE's default look is the editor's, until the last editor closes", "[plugin][editor][popup]")
{
    REQUIRE_FALSE (defaultLookIsTheEditors());

    SpatialReverbProcessor first;
    SpatialReverbProcessor second;
    std::unique_ptr<juce::AudioProcessorEditor> firstEditor (first.createEditorAndMakeActive());
    REQUIRE (firstEditor != nullptr);
    CHECK (&juce::LookAndFeel::getDefaultLookAndFeel() == &firstEditor->getLookAndFeel());

    // A second editor shares the look.
    std::unique_ptr<juce::AudioProcessorEditor> secondEditor (second.createEditorAndMakeActive());
    REQUIRE (secondEditor != nullptr);
    CHECK (&secondEditor->getLookAndFeel() == &firstEditor->getLookAndFeel());

    deleteEditor (first, firstEditor);
    CHECK (&juce::LookAndFeel::getDefaultLookAndFeel() == &secondEditor->getLookAndFeel());

    deleteEditor (second, secondEditor);
    CHECK_FALSE (defaultLookIsTheEditors());
}

TEST_CASE ("Menus and message boxes go inside the editor that their target is in", "[plugin][editor][popup]")
{
    SpatialReverbProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditorAndMakeActive());
    REQUIRE (editor != nullptr);
    auto* view = dynamic_cast<SpatialReverbEditor*> (editor.get());
    REQUIRE (view != nullptr);
    auto& look = editor->getLookAndFeel();
    auto& presetButton = view->header().presets().presetButton();
    const juce::PopupMenu::Options options;

    CHECK (look.getParentComponentForMenuOptions (options.withTargetComponent (&presetButton)) == editor.get());
    CHECK (look.getParentComponentForMenuOptions (options.withTargetComponent (&view->room())) == editor.get());
    CHECK (look.getParentComponentForMenuOptions (options.withTargetComponent (editor.get())) == editor.get());
    CHECK (popupParentFor (presetButton) == editor.get());

    // A parent the caller chose is kept.
    juce::Component chosen;
    CHECK (look.getParentComponentForMenuOptions (options.withTargetComponent (&presetButton).withParentComponent (&chosen)) == &chosen);

    // Outside an editor, or without a target: a window of its own.
    juce::Component outside;
    CHECK (look.getParentComponentForMenuOptions (options.withTargetComponent (&outside)) == nullptr);
    CHECK (look.getParentComponentForMenuOptions (options) == nullptr);
    CHECK (popupParentFor (outside) == nullptr);

    // A message box: centred in the editor (no associated component, which
    // JUCE would centre it around in screen coordinates), or around its
    // owner in a window of its own.
    const auto inside = messageBoxFrom (juce::MessageBoxOptions().withTitle ("Box"), &presetButton);
    CHECK (inside.getParentComponent() == editor.get());
    CHECK (inside.getAssociatedComponent() == nullptr);
    CHECK (inside.getTitle() == "Box");
    const auto alone = messageBoxFrom (juce::MessageBoxOptions(), &outside);
    CHECK (alone.getParentComponent() == nullptr);
    CHECK (alone.getAssociatedComponent() == &outside);

    deleteEditor (processor, editor);
}

TEST_CASE ("A combo box menu that fits below its box opens below it, and otherwise lines up the ticked item", "[plugin][editor][popup]")
{
    SpatialReverbProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditorAndMakeActive());
    REQUIRE (editor != nullptr);
    auto* view = dynamic_cast<SpatialReverbEditor*> (editor.get());
    REQUIRE (view != nullptr);
    editor->setSize (SpatialReverbEditor::minimumWidth, SpatialReverbEditor::minimumHeight);
    auto& look = editor->getLookAndFeel();

    // The quality, near the editor's top: no item is lined up with the box
    // (JUCE's id 0), so the menu opens below it with all its items.
    auto& quality = view->header().qualityBox();
    REQUIRE (quality.getNumItems() == 5);
    REQUIRE (quality.getSelectedId() != 0);
    juce::Label label;
    label.setSize (quality.getWidth(), quality.getHeight());
    const auto qualityOptions = look.getOptionsForComboBoxPopupMenu (quality, label);
    CHECK (qualityOptions.getItemThatMustBeVisible() == 0);
    CHECK (qualityOptions.getTargetComponent() == &quality);

    // A box at the editor's bottom: JUCE's placement, the ticked item lined
    // up with the box.
    juce::ComboBox low;
    for (auto id = 1; id <= 5; ++id)
        low.addItem ("Item " + juce::String (id), id);
    low.setSelectedId (3, juce::dontSendNotification);
    editor->addAndMakeVisible (low);
    low.setBounds (10, editor->getHeight() - 30, 120, 24);
    label.setSize (low.getWidth(), low.getHeight());
    CHECK (look.getOptionsForComboBoxPopupMenu (low, label).getItemThatMustBeVisible() == 3);

    // Outside an editor: JUCE's placement too.
    editor->removeChildComponent (&low);
    CHECK (look.getOptionsForComboBoxPopupMenu (low, label).getItemThatMustBeVisible() == 3);

    deleteEditor (processor, editor);
}

// JUCE's default font on Windows (Verdana) has no Japanese glyphs, and drew
// none under Wine. Where no font with them is found (editorTypefaceName is
// empty), the editor's font is the default one too.
TEST_CASE ("The dialogs use the editor's font", "[plugin][editor][popup]")
{
    EditorLookAndFeel look;
    const auto editorFont = juce::Font (uiFont (theme::bodyFontHeight)).getTypefaceName();
    for (const auto& font : { look.getAlertWindowTitleFont(), look.getAlertWindowMessageFont(), look.getAlertWindowFont() })
    {
        CHECK (font.getTypefaceName() == editorFont);
        CHECK (font.getHeightInPoints() >= juce::Font (uiFont (theme::bodyFontHeight)).getHeightInPoints());
    }
    CHECK (look.getAlertWindowTitleFont().isBold());

    // JUCE's own text in JUCE's default font (the "?" of a message box's
    // icon) takes the editor's font too, where one is found.
    if (editorTypefaceName().isNotEmpty())
    {
        const auto typeface = look.getTypefaceForFont (juce::Font (juce::FontOptions (12.0f, juce::Font::bold)));
        REQUIRE (typeface != nullptr);
        CHECK (typeface->getName() == editorTypefaceName());
    }
}

// The menus and dialogs shown, in a window. Without DISPLAY the test is
// skipped, unless SPATIAL_REQUIRE_DISPLAY=1 (CI).
TEST_CASE ("The editor's menus and dialogs open inside the editor, not in windows of their own", "[plugin][editor][popup][gui]")
{
    const DisplayConnection display;
    INFO (display.describe());
    if (display.state() == DisplayConnection::State::notConfigured)
    {
        if (DisplayConnection::isRequired())
            FAIL ("SPATIAL_REQUIRE_DISPLAY=1, but DISPLAY is not set");
        SKIP ("no display (DISPLAY is not set)");
    }
    REQUIRE (display.state() == DisplayConnection::State::connected);

    ShownEditor shown;
    shown.windows = juce::Desktop::getInstance().getNumComponents();
    auto& bar = shown.view->header().presets();
    auto ignore = [] (auto) {};

    SECTION ("the preset menu")
    {
        bar.showPresetMenu();
        shown.popupInside();
    }
    SECTION ("the quality menu, below the box")
    {
        auto& quality = shown.view->header().qualityBox();
        quality.showPopup();
        const auto& menu = shown.popupInside();
        CHECK (menu.getY() >= shown.editor->getLocalArea (&quality, quality.getLocalBounds()).getBottom());
    }
    SECTION ("the material menu of the room view")
    {
        auto& room = shown.view->room();
        room.setView (RoomView::top);
        const auto floor = room.geometry().project ({ 1.0, 5.0, 0.0 });
        const juce::Point<float> at { static_cast<float> (floor.x), static_cast<float> (floor.y) };
        REQUIRE_FALSE (room.objectAt (at).has_value());
        const auto now = juce::Time::getCurrentTime();
        const auto event = [&] (juce::ModifierKeys modifiers) {
            return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), at, modifiers, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &room, &room,
                                     now, at, now, 1, false);
        };
        room.mouseDown (event (juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier)));
        room.mouseUp (event ({}));
        shown.popupInside();
    }
    SECTION ("the name dialog")
    {
        bar.dialogs.askName ("Hall", ignore);
        checkButtonsFitTheirText (shown.popupInside());
    }
    SECTION ("the question")
    {
        bar.dialogs.confirm ("Replace it?", "Replace", ignore);
        checkButtonsFitTheirText (shown.popupInside());
    }
    SECTION ("the error")
    {
        bar.dialogs.showError ("It could not be read.");
        checkButtonsFitTheirText (shown.popupInside());
    }
}
