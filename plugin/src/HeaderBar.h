#pragma once

// The header (docs/gui-design.md 2 and 6): the product name (when the
// window is wide enough), the presets (Step 9, PresetBar.h), the quality,
// the playback mode and the state of the simulation. The quality and the
// playback mode are requested at once (they are choices, not drags).

#include "PresetBar.h"
#include "StatusDescription.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>

namespace spatial::plugin
{

class SpatialReverbProcessor;

class HeaderBar final : public juce::Component
{
public:
    explicit HeaderBar (SpatialReverbProcessor& processor);

    // Called after the header changed the settings or loaded a preset (the
    // panels then show them).
    std::function<void()> onSettingsChanged;

    // Reads the state and the settings again (the editor's 30 Hz timer).
    void update();

    void paint (juce::Graphics& g) override;
    void resized() override;

    [[nodiscard]] juce::ComboBox& qualityBox() noexcept { return quality; }
    [[nodiscard]] juce::Button& headphonesButton() noexcept { return headphones; }
    [[nodiscard]] juce::Button& speakersButton() noexcept { return speakers; }
    [[nodiscard]] const StatusView& shownStatus() const noexcept { return status; }
    [[nodiscard]] PresetBar& presets() noexcept { return presetBar; }
    // Where the state is drawn, and whether the product name is.
    [[nodiscard]] juce::Rectangle<int> statusBounds() const noexcept { return statusArea; }
    [[nodiscard]] bool showsProductName() const noexcept { return showName; }

    // The product name is drawn only when the state keeps this width
    // beside it.
    static constexpr int nameWidth = 150;
    static constexpr int widthOfStatusWithName = 300;

    // The quality items: the presets in order, then "Custom", which only
    // shows that the ray count or the reflection limit was changed in the
    // detail settings (it cannot be chosen).
    static constexpr int draftItemId = 1;
    static constexpr int customItemId = 5;

private:
    void chooseQuality (int itemId);
    void choosePlayback (PlaybackMode mode);

    SpatialReverbProcessor& processor;
    PresetBar presetBar;
    juce::Label qualityLabel;
    juce::ComboBox quality;
    juce::Label playbackLabel;
    juce::TextButton headphones;
    juce::TextButton speakers;
    StatusView status;
    juce::Rectangle<int> statusArea;
    bool showName = true;
};

} // namespace spatial::plugin
