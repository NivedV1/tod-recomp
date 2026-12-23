#pragma once

#include <cstdint>

// SDL2 event pump shared between the display backend and the DirectInput
// shims.  Keyboard and mouse events are translated to DirectInput scan codes
// and delivered through IDirectInputDevice8A (buffered GetDeviceData and
// polled GetDeviceState).
struct CompatInputEvent
{
    uint32_t offset;
    int32_t data;
    uint32_t timestamp;
    uint32_t sequence;
};

// Returns true when TOD_COMPAT_INPUT_TRACE is set (non-empty, not "0").
bool CompatInputTraceEnabled();

// Drains every pending SDL event into the input state.  Safe to call when SDL
// video has not been initialised yet (it then does nothing).
void CompatPumpSdlInput();

// Copies the current DirectInput keyboard state: 256 bytes, 0x80 when the key
// is held, 0 otherwise.
void CompatGetKeyboardState(uint8_t* out);

// Non-destructive queries for mods/input shortcuts.
bool CompatIsKeyDown(uint8_t dik);
bool CompatIsMouseButtonDown(uint8_t buttonIndex);

// Injects a synthetic mouse button state into the DirectInput shims (used by
// built-in mods to trigger the game's own attack handling).
void CompatInjectMouseButton(uint8_t buttonIndex, bool down);

// Returns the relative mouse motion and button state accumulated since the
// last call (buttons: 0x80 when held).  The motion deltas are reset.
void CompatGetMouseState(int32_t* deltaX, int32_t* deltaY, int32_t* deltaZ,
                          uint8_t* buttons4);

// Drains buffered DirectInput-style events.  Returns the number written.
uint32_t CompatDrainKeyboardEvents(CompatInputEvent* out, uint32_t maxCount);
uint32_t CompatDrainMouseEvents(CompatInputEvent* out, uint32_t maxCount);

// Returns the global mouse position when SDL video is initialised.
bool CompatGetSdlCursorPosition(int32_t* x, int32_t* y);

// Requests relative mouse capture (unbounded DirectInput-style deltas with the
// cursor hidden) while the game window is focused.  Disabling it releases the
// mouse back to the desktop.  Driven by the game's ClipCursor calls.
void CompatSetMouseCapture(bool captured);
bool CompatGetMouseCapture();
