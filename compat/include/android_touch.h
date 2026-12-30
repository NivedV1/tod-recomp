#pragma once

#include <cstdint>

// Android touch control layer (A5).
//
// The game only understands DirectInput keyboard state (256 DIK bytes) and
// mouse state (relative lX/lY deltas plus 8 buttons).  This module defines the
// touch layout and the pure mapping helpers used by sdl_input.cpp to turn SDL
// finger events into those states:
//
//   - left virtual stick   -> W/A/S/D (run / run_backwards / aim_left/right)
//   - right half drag      -> relative mouse lX/lY (mouselook)
//   - on-screen buttons    -> mouse buttons and DIK keys
//
// The layout/mapping functions and the pixel painter have no SDL dependency,
// so they can be unit tested on the host.  The overlay is painted either as a
// tight RGBA8 image for GPU compositing (transparent background) or blended
// directly into an opaque BGRA/BGRX frame copy for software present and
// fallback paths.

namespace compat_touch
{
    // DirectInput set-1 make codes used by the default game bindings
    // (TOD_tools/overdose/shared/overdose.main, Keyboard/character records).
    constexpr uint8_t kDikEscape = 0x01;
    constexpr uint8_t kDikW = 0x11;
    constexpr uint8_t kDikR = 0x13;
    constexpr uint8_t kDikReturn = 0x1C;
    constexpr uint8_t kDikA = 0x1E;
    constexpr uint8_t kDikS = 0x1F;
    constexpr uint8_t kDikD = 0x20;
    constexpr uint8_t kDikF = 0x21;
    constexpr uint8_t kDikLShift = 0x2A;
    constexpr uint8_t kDikSpace = 0x39;
    constexpr uint8_t kDikUp = 0xC8;
    constexpr uint8_t kDikLeft = 0xCB;
    constexpr uint8_t kDikRight = 0xCD;
    constexpr uint8_t kDikDown = 0xD0;

    // Button identifiers, in hit-test order.
    enum ButtonId
    {
        kButtonStick = 0, // virtual stick (see Stick())
        kButtonFire,      // left mouse button (shoot)
        kButtonAim,       // right mouse button (headshot / aim)
        kButtonUse,       // F (use)
        kButtonReload,    // R (reload)
        kButtonJump,      // LSHIFT (jump, vehicle wheelie)
        kButtonDodge,     // SPACE (shootdodge)
        kButtonMenu,      // Escape (pause / menu back)
        kButtonEnter,     // Return (menu select)
        kButtonUp,        // Up arrow (menu)
        kButtonDown,      // Down arrow (menu)
        kButtonLeft,      // Left arrow (menu)
        kButtonRight,     // Right arrow (menu)
        kButtonCount
    };

    enum ActionKind
    {
        kActionKey,        // sets/clears a DIK key
        kActionMouseButton // sets/clears a DirectInput mouse button index
    };

    struct TouchButton
    {
        ButtonId id;
        ActionKind kind;
        uint8_t code;      // DIK code or mouse button index
        const char* label; // short text drawn on the button ("" = none)
        // Center position and radius as fractions of the frame width/height
        // (x uses width, y uses height; radius uses the smaller dimension).
        float x;
        float y;
        float radius;
    };

    // The virtual stick: center and radius in fractions of the frame.
    struct TouchStick
    {
        float x;
        float y;
        float radius;
    };

    struct OverlayState
    {
        bool active[kButtonCount];
        bool stickActive;
        float stickX; // -1..1
        float stickY; // -1..1
    };

    // Returns the layout descriptors.  The returned pointer is static and
    // valid until the next call; *count (when non-null) receives the count.
    // kButtonStick is always the first entry.
    const TouchButton* Buttons(int* count = nullptr);

    // Returns the virtual stick geometry.
    TouchStick Stick();

    // Hit-tests a normalized point (x,y in 0..1, origin top-left) for a frame
    // of width x height pixels.  Returns the button id or kButtonCount when
    // nothing was hit.
    ButtonId HitTest(float x, float y, uint32_t width, uint32_t height);

    // Virtual stick axes from a normalized finger position.  Each coordinate
    // is in [-1, 1], clamped to the unit circle.
    void StickAxes(float x, float y, uint32_t width, uint32_t height,
                   float* outX, float* outY);

    // Maps stick axes to a bitmask over the four movement keys:
    // bit 0 = W (run), bit 1 = S (run_backwards), bit 2 = A, bit 3 = D.
    // Threshold 0.35 keeps the center dead zone stable.
    uint32_t StickKeyMask(float axisX, float axisY);

    // Converts a drag delta in pixels into mouse lX/lY deltas.
    void DragDelta(float dxPixels, float dyPixels, int32_t* outX,
                   int32_t* outY);

    // Paints the touch controls into dst.
    //
    // blend=false: dst is a transparent RGBA8 overlay buffer of stride
    //              pitch bytes; shapes are written with straight alpha.
    // blend=true:  dst is an opaque BGRA8/BGRX8 frame buffer (byte order
    //              B,G,R,A); shapes are alpha-blended over existing pixels.
    void PaintOverlay(uint8_t* dst, uint32_t width, uint32_t height,
                      uint32_t pitch, bool blend, const OverlayState& state);

    // Composes the touch overlay (and an optional prebuilt RGBA8 top-left
    // overlay strip such as the FPS readout) into a single tight RGBA8 image
    // for GPU compositing, so the GPU and CPU present paths produce identical
    // output.  Returns false and zeroes the outputs when the inputs cannot be
    // composed.
    bool ComposeOverlayRgba(uint32_t width, uint32_t height,
                            const OverlayState* state,
                            const uint8_t* extraRgba, uint32_t extraWidth,
                            uint32_t extraHeight, const uint8_t** outPixels,
                            uint32_t* outWidth, uint32_t* outHeight);
}
