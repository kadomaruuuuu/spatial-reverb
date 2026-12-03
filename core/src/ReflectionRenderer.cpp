#include "spatial/ReflectionRenderer.h"

#include "spatial/AcousticListener.h"
#include "spatial/BandSplit.h"

#include "detail/Clamp.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <complex>
#include <numbers>

namespace spatial
{

namespace
{
// Taps of one reflection FIR at 48 kHz (acoustic-model.md 5.2).
constexpr double tapsAt48kHz = 256.0;
} // namespace

double clampSampleRate (double sampleRateHz) noexcept
{
    return detail::clampOrLow (sampleRateHz, minSampleRateHz, maxSampleRateHz);
}

std::size_t reflectionFilterLength (double sampleRateHz) noexcept
{
    const auto halfLength = std::max (1.0, std::round (0.5 * tapsAt48kHz * clampSampleRate (sampleRateHz) / 48000.0));
    return 2 * static_cast<std::size_t> (halfLength);
}

ReflectionFilterDesigner::ReflectionFilterDesigner (double sampleRateHz)
    : rate (clampSampleRate (sampleRateHz)),
      taps (reflectionFilterLength (rate)),
      fft (static_cast<unsigned> (std::countr_zero (nextPowerOfTwo (4 * taps))))
{
    const auto m = fft.size();
    bandWeights.resize (m / 2 + 1);
    for (std::size_t bin = 0; bin <= m / 2; ++bin)
        bandWeights[bin] = bandSplitWeights (static_cast<double> (bin) * rate / static_cast<double> (m));
}

ReflectionFilter ReflectionFilterDesigner::design (const SimulationBands& amplitude, double positionSamples) const
{
    ReflectionFilter filter;
    if (! std::isfinite (positionSamples))
        return filter;

    const auto wholeSamples = std::floor (positionSamples);
    const auto fraction = positionSamples - wholeSamples;
    filter.firstSample = static_cast<std::ptrdiff_t> (wholeSamples) - static_cast<std::ptrdiff_t> (taps / 2) + 1;

    // The fractional delay: sinc(x) w(x) at x = j - D, D = N/2 - 1 + frac.
    // sin(pi x) = -(-1)^m sin(pi frac) for x = m - frac, written so that
    // frac = 0 gives exact zeros away from the centre. sin(pi frac) is taken
    // as sin(pi (1 - frac)) above 1/2: 1 - frac is exact there, so a frac
    // just below 1 still gives the centre tap sinc(1 - frac) accurately.
    const auto length = static_cast<double> (taps);
    const auto sinFraction = std::sin (std::numbers::pi * (fraction <= 0.5 ? fraction : 1.0 - fraction));
    std::vector<double> delay (taps);
    for (std::size_t j = 0; j < taps; ++j)
    {
        const auto m = static_cast<double> (j) - static_cast<double> (taps / 2 - 1);
        const auto x = m - fraction;
        if (x == 0.0)
        {
            delay[j] = 1.0;
            continue;
        }
        const auto sign = (static_cast<std::ptrdiff_t> (m) % 2 == 0) ? -1.0 : 1.0;
        const auto window = std::abs (x) < 0.5 * length ? 0.5 * (1.0 + std::cos (2.0 * std::numbers::pi * x / length)) : 0.0;
        delay[j] = sign * sinFraction / (std::numbers::pi * x) * window;
    }

    // A flat A(f): the minimum-phase part is the single tap a_0.
    if (std::all_of (amplitude.begin(), amplitude.end(), [&] (double value) { return value == amplitude[0]; }))
    {
        filter.taps.resize (taps);
        for (std::size_t j = 0; j < taps; ++j)
            filter.taps[j] = amplitude[0] * delay[j];
        return filter;
    }

    const auto m = fft.size();
    std::vector<std::complex<double>> minimumPhase (m);
    minimumPhasePart (amplitude, minimumPhase);

    // On a whole sample the fractional delay is the single tap 1 at D: the
    // FIR is the minimum-phase part, starting on the arrival sample.
    if (fraction == 0.0)
    {
        filter.firstSample = static_cast<std::ptrdiff_t> (wholeSamples);
        filter.taps.resize (taps);
        for (std::size_t k = 0; k < taps; ++k)
            filter.taps[k] = minimumPhase[k].real();
        return filter;
    }

    // Otherwise convolve the two parts through the FFT (M >= 4N > 2N - 1, so
    // the circular convolution does not wrap).
    fft.forward (minimumPhase);

    std::vector<std::complex<double>> delaySpectrum (m);
    for (std::size_t j = 0; j < taps; ++j)
        delaySpectrum[j] = delay[j];
    fft.forward (delaySpectrum);

    for (std::size_t bin = 0; bin < m; ++bin)
        minimumPhase[bin] *= delaySpectrum[bin];
    fft.inverse (minimumPhase);

    filter.taps.resize (2 * taps - 1);
    for (std::size_t k = 0; k < filter.taps.size(); ++k)
        filter.taps[k] = minimumPhase[k].real();
    return filter;
}

void ReflectionFilterDesigner::minimumPhasePart (const SimulationBands& amplitude, std::vector<std::complex<double>>& work) const
{
    const auto m = fft.size();
    std::vector<double> magnitudes (m / 2 + 1);
    auto largest = 0.0;
    for (std::size_t bin = 0; bin <= m / 2; ++bin)
    {
        magnitudes[bin] = magnitude (amplitude, bin);
        largest = std::max (largest, magnitudes[bin]);
    }

    std::fill (work.begin(), work.end(), std::complex<double> {});
    if (! (largest > 0.0))
        return;

    // 1. The real cepstrum of A(f): the inverse FFT of log A(f), which is
    // real and even.
    const auto smallest = minimumPhaseFloor * largest;
    for (std::size_t bin = 0; bin <= m / 2; ++bin)
        work[bin] = std::log (std::max (magnitudes[bin], smallest));
    for (std::size_t bin = 1; bin < m / 2; ++bin)
        work[m - bin] = work[bin];
    fft.inverse (work);

    // 2. Fold onto the positive quefrencies.
    work[0] = work[0].real();
    for (std::size_t n = 1; n < m / 2; ++n)
        work[n] = 2.0 * work[n].real();
    work[m / 2] = work[m / 2].real();
    for (std::size_t n = m / 2 + 1; n < m; ++n)
        work[n] = 0.0;

    // 3. Back to the spectrum, exp, and to the time domain.
    fft.forward (work);
    for (auto& value : work)
        value = std::exp (value);
    fft.inverse (work);

    // 4. The first N samples, the second half tapered.
    const auto half = static_cast<double> (taps / 2);
    for (std::size_t k = 0; k < m; ++k)
    {
        if (k >= taps)
        {
            work[k] = 0.0;
            continue;
        }
        const auto x = static_cast<double> (k) - half;
        const auto window = x < 0.0 ? 1.0 : 0.5 * (1.0 + std::cos (std::numbers::pi * x / half));
        work[k] = work[k].real() * window;
    }
}

double ReflectionFilterDesigner::magnitude (const SimulationBands& amplitude, std::size_t bin) const noexcept
{
    auto sum = 0.0;
    for (std::size_t band = 0; band < simulationBandCount; ++band)
        sum += amplitude[band] * bandWeights[bin][band];
    return sum;
}

std::size_t irSampleCount (const IrTimeFrame& timeFrame, double sampleRateHz) noexcept
{
    const auto lengthSeconds = detail::clampOrLow (timeFrame.lengthSeconds, IrTimeFrame::minLengthSeconds, IrTimeFrame::maxLengthSeconds);
    return std::max<std::size_t> (1, static_cast<std::size_t> (std::llround (lengthSeconds * clampSampleRate (sampleRateHz))));
}

void applyIrFadeOut (std::span<double> ir, double sampleRateHz) noexcept
{
    // Half-cosine fade over the last 20 ms of T_ir, reaching 0 on the last sample.
    const auto totalSamples = ir.size();
    const auto fadeSamples = std::min (totalSamples, static_cast<std::size_t> (std::llround (irFadeOutSeconds * clampSampleRate (sampleRateHz))));
    for (std::size_t i = 0; i < fadeSamples; ++i)
    {
        const auto gain = 0.5 * (1.0 + std::cos (std::numbers::pi * static_cast<double> (i + 1) / static_cast<double> (fadeSamples)));
        ir[totalSamples - fadeSamples + i] *= gain;
    }
}

std::vector<float> toTrimmedFloat (std::span<const double> ir)
{
    auto end = ir.size();
    while (end > 0 && ir[end - 1] == 0.0)
        --end;

    std::vector<float> result (end);
    for (std::size_t n = 0; n < end; ++n)
        result[n] = static_cast<float> (ir[n]);
    return result;
}

namespace
{
// Adds the FIR of every image in the order range to each output, scaled by
// gain (image, output), then fades and trims the outputs.
template <std::size_t outputCount, typename Gains>
std::array<std::vector<float>, outputCount> renderScaled (std::span<const ImageSource> images, const ReflectionRenderSettings& settings, Gains&& gains)
{
    const ReflectionFilterDesigner designer (settings.sampleRateHz);
    const auto sampleRate = designer.sampleRateHz();

    const auto originSeconds = settings.timeFrame.originSeconds >= 0.0 ? settings.timeFrame.originSeconds : 0.0;
    const auto totalSamples = irSampleCount (settings.timeFrame, sampleRate);
    // A FIR reaches from N/2 - 1 samples before its position to 3N/2 - 1
    // after it.
    const auto before = static_cast<double> (designer.filterLength() / 2);
    const auto after = 3.0 * before;

    std::array<std::vector<double>, outputCount> irs;
    for (auto& ir : irs)
        ir.assign (totalSamples, 0.0);

    for (const auto& image : images)
    {
        if (image.order < settings.minOrder || image.order > settings.maxOrder)
            continue;

        const auto positionSamples = (image.arrivalTimeSeconds - originSeconds) * sampleRate;
        if (! (positionSamples > -after && positionSamples < static_cast<double> (totalSamples) + before))
            continue;

        const auto filter = designer.design (image.amplitude, positionSamples);
        for (std::size_t output = 0; output < outputCount; ++output)
        {
            const double gain = gains (image, output);
            auto& ir = irs[output];
            for (std::size_t k = 0; k < filter.taps.size(); ++k)
            {
                const auto sample = filter.firstSample + static_cast<std::ptrdiff_t> (k);
                if (sample >= 0 && static_cast<std::size_t> (sample) < totalSamples)
                    ir[static_cast<std::size_t> (sample)] += gain * filter.taps[k];
            }
        }
    }

    std::array<std::vector<float>, outputCount> result;
    for (std::size_t output = 0; output < outputCount; ++output)
    {
        applyIrFadeOut (irs[output], sampleRate);
        result[output] = toTrimmedFloat (irs[output]);
    }
    return result;
}
} // namespace

std::vector<float> renderReflections (std::span<const ImageSource> images, const ReflectionRenderSettings& settings)
{
    auto result = renderScaled<1> (images, settings, [] (const ImageSource&, std::size_t) { return 1.0; });
    return std::move (result[0]);
}

IrChannels renderReflectionChannels (std::span<const ImageSource> images, const ReflectionRenderSettings& settings,
                                     const Vec3& leftEar, double separation)
{
    const auto k = detail::clampOrLow (separation, minStereoSeparation, maxStereoSeparation);
    return renderScaled<irChannelCount> (images, settings, [&] (const ImageSource& image, std::size_t output) {
        if (output == channelIndex (IrChannel::mono))
            return 1.0;
        const auto weights = stereoEnergyWeights (image.arrivalDirection, leftEar, k);
        return std::sqrt (output == channelIndex (IrChannel::left) ? weights.left : weights.right);
    });
}

std::array<std::vector<float>, 2> renderBinauralReflections (std::span<const ImageSource> images, const ReflectionRenderSettings& settings,
                                                             const Orientation& orientation, const BinauralHrtf& hrtf)
{
    const ReflectionFilterDesigner designer (settings.sampleRateHz);
    const auto sampleRate = designer.sampleRateHz();
    if (hrtf.sampleRateHz() != sampleRate || hrtf.taps() == 0 || hrtf.directionCount() == 0)
        return {};

    const auto originSeconds = settings.timeFrame.originSeconds >= 0.0 ? settings.timeFrame.originSeconds : 0.0;
    const auto totalSamples = irSampleCount (settings.timeFrame, sampleRate);
    const auto hrirTaps = hrtf.taps();
    // The HRIR starts leadTaps before the time the sound reaches the head.
    const auto lead = static_cast<std::ptrdiff_t> (hrtf.leadTaps());
    // A reflection FIR reaches from N/2 - 1 samples before its position to
    // 3N/2 - 1 after it, and the HRIR adds lead more before and the rest of
    // its taps after.
    const auto before = static_cast<double> (designer.filterLength() / 2) + static_cast<double> (lead);
    const auto after = 3.0 * static_cast<double> (designer.filterLength() / 2) + static_cast<double> (hrirTaps);

    // One FFT convolution per image, long enough for the whole FIR and HRIR.
    const auto fftSize = nextPowerOfTwo (2 * designer.filterLength() - 1 + hrirTaps - 1);
    const Fft fft (static_cast<unsigned> (std::countr_zero (fftSize)));
    std::vector<std::complex<double>> firSpectrum (fftSize);
    std::vector<std::complex<double>> hrirSpectrum (fftSize);

    std::array<std::vector<double>, 2> irs;
    for (auto& ir : irs)
        ir.assign (totalSamples, 0.0);

    for (const auto& image : images)
    {
        if (image.order < settings.minOrder || image.order > settings.maxOrder)
            continue;

        const auto positionSamples = (image.arrivalTimeSeconds - originSeconds) * sampleRate;
        if (! (positionSamples > -after && positionSamples < static_cast<double> (totalSamples) + before))
            continue;

        const auto filter = designer.design (image.amplitude, positionSamples);
        if (filter.taps.empty())
            continue;
        const auto direction = hrtf.nearestDirection (toListenerFrame (image.arrivalDirection, orientation));

        // The FIR x and the HRIR pair packed as h = h_L + j h_R. With X and H
        // their spectra, X H is the spectrum of x * h_L + j x * h_R: both ears
        // come out of one inverse FFT, the left in the real part.
        std::fill (firSpectrum.begin(), firSpectrum.end(), std::complex<double> {});
        std::fill (hrirSpectrum.begin(), hrirSpectrum.end(), std::complex<double> {});
        for (std::size_t k = 0; k < filter.taps.size(); ++k)
            firSpectrum[k] = filter.taps[k];
        const auto left = hrtf.left (direction);
        const auto right = hrtf.right (direction);
        for (std::size_t t = 0; t < hrirTaps; ++t)
            hrirSpectrum[t] = { left[t], right[t] };
        fft.forward (firSpectrum);
        fft.forward (hrirSpectrum);
        for (std::size_t k = 0; k < fftSize; ++k)
            firSpectrum[k] *= hrirSpectrum[k];
        fft.inverse (firSpectrum);

        const auto length = filter.taps.size() + hrirTaps - 1;
        for (std::size_t k = 0; k < length; ++k)
        {
            const auto sample = filter.firstSample + static_cast<std::ptrdiff_t> (k) - lead;
            if (sample < 0 || static_cast<std::size_t> (sample) >= totalSamples)
                continue;
            irs[0][static_cast<std::size_t> (sample)] += binauralChannelGain * firSpectrum[k].real();
            irs[1][static_cast<std::size_t> (sample)] += binauralChannelGain * firSpectrum[k].imag();
        }
    }

    std::array<std::vector<float>, 2> result;
    for (std::size_t ear = 0; ear < 2; ++ear)
    {
        applyIrFadeOut (irs[ear], sampleRate);
        result[ear] = toTrimmedFloat (irs[ear]);
    }
    return result;
}

} // namespace spatial
