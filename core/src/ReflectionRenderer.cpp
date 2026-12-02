#include "spatial/ReflectionRenderer.h"

#include "spatial/BandSplit.h"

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
    const auto half = static_cast<double> (taps / 2);
    const auto delay = half - 1.0 + fraction; // D: the centre, counted from tap 0

    const auto m = fft.size();
    const auto mDouble = static_cast<double> (m);
    std::vector<std::complex<double>> spectrum (m);

    // A(f) exp(-j 2 pi f D / fs) at f = bin fs / M. The phase factor is
    // advanced by multiplication and recomputed exactly every 64 bins.
    const auto phaseStep = -2.0 * std::numbers::pi * delay / mDouble;
    const std::complex<double> rotation { std::cos (phaseStep), std::sin (phaseStep) };
    std::complex<double> phase { 1.0, 0.0 };

    for (std::size_t bin = 0; bin <= m / 2; ++bin)
    {
        if (bin % 64 == 0)
        {
            const auto angle = phaseStep * static_cast<double> (bin);
            phase = { std::cos (angle), std::sin (angle) };
        }

        const auto value = magnitude (amplitude, bin);
        spectrum[bin] = { value * phase.real(), value * phase.imag() };
        phase = { phase.real() * rotation.real() - phase.imag() * rotation.imag(),
                  phase.real() * rotation.imag() + phase.imag() * rotation.real() };
    }

    // A real filter: the Nyquist bin is real and the upper half mirrors the
    // lower half.
    spectrum[m / 2] = { spectrum[m / 2].real(), 0.0 };
    for (std::size_t bin = 1; bin < m / 2; ++bin)
        spectrum[m - bin] = std::conj (spectrum[bin]);

    fft.inverse (spectrum);

    filter.firstSample = static_cast<std::ptrdiff_t> (wholeSamples) - static_cast<std::ptrdiff_t> (taps / 2) + 1;
    filter.taps.resize (taps);
    const auto length = static_cast<double> (taps);
    for (std::size_t k = 0; k < taps; ++k)
    {
        const auto x = static_cast<double> (k) - delay;
        const auto window = std::abs (x) < 0.5 * length ? 0.5 * (1.0 + std::cos (2.0 * std::numbers::pi * x / length)) : 0.0;
        filter.taps[k] = spectrum[k].real() * window;
    }

    return filter;
}

ReflectionFilter ReflectionFilterDesigner::designMinimumPhase (const SimulationBands& amplitude, double positionSamples) const
{
    ReflectionFilter filter;
    if (! std::isfinite (positionSamples))
        return filter;

    const auto m = fft.size();
    std::vector<double> magnitudes (m / 2 + 1);
    auto largest = 0.0;
    for (std::size_t bin = 0; bin <= m / 2; ++bin)
    {
        magnitudes[bin] = magnitude (amplitude, bin);
        largest = std::max (largest, magnitudes[bin]);
    }
    if (! (largest > 0.0))
        return filter;

    // 1. The real cepstrum of A(f): the inverse FFT of log A(f), which is
    // real and even.
    const auto smallest = minimumPhaseFloor * largest;
    std::vector<std::complex<double>> work (m);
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

    // 4. and 5.
    filter.firstSample = static_cast<std::ptrdiff_t> (std::llround (positionSamples));
    filter.taps.resize (taps);
    const auto half = static_cast<double> (taps / 2);
    for (std::size_t k = 0; k < taps; ++k)
    {
        const auto x = static_cast<double> (k) - half;
        const auto window = x < 0.0 ? 1.0 : 0.5 * (1.0 + std::cos (std::numbers::pi * x / half));
        filter.taps[k] = work[k].real() * window;
    }

    return filter;
}

bool ReflectionFilterDesigner::startsBeforeZero (double positionSamples) const noexcept
{
    return std::floor (positionSamples) - static_cast<double> (taps / 2) + 1.0 < 0.0;
}

ReflectionFilter ReflectionFilterDesigner::designForIr (const SimulationBands& amplitude, double positionSamples) const
{
    return startsBeforeZero (positionSamples) ? designMinimumPhase (amplitude, positionSamples)
                                              : design (amplitude, positionSamples);
}

double ReflectionFilterDesigner::magnitude (const SimulationBands& amplitude, std::size_t bin) const noexcept
{
    auto sum = 0.0;
    for (std::size_t band = 0; band < simulationBandCount; ++band)
        sum += amplitude[band] * bandWeights[bin][band];
    return sum;
}

std::vector<float> renderReflections (std::span<const ImageSource> images, const ReflectionRenderSettings& settings)
{
    const ReflectionFilterDesigner designer (settings.sampleRateHz);
    const auto sampleRate = designer.sampleRateHz();

    const auto lengthSeconds = detail::clampOrLow (settings.timeFrame.lengthSeconds, IrTimeFrame::minLengthSeconds, IrTimeFrame::maxLengthSeconds);
    const auto originSeconds = settings.timeFrame.originSeconds >= 0.0 ? settings.timeFrame.originSeconds : 0.0;
    const auto totalSamples = std::max<std::size_t> (1, static_cast<std::size_t> (std::llround (lengthSeconds * sampleRate)));
    const auto halfLength = static_cast<double> (designer.filterLength() / 2);

    std::vector<double> ir (totalSamples, 0.0);

    for (const auto& image : images)
    {
        if (image.order < settings.minOrder || image.order > settings.maxOrder)
            continue;

        const auto positionSamples = (image.arrivalTimeSeconds - originSeconds) * sampleRate;
        if (! (positionSamples > -halfLength && positionSamples < static_cast<double> (totalSamples) + halfLength))
            continue;

        const auto filter = designer.designForIr (image.amplitude, positionSamples);
        for (std::size_t k = 0; k < filter.taps.size(); ++k)
        {
            const auto sample = filter.firstSample + static_cast<std::ptrdiff_t> (k);
            if (sample >= 0 && static_cast<std::size_t> (sample) < totalSamples)
                ir[static_cast<std::size_t> (sample)] += filter.taps[k];
        }
    }

    // Half-cosine fade over the last 20 ms of T_ir, reaching 0 on the last sample.
    const auto fadeSamples = std::min (totalSamples, static_cast<std::size_t> (std::llround (irFadeOutSeconds * sampleRate)));
    for (std::size_t i = 0; i < fadeSamples; ++i)
    {
        const auto gain = 0.5 * (1.0 + std::cos (std::numbers::pi * static_cast<double> (i + 1) / static_cast<double> (fadeSamples)));
        ir[totalSamples - fadeSamples + i] *= gain;
    }

    auto end = ir.size();
    while (end > 0 && ir[end - 1] == 0.0)
        --end;

    std::vector<float> result (end);
    for (std::size_t n = 0; n < end; ++n)
        result[n] = static_cast<float> (ir[n]);
    return result;
}

} // namespace spatial
