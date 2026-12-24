# Ghost Rider Implementation Plan

Target branch: `mod-loader`  
Worktree: `/home/Development/TOD/Tod_recomp/tod-recomp-modloader`  
Current HEAD at time of writing: `8190bd6` (`compat: make Flame Chain strike trigger the game's attack input`)

---

## Current State (Done)

Already implemented in `tod_compat`:

- Loose-file mod loader:
  - `compat/include/mod_loader.h`, `compat/src/mod_loader.cpp`
  - File overrides in `win32_shims.cpp` (`CreateFileA/W`, `GetFileAttributesA`, `FindFirstFileA`)
  - DLL overrides via `ResolveLibraryPath` in `executor.cpp`
  - `--mod-dir=DIR`, repeatable `--mod=NAME`
- `.naz` extract/repack:
  - `tools/naz_extract.py`, `tools/naz_inspect.py`
  - `tools/naz_pack.py`, `tools/test_naz_pack.py`
  - `NAZ_FORMAT.md`
- Built-in Ghost Rider mode:
  - `compat/include/ghost_rider.h`, `compat/src/ghost_rider.cpp`
  - `--ghost-rider` / `--mode=ghost-rider`
  - Runtime texture override for:
    - `ram_face_arms_teeth`
    - `ram_pants_armband_shoes`
    - `ram_shirt`
    - `ram_shoes`
    - `vehicle_body`
    - `vehicle_detail`
  - Custom texture override via:
    - `mods/ghost_rider/textures/<name>.png|bmp|jpg|jpeg|tga`
    - `<enabled-mod-dir>/textures/<name>.<ext>`
  - Player Hellfire overlay anchored to projected player draw bounds.
  - Vehicle Hellfire overlay and 45-frame fading fire trail.
  - 16-node Verlet Flame Chain visual.
  - **Chain strike weapon input**: `G` (`DIK_G`, `0x22`) or middle mouse button triggers:
    - 20-frame chain lash toward screen centre,
    - impact burst,
    - 3-frame pulse of the game's left-mouse attack input so the equipped weapon fires and can deal real damage,
    - log line: `ghost-rider: Flame Chain strike`.
- Input helpers in `compat/src/sdl_input.cpp`:
  - `CompatIsKeyDown(uint8_t dik)`
  - `CompatIsMouseButtonDown(uint8_t buttonIndex)`
  - `CompatInjectMouseButton(uint8_t buttonIndex, bool down)`
- Tests:
  - `compat/tests/ghost_rider_tests.cpp`
  - `compat/tests/input_tests.cpp`
  - Clean build and `ctest` currently: **13/13 passed**.

---

## Goal of the Next Phase

Turn the current visual + input-pulse Ghost Rider mode into a real gameplay mod:

1. Chain selects and hits actual enemies.
2. Chain applies real damage/ignite/pull instead of using the gun input as its damage source.
3. Add transformation gameplay: fire immunity and Hellfire Nova.
4. Make the Hellcycle functional: vehicle buffs, fire trail damage, and later summon/teleport.
5. Optionally expose the native plugin API so Ghost Rider can be an external mod rather than hard-coded in `tod_compat`.

---

## Architecture

### Core files

| File | Purpose |
| --- | --- |
| `compat/include/ghost_rider.h` | Public state/API for Ghost Rider mode |
| `compat/src/ghost_rider.cpp` | State, texture targets, overlay, chain, hit logic |
| `compat/include/game_state.h` (new) | Safe guest-memory reads/writes and game object helpers |
| `compat/src/game_state.cpp` (new) | Player/enemy discovery, vector math, projection, memory validation |
| `compat/src/d3d9_shims.cpp` | Texture override hook, draw tracking, overlay composition, per-frame entry |
| `compat/src/sdl_input.cpp` | Key/mouse queries and synthetic attack input |
| `compat/src/executor.cpp` | Hook installation after PE mapping |
| `compat/src/win32_shims.cpp` | OutputDebugStringA/mission block hooks if needed |
| `compat/tests/ghost_rider_tests.cpp` | Pure-state/overlay/chain unit tests |
| `compat/tests/game_state_tests.cpp` (new) | Memory helper, vector, target selection tests |

### Proposed state struct

Extend `ghost_rider.cpp` internal state:

```cpp
struct GhostRiderState
{
    bool transformed = true;
    bool strikeActive = false;
    uint64_t strikeStartFrame = 0;
    uint32_t strikeTarget = 0;     // enemy character pointer
    uint32_t hitThisStrike[16] = {};
    uint32_t hitCount = 0;
    uint32_t playerCharacter = 0;
    Bounds playerBounds;
    Bounds vehicleBounds;
    std::vector<TrailPoint> trail;
};
```

### Proposed CLI options

- `--ghost-rider` / `--mode=ghost-rider` — already exists.
- `--ghost-rider-off` (optional debug toggle) or hotkey toggle.
- `TOD_COMPAT_GHOST_RIDER_TRACE=1` — verbose state, enemy candidates, hits, and damage calls.
- Optionally `--chain-key=G|MMB|...` later.

---

# Milestone 1: Game-state access foundation

**Goal:** safely locate the player, candidates for enemies, and their world/screen positions.

## Tasks

### 1.1 Add safe guest-memory helpers

New `compat/include/game_state.h` and `compat/src/game_state.cpp`:

```cpp
bool CompatGuestIsReadable(uint32_t address, size_t size);
bool CompatGuestRead32(uint32_t address, uint32_t* out);
bool CompatGuestWrite32(uint32_t address, uint32_t value);
bool CompatGuestReadFloat(uint32_t address, float* out);
bool CompatGuestReadVec3(uint32_t address, float out[3]);
```

Implementation options:
- Cache readable ranges from `/proc/self/maps` and refresh at startup.
- Check pointer ranges before every read.
- Reject null/tiny pointers (`< 0x10000`).

Status (2026-12-24): implemented the checked read/write helpers using Linux
`process_vm_readv` / `process_vm_writev`, plus a current mapping-range query.
Writes require 32-bit alignment. Tests cover unmapped and protected pages,
range overflow and failed-read output preservation.

### 1.2 Capture the player character pointer

Preferred hook:
- `Character::SetIsPlayerCharacter` (TOD_tools address `0x00908160`; verify prologue bytes in `TOD-GOG.exe` before hooking).
- Capture `this` whenever the game sets the player flag.

Fallback:
- Validate TODVita's `PlayerRoot = 0x00a3b590` / `GameRoot = 0x00a3b58c` in our GOG build.
- Or hook `Character::Instantiate` / `Character` construction and filter by the player flag at `Character + 0x50`, bit 23 (`1 << 23`).

Once the player is known, read:
- `Node::m_Position` at `player + 0x3c`
- `NodeMatrix::m_Position` at `matrix + 0x10` (four floats; first three are node-local x/y/z, world transformation still needs verification)

Verify with a trace log:

```text
ghost-rider: player=0x... pos=(x,y,z)
```

Status (2026-12-24): the GOG setter and destructor entry signatures are verified
and installed only in Ghost Rider mode. A read-only fallback searches for a
unique flagged character when player geometry is drawn. The setter and flag
fallback did not identify the player. The common script chain
`[0xA3B590] -> [node+0x18] -> [params+0x84]` identifies PLAYER_NODE; a unique
character descendant in the verified scene list resolves the player for
read-only tracing. Verified during MM020 selection and the mission scene.
See PORT_NOTES sections 306–307.

### 1.3 Enumerate enemy characters

Options, in order of preference:

1. Find the actual GOG address of `Scene::CharactersList`:
   - TOD_tools declares it at `0x00A3DD5C`, but a live read of that address in our GOG run returned `0x09cd3618, 0x14, 0x19` (inconsistent with a 3-pointer `std::vector`), so **the address or container layout must be verified** in `TOD-GOG.exe`.
   - Search for `Scene::InstantiateAssetsToLists` / `CharactersList.push_back` pattern in `TOD-GOG.exe` with REA/Ghidra or byte-pattern matching.
2. Alternative: hook `Character` creation/instantiation to maintain our own list of character pointers, then exclude the player.
3. Determine enemy vs friendly:
   - Start with "every non-player character with a valid world position and not in a menu/cutscene".
   - Later read faction/team fields or script properties if needed.

Status (2026-12-24): verified `0xA3DD5C` holds `{data, count, capacity}`
from the GOG list-building instructions. The snapshot reader caps the count,
checks mappings, filters invalid positions, and suppresses positional output
without a confirmed player. A live list of 20 entries was observed. Faction
classification remains open. The player script relationship now resolves a unique
character in this list.

### 1.4 World-to-screen projection

We already have the D3D9 device view/projection matrices in `Direct3DDevice9`:
- `viewMatrix`
- `projectionMatrix`
- `viewport`
- `backWidth` / `backHeight`

Add a shared helper in `game_state.cpp`:

```cpp
bool CompatProjectWorldToScreen(const float world[3],
                                 float view[16], float projection[16],
                                 uint32_t vpX, uint32_t vpY,
                                 uint32_t vpW, uint32_t vpH,
                                 float* screenX, float* screenY);
```

Add trace output for the nearest character candidates during a test run.

Status (2026-12-24): implemented the D3D9 row-vector projection helper and
unit tests for viewport offsets, depth clipping and nonfinite inputs.
The compatibility build passes all 14 CTest tests. Cached world coordinates
are now read from matrix+0x50 when the owning node is clean, verified in the
MM020 trace. Gameplay camera matrix selection and hostility checks remain open.

### 1.5 Acceptance criteria

- `--ghost-rider` logs the player pointer and world position once.
- It logs candidate enemy count and positions periodically when `TOD_COMPAT_GHOST_RIDER_TRACE=1`.
- `ctest` still passes.
- No crash when running in menu, intro, mission, or with `--renderer=software` (no enemy access when not in mission).

---

# Milestone 2: Make the Flame Chain a real weapon

**Goal:** G/middle mouse selects a nearby enemy, the chain latches onto it, and hitting it applies damage/effects directly, not through the gun input.

## Tasks

### 2.1 Chain target selection

While a strike is active:
- Search enemy characters within ~12 m of the player.
- Prefer the enemy closest to the aim ray / screen centre.
- Require finite world position and on-screen projection (optional: allow slightly off-screen).
- Choose one target per strike (store `strikeTarget`).

If no enemy exists:
- Use the current visual whip toward screen centre (existing behavior).

### 2.2 Verify the native damage function

This is the main reverse-engineering task. Options:

1. **Best:** find the native player/enemy damage routine by tracing from the game's hit handling:
   - Hook/log `Control::GetStateInfo` or `Bullet` collision handlers, then find the function that modifies enemy health/script property.
   - Search `TOD-GOG.exe` references to property/command names such as `"Take_a_hit_damage"`, `"Health"`, `"DamageTaken"`, `"command_kill"`, `"Command_Explode"`, `"command_Burn"` using REA or byte/string xrefs.
   - Confirm calling convention, arguments, and prologue before hooking/calling.
2. **Fallback:** call the game's bullet spawn function (`Bullet::Shoot_Impl` at `0x008CA120` is already hooked in `compat/src/game_trace.cpp`) with:
   - start = player chest world position,
   - direction = normalized(target position − player position),
   - existing iteration/spread/speed values.  
   This still causes real in-game bullet damage, but is less "chain-like".
3. **Fallback 2:** keep the existing attack-input pulse until the damage function is found.

### 2.3 Apply chain hit

When the chain tip is within a hit distance of the selected target for a strike:
- Apply damage once per enemy per strike (`hitThisStrike`).
- Apply ignite/burn if the native fire command or damage type is available.
- Visual:
  - Snap the chain target to the enemy's projected screen position.
  - Draw impact burst.
  - Optional small enemy hit flash / floating fire marker.
- Log:
  ```text
  ghost-rider: chain hit target=0x... dist=... effect=damage
  ```

### 2.4 Optional enemy pull

After damage works, add a simple yank:
- If enemy velocity/physics position fields are identified, modify position/velocity toward player over ~0.2 s.
- If no physics API is known, skip pull in this milestone and only do damage/ignite.

### 2.5 Acceptance criteria

- In a mission with enemies, pressing G / MMB:
  - selects the nearest enemy,
  - chain visually latches to that enemy,
  - enemy takes damage (verified with game trace/log or HP readback),
  - only one hit per enemy per strike.
- Tested in `MM020_ContactMarco` and at least one other mission.
- `ctest` includes unit tests for target selection and hit dedup.

---

# Milestone 3: Ghost Rider transformation gameplay

## 3.1 Transformation state and toggle

- Add `bool transformed = true` to `GhostRiderState`.
- Optional hotkey: `F6` (`DIK_F6`, `0x40`) toggles transformation.
- When off:
  - no texture overrides,
  - no Hellfire overlay,
  - no chain weapon.
- Log state changes once:
  ```text
  ghost-rider: transformation on/off
  ```

## 3.2 Fire and explosion immunity

- Find the player damage path:
  - hook/observe player damage routine or script property `Take_a_hit_damage` / `Health`.
  - if damage type is fire/explosion and `transformed`, skip the damage or clamp it to zero.
- Verify by triggering an explosion near the player in game and checking player health unchanged.

## 3.3 Skull/hellfire head emitter

- Current implementation anchors flames at the top of the player screen bbox.
- Next step: locate the player's head bone transform.
  - `Character` has model/skeleton data; find the bone matrix update path in `TOD-GOG.exe` or use `Character::m_AttachedNodesList`.
  - If bone access is too complex, keep bbox-top anchor as fallback.
- Log head world/screen position in trace mode.

## 3.4 Hellfire Nova Loco Move

TODVita documents the power-up controller reading path:
- `playerData` = `word(word(word(PlayerRoot), 0x18), 0x84), 0x18`
- power-up data = `word(playerData + 0x8c) + 0x18`
- last Loco = `+0x1c`
- active Loco = `+0x20`
- Loco types: `{2, 3, 4, 6, 8, 9, 10}` = Golden Gun, Tornado, El Toro, Sombrero, Mad Wrestler, El Mariachi, Piñata.

Tasks:
- Detect activation edge of Tornado (`3`) or El Toro (`4`) at `+0x20`.
- When active and `transformed`:
  - draw expanding Hellfire ring overlay for ~1 s,
  - find all enemy characters within 10 m of player,
  - apply chain damage/ignite helper to each (rate-limited, one hit per enemy per nova),
  - optional knockback if physics fields are known,
  - log:
    ```text
    ghost-rider: Hellfire Nova enemies=... hits=...
    ```
- Unit test radius and one-hit-per-enemy logic using a testable helper.

---

# Milestone 4: Functional Hellcycle

## 4.1 Identify the active vehicle object

- Detect when the player is driving:
  - TODVita uses player input state `+0x16c` (0 on foot, 1 driving).
  - Need stable pointer to the active vehicle entity (from game state or Character list/vehicle data).
- Log vehicle pointer and screen bbox in trace mode.

## 4.2 Hellfire trail damage

- While the vehicle moves and `transformed`:
  - record world position samples every ~0.5 m,
  - for each active sample, damage enemies within ~1.5 m,
  - draw existing fading overlay trail at projected positions,
  - one damage tick per enemy per ~0.25 s,
  - log hits.
- Acceptance:
  - driving near enemies damages them over time,
  - no damage while stationary or when transformation is off.

## 4.3 Vehicle physics buffs

- Find vehicle speed/acceleration/mass fields by RE:
  - inspect `OverdoseVehicle` (TOD_tools) and `playerdata_*.playerdata` fields,
  - match to live memory via gdb.
- While transformed and driving:
  - increase acceleration/top speed slightly,
  - increase effective collision mass or reduce speed loss on collision.
- Verify with controlled driving test and log values.

## 4.4 Bike summon / reposition

- First version: reuse the active/nearby existing vehicle.
  - If a vehicle pointer is known, teleport it 35–45 m behind the camera on valid ground and orient it toward the player.
  - Requires a ground-height query or collision raycast from the game; if unavailable, sample from player height / nearby road.
- Later: hook the vehicle control entry and auto-mount.
- This is the highest-risk feature; implement after chain damage and nova work.

---

# Milestone 5: Native mod plugin API (optional)

If Ghost Rider should be an external mod rather than compiled into `tod_compat`:

## Files
- `compat/include/tod_mod_api.h`
- `compat/src/native_mod_loader.cpp`

## API sketch

```c
typedef struct TodModApi
{
    uint32_t version;
    uint32_t (*read32)(uint32_t address);
    float    (*readFloat)(uint32_t address);
    void     (*write32)(uint32_t address, uint32_t value);
    int      (*installHook)(uint32_t target, uint32_t replacement,
                             uint32_t stolenBytes, uint32_t* trampoline);
    void     (*log)(const char* message);
    void     (*onFrame)(void (*callback)(void));
    const char* (*missionBlock)(void);
} TodModApi;

// Exported by the mod:
// int TodMod_Init(const TodModApi* api);
```

## Implementation
- Load 32-bit `.so` mods from `mods/*.so` with `dlopen(RTLD_NOW | RTLD_LOCAL)`.
- Resolve `TodMod_Init`, pass API table.
- Add per-frame callback dispatch from `Dev_Present` / `0x00896370` hook.
- Log loaded/failed mods.

---

# Testing and Verification Strategy

## Unit tests (`ctest`)

Add to `compat/tests/`:
- `mod_loader_tests` — already present.
- `ghost_rider_tests` — extend with:
  - chain target selection from mock enemy positions,
  - one-hit-per-strike dedup,
  - strike lifetime and impact burst,
  - transformation toggle,
  - nova radius selection.
- `game_state_tests` (new):
  - safe read/write helper rejects invalid addresses,
  - vector math / projection,
  - character list filtering (player excluded).

## Runtime tests

Commands (use worktree build):

```bash
cd /home/Development/TOD/Tod_recomp/tod-recomp-modloader
cmake -S compat -B /tmp/opencode/build-ghost-rider-final -G Ninja
CPLUS_INCLUDE_PATH=/usr/include/ffmpeg cmake --build /tmp/opencode/build-ghost-rider-final -j$(nproc)
ctest --test-dir /tmp/opencode/build-ghost-rider-final --output-on-failure
```

Run in mission:

```bash
cd "/home/Development/TOD/Tod_recomp/Program Files/Eidos/Total Overdose"
DISPLAY=:0 TOD_COMPAT_GHOST_RIDER_TRACE=1 \
  /tmp/opencode/build-ghost-rider-final/tod_compat \
  --run --renderer=opengl --ghost-rider \
  --mission=MM020_ContactMarco \
  /home/Development/TOD/Tod_recomp/TOD-GOG.exe
```

Validation for each milestone:
- player/enemy pointers and positions logged in trace mode,
- chain strike log includes target pointer and distance,
- enemy damage/hp change verified by direct memory readback and/or game trace,
- no regression: game still reaches menus, missions, and presents frames without the mode enabled,
- memory/FPS checked with existing `/tmp/opencode/perf_monitor.py` harness.

---

# Priority Order

1. **Milestone 1** — game-state helpers, player pointer, enemy discovery, projection.
2. **Milestone 2** — chain target selection + native damage/ignite.
3. **Milestone 3** — transformation toggle, fire immunity, Hellfire Nova.
4. **Milestone 4** — vehicle trail damage, physics buffs, summon.
5. **Milestone 5** — native plugin API and launcher polish.

The immediate next coding task is **Milestone 1**: verify the gameplay camera and classify active hostile characters before target selection.
