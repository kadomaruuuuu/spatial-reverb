#pragma once

#include <array>
#include <cstddef>
#include <vector>

namespace spatial
{

// The channels of an impulse response and of the energy histogram
// (docs/acoustic-model.md 5.3). The order is fixed: it is used as an index.
enum class IrChannel
{
    mono,
    left,
    right
};

inline constexpr std::size_t irChannelCount = 3;

inline constexpr std::array<IrChannel, irChannelCount> allIrChannels { IrChannel::mono, IrChannel::left, IrChannel::right };

[[nodiscard]] constexpr std::size_t channelIndex (IrChannel channel) noexcept { return static_cast<std::size_t> (channel); }

// One waveform per channel, indexed by channelIndex. The channels may have
// different lengths (each ends at its last non-zero sample).
using IrChannels = std::array<std::vector<float>, irChannelCount>;

} // namespace spatial
