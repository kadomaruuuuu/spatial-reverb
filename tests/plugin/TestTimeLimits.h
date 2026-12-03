#pragma once

// The time limits of the offline wait in the tests (docs/threading-model.md
// 5).
//
// The tests of the limits themselves (offline tests 1 to 4) use 10 s per
// stage and 30 s for a convolver preparation scaled down with their ratio
// kept, on Draft quality with the speaker playback. The debug and sanitizer
// builds (-O0, ThreadSanitizer) generate IRs many times slower than the
// release build (docs/test-strategy.md 5.1), so they get 10 times longer
// limits.
//
// Every other test uses a generous limit: it is not about the limits, and in
// the sanitizer builds one heartbeat unit alone (the HRTF preparation of the
// headphone playback) took up to 2.9 s (AddressSanitizer).

#include <chrono>

namespace spatial::test
{

#if defined(NDEBUG)
inline constexpr int timeLimitScale = 1;
#else
inline constexpr int timeLimitScale = 10;
#endif

inline constexpr std::chrono::milliseconds stageLimit { 300 * timeLimitScale };
inline constexpr std::chrono::milliseconds convolverLimit { 900 * timeLimitScale };
inline constexpr std::chrono::milliseconds generousLimit { 120'000 };

[[nodiscard]] inline double seconds (std::chrono::milliseconds duration)
{
    return std::chrono::duration<double> (duration).count();
}

} // namespace spatial::test
