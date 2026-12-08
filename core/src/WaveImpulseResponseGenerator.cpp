#include "spatial/WaveImpulseResponseGenerator.h"

#include "spatial/AcousticExcitation.h"
#include "spatial/FdtdGrid.h"
#include "spatial/Fft.h"
#include "spatial/ReflectionRenderer.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <numbers>

namespace spatial
{
namespace
{
// Modified Bessel function of the first kind, order 0, by its power series.
double besselI0 (double x) noexcept
{
    const auto half = 0.5 * x;
    double sum = 1.0;
    double term = 1.0;
    for (int k = 1; k < 500; ++k)
    {
        const auto factor = half / static_cast<double> (k);
        term *= factor * factor;
        sum += term;
        if (term < 1e-17 * sum)
            break;
    }
    return sum;
}

double sinc (double x) noexcept
{
    if (x == 0.0)
        return 1.0;
    const auto px = std::numbers::pi * x;
    return std::sin (px) / px;
}

bool isPositiveFinite (double value) noexcept
{
    return std::isfinite (value) && value > 0.0;
}

// Extra samples on each side of what the chain is known to reach.
constexpr std::size_t leadAllowanceSamples = 64;

// The order of an FFT of at least size points, or empty above Fft::maxOrder.
std::optional<unsigned> fftOrder (std::size_t size) noexcept
{
    const auto n = nextPowerOfTwo (size);
    const auto order = static_cast<unsigned> (std::countr_zero (n));
    if (order > Fft::maxOrder)
        return std::nullopt;
    return order;
}

double energy (std::span<const double> signal) noexcept
{
    double sum = 0.0;
    for (const auto value : signal)
        sum += value * value;
    return sum;
}

double decibels (double ratio) noexcept
{
    return ratio > 0.0 ? 10.0 * std::log10 (ratio) : -std::numeric_limits<double>::infinity();
}

// Moves each coordinate to at least minDistanceFromFaceM from the faces.
WaveReceiver keepInside (const Vec3& position, const RoomDimensions& room) noexcept
{
    const auto clamp = [] (double value, double upper, bool& moved) noexcept
    {
        const auto low = minDistanceFromFaceM;
        const auto high = upper - minDistanceFromFaceM;
        if (value < low)
        {
            moved = true;
            return low;
        }
        if (value > high)
        {
            moved = true;
            return high;
        }
        return value;
    };
    WaveReceiver receiver;
    receiver.positionM = { clamp (position.x, room.widthM, receiver.clamped), clamp (position.y, room.depthM, receiver.clamped),
                           clamp (position.z, room.heightM, receiver.clamped) };
    return receiver;
}

// The three receivers: the listener, then the points half the ear distance
// to its left and right.
std::array<WaveReceiver, irChannelCount> waveReceivers (const SimulationScene& scene, double earDistanceM) noexcept
{
    const auto& room = scene.room.dimensions();
    const auto centre = scene.listener.positionM;
    const auto offset = scene.listener.left() * (0.5 * (std::isfinite (earDistanceM) ? std::max (0.0, earDistanceM) : 0.0));
    std::array<WaveReceiver, irChannelCount> receivers;
    receivers[channelIndex (IrChannel::mono)] = { centre, false };
    receivers[channelIndex (IrChannel::left)] = keepInside (centre + offset, room);
    receivers[channelIndex (IrChannel::right)] = keepInside (centre - offset, room);
    return receivers;
}
} // namespace

std::vector<double> waveTopWeightTaps (double sampleRateHz, double upperHz)
{
    if (! isPositiveFinite (sampleRateHz) || ! isPositiveFinite (upperHz) || upperHz >= 0.5 * sampleRateHz)
        return {};

    const auto flatUpperHz = WaveTopWeightShape::flatUpperRatio * upperHz;
    const auto transitionHz = upperHz - flatUpperHz;
    const auto attenuationDb = WaveTopWeightShape::kaiserBeta / 0.1102 + 8.7;
    const auto taps = (attenuationDb - 7.95) / (2.285 * 2.0 * std::numbers::pi * transitionHz / sampleRateHz);
    const auto halfSamples = std::ceil (0.5 * taps);
    // The same guard as the excitation pulse: checked as a double first.
    if (! (halfSamples >= 1.0 && halfSamples <= static_cast<double> (LowPassPulseShape::maxHalfWidthSamples)))
        return {};
    const auto half = static_cast<std::size_t> (halfSamples);

    const auto cutoff = 2.0 * (0.5 * (flatUpperHz + upperHz)) / sampleRateHz;
    const auto windowScale = 1.0 / besselI0 (WaveTopWeightShape::kaiserBeta);
    std::vector<double> weights (2 * half + 1);
    for (std::size_t n = 0; n < weights.size(); ++n)
    {
        const auto offset = static_cast<double> (n) - static_cast<double> (half);
        const auto ratio = offset / static_cast<double> (half);
        const auto window = besselI0 (WaveTopWeightShape::kaiserBeta * std::sqrt (std::max (0.0, 1.0 - ratio * ratio))) * windowScale;
        weights[n] = cutoff * sinc (cutoff * offset) * window;
    }
    return weights;
}

namespace
{
// The coefficients of W_hp (waveHighPassResponse).
struct HighPassCoefficients
{
    double b0 = 0.0;
    double a1 = 0.0;
    double a2 = 0.0;

    HighPassCoefficients (double sampleRateHz, double lowerHz) noexcept
    {
        const auto k = std::tan (std::numbers::pi * lowerHz / sampleRateHz);
        const auto root2 = std::numbers::sqrt2;
        b0 = 1.0 / (1.0 + root2 * k + k * k);
        a1 = 2.0 * (k * k - 1.0) * b0;
        a2 = (1.0 - root2 * k + k * k) * b0;
    }

    [[nodiscard]] std::complex<double> denominator (std::complex<double> zInverse) const noexcept
    {
        return 1.0 + a1 * zInverse + a2 * zInverse * zInverse;
    }
};

std::complex<double> unitDelay (double frequencyHz, double sampleRateHz) noexcept
{
    return std::polar (1.0, -2.0 * std::numbers::pi * frequencyHz / sampleRateHz);
}

// L with S = (1 - z^-1)^2 L, or empty when the excitation's two running sums
// do not both end at 0 (to 1e-9 of their largest magnitude).
std::vector<double> summedTwiceIfDoubleZero (std::span<const double> excitation)
{
    std::vector<double> twice (excitation.size());
    double once = 0.0;
    double sum = 0.0;
    double largestOnce = 0.0;
    double largestTwice = 0.0;
    for (std::size_t n = 0; n < excitation.size(); ++n)
    {
        once += excitation[n];
        sum += once;
        twice[n] = sum;
        largestOnce = std::max (largestOnce, std::abs (once));
        largestTwice = std::max (largestTwice, std::abs (sum));
    }
    if (! (std::abs (once) <= 1e-9 * largestOnce && std::abs (sum) <= 1e-9 * largestTwice && largestTwice > 0.0))
        return {};
    return twice;
}
} // namespace

std::complex<double> waveHighPassResponse (double frequencyHz, double sampleRateHz, double lowerHz) noexcept
{
    const HighPassCoefficients coefficients (sampleRateHz, lowerHz);
    const auto zInverse = unitDelay (frequencyHz, sampleRateHz);
    const auto difference = 1.0 - zInverse;
    return coefficients.b0 * difference * difference / coefficients.denominator (zInverse);
}

WaveExcitationRemoval::WaveExcitationRemoval (std::span<const double> excitation, double sampleRateHz, const WaveBand& band, WaveLowEdge lowEdge)
    : rate (sampleRateHz), edges (band), low (lowEdge), excitationSamples (excitation.begin(), excitation.end())
{
    if (excitationSamples.empty() || ! isPositiveFinite (band.lowerHz) || ! (band.lowerHz < band.upperHz))
        return;
    auto taps = waveTopWeightTaps (sampleRateHz, band.upperHz);
    if (taps.empty())
        return;
    const auto tailSeconds = 10.0 / band.lowerHz;
    const auto tailCount = std::ceil (tailSeconds * sampleRateHz);
    if (! (tailCount <= static_cast<double> (std::size_t { 1 } << Fft::maxOrder)))
        return;
    topTaps = std::move (taps);
    summedTwice = summedTwiceIfDoubleZero (excitationSamples);
    lead = excitationSamples.size() + topHalfLength() + leadAllowanceSamples;
    tail = static_cast<std::size_t> (tailCount);
}

std::vector<std::complex<double>> WaveExcitationRemoval::transform (std::span<const double> signal) const
{
    if (! valid())
        return {};
    const auto order = fftOrder (std::max ({ signal.size(), excitationSamples.size(), topTaps.size() }) + lead + tail);
    if (! order)
        return {};
    const Fft fft (*order);
    const auto n = fft.size();

    std::vector<std::complex<double>> spectrum (n);
    std::copy (signal.begin(), signal.end(), spectrum.begin());
    // S, or L when the excitation has a double zero at 0 Hz.
    const auto factored = ! summedTwice.empty();
    const auto& divisorSamples = factored ? summedTwice : excitationSamples;
    std::vector<std::complex<double>> divisor (n);
    std::copy (divisorSamples.begin(), divisorSamples.end(), divisor.begin());
    // W_top with its centre at sample 0: a real spectrum.
    std::vector<std::complex<double>> top (n);
    const auto half = topHalfLength();
    top[0] = topTaps[half];
    for (std::size_t i = 1; i <= half; ++i)
    {
        top[i] = topTaps[half + i];
        top[n - i] = topTaps[half - i];
    }
    fft.forward (spectrum);
    fft.forward (divisor);
    fft.forward (top);

    const HighPassCoefficients coefficients (rate, edges.lowerHz);
    std::vector<std::complex<double>> result (n);
    for (std::size_t k = 0; k < n / 2; ++k)
    {
        const auto frequency = static_cast<double> (k) * rate / static_cast<double> (n);
        if (frequency > edges.upperHz)
            break;
        if (std::abs (divisor[k]) == 0.0)
            continue;
        const auto zInverse = unitDelay (frequency, rate);
        // W_low / S times the divisor's spectrum (S or L).
        std::complex<double> weight { 1.0, 0.0 };
        if (factored)
        {
            if (low == WaveLowEdge::causalHighPass)
                weight = coefficients.b0 / coefficients.denominator (zInverse);
            else if (low == WaveLowEdge::zeroPhaseHighPass)
                weight = -coefficients.b0 / (zInverse * std::abs (coefficients.denominator (zInverse)));
            else
            {
                if (k == 0)
                    continue;
                const auto difference = 1.0 - zInverse;
                weight = 1.0 / (difference * difference);
            }
        }
        else
        {
            if (k == 0)
                continue;
            if (low == WaveLowEdge::causalHighPass)
                weight = waveHighPassResponse (frequency, rate, edges.lowerHz);
            else if (low == WaveLowEdge::zeroPhaseHighPass)
                weight = std::abs (waveHighPassResponse (frequency, rate, edges.lowerHz));
        }
        const auto value = spectrum[k] * top[k].real() * weight / divisor[k];
        if (k == 0)
            result[0] = value.real();
        else
        {
            result[k] = value;
            result[n - k] = std::conj (value);
        }
    }
    fft.inverse (result);
    return result;
}

std::vector<double> WaveExcitationRemoval::process (std::span<const double> signal, std::size_t outputSamples) const
{
    const auto circle = transform (signal);
    if (circle.empty())
        return {};
    const auto n = circle.size();
    std::vector<double> output (std::min (outputSamples, n));
    for (std::size_t i = 0; i < output.size(); ++i)
        output[i] = circle[(i + n - lead % n) % n].real();
    return output;
}

double WaveExcitationRemoval::processedEnergy (std::span<const double> signal) const
{
    double sum = 0.0;
    for (const auto& value : transform (signal))
        sum += value.real() * value.real();
    return sum;
}

BandLimitedInterpolator::BandLimitedInterpolator (std::size_t halfWidth, double kaiserBeta)
    : width (std::max<std::size_t> (1, halfWidth))
{
    const auto beta = std::isfinite (kaiserBeta) ? std::max (0.0, kaiserBeta) : defaultKaiserBeta;
    const auto scale = 1.0 / besselI0 (beta);
    table.resize (width * tableResolution + 2, 0.0);
    for (std::size_t i = 0; i <= width * tableResolution; ++i)
    {
        const auto x = static_cast<double> (i) / static_cast<double> (tableResolution);
        const auto ratio = x / static_cast<double> (width);
        table[i] = sinc (x) * besselI0 (beta * std::sqrt (std::max (0.0, 1.0 - ratio * ratio))) * scale;
    }
    // k(Q) = 0: the window is 0 at its edge only in the limit; the kernel
    // is cut there.
    table[width * tableResolution] = 0.0;
}

double BandLimitedInterpolator::kernel (double x) const noexcept
{
    const auto position = std::abs (x) * static_cast<double> (tableResolution);
    const auto index = static_cast<std::size_t> (position);
    if (index >= width * tableResolution)
        return 0.0;
    const auto fraction = position - static_cast<double> (index);
    return table[index] + fraction * (table[index + 1] - table[index]);
}

double BandLimitedInterpolator::at (std::span<const double> signal, double positionSamples) const noexcept
{
    if (! std::isfinite (positionSamples))
        return 0.0;
    const auto base = std::floor (positionSamples);
    const auto fraction = positionSamples - base;
    const auto q = static_cast<double> (width);
    double sum = 0.0;
    for (double offset = 1.0 - q; offset <= q; offset += 1.0)
    {
        const auto index = base + offset;
        if (index < 0.0 || index >= static_cast<double> (signal.size()))
            continue;
        sum += signal[static_cast<std::size_t> (index)] * kernel (fraction - offset);
    }
    return sum;
}

namespace
{
// Step 5: t_wet = j / fs_host, at internal position
// lead + (j / fs_host + d_direct / c) fs, times fs / fs_host, for
// j = firstSample .. firstSample + count - 1. The interpolated series is the
// band-limited signal whose samples at fs are the result of step 4; its
// samples at fs_host have fs_host / fs times that discrete-time Fourier
// transform (acoustic-model.md 8.11). Positions the series does not reach
// give 0.
std::vector<double> alignToHostRate (std::span<const double> processed, double internalRateHz, std::size_t leadSamples, double originSeconds,
                                     double hostRateHz, const BandLimitedInterpolator& interpolator, std::ptrdiff_t firstSample, std::size_t count)
{
    const auto rateScale = internalRateHz / hostRateHz;
    const auto lead = static_cast<double> (leadSamples);
    std::vector<double> samples (count);
    for (std::size_t k = 0; k < count; ++k)
    {
        const auto j = firstSample + static_cast<std::ptrdiff_t> (k);
        samples[k] = rateScale * interpolator.at (processed, lead + (static_cast<double> (j) / hostRateHz + originSeconds) * internalRateHz);
    }
    return samples;
}
} // namespace

bool waveBandFitsSampleRate (double maximumFrequencyHz, double sampleRateHz) noexcept
{
    return isPositiveFinite (maximumFrequencyHz) && maximumFrequencyHz <= 0.5 * clampSampleRate (sampleRateHz);
}

std::optional<WaveFieldRequest> makeWaveFieldRequest (const SimulationScene& scene, const WaveImpulseResponseSettings& settings)
{
    if (! satisfiesPositionConstraints (scene) || ! waveBandFitsSampleRate (settings.maximumFrequencyHz, settings.sampleRateHz))
        return std::nullopt;

    WaveFieldRequest request;
    request.room = scene.room.dimensions();
    for (const auto face : allFaces)
        request.materials[faceIndex (face)] = scene.room.material (face);
    request.speedOfSoundMetresPerSecond = scene.medium.speedOfSound();
    request.sourcePositionM = scene.source.positionM;
    for (const auto& receiver : waveReceivers (scene, settings.earDistanceM))
        request.receiverPositionsM.push_back (receiver.positionM);
    request.maximumFrequencyHz = settings.maximumFrequencyHz;
    request.pointsPerWavelength = settings.pointsPerWavelength;
    request.freeFieldReference = true;
    request.freeFieldTailMultiple = 1.0;
    request.threadCount = settings.threadCount;
    request.budget = settings.budget;

    const auto grid = FdtdGrid::create (request.room, request.speedOfSoundMetresPerSecond, { request.maximumFrequencyHz, request.pointsPerWavelength });
    if (! grid)
        return std::nullopt;
    const auto taps = waveTopWeightTaps (grid->sampleRateHz(), request.maximumFrequencyHz);
    if (taps.empty())
        return std::nullopt;
    const auto marginSamples = static_cast<double> (taps.size() / 2 + BandLimitedInterpolator::defaultHalfWidth + leadAllowanceSamples);
    request.durationSeconds = wetTimeFrame (scene, settings.lengthSeconds).lengthSeconds + marginSamples / grid->sampleRateHz();
    if (settings.recordSlices)
    {
        WaveFieldSliceRequest slices;
        slices.throughM = scene.listener.positionM;
        slices.frequencies = waveFieldSliceFrequencies (request.room, request.speedOfSoundMetresPerSecond,
                                                        settings.maximumFrequencyHz * WaveImpulseResponseSettings::sliceUpperRatio);
        request.slices = std::move (slices);
    }
    return request;
}

WaveImpulseResponse buildWaveImpulseResponse (const SimulationScene& scene, const WaveImpulseResponseSettings& settings,
                                              const WaveFieldRequest& request, const WaveFieldResult& result)
{
    WaveImpulseResponse response;
    if (! result.completed || request.receiverPositionsM.size() != irChannelCount || result.receiverSignals.size() != irChannelCount
        || result.freeFieldSignals.size() != irChannelCount || ! waveBandFitsSampleRate (result.validBandUpperHz, settings.sampleRateHz))
        return response;

    const auto fs = result.sampleRateHz;
    const WaveBand band { settings.lowerEdgeHz, WaveTopWeightShape::flatUpperRatio * result.validBandUpperHz, result.validBandUpperHz };
    const WaveExcitationRemoval removal (result.excitation, fs, band);
    if (! removal.valid())
        return response;

    const auto hostRate = clampSampleRate (settings.sampleRateHz);
    const auto frame = wetTimeFrame (scene, settings.lengthSeconds);
    const BandLimitedInterpolator interpolator;
    const auto lead = static_cast<double> (removal.leadSamples());
    // Internal samples up to the end of the IR and the interpolation's reach.
    const auto keep = removal.leadSamples() + static_cast<std::size_t> (std::ceil ((frame.originSeconds + frame.lengthSeconds) * fs))
                    + interpolator.halfWidth() + 2;
    const auto hostSamples = irSampleCount (frame, hostRate);
    const auto originIndex = lead + frame.originSeconds * fs;
    const auto endIndex = originIndex + frame.lengthSeconds * fs;

    for (std::size_t channel = 0; channel < irChannelCount; ++channel)
    {
        const auto& room = result.receiverSignals[channel];
        const auto& open = result.freeFieldSignals[channel];
        const auto closed = closeFreeFieldReference (open, fs, result.freeFieldReferenceSeconds);

        // Step 3: the room minus the closed reference.
        std::vector<double> difference (room);
        for (std::size_t n = 0; n < std::min (difference.size(), closed.size()); ++n)
            difference[n] -= closed[n];

        // Step 4.
        auto processed = removal.process (difference, keep);
        if (processed.size() != keep)
            return {};

        // What the time alignment cuts off before t_wet = 0.
        double before = 0.0;
        double within = 0.0;
        for (std::size_t i = 0; i < processed.size(); ++i)
        {
            const auto index = static_cast<double> (i);
            if (index < originIndex)
                before += processed[i] * processed[i];
            else if (index < endIndex)
                within += processed[i] * processed[i];
        }
        response.cutBeforeOriginRatio[channel] = within > 0.0 ? before / within : 0.0;

        // Step 5.
        auto ir = alignToHostRate (processed, fs, removal.leadSamples(), frame.originSeconds, hostRate, interpolator, 0, hostSamples);

        // Step 6.
        applyIrFadeOut (ir, hostRate);

        if (channel == channelIndex (IrChannel::mono))
        {
            const auto window = std::max<std::size_t> (1, static_cast<std::size_t> (std::llround (WaveImpulseResponseSettings::tailWindowSeconds * hostRate)));
            const auto fade = std::min (ir.size(), static_cast<std::size_t> (std::llround (irFadeOutSeconds * hostRate)));
            const auto beforeFade = ir.size() - fade;
            const auto windows = beforeFade / window;
            double strongest = 0.0;
            double last = 0.0;
            for (std::size_t w = 0; w < windows; ++w)
            {
                const auto value = energy (std::span<const double> (ir).subspan (w * window, window));
                strongest = std::max (strongest, value);
                last = value;
            }
            response.tailDecayDb = strongest > 0.0 ? decibels (last / strongest) : 0.0;
            response.lengthTooShort = windows < 2 || response.tailDecayDb > WaveImpulseResponseSettings::tailDecayLimitDb;
        }

        response.channels[channel] = toTrimmedFloat (ir);
        response.internalSignals[channel] = std::move (processed);
    }

    const auto receivers = waveReceivers (scene, settings.earDistanceM);
    for (std::size_t channel = 0; channel < irChannelCount; ++channel)
        response.receivers[channel] = { request.receiverPositionsM[channel], receivers[channel].clamped };
    response.accepted = true;
    response.slices = result.slices;
    response.sampleRateHz = hostRate;
    response.timeFrame = frame;
    response.band = band;
    response.internalSampleRateHz = fs;
    response.internalLeadSamples = removal.leadSamples();
    response.grid = result.grid;
    response.referenceGrid = result.freeFieldGrid;
    response.walls = result.walls;
    response.referenceSeconds = result.freeFieldReferenceSeconds;
    response.referenceTailSeconds = result.freeFieldTailSeconds;
    response.excitationTopFrequencyHz = result.freeFieldTopFrequencyHz;
    return response;
}

std::size_t wavePreOriginSamples (const WaveImpulseResponse& response) noexcept
{
    if (! response.accepted || ! isPositiveFinite (response.internalSampleRateHz) || ! isPositiveFinite (response.sampleRateHz))
        return 0;
    // Internal sample -Q is the last whose kernel reaches index 0.
    const auto internalSeconds = (static_cast<double> (response.internalLeadSamples + BandLimitedInterpolator::defaultHalfWidth))
                                   / response.internalSampleRateHz
                               + response.timeFrame.originSeconds;
    return static_cast<std::size_t> (std::ceil (internalSeconds * response.sampleRateHz));
}

std::vector<double> waveSamplesAtHostRate (const WaveImpulseResponse& response, IrChannel channel, std::ptrdiff_t firstSample, std::size_t count)
{
    const auto index = channelIndex (channel);
    if (! response.accepted || index >= irChannelCount)
        return {};
    const BandLimitedInterpolator interpolator;
    return alignToHostRate (response.internalSignals[index], response.internalSampleRateHz, response.internalLeadSamples,
                            response.timeFrame.originSeconds, response.sampleRateHz, interpolator, firstSample, count);
}

WaveImpulseResponse generateWaveImpulseResponse (const SimulationScene& scene, const WaveImpulseResponseSettings& settings,
                                                 const std::function<bool()>& keepGoing, const std::function<void (double)>& progress)
{
    const auto request = makeWaveFieldRequest (scene, settings);
    if (! request)
        return {};
    const auto result = simulateWaveField (*request, keepGoing, progress);
    if (! result)
        return {};
    return buildWaveImpulseResponse (scene, settings, *request, *result);
}

CachedWaveImpulseResponse generateCachedWaveImpulseResponse (const SimulationScene& scene, const WaveImpulseResponseSettings& settings,
                                                             SimulationCache& cache, double minimumMaximumFrequencyHz,
                                                             const std::function<bool()>& keepGoing, const std::function<void (double)>& progress,
                                                             const std::function<bool()>& beforeSimulation)
{
    CachedWaveImpulseResponse cached;
    const auto request = makeWaveFieldRequest (scene, settings);
    if (! request)
        return cached;

    if (const auto* kept = cache.find (*request))
    {
        // Returned even when the IR cannot be made: a new simulation of the
        // same request gives the same result, and the same IR.
        cached.response = buildWaveImpulseResponse (scene, settings, *request, *kept);
        cached.fromCache = true;
        cached.maximumFrequencyHz = settings.maximumFrequencyHz;
        return cached;
    }

    if (minimumMaximumFrequencyHz < settings.maximumFrequencyHz)
    {
        for (const auto frequencyHz : cache.maximumFrequenciesHz (*request))
        {
            if (! (frequencyHz >= minimumMaximumFrequencyHz))
                continue;
            // The request of these settings at that maximum frequency must
            // be the one kept (the duration follows the grid's rate).
            auto other = settings;
            other.maximumFrequencyHz = frequencyHz;
            const auto otherRequest = makeWaveFieldRequest (scene, other);
            if (! otherRequest)
                continue;
            if (const auto* kept = cache.find (*otherRequest))
            {
                // A result whose IR cannot be made with these settings (f_low
                // at or above its band, say) is passed over: the next one, or
                // the simulation of the request, may make it, as it would
                // without the cache.
                auto response = buildWaveImpulseResponse (scene, other, *otherRequest, *kept);
                if (! response.accepted)
                    continue;
                cached.response = std::move (response);
                cached.fromCache = true;
                cached.maximumFrequencyHz = frequencyHz;
                return cached;
            }
        }
    }

    cached.maximumFrequencyHz = settings.maximumFrequencyHz;
    if (beforeSimulation && ! beforeSimulation())
        return cached;
    auto result = simulateWaveField (*request, keepGoing, progress);
    if (! result)
        return cached;
    cached.response = buildWaveImpulseResponse (scene, settings, *request, *result);
    cache.store (*request, std::move (*result));
    return cached;
}

} // namespace spatial
