#pragma once

#include <cstddef>
#include <filesystem>
#include <span>
#include <vector>

namespace spatial
{

// 32-bit float WAV files (docs/architecture.md 3.1, acoustic-model.md 5.5),
// written by hand: the RIFF header, a "fmt " chunk with the format tag 3
// (WAVE_FORMAT_IEEE_FLOAT) and cbSize 0, a "fact" chunk with the number of
// frames, and the "data" chunk with the samples interleaved, little-endian.
//
// Channels may have different lengths; the shorter ones are padded with
// zeros to the longest. The sample rate is rounded to a whole number of
// hertz.

// The bytes of the file. Empty when there are no channels or more than
// 65535 of them, when the sample rate is not in 1..4294967295 Hz, when a
// sample is not finite, or when the data would not fit in a RIFF file
// (4 GiB).
[[nodiscard]] std::vector<unsigned char> encodeWavFloat32 (std::span<const std::span<const float>> channels, double sampleRateHz);

// Writes the bytes of encodeWavFloat32 to the path. False when encoding
// fails or the file cannot be written completely.
[[nodiscard]] bool writeWavFloat32 (const std::filesystem::path& path, std::span<const std::span<const float>> channels, double sampleRateHz);

} // namespace spatial
