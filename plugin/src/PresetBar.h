#pragma once

// The presets in the header (docs/gui-design.md 2 and 11): the preset loaded
// last, with "（変更あり）" once the space differs from it; its menu (the
// factory presets, the user's presets, export and delete); ◀ ▶ to step
// through the presets; 保存 (save the space as a user preset) and 読込
// (import a preset file into the user's presets and load it).
//
// A preset replaces the room, the materials, the positions, the listener's
// orientation, the air and the IR length; the quality, the playback mode and
// the detail settings stay (development-plan.md 3.10).

#include "SpaceState.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace spatial::plugin
{

class SpatialReverbProcessor;

// ◀ or ▶ on the button's background, drawn as a triangle (no font has to
// hold the glyph).
class PresetStepButton final : public juce::Button
{
public:
    PresetStepButton (const juce::String& name, bool pointsRight);
    void paintButton (juce::Graphics& g, bool highlighted, bool down) override;

private:
    bool right;
};

// The preset's button: the name (shortened with "…" when it does not fit),
// then "（変更あり）" in the accent colour once the space was changed (always
// whole), and a small ▾ for the menu.
class PresetSelectorButton final : public juce::Button
{
public:
    PresetSelectorButton();
    void setPreset (const juce::String& name, bool modified);

    // Where the name and the mark are drawn (for the tests).
    [[nodiscard]] juce::Rectangle<int> nameArea() const;
    [[nodiscard]] juce::Rectangle<int> markArea() const;
    [[nodiscard]] static juce::Font nameFont();
    [[nodiscard]] static juce::Font markFont();
    [[nodiscard]] static juce::String markText();

    void paintButton (juce::Graphics& g, bool highlighted, bool down) override;

private:
    juce::String name;
    bool modified = false;
};

class PresetBar final : public juce::Component
{
public:
    explicit PresetBar (SpatialReverbProcessor& processor);
    ~PresetBar() override;

    // Called after a preset was loaded (the panels then show the space).
    std::function<void()> onPresetLoaded;

    // The dialogs. Each answers through its callback, at once or later.
    // They are JUCE's dialogs; tests replace them.
    struct Dialogs
    {
        // The name to save under, or nothing (cancelled).
        std::function<void (const juce::String& suggested, std::function<void (std::optional<juce::String>)>)> askName;
        // True: go ahead with `action`.
        std::function<void (const juce::String& question, const juce::String& action, std::function<void (bool)>)> confirm;
        std::function<void (const juce::String& message)> showError;
        std::function<void (std::function<void (std::optional<juce::File>)>)> chooseImportFile;
        // The file as chosen (the dialog asked before overwriting that file).
        // The export adds ".json" when it has no such extension, and asks
        // again when that other file exists.
        std::function<void (const juce::String& suggestedName, std::function<void (std::optional<juce::File>)>)> chooseExportFile;
        // Shows the menu under the preset's button; the answer is the chosen
        // item's id (0: none).
        std::function<void (juce::PopupMenu, std::function<void (int)>)> showMenu;
    };
    Dialogs dialogs;

    // Shows the preset's name and the modified mark again (the editor's
    // 30 Hz timer).
    void update();
    void resized() override;

    // What the buttons do.
    void showPresetMenu();
    // To the next (+1) or the previous (-1) preset: the factory presets,
    // then the user's, round and round.
    void step (int direction);
    void save();
    void import();

    [[nodiscard]] PresetSelectorButton& presetButton() noexcept { return selector; }
    [[nodiscard]] juce::Button& previousButton() noexcept { return previous; }
    [[nodiscard]] juce::Button& nextButton() noexcept { return next; }
    [[nodiscard]] juce::Button& saveButton() noexcept { return saving; }
    [[nodiscard]] juce::Button& importButton() noexcept { return importing; }

    // The text of the preset's button (its name for accessibility).
    [[nodiscard]] static juce::String displayName (const juce::String& name, bool modified);

    // The width the bar needs at least: the preset's button, ◀ ▶, 保存 and
    // 読込. A wider bar widens the preset's button.
    static constexpr int selectorWidth = 176;
    static constexpr int stepWidth = 22;
    static constexpr int actionWidth = 42;
    static constexpr int preferredWidth = selectorWidth + 2 + 2 * stepWidth + 6 + 2 * actionWidth + 2;

    // The menu's item ids.
    static constexpr int factoryItemBase = 1;
    static constexpr int userItemBase = 100000;
    static constexpr int exportItemId = 200000;
    static constexpr int deleteItemBase = 300000;

private:
    struct Entry
    {
        SpacePreset preset;
        bool user = false;
        // A user preset's file.
        juce::File file;
    };
    // The factory presets, then the user's.
    [[nodiscard]] std::vector<Entry> entries() const;
    // Whether this is the preset loaded last: the same name, and the same
    // kind (a factory preset, or a user preset in the same file).
    [[nodiscard]] bool isCurrent (const Entry& entry) const;
    void load (const Entry& entry);
    void load (const SpacePreset& preset, const juce::String& userFileName);
    void saveAs (const juce::String& name);
    void exportCurrent();
    void exportTo (const juce::File& file);
    void remove (const Entry& entry);
    void chooseMenuItem (int itemId, const std::vector<Entry>& shown);
    void showError (const juce::String& message);

    SpatialReverbProcessor& processor;
    PresetSelectorButton selector;
    PresetStepButton previous { "preset_previous", false };
    PresetStepButton next { "preset_next", true };
    juce::TextButton saving;
    juce::TextButton importing;
    std::unique_ptr<juce::FileChooser> chooser;
};

} // namespace spatial::plugin
