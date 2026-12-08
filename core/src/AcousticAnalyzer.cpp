#include "spatial/AcousticAnalyzer.h"

#include "spatial/Fft.h"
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
constexpr double blockSeconds = 0.01;
constexpr double blockFloor = 1e-15;
constexpr double paddingSeconds = 0.25;
constexpr double c80BoundarySeconds = 0.08;
constexpr double edcFloorDb = -200.0;

struct Line
{
    double slope = 0.0;
    double intercept = 0.0;
    bool valid = false;
};

// Least squares through (x, y); x is shifted by x0 for accuracy.
class LineFit
{
public:
    explicit LineFit (double originX) : x0 (originX) {}

    void add (double x, double y) noexcept
    {
        const auto u = x - x0;
        ++n;
        su += u;
        sy += y;
        suu += u * u;
        suy += u * y;
    }

    [[nodiscard]] Line line() const noexcept
    {
        Line result;
        const auto count = static_cast<double> (n);
        const auto denominator = count * suu - su * su;
        if (n < 2 || ! (denominator > 0.0))
            return result;
        result.slope = (count * suy - su * sy) / denominator;
        result.intercept = (sy - result.slope * su) / count - result.slope * x0;
        result.valid = true;
        return result;
    }

private:
    double x0;
    std::size_t n = 0;
    double su = 0.0, sy = 0.0, suu = 0.0, suy = 0.0;
};

// The decay of one band from its energies e[i], i = 0..size-1 at
// n = i - before (n the sample of the IR, n < 0 before t = 0).
void analyzeBand (const std::vector<double>& energies, std::size_t before, std::size_t evaluationEnd, double sampleRate,
                  BandDecay& decay, std::vector<float>& edcDb, double edcStepSeconds)
{
    const auto total = energies.size();
    decay = {};
    edcDb.clear();
    for (const auto e : energies)
        decay.energy += e;

    // C80 over everything, including the spread before 0 and after T_ir.
    const auto boundary = before + static_cast<std::size_t> (std::llround (c80BoundarySeconds * sampleRate));
    double early = 0.0;
    for (std::size_t i = 0; i < std::min (boundary, total); ++i)
        early += energies[i];
    const auto late = decay.energy - early;
    if (late > 0.0 && early > 0.0)
        decay.c80Db = 10.0 * std::log10 (early / late);

    // Blocks of 10 ms over [0, evaluationEnd).
    const auto blockLength = std::max<std::size_t> (1, static_cast<std::size_t> (std::llround (blockSeconds * sampleRate)));
    const auto end = std::min (evaluationEnd, total - before);
    std::vector<double> blocks ((end + blockLength - 1) / blockLength, 0.0);
    for (std::size_t n = 0; n < end; ++n)
        blocks[n / blockLength] += energies[before + n];

    // Block power (energy per second) and level.
    std::vector<double> power (blocks.size());
    for (std::size_t block = 0; block < blocks.size(); ++block)
    {
        const auto length = std::min ((block + 1) * blockLength, end) - block * blockLength;
        power[block] = blocks[block] / static_cast<double> (length) * sampleRate;
    }
    const auto blockLevelDb = [&] (std::size_t block) { return 10.0 * std::log10 (power[block]); };
    const auto centreSeconds = [&] (std::size_t block) {
        const auto first = block * blockLength;
        return (static_cast<double> (first) + 0.5 * static_cast<double> (std::min (first + blockLength, end) - first)) / sampleRate;
    };

    const auto peakBlock = static_cast<std::size_t> (std::max_element (power.begin(), power.end()) - power.begin());
    const auto peak = power.empty() ? 0.0 : power[peakBlock];
    if (! (peak > 0.0))
        return;

    // The end of the IR's energy and its floor (a simplified Lundeby
    // method): the last block above 10^-15 of the peak, and the mean power
    // of the last 10 % of the blocks up to it.
    const auto numericFloor = blockFloor * peak;
    std::size_t lastBlock = power.size() - 1;
    while (! (power[lastBlock] > numericFloor))
        --lastBlock;
    const auto floorBlocks = std::max<std::size_t> (1, (lastBlock + 1) / 10);
    double floorPower = 0.0;
    for (std::size_t block = lastBlock + 1 - floorBlocks; block <= lastBlock; ++block)
        floorPower += power[block];
    floorPower = std::max (floorPower / static_cast<double> (floorBlocks), numericFloor);
    const auto floorDb = 10.0 * std::log10 (floorPower);
    const auto peakDb = 10.0 * std::log10 (peak);

    // The late decay: a line through the block levels from 10 to 40 dB
    // above the floor (at most 5 dB below the peak); if that holds fewer
    // than 3 blocks, through every block from 10 dB above the floor up to
    // 5 dB below the peak.
    const auto fitLevels = [&] (double lowDb, double highDb, std::size_t& count) {
        LineFit fit (0.0);
        count = 0;
        for (std::size_t block = peakBlock + 1; block <= lastBlock; ++block)
        {
            if (! (power[block] > 0.0))
                continue;
            const auto level = blockLevelDb (block);
            if (level >= lowDb && level <= highDb)
            {
                fit.add (centreSeconds (block), level);
                ++count;
            }
        }
        return fit.line();
    };
    std::size_t fitted = 0;
    auto line = fitLevels (floorDb + 10.0, std::min (peakDb - 5.0, floorDb + 40.0), fitted);
    if (fitted < 3)
        line = fitLevels (floorDb + 10.0, peakDb - 5.0, fitted);
    if (fitted < 3 || ! line.valid || ! (line.slope < 0.0))
        return;

    // The Schroeder integral stops where the line meets the floor (no later
    // than the end of the last block above the floor) and the rest is the
    // line's continuation.
    std::size_t lastAboveFloor = lastBlock;
    while (lastAboveFloor > 0 && ! (power[lastAboveFloor] > floorPower))
        --lastAboveFloor;
    const auto lastAboveFloorEnd = static_cast<double> (std::min ((lastAboveFloor + 1) * blockLength, end)) / sampleRate;
    const auto crossingSeconds = std::clamp ((floorDb - line.intercept) / line.slope, 0.0, lastAboveFloorEnd);
    const auto tailStart = std::min (end, static_cast<std::size_t> (std::llround (crossingSeconds * sampleRate)));
    const auto endPower = std::pow (10.0, (line.intercept + line.slope * crossingSeconds) / 10.0);
    const auto tail = endPower * 10.0 / (-line.slope * std::numbers::ln10);

    // Schroeder integral from t_end back to the first sample.
    const auto last = before + tailStart; // exclusive
    std::vector<double> integral (last + 1);
    integral[last] = tail;
    for (std::size_t i = last; i > 0; --i)
        integral[i - 1] = integral[i] + energies[i - 1];
    const auto start = integral[0];
    if (! (start > 0.0 && tail > 0.0))
        return;
    decay.decayRangeDb = 10.0 * std::log10 (start / tail);

    const auto fitBetween = [&] (double upperDb, double lowerDb) -> std::optional<double> {
        LineFit fit (0.0);
        for (std::size_t i = before; i < last; ++i)
        {
            const auto levelDb = 10.0 * std::log10 (integral[i] / start);
            if (levelDb > upperDb)
                continue;
            if (levelDb < lowerDb)
                break;
            fit.add ((static_cast<double> (i) - static_cast<double> (before)) / sampleRate, levelDb);
        }
        const auto result = fit.line();
        if (! result.valid || ! (result.slope < 0.0))
            return std::nullopt;
        return -60.0 / result.slope;
    };

    if (decay.decayRangeDb >= 45.0)
        decay.t30Seconds = fitBetween (-5.0, -35.0);
    if (decay.decayRangeDb >= 35.0)
        decay.t20Seconds = fitBetween (-5.0, -25.0);
    if (decay.decayRangeDb >= 20.0)
        decay.edtSeconds = fitBetween (0.0, -10.0);

    for (double t = 0.0; t * sampleRate < static_cast<double> (tailStart); t += edcStepSeconds)
    {
        const auto i = before + static_cast<std::size_t> (std::llround (t * sampleRate));
        const auto levelDb = 10.0 * std::log10 (integral[std::min (i, last)] / start);
        edcDb.push_back (static_cast<float> (std::max (levelDb, edcFloorDb)));
        if (edcDb.size() > 1000000)
            break;
    }
}

double sumOfSquares (std::span<const float> waveform) noexcept
{
    double sum = 0.0;
    for (const auto value : waveform)
        sum += static_cast<double> (value) * static_cast<double> (value);
    return sum;
}

std::optional<double> ratioDb (double numerator, double denominator) noexcept
{
    if (! (numerator > 0.0 && denominator > 0.0))
        return std::nullopt;
    return 10.0 * std::log10 (numerator / denominator);
}

SimulationBands airDecayPerMetre (const Medium& medium) noexcept
{
    SimulationBands m {};
    for (std::size_t band = 0; band < simulationBandCount; ++band)
        m[band] = medium.airAbsorptionDecibelsPerMetre()[band] * std::numbers::ln10 / 10.0;
    return m;
}
} // namespace

namespace
{
// Octave bands with midbands centres[0 .. count - 1] and one more band above
// them that reaches up without limit: the crossovers of analysisBandWeights
// at the edges centres[e] 10^0.15.
SimulationBands octaveBandWeights (double frequencyHz, const double* centres, std::size_t count) noexcept
{
    constexpr double halfCrossoverOctaves = 1.0 / 6.0;
    SimulationBands weights {};
    if (! (frequencyHz > 0.0))
    {
        weights[0] = 1.0;
        return weights;
    }

    for (std::size_t edge = 0; edge < count; ++edge)
    {
        const auto edgeHz = centres[edge] * std::pow (10.0, 0.15);
        const auto u = std::log2 (frequencyHz / edgeHz);
        if (u >= halfCrossoverOctaves)
            continue;
        if (u <= -halfCrossoverOctaves)
        {
            weights[edge] = 1.0;
            return weights;
        }
        const auto theta = 0.25 * std::numbers::pi * (u / halfCrossoverOctaves + 1.0);
        weights[edge] = std::cos (theta);
        weights[edge + 1] = std::sin (theta);
        return weights;
    }
    weights[count] = 1.0;
    return weights;
}
} // namespace

SimulationBands analysisBandWeights (double frequencyHz) noexcept
{
    // Seven edges; the 16 kHz band reaches up without limit.
    return octaveBandWeights (frequencyHz, exactBandFrequenciesHz.data(), simulationBandCount - 1);
}

SimulationBands lowDecayBandWeights (double frequencyHz) noexcept
{
    static_assert (lowDecayBandCount + 1 <= simulationBandCount);
    return octaveBandWeights (frequencyHz, lowDecayExactFrequenciesHz.data(), lowDecayBandCount);
}

double lowDecayBandLowerEdgeHz (std::size_t band) noexcept
{
    if (band == 0 || band >= lowDecayBandCount)
        return 0.0;
    return lowDecayExactFrequenciesHz[band] * std::pow (10.0, -0.15);
}

std::size_t lowDecayBandCountBelow (double crossoverHz) noexcept
{
    std::size_t count = 1;
    while (count < lowDecayBandCount && lowDecayBandLowerEdgeHz (count) < crossoverHz)
        ++count;
    return count;
}

std::optional<double> reverberationTimeSeconds (const BandDecay& decay) noexcept
{
    if (decay.t30Seconds)
        return decay.t30Seconds;
    return decay.t20Seconds;
}

DecayAnalysis analyzeDecay (std::span<const float> waveform, double sampleRateHz, double lengthSeconds)
{
    return *analyzeDecay (waveform, sampleRateHz, lengthSeconds, {});
}

namespace
{
// analyzeDecay with the band weights `weights` (8 bands, as
// analysisBandWeights), for bands 0 .. bandCount - 1.
template <typename Weights>
std::optional<DecayAnalysis> decayOfBands (std::span<const float> waveform, double sampleRateHz, double lengthSeconds, Weights&& weights,
                                           std::size_t bandCount, const AnalysisStopCheck& shouldStop)
{
    const auto stopped = [&shouldStop] { return shouldStop && shouldStop(); };
    DecayAnalysis analysis;
    const auto sampleRate = clampSampleRate (sampleRateHz);
    if (waveform.empty())
        return analysis;

    IrTimeFrame frame;
    frame.lengthSeconds = lengthSeconds;
    const auto lengthSamples = irSampleCount (frame, sampleRate);
    const auto fadeSamples = static_cast<std::size_t> (std::llround (irFadeOutSeconds * sampleRate));
    const auto evaluationEnd = lengthSamples > fadeSamples ? lengthSamples - fadeSamples : std::size_t { 0 };

    const auto samples = waveform.size();
    const auto fftSize = nextPowerOfTwo (samples + std::max<std::size_t> (2, static_cast<std::size_t> (std::llround (paddingSeconds * sampleRate))));
    const auto before = (fftSize - samples) / 2;
    const Fft fft (static_cast<unsigned> (std::countr_zero (fftSize)));
    const detail::BandFilterTable filters (fftSize, sampleRate, weights);

    if (stopped())
        return std::nullopt;

    std::vector<std::complex<double>> spectrum (fftSize);
    for (std::size_t n = 0; n < samples; ++n)
        spectrum[n] = static_cast<double> (waveform[n]);
    fft.forward (spectrum);
    if (stopped())
        return std::nullopt;

    std::vector<std::complex<double>> bands (fftSize);
    std::vector<double> energies (fftSize);
    for (std::size_t pair = 0; pair < bandCount; pair += 2)
    {
        for (std::size_t k = 0; k < fftSize; ++k)
            bands[k] = spectrum[k] * std::complex<double> { filters.at (pair, k), filters.at (pair + 1, k) };
        fft.inverse (bands);
        if (stopped())
            return std::nullopt;

        for (std::size_t band = pair; band < std::min (pair + 2, bandCount); ++band)
        {
            // Sample n of the IR is at buffer index n mod fftSize; keep
            // n = -before .. fftSize - before - 1.
            for (std::size_t i = 0; i < fftSize; ++i)
            {
                const auto index = (i + fftSize - before) % fftSize;
                const auto value = band == pair ? bands[index].real() : bands[index].imag();
                energies[i] = value * value;
            }
            analyzeBand (energies, before, evaluationEnd, sampleRate, analysis.bands[band], analysis.edcDb[band], analysis.edcStepSeconds);
            if (stopped())
                return std::nullopt;
        }
    }
    return analysis;
}
} // namespace

std::optional<DecayAnalysis> analyzeDecay (std::span<const float> waveform, double sampleRateHz, double lengthSeconds,
                                           const AnalysisStopCheck& shouldStop)
{
    return decayOfBands (waveform, sampleRateHz, lengthSeconds, [] (double frequencyHz) { return analysisBandWeights (frequencyHz); },
                         simulationBandCount, shouldStop);
}

std::optional<DecayAnalysis> analyzeLowDecay (std::span<const float> waveform, double sampleRateHz, double lengthSeconds, std::size_t bandCount,
                                              const AnalysisStopCheck& shouldStop)
{
    return decayOfBands (waveform, sampleRateHz, lengthSeconds, [] (double frequencyHz) { return lowDecayBandWeights (frequencyHz); },
                         std::min (bandCount, lowDecayBandCount), shouldStop);
}

void thirdOctaveSpectrum (std::span<const float> waveform, double sampleRateHz, std::vector<double>& frequenciesHz, std::vector<double>& levelsDb)
{
    frequenciesHz.clear();
    levelsDb.clear();
    const auto sampleRate = clampSampleRate (sampleRateHz);

    // At least 1 Hz between FFT bins, so that the lowest bands hold bins.
    const auto fftSize = nextPowerOfTwo (std::max (waveform.size(), static_cast<std::size_t> (std::ceil (sampleRate))));
    const Fft fft (static_cast<unsigned> (std::countr_zero (fftSize)));
    std::vector<std::complex<double>> spectrum (fftSize);
    for (std::size_t n = 0; n < waveform.size(); ++n)
        spectrum[n] = static_cast<double> (waveform[n]);
    fft.forward (spectrum);

    const auto binHz = sampleRate / static_cast<double> (fftSize);
    for (int k = -17;; ++k)
    {
        const auto centre = 1000.0 * std::pow (2.0, k / 3.0);
        const auto lower = centre * std::pow (2.0, -1.0 / 6.0);
        const auto upper = centre * std::pow (2.0, 1.0 / 6.0);
        if (upper > 0.5 * sampleRate)
            break;
        const auto first = static_cast<std::size_t> (std::ceil (lower / binHz));
        const auto last = static_cast<std::size_t> (std::ceil (upper / binHz)); // exclusive
        if (last <= first)
            continue;
        double sum = 0.0;
        for (std::size_t bin = first; bin < last; ++bin)
            sum += std::norm (spectrum[bin]);
        const auto mean = sum / static_cast<double> (last - first);
        frequenciesHz.push_back (centre);
        levelsDb.push_back (mean > 0.0 ? 10.0 * std::log10 (mean) : edcFloorDb);
    }
}

AcousticAnalysis analyzeImpulseResponse (const ImpulseResponse& response, IrChannel channel)
{
    return *analyzeImpulseResponse (response, channel, {});
}

std::optional<AcousticAnalysis> analyzeImpulseResponse (const ImpulseResponse& response, IrChannel channel, const AnalysisStopCheck& shouldStop)
{
    const auto stopped = [&shouldStop] { return shouldStop && shouldStop(); };
    AcousticAnalysis analysis;
    analysis.firstReflectionSeconds = response.firstReflectionSeconds;
    if (! response.accepted)
        return analysis;

    const auto sampleRate = response.sampleRateHz;
    const auto whole = combineParts (response, channel, true);
    auto decay = analyzeDecay (whole, sampleRate, response.timeFrame.lengthSeconds, shouldStop);
    if (! decay)
        return std::nullopt;
    analysis.decay = std::move (*decay);

    const auto boundary = static_cast<std::size_t> (std::llround (c80BoundarySeconds * sampleRate));
    const auto split = std::min (boundary, whole.size());
    analysis.c80Db = ratioDb (sumOfSquares (std::span<const float> (whole).first (split)),
                              sumOfSquares (std::span<const float> (whole).subspan (split)));

    const auto& direct = response.direct[channelIndex (channel)];
    const auto wet = combineParts (response, channel, false);
    analysis.directToReverberantDb = ratioDb (sumOfSquares (direct), sumOfSquares (wet));

    // Band energies of both parts through one FFT: z = direct + j wet.
    const auto length = std::max (direct.size(), wet.size());
    if (length > 0)
    {
        const auto fftSize = nextPowerOfTwo (length);
        const Fft fft (static_cast<unsigned> (std::countr_zero (fftSize)));
        const detail::BandFilterTable filters (fftSize, sampleRate, [] (double frequencyHz) { return analysisBandWeights (frequencyHz); });
        if (stopped())
            return std::nullopt;
        std::vector<std::complex<double>> z (fftSize);
        for (std::size_t n = 0; n < direct.size(); ++n)
            z[n] += static_cast<double> (direct[n]);
        for (std::size_t n = 0; n < wet.size(); ++n)
            z[n] += std::complex<double> { 0.0, static_cast<double> (wet[n]) };
        fft.forward (z);
        if (stopped())
            return std::nullopt;

        SimulationBands directEnergy {};
        SimulationBands wetEnergy {};
        for (std::size_t k = 0; k < fftSize; ++k)
        {
            const auto mirror = std::conj (z[(fftSize - k) % fftSize]);
            const auto directBin = 0.5 * (z[k] + mirror);
            const auto wetBin = std::complex<double> { 0.0, -0.5 } * (z[k] - mirror);
            for (std::size_t band = 0; band < simulationBandCount; ++band)
            {
                const auto h = filters.at (band, k);
                directEnergy[band] += h * h * std::norm (directBin);
                wetEnergy[band] += h * h * std::norm (wetBin);
            }
        }
        for (std::size_t band = 0; band < simulationBandCount; ++band)
            analysis.directToReverberantBandsDb[band] = ratioDb (directEnergy[band], wetEnergy[band]);
    }

    if (stopped())
        return std::nullopt;
    thirdOctaveSpectrum (whole, sampleRate, analysis.thirdOctaveFrequenciesHz, analysis.thirdOctaveLevelsDb);
    return analysis;
}

SimulationBands sabineReverberationTimeSeconds (const RoomModel& room, const Medium& medium) noexcept
{
    const auto volume = room.volume();
    const auto m = airDecayPerMetre (medium);
    SimulationBands result {};
    for (std::size_t band = 0; band < simulationBandCount; ++band)
    {
        double area = 0.0;
        for (const auto face : allFaces)
            area += room.faceArea (face) * room.material (face).simulationAbsorption()[band];
        result[band] = 24.0 * std::numbers::ln10 * volume / (medium.speedOfSound() * (area + 4.0 * m[band] * volume));
    }
    return result;
}

SimulationBands eyringReverberationTimeSeconds (const RoomModel& room, const Medium& medium) noexcept
{
    const auto volume = room.volume();
    const auto surface = room.surfaceArea();
    const auto m = airDecayPerMetre (medium);
    SimulationBands result {};
    for (std::size_t band = 0; band < simulationBandCount; ++band)
    {
        double area = 0.0;
        for (const auto face : allFaces)
            area += room.faceArea (face) * room.material (face).simulationAbsorption()[band];
        const auto mean = area / surface;
        if (! (mean < 1.0))
            continue;
        result[band] = 24.0 * std::numbers::ln10 * volume / (medium.speedOfSound() * (-surface * std::log (1.0 - mean) + 4.0 * m[band] * volume));
    }
    return result;
}

} // namespace spatial
