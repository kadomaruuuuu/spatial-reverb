#include <spatial/WavWriter.h>

#include <catch2/catch_test_macros.hpp>

#include <bit>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <span>
#include <string>
#include <vector>

namespace
{
std::uint32_t read32 (const std::vector<unsigned char>& bytes, std::size_t at)
{
    return static_cast<std::uint32_t> (bytes[at]) | (static_cast<std::uint32_t> (bytes[at + 1]) << 8)
           | (static_cast<std::uint32_t> (bytes[at + 2]) << 16) | (static_cast<std::uint32_t> (bytes[at + 3]) << 24);
}

std::uint16_t read16 (const std::vector<unsigned char>& bytes, std::size_t at)
{
    return static_cast<std::uint16_t> (bytes[at] | (bytes[at + 1] << 8));
}

std::string tag (const std::vector<unsigned char>& bytes, std::size_t at)
{
    return std::string (bytes.begin() + static_cast<std::ptrdiff_t> (at), bytes.begin() + static_cast<std::ptrdiff_t> (at + 4));
}

float sampleAt (const std::vector<unsigned char>& bytes, std::size_t at)
{
    return std::bit_cast<float> (read32 (bytes, at));
}
} // namespace

TEST_CASE ("A WAV file holds 32-bit float samples with fmt, fact and data chunks", "[core][wav]")
{
    const std::vector<float> left { 0.5f, -0.25f, 1.5f };
    const std::vector<float> right { 0.125f };
    const std::vector<std::span<const float>> channels { left, right };
    const auto bytes = spatial::encodeWavFloat32 (channels, 48000.0);

    // 12 (RIFF) + 26 (fmt) + 12 (fact) + 8 (data header) + 3 frames x 2 x 4.
    REQUIRE (bytes.size() == 12 + 26 + 12 + 8 + 24);
    CHECK (tag (bytes, 0) == "RIFF");
    CHECK (read32 (bytes, 4) == bytes.size() - 8);
    CHECK (tag (bytes, 8) == "WAVE");

    CHECK (tag (bytes, 12) == "fmt ");
    CHECK (read32 (bytes, 16) == 18);
    CHECK (read16 (bytes, 20) == 3); // WAVE_FORMAT_IEEE_FLOAT
    CHECK (read16 (bytes, 22) == 2);
    CHECK (read32 (bytes, 24) == 48000);
    CHECK (read32 (bytes, 28) == 48000 * 8);
    CHECK (read16 (bytes, 32) == 8);
    CHECK (read16 (bytes, 34) == 32);
    CHECK (read16 (bytes, 36) == 0);

    CHECK (tag (bytes, 38) == "fact");
    CHECK (read32 (bytes, 42) == 4);
    CHECK (read32 (bytes, 46) == 3);

    CHECK (tag (bytes, 50) == "data");
    CHECK (read32 (bytes, 54) == 24);
    // Interleaved; the shorter channel is padded with zeros. Values beyond
    // +-1 are kept (no normalisation, no clipping).
    const std::vector<float> expected { 0.5f, 0.125f, -0.25f, 0.0f, 1.5f, 0.0f };
    for (std::size_t i = 0; i < expected.size(); ++i)
        CHECK (sampleAt (bytes, 58 + 4 * i) == expected[i]);
}

TEST_CASE ("An empty WAV file, and the sample rate rounded to whole hertz", "[core][wav]")
{
    // A mono file of 0 frames, and one at 44100.4 Hz: rounded to 44100.
    const std::vector<float> none;
    const std::vector<std::span<const float>> empty { none };
    const auto silent = spatial::encodeWavFloat32 (empty, 44100.4);
    REQUIRE (silent.size() == 58);
    CHECK (read32 (silent, 24) == 44100);
    CHECK (read32 (silent, 46) == 0);
    CHECK (read32 (silent, 54) == 0);
}

TEST_CASE ("Bad input gives no WAV file", "[core][wav]")
{
    const std::vector<float> samples { 0.1f, 0.2f };
    const std::vector<std::span<const float>> one { samples };
    CHECK (spatial::encodeWavFloat32 ({}, 48000.0).empty());
    CHECK (spatial::encodeWavFloat32 (one, 0.0).empty());
    CHECK (spatial::encodeWavFloat32 (one, std::numeric_limits<double>::quiet_NaN()).empty());
    CHECK (spatial::encodeWavFloat32 (one, 1e12).empty());

    const std::vector<float> broken { 0.1f, std::numeric_limits<float>::infinity() };
    const std::vector<std::span<const float>> withInfinity { broken };
    CHECK (spatial::encodeWavFloat32 (withInfinity, 48000.0).empty());
    const std::vector<float> notANumber { std::numeric_limits<float>::quiet_NaN() };
    const std::vector<std::span<const float>> withNaN { notANumber };
    CHECK (spatial::encodeWavFloat32 (withNaN, 48000.0).empty());
}

TEST_CASE ("A WAV file is written to disk byte for byte", "[core][wav]")
{
    const std::vector<float> samples { 0.25f, -0.5f, 0.75f };
    const std::vector<std::span<const float>> channels { samples };
    const auto path = std::filesystem::temp_directory_path() / "spatial_wav_writer_test.wav";
    REQUIRE (spatial::writeWavFloat32 (path, channels, 96000.0));

    std::ifstream file (path, std::ios::binary);
    const std::vector<unsigned char> written ((std::istreambuf_iterator<char> (file)), std::istreambuf_iterator<char>());
    file.close();
    CHECK (written == spatial::encodeWavFloat32 (channels, 96000.0));
    std::filesystem::remove (path);

    // A folder that does not exist cannot be written to.
    CHECK_FALSE (spatial::writeWavFloat32 (std::filesystem::temp_directory_path() / "spatial-no-such-folder" / "x.wav", channels, 48000.0));
}
