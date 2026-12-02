#pragma once

// Runs a piece of test code as if it were on the audio thread.
//
// In the rtsan preset (Clang RealtimeSanitizer), the code runs inside a
// function marked [[clang::nonblocking]]. Any memory allocation, blocking
// lock or other real-time unsafe call made from it, however deep in the call
// stack, stops the test with an error. In other builds the code simply runs,
// so the same tests work everywhere.

#include <type_traits>
#include <utility>

namespace spatial::test
{

#if defined(SPATIAL_RTSAN) && SPATIAL_RTSAN
namespace detail
{
    // The compiler cannot prove that the callback is non-blocking, which is
    // exactly what the sanitizer checks at run time, so the compile-time
    // warning for this one call is silenced.
    #pragma clang diagnostic push
    #pragma clang diagnostic ignored "-Wfunction-effects"
    inline void callInRealtimeContext (void (*function) (void*), void* context) [[clang::nonblocking]]
    {
        function (context);
    }
    #pragma clang diagnostic pop
} // namespace detail
#endif

template <typename Function>
void runAsAudioThread (Function&& function)
{
#if defined(SPATIAL_RTSAN) && SPATIAL_RTSAN
    using Callable = std::remove_reference_t<Function>;
    detail::callInRealtimeContext ([] (void* context) { (*static_cast<Callable*> (context))(); },
                                   static_cast<void*> (&function));
#else
    std::forward<Function> (function)();
#endif
}

// True when the build checks real-time safety, i.e. when runAsAudioThread
// has an effect.
constexpr bool realtimeSafetyIsChecked() noexcept
{
#if defined(SPATIAL_RTSAN) && SPATIAL_RTSAN
    return true;
#else
    return false;
#endif
}

} // namespace spatial::test
