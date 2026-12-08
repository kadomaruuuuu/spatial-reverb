#pragma once

// The pure part of the analysis display (docs/gui-design.md 5): where a
// value lands on a plot, the lines drawn from the analysis, and the texts of
// the band table. Kept apart from the components so that tests can check
// that every line comes from the analysis values.

#include "DisplayAnalysis.h"

#include <juce_graphics/juce_graphics.h>

#include <optional>
#include <vector>

namespace spatial::plugin
{

// ---- Axes ----

// A time on an axis: "250 ms", "1.5 s", "10 s".
[[nodiscard]] juce::String secondsText (double seconds);
// The frame of a plot.
void drawGrid (juce::Graphics& g, juce::Rectangle<float> area);
// The time axis: a line and a label every niceStep (axisSeconds, 5).
void drawTimeAxis (juce::Graphics& g, juce::Rectangle<float> area, double axisSeconds);
// The level axis from topDb down by rangeDb, a line and a label every stepDb.
void drawDecibelAxis (juce::Graphics& g, juce::Rectangle<float> area, double topDb, double rangeDb, double stepDb);

// Time 0 at the left edge, axisSeconds at the right edge.
[[nodiscard]] float timeToX (double seconds, double axisSeconds, juce::Rectangle<float> area) noexcept;
// topDb at the top edge, topDb - rangeDb at the bottom edge; lower values
// stay at the bottom edge.
[[nodiscard]] float decibelsToY (double db, double topDb, double rangeDb, juce::Rectangle<float> area) noexcept;
// A logarithmic frequency axis from minHz to maxHz.
[[nodiscard]] float frequencyToX (double frequencyHz, double minHz, double maxHz, juce::Rectangle<float> area) noexcept;
// 0 at the bottom edge, maxValue at the top edge.
[[nodiscard]] float valueToY (double value, double maxValue, juce::Rectangle<float> area) noexcept;

// The smallest of 1, 2 and 5 times a power of 10 that is at least value
// (the top of an axis).
[[nodiscard]] double niceCeiling (double value) noexcept;
// A step for about `count` ticks between 0 and maxValue (1, 2 or 5 times a
// power of 10).
[[nodiscard]] double niceStep (double maxValue, int count) noexcept;

// ---- The waveform ----

enum class WaveformScale
{
    // The signed samples, the largest magnitude at the top and bottom edge.
    linear,
    // The magnitude in dB below the largest one, 0 dB at the top edge.
    decibels
};

// The range of the waveform display in dB.
inline constexpr double waveformRangeDb = 80.0;

// One vertical line of the waveform: pixel column x from yTop to yBottom.
struct WaveformSpan
{
    float x = 0.0f;
    float yTop = 0.0f;
    float yBottom = 0.0f;
};

// The largest magnitude in the envelopes (the peak the display scales to).
[[nodiscard]] float waveformPeak (const std::vector<WaveformEnvelope>& envelopes) noexcept;

// The envelope on the pixel columns of `area`: the columns of the envelope
// that fall into one pixel column are combined (min of the minima, max of
// the maxima). Linear: from the maximum to the minimum around the centre
// line, peak at the edges. Decibels: from the bottom edge up to the level of
// the largest magnitude, 20 log10(|x| / peak). Columns whose samples are all
// 0 give no span.
[[nodiscard]] std::vector<WaveformSpan> waveformSpans (const WaveformEnvelope& envelope, juce::Rectangle<float> area, float peak, WaveformScale scale);

// ---- Lines through points ----

// The EDC of one band (DecayAnalysis::edcDb, 0 dB at t = 0) on a time axis
// of axisSeconds: at most one point per pixel column, each the EDC value at
// that column's time (the EDC is sampled every stepSeconds; the last value
// ends the line).
[[nodiscard]] std::vector<juce::Point<float>> edcPoints (const std::vector<float>& edcDb, double stepSeconds, double axisSeconds,
                                                         juce::Rectangle<float> area, double rangeDb);

// The 1/3-octave spectrum as points, frequencies on a log axis from minHz to
// maxHz (bands outside are left out).
[[nodiscard]] std::vector<juce::Point<float>> spectrumPoints (const std::vector<double>& frequenciesHz, const std::vector<double>& levelsDb,
                                                              double minHz, double maxHz, double topDb, double rangeDb, juce::Rectangle<float> area);

[[nodiscard]] juce::Path pathThrough (const std::vector<juce::Point<float>>& points);

// ---- The band table ----

// A value of the table: its text, a mark after it ("T20"), and the
// explanation shown as a tooltip.
struct CellText
{
    juce::String text;
    juce::String mark;
    juce::String tooltip;
    bool measured = false;
};

// "125", "250", ..., "1k", ..., "16k".
[[nodiscard]] juce::String bandLabel (std::size_t band);

// RT60: T30, else T20 with the mark "T20", else "—" with the reason.
[[nodiscard]] CellText rt60Cell (const BandDecay& decay, std::size_t band);
[[nodiscard]] CellText edtCell (const BandDecay& decay, std::size_t band);
[[nodiscard]] CellText c80Cell (const BandDecay& decay, std::size_t band);
[[nodiscard]] CellText directToReverberantCell (const std::optional<double>& db, std::size_t band);
// The Sabine and Eyring estimates, marked as a reference.
[[nodiscard]] CellText referenceCell (double seconds, bool sabine, std::size_t band);

// The broadband values.
[[nodiscard]] CellText broadbandC80Cell (const std::optional<double>& db);
[[nodiscard]] CellText broadbandDirectToReverberantCell (const std::optional<double>& db);
[[nodiscard]] CellText firstReflectionCell (const std::optional<double>& seconds);

// The note always shown under the RT60 chart (risk 18,
// docs/known-limitations.md 2.4).
[[nodiscard]] juce::String rt60Note();

} // namespace spatial::plugin
