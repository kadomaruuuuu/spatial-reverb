#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

namespace spatial::plugin
{

class SpatialReverbProcessor;

// Step 1: an empty window with the product name. The real layout is defined
// in docs/gui-design.md and built in Steps 7 and 8.
class SpatialReverbEditor final : public juce::AudioProcessorEditor
{
public:
    explicit SpatialReverbEditor (SpatialReverbProcessor& owner);
    ~SpatialReverbEditor() override;

    void paint (juce::Graphics& g) override;
    void resized() override;

    static constexpr int defaultWidth = 1200;
    static constexpr int defaultHeight = 760;
    static constexpr int minimumWidth = 960;
    static constexpr int minimumHeight = 620;

private:
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SpatialReverbEditor)
};

} // namespace spatial::plugin
