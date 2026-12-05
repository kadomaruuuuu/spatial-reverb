// The presets and the saved room view in the editor (Step 9,
// docs/gui-design.md 11): the header at the smallest size, the preset menu,
// ◀ ▶, the modified mark, save, import, export and delete (the dialogs are
// replaced by answers, except in the test of JUCE's name dialog; the user's
// presets go to a temporary folder), and the room view's view, layers and
// camera kept in the state.

#include "DisplayConnection.h"
#include "EditorTheme.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "TestTemporaryFolder.h"
#include "TestTimeLimits.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

using namespace spatial;
using namespace spatial::plugin;
using spatial::test::DisplayConnection;

namespace
{

juce::String utf8 (const char* text)
{
    return juce::String::fromUTF8 (text);
}

bool sameBits (double a, double b)
{
    return std::bit_cast<std::uint64_t> (a) == std::bit_cast<std::uint64_t> (b);
}

// A folder that is removed again (not made yet).
struct TemporaryFolder : spatial::test::TemporaryFolder
{
    TemporaryFolder() : spatial::test::TemporaryFolder ("spatial-preset-editor-test") {}
};

// The first descendant of `root` with this component ID and type.
template <typename Type>
Type* find (juce::Component& root, const juce::String& id)
{
    for (auto* child : root.getChildren())
    {
        if (child->getComponentID() == id)
            if (auto* typed = dynamic_cast<Type*> (child))
                return typed;
        if (auto* found = find<Type> (*child, id))
            return found;
    }
    return nullptr;
}

// An editor whose user presets live in a temporary folder and whose dialogs
// answer as the test says.
struct PresetFixture
{
    PresetFixture()
    {
        processor.presets().setUserDirectory (temporary.folder.getChildFile ("presets"));
        editor.reset (processor.createEditorAndMakeActive());
        REQUIRE (editor != nullptr);
        view = dynamic_cast<SpatialReverbEditor*> (editor.get());
        REQUIRE (view != nullptr);
        auto& dialogs = bar().dialogs;
        dialogs.showMenu = [this] (juce::PopupMenu menu, std::function<void (int)> answer) {
            shownMenu = std::move (menu);
            answer (menuAnswer);
        };
        dialogs.askName = [this] (const juce::String& suggested, std::function<void (std::optional<juce::String>)> answer) {
            suggestedName = suggested;
            answer (nameAnswer);
        };
        dialogs.confirm = [this] (const juce::String& question, const juce::String&, std::function<void (bool)> answer) {
            questions.add (question);
            answer (confirmAnswer);
        };
        dialogs.showError = [this] (const juce::String& message) { errors.add (message); };
        dialogs.chooseImportFile = [this] (std::function<void (std::optional<juce::File>)> answer) { answer (fileAnswer); };
        dialogs.chooseExportFile = [this] (const juce::String& suggested, std::function<void (std::optional<juce::File>)> answer) {
            suggestedName = suggested;
            answer (fileAnswer);
        };
    }

    ~PresetFixture()
    {
        processor.editorBeingDeleted (editor.get());
        editor.reset();
    }

    PresetBar& bar() { return view->header().presets(); }

    juce::Slider& slider (const char* id)
    {
        auto* found = find<juce::Slider> (*editor, id);
        REQUIRE (found != nullptr);
        return *found;
    }

    // The id of the menu item with this text (searched in the submenus too).
    std::optional<int> itemWithText (const juce::String& text)
    {
        bar().showPresetMenu();
        juce::PopupMenu::MenuItemIterator items (shownMenu, true);
        while (items.next())
            if (items.getItem().text == text && items.getItem().itemID != 0)
                return items.getItem().itemID;
        return std::nullopt;
    }

    void chooseFromMenu (const juce::String& text)
    {
        const auto item = itemWithText (text);
        REQUIRE (item.has_value());
        menuAnswer = *item;
        bar().showPresetMenu();
        menuAnswer = 0;
    }

    // Changes the room's width in the space panel (as the user would).
    void editWidth (double widthM) { slider ("room_width").setValue (widthM, juce::sendNotificationSync); }

    TemporaryFolder temporary;
    SpatialReverbProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor;
    SpatialReverbEditor* view = nullptr;

    juce::PopupMenu shownMenu;
    int menuAnswer = 0;
    std::optional<juce::String> nameAnswer;
    bool confirmAnswer = false;
    std::optional<juce::File> fileAnswer;
    juce::String suggestedName;
    juce::StringArray questions;
    juce::StringArray errors;
};

const SpacePreset& factoryPreset (const char* name)
{
    for (const auto& preset : PresetManager::factoryPresets())
        if (preset.name == name)
            return preset;
    FAIL ("no factory preset " << name);
    return PresetManager::factoryPresets().front();
}

bool sameRoomView (const RoomViewState& a, const RoomViewState& b)
{
    return a.view == b.view && a.layers == b.layers && sameBits (a.camera.azimuthDegrees, b.camera.azimuthDegrees)
        && sameBits (a.camera.elevationDegrees, b.camera.elevationDegrees) && sameBits (a.camera.zoom, b.camera.zoom);
}

// Runs JUCE's message loop until the condition holds or the time is up.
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

// Closes the dialogs a test left open (also when a check failed), so that no
// modal window is left for the next test.
struct DialogsClosedAtEnd
{
    ~DialogsClosedAtEnd()
    {
        juce::ModalComponentManager::getInstance()->cancelAllModalComponents();
        runMessageLoopUntil ([] { return juce::Component::getCurrentlyModalComponent() == nullptr; }, test::generousLimit);
        // A closed box is deleted by a later message.
        juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
    }
};

// Deletes the editor the way a plugin host does (the processor is told first).
struct EditorDeletedAtEnd
{
    SpatialReverbProcessor& processor;
    std::unique_ptr<juce::AudioProcessorEditor>& editor;

    ~EditorDeletedAtEnd()
    {
        processor.editorBeingDeleted (editor.get());
        editor.reset();
    }
};

} // namespace

TEST_CASE ("At 960 x 620 the header holds the presets, the quality, the playback mode and the state side by side", "[plugin][editor][preset]")
{
    PresetFixture fixture;
    const auto width = GENERATE (SpatialReverbEditor::minimumWidth, SpatialReverbEditor::defaultWidth);
    fixture.editor->setSize (width, width == SpatialReverbEditor::minimumWidth ? SpatialReverbEditor::minimumHeight : SpatialReverbEditor::defaultHeight);
    auto& header = fixture.view->header();
    CAPTURE (width);

    std::vector<juce::Rectangle<int>> areas { header.presets().getBounds(), header.qualityBox().getBounds(), header.headphonesButton().getBounds(),
                                              header.speakersButton().getBounds(), header.statusBounds() };
    for (std::size_t index = 0; index < areas.size(); ++index)
    {
        CAPTURE (index);
        CHECK (header.getLocalBounds().contains (areas[index]));
        CHECK (! areas[index].isEmpty());
        for (auto other = index + 1; other < areas.size(); ++other)
            CHECK_FALSE (areas[index].intersects (areas[other]));
    }
    // Left to right in the order of docs/gui-design.md 2.
    CHECK (areas[0].getRight() <= areas[1].getX());
    CHECK (areas[3].getRight() <= areas[4].getX());
    CHECK (header.statusBounds().getWidth() >= 230);
    // The product name gives way at the smallest width only.
    CHECK (header.showsProductName() == (width == SpatialReverbEditor::defaultWidth));

    auto& bar = header.presets();
    std::vector<juce::Component*> parts { &bar.presetButton(), &bar.previousButton(), &bar.nextButton(), &bar.saveButton(), &bar.importButton() };
    for (std::size_t index = 0; index < parts.size(); ++index)
    {
        CHECK (bar.getLocalBounds().contains (parts[index]->getBounds()));
        for (auto other = index + 1; other < parts.size(); ++other)
            CHECK_FALSE (parts[index]->getBounds().intersects (parts[other]->getBounds()));
    }
    // 保存 and 読込 fit their buttons.
    for (auto* button : { &bar.saveButton(), &bar.importButton() })
    {
        auto& textButton = dynamic_cast<juce::TextButton&> (*button);
        const auto font = textButton.getLookAndFeel().getTextButtonFont (textButton, textButton.getHeight());
        CHECK (juce::GlyphArrangement::getStringWidth (font, textButton.getButtonText()) <= static_cast<float> (textButton.getWidth() - 8));
    }

    // Every factory preset's name fits whole; with the modified mark, the
    // mark is always whole.
    auto& selector = bar.presetButton();
    for (const auto& preset : PresetManager::factoryPresets())
    {
        CAPTURE (preset.name);
        selector.setPreset (preset.name, false);
        CHECK (juce::GlyphArrangement::getStringWidth (PresetSelectorButton::nameFont(), preset.name) <= static_cast<float> (selector.nameArea().getWidth()));
        selector.setPreset (preset.name, true);
        CHECK (juce::GlyphArrangement::getStringWidth (PresetSelectorButton::markFont(), PresetSelectorButton::markText())
               <= static_cast<float> (selector.markArea().getWidth()));
        CHECK (selector.nameArea().getRight() < selector.markArea().getX());
        CHECK (selector.nameArea().getWidth() > 40);
    }
}

TEST_CASE ("Choosing a preset in the menu shows its space in every panel, and the quality stays", "[plugin][editor][preset]")
{
    PresetFixture fixture;
    auto& bar = fixture.bar();
    CHECK (bar.presetButton().getButtonText() == "Studio Live Room");

    // The menu: the nine factory presets, the current one ticked.
    fixture.bar().showPresetMenu();
    juce::PopupMenu::MenuItemIterator items (fixture.shownMenu, false);
    auto factoryItems = 0;
    while (items.next())
        if (items.getItem().itemID >= PresetBar::factoryItemBase && items.getItem().itemID < PresetBar::userItemBase)
        {
            ++factoryItems;
            CHECK (items.getItem().isTicked == (items.getItem().text == "Studio Live Room"));
        }
    CHECK (factoryItems == 9);

    auto settings = fixture.processor.spaceSettings();
    settings.quality = SimulationQuality::high;
    fixture.processor.setSpaceSettingsNow (settings);

    fixture.chooseFromMenu ("Stone Church");
    const auto& preset = factoryPreset ("Stone Church");
    CHECK (fixture.processor.presetName() == "Stone Church");
    CHECK (sameScene (fixture.processor.spaceSettings().scene, preset.scene));
    CHECK (fixture.processor.spaceSettings().quality == SimulationQuality::high);
    CHECK (bar.presetButton().getButtonText() == "Stone Church");
    // The space panel shows the preset's room at once.
    CHECK (std::abs (fixture.slider ("room_depth").getValue() - preset.scene.room.dimensions().depthM) < 1e-9);
    CHECK (std::abs (fixture.slider ("ir_length").getValue() - preset.irLengthSeconds) < 1e-9);
    CHECK (fixture.view->header().qualityBox().getSelectedId() == 3);
}

TEST_CASE ("The arrow buttons step through the factory presets, then the user's, round and round", "[plugin][editor][preset]")
{
    PresetFixture fixture;
    auto& bar = fixture.bar();
    REQUIRE (fixture.processor.presets().save (presetOf (fixture.processor.spaceSettings(), "Zed")).isEmpty());

    bar.nextButton().triggerClick();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
    CHECK (fixture.processor.presetName() == "Classroom");
    for (auto step = 0; step < 6; ++step)
        bar.step (+1);
    CHECK (fixture.processor.presetName() == "Zed");
    bar.step (+1);
    CHECK (fixture.processor.presetName() == "Vocal Booth");
    bar.step (-1);
    CHECK (fixture.processor.presetName() == "Zed");
    bar.previousButton().triggerClick();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
    CHECK (fixture.processor.presetName() == "Gymnasium");
}

TEST_CASE ("The preset's button shows the modified mark while the space differs from the preset", "[plugin][editor][preset]")
{
    PresetFixture fixture;
    auto& bar = fixture.bar();
    fixture.chooseFromMenu ("Classroom");
    const auto widthM = fixture.processor.spaceSettings().scene.room.dimensions().widthM;
    CHECK (bar.presetButton().getButtonText() == "Classroom");

    fixture.editWidth (widthM + 1.0);
    fixture.view->refresh();
    CHECK (bar.presetButton().getButtonText() == utf8 ("Classroom（変更あり）"));
    CHECK (bar.presetButton().markArea().getWidth() > 0);

    fixture.editWidth (widthM);
    fixture.view->refresh();
    CHECK (bar.presetButton().getButtonText() == "Classroom");

    // The quality is not part of a preset.
    fixture.view->header().qualityBox().setSelectedId (1, juce::sendNotificationSync);
    fixture.view->refresh();
    CHECK (bar.presetButton().getButtonText() == "Classroom");
}

TEST_CASE ("The save button saves a user preset, asks before overwriting, and refuses an empty name", "[plugin][editor][preset]")
{
    PresetFixture fixture;
    auto& bar = fixture.bar();
    auto& manager = fixture.processor.presets();
    fixture.editWidth (8.5);
    REQUIRE (fixture.processor.isPresetModified());

    SECTION ("A new name")
    {
        fixture.nameAnswer = utf8 ("私の部屋");
        bar.saveButton().triggerClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
        // A factory preset's name is not offered.
        CHECK (fixture.suggestedName.isEmpty());
        CHECK (fixture.questions.isEmpty());
        CHECK (manager.userPresetExists (utf8 ("私の部屋")));
        CHECK (fixture.processor.presetName() == utf8 ("私の部屋"));
        CHECK_FALSE (fixture.processor.isPresetModified());
        const auto saved = PresetManager::read (manager.fileFor (utf8 ("私の部屋")));
        REQUIRE (saved.preset.has_value());
        CHECK (sameScene (saved.preset->scene, fixture.processor.spaceSettings().scene));
        // In the menu's user section.
        CHECK (fixture.itemWithText (utf8 ("私の部屋")).value_or (0) >= PresetBar::userItemBase);

        // Saving again offers the name and asks before overwriting.
        fixture.editWidth (9.5);
        fixture.confirmAnswer = false;
        bar.save();
        CHECK (fixture.suggestedName == utf8 ("私の部屋"));
        REQUIRE (fixture.questions.size() == 1);
        CHECK (fixture.questions[0].contains (utf8 ("上書き")));
        auto kept = PresetManager::read (manager.fileFor (utf8 ("私の部屋")));
        REQUIRE (kept.preset.has_value());
        CHECK (sameBits (kept.preset->scene.room.dimensions().widthM, 8.5));
        CHECK (fixture.processor.isPresetModified());

        fixture.confirmAnswer = true;
        bar.save();
        kept = PresetManager::read (manager.fileFor (utf8 ("私の部屋")));
        REQUIRE (kept.preset.has_value());
        CHECK (sameBits (kept.preset->scene.room.dimensions().widthM, 9.5));
        CHECK_FALSE (fixture.processor.isPresetModified());
        CHECK (fixture.errors.isEmpty());
    }
    SECTION ("Cancelled, or an empty name: nothing is saved")
    {
        fixture.nameAnswer = std::nullopt;
        bar.save();
        fixture.nameAnswer = "   ";
        bar.save();
        CHECK (fixture.errors.size() == 1);
        CHECK (manager.userPresets().empty());
        CHECK_FALSE (manager.userDirectory().exists());
        CHECK (fixture.processor.presetName() == "Studio Live Room");
        CHECK (fixture.processor.isPresetModified());
    }
}

// JUCE's own name dialog, in a window: the keys typed after 保存 go into the
// name field, without a click on it first, and Return saves. The keys are
// handed to the dialog's window as the X server's key events are (to the
// component with the keyboard focus). Without DISPLAY the test is skipped,
// unless SPATIAL_REQUIRE_DISPLAY=1 (CI).
TEST_CASE ("The save dialog takes the typed name at once, and Return saves it", "[plugin][editor][preset][gui]")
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

    TemporaryFolder temporary;
    SpatialReverbProcessor processor;
    processor.presets().setUserDirectory (temporary.folder.getChildFile ("presets"));
    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditorAndMakeActive());
    REQUIRE (editor != nullptr);
    auto* view = dynamic_cast<SpatialReverbEditor*> (editor.get());
    REQUIRE (view != nullptr);
    editor->addToDesktop (juce::ComponentPeer::windowHasTitleBar);
    editor->setVisible (true);
    // Destroyed in reverse order: the dialogs are closed before the editor goes.
    const EditorDeletedAtEnd deleteEditor { processor, editor };
    const DialogsClosedAtEnd closeDialogs;

    view->header().presets().save();
    auto* dialog = dynamic_cast<juce::AlertWindow*> (juce::Component::getCurrentlyModalComponent());
    REQUIRE (dialog != nullptr);
    auto* field = dialog->getTextEditor ("name");
    REQUIRE (field != nullptr);
    CHECK (field->isEmpty());

    // The X server focuses the window; then the field has the focus.
    CHECK (runMessageLoopUntil ([field] { return field->hasKeyboardFocus (false); }, test::generousLimit));

    auto* peer = dialog->getPeer();
    REQUIRE (peer != nullptr);
    for (const auto character : utf8 ("My hall"))
        peer->handleKeyPress (juce::KeyPress (static_cast<int> (character), {}, character));
    CHECK (field->getText() == "My hall");

    peer->handleKeyPress (juce::KeyPress (juce::KeyPress::returnKey));
    CHECK (runMessageLoopUntil ([&processor] { return processor.presetName() == "My hall"; }, test::generousLimit));
    CHECK (processor.presets().userPresetExists ("My hall"));
    CHECK_FALSE (processor.isPresetModified());
}

TEST_CASE ("The load button copies a preset file into the user presets and loads it; a broken file changes nothing", "[plugin][editor][preset]")
{
    PresetFixture fixture;
    auto& bar = fixture.bar();
    auto& manager = fixture.processor.presets();
    const auto file = fixture.temporary.folder.getChildFile ("shared").getChildFile ("Friend's hall.json");
    REQUIRE (file.getParentDirectory().createDirectory().wasOk());

    SECTION ("A preset file")
    {
        auto preset = factoryPreset ("Chamber Hall");
        preset.name = "Friend's hall";
        preset.irLengthSeconds = 2.5;
        REQUIRE (PresetManager::exportTo (file, preset).isEmpty());
        fixture.fileAnswer = file;
        bar.importButton().triggerClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
        CHECK (fixture.errors.isEmpty());
        CHECK (manager.userPresetExists ("Friend's hall"));
        CHECK (fixture.processor.presetName() == "Friend's hall");
        CHECK (sameBits (fixture.processor.spaceSettings().irLengthSeconds, 2.5));
        CHECK (std::abs (fixture.slider ("ir_length").getValue() - 2.5) < 1e-9);

        // The same name again: asked first; declined, nothing changes.
        preset.irLengthSeconds = 3.5;
        REQUIRE (PresetManager::exportTo (file, preset).isEmpty());
        fixture.confirmAnswer = false;
        bar.import();
        CHECK (fixture.questions.size() == 1);
        CHECK (sameBits (fixture.processor.spaceSettings().irLengthSeconds, 2.5));
        fixture.confirmAnswer = true;
        bar.import();
        CHECK (sameBits (fixture.processor.spaceSettings().irLengthSeconds, 3.5));
        const auto stored = PresetManager::read (manager.fileFor ("Friend's hall"));
        REQUIRE (stored.preset.has_value());
        CHECK (sameBits (stored.preset->irLengthSeconds, 3.5));
    }
    SECTION ("A broken file, or another kind of JSON")
    {
        const auto before = fixture.processor.spaceSettings();
        for (const auto* text : { "{ \"format\": \"spatial-reverb-space-preset\", ", "{\"format\": \"something-else\", \"version\": 1}" })
        {
            REQUIRE (file.replaceWithText (text));
            fixture.fileAnswer = file;
            bar.import();
        }
        REQUIRE (fixture.errors.size() == 2);
        CHECK (fixture.errors[0].contains ("JSON"));
        CHECK (fixture.errors[1].contains (utf8 ("空間プリセットではありません")));
        CHECK (samePresetContents (fixture.processor.spaceSettings(), before));
        CHECK (fixture.processor.presetName() == "Studio Live Room");
        CHECK_FALSE (manager.userDirectory().exists());
    }
}

TEST_CASE ("The menu exports the space named after the file, and deletes a user preset after asking", "[plugin][editor][preset]")
{
    PresetFixture fixture;
    auto& manager = fixture.processor.presets();
    fixture.editWidth (6.25);

    REQUIRE (fixture.temporary.folder.createDirectory().wasOk());
    const auto file = fixture.temporary.folder.getChildFile ("My export.json");
    fixture.fileAnswer = file;
    fixture.chooseFromMenu (utf8 ("いまの空間をファイルに書き出す…"));
    CHECK (fixture.suggestedName == "Studio Live Room");
    const auto exported = PresetManager::read (file);
    REQUIRE (exported.preset.has_value());
    CHECK (exported.preset->name == "My export");
    CHECK (sameScene (exported.preset->scene, fixture.processor.spaceSettings().scene));

    // Without user presets the delete menu is disabled.
    fixture.bar().showPresetMenu();
    juce::PopupMenu::MenuItemIterator items (fixture.shownMenu, false);
    while (items.next())
        if (items.getItem().subMenu != nullptr)
            CHECK_FALSE (items.getItem().isEnabled);

    REQUIRE (manager.save (presetOf (fixture.processor.spaceSettings(), "Old room")).isEmpty());
    REQUIRE (manager.save (presetOf (fixture.processor.spaceSettings(), "Other room")).isEmpty());
    const auto deleteItem = [&] {
        fixture.bar().showPresetMenu();
        juce::PopupMenu::MenuItemIterator all (fixture.shownMenu, true);
        while (all.next())
            if (all.getItem().text == "Old room" && all.getItem().itemID >= PresetBar::deleteItemBase)
                return all.getItem().itemID;
        return 0;
    }();
    REQUIRE (deleteItem != 0);
    fixture.confirmAnswer = false;
    fixture.menuAnswer = deleteItem;
    fixture.bar().showPresetMenu();
    CHECK (manager.userPresetExists ("Old room"));
    fixture.confirmAnswer = true;
    fixture.bar().showPresetMenu();
    CHECK_FALSE (manager.userPresetExists ("Old room"));
    CHECK (manager.userPresetExists ("Other room"));
    CHECK (fixture.questions.size() == 2);
}

TEST_CASE ("Deleting a user preset deletes the file it was listed from, whatever that file is named", "[plugin][editor][preset]")
{
    // A preset put in the folder by hand: "Bar" in moved.json, and another
    // preset "Baz" in Bar.json (the file a preset named "Bar" would be saved
    // in).
    PresetFixture fixture;
    auto& manager = fixture.processor.presets();
    const auto settings = fixture.processor.spaceSettings();
    REQUIRE (manager.save (presetOf (settings, "Baz")).isEmpty());
    REQUIRE (manager.fileFor ("Baz").moveFileTo (manager.fileFor ("Bar")));
    const auto moved = manager.userDirectory().getChildFile ("moved.json");
    REQUIRE (PresetManager::exportTo (moved, presetOf (settings, "Bar")).isEmpty());
    REQUIRE (manager.userPresets().size() == 2);

    fixture.confirmAnswer = true;
    fixture.bar().showPresetMenu();
    std::optional<int> deleteBar;
    juce::PopupMenu::MenuItemIterator all (fixture.shownMenu, true);
    while (all.next())
        if (all.getItem().text == "Bar" && all.getItem().itemID >= PresetBar::deleteItemBase)
            deleteBar = all.getItem().itemID;
    REQUIRE (deleteBar.has_value());
    fixture.menuAnswer = *deleteBar;
    fixture.bar().showPresetMenu();
    CHECK (fixture.errors.isEmpty());
    CHECK_FALSE (moved.exists());
    const auto left = manager.userPresets();
    REQUIRE (left.size() == 1);
    CHECK (left.front().preset.name == "Baz");

    // Importing a preset whose file name is taken by another name asks with
    // that other name.
    REQUIRE (fixture.temporary.folder.getChildFile ("in").createDirectory().wasOk());
    const auto incoming = fixture.temporary.folder.getChildFile ("in").getChildFile ("bar.json");
    REQUIRE (PresetManager::exportTo (incoming, presetOf (settings, "Bar")).isEmpty());
    fixture.fileAnswer = incoming;
    fixture.confirmAnswer = false;
    fixture.bar().import();
    REQUIRE (fixture.questions.size() == 2);
    CHECK (fixture.questions[1].contains (utf8 ("「Baz」を")));
    CHECK (manager.userPresets().front().preset.name == "Baz");
}

// Presets of the same name: a user preset named like a factory preset, and
// two user files holding presets of the same name. The menu ticks the one
// loaded only, ◀ ▶ go on from it, and 保存 offers a user preset's name only.
TEST_CASE ("Presets of the same name are told apart by their kind and file, in the menu, by the arrow buttons and by the save button", "[plugin][editor][preset]")
{
    PresetFixture fixture;
    auto& bar = fixture.bar();
    auto& processor = fixture.processor;
    auto& manager = processor.presets();
    const auto ticked = [&fixture] {
        fixture.bar().showPresetMenu();
        std::vector<int> ids;
        juce::PopupMenu::MenuItemIterator items (fixture.shownMenu, false);
        while (items.next())
            if (items.getItem().isTicked)
                ids.push_back (items.getItem().itemID);
        return ids;
    };

    SECTION ("A user preset with a factory preset's name")
    {
        auto mine = factoryPreset ("Vocal Booth");
        mine.irLengthSeconds = 1.5;
        REQUIRE (manager.save (mine).isEmpty());
        const auto factoryIrSeconds = factoryPreset ("Vocal Booth").irLengthSeconds;

        // The menu's first "Vocal Booth" is the factory preset.
        fixture.chooseFromMenu ("Vocal Booth");
        CHECK (processor.presetFileName().isEmpty());
        CHECK (sameBits (processor.spaceSettings().irLengthSeconds, factoryIrSeconds));
        CHECK (ticked() == std::vector<int> { PresetBar::factoryItemBase });
        fixture.nameAnswer = std::nullopt;
        bar.save();
        CHECK (fixture.suggestedName.isEmpty());

        // ◀ from the first factory preset: round to the last, the user's.
        bar.step (-1);
        CHECK (processor.presetName() == "Vocal Booth");
        CHECK (processor.presetFileName() == "Vocal Booth.json");
        CHECK (sameBits (processor.spaceSettings().irLengthSeconds, 1.5));
        CHECK (ticked() == std::vector<int> { PresetBar::userItemBase + 9 });
        bar.save();
        CHECK (fixture.suggestedName == "Vocal Booth");

        // ▶ from the user's: round to the factory one, then on.
        bar.step (+1);
        CHECK (processor.presetFileName().isEmpty());
        CHECK (sameBits (processor.spaceSettings().irLengthSeconds, factoryIrSeconds));
        bar.step (+1);
        CHECK (processor.presetName() == "Living Room");
        bar.step (-1);
        bar.step (-1);
        CHECK (processor.presetFileName() == "Vocal Booth.json");
        bar.step (-1);
        CHECK (processor.presetName() == "Gymnasium");
    }
    SECTION ("Two user files with presets of the same name")
    {
        const auto settings = processor.spaceSettings();
        REQUIRE (manager.userDirectory().createDirectory().wasOk());
        REQUIRE (PresetManager::exportTo (manager.userDirectory().getChildFile ("one.json"), presetOf (settings, "Twin")).isEmpty());
        REQUIRE (PresetManager::exportTo (manager.userDirectory().getChildFile ("two.json"), presetOf (settings, "Twin")).isEmpty());

        fixture.chooseFromMenu ("Gymnasium");
        bar.step (+1);
        const auto first = processor.presetFileName();
        CHECK (processor.presetName() == "Twin");
        CHECK ((first == "one.json" || first == "two.json"));
        CHECK (ticked().size() == 1);
        bar.step (+1);
        CHECK (processor.presetName() == "Twin");
        CHECK (processor.presetFileName() != first);
        CHECK (processor.presetFileName().isNotEmpty());
        CHECK (ticked().size() == 1);
        bar.step (+1);
        CHECK (processor.presetName() == "Vocal Booth");
        CHECK (processor.presetFileName().isEmpty());
    }
}

// Export: the file dialog asks before replacing the file as chosen; a name
// without ".json" gets it added (whole), and that other file is not replaced
// without asking.
TEST_CASE ("The export adds .json to the chosen name, and asks before replacing that other file", "[plugin][editor][preset]")
{
    PresetFixture fixture;
    const auto folder = fixture.temporary.folder.getChildFile ("out");
    REQUIRE (folder.createDirectory().wasOk());
    const auto room = folder.getChildFile ("room.json");
    REQUIRE (room.replaceWithText ("not a preset of mine"));
    const auto exportAs = [&fixture] (const juce::File& chosen) {
        fixture.fileAnswer = chosen;
        fixture.chooseFromMenu (utf8 ("いまの空間をファイルに書き出す…"));
    };

    // "room" is written as room.json, which exists: asked first; declined,
    // nothing is written.
    fixture.confirmAnswer = false;
    exportAs (folder.getChildFile ("room"));
    REQUIRE (fixture.questions.size() == 1);
    CHECK (fixture.questions[0].contains ("room.json"));
    CHECK (room.loadFileAsString() == "not a preset of mine");
    CHECK_FALSE (folder.getChildFile ("room").exists());

    // Accepted: replaced, the preset named after the file.
    fixture.confirmAnswer = true;
    exportAs (folder.getChildFile ("room"));
    CHECK (fixture.questions.size() == 2);
    const auto replaced = PresetManager::read (room);
    REQUIRE (replaced.preset.has_value());
    CHECK (replaced.preset->name == "room");

    // A name with a dot keeps all of it; a new file is not asked about.
    exportAs (folder.getChildFile ("St. Mary"));
    const auto mary = PresetManager::read (folder.getChildFile ("St. Mary.json"));
    REQUIRE (mary.preset.has_value());
    CHECK (mary.preset->name == "St. Mary");
    // The file as chosen, with ".json": the dialog asked already.
    exportAs (room);
    CHECK (fixture.questions.size() == 2);
    CHECK (fixture.errors.isEmpty());
    CHECK (folder.findChildFiles (juce::File::findFiles, false).size() == 2);
}

TEST_CASE ("The room view's view, layers and camera are kept in the state and shown again", "[plugin][editor][state]")
{
    PresetFixture fixture;
    auto& room = fixture.view->room();
    room.setView (RoomView::side);
    room.setLayerVisible (RoomViewport::Layer::early, false);
    room.setLayerVisible (RoomViewport::Layer::rays, true);
    room.setView (RoomView::perspective);
    room.setCamera ({ 12.5, 33.25, 1.6 });
    const auto shown = room.state();
    CHECK (sameRoomView (fixture.processor.roomViewState(), shown));

    SECTION ("A new editor shows it")
    {
        fixture.processor.editorBeingDeleted (fixture.editor.get());
        fixture.editor.reset (fixture.processor.createEditorAndMakeActive());
        fixture.view = dynamic_cast<SpatialReverbEditor*> (fixture.editor.get());
        REQUIRE (fixture.view != nullptr);
        CHECK (sameRoomView (fixture.view->room().state(), shown));
        CHECK (fixture.view->room().viewButton (RoomView::perspective).getToggleState());
        CHECK (fixture.view->room().layerButton (RoomViewport::Layer::rays).getToggleState());
    }
    SECTION ("Another instance restores it from the state, with the space, while its editor is open")
    {
        fixture.editWidth (8.0);
        juce::MemoryBlock state;
        fixture.processor.getStateInformation (state);

        PresetFixture other;
        other.processor.setStateInformation (state.getData(), static_cast<int> (state.getSize()));
        other.view->refresh();
        CHECK (sameRoomView (other.view->room().state(), shown));
        CHECK (std::abs (other.slider ("room_width").getValue() - 8.0) < 1e-9);
        CHECK (other.bar().presetButton().getButtonText() == utf8 ("Studio Live Room（変更あり）"));
    }
}
