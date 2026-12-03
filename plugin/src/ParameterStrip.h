#pragma once

// The bottom row of the editor: the 11 DSP parameters (docs/gui-design.md 2,
// docs/dsp-design.md 5), each attached to its host parameter, so the knobs
// and the host's automation move the same value.

#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <memory>

namespace spatial::plugin
{

class ParameterStrip final : public juce::Component
{
public:
    explicit ParameterStrip (juce::AudioProcessorValueTreeState& state);
    ~ParameterStrip() override;

    // The note under Width in the headphone playback when Width is not
    // 100 % (Step 7, docs/known-limitations.md 2.5).
    void setWidthNoteVisible (bool visible);
    [[nodiscard]] bool isWidthNoteVisible() const noexcept { return widthNote.isVisible(); }

    void paint (juce::Graphics& g) override;
    void resized() override;

    // The knobs in their order on screen (by parameter ID: the slider's or
    // button's component ID).
    static constexpr std::array<const char*, 9> knobIds { "mix", "pre_delay", "early_level", "late_level", "low_cut",
                                                         "high_cut", "stereo_width", "input_gain", "output_gain" };
    static constexpr std::array<const char*, 2> switchIds { "bypass", "wet_solo" };

private:
    struct Knob
    {
        juce::Label name;
        juce::Slider slider;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment;
    };

    struct Switch
    {
        juce::TextButton button;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> attachment;
    };

    std::array<Knob, knobIds.size()> knobs;
    std::array<Switch, switchIds.size()> switches;
    juce::Label widthNote;
};

} // namespace spatial::plugin
