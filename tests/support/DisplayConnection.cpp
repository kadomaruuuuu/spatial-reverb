#include "DisplayConnection.h"

#include <cstdlib>

#if defined(__linux__)
    // Xlib defines macros such as Status, Bool and None, so it is included
    // only in this file and never together with JUCE.
    #include <X11/Xlib.h>
#endif

namespace spatial::test
{

DisplayConnection::DisplayConnection()
{
#if defined(__linux__)
    const auto* name = std::getenv ("DISPLAY");

    if (name == nullptr || *name == '\0')
    {
        currentState = State::notConfigured;
        return;
    }

    displayName = name;
    display = XOpenDisplay (name);
    currentState = display != nullptr ? State::connected : State::unreachable;
#else
    currentState = State::connected;
#endif
}

DisplayConnection::~DisplayConnection()
{
#if defined(__linux__)
    if (display != nullptr)
        XCloseDisplay (static_cast<Display*> (display));
#endif
}

bool DisplayConnection::isRequired()
{
#if defined(_MSC_VER)
    // C4996 suggests _dupenv_s; the value is only read here, once.
    #pragma warning(suppress : 4996)
#endif
    const auto* value = std::getenv ("SPATIAL_REQUIRE_DISPLAY");
    return value != nullptr && std::string (value) == "1";
}

std::string DisplayConnection::describe() const
{
    switch (currentState)
    {
        case State::notConfigured:
            return "DISPLAY is not set";
        case State::unreachable:
            return "DISPLAY=" + displayName + " is set, but the X server cannot be reached";
        case State::connected:
            return displayName.empty() ? std::string ("connected") : "DISPLAY=" + displayName + " (connected)";
    }

    return {};
}

bool DisplayConnection::windowIsViewable (std::uintptr_t windowId) const
{
#if defined(__linux__)
    if (display == nullptr || windowId == 0)
        return false;

    auto* x = static_cast<Display*> (display);

    // Make sure that everything the server has done so far is visible to
    // this connection before asking.
    XSync (x, False);

    XWindowAttributes attributes {};
    if (XGetWindowAttributes (x, static_cast<Window> (windowId), &attributes) == 0)
        return false;

    return attributes.map_state == IsViewable;
#else
    static_cast<void> (windowId);
    return false;
#endif
}

} // namespace spatial::test
