// Checks that the real-time safety check really works: this program
// allocates memory inside runAsAudioThread, so RealtimeSanitizer must stop it
// with its report. ctest passes this test only when that report appears. If
// the program ever runs to the end, the rtsan build no longer detects
// anything.

#include "AudioThread.h"

#include <cstdio>
#include <memory>

int main()
{
    static_assert (spatial::test::realtimeSafetyIsChecked(), "build this only in the rtsan preset");

    std::unique_ptr<float[]> leakedOnPurpose;
    spatial::test::runAsAudioThread ([&] { leakedOnPurpose = std::make_unique<float[]> (64); });

    std::puts ("RealtimeSanitizer did not stop the allocation");
    return 0;
}
