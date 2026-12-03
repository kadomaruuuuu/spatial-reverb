#include "spatial/LateReverb.h"

#include "spatial/BandSplit.h"
#include "spatial/Fft.h"
#include "spatial/RandomStream.h"
#include "spatial/ReflectionRenderer.h"

#include "detail/BandFilterTable.h"
#include "detail/Clamp.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <complex>
#include <numbers>

namespace spatial
{

namespace
{
constexpr double fallbackSpeedOfSound = 343.2;
constexpr double maxAllowedPulseRate = 1e6;
// The band filters are zero-phase, so a pulse spreads to both sides. The
// FFT has at least this much room after the IR, so that the spread of the
// last pulses does not wrap around to the first samples.
constexpr double fftPaddingSeconds = 0.25;
constexpr std::size_t betaPoints = 65536;

struct Rate
{
    double a = 0.0;          // 4 pi c^3 / V
    double maxRate = 0.0;    // mu_max
    double saturation = 0.0; // the time at which a t^2 reaches mu_max

    [[nodiscard]] double integral (double t) const noexcept
    {
        if (! (t > 0.0))
            return 0.0;
        if (t <= saturation)
            return a * t * t * t / 3.0;
        return a * saturation * saturation * saturation / 3.0 + maxRate * (t - saturation);
    }

    [[nodiscard]] double inverseIntegral (double count) const noexcept
    {
        const auto atSaturation = a * saturation * saturation * saturation / 3.0;
        if (count <= atSaturation)
            return std::cbrt (3.0 * count / a);
        return saturation + (count - atSaturation) / maxRate;
    }
};

double sanitisedVolume (double volumeM3) noexcept
{
    return std::isfinite (volumeM3) && volumeM3 > 0.0 ? volumeM3 : 1.0;
}

double sanitisedSpeed (double speedOfSoundMetresPerSecond) noexcept
{
    return std::isfinite (speedOfSoundMetresPerSecond) && speedOfSoundMetresPerSecond > 0.0 ? speedOfSoundMetresPerSecond : fallbackSpeedOfSound;
}

double sanitisedMaxRate (double maxRatePerSecond) noexcept
{
    if (! (maxRatePerSecond > 0.0))
        return LateReverbSettings::defaultMaxPulseRatePerSecond;
    return std::min (maxRatePerSecond, maxAllowedPulseRate);
}

Rate makeRate (double volumeM3, double speedOfSoundMetresPerSecond, double maxRatePerSecond) noexcept
{
    Rate rate;
    const auto c = sanitisedSpeed (speedOfSoundMetresPerSecond);
    rate.a = 4.0 * std::numbers::pi * c * c * c / sanitisedVolume (volumeM3);
    rate.maxRate = sanitisedMaxRate (maxRatePerSecond);
    rate.saturation = std::sqrt (rate.maxRate / rate.a);
    return rate;
}

double originOf (const IrTimeFrame& frame) noexcept
{
    return frame.originSeconds >= 0.0 && std::isfinite (frame.originSeconds) ? frame.originSeconds : 0.0;
}

// Linear interpolation of per-bin values placed at the bin centres: the
// squared gains, so that the energy of a step between two bins is kept.
struct BinInterpolator
{
    double binsPerSample = 0.0;
    std::size_t bins = 0;

    [[nodiscard]] double at (const std::vector<double>& values, std::size_t sample) const noexcept
    {
        const auto position = static_cast<double> (sample) * binsPerSample - 0.5;
        if (! (position > 0.0))
            return values[0];
        const auto lower = static_cast<std::size_t> (position);
        if (lower + 1 >= bins)
            return values[bins - 1];
        const auto fraction = position - static_cast<double> (lower);
        return values[lower] + fraction * (values[lower + 1] - values[lower]);
    }
};
} // namespace

SimulationBands lateReverbBandWeights (double frequencyHz) noexcept
{
    const auto half = 0.5 * lateReverbCrossoverOctaves;
    SimulationBands weights {};
    if (! (frequencyHz > 0.0))
    {
        weights[0] = 1.0;
        return weights;
    }

    for (std::size_t edge = 0; edge + 1 < simulationBandCount; ++edge)
    {
        const auto edgeHz = exactBandFrequenciesHz[edge] * std::pow (10.0, 0.15);
        const auto u = std::log2 (frequencyHz / edgeHz);
        if (u >= half)
            continue;
        if (u <= -half)
        {
            weights[edge] = 1.0;
            return weights;
        }
        const auto c = std::cos (0.25 * std::numbers::pi * (u / half + 1.0));
        weights[edge] = c * c;
        weights[edge + 1] = 1.0 - c * c;
        return weights;
    }
    weights[simulationBandCount - 1] = 1.0;
    return weights;
}

double pulseRatePerSecond (double emissionTimeSeconds, double volumeM3, double speedOfSoundMetresPerSecond, double maxRatePerSecond) noexcept
{
    const auto rate = makeRate (volumeM3, speedOfSoundMetresPerSecond, maxRatePerSecond);
    if (! (emissionTimeSeconds > 0.0))
        return 0.0;
    return std::min (rate.a * emissionTimeSeconds * emissionTimeSeconds, rate.maxRate);
}

double expectedPulseCount (double t0Seconds, double t1Seconds, double volumeM3, double speedOfSoundMetresPerSecond, double maxRatePerSecond) noexcept
{
    const auto rate = makeRate (volumeM3, speedOfSoundMetresPerSecond, maxRatePerSecond);
    return rate.integral (t1Seconds) - rate.integral (t0Seconds);
}

PulseTrain poissonPulseTrain (const LateReverbSettings& settings, std::uint64_t carrierStream)
{
    const auto sampleRate = clampSampleRate (settings.sampleRateHz);
    const auto samples = irSampleCount (settings.timeFrame, sampleRate);
    const auto origin = originOf (settings.timeFrame);
    const auto rate = makeRate (settings.roomVolumeM3, settings.speedOfSoundMetresPerSecond, settings.maxPulseRatePerSecond);

    PulseTrain train;
    train.samples.assign (samples, 0.0);

    RandomStream random (settings.seed, carrierStreamBase + carrierStream);
    const auto end = origin + static_cast<double> (samples) / sampleRate;
    auto count = rate.integral (origin);
    for (;;)
    {
        // A unit exponential step of the integrated rate; 1 - u is in (0, 1].
        count -= std::log1p (-random.nextDouble());
        const auto time = rate.inverseIntegral (count);
        const auto sign = (random.nextUint64() >> 63) != 0 ? -1.0 : 1.0;
        if (! (time < end))
            break;

        const auto position = std::max (0.0, (time - origin) * sampleRate);
        const auto sample = std::min (static_cast<std::size_t> (position), samples - 1);
        train.samples[sample] += sign;
        ++train.pulseCount;
    }
    return train;
}

SimulationBands interauralCorrelation (double earDistanceM, double speedOfSoundMetresPerSecond) noexcept
{
    const auto distance = earDistanceM > 0.0 ? earDistanceM : 0.0;
    const auto c = sanitisedSpeed (speedOfSoundMetresPerSecond);
    SimulationBands rho {};
    for (std::size_t band = 0; band < simulationBandCount; ++band)
    {
        const auto x = 2.0 * std::numbers::pi * exactBandFrequenciesHz[band] * distance / c;
        const auto sinc = x == 0.0 ? 1.0 : std::sin (x) / x;
        rho[band] = std::clamp (sinc, 0.0, 1.0);
    }
    return rho;
}

SimulationBands bandPowerFractions (double sampleRateHz)
{
    const auto nyquist = 0.5 * clampSampleRate (sampleRateHz);
    SimulationBands sums {};
    for (std::size_t i = 0; i < betaPoints; ++i)
    {
        const auto weights = lateReverbBandWeights ((static_cast<double> (i) + 0.5) * nyquist / static_cast<double> (betaPoints));
        for (std::size_t band = 0; band < simulationBandCount; ++band)
            sums[band] += weights[band] * weights[band];
    }
    for (auto& sum : sums)
        sum /= static_cast<double> (betaPoints);
    return sums;
}

double smoothingWindowSeconds (std::size_t band) noexcept
{
    const auto frequency = exactBandFrequenciesHz[std::min (band, simulationBandCount - 1)];
    return std::max (std::numbers::sqrt2 / frequency, LateReverbSettings::minSmoothingSeconds);
}

std::size_t smoothingHalfWidthBins (std::size_t band, double binWidthSeconds) noexcept
{
    if (! (binWidthSeconds > 0.0))
        return 0;
    const auto half = std::round ((smoothingWindowSeconds (band) / binWidthSeconds - 1.0) / 2.0);
    return half > 0.0 ? static_cast<std::size_t> (half) : 0;
}

LateReverb renderLateReverb (const EnergyHistogram& histogram, const LateReverbSettings& input)
{
    auto settings = input;
    settings.sampleRateHz = clampSampleRate (input.sampleRateHz);
    settings.timeFrame.originSeconds = originOf (input.timeFrame);
    settings.timeFrame.lengthSeconds = detail::clampOrLow (input.timeFrame.lengthSeconds, IrTimeFrame::minLengthSeconds, IrTimeFrame::maxLengthSeconds);
    settings.roomVolumeM3 = sanitisedVolume (input.roomVolumeM3);
    settings.speedOfSoundMetresPerSecond = sanitisedSpeed (input.speedOfSoundMetresPerSecond);
    settings.maxPulseRatePerSecond = sanitisedMaxRate (input.maxPulseRatePerSecond);
    settings.minPulsesPerWindow = input.minPulsesPerWindow >= 1.0 ? input.minPulsesPerWindow : 1.0;
    settings.earDistanceM = input.earDistanceM > 0.0 ? input.earDistanceM : 0.0;
    if (settings.sideCorrelation)
        for (auto& value : *settings.sideCorrelation)
            value = detail::clampOrLow (value, 0.0, 1.0);

    // E_b of a channel in one bin: the histogram's own channel, or for the
    // left and right channels half of the mono one.
    const auto halfMono = settings.sideEnergy == LateSideEnergy::halfMono;
    const auto energyOf = [&] (IrChannel channel, std::size_t bin, std::size_t band) {
        if (halfMono && channel != IrChannel::mono)
            return 0.5 * histogram.at (IrChannel::mono, bin)[band];
        return histogram.at (channel, bin)[band];
    };

    const auto sampleRate = settings.sampleRateHz;
    const auto samples = irSampleCount (settings.timeFrame, sampleRate);
    const auto rate = makeRate (settings.roomVolumeM3, settings.speedOfSoundMetresPerSecond, settings.maxPulseRatePerSecond);

    LateReverb result;
    auto& statistics = result.statistics;
    statistics.denseFromSeconds = std::max (0.0, rate.saturation - settings.timeFrame.originSeconds);

    const auto bins = histogram.binCount();
    const auto binWidth = histogram.binWidthSeconds();
    for (const auto channel : allIrChannels)
        for (std::size_t bin = 0; bin < bins; ++bin)
            for (std::size_t band = 0; band < simulationBandCount; ++band)
                statistics.histogramEnergy[channelIndex (channel)][band] += energyOf (channel, bin, band);

    if (bins == 0 || ! (binWidth > 0.0))
        return result;

    // 1. Carriers, and the square sum of each in every bin.
    std::array<PulseTrain, 3> carriers;
    for (std::size_t carrier = 0; carrier < carriers.size(); ++carrier)
    {
        carriers[carrier] = poissonPulseTrain (settings, carrier);
        statistics.pulseCount[carrier] = carriers[carrier].pulseCount;
    }

    const BinInterpolator interpolator { 1.0 / (binWidth * sampleRate), bins };
    std::array<std::vector<double>, 3> carrierEnergy;
    for (std::size_t carrier = 0; carrier < carriers.size(); ++carrier)
    {
        carrierEnergy[carrier].assign (bins, 0.0);
        for (std::size_t n = 0; n < samples; ++n)
        {
            const auto value = carriers[carrier].samples[n];
            if (value == 0.0)
                continue;
            const auto bin = static_cast<std::size_t> (static_cast<double> (n) * interpolator.binsPerSample);
            if (bin < bins)
                carrierEnergy[carrier][bin] += value * value;
        }
    }

    // 3. Squared gains g_b^2[k] per channel, band and bin.
    const auto rho = settings.sideCorrelation ? *settings.sideCorrelation : interauralCorrelation (settings.earDistanceM, settings.speedOfSoundMetresPerSecond);
    const auto maxWindowHalf = settings.maxWindowSeconds > 0.0
                                 ? static_cast<std::size_t> (std::max (0.0, std::floor ((settings.maxWindowSeconds / binWidth - 1.0) / 2.0)))
                                 : std::size_t { 0 };

    std::array<std::array<std::vector<double>, simulationBandCount>, irChannelCount> gains;
    std::vector<double> energySum (bins + 1);
    std::vector<double> carrierSum (bins + 1);
    for (std::size_t band = 0; band < simulationBandCount; ++band)
    {
        const auto smoothingHalf = smoothingHalfWidthBins (band, binWidth);
        const auto limitHalf = std::max (smoothingHalf, maxWindowHalf);

        for (const auto channel : allIrChannels)
        {
            const auto index = channelIndex (channel);
            const auto own = channel == IrChannel::left ? 1 : 2; // carrier L or R
            for (std::size_t bin = 0; bin < bins; ++bin)
            {
                const auto denominator = channel == IrChannel::mono
                                           ? carrierEnergy[0][bin]
                                           : rho[band] * carrierEnergy[0][bin] + (1.0 - rho[band]) * carrierEnergy[static_cast<std::size_t> (own)][bin];
                energySum[bin + 1] = energySum[bin] + energyOf (channel, bin, band);
                carrierSum[bin + 1] = carrierSum[bin] + denominator;
            }

            auto& gain = gains[index][band];
            gain.assign (bins, 0.0);
            for (std::size_t bin = 0; bin < bins; ++bin)
            {
                auto half = smoothingHalf;
                double pulses = 0.0;
                std::size_t first = 0;
                std::size_t last = 0;
                for (;;)
                {
                    first = bin - std::min (half, bin);
                    last = std::min (bin + half, bins - 1);
                    pulses = carrierSum[last + 1] - carrierSum[first];
                    if (pulses >= settings.minPulsesPerWindow || half >= limitHalf || (first == 0 && last == bins - 1))
                        break;
                    ++half;
                }

                const auto energy = energySum[last + 1] - energySum[first];
                if (pulses > 0.0)
                    gain[bin] = std::max (0.0, energy) / pulses;
                else
                    statistics.unrepresentedEnergy[index][band] += energyOf (channel, bin, band);
            }
        }
    }

    // 2. and 5. Band split through one FFT per carrier pair, then the sum.
    const auto fftSize = nextPowerOfTwo (samples + std::max<std::size_t> (1, static_cast<std::size_t> (std::llround (fftPaddingSeconds * sampleRate))));
    const Fft fft (static_cast<unsigned> (std::countr_zero (fftSize)));
    const detail::BandFilterTable weights (fftSize, sampleRate, [] (double frequencyHz) { return lateReverbBandWeights (frequencyHz); });

    std::vector<std::complex<double>> centreLeft (fftSize);
    std::vector<std::complex<double>> right (fftSize);
    for (std::size_t n = 0; n < samples; ++n)
    {
        centreLeft[n] = { carriers[0].samples[n], carriers[1].samples[n] };
        right[n] = { carriers[2].samples[n], 0.0 };
    }
    carriers = {};
    fft.forward (centreLeft);
    fft.forward (right);

    std::array<std::vector<double>, irChannelCount> outputs;
    for (auto& output : outputs)
        output.assign (samples, 0.0);

    std::vector<std::complex<double>> bandCentreLeft (fftSize);
    std::vector<std::complex<double>> bandRight (fftSize);
    for (std::size_t pair = 0; pair < simulationBandCount; pair += 2)
    {
        // The right carrier of two bands at once: the real part is band
        // `pair`, the imaginary part band `pair + 1` (both filters are real
        // and even, so each filtered carrier stays real).
        for (std::size_t k = 0; k < fftSize; ++k)
            bandRight[k] = right[k] * std::complex<double> { weights.at (pair, k), weights.at (pair + 1, k) };
        fft.inverse (bandRight);

        for (std::size_t band = pair; band < pair + 2; ++band)
        {
            for (std::size_t k = 0; k < fftSize; ++k)
                bandCentreLeft[k] = centreLeft[k] * weights.at (band, k);
            fft.inverse (bandCentreLeft);

            const auto common = std::sqrt (rho[band]);
            const auto own = std::sqrt (1.0 - rho[band]);
            const auto& monoGain = gains[channelIndex (IrChannel::mono)][band];
            const auto& leftGain = gains[channelIndex (IrChannel::left)][band];
            const auto& rightGain = gains[channelIndex (IrChannel::right)][band];
            for (std::size_t n = 0; n < samples; ++n)
            {
                const auto centre = bandCentreLeft[n].real();
                const auto leftCarrier = bandCentreLeft[n].imag();
                const auto rightCarrier = band == pair ? bandRight[n].real() : bandRight[n].imag();
                outputs[0][n] += std::sqrt (interpolator.at (monoGain, n)) * centre;
                outputs[1][n] += std::sqrt (interpolator.at (leftGain, n)) * (common * centre + own * leftCarrier);
                outputs[2][n] += std::sqrt (interpolator.at (rightGain, n)) * (common * centre + own * rightCarrier);
            }
        }
    }

    for (std::size_t channel = 0; channel < irChannelCount; ++channel)
    {
        applyIrFadeOut (outputs[channel], sampleRate);
        result.channels[channel] = toTrimmedFloat (outputs[channel]);
    }
    return result;
}

} // namespace spatial
