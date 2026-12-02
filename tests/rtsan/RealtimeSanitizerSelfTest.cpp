// Checks that the real-time safety check really works: this program
// allocates memory inside runAsAudioThread, so RealtimeSanitizer must stop it
// with an error. ctest expects this program to fail (WILL_FAIL). If it ever
// exits normally, the rtsan build would no longer detect anything.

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
