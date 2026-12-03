#pragma once

#include "spatial/FrequencyBands.h"
#include "spatial/Orientation.h"
#include "spatial/Vec3.h"

#include <cstddef>
#include <optional>
#include <span>
#include <vector>

namespace spatial
{

// Head-related impulse responses (HRIR) for the headphone playback
// (docs/acoustic-model.md 5.3).

// A measured direction, as in the spherical SourcePosition of a SOFA file:
// azimuth counter-clockwise from the front (90 degrees is the left),
// elevation upwards from the horizontal plane, both in degrees; the distance
// in metres.
struct HrirDirection
{
    double azimuthDegrees = 0.0;
    double elevationDegrees = 0.0;
    double distanceM = 0.0;
};

// A measured HRIR set as a SOFA file of the convention SimpleFreeFieldHRIR
// holds it.
struct HrirMeasurement
{
    double sampleRateHz = 0.0;
    std::size_t taps = 0;
    std::vector<HrirDirection> directions;
    // Tap t of ear e (0 left, 1 right) of direction d at (d * 2 + e) * taps + t.
    std::vector<double> samples;
};

// The unit vector of a measured direction in the listener's frame (x front,
// y left, z up): (cos el cos az, cos el sin az, sin el).
[[nodiscard]] Vec3 hrirDirectionVector (const HrirDirection& direction) noexcept;

// A direction given in room coordinates in the listener's frame:
// (u . forward, u . left, u . up) with up = forward x left (Orientation.h).
[[nodiscard]] Vec3 toListenerFrame (const Vec3& direction, const Orientation& orientation) noexcept;

// The constants of the preparation (acoustic-model.md 5.3). Tap counts and
// FFT sizes are at the measurement's sample rate.
struct HrtfPreparation
{
    // Diffuse-field equalisation.
    static constexpr std::size_t equalisationFftSize = 4096;
    static constexpr double smoothingOctaves = 1.0 / 3.0;
    static constexpr double flatBelowHz = 50.0;
    static constexpr double flatAboveHz = 18000.0;
    static constexpr double maxGainDb = 20.0;
    static constexpr std::size_t equaliserTaps = 1024;
    static constexpr std::size_t equaliserFadeTaps = 256;
    // Common delay: the earliest onset (the first tap above this fraction of
    // the IR's peak) of all directions and ears, less the margin.
    static constexpr double onsetThreshold = 0.1;
    static constexpr std::size_t onsetMarginTaps = 8;
    static constexpr std::size_t outputTaps = 1024;
    static constexpr std::size_t outputFadeTaps = 128;
    // Interaural coherence.
    static constexpr std::size_t coherenceFftSize = 2048;
    // Sample rate conversion: a Kaiser-windowed sinc reaching this many
    // periods of the lower sample rate to each side.
    static constexpr double resamplerKaiserBeta = 8.0;
    static constexpr double resamplerHalfWidthPeriods = 32.0;
};

// The HRIRs that the IR uses: symmetric, diffuse-field equalised, without
// the common delay, at one sample rate (equaliseHrtf, resampleHrtf).
class BinauralHrtf
{
public:
    [[nodiscard]] double sampleRateHz() const noexcept { return rate; }
    // Taps of every HRIR. Tap t is (t - leadTaps()) / fs after the sound
    // reaches the head (less the removed common delay).
    [[nodiscard]] std::size_t taps() const noexcept { return tapCount; }
    // Taps before that time: 0 at the measurement's sample rate; after
    // resampleHrtf the taps that the resampling filter spreads before it.
    [[nodiscard]] std::size_t leadTaps() const noexcept { return leadTapCount; }
    [[nodiscard]] std::size_t directionCount() const noexcept { return measured.size(); }

    [[nodiscard]] const HrirDirection& measuredDirection (std::size_t index) const { return measured.at (index); }
    // The unit vector of the direction in the listener's frame.
    [[nodiscard]] const Vec3& direction (std::size_t index) const { return vectors.at (index); }
    // The solid angle the direction stands for, in steradians (the weight of
    // the diffuse-field average).
    [[nodiscard]] double solidAngle (std::size_t index) const { return weights.at (index); }

    [[nodiscard]] std::span<const double> left (std::size_t index) const;
    [[nodiscard]] std::span<const double> right (std::size_t index) const;

    // The measured direction nearest to a direction in the listener's frame
    // (the largest dot product; the first one on a tie). No interpolation.
    [[nodiscard]] std::size_t nearestDirection (const Vec3& listenerFrameDirection) const noexcept;

    // rho_b of the late reverberation: the coherence of the two ears in a
    // diffuse field, per band, in 0..1. Computed at the measurement's sample
    // rate and kept by resampleHrtf.
    [[nodiscard]] const SimulationBands& interauralCoherence() const noexcept { return coherence; }

    // The common delay removed from every HRIR, in taps at the measurement's
    // sample rate.
    [[nodiscard]] std::size_t removedDelayTaps() const noexcept { return removedDelay; }
    [[nodiscard]] double measurementSampleRateHz() const noexcept { return measurementRate; }

private:
    friend std::optional<BinauralHrtf> equaliseHrtf (const HrirMeasurement& measurement);
    friend BinauralHrtf resampleHrtf (const BinauralHrtf& hrtf, double sampleRateHz);

    double rate = 0.0;
    double measurementRate = 0.0;
    std::size_t tapCount = 0;
    std::size_t leadTapCount = 0;
    std::size_t removedDelay = 0;
    std::vector<HrirDirection> measured;
    std::vector<Vec3> vectors;
    std::vector<double> weights;
    std::vector<double> samples; // as in HrirMeasurement, with tapCount taps
    SimulationBands coherence {};
};

// The prepared set at the measurement's sample rate (acoustic-model.md 5.3):
// 1. Symmetric head: both ears use the left ear's measurement; the right ear
//    at (az, el) is the left ear at (-az, el).
// 2. Solid angles: the directions of one elevation share a ring reaching
//    half-way to the neighbouring elevations (the lowest and the highest one
//    as far beyond themselves, up to the poles); each gets an equal part of
//    its ring.
// 3. Diffuse-field equalisation: the power spectrum averaged over all
//    directions and both ears with the solid angles (FFT of
//    equalisationFftSize), smoothed over smoothingOctaves around each
//    frequency, held flat below flatBelowHz and above flatAboveHz, inverted
//    and limited to +-maxGainDb, made minimum-phase by the real cepstrum, cut
//    to equaliserTaps and faded over the last equaliserFadeTaps.
// 4. Every HRIR convolved with the equaliser, the common delay removed, cut
//    to outputTaps and faded over the last outputFadeTaps.
// 5. The interaural coherence of the result (coherenceFftSize).
// Empty if the measurement is not usable: no directions, sizes that do not
// match, values that are not finite, an elevation outside -90..90, an IR that
// is all zero, or a direction without its mirror image (-az, el).
[[nodiscard]] std::optional<BinauralHrtf> equaliseHrtf (const HrirMeasurement& measurement);

// The set at another sample rate (clampSampleRate): every HRIR resampled with
// a Kaiser-windowed sinc that cuts at half the lower of the two rates, scaled
// so that the frequency response stays the same. The resampled HRIR reaches
// as far after its time 0 as before (ceil(T * new / old) taps, T the taps
// after time 0) and, as leadTaps(), as far before it as the filter spreads
// the first tap (ceil((h + lead) * new / old) taps, h the filter's half
// width in old taps), so that nothing of the band-limited HRIR is cut off at
// the start. The same rate returns an exact copy. The directions, solid
// angles and the coherence are kept.
[[nodiscard]] BinauralHrtf resampleHrtf (const BinauralHrtf& hrtf, double sampleRateHz);

// equaliseHrtf, then resampleHrtf to the sample rate.
[[nodiscard]] std::optional<BinauralHrtf> prepareBinauralHrtf (const HrirMeasurement& measurement, double sampleRateHz);

} // namespace spatial
