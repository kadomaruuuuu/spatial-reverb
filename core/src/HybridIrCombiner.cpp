#include "spatial/HybridIrCombiner.h"

#include "spatial/AcousticExcitation.h"
#include "spatial/CrossoverFrequencyEstimator.h"
#include "spatial/Fft.h"
#include "spatial/ReflectionRenderer.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <complex>
#include <numbers>

namespace spatial
{
namespace
{
// Modified Bessel function of the first kind, order 0, by its power series
// (as in WaveImpulseResponseGenerator.cpp).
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

// The geometric IR's sample n, 0 beyond its end.
double sampleOf (const std::vector<float>& waveform, std::size_t n) noexcept
{
    return n < waveform.size() ? static_cast<double> (waveform[n]) : 0.0;
}

// The sums of the records of one part.
struct PartSums
{
    double cut = 0.0;
    double end = 0.0;
};
} // namespace

std::vector<double> crossoverWeightTaps (double sampleRateHz, double crossoverHz)
{
    if (! isPositiveFinite (sampleRateHz) || ! isPositiveFinite (crossoverHz) || crossoverTransitionUpperHz (crossoverHz) >= 0.5 * sampleRateHz)
        return {};

    const auto transitionHz = crossoverTransitionUpperHz (crossoverHz) - crossoverTransitionLowerHz (crossoverHz);
    const auto attenuationDb = CrossoverWeightShape::attenuationDb;
    const auto beta = 0.1102 * (attenuationDb - 8.7);
    const auto taps = (attenuationDb - 7.95) / (2.285 * 2.0 * std::numbers::pi * transitionHz / sampleRateHz);
    const auto halfSamples = std::ceil (0.5 * taps);
    // The same guard as the excitation pulse: checked as a double first.
    if (! (halfSamples >= 1.0 && halfSamples <= static_cast<double> (LowPassPulseShape::maxHalfWidthSamples)))
        return {};
    const auto half = static_cast<std::size_t> (halfSamples);

    const auto cutoff = 2.0 * crossoverHz / sampleRateHz;
    const auto windowScale = 1.0 / besselI0 (beta);
    std::vector<double> weights (2 * half + 1);
    for (std::size_t n = 0; n < weights.size(); ++n)
    {
        const auto offset = static_cast<double> (n) - static_cast<double> (half);
        const auto ratio = offset / static_cast<double> (half);
        const auto window = besselI0 (beta * std::sqrt (std::max (0.0, 1.0 - ratio * ratio))) * windowScale;
        weights[n] = cutoff * sinc (cutoff * offset) * window;
    }
    return weights;
}

double crossoverWeightResponse (std::span<const double> taps, double sampleRateHz, double frequencyHz) noexcept
{
    const auto half = taps.size() / 2;
    double sum = 0.0;
    for (std::size_t n = 0; n < taps.size(); ++n)
        sum += taps[n] * std::cos (2.0 * std::numbers::pi * frequencyHz * (static_cast<double> (n) - static_cast<double> (half)) / sampleRateHz);
    return sum;
}

double earlyWindowWeight (double timeSeconds) noexcept
{
    constexpr auto start = EarlyLateWindowShape::startSeconds;
    constexpr auto end = EarlyLateWindowShape::endSeconds;
    if (! (timeSeconds > start))
        return 1.0; // before the start, or NaN
    if (timeSeconds >= end)
        return 0.0;
    return 0.5 * (1.0 + std::cos (std::numbers::pi * (timeSeconds - start) / (end - start)));
}

double largestCutBeforeOrigin (const HybridImpulseResponse& hybrid) noexcept
{
    if (! hybrid.accepted())
        return 0.0;
    double largest = 0.0;
    for (const auto& ratios : hybrid.cutBeforeOrigin)
        largest = std::max (largest, ratios.sum);
    return largest;
}

bool hybridCutIsMarked (const HybridImpulseResponse& hybrid) noexcept
{
    return largestCutBeforeOrigin (hybrid) > HybridCutMark::ratio;
}

HybridLowInput makeHybridLowInput (const WaveImpulseResponse& wave)
{
    HybridLowInput input;
    if (! wave.accepted)
        return input;
    input.leadSamples = wavePreOriginSamples (wave);
    const auto samples = irSampleCount (wave.timeFrame, wave.sampleRateHz);
    for (const auto channel : allIrChannels)
    {
        auto values = waveSamplesAtHostRate (wave, channel, -static_cast<std::ptrdiff_t> (input.leadSamples), input.leadSamples + samples);
        applyIrFadeOut (std::span<double> (values).subspan (input.leadSamples), wave.sampleRateHz);
        input.channels[channelIndex (channel)] = std::move (values);
    }
    return input;
}

HybridImpulseResponse combineHybridImpulseResponse (const ImpulseResponse& geometric, const HybridLowInput& low, double crossoverHz)
{
    HybridImpulseResponse result;
    result.crossoverHz = crossoverHz;
    if (! geometric.accepted)
        return result;
    if (! (crossoverHz >= CrossoverSettings::minFrequencyHz && crossoverHz <= CrossoverSettings::maxFrequencyHz))
    {
        result.status = HybridIrStatus::crossoverOutOfRange;
        return result;
    }

    const auto rate = geometric.sampleRateHz;
    const auto taps = crossoverWeightTaps (rate, crossoverHz);
    if (taps.empty())
    {
        result.status = HybridIrStatus::crossoverOutOfRange;
        return result;
    }
    const auto half = taps.size() / 2;
    const auto samples = irSampleCount (geometric.timeFrame, rate);
    const auto lead = low.leadSamples;

    // Buffer position b holds t_wet = (b - half - lead) / fs: the inputs
    // cover [-lead, samples), their convolution with l [-lead - half,
    // samples + half), with no wrap-around.
    const auto support = half + lead + samples + half;
    const auto size = nextPowerOfTwo (support);
    const auto order = static_cast<unsigned> (std::countr_zero (size));
    if (order > Fft::maxOrder || size < support)
    {
        result.status = HybridIrStatus::tooLong;
        return result;
    }
    const Fft fft (order);

    // l centred on index 0 (taps before the centre at the end): real and
    // even, so its transform is real.
    std::vector<std::complex<double>> weight (size);
    for (std::size_t k = 0; k <= half; ++k)
        weight[k] = taps[half + k];
    for (std::size_t k = 1; k <= half; ++k)
        weight[size - k] = taps[half - k];
    fft.forward (weight);
    std::vector<double> weightResponse (size);
    for (std::size_t k = 0; k < size; ++k)
        weightResponse[k] = weight[k].real();
    weight = {};

    // f: the end fade of the correction term.
    std::vector<double> fade (samples, 1.0);
    applyIrFadeOut (fade, rate);

    result.response = geometric;
    std::vector<std::complex<double>> waveAndEarly (size);
    std::vector<std::complex<double>> late (size);
    for (const auto channel : allIrChannels)
    {
        const auto c = channelIndex (channel);
        const auto& geometricEarly = geometric.early[c];
        const auto& geometricLate = geometric.late[c];
        if (channel != IrChannel::mono && geometric.direct[c].empty() && geometricEarly.empty() && geometricLate.empty())
            continue; // a channel the geometric IR does not have

        // h_wave + j h_geo,early and h_geo,late.
        std::fill (waveAndEarly.begin(), waveAndEarly.end(), std::complex<double> {});
        std::fill (late.begin(), late.end(), std::complex<double> {});
        const auto& wave = low.channels[c];
        for (std::size_t i = 0; i < lead + samples; ++i)
        {
            const auto b = half + i;
            const auto waveValue = i < wave.size() ? wave[i] : 0.0;
            const auto earlyValue = i >= lead ? sampleOf (geometricEarly, i - lead) : 0.0;
            waveAndEarly[b] = { waveValue, earlyValue };
            late[b] = { i >= lead ? sampleOf (geometricLate, i - lead) : 0.0, 0.0 };
        }
        fft.forward (waveAndEarly);
        fft.forward (late);
        for (std::size_t k = 0; k < size; ++k)
        {
            waveAndEarly[k] *= weightResponse[k];
            late[k] *= weightResponse[k];
        }
        fft.inverse (waveAndEarly);
        fft.inverse (late);

        std::vector<double> early (samples);
        std::vector<double> lateOut (samples);
        PartSums sum;
        PartSums earlySums;
        PartSums lateSums;
        double lowEnergy = 0.0;
        for (std::size_t b = 0; b < support; ++b)
        {
            const auto t = static_cast<std::ptrdiff_t> (b) - static_cast<std::ptrdiff_t> (half + lead);
            const auto xLow = waveAndEarly[b].real();
            const auto lowEarly = waveAndEarly[b].imag();
            const auto lowLate = late[b].real();
            const auto weightEarly = t < 0 ? 1.0 : earlyWindowWeight (static_cast<double> (t) / rate);
            const auto correctionEarly = weightEarly * xLow - lowEarly;
            const auto correctionLate = (1.0 - weightEarly) * xLow - lowLate;
            const auto correction = xLow - lowEarly - lowLate;
            if (t < 0)
            {
                sum.cut += correction * correction;
                earlySums.cut += correctionEarly * correctionEarly;
                lateSums.cut += correctionLate * correctionLate;
            }
            else if (static_cast<std::size_t> (t) < samples)
            {
                const auto n = static_cast<std::size_t> (t);
                const auto removed = 1.0 - fade[n];
                sum.end += removed * removed * correction * correction;
                earlySums.end += removed * removed * correctionEarly * correctionEarly;
                lateSums.end += removed * removed * correctionLate * correctionLate;
                early[n] = sampleOf (geometricEarly, n) + fade[n] * correctionEarly;
                lateOut[n] = sampleOf (geometricLate, n) + fade[n] * correctionLate;
                lowEnergy += xLow * xLow;
            }
            else
            {
                sum.end += correction * correction;
                earlySums.end += correctionEarly * correctionEarly;
                lateSums.end += correctionLate * correctionLate;
            }
        }

        const auto ratio = [lowEnergy] (double value) { return lowEnergy > 0.0 ? value / lowEnergy : 0.0; };
        result.cutBeforeOrigin[c] = { ratio (sum.cut), ratio (earlySums.cut), ratio (lateSums.cut) };
        result.endLoss[c] = { ratio (sum.end), ratio (earlySums.end), ratio (lateSums.end) };
        result.lowEnergy[c] = lowEnergy;
        result.response.early[c] = toTrimmedFloat (early);
        result.response.late[c] = toTrimmedFloat (lateOut);
    }

    result.status = HybridIrStatus::combined;
    result.transitionLowerHz = crossoverTransitionLowerHz (crossoverHz);
    result.transitionUpperHz = crossoverTransitionUpperHz (crossoverHz);
    result.weightHalfLengthSamples = half;
    result.lowLeadSamples = lead;
    return result;
}

HybridImpulseResponse combineHybridImpulseResponse (const ImpulseResponse& geometric, const WaveImpulseResponse& wave, double crossoverHz)
{
    HybridImpulseResponse result;
    result.crossoverHz = crossoverHz;
    if (! geometric.accepted)
        return result;
    if (! wave.accepted)
    {
        result.status = HybridIrStatus::waveNotAccepted;
        return result;
    }
    if (geometric.sampleRateHz != wave.sampleRateHz)
    {
        result.status = HybridIrStatus::sampleRateMismatch;
        return result;
    }
    if (irSampleCount (geometric.timeFrame, geometric.sampleRateHz) != irSampleCount (wave.timeFrame, wave.sampleRateHz)
        || ! (std::abs (geometric.timeFrame.originSeconds - wave.timeFrame.originSeconds) <= 1e-9))
    {
        result.status = HybridIrStatus::timeFrameMismatch;
        return result;
    }
    if (! (crossoverHz >= CrossoverSettings::minFrequencyHz && crossoverHz <= CrossoverSettings::maxFrequencyHz))
    {
        result.status = HybridIrStatus::crossoverOutOfRange;
        return result;
    }
    if (! crossoverFitsWaveBand (crossoverHz, wave.band))
    {
        result.status = HybridIrStatus::crossoverAboveWaveBand;
        return result;
    }
    return combineHybridImpulseResponse (geometric, makeHybridLowInput (wave), crossoverHz);
}

} // namespace spatial
