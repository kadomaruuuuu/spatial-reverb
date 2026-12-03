#include "spatial/WavWriter.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <limits>

namespace spatial
{

namespace
{
constexpr std::uint16_t formatIeeeFloat = 3;
constexpr std::uint16_t bytesPerSample = 4;

void put16 (std::vector<unsigned char>& bytes, std::uint16_t value)
{
    bytes.push_back (static_cast<unsigned char> (value & 0xffu));
    bytes.push_back (static_cast<unsigned char> ((value >> 8) & 0xffu));
}

void put32 (std::vector<unsigned char>& bytes, std::uint32_t value)
{
    for (int shift = 0; shift < 32; shift += 8)
        bytes.push_back (static_cast<unsigned char> ((value >> shift) & 0xffu));
}

void putTag (std::vector<unsigned char>& bytes, const char (&tag)[5])
{
    for (int i = 0; i < 4; ++i)
        bytes.push_back (static_cast<unsigned char> (tag[i]));
}
} // namespace

std::vector<unsigned char> encodeWavFloat32 (std::span<const std::span<const float>> channels, double sampleRateHz)
{
    if (channels.empty() || channels.size() > std::numeric_limits<std::uint16_t>::max())
        return {};

    const auto rate = std::round (sampleRateHz);
    if (! (rate >= 1.0 && rate <= static_cast<double> (std::numeric_limits<std::uint32_t>::max())))
        return {};

    std::size_t frames = 0;
    for (const auto& channel : channels)
    {
        frames = std::max (frames, channel.size());
        if (! std::all_of (channel.begin(), channel.end(), [] (float value) { return std::isfinite (value); }))
            return {};
    }

    const auto channelCount = static_cast<std::uint16_t> (channels.size());
    const auto blockAlign = static_cast<std::uint64_t> (channelCount) * bytesPerSample;
    const auto dataBytes = static_cast<std::uint64_t> (frames) * blockAlign;
    // RIFF size: "WAVE" + fmt (8 + 18) + fact (8 + 4) + data (8 + size).
    // The data size is a multiple of 4, so no pad byte is needed.
    const auto riffBytes = 4u + 26u + 12u + 8u + dataBytes;
    if (riffBytes > std::numeric_limits<std::uint32_t>::max() || frames > std::numeric_limits<std::uint32_t>::max()
        || rate * static_cast<double> (blockAlign) > static_cast<double> (std::numeric_limits<std::uint32_t>::max()))
        return {};

    const auto sampleRate = static_cast<std::uint32_t> (rate);
    std::vector<unsigned char> bytes;
    bytes.reserve (static_cast<std::size_t> (riffBytes) + 8);

    putTag (bytes, "RIFF");
    put32 (bytes, static_cast<std::uint32_t> (riffBytes));
    putTag (bytes, "WAVE");

    putTag (bytes, "fmt ");
    put32 (bytes, 18);
    put16 (bytes, formatIeeeFloat);
    put16 (bytes, channelCount);
    put32 (bytes, sampleRate);
    put32 (bytes, static_cast<std::uint32_t> (sampleRate * blockAlign)); // bytes per second
    put16 (bytes, static_cast<std::uint16_t> (blockAlign));
    put16 (bytes, 8 * bytesPerSample);
    put16 (bytes, 0); // cbSize

    putTag (bytes, "fact");
    put32 (bytes, 4);
    put32 (bytes, static_cast<std::uint32_t> (frames));

    putTag (bytes, "data");
    put32 (bytes, static_cast<std::uint32_t> (dataBytes));
    for (std::size_t frame = 0; frame < frames; ++frame)
        for (const auto& channel : channels)
            put32 (bytes, std::bit_cast<std::uint32_t> (frame < channel.size() ? channel[frame] : 0.0f));

    return bytes;
}

bool writeWavFloat32 (const std::filesystem::path& path, std::span<const std::span<const float>> channels, double sampleRateHz)
{
    const auto bytes = encodeWavFloat32 (channels, sampleRateHz);
    if (bytes.empty())
        return false;

    std::ofstream file (path, std::ios::binary | std::ios::trunc);
    if (! file)
        return false;
    file.write (reinterpret_cast<const char*> (bytes.data()), static_cast<std::streamsize> (bytes.size()));
    file.close();
    return file.good();
}

} // namespace spatial
