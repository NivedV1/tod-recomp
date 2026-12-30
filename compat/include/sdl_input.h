#pragma once

#include "android_touch.h"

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

// ----- Android touch controls (A5) ------------------------------------------
//
// Finger events are translated into the same DirectInput keyboard/mouse
// state as a physical device (see android_touch.h for the layout).  The
// overlay painter is driven from the display present paths.

// Returns true when the touch layer is enabled.  On Android it is on unless
// TOD_COMPAT_NO_TOUCH / --no-touch is set; on other platforms only an
// explicit CompatTouchSetEnabled(true) turns it on.
bool CompatTouchEnabled();
void CompatTouchSetEnabled(bool enabled);

// Must be called before SDL video is initialised so SDL does not synthesize
// mouse events from touches (which would double the input) and the hardware
// Back button arrives as SDL_SCANCODE_AC_BACK.
void CompatTouchPrepareSdlHints();

// Refreshes the overlay snapshot (showing the current touch state).
bool CompatTouchOverlayState(compat_touch::OverlayState* out);

// Touch cursor position in client (render) coordinates, valid once a finger
// has touched the screen and the surface size is known.
bool CompatTouchGetCursor(int32_t* x, int32_t* y);
void CompatTouchSetSurfaceSize(uint32_t width, uint32_t height);
