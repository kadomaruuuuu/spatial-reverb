#pragma once

// The field of the low band (LF-Step 7c; docs/gui-design.md 14): what the
// room view's 「音場」 layer draws from the slices of the low band's display
// (WaveDisplay::slices), and the choices of the low band's tab (the kind,
// the frequency, the playback and the time), which the processor keeps for
// the session (not saved: the owner's decision, 2026-12-08). It computes no
// field: it reads the slices the simulation recorded.

#include "RoomViewGeometry.h"
#include "SimulationSettings.h"
#include "WaveDisplay.h"

#include <spatial/WaveField.h>

#include <juce_graphics/juce_graphics.h>

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace spatial::plugin
{

class SpatialReverbProcessor;

// The level maps at the frequencies, or the frames in time.
enum class WaveFieldKind
{
    level,
    time
};

struct WaveFieldViewState
{
    WaveFieldKind kind = WaveFieldKind::level;
    // The frequency chosen; 0: the lowest of the display's.
    double frequencyHz = 0.0;
    // The frames play one per tick of the editor's 30 Hz timer, looping.
    bool playing = false;
    std::size_t frame = 0;

    // The frequency compared bit for bit (the warnings forbid == on floating
    // point): a choice changed or not, not a numeric test.
    friend bool operator== (const WaveFieldViewState& a, const WaveFieldViewState& b) noexcept
    {
        return a.kind == b.kind && std::bit_cast<std::uint64_t> (a.frequencyHz) == std::bit_cast<std::uint64_t> (b.frequencyHz)
            && a.playing == b.playing && a.frame == b.frame;
    }
};

// The colours span this far below the highest value without the blocks
// near the source (the owner's decision, 2026-12-08): the levels of the
// three planes at the frequency, the magnitudes of every frame.
inline constexpr double waveFieldLevelSpanDb = 30.0;
inline constexpr double waveFieldTimeSpanDb = 40.0;

// The frequencies of a display's slices that it shows: those up to its
// crossover frequency (WaveDisplay::modeListHighHz, with a relative 1e-9
// allowance), as indexes of slices->request.frequencies. A result kept in
// the cache for a higher f_max has more (WaveImpulseResponseSettings::
// sliceUpperRatio). Empty without slices.
[[nodiscard]] std::vector<std::size_t> waveFieldFrequencyIndexes (const WaveDisplay& display);
// The frequency shown for the one chosen: of those shown, the nearest to it
// on a log axis (the lower of two as near), the lowest for 0. Empty when
// none is shown.
[[nodiscard]] std::optional<std::size_t> waveFieldFrequencyIndex (const WaveDisplay& display, double frequencyHz);
// The frame shown: the state's, the last one beyond them. Empty without
// frames.
[[nodiscard]] std::optional<std::size_t> waveFieldFrameIndex (const WaveDisplay& display, const WaveFieldViewState& state);

// Why the room view does not draw the field (docs/gui-design.md 14.3), in
// the order checked.
enum class WaveFieldAbsence
{
    none,
    // The perspective view: the slices are drawn from the top, the front
    // and the side.
    perspective,
    // A drag of the source or the listener (its requests have no low band).
    dragging,
    // The low band is off in the settings requested.
    lowBandOff,
    // The display was made with another space or other low-frequency
    // settings (sameWaveInputs).
    otherSettings,
    // No display yet (the low band is being computed or waits).
    waiting,
    // The display of the settings has no slices: the low band was not
    // computed (over the budget, cancelled, not computable) or not put in
    // the IR.
    noField
};
[[nodiscard]] WaveFieldAbsence waveFieldAbsence (const WaveDisplay* display, const SimulationSettings& requested, bool dragging, RoomView view);
// The legend's text for it (empty for none).
[[nodiscard]] juce::String waveFieldAbsenceText (WaveFieldAbsence absence, const WaveDisplay* display);

// The plane drawn in a view: top xy, front xz, side yz; none for the
// perspective view.
[[nodiscard]] std::optional<std::size_t> waveFieldSliceIndex (RoomView view) noexcept;

// The colours. Level: fraction 0 (the span's bottom and below) to 1 (the
// top and above), dark to bright. Time: -1 to 1 by the signed intensity,
// cold for negative pressure, warm for positive, the panel's colour at 0.
[[nodiscard]] juce::Colour waveFieldLevelColour (double fraction) noexcept;
[[nodiscard]] juce::Colour waveFieldSignedColour (double signedFraction) noexcept;
// The fraction of a level (dB) within the span below the top, and the
// signed intensity of a pressure within the span below the peak:
// sign(v) clamp((20 log10(|v| / peak) + span) / span, 0, 1).
[[nodiscard]] double waveFieldLevelFraction (double levelDb, double topDb) noexcept;
[[nodiscard]] double waveFieldSignedIntensity (double valuePa, double peakPa) noexcept;

// The image of a plane: one pixel per block, pixel (a, b) block (a, b)
// (b down the image, so that it is drawn turned to the view), for the
// frequency index (level) or the frame (time). Null when the index is out
// of range.
[[nodiscard]] juce::Image waveFieldImage (const WaveFieldSlices& slices, std::size_t sliceIndex, WaveFieldKind kind, std::size_t index);

// The extent of a plane's image in the room: blocks x n x d along each of
// its axes (the last blocks may reach past the room, which clips them).
[[nodiscard]] std::array<double, 2> waveFieldImageExtentM (const WaveFieldSlices& slices, std::size_t sliceIndex, WaveFieldKind kind) noexcept;

// "z = 1.20 m": the plane's position along its normal.
[[nodiscard]] juce::String waveFieldPositionText (const WaveFieldSlice& slice);
// "55.3 Hz（モード (1, 0, 0)）", "63.0 Hz" for a point of the series;
// several coinciding modes: the first and "ほか N 個".
[[nodiscard]] juce::String waveFieldFrequencyText (const WaveFieldSliceFrequency& frequency);
// "12 ms" after the excitation's centre.
[[nodiscard]] juce::String waveFieldTimeText (double seconds);
// The legend's scale: "−12〜18 dB" (the level's span), or the time's.
[[nodiscard]] juce::String waveFieldScaleText (const WaveFieldSlices& slices, WaveFieldKind kind, std::size_t index);

// The editor's tick: the next frame (looping) while the time plays and the
// latest display has frames.
void advanceWaveFieldPlayback (SpatialReverbProcessor& processor);

} // namespace spatial::plugin
