# Work left

## Resolved in the latest round

- **Game audio did not work.** The DirectSound shim never submitted PCM to an
  audio device. Added a software mixer (`compat/include/audio_mixer.h`,
  `compat/src/audio_mixer.cpp`) backed by SDL2 audio, per-buffer PCM storage,
  correct `DSBLOCK_ENTIREBUFFER` `Lock`/`Unlock`, looping/one-shot `Play`,
  play/write cursors, volume/pan/frequency and format getters/setters.
  Verified with `SDL_AUDIODRIVER=disk` capture (non-zero PCM) and the default
  `pipewire` device; covered by `audio_mixer_tests`.
- **Intro cutscene and music/song audio played very fast (tied to update
  rate).** The plugin's streamed DirectSound buffer notifications fired early
  because `GetCurrentPosition` advanced only once per audio callback and
  reported equal consecutive cursors. Added monotonic-clock cursor
  interpolation (`CompatAudioPlayPositionAt` in `compat/src/audio_mixer.cpp`)
  used by `dsound_shims.cpp`; captured `sci_vignette_sound.ogg` now matches at
  1.000 correlation and 1x speed across the whole capture.
- **Low mission FPS (OpenGL per-draw overhead / Vulkan per-frame queue
  stall).** Added OpenGL state/uniform/sampler/attribute caching, moved the
  Vulkan batch wait from after present to before the next frame's batch reuse,
  switched Vulkan from FIFO to mailbox present mode, and double-buffered the
  Vulkan batch command buffer/descriptor pool/vertex-uniform buffers with
  fences and frame-done semaphores. `MM020` OpenGL idle 37.2 -> 71.8-93.1
  FPS; `MM010` OpenGL moving 43.3 -> 100.5 FPS; `MM020` Vulkan idle 36.3 ->
  102.5-107.5 FPS; `MM010` Vulkan moving 87.7 FPS. See `PORT_NOTES.md`
  sections 298-300.
- **Mouse stopped at the window/screen edge (no full 360).** `ClipCursor` now
  drives SDL relative mouse mode (`CompatSetMouseCapture` in
  `compat/src/sdl_input.cpp`), giving unbounded DirectInput mouse deltas while
  captured and focused, releasing on focus loss or `ClipCursor(NULL)`. Covered
  by `input_tests`.
- **Rewind pickup appeared as a black ellipse (environment-map lighting/texture
  stage).** Root cause: stage 1 uses `D3DTOP_MULTIPLYADD` (25) with
  `COLORARG0=CURRENT`, `COLORARG1=TEXTURE`, `COLORARG2=TFACTOR` and a dark
  environment map; the combiners lacked op 25/ARG0 and replaced the base texture
  with the environment map. Fixed in the shared CPU combiner, OpenGL GLSL and
  Vulkan GLSL/SPIR-V paths. Verified in OpenGL and Vulkan first-mission
  captures: the pickup now renders as the red/gold medallion.
- **Black textures in other missions / direct mission loading.** Added
  `--mission=NAME|INDEX` (`compat/include/mission.h`,
  `compat/src/mission_compat.cpp`) which sets `MissionCtrl.Start_Mission` when
  script `0x2ED` runs. Verified `MM020_ContactMarco` under OpenGL and
  `MM030_SmashTheStash` under Vulkan on `TOD-GOG.exe`; both missions render
  with correct textures (confirming the `MULTIPLYADD` fix applies across
  missions).
- **Objects/characters popped out at the edges of widescreen views.** The
  engine's frustum culling used the fixed 4:3 constant `0x009B38EC` while the
  rendered projection used the full widescreen viewport aspect. The active
  back-buffer aspect is now written to that constant on D3D9 device creation
  and reset (`compat/src/resolution_compat.cpp`, `compat/src/d3d9_shims.cpp`).
  See `PORT_NOTES.md` section 301.
- **Saves/autosaves could not be written.** `SHGetFolderPathA(CSIDL_PERSONAL)`
  returned `C:\Documents and Settings\User\My Documents`, mapping to an
  unwritable `/Documents and Settings/...` path. Now mapped to
  `$HOME/Documents`, with saves under `$HOME/Documents/Total Overdose/`.
  Verified with strace and `win32_path_tests`; interactive autosave confirmation
  is still pending.


## Open: distant terrain texture shows vertical stripes

- Status: open. Temporary debug probes were reverted.
- Symptom: in the first mission, the distant mountain/terrain renders with
  large vertical green stripes instead of normal terrain texture. Seen in the
  OpenGL GPU draw path at both `800x600` and `1600x900`.
- Evidence (local, outside the repo):
  - `/tmp/opencode/final_1600x900_ui_last.png` (user-reported 1600x900 frame)
  - `/tmp/opencode/mission_gpu2/frame-0043.png` (reproduced at 800x600,
    `--renderer=opengl`)
  - `/tmp/opencode/mission_mip_gl/frame-0044.png` (same frame after the mipmap
    experiment; stripes are unchanged)

### Reproduce

```bash
cd /tmp/opencode
EXTRA_ARGS="--renderer=opengl" SHOT_EVERY=100 \
  python3 /tmp/opencode/drive_vk.py /tmp/opencode/mission_gpu2 \
  /home/Development/TOD/Tod_recomp/build-option-b/tod_compat "Return;sleep16"
```

`drive_vk.py` waits for `GameIntro`, sends Return twice to reach the main menu,
waits for `SettingsMenu scriptId=0x468`, then sends Return to start New Game and
sleeps. The striped mountain appears in the tutorial/gameplay view (about 16
seconds after selecting New Game at 800x600).

### Findings so far

- **Not caused by missing mipmaps.** The game supplies mip levels for its
  textures (`Texture9::levels` is 8-10, `AllocateTextureLevels` assigns level
  offsets, `Texture_LockRect` supports locking lower levels, and the dumped
  texture data has non-zero data in levels 1-9). I tested adding
  `glGenerateMipmap` after OpenGL upload and mapping D3D
  `minFilter`/`mipFilter` to mipmap min filters; the stripes did not change.
- Current `TextureRgba` only decodes level 0; `CompatGpuTextureUpload` only
  uploads level 0. OpenGL `ToGlFilter` currently maps all min filters to plain
  `GL_LINEAR`, and Vulkan's sampler uses `mipLevels = 1` / `maxLod = 0.0`, so
  neither GPU backend uses the authored mip chain yet.
- The GPU draw path currently forces `stage.coordSet = i` for stages 0/1
  (`compat/src/d3d9_shims.cpp`, `TryGpuDraw`), matching the software rasterizer
  but ignoring `D3DTSS_TEXCOORDINDEX`. Only two texture stages are supported.
- The GLSL fixed-function fragment shader has no implementation for
  `D3DTOP_MULTIPLYADD` (25) and several other combine ops; a terrain draw was
  observed with stage 0 `COLOROP=MODULATE` and stage 1 `COLOROP=MULTIPLYADD`
  (stage 1 texture null in that capture).
- Texture data is decoded from DXT/RGB/etc. to RGBA8 in `TextureRgba`; the
  DXT path uses `TexturePitch(width, format)` for block-row stride. Note that
  `AllocateTextureLevels` over-allocates DXT storage by using
  `TexturePitch(w, format) * h` instead of `ceil(h / 4)` block rows, but
  `ReadTexel` uses the block pitch consistently for level 0.
- A debug run with per-draw aggregation (`dbgdraw`) showed many large
  triangle strips in the mission, including:
  - `type=5 tris=10275 fvf=0x112` with `128x128 DXT1`, UV range
    `u=[-7.765,7.930] v=[-6.812,8.143]`; the dumped texture for this draw was
    a stone/brick wall, so this was not yet identified as the mountain.
  - Smaller strip meshes with `128x128`, `128x256`, `128x512` DXT1 textures;
    the dumped `128x256` and `128x512` textures were character skin/clothing
    atlases.
  - The wake-up debug patch (reverted) logged projected bounding boxes and
    textures; that run was interrupted before its output was collected.

### Next steps

1. Instrument `TryGpuDraw` to compute screen-space bounding boxes of each draw
   and log only draws covering the top mountain region (roughly the upper third
   of the frame). Record the exact texture pointer/dimensions, UV range, FVF,
   all stage states, and matrices for the mountain draw.
2. Dump and inspect that specific texture after `TextureRgba`, and compare the
   same mission frame with `TOD_COMPAT_NO_GPU_DRAW=1` (software rasterizer) to
   determine whether the corruption is in GPU texture upload/sampling or in the
   shared vertex/UV decode. The software fallback is only ~10 fps, so reach the
   mission with a longer timeout or skip intro movies faster.
3. Check the stage/texcoord state of that draw:
   - whether `kTsTexCoordIndex` differs from the stage index;
   - whether the draw uses stages beyond 2 or combiner ops missing from the
     GLSL/Vulkan shader paths;
   - whether the texture is DXT1 with 1-bit alpha or a format whose decode does
     not match the reference.
4. Once the root cause is known, implement the fix in both OpenGL and Vulkan
   GPU paths, preserving the software fallback. If mipmap sampling is still
   desirable afterwards, implement the full authored mip chain in both backends
   (OpenGL `glGenerateMipmap`/mip min-filter mapping; Vulkan image
   `mipLevels`, per-level upload, and sampler `mipmapMode`/`maxLod`).
5. Add regression coverage where practical (at least texture decode/mip tests
   and a real-game capture at 1366x768 and 1920x1080).

## Open: widescreen HUD/camera visual review

- `1366x768` and `1920x1080` settings selection and device/window/swapchain
  resizing are verified in OpenGL and Vulkan (commit `1aa8b09`).
- Resolved: objects/characters at the left/right screen edges were culled
  because the game's camera frustum used a fixed 4:3 aspect constant
  (`0x009B38EC`) while the renderer projected at the 16:9 viewport aspect.
  `CompatResolutionSetAspect` now writes the active back-buffer aspect into
  that constant on D3D9 device creation/reset (PORT_NOTES section 301).
  Verified at 800x600, 1366x768 and 1920x1080 (OpenGL and Vulkan mission
  startup, plus a GDB read of the patched constant and camera matrix planes).
- Resolved: HUD elements were anchored to the 4:3 area at widescreen. The
  engine's `WideScreen` layout flag (`0x00A39F12`) is now enabled for
  back buffers wider than 3:2, and the wide projection immediate
  (`0x0044E632`) plus the `0x009CC950` camera constant are set to the active
  aspect (PORT_NOTES section 302). Verified at 1920x1080 and 1920x1200
  (edge-anchored radar/health/weapons) and 800x600 (wide layout disabled).
- Still needs a final interactive pass over every HUD element and message at
  each widescreen mode; the software rasterizer at `1366x768` and above was
  extremely slow in tests (one black frame in 12 seconds), so high-resolution
  software fallback is functional for device creation but not
  performance-validated.
