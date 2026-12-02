#include <spatial/Version.h>

#include <catch2/catch_test_macros.hpp>

#include <string>

TEST_CASE ("libraryVersion matches the version string", "[core][version]")
{
    const auto version = spatial::libraryVersion();
    const auto expected = std::to_string (version.major) + "." + std::to_string (version.minor) + "."
                        + std::to_string (version.patch);

    CHECK (spatial::libraryVersionString() == expected);
    CHECK (version.major >= 0);
    CHECK (version.minor >= 0);
    CHECK (version.patch >= 0);
}
