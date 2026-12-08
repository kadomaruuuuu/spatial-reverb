#include <spatial/AcousticAnalyzer.h>
#include <spatial/AcousticMaterial.h>
#include <spatial/ImpulseResponseGenerator.h>
#include <spatial/RandomStream.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <vector>

using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;
using spatial::IrChannel;
using spatial::SimulationBands;
using spatial::simulationBandCount;

namespace
{
constexpr double sampleRate = 48000.0;

// White Gaussian noise with an exponential envelope of the given RT60
// (the same in every band), plus a constant noise floor relative to the
// power at t = 0. The last 20 ms fade out like an IR.
std::vector<float> decayingNoise (double reverberationSeconds, double lengthSeconds, double floorDb = -400.0, std::uint64_t seed = 1)
{
    spatial::RandomStream random (seed, 7);
    const auto gaussian = [&random] {
        const auto u = 1.0 - random.nextDouble();
        const auto v = random.nextDouble();
        return std::sqrt (-2.0 * std::log (u)) * std::cos (2.0 * std::numbers::pi * v);
    };
    const auto samples = static_cast<std::size_t> (std::llround (lengthSeconds * sampleRate));
    const auto floorAmplitude = std::pow (10.0, floorDb / 20.0);
    std::vector<float> waveform (samples);
    for (std::size_t n = 0; n < samples; ++n)
    {
        const auto t = static_cast<double> (n) / sampleRate;
        const auto envelope = std::pow (10.0, -3.0 * t / reverberationSeconds);
        auto value = 0.01 * (envelope * gaussian() + floorAmplitude * gaussian());
        const auto fromEnd = lengthSeconds - t;
        if (fromEnd < 0.02)
            value *= 0.5 - 0.5 * std::cos (std::numbers::pi * fromEnd / 0.02);
        waveform[n] = static_cast<float> (value);
    }
    return waveform;
}

spatial::ImpulseResponse responseOf (std::vector<float> direct, std::vector<float> late, double lengthSeconds)
{
    spatial::ImpulseResponse response;
    response.accepted = true;
    response.sampleRateHz = sampleRate;
    response.timeFrame = { 0.01, lengthSeconds };
    for (const auto channel : spatial::allIrChannels)
    {
        response.direct[spatial::channelIndex (channel)] = direct;
        response.late[spatial::channelIndex (channel)] = late;
    }
    response.firstReflectionSeconds = 0.0123;
    return response;
}
} // namespace

TEST_CASE ("The analysis band filters are power complementary", "[core][analysis]")
{
    for (auto frequencyHz = 1.0; frequencyHz < 48000.0; frequencyHz *= 1.01)
    {
        auto power = 0.0;
        for (const auto weight : spatial::analysisBandWeights (frequencyHz))
        {
            CHECK (weight >= 0.0);
            power += weight * weight;
        }
        CHECK_THAT (power, WithinAbs (1.0, 1e-12));
    }
    for (std::size_t band = 0; band < simulationBandCount; ++band)
        CHECK (spatial::analysisBandWeights (spatial::exactBandFrequenciesHz[band])[band] == 1.0);
}

TEST_CASE ("T30, T20 and EDT of an exponential decay are its RT60", "[core][analysis]")
{
    // One noise decay measures its RT60 with a random error: over 64 seeds
    // the standard deviation of T30 was 0.3-6.7 % and of EDT 1-20 %
    // (largest in the low bands and for short decays, which hold the fewest
    // independent samples), while the means stayed within 1.6 % (T30) and
    // 6.4 % (EDT, 125 Hz at RT60 0.4 s). So the mean over 16 seeds is
    // compared with RT60: it passes within 4 standard errors (the same rule
    // as the ray tracing tests), or within 1 %.
    constexpr int seeds = 16;
    for (const auto reverberationSeconds : { 0.4, 1.0, 2.5 })
    {
        CAPTURE (reverberationSeconds);
        const auto lengthSeconds = std::min (10.0, 1.1 * reverberationSeconds + 0.3);
        // [measure][band][seed]: measured / RT60.
        std::array<std::array<std::vector<double>, simulationBandCount>, 3> ratios;
        for (std::uint64_t seed = 1; seed <= seeds; ++seed)
        {
            const auto decay = spatial::analyzeDecay (decayingNoise (reverberationSeconds, lengthSeconds, -400.0, seed), sampleRate, lengthSeconds);
            for (std::size_t band = 0; band < simulationBandCount; ++band)
            {
                CAPTURE (seed, band);
                const auto& result = decay.bands[band];
                CHECK (result.decayRangeDb > 45.0);
                REQUIRE (result.t30Seconds.has_value());
                REQUIRE (result.t20Seconds.has_value());
                REQUIRE (result.edtSeconds.has_value());
                CHECK (spatial::reverberationTimeSeconds (result) == result.t30Seconds);
                ratios[0][band].push_back (*result.t30Seconds / reverberationSeconds);
                ratios[1][band].push_back (*result.t20Seconds / reverberationSeconds);
                ratios[2][band].push_back (*result.edtSeconds / reverberationSeconds);

                // The EDC starts near 0 dB (the filters spread a little
                // energy before t = 0, which EDC(start) includes) and never
                // rises.
                const auto& edc = decay.edcDb[band];
                REQUIRE (! edc.empty());
                CHECK (edc.front() <= 0.0f);
                CHECK (edc.front() > -0.5f);
                for (std::size_t i = 1; i < edc.size(); ++i)
                    CHECK (edc[i] <= edc[i - 1]);
            }
        }
        for (std::size_t measure = 0; measure < ratios.size(); ++measure)
        {
            for (std::size_t band = 0; band < simulationBandCount; ++band)
            {
                const auto& values = ratios[measure][band];
                auto mean = 0.0;
                for (const auto value : values)
                    mean += value / seeds;
                auto variance = 0.0;
                for (const auto value : values)
                    variance += (value - mean) * (value - mean) / (seeds - 1);
                const auto standardError = std::sqrt (variance / seeds);
                CAPTURE (measure, band, mean, standardError);
                CHECK (std::abs (mean - 1.0) <= std::max (4.0 * standardError, 0.01));
            }
        }
    }
}

TEST_CASE ("A noise floor ends the decay range, but not the reverberation time", "[core][analysis]")
{
    constexpr double reverberationSeconds = 1.0;
    constexpr double lengthSeconds = 2.0;

    // Floor 70 dB below the start: T30 still measured and close to RT60.
    const auto deep = spatial::analyzeDecay (decayingNoise (reverberationSeconds, lengthSeconds, -70.0), sampleRate, lengthSeconds);
    for (std::size_t band = 2; band < simulationBandCount; ++band)
    {
        CAPTURE (band);
        const auto& result = deep.bands[band];
        CHECK (result.decayRangeDb > 45.0);
        REQUIRE (result.t30Seconds.has_value());
        CHECK_THAT (*result.t30Seconds, WithinRel (reverberationSeconds, 0.05));
    }

    // Floor 30 dB below the start: neither T30 nor T20, EDT still.
    const auto shallow = spatial::analyzeDecay (decayingNoise (reverberationSeconds, lengthSeconds, -30.0), sampleRate, lengthSeconds);
    for (std::size_t band = 0; band < simulationBandCount; ++band)
    {
        CAPTURE (band);
        const auto& result = shallow.bands[band];
        CHECK (result.decayRangeDb < 35.0);
        CHECK (! result.t30Seconds.has_value());
        CHECK (! result.t20Seconds.has_value());
        CHECK (! spatial::reverberationTimeSeconds (result).has_value());
        CHECK (result.edtSeconds.has_value());
    }
}

TEST_CASE ("An IR far shorter than its decay gives no reverberation time", "[core][analysis]")
{
    // RT60 3 s cut at 0.6 s: the level falls only 12 dB inside the IR.
    const auto decay = spatial::analyzeDecay (decayingNoise (3.0, 0.6), sampleRate, 0.6);
    for (std::size_t band = 0; band < simulationBandCount; ++band)
    {
        CAPTURE (band);
        CHECK (! decay.bands[band].t30Seconds.has_value());
        CHECK (! decay.bands[band].t20Seconds.has_value());
    }
}

TEST_CASE ("A silent IR has no decay", "[core][analysis]")
{
    const std::vector<float> silence (48000, 0.0f);
    const auto decay = spatial::analyzeDecay (silence, sampleRate, 1.0);
    for (const auto& band : decay.bands)
    {
        CHECK (band.decayRangeDb == 0.0);
        CHECK (! band.t30Seconds.has_value());
        CHECK (! band.edtSeconds.has_value());
        CHECK (! band.c80Db.has_value());
        CHECK (band.energy == 0.0);
    }
    const auto empty = spatial::analyzeDecay ({}, sampleRate, 1.0);
    CHECK (empty.bands[3].decayRangeDb == 0.0);
}

TEST_CASE ("C80 and the direct-to-reverberant ratio of two equal impulses", "[core][analysis]")
{
    // Direct sound at t = 0 and one reflection of the same size at 0.1 s:
    // C80 and D/R are 0 dB, broadband and in every band.
    constexpr double lengthSeconds = 0.5;
    std::vector<float> direct (1, 1.0f);
    std::vector<float> late (static_cast<std::size_t> (0.1 * sampleRate) + 1, 0.0f);
    late.back() = 1.0f;
    const auto analysis = spatial::analyzeImpulseResponse (responseOf (direct, late, lengthSeconds));

    REQUIRE (analysis.c80Db.has_value());
    CHECK_THAT (*analysis.c80Db, WithinAbs (0.0, 1e-6));
    REQUIRE (analysis.directToReverberantDb.has_value());
    CHECK_THAT (*analysis.directToReverberantDb, WithinAbs (0.0, 1e-6));
    for (std::size_t band = 0; band < simulationBandCount; ++band)
    {
        CAPTURE (band);
        REQUIRE (analysis.directToReverberantBandsDb[band].has_value());
        CHECK_THAT (*analysis.directToReverberantBandsDb[band], WithinAbs (0.0, 1e-6));
        // The band filters spread each impulse a little in time.
        REQUIRE (analysis.decay.bands[band].c80Db.has_value());
        CHECK_THAT (*analysis.decay.bands[band].c80Db, WithinAbs (0.0, 0.2));
    }
    REQUIRE (analysis.firstReflectionSeconds.has_value());
    CHECK (*analysis.firstReflectionSeconds == 0.0123);

    // Without any energy after the direct sound, D/R and C80 are missing.
    const auto dryOnly = spatial::analyzeImpulseResponse (responseOf (direct, {}, lengthSeconds));
    CHECK (! dryOnly.directToReverberantDb.has_value());
    CHECK (! dryOnly.c80Db.has_value());
}

TEST_CASE ("The third-octave spectrum of a unit impulse is flat at 0 dB", "[core][analysis]")
{
    std::vector<float> impulse (1000, 0.0f);
    impulse[0] = 1.0f;
    std::vector<double> frequencies, levels;
    spatial::thirdOctaveSpectrum (impulse, sampleRate, frequencies, levels);
    REQUIRE (frequencies.size() == levels.size());
    REQUIRE (frequencies.size() >= 30);
    CHECK (frequencies.front() < 25.0);
    CHECK (frequencies.back() * std::pow (2.0, 1.0 / 6.0) <= 0.5 * sampleRate);
    for (const auto level : levels)
        CHECK_THAT (level, WithinAbs (0.0, 1e-9));
}

TEST_CASE ("Sabine and Eyring follow their formulas", "[core][analysis]")
{
    spatial::MaterialBands absorption {};
    absorption.fill (0.2);
    std::array<spatial::AcousticMaterial, spatial::faceCount> materials;
    materials.fill (spatial::makeCustomMaterial ("test", absorption, 0.0));
    const spatial::RoomModel room ({ 10.0, 8.0, 4.0 }, materials);
    const spatial::Medium medium;

    const auto sabine = spatial::sabineReverberationTimeSeconds (room, medium);
    const auto eyring = spatial::eyringReverberationTimeSeconds (room, medium);
    const auto volume = room.volume();
    const auto surface = room.surfaceArea();
    const auto c = medium.speedOfSound();
    for (std::size_t band = 0; band < simulationBandCount; ++band)
    {
        CAPTURE (band);
        const auto alpha = room.material (spatial::Face::left).simulationAbsorption()[band];
        const auto m = medium.airAbsorptionDecibelsPerMetre()[band] * std::numbers::ln10 / 10.0;
        CHECK_THAT (sabine[band], WithinRel (24.0 * std::numbers::ln10 * volume / (c * (surface * alpha + 4.0 * m * volume)), 1e-12));
        CHECK_THAT (eyring[band], WithinRel (24.0 * std::numbers::ln10 * volume / (c * (-surface * std::log (1.0 - alpha) + 4.0 * m * volume)), 1e-12));
        CHECK (eyring[band] < sabine[band]);
    }

    absorption.fill (1.0);
    materials.fill (spatial::makeCustomMaterial ("test", absorption, 0.0));
    const auto anechoic = spatial::eyringReverberationTimeSeconds (spatial::RoomModel ({ 10.0, 8.0, 4.0 }, materials), medium);
    for (const auto value : anechoic)
        CHECK (value == 0.0);
}

TEST_CASE ("The analysis stops part way when asked to, and gives the same values when not", "[core][analysis]")
{
    const auto lengthSeconds = 1.0;
    std::vector<float> direct (10, 0.0f);
    direct[0] = 1.0f;
    const auto response = responseOf (direct, decayingNoise (0.8, lengthSeconds), lengthSeconds);
    const auto whole = spatial::analyzeImpulseResponse (response);

    // Never stopped: the same values as the analysis without a stop check.
    auto points = 0;
    const auto kept = spatial::analyzeImpulseResponse (response, IrChannel::mono, [&points] {
        ++points;
        return false;
    });
    REQUIRE (kept.has_value());
    for (std::size_t band = 0; band < simulationBandCount; ++band)
    {
        CAPTURE (band);
        CHECK (kept->decay.bands[band].t30Seconds == whole.decay.bands[band].t30Seconds);
        CHECK (kept->decay.bands[band].edtSeconds == whole.decay.bands[band].edtSeconds);
        CHECK (kept->decay.edcDb[band] == whole.decay.edcDb[band]);
        CHECK (kept->directToReverberantBandsDb[band] == whole.directToReverberantBandsDb[band]);
    }
    CHECK (kept->c80Db == whole.c80Db);
    CHECK (kept->thirdOctaveLevelsDb == whole.thirdOctaveLevelsDb);
    // The decay: after the transforms (2), after each band pair (4) and
    // each band (8); then 2 for the band energies and 1 before the spectrum.
    CHECK (points == 17);

    // Stopped at each of those points: nothing.
    for (auto stopAt = 1; stopAt <= points; ++stopAt)
    {
        auto asked = 0;
        const auto stopped = spatial::analyzeImpulseResponse (response, IrChannel::mono, [&] { return ++asked == stopAt; });
        CAPTURE (stopAt);
        CHECK_FALSE (stopped.has_value());
        CHECK (asked == stopAt);
    }
}

// ---------------------------------------------------------------------------
// The low-frequency decay (LF-Step 7b, owner's decision 2026-12-08;
// docs/acoustic-model.md 8.14).

TEST_CASE ("The low decay band filters are power complementary and share their upper bands with the analysis bands", "[core][analysis]")
{
    using spatial::lowDecayBandCount;
    const auto power = [] (double weight) { return weight * weight; };
    for (auto frequencyHz = 1.0; frequencyHz < 48000.0; frequencyHz *= 1.01)
    {
        CAPTURE (frequencyHz);
        const auto low = spatial::lowDecayBandWeights (frequencyHz);
        const auto analysis = spatial::analysisBandWeights (frequencyHz);
        auto sum = 0.0;
        for (std::size_t band = 0; band < simulationBandCount; ++band)
        {
            CHECK (low[band] >= 0.0);
            sum += power (low[band]);
            // Nothing beyond the band above 500 Hz.
            if (band > lowDecayBandCount)
                CHECK (low[band] == 0.0);
        }
        CHECK_THAT (sum, WithinAbs (1.0, 1e-12));
        // 250 and 500 Hz are the analysis bands 250 and 500 Hz, to the bit;
        // the band above them holds the analysis bands from 1 kHz up.
        CHECK (low[3] == analysis[1]);
        CHECK (low[4] == analysis[2]);
        auto above = 0.0;
        for (std::size_t band = 3; band < simulationBandCount; ++band)
            above += power (analysis[band]);
        CHECK_THAT (power (low[lowDecayBandCount]), WithinAbs (above, 1e-12));
        // 125 Hz is the analysis band 125 Hz above its own lower crossover
        // (89 Hz plus 1/6 octave), and starts there instead of at 0 Hz.
        if (frequencyHz >= spatial::lowDecayBandLowerEdgeHz (2) * std::pow (2.0, 1.0 / 6.0))
            CHECK (low[2] == analysis[0]);
        if (frequencyHz <= spatial::lowDecayBandLowerEdgeHz (2) * std::pow (2.0, -1.0 / 6.0))
            CHECK (low[2] == 0.0);
    }
    for (std::size_t band = 0; band < lowDecayBandCount; ++band)
        CHECK (spatial::lowDecayBandWeights (spatial::lowDecayExactFrequenciesHz[band])[band] == 1.0);
    // The 31.5 Hz band reaches down to 0 Hz.
    CHECK (spatial::lowDecayBandWeights (0.5)[0] == 1.0);
}

TEST_CASE ("The low decay bands shown are those whose lower edge is below the crossover", "[core][analysis]")
{
    CHECK (spatial::lowDecayBandLowerEdgeHz (0) == 0.0);
    CHECK_THAT (spatial::lowDecayBandLowerEdgeHz (1), WithinRel (44.668359215096, 1e-12));
    CHECK_THAT (spatial::lowDecayBandLowerEdgeHz (2), WithinRel (89.125093813375, 1e-12));
    CHECK_THAT (spatial::lowDecayBandLowerEdgeHz (3), WithinRel (177.82794100389, 1e-12));
    CHECK_THAT (spatial::lowDecayBandLowerEdgeHz (4), WithinRel (354.81338923358, 1e-12));
    // f_c from 80 to 500 Hz (CrossoverSettings).
    CHECK (spatial::lowDecayBandCountBelow (80.0) == 2);
    CHECK (spatial::lowDecayBandCountBelow (89.0) == 2);
    CHECK (spatial::lowDecayBandCountBelow (90.0) == 3);
    CHECK (spatial::lowDecayBandCountBelow (100.0) == 3);
    CHECK (spatial::lowDecayBandCountBelow (177.0) == 3);
    CHECK (spatial::lowDecayBandCountBelow (178.0) == 4);
    CHECK (spatial::lowDecayBandCountBelow (200.0) == 4);
    CHECK (spatial::lowDecayBandCountBelow (355.0) == 5);
    CHECK (spatial::lowDecayBandCountBelow (500.0) == 5);
    // At least the lowest band.
    CHECK (spatial::lowDecayBandCountBelow (0.0) == 1);
}

TEST_CASE ("T30, T20 and EDT of an exponential decay in the low decay bands are its RT60", "[core][analysis]")
{
    // As "T30, T20 and EDT of an exponential decay are its RT60": the mean
    // over 16 seeds within 4 standard errors of RT60, or within 1 %.
    using spatial::lowDecayBandCount;
    constexpr int seeds = 16;
    for (const auto reverberationSeconds : { 0.4, 1.0, 2.5 })
    {
        CAPTURE (reverberationSeconds);
        const auto lengthSeconds = std::min (10.0, 1.1 * reverberationSeconds + 0.3);
        std::array<std::array<std::vector<double>, lowDecayBandCount>, 3> ratios;
        for (std::uint64_t seed = 1; seed <= seeds; ++seed)
        {
            const auto decay = spatial::analyzeLowDecay (decayingNoise (reverberationSeconds, lengthSeconds, -400.0, seed), sampleRate, lengthSeconds,
                                                         lowDecayBandCount);
            REQUIRE (decay.has_value());
            for (std::size_t band = 0; band < lowDecayBandCount; ++band)
            {
                CAPTURE (seed, band);
                const auto& result = decay->bands[band];
                REQUIRE (result.t30Seconds.has_value());
                REQUIRE (result.t20Seconds.has_value());
                REQUIRE (result.edtSeconds.has_value());
                ratios[0][band].push_back (*result.t30Seconds / reverberationSeconds);
                ratios[1][band].push_back (*result.t20Seconds / reverberationSeconds);
                ratios[2][band].push_back (*result.edtSeconds / reverberationSeconds);
                const auto& edc = decay->edcDb[band];
                REQUIRE (! edc.empty());
                CHECK (edc.front() <= 0.0f);
                for (std::size_t i = 1; i < edc.size(); ++i)
                    CHECK (edc[i] <= edc[i - 1]);
            }
            // The band above 500 Hz and the rest are not analysed.
            for (std::size_t band = lowDecayBandCount; band < simulationBandCount; ++band)
            {
                CHECK (decay->edcDb[band].empty());
                CHECK_FALSE (decay->bands[band].t30Seconds.has_value());
            }
        }
        for (std::size_t measure = 0; measure < ratios.size(); ++measure)
        {
            for (std::size_t band = 0; band < lowDecayBandCount; ++band)
            {
                const auto& values = ratios[measure][band];
                auto mean = 0.0;
                for (const auto value : values)
                    mean += value / seeds;
                auto variance = 0.0;
                for (const auto value : values)
                    variance += (value - mean) * (value - mean) / (seeds - 1);
                const auto standardError = std::sqrt (variance / seeds);
                CAPTURE (measure, band, mean, standardError);
                CHECK (std::abs (mean - 1.0) <= std::max (4.0 * standardError, 0.01));
            }
        }
    }
}

TEST_CASE ("The low decay analyses only the bands asked for, the same as with all of them, and stops when asked to", "[core][analysis]")
{
    const auto lengthSeconds = 1.2;
    const auto waveform = decayingNoise (0.8, lengthSeconds);
    const auto all = spatial::analyzeLowDecay (waveform, sampleRate, lengthSeconds, spatial::lowDecayBandCount);
    REQUIRE (all.has_value());
    // More than there are: all of them.
    const auto more = spatial::analyzeLowDecay (waveform, sampleRate, lengthSeconds, simulationBandCount);
    REQUIRE (more.has_value());
    for (const std::size_t count : { std::size_t { 1 }, std::size_t { 2 }, std::size_t { 3 } })
    {
        CAPTURE (count);
        const auto some = spatial::analyzeLowDecay (waveform, sampleRate, lengthSeconds, count);
        REQUIRE (some.has_value());
        for (std::size_t band = 0; band < simulationBandCount; ++band)
        {
            CAPTURE (band);
            if (band < count)
            {
                CHECK (some->edcDb[band] == all->edcDb[band]);
                CHECK (some->bands[band].t30Seconds == all->bands[band].t30Seconds);
                CHECK (some->bands[band].edtSeconds == all->bands[band].edtSeconds);
            }
            else
            {
                CHECK (some->edcDb[band].empty());
                CHECK_FALSE (some->bands[band].t30Seconds.has_value());
            }
        }
    }
    for (std::size_t band = 0; band < simulationBandCount; ++band)
        CHECK (more->edcDb[band] == all->edcDb[band]);

    // Stopped at each point it asks: nothing.
    auto points = 0;
    REQUIRE (spatial::analyzeLowDecay (waveform, sampleRate, lengthSeconds, 3, [&points] {
                 ++points;
                 return false;
             }).has_value());
    CHECK (points > 0);
    for (auto stopAt = 1; stopAt <= points; ++stopAt)
    {
        auto asked = 0;
        CAPTURE (stopAt);
        CHECK_FALSE (spatial::analyzeLowDecay (waveform, sampleRate, lengthSeconds, 3, [&] { return ++asked == stopAt; }).has_value());
    }
}
