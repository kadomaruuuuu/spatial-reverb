// Checks that leak detection really works in the asan preset: this program
// loses the only pointer to a block of memory, so LeakSanitizer must report
// it when the program exits. ctest passes this test only when that report
// appears. Leak detection needs ptrace and can be blocked in some sandboxes;
// there this test fails, which shows that leaks are not being checked.

#include <cstdio>
#include <cstdlib>

namespace
{
// volatile keeps the compiler from removing the allocation.
void* volatile lostPointer = nullptr;
} // namespace

int main()
{
    lostPointer = std::malloc (64);
    lostPointer = nullptr;

    std::puts ("the leaked block is no longer reachable");
    return 0;
}
