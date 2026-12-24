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
    // Synthetic guest list and objects, independent of any game assets.
    auto* words = static_cast<uint32_t*>(memory);
    words[0] = address + 0x40; words[1] = 3; words[2] = 4;
    words[0x40 / 4] = address + 0x100;
    words[0x44 / 4] = address + 0x200;
    words[0x48 / 4] = address + page; // unreadable object is skipped
    words[(0x100 + 0x50) / 4] = 1u << 23;
    words[(0x100 + 0x3c) / 4] = address + 0x300;
    words[(0x200 + 0x50) / 4] = 0;
    words[(0x200 + 0x3c) / 4] = address + 0x340;
    floats[0x310 / 4] = 10; floats[0x314 / 4] = 20; floats[0x318 / 4] = 30;
    floats[0x350 / 4] = 40; floats[0x354 / 4] = 50; floats[0x358 / 4] = 60;
    // Common script points to a root node through its parameter buffer.
    words[0x80 / 4] = address + 0x400;
    words[0x418 / 4] = address + 0x500;
    words[0x584 / 4] = address + 0x600;
    words[0x140 / 4] = address + 0x600;
    words[0x240 / 4] = 0;
    CompatPlayerNodeProbe probe;
    check(CompatProbePlayerNode(address + 0x80, address, &probe) &&
          probe.root == address + 0x600 && probe.character == address + 0x100 &&
          probe.matches == 1 && !probe.direct, "common root identifies unique descendant");
    words[0x240 / 4] = address + 0x600;
    check(CompatProbePlayerNode(address + 0x80, address, &probe) &&
          probe.matches == 2 && !probe.character, "ambiguous common root rejected");
    words[0x584 / 4] = address + 0x100;
    check(CompatProbePlayerNode(address + 0x80, address, &probe) &&
          probe.direct && probe.character == address + 0x100, "direct root matches list");
    words[0x418 / 4] = 0;
    check(!CompatProbePlayerNode(address + 0x80, address, &probe) && !probe.root,
          "missing common parameters rejected");
    // Clean cached matrix translation is distinct from the local position.
    words[0x360 / 4] = address + 0x100;
    floats[0x350 / 4] = 111;
    floats[0x354 / 4] = 222;
    floats[0x358 / 4] = 333;
    check(CompatReadCachedWorldPosition(address + 0x100, vec) && vec[0] == 111 && vec[2] == 333,
          "cached world position read");
    words[0x114 / 4] = 2;
    check(!CompatReadCachedWorldPosition(address + 0x100, vec) && vec[0] == 111,
          "dirty matrix rejected without modifying output");
    words[0x114 / 4] = 0;
    floats[0x350 / 4] = 40; floats[0x354 / 4] = 50; floats[0x358 / 4] = 60;
    CompatGameSnapshot snapshot;
    check(CompatReadCharacterSnapshot(address, address + 0x100, &snapshot) &&
          snapshot.player == address + 0x100 && snapshot.characters.size() == 2 &&
          snapshot.characters[1].position[0] == 40 && !snapshot.characters[1].player,
          "count-based list filters unreadable characters");
    check(CompatReadCharacterSnapshot(address, 0, &snapshot) &&
          !snapshot.player && snapshot.characters.empty(), "no capture suppresses menu candidates");
    check(CompatReadCharacterSnapshot(address, 0, &snapshot, true) &&
          snapshot.player == address + 0x100, "visible player flag fallback");
    words[(0x200 + 0x50) / 4] = 1u << 23;
    check(CompatReadCharacterSnapshot(address, 0, &snapshot, true) &&
          snapshot.characters.empty(), "ambiguous flag fallback rejected");
    words[(0x200 + 0x50) / 4] = 0;
    words[(0x100 + 0x50) / 4] = 0;
    check(CompatReadCharacterSnapshot(address, address + 0x100, &snapshot) &&
          snapshot.characters.empty(), "unset player flag suppresses stale capture");
    check(CompatReadCharacterSnapshot(address, 0, &snapshot, true, address + 0x100) &&
          snapshot.player == address + 0x100 && snapshot.characters.size() == 2,
          "verified script character can be resolved without player flag");
    check(CompatReadCharacterSnapshot(address, 0, &snapshot, true, address + 0x600) &&
          snapshot.characters.empty(), "script root outside list rejected");
    words[1] = 5;
    check(!CompatReadCharacterSnapshot(address, address + 0x100, &snapshot) &&
          snapshot.characters.empty(), "count beyond capacity fails closed");
    words[1] = 0; words[2] = 0xffffffff;
    check(!CompatReadCharacterSnapshot(address, 0, &snapshot), "oversized capacity rejected");
    words[0] = address + page; words[1] = 1; words[2] = 1;
    check(!CompatReadCharacterSnapshot(address, address + 0x100, &snapshot), "guarded list rejected");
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
