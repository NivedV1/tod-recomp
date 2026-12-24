#include "game_state.h"

#include <cstdio>
#include <limits>
#include <sys/mman.h>
#include <unistd.h>

int main()
{
    int failures = 0;
    const auto check = [&](bool ok, const char* name) {
        std::printf("%s: %s\n", ok ? "PASS" : "FAIL", name);
        if (!ok) ++failures;
    };
    const size_t page = sysconf(_SC_PAGESIZE);
    void* memory = mmap(nullptr, page * 2, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (memory == MAP_FAILED) return 1;
    const auto address = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(memory));
    uint32_t word = 0;
    check(CompatGuestWrite32(address, 123) && CompatGuestRead32(address, &word) && word == 123, "word round trip");
    auto* floats = static_cast<float*>(memory);
    floats[0] = 1; floats[1] = 2; floats[2] = 3;
    float vec[3]{};
    check(CompatGuestReadVec3(address, vec) && vec[0] == 1 && vec[1] == 2 && vec[2] == 3, "vector read");
    check(mprotect(static_cast<char*>(memory) + page, page, PROT_NONE) == 0, "guard page");
    check(!CompatGuestIsReadable(address + page - 4, 8), "cross-page range rejected");
    check(!CompatGuestReadVec3(address + page - 4, vec) && vec[2] == 3, "partial read preserves output");
    check(!CompatGuestWrite32(address + page, 7), "guarded write rejected");
    check(!CompatGuestRead32(0, &word) && !CompatGuestIsReadable(0xfffffffc, 8), "invalid ranges rejected");
    check(mprotect(memory, page, PROT_READ) == 0 && !CompatGuestWrite32(address, 7), "read-only write rejected");
    munmap(memory, page * 2);
    check(!CompatGuestRead32(address, &word), "unmapped read rejected");
    const float identity[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    float point[3] = {0.5f, 0.5f, 0.5f};
    float x = 0, y = 0;
    check(CompatProjectWorldToScreen(point, identity, identity, 10, 20, 800, 600, &x, &y) && x == 610 && y == 170, "viewport projection");
    point[2] = -1;
    check(!CompatProjectWorldToScreen(point, identity, identity, 0, 0, 800, 600, &x, &y), "near-plane rejection");
    point[2] = std::numeric_limits<float>::quiet_NaN();
    check(!CompatProjectWorldToScreen(point, identity, identity, 0, 0, 800, 600, &x, &y), "nonfinite rejection");
    return failures ? 1 : 0;
}
