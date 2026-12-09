#include "PresetBar.h"

#include "EditorTheme.h"
#include "PluginProcessor.h"
#include "PresetManager.h"

#include <algorithm>
#include <cmath>

namespace spatial::plugin
{

namespace
{
// The result codes of the dialogs.
constexpr int cancelResult = 0;
constexpr int acceptResult = 1;

// JUCE's dialogs, inside the editor (messageBoxFrom).
PresetBar::Dialogs juceDialogs (juce::Component& owner)
{
    PresetBar::Dialogs dialogs;
    juce::Component::SafePointer<juce::Component> safeOwner (&owner);

    dialogs.askName = [safeOwner] (const juce::String& suggested, std::function<void (std::optional<juce::String>)> onAnswer) {
        auto window = std::make_unique<juce::AlertWindow> (ui ("プリセットを保存"),
                                                           ui ("ユーザーのプリセットとして保存します。名前を入れてください"),
                                                           juce::MessageBoxIconType::NoIcon, safeOwner.getComponent());
        window->addTextEditor ("name", suggested, ui ("名前"));
        if (auto* editor = window->getTextEditor ("name"))
        {
            editor->setInputRestrictions (PresetManager::maxFileNameLength);
            // The name field gets the keyboard focus whenever the window
            // does, so the name can be typed at once. JUCE gives the buttons
            // the focus order 1; the field gets the same order, and is above
            // them, so it comes first (also when the window manager focuses
            // the window later).
            editor->setExplicitFocusOrder (1);
        }
        window->addButton (ui ("保存"), acceptResult, juce::KeyPress (juce::KeyPress::returnKey));
        window->addButton (ui ("キャンセル"), cancelResult, juce::KeyPress (juce::KeyPress::escapeKey));
        // Inside the editor, centred in it, as messageBoxFrom puts JUCE's
        // message boxes.
        if (auto* parent = safeOwner != nullptr ? popupParentFor (*safeOwner) : nullptr)
        {
            parent->addAndMakeVisible (*window);
            window->setCentrePosition (parent->getLocalBounds().getCentre());
        }
        auto* shown = window.release();
        shown->enterModalState (true, juce::ModalCallbackFunction::create ([shown, answer = std::move (onAnswer)] (int result) {
                                    if (result == acceptResult)
                                        answer (shown->getTextEditorContents ("name"));
                                    else
                                        answer (std::nullopt);
                                }),
                                true);
    };
    dialogs.confirm = [safeOwner] (const juce::String& question, const juce::String& action, std::function<void (bool)> onAnswer) {
        juce::AlertWindow::showAsync (messageBoxFrom (juce::MessageBoxOptions()
                                                          .withIconType (juce::MessageBoxIconType::QuestionIcon)
                                                          .withTitle (ui ("プリセット"))
                                                          .withMessage (question)
                                                          .withButton (action, acceptResult)
                                                          .withButton (ui ("キャンセル"), cancelResult),
                                                      safeOwner.getComponent()),
                                      [answer = std::move (onAnswer)] (int result) { answer (result == acceptResult); });
    };
    dialogs.showError = [safeOwner] (const juce::String& message) {
        juce::AlertWindow::showAsync (messageBoxFrom (juce::MessageBoxOptions()
                                                          .withIconType (juce::MessageBoxIconType::WarningIcon)
                                                          .withTitle (ui ("プリセット"))
                                                          .withMessage (message)
                                                          .withButton ("OK", acceptResult),
                                                      safeOwner.getComponent()),
                                      // A callback, though it does nothing: without one, JUCE
                                      // shows the box in a modal loop where modal loops are
                                      // permitted (the tests' build), and the caller waits.
                                      [] (int) {});
    };
    return dialogs;
}

juce::File lastFolder()
{
    return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory);
}
} // namespace

// ---- PresetStepButton ----

PresetStepButton::PresetStepButton (const juce::String& name, bool pointsRight)
    : juce::Button (name),
      right (pointsRight)
{
    setComponentID (name);
}

void PresetStepButton::paintButton (juce::Graphics& g, bool highlighted, bool down)
{
    getLookAndFeel().drawButtonBackground (g, *this, findColour (juce::TextButton::buttonColourId), highlighted, down);
    const auto centre = getLocalBounds().toFloat().getCentre();
    constexpr auto half = 4.0f;
    juce::Path arrow;
    if (right)
        arrow.addTriangle (centre.x - half + 1.0f, centre.y - half, centre.x - half + 1.0f, centre.y + half, centre.x + half, centre.y);
    else
        arrow.addTriangle (centre.x + half - 1.0f, centre.y - half, centre.x + half - 1.0f, centre.y + half, centre.x - half, centre.y);
    g.setColour (isEnabled() ? theme::primaryText : theme::secondaryText);
    g.fillPath (arrow);
}

// ---- PresetSelectorButton ----

namespace
{
constexpr int selectorPadding = 8;
constexpr int menuArrowWidth = 12;
} // namespace

PresetSelectorButton::PresetSelectorButton() : juce::Button ("preset")
{
    setComponentID ("preset");
}

void PresetSelectorButton::setPreset (const juce::String& newName, bool newModified)
{
    if (newName == name && newModified == modified)
        return;
    name = newName;
    modified = newModified;
    setButtonText (PresetBar::displayName (name, modified));
    repaint();
}

juce::Font PresetSelectorButton::nameFont()
{
    return juce::Font (uiFont (theme::bodyFontHeight));
}

juce::Font PresetSelectorButton::markFont()
{
    return juce::Font (uiFont (theme::smallFontHeight));
}

juce::String PresetSelectorButton::markText()
{
    return ui ("（変更あり）");
}

juce::Rectangle<int> PresetSelectorButton::markArea() const
{
    if (! modified)
        return {};
    auto area = getLocalBounds().reduced (selectorPadding, 0).withTrimmedRight (menuArrowWidth);
    const auto width = juce::roundToInt (std::ceil (juce::GlyphArrangement::getStringWidth (markFont(), markText())));
    return area.removeFromRight (juce::jmin (width, area.getWidth()));
}

juce::Rectangle<int> PresetSelectorButton::nameArea() const
{
    auto area = getLocalBounds().reduced (selectorPadding, 0).withTrimmedRight (menuArrowWidth);
    if (modified)
        area = area.withTrimmedRight (markArea().getWidth() + 2);
    return area;
}

void PresetSelectorButton::paintButton (juce::Graphics& g, bool highlighted, bool down)
{
    getLookAndFeel().drawButtonBackground (g, *this, findColour (juce::TextButton::buttonColourId), highlighted, down);

    g.setColour (name.isNotEmpty() ? theme::primaryText : theme::secondaryText);
    g.setFont (nameFont());
    g.drawText (name.isNotEmpty() ? name : ui ("（プリセットなし）"), nameArea(), juce::Justification::centredLeft, true);
    if (modified)
    {
        g.setColour (theme::accent);
        g.setFont (markFont());
        g.drawText (markText(), markArea(), juce::Justification::centredLeft, false);
    }

    // ▾: the button opens a menu.
    const auto arrow = getLocalBounds().reduced (selectorPadding - 2, 0).removeFromRight (menuArrowWidth).toFloat();
    const auto centre = arrow.getCentre();
    juce::Path triangle;
    triangle.addTriangle (centre.x - 4.0f, centre.y - 2.0f, centre.x + 4.0f, centre.y - 2.0f, centre.x, centre.y + 3.0f);
    g.setColour (theme::secondaryText);
    g.fillPath (triangle);
}

// ---- PresetBar ----

PresetBar::PresetBar (SpatialReverbProcessor& processorIn)
    : processor (processorIn)
{
    dialogs = juceDialogs (*this);
    dialogs.chooseImportFile = [this] (std::function<void (std::optional<juce::File>)> onAnswer) {
        chooser = std::make_unique<juce::FileChooser> (ui ("プリセットを読み込む"), lastFolder(), "*.json");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [answer = std::move (onAnswer)] (const juce::FileChooser& finished) {
                                  const auto file = finished.getResult();
                                  answer (file == juce::File() ? std::nullopt : std::optional<juce::File> (file));
                              });
    };
    dialogs.chooseExportFile = [this] (const juce::String& suggestedName, std::function<void (std::optional<juce::File>)> onAnswer) {
        const PresetManager folder (lastFolder());
        chooser = std::make_unique<juce::FileChooser> (ui ("プリセットを書き出す"), folder.fileFor (suggestedName), "*.json");
        chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                                  | juce::FileBrowserComponent::warnAboutOverwriting,
                              [answer = std::move (onAnswer)] (const juce::FileChooser& finished) {
                                  const auto file = finished.getResult();
                                  answer (file == juce::File() ? std::nullopt : std::optional<juce::File> (file));
                              });
    };
    dialogs.showMenu = [this] (juce::PopupMenu menu, std::function<void (int)> answer) {
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&selector), std::move (answer));
    };

    selector.setTooltip (ui ("空間プリセット。部屋の大きさ、6 面の材質、音源と聴取者の位置、聴取者の向き、気温と湿度、IR の長さを切り替えます。"
                             "品質、再生の方式、詳細設定は変わりません。メニューから書き出しと削除もできます"));
    selector.onClick = [this] { showPresetMenu(); };
    addAndMakeVisible (selector);

    previous.setTooltip (ui ("前のプリセット"));
    next.setTooltip (ui ("次のプリセット"));
    previous.onClick = [this] { step (-1); };
    next.onClick = [this] { step (+1); };
    previous.setConnectedEdges (juce::Button::ConnectedOnRight);
    next.setConnectedEdges (juce::Button::ConnectedOnLeft);
    addAndMakeVisible (previous);
    addAndMakeVisible (next);

    saving.setButtonText (ui ("保存"));
    saving.setComponentID ("preset_save");
    saving.setTooltip (ui ("いまの空間をユーザーのプリセットとして保存します"));
    saving.onClick = [this] { save(); };
    importing.setButtonText (ui ("読込"));
    importing.setComponentID ("preset_import");
    importing.setTooltip (ui ("プリセットのファイル（.json）をユーザーのプリセットに取り込み、読み込みます"));
    importing.onClick = [this] { import(); };
    addAndMakeVisible (saving);
    addAndMakeVisible (importing);

    update();
}

PresetBar::~PresetBar() = default;

juce::String PresetBar::displayName (const juce::String& name, bool modified)
{
    const auto shown = name.isNotEmpty() ? name : ui ("（プリセットなし）");
    return modified ? shown + PresetSelectorButton::markText() : shown;
}

void PresetBar::update()
{
    selector.setPreset (processor.presetName(), processor.isPresetModified());
}

void PresetBar::resized()
{
    auto area = getLocalBounds();
    importing.setBounds (area.removeFromRight (actionWidth));
    area.removeFromRight (2);
    saving.setBounds (area.removeFromRight (actionWidth));
    area.removeFromRight (6);
    next.setBounds (area.removeFromRight (stepWidth));
    previous.setBounds (area.removeFromRight (stepWidth));
    area.removeFromRight (2);
    selector.setBounds (area);
}

std::vector<PresetBar::Entry> PresetBar::entries() const
{
    std::vector<Entry> result;
    for (const auto& preset : PresetManager::factoryPresets())
        result.push_back ({ preset, false, {} });
    for (auto& user : processor.presets().userPresets())
        result.push_back ({ std::move (user.preset), true, user.file });
    return result;
}

bool PresetBar::isCurrent (const Entry& entry) const
{
    if (entry.preset.name != processor.presetName())
        return false;
    return entry.user ? entry.file.getFileName() == processor.presetFileName() : processor.presetFileName().isEmpty();
}

void PresetBar::showPresetMenu()
{
    auto listed = entries();
    juce::PopupMenu menu;
    menu.addSectionHeader (ui ("出荷時のプリセット"));
    juce::PopupMenu removeMenu;
    auto userCount = 0;
    for (std::size_t index = 0; index < listed.size(); ++index)
    {
        const auto& entry = listed[index];
        if (entry.user && userCount == 0)
            menu.addSectionHeader (ui ("ユーザーのプリセット"));
        const auto base = entry.user ? userItemBase : factoryItemBase;
        const auto itemId = base + static_cast<int> (index);
        menu.addItem (itemId, entry.preset.name, true, isCurrent (entry));
        if (entry.user)
        {
            removeMenu.addItem (deleteItemBase + static_cast<int> (index), entry.preset.name);
            ++userCount;
        }
    }
    if (userCount == 0)
    {
        menu.addSectionHeader (ui ("ユーザーのプリセット"));
        menu.addItem (ui ("（まだありません。「保存」で作れます）"), false, false, nullptr);
    }
    menu.addSeparator();
    menu.addItem (exportItemId, ui ("いまの空間をファイルに書き出す…"));
    menu.addSubMenu (ui ("ユーザーのプリセットを削除"), removeMenu, userCount > 0);

    juce::Component::SafePointer<PresetBar> safeThis (this);
    dialogs.showMenu (std::move (menu), [safeThis, shown = std::move (listed)] (int itemId) {
        if (safeThis != nullptr)
            safeThis->chooseMenuItem (itemId, shown);
    });
}

void PresetBar::chooseMenuItem (int itemId, const std::vector<Entry>& shown)
{
    if (itemId == exportItemId)
    {
        exportCurrent();
        return;
    }
    const auto indexOf = [&shown] (int id, int base) -> std::optional<std::size_t> {
        if (id < base || id >= base + static_cast<int> (shown.size()))
            return std::nullopt;
        return static_cast<std::size_t> (id - base);
    };
    if (const auto index = indexOf (itemId, deleteItemBase))
    {
        remove (shown[*index]);
        return;
    }
    if (const auto index = itemId >= userItemBase ? indexOf (itemId, userItemBase) : indexOf (itemId, factoryItemBase))
        load (shown[*index]);
}

void PresetBar::step (int direction)
{
    const auto all = entries();
    if (all.empty())
        return;
    const auto count = static_cast<int> (all.size());
    const auto current = std::find_if (all.begin(), all.end(), [this] (const Entry& entry) { return isCurrent (entry); });
    int index = 0;
    if (current == all.end())
        index = direction > 0 ? 0 : count - 1;
    else
        index = ((static_cast<int> (current - all.begin()) + direction) % count + count) % count;
    load (all[static_cast<std::size_t> (index)]);
}

void PresetBar::load (const Entry& entry)
{
    load (entry.preset, entry.user ? entry.file.getFileName() : juce::String());
}

void PresetBar::load (const SpacePreset& preset, const juce::String& userFileName)
{
    processor.loadPreset (preset, userFileName);
    update();
    if (onPresetLoaded)
        onPresetLoaded();
}

void PresetBar::save()
{
    // A user preset's name is offered again (to update it); a factory
    // preset's is not (it cannot be overwritten), even when a user preset has
    // the same name.
    const auto isUser = processor.presetFileName().isNotEmpty();
    juce::Component::SafePointer<PresetBar> safeThis (this);
    dialogs.askName (isUser ? processor.presetName() : juce::String(), [safeThis] (std::optional<juce::String> name) {
        if (safeThis == nullptr || ! name)
            return;
        const auto trimmed = name->trim();
        if (trimmed.isEmpty())
        {
            safeThis->showError (ui ("名前がないので保存しませんでした"));
            return;
        }
        auto& manager = safeThis->processor.presets();
        if (! manager.userPresetExists (trimmed))
        {
            safeThis->saveAs (trimmed);
            return;
        }
        // The file of that name holds a preset (perhaps of another name
        // with the same file name).
        const auto existing = PresetManager::read (manager.fileFor (trimmed));
        const auto existingName = existing.preset ? existing.preset->name : trimmed;
        safeThis->dialogs.confirm (ui ("ユーザーのプリセット「") + existingName + ui ("」を上書きしますか？"), ui ("上書き"),
                                   [safeThis, trimmed] (bool overwrite) {
                                       if (safeThis != nullptr && overwrite)
                                           safeThis->saveAs (trimmed);
                                   });
    });
}

void PresetBar::saveAs (const juce::String& name)
{
    const auto preset = presetOf (processor.spaceSettings(), name);
    auto& manager = processor.presets();
    if (const auto error = manager.save (preset); error.isNotEmpty())
    {
        showError (error);
        return;
    }
    processor.presetSaved (name, manager.fileFor (name).getFileName());
    update();
}

void PresetBar::import()
{
    juce::Component::SafePointer<PresetBar> safeThis (this);
    dialogs.chooseImportFile ([safeThis] (std::optional<juce::File> file) {
        if (safeThis == nullptr || ! file)
            return;
        auto read = PresetManager::read (*file);
        if (! read.preset)
        {
            // Nothing changes.
            safeThis->showError (ui ("読み込めませんでした（") + file->getFileName() + ui ("）: ") + read.error);
            return;
        }
        const auto preset = std::move (*read.preset);
        const auto copyAndLoad = [safeThis, preset] {
            if (safeThis == nullptr)
                return;
            auto& presets = safeThis->processor.presets();
            if (const auto error = presets.save (preset); error.isNotEmpty())
            {
                safeThis->showError (error);
                return;
            }
            safeThis->load (preset, presets.fileFor (preset.name).getFileName());
        };
        auto& manager = safeThis->processor.presets();
        if (! manager.userPresetExists (preset.name))
        {
            copyAndLoad();
            return;
        }
        // The preset whose file it would replace (another name, when both
        // names make the same file name).
        const auto existing = PresetManager::read (manager.fileFor (preset.name));
        const auto existingName = existing.preset ? existing.preset->name : preset.name;
        safeThis->dialogs.confirm (ui ("ユーザーのプリセット「") + existingName + ui ("」を、読み込むファイルのプリセット「") + preset.name + ui ("」で上書きしますか？"),
                                   ui ("上書きして読込"), [copyAndLoad] (bool overwrite) {
                                       if (overwrite)
                                           copyAndLoad();
                                   });
    });
}

void PresetBar::exportCurrent()
{
    const auto current = processor.presetName();
    juce::Component::SafePointer<PresetBar> safeThis (this);
    dialogs.chooseExportFile (current.isNotEmpty() ? current : juce::String ("Spatial Reverb"), [safeThis] (std::optional<juce::File> chosen) {
        if (safeThis == nullptr || ! chosen)
            return;
        // A preset file ends in ".json": added to a name without it (whole,
        // so that "St. Mary" stays "St. Mary.json"). The dialog asked about
        // the file as chosen; the file with ".json" added is another one,
        // and is not replaced without asking.
        const auto file = chosen->hasFileExtension ("json") ? *chosen : chosen->getSiblingFile (chosen->getFileName() + ".json");
        if (file == *chosen || ! file.exists())
        {
            safeThis->exportTo (file);
            return;
        }
        safeThis->dialogs.confirm (ui ("「") + file.getFileName() + ui ("」はすでにあります。上書きしますか？"), ui ("上書き"),
                                   [safeThis, file] (bool overwrite) {
                                       if (safeThis != nullptr && overwrite)
                                           safeThis->exportTo (file);
                                   });
    });
}

void PresetBar::exportTo (const juce::File& file)
{
    // The preset is named after its file.
    const auto preset = presetOf (processor.spaceSettings(), file.getFileNameWithoutExtension());
    if (const auto error = PresetManager::exportTo (file, preset); error.isNotEmpty())
        showError (error);
}

void PresetBar::remove (const Entry& entry)
{
    // The file that was listed (a file put in the folder by hand may be named
    // otherwise than its preset).
    juce::Component::SafePointer<PresetBar> safeThis (this);
    dialogs.confirm (ui ("ユーザーのプリセット「") + entry.preset.name + ui ("」を削除しますか？（いまの空間は変わりません）"), ui ("削除"),
                     [safeThis, file = entry.file] (bool confirmed) {
                         if (safeThis == nullptr || ! confirmed)
                             return;
                         if (const auto error = safeThis->processor.presets().remove (file); error.isNotEmpty())
                             safeThis->showError (error);
                     });
}

void PresetBar::showError (const juce::String& message)
{
    if (dialogs.showError)
        dialogs.showError (message);
}

} // namespace spatial::plugin
