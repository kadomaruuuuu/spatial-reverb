#include "spatial/Hrtf.h"

#include "spatial/Fft.h"
#include "spatial/LateReverb.h"
#include "spatial/ReflectionRenderer.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <complex>
#include <limits>
#include <numbers>

namespace spatial
{

namespace
{
constexpr double degreesToRadians = std::numbers::pi / 180.0;
// Two angles in degrees count as the same within this tolerance.
constexpr double angleToleranceDegrees = 1e-6;
constexpr std::size_t ears = 2;

double wrappedDifferenceDegrees (double a, double b) noexcept
{
    auto difference = std::fmod (a - b, 360.0);
    if (difference > 180.0)
        difference -= 360.0;
    else if (difference <= -180.0)
        difference += 360.0;
    return difference;
}

bool isPole (const HrirDirection& direction) noexcept
{
    return std::abs (direction.elevationDegrees) > 90.0 - angleToleranceDegrees;
}

// The index of the direction (-az, el) for every direction, or empty if one
// is missing or not unique. At a pole the azimuth does not matter.
std::optional<std::vector<std::size_t>> mirrorIndices (const std::vector<HrirDirection>& directions)
{
    std::vector<std::size_t> mirror (directions.size());
    for (std::size_t d = 0; d < directions.size(); ++d)
    {
        std::size_t matches = 0;
        for (std::size_t m = 0; m < directions.size(); ++m)
        {
            if (std::abs (directions[m].elevationDegrees - directions[d].elevationDegrees) > angleToleranceDegrees)
                continue;
            if (! isPole (directions[d]) && std::abs (wrappedDifferenceDegrees (directions[m].azimuthDegrees, -directions[d].azimuthDegrees)) > angleToleranceDegrees)
                continue;
            mirror[d] = m;
            ++matches;
        }
        if (matches != 1)
            return std::nullopt;
    }
    return mirror;
}

// The solid angle of every direction (step 2 of equaliseHrtf).
std::vector<double> solidAngles (const std::vector<HrirDirection>& directions)
{
    std::vector<double> elevations;
    for (const auto& direction : directions)
        if (std::none_of (elevations.begin(), elevations.end(), [&] (double e) { return std::abs (e - direction.elevationDegrees) <= angleToleranceDegrees; }))
            elevations.push_back (direction.elevationDegrees);
    std::sort (elevations.begin(), elevations.end());

    const auto ringOf = [&] (double elevation) {
        return static_cast<std::size_t> (std::find_if (elevations.begin(), elevations.end(),
                                                       [&] (double e) { return std::abs (e - elevation) <= angleToleranceDegrees; })
                                         - elevations.begin());
    };

    const auto rings = elevations.size();
    std::vector<std::size_t> countPerRing (rings, 0);
    for (const auto& direction : directions)
        ++countPerRing[ringOf (direction.elevationDegrees)];

    std::vector<double> ringSolidAngle (rings);
    for (std::size_t ring = 0; ring < rings; ++ring)
    {
        double lower = -90.0;
        double upper = 90.0;
        if (rings > 1)
        {
            lower = ring > 0 ? 0.5 * (elevations[ring - 1] + elevations[ring]) : elevations[0] - 0.5 * (elevations[1] - elevations[0]);
            upper = ring + 1 < rings ? 0.5 * (elevations[ring] + elevations[ring + 1])
                                     : elevations[rings - 1] + 0.5 * (elevations[rings - 1] - elevations[rings - 2]);
        }
        lower = std::max (lower, -90.0);
        upper = std::min (upper, 90.0);
        ringSolidAngle[ring] = 2.0 * std::numbers::pi * (std::sin (upper * degreesToRadians) - std::sin (lower * degreesToRadians));
    }

    std::vector<double> weights (directions.size());
    for (std::size_t d = 0; d < directions.size(); ++d)
    {
        const auto ring = ringOf (directions[d].elevationDegrees);
        weights[d] = ringSolidAngle[ring] / static_cast<double> (countPerRing[ring]);
    }
    return weights;
}

std::size_t onsetIndex (std::span<const double> ir) noexcept
{
    double peak = 0.0;
    for (const auto value : ir)
        peak = std::max (peak, std::abs (value));
    for (std::size_t n = 0; n < ir.size(); ++n)
        if (std::abs (ir[n]) > HrtfPreparation::onsetThreshold * peak)
            return n;
    return 0;
}

Fft makeFft (std::size_t size)
{
    return Fft (static_cast<unsigned> (std::countr_zero (size)));
}

// The minimum-phase equaliser of the diffuse-field power spectrum P(k),
// k = 0..N/2 (step 3 of equaliseHrtf).
std::vector<double> diffuseFieldEqualiser (const std::vector<double>& power, double sampleRateHz, std::size_t fftSize)
{
    const auto half = fftSize / 2;
    const auto binHz = sampleRateHz / static_cast<double> (fftSize);

    // Smoothing in power over +-smoothingOctaves / 2 around every bin.
    std::vector<double> prefix (half + 2, 0.0);
    for (std::size_t k = 0; k <= half; ++k)
        prefix[k + 1] = prefix[k] + power[k];
    const auto edge = std::exp2 (0.5 * HrtfPreparation::smoothingOctaves);
    std::vector<double> smoothed (half + 1);
    smoothed[0] = power[0];
    for (std::size_t k = 1; k <= half; ++k)
    {
        const auto first = static_cast<std::size_t> (std::ceil (static_cast<double> (k) / edge));
        const auto last = std::min (half, static_cast<std::size_t> (std::floor (static_cast<double> (k) * edge)));
        smoothed[k] = (prefix[last + 1] - prefix[first]) / static_cast<double> (last + 1 - first);
    }

    // Flat below and above the limits: the first bins at or above them.
    const auto firstAtOrAbove = [&] (double frequencyHz) {
        std::size_t k = 0;
        while (k < half && static_cast<double> (k) * binHz < frequencyHz)
            ++k;
        return k;
    };
    const auto low = firstAtOrAbove (HrtfPreparation::flatBelowHz);
    const auto high = firstAtOrAbove (HrtfPreparation::flatAboveHz);
    for (std::size_t k = 0; k < low; ++k)
        smoothed[k] = smoothed[low];
    for (std::size_t k = high + 1; k <= half; ++k)
        smoothed[k] = smoothed[high];

    // log |E(f)| of the inverse, then the minimum phase by the real cepstrum
    // (as in ReflectionFilterDesigner, acoustic-model.md 5.2).
    const auto fft = makeFft (fftSize);
    std::vector<std::complex<double>> work (fftSize);
    for (std::size_t k = 0; k <= half; ++k)
    {
        const auto gainDb = std::clamp (-10.0 * std::log10 (smoothed[k]), -HrtfPreparation::maxGainDb, HrtfPreparation::maxGainDb);
        const auto logMagnitude = gainDb * std::numbers::ln10 / 20.0;
        work[k] = logMagnitude;
        if (k > 0 && k < half)
            work[fftSize - k] = logMagnitude;
    }
    fft.inverse (work);
    std::vector<std::complex<double>> folded (fftSize, 0.0);
    folded[0] = work[0].real();
    for (std::size_t n = 1; n < half; ++n)
        folded[n] = 2.0 * work[n].real();
    folded[half] = work[half].real();
    fft.forward (folded);
    for (auto& value : folded)
        value = std::exp (value);
    fft.inverse (folded);

    std::vector<double> equaliser (HrtfPreparation::equaliserTaps);
    for (std::size_t n = 0; n < equaliser.size(); ++n)
        equaliser[n] = folded[n].real();
    const auto fadeStart = equaliser.size() - HrtfPreparation::equaliserFadeTaps;
    for (std::size_t i = 0; i < HrtfPreparation::equaliserFadeTaps; ++i)
        equaliser[fadeStart + i] *= 0.5 * (1.0 + std::cos (std::numbers::pi * static_cast<double> (i) / static_cast<double> (HrtfPreparation::equaliserFadeTaps)));
    return equaliser;
}

// rho_b: the band-weighted mean of the diffuse-field coherence
// Re{sum_d w L R*} / sqrt(sum_d w |L|^2 sum_d w |R|^2) (step 5).
SimulationBands diffuseCoherence (const BinauralHrtf& hrtf)
{
    const auto fftSize = std::max (HrtfPreparation::coherenceFftSize, nextPowerOfTwo (hrtf.taps()));
    const auto half = fftSize / 2;
    const auto fft = makeFft (fftSize);
    std::vector<std::complex<double>> cross (half + 1, 0.0);
    std::vector<double> powerLeft (half + 1, 0.0);
    std::vector<double> powerRight (half + 1, 0.0);
    std::vector<std::complex<double>> packed (fftSize);
    for (std::size_t d = 0; d < hrtf.directionCount(); ++d)
    {
        std::fill (packed.begin(), packed.end(), std::complex<double> {});
        const auto left = hrtf.left (d);
        const auto right = hrtf.right (d);
        for (std::size_t t = 0; t < hrtf.taps(); ++t)
            packed[t] = { left[t], right[t] };
        fft.forward (packed);
        const auto w = hrtf.solidAngle (d);
        for (std::size_t k = 0; k <= half; ++k)
        {
            // Two real signals in one FFT: L = (Z[k] + Z*[N-k]) / 2, R = (Z[k] - Z*[N-k]) / 2j.
            const auto mirrored = std::conj (packed[(fftSize - k) % fftSize]);
            const auto l = 0.5 * (packed[k] + mirrored);
            const auto r = std::complex<double> { 0.0, -0.5 } * (packed[k] - mirrored);
            cross[k] += w * l * std::conj (r);
            powerLeft[k] += w * std::norm (l);
            powerRight[k] += w * std::norm (r);
        }
    }

    SimulationBands rho {};
    SimulationBands sum {};
    for (std::size_t k = 1; k <= half; ++k)
    {
        const auto denominator = std::sqrt (powerLeft[k] * powerRight[k]);
        if (! (denominator > 0.0))
            continue;
        const auto gamma = cross[k].real() / denominator;
        const auto bandWeights = lateReverbBandWeights (static_cast<double> (k) * hrtf.measurementSampleRateHz() / static_cast<double> (fftSize));
        for (std::size_t band = 0; band < simulationBandCount; ++band)
        {
            rho[band] += bandWeights[band] * bandWeights[band] * gamma;
            sum[band] += bandWeights[band] * bandWeights[band];
        }
    }
    for (std::size_t band = 0; band < simulationBandCount; ++band)
        rho[band] = sum[band] > 0.0 ? std::clamp (rho[band] / sum[band], 0.0, 1.0) : 0.0;
    return rho;
}

double besselI0 (double x) noexcept
{
    double sum = 1.0;
    double term = 1.0;
    const auto quarterSquare = 0.25 * x * x;
    for (int k = 1; k < 500; ++k)
    {
        term *= quarterSquare / (static_cast<double> (k) * static_cast<double> (k));
        sum += term;
        if (term < 1e-17 * sum)
            break;
    }
    return sum;
}
} // namespace

Vec3 hrirDirectionVector (const HrirDirection& direction) noexcept
{
    const auto azimuth = direction.azimuthDegrees * degreesToRadians;
    const auto elevation = direction.elevationDegrees * degreesToRadians;
    return { std::cos (elevation) * std::cos (azimuth), std::cos (elevation) * std::sin (azimuth), std::sin (elevation) };
}

Vec3 toListenerFrame (const Vec3& direction, const Orientation& orientation) noexcept
{
    const auto forward = forwardDirection (orientation);
    const auto left = leftDirection (orientation);
    const auto up = cross (forward, left);
    return { dot (direction, forward), dot (direction, left), dot (direction, up) };
}

std::span<const double> BinauralHrtf::left (std::size_t index) const
{
    return std::span<const double> (samples).subspan ((index * ears) * tapCount, tapCount);
}

std::span<const double> BinauralHrtf::right (std::size_t index) const
{
    return std::span<const double> (samples).subspan ((index * ears + 1) * tapCount, tapCount);
}

std::size_t BinauralHrtf::nearestDirection (const Vec3& listenerFrameDirection) const noexcept
{
    std::size_t best = 0;
    auto bestDot = -std::numeric_limits<double>::infinity();
    for (std::size_t d = 0; d < vectors.size(); ++d)
    {
        const auto value = dot (vectors[d], listenerFrameDirection);
        if (value > bestDot)
        {
            bestDot = value;
            best = d;
        }
    }
    return best;
}

std::optional<BinauralHrtf> equaliseHrtf (const HrirMeasurement& measurement)
{
    const auto directionCount = measurement.directions.size();
    const auto taps = measurement.taps;
    if (directionCount == 0 || taps == 0 || ! std::isfinite (measurement.sampleRateHz) || ! (measurement.sampleRateHz > 0.0)
        || measurement.samples.size() != directionCount * ears * taps)
        return std::nullopt;
    if (! std::all_of (measurement.samples.begin(), measurement.samples.end(), [] (double value) { return std::isfinite (value); }))
        return std::nullopt;
    for (const auto& direction : measurement.directions)
        if (! std::isfinite (direction.azimuthDegrees) || ! std::isfinite (direction.distanceM) || ! (std::abs (direction.elevationDegrees) <= 90.0))
            return std::nullopt;

    const auto mirror = mirrorIndices (measurement.directions);
    if (! mirror)
        return std::nullopt;

    // 1. Symmetric head from the left ear.
    std::vector<double> symmetric (directionCount * ears * taps);
    for (std::size_t d = 0; d < directionCount; ++d)
    {
        const auto* leftOfDirection = measurement.samples.data() + (d * ears) * taps;
        const auto* leftOfMirror = measurement.samples.data() + ((*mirror)[d] * ears) * taps;
        std::copy (leftOfDirection, leftOfDirection + taps, symmetric.begin() + static_cast<std::ptrdiff_t> ((d * ears) * taps));
        std::copy (leftOfMirror, leftOfMirror + taps, symmetric.begin() + static_cast<std::ptrdiff_t> ((d * ears + 1) * taps));
    }
    for (std::size_t i = 0; i < directionCount * ears; ++i)
    {
        const std::span<const double> ir (symmetric.data() + i * taps, taps);
        if (std::all_of (ir.begin(), ir.end(), [] (double value) { return value == 0.0; }))
            return std::nullopt;
    }

    // 2. Solid angles.
    const auto weights = solidAngles (measurement.directions);
    double totalWeight = 0.0;
    for (const auto w : weights)
        totalWeight += w;

    // 3. The diffuse-field power spectrum and its equaliser.
    const auto fftSize = std::max (HrtfPreparation::equalisationFftSize, nextPowerOfTwo (taps));
    const auto half = fftSize / 2;
    std::vector<double> power (half + 1, 0.0);
    {
        const auto fft = makeFft (fftSize);
        std::vector<std::complex<double>> packed (fftSize);
        for (std::size_t d = 0; d < directionCount; ++d)
        {
            std::fill (packed.begin(), packed.end(), std::complex<double> {});
            for (std::size_t t = 0; t < taps; ++t)
                packed[t] = { symmetric[(d * ears) * taps + t], symmetric[(d * ears + 1) * taps + t] };
            fft.forward (packed);
            for (std::size_t k = 0; k <= half; ++k)
            {
                const auto mirrored = std::conj (packed[(fftSize - k) % fftSize]);
                const auto l = 0.5 * (packed[k] + mirrored);
                const auto r = std::complex<double> { 0.0, -0.5 } * (packed[k] - mirrored);
                power[k] += weights[d] * 0.5 * (std::norm (l) + std::norm (r));
            }
        }
        for (auto& value : power)
            value /= totalWeight;
    }
    const auto equaliser = diffuseFieldEqualiser (power, measurement.sampleRateHz, fftSize);

    // 4. Equalise, remove the common delay, cut and fade.
    std::size_t earliestOnset = taps;
    for (std::size_t i = 0; i < directionCount * ears; ++i)
        earliestOnset = std::min (earliestOnset, onsetIndex (std::span<const double> (symmetric.data() + i * taps, taps)));
    const auto delay = earliestOnset > HrtfPreparation::onsetMarginTaps ? earliestOnset - HrtfPreparation::onsetMarginTaps : std::size_t { 0 };

    BinauralHrtf hrtf;
    hrtf.rate = measurement.sampleRateHz;
    hrtf.measurementRate = measurement.sampleRateHz;
    hrtf.tapCount = HrtfPreparation::outputTaps;
    hrtf.removedDelay = delay;
    hrtf.measured = measurement.directions;
    hrtf.weights = weights;
    hrtf.vectors.reserve (directionCount);
    for (const auto& direction : measurement.directions)
        hrtf.vectors.push_back (hrirDirectionVector (direction));
    hrtf.samples.assign (directionCount * ears * hrtf.tapCount, 0.0);

    const auto convolutionSize = nextPowerOfTwo (taps + equaliser.size() - 1);
    const auto convolution = makeFft (convolutionSize);
    std::vector<std::complex<double>> equaliserSpectrum (convolutionSize);
    for (std::size_t n = 0; n < equaliser.size(); ++n)
        equaliserSpectrum[n] = equaliser[n];
    convolution.forward (equaliserSpectrum);

    const auto fadeStart = hrtf.tapCount - HrtfPreparation::outputFadeTaps;
    const auto convolvedLength = taps + equaliser.size() - 1;
    std::vector<std::complex<double>> packed (convolutionSize);
    for (std::size_t d = 0; d < directionCount; ++d)
    {
        // Both ears in one FFT: the equaliser is real, so the real part stays
        // the left ear and the imaginary part the right one.
        std::fill (packed.begin(), packed.end(), std::complex<double> {});
        for (std::size_t t = 0; t < taps; ++t)
            packed[t] = { symmetric[(d * ears) * taps + t], symmetric[(d * ears + 1) * taps + t] };
        convolution.forward (packed);
        for (std::size_t k = 0; k < convolutionSize; ++k)
            packed[k] *= equaliserSpectrum[k];
        convolution.inverse (packed);

        for (std::size_t t = 0; t < hrtf.tapCount && delay + t < convolvedLength; ++t)
        {
            auto fade = 1.0;
            if (t >= fadeStart)
                fade = 0.5 * (1.0 + std::cos (std::numbers::pi * static_cast<double> (t - fadeStart) / static_cast<double> (HrtfPreparation::outputFadeTaps)));
            hrtf.samples[(d * ears) * hrtf.tapCount + t] = fade * packed[delay + t].real();
            hrtf.samples[(d * ears + 1) * hrtf.tapCount + t] = fade * packed[delay + t].imag();
        }
    }

    // 5. The coherence of the equalised set.
    hrtf.coherence = diffuseCoherence (hrtf);
    return hrtf;
}

BinauralHrtf resampleHrtf (const BinauralHrtf& hrtf, double sampleRateHz)
{
    const auto newRate = clampSampleRate (sampleRateHz);
    if (newRate == hrtf.rate || hrtf.tapCount == 0)
        return hrtf;

    const auto ratio = newRate / hrtf.rate;
    const auto scale = std::min (1.0, ratio); // the cut-off as a fraction of the old Nyquist frequency
    const auto halfWidth = HrtfPreparation::resamplerHalfWidthPeriods / scale; // in old taps
    const auto leadIn = static_cast<double> (hrtf.leadTapCount);
    const auto leadOut = static_cast<std::size_t> (std::ceil ((halfWidth + leadIn) * ratio - 1e-9));
    const auto bodyOut = static_cast<std::size_t> (std::ceil (static_cast<double> (hrtf.tapCount - hrtf.leadTapCount) * ratio - 1e-9));
    const auto newTaps = leadOut + bodyOut;
    const auto kaiserNorm = besselI0 (HrtfPreparation::resamplerKaiserBeta);

    // The kernel of every new tap j (at the old tap position x, both counted
    // from the first stored tap) is the same for every HRIR: compute it once.
    struct Kernel
    {
        std::size_t first = 0;
        std::vector<double> weights;
    };
    std::vector<Kernel> kernels (newTaps);
    for (std::size_t j = 0; j < newTaps; ++j)
    {
        const auto x = (static_cast<double> (j) - static_cast<double> (leadOut)) / ratio + leadIn;
        const auto first = static_cast<std::ptrdiff_t> (std::max (0.0, std::ceil (x - halfWidth)));
        const auto last = std::min (static_cast<std::ptrdiff_t> (hrtf.tapCount) - 1, static_cast<std::ptrdiff_t> (std::floor (x + halfWidth)));
        auto& kernel = kernels[j];
        kernel.first = static_cast<std::size_t> (first);
        for (auto n = first; n <= last; ++n)
        {
            const auto offset = x - static_cast<double> (n);
            const auto u = offset / halfWidth;
            const auto window = std::abs (u) < 1.0 ? besselI0 (HrtfPreparation::resamplerKaiserBeta * std::sqrt (1.0 - u * u)) / kaiserNorm : 0.0;
            const auto argument = std::numbers::pi * scale * offset;
            const auto sinc = argument == 0.0 ? 1.0 : std::sin (argument) / argument;
            // scale * sinc is the low-pass at the cut-off; 1 / ratio keeps the
            // frequency response when the taps get denser or sparser.
            kernel.weights.push_back (scale / ratio * sinc * window);
        }
    }

    BinauralHrtf result = hrtf;
    result.rate = newRate;
    result.tapCount = newTaps;
    result.leadTapCount = leadOut;
    result.samples.assign (hrtf.directionCount() * ears * newTaps, 0.0);
    for (std::size_t ir = 0; ir < hrtf.directionCount() * ears; ++ir)
    {
        const auto* input = hrtf.samples.data() + ir * hrtf.tapCount;
        auto* output = result.samples.data() + ir * newTaps;
        for (std::size_t m = 0; m < newTaps; ++m)
        {
            const auto& kernel = kernels[m];
            double sum = 0.0;
            for (std::size_t j = 0; j < kernel.weights.size(); ++j)
                sum += kernel.weights[j] * input[kernel.first + j];
            output[m] = sum;
        }
    }
    return result;
}

std::optional<BinauralHrtf> prepareBinauralHrtf (const HrirMeasurement& measurement, double sampleRateHz)
{
    auto equalised = equaliseHrtf (measurement);
    if (! equalised)
        return std::nullopt;
    return resampleHrtf (*equalised, sampleRateHz);
}

} // namespace spatial
