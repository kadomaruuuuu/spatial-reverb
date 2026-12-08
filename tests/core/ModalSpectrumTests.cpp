// The mode list of the low band's tab (LF-Step 7, docs/acoustic-model.md
// 8.13): the modes of the continuous rigid box without a grid, the level
// spectrum and the peaks with their prominence.

#include <spatial/ModalAnalyzer.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <cmath>
#include <complex>
#include <limits>
#include <numbers>
#include <vector>

using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace
{
constexpr double soundSpeed = 343.0;
const spatial::RoomDimensions validationRoom { 5.0, 4.0, 3.0 };

// Every mode up to the frequency, by brute force.
std::vector<spatial::RoomMode> everyMode (const spatial::RoomDimensions& room, double maximumHz)
{
    std::vector<spatial::RoomMode> modes;
    for (std::size_t mx = 0; mx < 40; ++mx)
        for (std::size_t my = 0; my < 40; ++my)
            for (std::size_t mz = 0; mz < 40; ++mz)
            {
                if (mx + my + mz == 0)
                    continue;
                const spatial::ModeOrder order { mx, my, mz };
                const auto frequency = spatial::continuousModeFrequencyHz (room, soundSpeed, order);
                if (frequency <= maximumHz)
                    modes.push_back ({ order, frequency, 0.0 });
            }
    std::sort (modes.begin(), modes.end(), [] (const spatial::RoomMode& a, const spatial::RoomMode& b) {
        if (a.continuousFrequencyHz != b.continuousFrequencyHz)
            return a.continuousFrequencyHz < b.continuousFrequencyHz;
        return a.order < b.order;
    });
    return modes;
}

spatial::LevelSpectrum spectrumOf (std::vector<double> levels, double binHz = 1.0)
{
    return { binHz, std::move (levels) };
}
} // namespace

TEST_CASE ("Mode list: the kind of a mode counts its non-zero numbers", "[modes]")
{
    CHECK (spatial::roomModeKind ({ 1, 0, 0 }) == spatial::RoomModeKind::axial);
    CHECK (spatial::roomModeKind ({ 0, 0, 3 }) == spatial::RoomModeKind::axial);
    CHECK (spatial::roomModeKind ({ 1, 2, 0 }) == spatial::RoomModeKind::tangential);
    CHECK (spatial::roomModeKind ({ 0, 1, 1 }) == spatial::RoomModeKind::tangential);
    CHECK (spatial::roomModeKind ({ 1, 1, 1 }) == spatial::RoomModeKind::oblique);
    CHECK (spatial::roomModeKind ({ 0, 0, 0 }) == spatial::RoomModeKind::axial);
}

TEST_CASE ("Mode list: continuous modes are every mode up to the frequency, lowest first", "[modes]")
{
    for (const auto maximumHz : { 34.3, 60.0, 120.0, 245.0 })
    {
        const auto expected = everyMode (validationRoom, maximumHz);
        const auto list = spatial::continuousRoomModes (validationRoom, soundSpeed, maximumHz, 100000);
        INFO ("up to " << maximumHz << " Hz");
        CHECK (list.totalCount == expected.size());
        REQUIRE (list.modes.size() == expected.size());
        for (std::size_t index = 0; index < expected.size(); ++index)
        {
            CHECK (list.modes[index].order == expected[index].order);
            CHECK (list.modes[index].continuousFrequencyHz == expected[index].continuousFrequencyHz);
            CHECK (std::isnan (list.modes[index].discreteFrequencyHz));
        }
    }

    // The first ones of the validation room (validation 3).
    const auto list = spatial::continuousRoomModes (validationRoom, soundSpeed, 60.0, 100);
    REQUIRE (list.modes.size() >= 3);
    CHECK (list.modes[0].order == spatial::ModeOrder { 1, 0, 0 });
    CHECK_THAT (list.modes[0].continuousFrequencyHz, WithinRel (34.3, 1e-14));
    CHECK (list.modes[1].order == spatial::ModeOrder { 0, 1, 0 });
    CHECK (list.modes[2].order == spatial::ModeOrder { 1, 1, 0 });
    // A mode exactly at the limit is kept: (1, 0, 0), 34.3 Hz.
    const auto first = spatial::continuousModeFrequencyHz (validationRoom, soundSpeed, { 1, 0, 0 });
    CHECK (spatial::continuousRoomModes (validationRoom, soundSpeed, first, 10).totalCount == 1);
}

TEST_CASE ("Mode list: continuous modes keep the lowest ones and count all", "[modes]")
{
    const auto expected = everyMode (validationRoom, 400.0);
    REQUIRE (expected.size() > 200);
    const auto list = spatial::continuousRoomModes (validationRoom, soundSpeed, 400.0, 200);
    CHECK (list.totalCount == expected.size());
    REQUIRE (list.modes.size() == 200);
    for (std::size_t index = 0; index < 200; ++index)
        CHECK (list.modes[index].order == expected[index].order);

    const auto none = spatial::continuousRoomModes (validationRoom, soundSpeed, 400.0, 0);
    CHECK (none.modes.empty());
    CHECK (none.totalCount == expected.size());
}

TEST_CASE ("Mode list: continuous modes of what is not a room are empty", "[modes]")
{
    CHECK (spatial::continuousRoomModes (validationRoom, soundSpeed, 0.0, 10).totalCount == 0);
    CHECK (spatial::continuousRoomModes (validationRoom, 0.0, 100.0, 10).totalCount == 0);
    CHECK (spatial::continuousRoomModes ({ 5.0, 0.0, 3.0 }, soundSpeed, 100.0, 10).totalCount == 0);
    CHECK (spatial::continuousRoomModes (validationRoom, std::numeric_limits<double>::quiet_NaN(), 100.0, 10).totalCount == 0);
    // Below the first mode.
    const auto below = spatial::continuousRoomModes (validationRoom, soundSpeed, 34.0, 10);
    CHECK (below.totalCount == 0);
    CHECK (below.modes.empty());
}

TEST_CASE ("Level spectrum: a unit impulse is 0 dB, the bins at most 1 Hz apart", "[modes]")
{
    std::vector<float> impulse (1000, 0.0f);
    impulse[0] = 1.0f;
    for (const auto rate : { 44100.0, 48000.0, 96000.0 })
    {
        const auto spectrum = spatial::levelSpectrum (impulse, rate, 500.0);
        INFO (rate << " Hz");
        REQUIRE (spectrum.binHz > 0.0);
        CHECK (spectrum.binHz <= 1.0);
        // The smallest power of two of at least fs.
        CHECK (rate / spectrum.binHz >= rate);
        CHECK (rate / spectrum.binHz < 2.0 * rate);
        REQUIRE (! spectrum.levelsDb.empty());
        CHECK (static_cast<double> (spectrum.levelsDb.size() - 1) * spectrum.binHz <= 500.0);
        CHECK (static_cast<double> (spectrum.levelsDb.size()) * spectrum.binHz > 500.0);
        for (const auto level : spectrum.levelsDb)
            CHECK_THAT (level, WithinAbs (0.0, 1e-9));
    }

    // A delayed impulse of 0.5 is -6.02 dB.
    std::vector<float> half (2000, 0.0f);
    half[37] = 0.5f;
    for (const auto level : spatial::levelSpectrum (half, 48000.0, 200.0).levelsDb)
        CHECK_THAT (level, WithinAbs (20.0 * std::log10 (0.5), 1e-9));
}

TEST_CASE ("Level spectrum: a long signal sets the length, and limits hold", "[modes]")
{
    // Longer than fs: the transform is the next power of two of the length.
    std::vector<float> longSignal (70000, 0.0f);
    longSignal[0] = 1.0f;
    const auto spectrum = spatial::levelSpectrum (longSignal, 48000.0, 1.0e6);
    CHECK_THAT (spectrum.binHz, WithinRel (48000.0 / 131072.0, 1e-15));
    // Up to the bins below fs / 2.
    CHECK (spectrum.levelsDb.size() == 65536);

    // Silence is the floor.
    const std::vector<float> silence (100, 0.0f);
    for (const auto level : spatial::levelSpectrum (silence, 48000.0, 100.0).levelsDb)
        CHECK (level == spatial::spectrumFloorDb);

    CHECK (spatial::levelSpectrum ({}, 48000.0, 100.0).levelsDb.empty());
    CHECK (spatial::levelSpectrum (longSignal, 0.0, 100.0).levelsDb.empty());
    CHECK (spatial::levelSpectrum (longSignal, std::numeric_limits<double>::infinity(), 100.0).levelsDb.empty());
    CHECK (spatial::levelSpectrum (longSignal, 48000.0, -1.0).levelsDb.empty());
    // 0 Hz keeps the bin at 0 Hz only.
    CHECK (spatial::levelSpectrum (longSignal, 48000.0, 0.0).levelsDb.size() == 1);
}

TEST_CASE ("Spectral peaks: the prominence decides, 3 dB kept and just below dropped", "[modes]")
{
    // Peaks at bins 3 (prominence exactly 3 dB), 7 (2.999 dB) and 11
    // (10 dB), on 1 Hz bins.
    const auto spectrum = spectrumOf ({ 0.0, 0.0, 1.0, 3.0, 1.0, 0.0, 1.0, 2.999, 1.0, 0.0, 5.0, 10.0, 5.0, 0.0, 0.0 });
    const auto peaks = spatial::findProminentPeaks (spectrum, 0.0, 14.0);
    REQUIRE (peaks.size() == 2);
    CHECK_THAT (peaks[0].prominenceDb, WithinAbs (3.0, 1e-12));
    CHECK_THAT (peaks[1].prominenceDb, WithinAbs (10.0, 1e-12));
    // Symmetric neighbours: the vertex is the bin.
    CHECK_THAT (peaks[0].frequencyHz, WithinAbs (3.0, 1e-12));
    CHECK_THAT (peaks[0].levelDb, WithinAbs (3.0, 1e-12));
    CHECK_THAT (peaks[1].frequencyHz, WithinAbs (11.0, 1e-12));

    // A threshold of 0 keeps all three.
    CHECK (spatial::findProminentPeaks (spectrum, 0.0, 14.0, 0.0).size() == 3);
    CHECK (spatial::modalPeakProminenceDb == 3.0);
}

TEST_CASE ("Spectral peaks: the prominence uses the higher of the two bases", "[modes]")
{
    // The peak at bin 6 (12 dB): on its left the levels fall to 2 dB before
    // the higher peak at bin 2 (20 dB); on its right to 0 dB at the end of
    // the range. Its prominence is 12 - max(2, 0) = 10 dB. The peak at bin
    // 2 is the highest: its bases are 0 (left end) and 0 (right end).
    const auto spectrum = spectrumOf ({ 0.0, 10.0, 20.0, 10.0, 2.0, 8.0, 12.0, 6.0, 0.0 });
    const auto peaks = spatial::findProminentPeaks (spectrum, 0.0, 8.0);
    REQUIRE (peaks.size() == 2);
    CHECK_THAT (peaks[0].prominenceDb, WithinAbs (20.0, 1e-12));
    CHECK_THAT (peaks[1].prominenceDb, WithinAbs (10.0, 1e-12));

    // A shoulder below its neighbour is no peak; a range that ends at a
    // rising level has no peak at its end.
    CHECK (spatial::findProminentPeaks (spectrumOf ({ 0.0, 1.0, 2.0, 3.0, 4.0 }), 0.0, 4.0, 0.0).empty());
    // The range cuts the spectrum: bins 4 to 8 only, the peak at bin 2 is
    // outside and the bases end at bin 4.
    const auto cut = spatial::findProminentPeaks (spectrum, 4.0, 8.0);
    REQUIRE (cut.size() == 1);
    CHECK_THAT (cut[0].frequencyHz, WithinAbs (6.0 + 0.5 * (8.0 - 6.0) / (8.0 - 24.0 + 6.0), 1e-12));
    CHECK_THAT (cut[0].prominenceDb, WithinAbs (10.0, 1e-12));
}

TEST_CASE ("Spectral peaks: a plateau counts once, and short ranges have none", "[modes]")
{
    const auto plateau = spatial::findProminentPeaks (spectrumOf ({ 0.0, 0.0, 6.0, 6.0, 0.0, 0.0 }), 0.0, 5.0);
    REQUIRE (plateau.size() == 1);
    CHECK_THAT (plateau[0].prominenceDb, WithinAbs (6.0, 1e-12));

    CHECK (spatial::findProminentPeaks (spectrumOf ({ 0.0, 5.0 }), 0.0, 1.0, 0.0).empty());
    CHECK (spatial::findProminentPeaks (spectrumOf ({ 0.0, 5.0, 0.0 }), 0.0, 1.0, 0.0).empty());
    CHECK (spatial::findProminentPeaks (spectrumOf ({ 0.0, 5.0, 0.0 }), 0.0, 2.0, 0.0).size() == 1);
    CHECK (spatial::findProminentPeaks (spectrumOf ({ 0.0, 5.0, 0.0 }), 2.0, 1.0, 0.0).empty());
    CHECK (spatial::findProminentPeaks ({}, 0.0, 10.0).empty());
}

TEST_CASE ("Spectral peaks: decaying modes are found at the maxima of their spectrum", "[modes]")
{
    // Two decaying modes, 41.3 and 57.8 Hz, T60 0.5 s (4.4 Hz wide at
    // -3 dB), 1 s at 48 kHz: the bins are 0.73 Hz apart. The tail of each
    // mode moves the maximum of the other (the 57.8 Hz one by about 0.4 Hz),
    // so the peaks are compared with the maxima of the signal's own
    // transform, evaluated directly every 0.005 Hz within 1 Hz of each.
    // Tolerance, decided before running: a tenth of a bin (0.073 Hz), for
    // the parabola through three bins of a peak 6 bins wide (its quartic
    // term, about 0.03 bins) and the slope the other mode adds.
    constexpr double rate = 48000.0;
    constexpr double decay = 6.9078 / 0.5;
    std::vector<float> signal (48000);
    for (std::size_t n = 0; n < signal.size(); ++n)
    {
        const auto t = static_cast<double> (n) / rate;
        signal[n] = static_cast<float> (std::exp (-decay * t)
                                        * (std::sin (2.0 * std::numbers::pi * 41.3 * t) + 0.5 * std::sin (2.0 * std::numbers::pi * 57.8 * t)));
    }
    const auto transformLevel = [&signal] (double frequencyHz) {
        // The discrete-time Fourier transform at the frequency, by a
        // rotating phasor renormalised every 1024 samples.
        const auto step = std::polar (1.0, -2.0 * std::numbers::pi * frequencyHz / rate);
        std::complex<double> phasor { 1.0, 0.0 };
        std::complex<double> sum {};
        for (std::size_t n = 0; n < signal.size(); ++n)
        {
            sum += static_cast<double> (signal[n]) * phasor;
            phasor *= step;
            if (n % 1024 == 1023)
                phasor /= std::abs (phasor);
        }
        return 20.0 * std::log10 (std::abs (sum));
    };
    const auto maximumNear = [&transformLevel] (double frequencyHz) {
        auto best = frequencyHz;
        auto bestLevel = -1.0e300;
        for (int step = -200; step <= 200; ++step)
        {
            const auto frequency = frequencyHz + 0.005 * step;
            const auto level = transformLevel (frequency);
            if (level > bestLevel)
            {
                bestLevel = level;
                best = frequency;
            }
        }
        return std::pair { best, bestLevel };
    };

    const auto spectrum = spatial::levelSpectrum (signal, rate, 110.0);
    const auto peaks = spatial::findProminentPeaks (spectrum, 20.0, 100.0);
    REQUIRE (peaks.size() == 2);
    for (const auto& [peak, nominal] : { std::pair { peaks[0], 41.3 }, std::pair { peaks[1], 57.8 } })
    {
        INFO ("the mode at " << nominal << " Hz");
        const auto [frequency, level] = maximumNear (nominal);
        INFO ("the transform's maximum " << frequency << " Hz, " << level << " dB");
        CHECK_THAT (peak.frequencyHz, WithinAbs (frequency, spectrum.binHz / 10.0));
        CHECK_THAT (peak.levelDb, WithinAbs (level, 0.05));
        CHECK (peak.prominenceDb >= spatial::modalPeakProminenceDb);
    }
    CHECK (peaks[0].levelDb > peaks[1].levelDb);
}
