#include "WaveFieldView.h"

#include "EditorTheme.h"
#include "PluginProcessor.h"
#include "WaveDescription.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace spatial::plugin
{
namespace
{
struct ColourStop
{
    double at;
    juce::Colour colour;
};

juce::Colour colourAt (const std::array<ColourStop, 3>& stops, double fraction) noexcept
{
    fraction = std::clamp (fraction, 0.0, 1.0);
    for (std::size_t i = 1; i < stops.size(); ++i)
        if (fraction <= stops[i].at)
        {
            const auto span = stops[i].at - stops[i - 1].at;
            const auto t = span > 0.0 ? (fraction - stops[i - 1].at) / span : 1.0;
            return stops[i - 1].colour.interpolatedWith (stops[i].colour, static_cast<float> (t));
        }
    return stops.back().colour;
}

// Dark to bright (purple, red, orange, pale yellow).
const std::array<juce::Colour, 5> levelColours { juce::Colour (0xff14102e), juce::Colour (0xff461e78), juce::Colour (0xffa03278),
                                                 juce::Colour (0xffeb6e3c), juce::Colour (0xfffce68c) };
const std::array<ColourStop, 3> positiveStops { { { 0.0, theme::panel }, { 0.5, juce::Colour (0xffc8463c) }, { 1.0, juce::Colour (0xfffcd27a) } } };
const std::array<ColourStop, 3> negativeStops { { { 0.0, theme::panel }, { 0.5, juce::Colour (0xff3264c8) }, { 1.0, juce::Colour (0xff9fdcff) } } };

const std::array<const char*, 3> axisNames { "x", "y", "z" };

bool hasSlices (const WaveDisplay& display) noexcept
{
    return display.slices != nullptr;
}
} // namespace

std::vector<std::size_t> waveFieldFrequencyIndexes (const WaveDisplay& display)
{
    std::vector<std::size_t> indexes;
    if (! hasSlices (display))
        return indexes;
    const auto& frequencies = display.slices->request.frequencies;
    const auto upperHz = display.modeListHighHz * (1.0 + 1e-9);
    for (std::size_t q = 0; q < frequencies.size(); ++q)
        if (frequencies[q].frequencyHz <= upperHz)
            indexes.push_back (q);
    return indexes;
}

std::optional<std::size_t> waveFieldFrequencyIndex (const WaveDisplay& display, double frequencyHz)
{
    const auto indexes = waveFieldFrequencyIndexes (display);
    if (indexes.empty())
        return std::nullopt;
    if (! (frequencyHz > 0.0) || ! std::isfinite (frequencyHz))
        return indexes.front();
    const auto& frequencies = display.slices->request.frequencies;
    auto best = indexes.front();
    auto bestDistance = std::numeric_limits<double>::infinity();
    for (const auto q : indexes)
    {
        const auto distance = std::abs (std::log (frequencies[q].frequencyHz / frequencyHz));
        if (distance < bestDistance)
        {
            best = q;
            bestDistance = distance;
        }
    }
    return best;
}

std::optional<std::size_t> waveFieldFrameIndex (const WaveDisplay& display, const WaveFieldViewState& state)
{
    if (! hasSlices (display) || display.slices->frameTimesSeconds.empty())
        return std::nullopt;
    return std::min (state.frame, display.slices->frameTimesSeconds.size() - 1);
}

WaveFieldAbsence waveFieldAbsence (const WaveDisplay* display, const SimulationSettings& requested, bool dragging, RoomView view)
{
    if (! waveFieldSliceIndex (view))
        return WaveFieldAbsence::perspective;
    if (dragging)
        return WaveFieldAbsence::dragging;
    if (! requested.waveAcoustics.enabled)
        return WaveFieldAbsence::lowBandOff;
    if (display == nullptr)
        return WaveFieldAbsence::waiting;
    if (! sameWaveInputs (display->settings, requested))
        return WaveFieldAbsence::otherSettings;
    if (! hasSlices (*display))
        return WaveFieldAbsence::noField;
    return WaveFieldAbsence::none;
}

juce::String waveFieldAbsenceText (WaveFieldAbsence absence, const WaveDisplay* display)
{
    switch (absence)
    {
        case WaveFieldAbsence::none:
            return {};
        case WaveFieldAbsence::perspective:
            return ui ("音場は上面・正面・側面の図に出します");
        case WaveFieldAbsence::dragging:
            return ui ("ドラッグ中は音場を出しません");
        case WaveFieldAbsence::lowBandOff:
            return ui ("低域が Off なので、音場はありません");
        case WaveFieldAbsence::otherSettings:
            return ui ("空間か低域の設定が変わったので、音場を出していません（いまの設定の低域ができると出します）");
        case WaveFieldAbsence::waiting:
            return ui ("低域ができると、音場を出します");
        case WaveFieldAbsence::noField:
            if (display != nullptr && ! display->hasWave)
                return ui ("音場はありません（") + missingWaveText (display->report) + ui ("）");
            return ui ("音場はありません");
    }
    return {};
}

std::optional<std::size_t> waveFieldSliceIndex (RoomView view) noexcept
{
    switch (view)
    {
        case RoomView::top:
            return 0;
        case RoomView::front:
            return 1;
        case RoomView::side:
            return 2;
        case RoomView::perspective:
            break;
    }
    return std::nullopt;
}

juce::Colour waveFieldLevelColour (double fraction) noexcept
{
    fraction = std::clamp (std::isfinite (fraction) ? fraction : 0.0, 0.0, 1.0);
    const auto position = fraction * static_cast<double> (levelColours.size() - 1);
    const auto lower = std::min (static_cast<std::size_t> (position), levelColours.size() - 2);
    return levelColours[lower].interpolatedWith (levelColours[lower + 1], static_cast<float> (position - static_cast<double> (lower)));
}

juce::Colour waveFieldSignedColour (double signedFraction) noexcept
{
    if (! std::isfinite (signedFraction))
        return theme::panel;
    return signedFraction >= 0.0 ? colourAt (positiveStops, signedFraction) : colourAt (negativeStops, -signedFraction);
}

double waveFieldLevelFraction (double levelDb, double topDb) noexcept
{
    if (! std::isfinite (levelDb) || ! std::isfinite (topDb))
        return 0.0;
    return std::clamp ((levelDb - (topDb - waveFieldLevelSpanDb)) / waveFieldLevelSpanDb, 0.0, 1.0);
}

double waveFieldSignedIntensity (double valuePa, double peakPa) noexcept
{
    if (! (peakPa > 0.0) || ! std::isfinite (valuePa) || ! (std::abs (valuePa) > 0.0))
        return 0.0;
    const auto levelDb = 20.0 * std::log10 (std::abs (valuePa) / peakPa);
    const auto intensity = std::clamp ((levelDb + waveFieldTimeSpanDb) / waveFieldTimeSpanDb, 0.0, 1.0);
    return valuePa < 0.0 ? -intensity : intensity;
}

juce::Image waveFieldImage (const WaveFieldSlices& slices, std::size_t sliceIndex, WaveFieldKind kind, std::size_t index)
{
    if (sliceIndex >= waveFieldSliceCount)
        return {};
    const auto& slice = slices.slices[sliceIndex];
    const auto& counts = kind == WaveFieldKind::level ? slice.levelCounts : slice.frameCounts;
    const auto width = counts[0];
    const auto height = counts[1];
    const auto blocks = width * height;
    if (blocks == 0)
        return {};

    // The colour of each value: 256 steps of the level's fraction, or the
    // 255 codes of the frame.
    std::array<juce::PixelARGB, 256> colours {};
    if (kind == WaveFieldKind::level)
    {
        if (index >= slices.levelPeaksDb.size() || slice.levelsDb.size() < (index + 1) * blocks)
            return {};
        for (std::size_t step = 0; step < colours.size(); ++step)
            colours[step] = waveFieldLevelColour (static_cast<double> (step) / 255.0).getPixelARGB();
    }
    else
    {
        if (index >= slices.framePeaksPa.size() || slice.frames.size() < (index + 1) * blocks)
            return {};
        for (int code = -127; code <= 127; ++code)
        {
            const auto value = decodeWaveFieldFrame (static_cast<std::int8_t> (code), slices.framePeaksPa[index]);
            colours[static_cast<std::size_t> (code + 128)] = waveFieldSignedColour (waveFieldSignedIntensity (value, slices.frameDisplayPeakPa)).getPixelARGB();
        }
    }

    juce::Image image (juce::Image::ARGB, static_cast<int> (width), static_cast<int> (height), false);
    const juce::Image::BitmapData pixels (image, juce::Image::BitmapData::writeOnly);
    const auto topDb = kind == WaveFieldKind::level ? static_cast<double> (slices.levelPeaksDb[index]) : 0.0;
    for (std::size_t b = 0; b < height; ++b)
        for (std::size_t a = 0; a < width; ++a)
        {
            const auto o = index * blocks + b * width + a;
            std::size_t entry = 0;
            if (kind == WaveFieldKind::level)
                entry = static_cast<std::size_t> (std::lround (waveFieldLevelFraction (slice.levelsDb[o], topDb) * 255.0));
            else
                entry = static_cast<std::size_t> (static_cast<int> (slice.frames[o]) + 128);
            pixels.setPixelColour (static_cast<int> (a), static_cast<int> (b), juce::Colour (colours[std::min<std::size_t> (entry, 255)]));
        }
    return image;
}

std::array<double, 2> waveFieldImageExtentM (const WaveFieldSlices& slices, std::size_t sliceIndex, WaveFieldKind kind) noexcept
{
    if (sliceIndex >= waveFieldSliceCount)
        return {};
    const auto& slice = slices.slices[sliceIndex];
    const auto& counts = kind == WaveFieldKind::level ? slice.levelCounts : slice.frameCounts;
    const auto n = static_cast<double> (kind == WaveFieldKind::level ? slices.levelBlock : slices.frameBlock);
    return { static_cast<double> (counts[0]) * n * slices.spacingM[slice.axes[0]], static_cast<double> (counts[1]) * n * slices.spacingM[slice.axes[1]] };
}

juce::String waveFieldPositionText (const WaveFieldSlice& slice)
{
    return juce::String (axisNames[std::min<std::size_t> (slice.normalAxis, 2)]) + " = " + juce::String (slice.positionM, 2) + " m";
}

juce::String waveFieldFrequencyText (const WaveFieldSliceFrequency& frequency)
{
    auto text = modeHertzText (frequency.frequencyHz);
    if (frequency.modes.empty())
        return text;
    const auto& order = frequency.modes.front();
    text += ui ("（モード (") + juce::String (order[0]) + ", " + juce::String (order[1]) + ", " + juce::String (order[2]) + ")";
    if (frequency.modes.size() > 1)
        text += ui (" ほか ") + juce::String (static_cast<int> (frequency.modes.size() - 1)) + ui (" 個");
    return text + ui ("）");
}

juce::String waveFieldTimeText (double seconds)
{
    return juce::String (juce::roundToInt (seconds * 1000.0)) + " ms";
}

juce::String waveFieldScaleText (const WaveFieldSlices& slices, WaveFieldKind kind, std::size_t index)
{
    if (kind == WaveFieldKind::time)
        return ui ("負 / 正（最大から ") + juce::String (juce::roundToInt (waveFieldTimeSpanDb)) + " dB" + ui ("）");
    if (index >= slices.levelPeaksDb.size())
        return {};
    const auto topDb = static_cast<double> (slices.levelPeaksDb[index]);
    return juce::String (juce::roundToInt (topDb - waveFieldLevelSpanDb)) + ui ("〜") + juce::String (juce::roundToInt (topDb)) + " dB";
}

void advanceWaveFieldPlayback (SpatialReverbProcessor& processor)
{
    auto state = processor.waveFieldView();
    if (! state.playing || state.kind != WaveFieldKind::time)
        return;
    const auto display = processor.simulation().latestWaveDisplay();
    if (display == nullptr || ! hasSlices (*display) || display->slices->frameTimesSeconds.empty())
        return;
    const auto frames = display->slices->frameTimesSeconds.size();
    state.frame = state.frame + 1 < frames ? state.frame + 1 : 0;
    processor.setWaveFieldView (state);
}

} // namespace spatial::plugin
