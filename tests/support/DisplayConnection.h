#pragma once

#include <cstdint>
#include <string>

namespace spatial::test
{

// A connection of the test's own to the display that JUCE draws on.
//
// On Linux JUCE has only an X11 back end (on a Wayland desktop it runs
// through XWayland), so the display is the X server named by DISPLAY.
// The connection is used to check that the server answers before a window
// test starts, and afterwards that the server really shows the window,
// instead of trusting JUCE's own view of it.
//
// On other platforms there is no such check: the state is always
// "connected" and windowIsViewable() cannot be used.
class DisplayConnection
{
public:
    enum class State
    {
        notConfigured, // DISPLAY is not set: window tests are skipped
        unreachable,   // DISPLAY is set, but no X server answers: window tests fail
        connected
    };

    DisplayConnection();
    ~DisplayConnection();

    DisplayConnection (const DisplayConnection&) = delete;
    DisplayConnection& operator= (const DisplayConnection&) = delete;

    [[nodiscard]] State state() const noexcept { return currentState; }

    // A short text for test messages, e.g. "DISPLAY=:0 (connected)".
    [[nodiscard]] std::string describe() const;

    // True when the X server reports the window as mapped and viewable
    // (map_state == IsViewable). Linux only; needs state() == connected.
    [[nodiscard]] bool windowIsViewable (std::uintptr_t windowId) const;

    static constexpr bool canCheckWindows() noexcept
    {
#if defined(__linux__)
        return true;
#else
        return false;
#endif
    }

private:
    void* display = nullptr; // ::Display*, kept opaque so that Xlib's macros stay out of the tests
    State currentState = State::notConfigured;
    std::string displayName;
};

} // namespace spatial::test
