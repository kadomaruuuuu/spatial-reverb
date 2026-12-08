#include "AnalysisGeometry.h"

#include "EditorTheme.h"

#include <algorithm>
#include <cmath>

namespace spatial::plugin
{

float timeToX (double seconds, double axisSeconds, juce::Rectangle<float> area) noexcept
{
    if (axisSeconds <= 0.0)
        return area.getX();
    return area.getX() + static_cast<float> (seconds / axisSeconds) * area.getWidth();
}

float decibelsToY (double db, double topDb, double rangeDb, juce::Rectangle<float> area) noexcept
{
    if (rangeDb <= 0.0)
        return area.getY();
    const auto below = std::clamp ((topDb - db) / rangeDb, 0.0, 1.0);
    return area.getY() + static_cast<float> (below) * area.getHeight();
}

float frequencyToX (double frequencyHz, double minHz, double maxHz, juce::Rectangle<float> area) noexcept
{
    if (frequencyHz <= 0.0 || minHz <= 0.0 || maxHz <= minHz)
        return area.getX();
    const auto position = std::log (frequencyHz / minHz) / std::log (maxHz / minHz);
    return area.getX() + static_cast<float> (position) * area.getWidth();
}

float valueToY (double value, double maxValue, juce::Rectangle<float> area) noexcept
{
    if (maxValue <= 0.0)
        return area.getBottom();
    const auto fraction = std::clamp (value / maxValue, 0.0, 1.0);
    return area.getBottom() - static_cast<float> (fraction) * area.getHeight();
}

double niceCeiling (double value) noexcept
{
    if (! (value > 0.0) || ! std::isfinite (value))
        return 1.0;
    const auto power = std::pow (10.0, std::floor (std::log10 (value)));
    for (const auto factor : { 1.0, 2.0, 5.0, 10.0 })
        if (factor * power >= value * (1.0 - 1e-12))
            return factor * power;
    return 10.0 * power;
}

double niceStep (double maxValue, int count) noexcept
{
    if (! (maxValue > 0.0) || count < 1)
        return 1.0;
    const auto raw = maxValue / count;
    const auto power = std::pow (10.0, std::floor (std::log10 (raw)));
    for (const auto factor : { 1.0, 2.0, 5.0 })
        if (factor * power >= raw)
            return factor * power;
    return 10.0 * power;
}

// ---- The waveform ----

float waveformPeak (const std::vector<WaveformEnvelope>& envelopes) noexcept
{
    float peak = 0.0f;
    for (const auto& envelope : envelopes)
    {
        for (const auto value : envelope.minimum)
            peak = std::max (peak, std::abs (value));
        for (const auto value : envelope.maximum)
            peak = std::max (peak, std::abs (value));
    }
    return peak;
}

std::vector<WaveformSpan> waveformSpans (const WaveformEnvelope& envelope, juce::Rectangle<float> area, float peak, WaveformScale scale)
{
    std::vector<WaveformSpan> spans;
    const auto columns = envelope.columnCount();
    const auto pixels = static_cast<std::size_t> (std::max (0, static_cast<int> (std::floor (area.getWidth()))));
    if (columns == 0 || pixels == 0 || ! (peak > 0.0f))
        return spans;

    spans.reserve (std::min (columns, pixels));
    const auto centre = area.getCentreY();
    const auto halfHeight = area.getHeight() / 2.0f;
    std::size_t column = 0;
    for (std::size_t pixel = 0; pixel < pixels && column < columns; ++pixel)
    {
        // The envelope columns whose left edge lies in this pixel column.
        const auto end = std::min (columns, ((pixel + 1) * columns + pixels - 1) / pixels);
        if (end <= column)
            continue;
        auto low = envelope.minimum[column];
        auto high = envelope.maximum[column];
        for (auto index = column + 1; index < end; ++index)
        {
            low = std::min (low, envelope.minimum[index]);
            high = std::max (high, envelope.maximum[index]);
        }
        column = end;

        // All samples 0 (low <= high).
        if (low >= 0.0f && high <= 0.0f)
            continue;

        WaveformSpan span;
        span.x = area.getX() + static_cast<float> (pixel) + 0.5f;
        if (scale == WaveformScale::linear)
        {
            span.yTop = centre - std::clamp (high / peak, -1.0f, 1.0f) * halfHeight;
            span.yBottom = centre - std::clamp (low / peak, -1.0f, 1.0f) * halfHeight;
        }
        else
        {
            const auto magnitude = std::max (std::abs (low), std::abs (high));
            const auto db = 20.0 * std::log10 (static_cast<double> (magnitude) / static_cast<double> (peak));
            span.yTop = decibelsToY (db, 0.0, waveformRangeDb, area);
            span.yBottom = area.getBottom();
            if (span.yTop >= span.yBottom)
                continue;
        }
        spans.push_back (span);
    }
    return spans;
}

// ---- Lines through points ----

std::vector<juce::Point<float>> edcPoints (const std::vector<float>& edcDb, double stepSeconds, double axisSeconds, juce::Rectangle<float> area,
                                           double rangeDb)
{
    std::vector<juce::Point<float>> points;
    if (edcDb.empty() || stepSeconds <= 0.0 || axisSeconds <= 0.0)
        return points;

    const auto pixels = std::max (1, static_cast<int> (std::floor (area.getWidth())));
    const auto lastSeconds = static_cast<double> (edcDb.size() - 1) * stepSeconds;
    const auto pointAt = [&] (std::size_t index) {
        const auto seconds = static_cast<double> (index) * stepSeconds;
        return juce::Point<float> (timeToX (seconds, axisSeconds, area), decibelsToY (edcDb[index], 0.0, rangeDb, area));
    };

    // One sample per pixel column: the EDC is smooth (it only falls), so
    // its value at the column's time stands for the column.
    std::size_t previous = edcDb.size();
    for (int pixel = 0; pixel <= pixels; ++pixel)
    {
        const auto seconds = axisSeconds * static_cast<double> (pixel) / static_cast<double> (pixels);
        if (seconds > lastSeconds)
            break;
        const auto index = std::min (edcDb.size() - 1, static_cast<std::size_t> (std::llround (seconds / stepSeconds)));
        if (index == previous)
            continue;
        points.push_back (pointAt (index));
        previous = index;
    }
    if (previous != edcDb.size() - 1 && lastSeconds <= axisSeconds)
        points.push_back (pointAt (edcDb.size() - 1));
    return points;
}

std::vector<juce::Point<float>> spectrumPoints (const std::vector<double>& frequenciesHz, const std::vector<double>& levelsDb, double minHz,
                                                double maxHz, double topDb, double rangeDb, juce::Rectangle<float> area)
{
    std::vector<juce::Point<float>> points;
    const auto count = std::min (frequenciesHz.size(), levelsDb.size());
    for (std::size_t index = 0; index < count; ++index)
    {
        const auto frequency = frequenciesHz[index];
        if (frequency < minHz || frequency > maxHz || ! std::isfinite (levelsDb[index]))
            continue;
        points.emplace_back (frequencyToX (frequency, minHz, maxHz, area), decibelsToY (levelsDb[index], topDb, rangeDb, area));
    }
    return points;
}

juce::Path pathThrough (const std::vector<juce::Point<float>>& points)
{
    juce::Path path;
    if (points.empty())
        return path;
    path.startNewSubPath (points.front());
    for (std::size_t index = 1; index < points.size(); ++index)
        path.lineTo (points[index]);
    return path;
}

// ---- The band table ----

namespace
{
constexpr double t30RangeDb = 45.0;
constexpr double t20RangeDb = 35.0;
constexpr double edtRangeDb = 20.0;

juce::String bandName (std::size_t band)
{
    return bandLabel (band) + " Hz";
}

juce::String rangeText (const BandDecay& decay)
{
    return ui ("減衰の幅 ") + juce::String (decay.decayRangeDb, 1) + " dB";
}

juce::String dash()
{
    return ui ("—");
}
} // namespace

juce::String bandLabel (std::size_t band)
{
    const auto frequency = nominalBandFrequenciesHz[std::min (band, simulationBandCount - 1)];
    if (frequency >= 1000.0)
        return juce::String (juce::roundToInt (frequency / 1000.0)) + "k";
    return juce::String (juce::roundToInt (frequency));
}

CellText rt60Cell (const BandDecay& decay, std::size_t band)
{
    CellText cell;
    const auto note = ui ("。隣の帯域と残響時間が大きく違うと、短いほうの帯域の値は、その帯域だけの残響時間より長く出ることがあります");
    if (decay.t30Seconds)
    {
        cell.measured = true;
        cell.text = juce::String (*decay.t30Seconds, 2);
        cell.tooltip = bandName (band) + ui (" の RT60: T30（−5〜−35 dB）から求めた値（") + rangeText (decay) + ui ("）") + note;
        return cell;
    }
    if (decay.t20Seconds)
    {
        cell.measured = true;
        cell.text = juce::String (*decay.t20Seconds, 2);
        cell.mark = "T20";
        cell.tooltip = bandName (band) + ui (" の RT60: ") + rangeText (decay) + ui ("で、T30 に要る ") + juce::String (juce::roundToInt (t30RangeDb))
                       + ui (" dB に届かないため、T20（−5〜−25 dB）から求めました") + note;
        return cell;
    }
    cell.text = dash();
    cell.tooltip = decay.decayRangeDb <= 0.0 ? bandName (band) + ui (" の RT60: 減衰する部分が見つからず、測れません")
                                             : bandName (band) + ui (" の RT60: ") + rangeText (decay) + ui ("しかなく、T20 に要る ")
                                                   + juce::String (juce::roundToInt (t20RangeDb)) + ui (" dB に届かないため、測れません");
    return cell;
}

CellText edtCell (const BandDecay& decay, std::size_t band)
{
    CellText cell;
    if (decay.edtSeconds)
    {
        cell.measured = true;
        cell.text = juce::String (*decay.edtSeconds, 2);
        cell.tooltip = bandName (band) + ui (" の EDT: EDC の 0〜−10 dB から求めた RT60 の換算値（") + rangeText (decay) + ui ("）");
        return cell;
    }
    cell.text = dash();
    cell.tooltip = bandName (band) + ui (" の EDT: ") + rangeText (decay) + ui ("しかなく、EDT に要る ") + juce::String (juce::roundToInt (edtRangeDb))
                   + ui (" dB に届かないため、測れません");
    return cell;
}

CellText c80Cell (const BandDecay& decay, std::size_t band)
{
    CellText cell;
    if (decay.c80Db)
    {
        cell.measured = true;
        cell.text = juce::String (*decay.c80Db, 1);
        cell.tooltip = bandName (band) + ui (" の C80: 80 ms までとそれ以降のエネルギーの比 [dB]");
        return cell;
    }
    cell.text = dash();
    cell.tooltip = bandName (band) + ui (" の C80: 80 ms より後にエネルギーがないため、求められません");
    return cell;
}

CellText directToReverberantCell (const std::optional<double>& db, std::size_t band)
{
    CellText cell;
    if (db)
    {
        cell.measured = true;
        cell.text = juce::String (*db, 1);
        cell.tooltip = bandName (band) + ui (" の D/R: 直接音と反射音（初期反射と後期残響）のエネルギーの比 [dB]");
        return cell;
    }
    cell.text = dash();
    cell.tooltip = bandName (band) + ui (" の D/R: 直接音か反射音のエネルギーが 0 のため、求められません");
    return cell;
}

CellText referenceCell (double seconds, bool sabine, std::size_t band)
{
    CellText cell;
    const auto name = sabine ? juce::String ("Sabine") : juce::String ("Eyring");
    if (seconds > 0.0 && std::isfinite (seconds))
    {
        cell.measured = true;
        cell.text = juce::String (seconds, 2);
    }
    else
    {
        cell.text = dash();
    }
    cell.tooltip = bandName (band) + ui (" の ") + name
                   + ui (" 式の残響時間 [秒]。参考の値です（拡散音場の近似式で、部屋の寸法と材質と空気の吸収から計算します。IR からは測っていません）");
    return cell;
}

CellText broadbandC80Cell (const std::optional<double>& db)
{
    CellText cell;
    if (db)
    {
        cell.measured = true;
        cell.text = juce::String (*db, 1) + " dB";
        cell.tooltip = ui ("全帯域の C80: 80 ms までとそれ以降のエネルギーの比");
        return cell;
    }
    cell.text = dash();
    cell.tooltip = ui ("C80: 80 ms より後にエネルギーがないため、求められません");
    return cell;
}

CellText broadbandDirectToReverberantCell (const std::optional<double>& db)
{
    CellText cell;
    if (db)
    {
        cell.measured = true;
        cell.text = juce::String (*db, 1) + " dB";
        cell.tooltip = ui ("全帯域の D/R: 直接音と反射音（初期反射と後期残響）のエネルギーの比");
        return cell;
    }
    cell.text = dash();
    cell.tooltip = ui ("D/R: 直接音か反射音のエネルギーが 0 のため、求められません");
    return cell;
}

CellText firstReflectionCell (const std::optional<double>& seconds)
{
    CellText cell;
    if (seconds)
    {
        cell.measured = true;
        cell.text = juce::String (*seconds * 1000.0, 1) + " ms";
        cell.tooltip = ui ("直接音から最初の反射が届くまでの時間（虚像法の結果から）");
        return cell;
    }
    cell.text = dash();
    cell.tooltip = ui ("IR の長さの中に、音のある反射が届きません（どの面も吸音率か散乱係数が 1 のときなど）");
    return cell;
}

juce::String rt60Note()
{
    return ui ("隣の帯域と残響時間が大きく違うと、短いほうの帯域の RT60 は、その帯域だけの残響時間より長く出ることがあります。");
}

// ---- Axes drawn ----

juce::String secondsText (double seconds)
{
    if (seconds < 1.0)
        return juce::String (juce::roundToInt (seconds * 1000.0)) + " ms";
    return juce::String (seconds, seconds < 10.0 && std::abs (seconds - std::round (seconds)) > 1e-9 ? 1 : 0) + " s";
}

void drawGrid (juce::Graphics& g, juce::Rectangle<float> area)
{
    g.setColour (theme::grid);
    g.drawRect (area, 1.0f);
}

void drawTimeAxis (juce::Graphics& g, juce::Rectangle<float> area, double axisSeconds)
{
    if (axisSeconds <= 0.0)
        return;
    const auto step = niceStep (axisSeconds, 5);
    g.setFont (uiFont (theme::smallFontHeight - 1.0f));
    auto first = true;
    for (auto seconds = 0.0; seconds <= axisSeconds * (1.0 + 1e-9); seconds += step)
    {
        const auto x = timeToX (seconds, axisSeconds, area);
        g.setColour (theme::grid);
        g.drawVerticalLine (juce::roundToInt (x), area.getY(), area.getBottom());
        g.setColour (theme::secondaryText);
        // The label of 0 starts at the left edge, clear of the decibel labels left of the plot.
        if (first)
            g.drawText (secondsText (seconds), juce::Rectangle<float> (x, area.getBottom() + 1.0f, 60.0f, 13.0f),
                        juce::Justification::topLeft);
        else
            g.drawText (secondsText (seconds), juce::Rectangle<float> (x - 30.0f, area.getBottom() + 1.0f, 60.0f, 13.0f),
                        juce::Justification::centredTop);
        first = false;
    }
}

void drawDecibelAxis (juce::Graphics& g, juce::Rectangle<float> area, double topDb, double rangeDb, double stepDb)
{
    g.setFont (uiFont (theme::smallFontHeight - 1.0f));
    for (auto db = topDb; db >= topDb - rangeDb - 1e-9; db -= stepDb)
    {
        const auto y = decibelsToY (db, topDb, rangeDb, area);
        g.setColour (theme::grid);
        g.drawHorizontalLine (juce::roundToInt (y), area.getX(), area.getRight());
        g.setColour (theme::secondaryText);
        g.drawText (juce::String (juce::roundToInt (db)), juce::Rectangle<float> (area.getX() - 34.0f, y - 6.0f, 30.0f, 12.0f),
                    juce::Justification::centredRight);
    }
}

} // namespace spatial::plugin
