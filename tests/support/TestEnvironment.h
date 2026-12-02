#pragma once

#include <cstdlib>

namespace spatial::test
{

// True when windows can be opened (an X11 or Wayland display is set).
// macOS and Windows always have a desktop session when tests run.
inline bool displayIsAvailable()
{
#if defined(__linux__) || defined(__FreeBSD__)
    const auto isSet = [] (const char* name)
    {
        const auto* value = std::getenv (name);
        return value != nullptr && *value != '\0';
    };
    return isSet ("DISPLAY") || isSet ("WAYLAND_DISPLAY");
#else
    return true;
#endif
}

} // namespace spatial::test

// Skips (does not pass) a test that needs a display when there is none.
// ctest reports such tests as "Skipped".
#define SPATIAL_REQUIRE_DISPLAY()                                               \
    do                                                                          \
    {                                                                           \
        if (! spatial::test::displayIsAvailable())                              \
            SKIP ("no display (DISPLAY / WAYLAND_DISPLAY is not set)");         \
    } while (false)
