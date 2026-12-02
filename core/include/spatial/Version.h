#pragma once

#include <string_view>

namespace spatial
{

struct Version
{
    int major = 0;
    int minor = 0;
    int patch = 0;

    friend constexpr bool operator== (const Version&, const Version&) = default;
};

// Version of the spatial_core library. It follows the CMake project version.
[[nodiscard]] Version libraryVersion() noexcept;

// The same version as "major.minor.patch".
[[nodiscard]] std::string_view libraryVersionString() noexcept;

} // namespace spatial
