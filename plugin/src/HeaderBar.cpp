#include "HeaderBar.h"

#include "EditorTheme.h"
#include "PluginProcessor.h"

namespace spatial::plugin
{

namespace
{
constexpr int playbackRadioGroup = 0x5250;

SimulationQuality qualityOfItem (int itemId) noexcept
{
    switch (itemId)
    {
        case 1:
            return SimulationQuality::draft;
        case 3:
            return SimulationQuality::high;
        case 4:
            return SimulationQuality::ultra;
        default:
            return SimulationQuality::normal;
    }
}

int itemOfQuality (SimulationQuality quality) noexcept
{
    switch (quality)
    {
        case SimulationQuality::draft:
            return 1;
        case SimulationQuality::normal:
            return 2;
        case SimulationQuality::high:
            return 3;
        case SimulationQuality::ultra:
            return 4;
    }
    return 2;
}

juce::Colour colourOf (StatusKind kind)
{
    switch (kind)
    {
        case StatusKind::waitingForAudio:
            return theme::secondaryText;
        case StatusKind::computing:
        case StatusKind::updating:
            return theme::accent;
        case StatusKind::ready:
            return theme::ready;
        case StatusKind::error:
            return theme::error;
    }
    return theme::primaryText;
}
} // namespace

HeaderBar::HeaderBar (SpatialReverbProcessor& processorIn)
    : processor (processorIn),
      presetBar (processorIn)
{
    presetBar.onPresetLoaded = [this] {
        if (onSettingsChanged)
            onSettingsChanged();
        update();
    };
    addAndMakeVisible (presetBar);

    qualityLabel.setText (ui ("品質"), juce::dontSendNotification);
    playbackLabel.setText (ui ("再生"), juce::dontSendNotification);
    for (auto* label : { &qualityLabel, &playbackLabel })
    {
        label->setFont (uiFont (theme::bodyFontHeight));
        label->setColour (juce::Label::textColourId, theme::secondaryText);
        label->setJustificationType (juce::Justification::centredRight);
        addAndMakeVisible (*label);
    }

    quality.setComponentID ("quality");
    quality.addItem ("Draft", 1);
    quality.addItem ("Normal", 2);
    quality.addItem ("High", 3);
    quality.addItem ("Ultra", 4);
    quality.addItem ("Custom", customItemId);
    quality.setItemEnabled (customItemId, false);
    quality.setTooltip (ui ("レイトレーシングのレイ数と最大反射回数の組（Draft 4,096 本、Normal 16,384 本、High 65,536 本、Ultra 262,144 本）。"
                            "詳細設定でレイ数か最大反射回数を変えると Custom になり、ここで選び直すと組の値に戻ります"));
    quality.onChange = [this] { chooseQuality (quality.getSelectedId()); };
    addAndMakeVisible (quality);

    headphones.setButtonText (ui ("ヘッドホン"));
    speakers.setButtonText (ui ("スピーカー"));
    headphones.setComponentID ("playback_headphones");
    speakers.setComponentID ("playback_speakers");
    headphones.setTooltip (ui ("ヘッドホン用の IR（HRTF で左右の耳に届く音を作ります）"));
    speakers.setTooltip (ui ("スピーカー用の IR（左右の分け方は詳細設定の分離度 k で決まります）"));
    for (auto* button : { &headphones, &speakers })
    {
        button->setClickingTogglesState (true);
        button->setRadioGroupId (playbackRadioGroup);
        addAndMakeVisible (*button);
    }
    headphones.setConnectedEdges (juce::Button::ConnectedOnRight);
    speakers.setConnectedEdges (juce::Button::ConnectedOnLeft);
    headphones.onClick = [this] {
        if (headphones.getToggleState())
            choosePlayback (PlaybackMode::headphones);
    };
    speakers.onClick = [this] {
        if (speakers.getToggleState())
            choosePlayback (PlaybackMode::speakers);
    };

    update();
}

void HeaderBar::chooseQuality (int itemId)
{
    if (itemId < draftItemId || itemId >= customItemId)
        return;
    auto settings = processor.spaceSettings();
    settings.quality = qualityOfItem (itemId);
    settings.customRayCount.reset();
    settings.customMaxReflections.reset();
    processor.setSpaceSettingsNow (settings);
    if (onSettingsChanged)
        onSettingsChanged();
    update();
}

void HeaderBar::choosePlayback (PlaybackMode mode)
{
    auto settings = processor.spaceSettings();
    if (settings.playback == mode)
        return;
    settings.playback = mode;
    processor.setSpaceSettingsNow (settings);
    if (onSettingsChanged)
        onSettingsChanged();
    update();
}

void HeaderBar::update()
{
    const auto& settings = processor.spaceSettings();
    const auto item = hasCustomQuality (settings) ? customItemId : itemOfQuality (settings.quality);
    if (quality.getSelectedId() != item)
        quality.setSelectedId (item, juce::dontSendNotification);

    presetBar.update();

    const auto useHeadphones = settings.playback == PlaybackMode::headphones;
    if (headphones.getToggleState() != useHeadphones)
        headphones.setToggleState (useHeadphones, juce::dontSendNotification);
    if (speakers.getToggleState() == useHeadphones)
        speakers.setToggleState (! useHeadphones, juce::dontSendNotification);

    const auto next = describeStatus (readStatus (processor));
    if (next.kind != status.kind || next.title != status.title || next.detail != status.detail || next.progress != status.progress)
    {
        status = next;
        repaint (statusArea);
    }
}

void HeaderBar::paint (juce::Graphics& g)
{
    g.setColour (theme::panel);
    g.fillRect (getLocalBounds());
    g.setColour (theme::panelBorder);
    g.drawHorizontalLine (getHeight() - 1, 0.0f, static_cast<float> (getWidth()));

    if (showName)
    {
        g.setColour (theme::primaryText);
        g.setFont (uiFont (17.0f, juce::Font::bold));
        g.drawText ("Spatial Reverb", getLocalBounds().reduced (14, 0).removeFromLeft (nameWidth), juce::Justification::centredLeft);
    }

    // The state: a dot in the state's colour, the name, the details and,
    // while the ray tracing runs, its progress.
    auto area = statusArea;
    const auto colour = colourOf (status.kind);
    auto dot = area.removeFromLeft (14).withSizeKeepingCentre (9, 9).toFloat();
    g.setColour (colour);
    g.fillEllipse (dot);
    area.removeFromLeft (4);

    g.setFont (uiFont (theme::bodyFontHeight + 0.5f, juce::Font::bold));
    const auto titleWidth = juce::jmin (area.getWidth() / 2,
                                        juce::roundToInt (juce::GlyphArrangement::getStringWidth (g.getCurrentFont(), status.title)) + 10);
    g.drawText (status.title, area.removeFromLeft (titleWidth), juce::Justification::centredLeft);

    auto detailArea = area;
    if (status.progress)
    {
        auto bar = detailArea.removeFromRight (juce::jmin (120, detailArea.getWidth() / 3)).withSizeKeepingCentre (
            juce::jmin (120, detailArea.getWidth() / 3), 6);
        g.setColour (theme::field.brighter (0.1f));
        g.fillRoundedRectangle (bar.toFloat(), 3.0f);
        g.setColour (colour);
        g.fillRoundedRectangle (bar.toFloat().withWidth (static_cast<float> (bar.getWidth() * *status.progress)), 3.0f);
        detailArea.removeFromRight (8);
    }
    g.setColour (status.kind == StatusKind::error ? theme::error.brighter (0.3f) : theme::secondaryText);
    g.setFont (uiFont (theme::bodyFontHeight));
    g.drawFittedText (status.detail, detailArea, juce::Justification::centredLeft, 2, 0.85f);
}

void HeaderBar::resized()
{
    // At the smallest width (960) the product name gives way to the presets
    // (docs/gui-design.md 11).
    constexpr int labelWidth = 32;
    constexpr int qualityWidth = 98;
    constexpr int playbackButtonWidth = 80;
    constexpr int controlsWidth = PresetBar::preferredWidth + 12 + labelWidth + 4 + qualityWidth + 12 + labelWidth + 4 + 2 * playbackButtonWidth + 14;
    auto area = getLocalBounds().reduced (10, 8);
    showName = area.getWidth() - controlsWidth - nameWidth >= widthOfStatusWithName;
    if (showName)
        area.removeFromLeft (nameWidth);
    // A wide window gives the preset's name more room (the state keeps at
    // least widthOfStatusWithName).
    const auto extra = juce::jlimit (0, 64, area.getWidth() - controlsWidth - widthOfStatusWithName);

    presetBar.setBounds (area.removeFromLeft (PresetBar::preferredWidth + extra));
    area.removeFromLeft (12);
    qualityLabel.setBounds (area.removeFromLeft (labelWidth));
    area.removeFromLeft (4);
    quality.setBounds (area.removeFromLeft (qualityWidth));
    area.removeFromLeft (12);
    playbackLabel.setBounds (area.removeFromLeft (labelWidth));
    area.removeFromLeft (4);
    headphones.setBounds (area.removeFromLeft (playbackButtonWidth));
    speakers.setBounds (area.removeFromLeft (playbackButtonWidth));
    area.removeFromLeft (14);
    statusArea = area;
}

} // namespace spatial::plugin
