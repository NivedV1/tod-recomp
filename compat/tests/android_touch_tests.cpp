#include "android_touch.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace
{
    int failures = 0;

    void check(const bool ok, const char* const what)
    {
        std::printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
        if (!ok)
            ++failures;
    }

    const compat_touch::TouchButton* FindButton(const compat_touch::ButtonId id)
    {
        int count = 0;
        const compat_touch::TouchButton* const buttons =
            compat_touch::Buttons(&count);
        for (int i = 0; i < count; ++i)
            if (buttons[i].id == id)
                return &buttons[i];
        return nullptr;
    }

    bool Near(const float a, const float b, const float epsilon = 1e-4f)
    {
        return std::fabs(a - b) <= epsilon;
    }
}

int main()
{
    // ----- Layout table ---------------------------------------------------
    int count = 0;
    const compat_touch::TouchButton* const buttons =
        compat_touch::Buttons(&count);
    check(buttons != nullptr && count == compat_touch::kButtonCount,
          "button table exposes every id");
    check(count == 13, "layout has 13 controls");
    check(buttons[0].id == compat_touch::kButtonStick,
          "stick is first in hit-test order");

    const compat_touch::TouchButton* const fire =
        FindButton(compat_touch::kButtonFire);
    check(fire && fire->kind == compat_touch::kActionMouseButton &&
              fire->code == 0,
          "FIRE maps to left mouse button");
    const compat_touch::TouchButton* const aim =
        FindButton(compat_touch::kButtonAim);
    check(aim && aim->kind == compat_touch::kActionMouseButton &&
              aim->code == 1,
          "AIM maps to right mouse button");
    const compat_touch::TouchButton* const use =
        FindButton(compat_touch::kButtonUse);
    check(use && use->kind == compat_touch::kActionKey &&
              use->code == compat_touch::kDikF,
          "USE maps to DIK F");
    const compat_touch::TouchButton* const reload =
        FindButton(compat_touch::kButtonReload);
    check(reload && reload->code == compat_touch::kDikR,
          "RLD maps to DIK R");
    const compat_touch::TouchButton* const jump =
        FindButton(compat_touch::kButtonJump);
    check(jump && jump->code == compat_touch::kDikLShift,
          "JMP maps to DIK LSHIFT");
    const compat_touch::TouchButton* const dodge =
        FindButton(compat_touch::kButtonDodge);
    check(dodge && dodge->code == compat_touch::kDikSpace,
          "DGE maps to DIK SPACE");
    const compat_touch::TouchButton* const menu =
        FindButton(compat_touch::kButtonMenu);
    check(menu && menu->code == compat_touch::kDikEscape,
          "ESC maps to DIK Escape");
    const compat_touch::TouchButton* const enter =
        FindButton(compat_touch::kButtonEnter);
    check(enter && enter->code == compat_touch::kDikReturn,
          "GO maps to DIK Return");

    bool uniquePositions = true;
    for (int i = 0; i < count; ++i)
        for (int j = i + 1; j < count; ++j)
        {
            const float dx = buttons[i].x - buttons[j].x;
            const float dy = buttons[i].y - buttons[j].y;
            if (dx * dx + dy * dy < 1e-8f)
                uniquePositions = false;
        }
    check(uniquePositions, "buttons have distinct centers");

    bool inFrame = true;
    for (int i = 0; i < count; ++i)
    {
        if (buttons[i].x < 0.0f || buttons[i].x > 1.0f ||
            buttons[i].y < 0.0f || buttons[i].y > 1.0f ||
            buttons[i].radius <= 0.0f)
            inFrame = false;
    }
    check(inFrame, "button centers and radii are inside the normalized frame");

    const compat_touch::TouchStick stick = compat_touch::Stick();
    check(stick.x > 0.0f && stick.x < 0.5f && stick.y > 0.5f &&
              stick.radius > 0.0f,
          "stick sits in the lower-left quadrant");

    // ----- HitTest --------------------------------------------------------
    check(compat_touch::HitTest(stick.x, stick.y, 1280, 720) ==
              compat_touch::kButtonStick,
          "hit test selects the stick at its center");
    check(compat_touch::HitTest(fire->x, fire->y, 1280, 720) ==
              compat_touch::kButtonFire,
          "hit test selects FIRE at its center");
    check(compat_touch::HitTest(0.50f, 0.50f, 1280, 720) >=
              compat_touch::kButtonCount,
          "screen center is free for mouselook");

    // r>=1.0 is always outside every button.
    check(compat_touch::HitTest(fire->x + 1.0f, fire->y, 1280, 720) >=
              compat_touch::kButtonCount,
          "point beyond the right edge hits nothing");

    // Stick radius is measured against min(width,height), not width.
    {
        const float stickRadiusPx = stick.radius * 720.0f;
        const float xIn = (stick.x * 1280.0f + stickRadiusPx * 0.5f) / 1280.0f;
        const float xOut = (stick.x * 1280.0f + stickRadiusPx * 1.5f) / 1280.0f;
        check(compat_touch::HitTest(xIn, stick.y, 1280, 720) ==
                  compat_touch::kButtonStick,
              "stick hit uses the smaller frame dimension");
        check(compat_touch::HitTest(xOut, stick.y, 1280, 720) !=
                  compat_touch::kButtonStick,
              "point outside the stick radius misses the stick");
    }
    check(compat_touch::HitTest(0.5f, 0.5f, 0, 720) >=
              compat_touch::kButtonCount,
          "hit test rejects zero width");

    // ----- StickAxes ------------------------------------------------------
    {
        float ax = 0.0f;
        float ay = 0.0f;
        compat_touch::StickAxes(stick.x, stick.y, 1280, 720, &ax, &ay);
        check(Near(ax, 0.0f) && Near(ay, 0.0f),
              "stick center gives zero axes");

        const float radius = stick.radius * 720.0f;
        const float upY = (stick.y * 720.0f - radius) / 720.0f;
        compat_touch::StickAxes(stick.x, upY, 1280, 720, &ax, &ay);
        check(Near(ax, 0.0f) && Near(ay, -1.0f),
              "stick pushed fully up gives (0,-1)");

        const float rightX = (stick.x * 1280.0f + radius) / 1280.0f;
        compat_touch::StickAxes(rightX, stick.y, 1280, 720, &ax, &ay);
        check(Near(ax, 1.0f) && Near(ay, 0.0f),
              "stick pushed fully right gives (1,0)");

        // Beyond the rim is clamped to the unit circle, not the square.
        const float diagX = (stick.x * 1280.0f + radius * 2.0f) / 1280.0f;
        const float diagY = (stick.y * 720.0f - radius * 2.0f) / 720.0f;
        compat_touch::StickAxes(diagX, diagY, 1280, 720, &ax, &ay);
        const float length = std::sqrt(ax * ax + ay * ay);
        check(Near(length, 1.0f, 1e-3f) && ax > 0.0f && ay < 0.0f,
              "stick axes clamp to the unit circle");

        compat_touch::StickAxes(0.0f, 0.0f, 0, 0, &ax, &ay);
        check(Near(ax, 0.0f) && Near(ay, 0.0f),
              "stick axes are zero without a surface");
    }

    // ----- StickKeyMask ---------------------------------------------------
    check(compat_touch::StickKeyMask(0.0f, 0.0f) == 0,
          "stick center is inside the dead zone");
    check(compat_touch::StickKeyMask(0.30f, 0.30f) == 0,
          "stick just inside the dead zone presses nothing");
    check(compat_touch::StickKeyMask(0.0f, -0.9f) == (1u << 0),
          "stick up drives W");
    check(compat_touch::StickKeyMask(0.0f, 0.9f) == (1u << 1),
          "stick down drives S");
    check(compat_touch::StickKeyMask(-0.9f, 0.0f) == (1u << 2),
          "stick left drives A");
    check(compat_touch::StickKeyMask(0.9f, 0.0f) == (1u << 3),
          "stick right drives D");
    check(compat_touch::StickKeyMask(-0.9f, -0.9f) ==
              ((1u << 0) | (1u << 2)),
          "diagonal up-left drives W and A");
    check(compat_touch::StickKeyMask(0.9f, 0.9f) ==
              ((1u << 1) | (1u << 3)),
          "diagonal down-right drives S and D");
    check(compat_touch::StickKeyMask(0.5f, 0.0f) == (1u << 3),
          "axis right at 0.5 leaves the dead zone");

    // ----- DragDelta ------------------------------------------------------
    {
        int32_t dx = 0;
        int32_t dy = 0;
        compat_touch::DragDelta(12.4f, -3.6f, &dx, &dy);
        check(dx == 12 && dy == -4,
              "drag delta rounds to nearest pixel with sign");
        compat_touch::DragDelta(0.0f, 0.0f, &dx, &dy);
        check(dx == 0 && dy == 0, "zero drag stays zero");
        compat_touch::DragDelta(2.5f, -2.5f, &dx, &dy);
        check(dx == 3 && dy == -3, "half pixels round away from zero");
        compat_touch::DragDelta(-0.4f, 0.4f, &dx, &dy);
        check(dx == 0 && dy == 0, "sub-half pixel drag rounds to zero");
        compat_touch::DragDelta(1.0f, 2.0f, nullptr, nullptr);
        check(true, "drag delta accepts null outputs");
    }

    // ----- PaintOverlay (RGBA overlay) -----------------------------------
    {
        const uint32_t width = 320;
        const uint32_t height = 180;
        std::vector<uint8_t> overlay(width * height * 4, 0);
        compat_touch::OverlayState state = {};
        compat_touch::PaintOverlay(overlay.data(), width, height, width * 4,
                                   false, state);

        bool anyOpaque = false;
        bool anyAlpha = false;
        bool allZeroAlphaZeroRgb = true;
        for (size_t i = 0; i < overlay.size(); i += 4)
        {
            if (overlay[i + 3] != 0)
            {
                anyOpaque = true;
                if (overlay[i + 3] < 255)
                    anyAlpha = true;
            }
            else if (overlay[i] || overlay[i + 1] || overlay[i + 2])
                allZeroAlphaZeroRgb = false;
        }
        check(anyOpaque && anyAlpha,
              "overlay draws translucent pixels with straight alpha");
        check(allZeroAlphaZeroRgb,
              "transparent overlay pixels carry no stray color");

        // The button center must now be painted.
        const size_t offset =
            (static_cast<size_t>(fire->y * height) * width +
             static_cast<size_t>(fire->x * width)) * 4;
        check(overlay[offset + 3] > 0, "FIRE center is painted");
        // Corner pixels away from every control remain transparent.
        check(overlay[3] == 0, "top-left corner is unpainted");
        std::vector<uint8_t> guard(width * height * 4 + 32, 0xCC);
        compat_touch::PaintOverlay(guard.data(), width, height, width * 4,
                                   false, state);
        bool guardIntact = true;
        for (size_t i = guard.size() - 32; i < guard.size(); ++i)
            if (guard[i] != 0xCC)
                guardIntact = false;
        check(guardIntact, "overlay painter leaves trailing guard bytes intact");
    }

    // ----- PaintOverlay (BGRA blend) -------------------------------------
    {
        const uint32_t width = 320;
        const uint32_t height = 180;
        const uint32_t pitch = width * 4;
        std::vector<uint8_t> frame(static_cast<size_t>(pitch) * height, 0);
        for (size_t i = 0; i < frame.size(); i += 4)
        {
            frame[i] = 10;     // B
            frame[i + 1] = 20; // G
            frame[i + 2] = 30; // R
            frame[i + 3] = 40; // A (must become opaque)
        }
        compat_touch::OverlayState state = {};
        compat_touch::PaintOverlay(frame.data(), width, height, pitch, true,
                                   state);

        // Painted pixels become opaque; the blend never exceeds one pixel.
        const size_t stickOffset =
            (static_cast<size_t>(stick.y * height) * width +
             static_cast<size_t>(stick.x * width)) * 4;
        check(frame[stickOffset + 3] == 255,
              "BGRA blend path writes opaque alpha on painted pixels");
        check(frame[stickOffset] != 10 || frame[stickOffset + 1] != 20 ||
                  frame[stickOffset + 2] != 30,
              "BGRA blend path writes the stick over the frame");

        // A point far from all controls stays at the original frame color.
        const size_t leftEdge = (static_cast<size_t>(height - 1) * width) * 4;
        check(frame[leftEdge] == 10 && frame[leftEdge + 1] == 20 &&
                  frame[leftEdge + 2] == 30 && frame[leftEdge + 3] == 40,
              "BGRA blend leaves untouched frame pixels alone");
    }

    // ----- PaintOverlay argument validation ------------------------------
    {
        compat_touch::OverlayState state = {};
        std::vector<uint8_t> small(16, 0);
        compat_touch::PaintOverlay(nullptr, 4, 4, 16, false, state);
        compat_touch::PaintOverlay(small.data(), 0, 4, 16, false, state);
        compat_touch::PaintOverlay(small.data(), 4, 0, 16, false, state);
        compat_touch::PaintOverlay(small.data(), 4, 4, 8, false, state);
        check(true, "overlay painter rejects invalid arguments safely");
    }

    // ----- ComposeOverlayRgba --------------------------------------------
    {
        const uint32_t width = 320;
        const uint32_t height = 180;
        compat_touch::OverlayState state = {};
        state.active[compat_touch::kButtonFire] = true;
        state.stickActive = true;
        state.stickX = 0.7f;
        state.stickY = -0.2f;

        std::vector<uint8_t> extra(32 * 16 * 4, 0);
        for (size_t i = 0; i < extra.size(); i += 4)
        {
            extra[i] = 255;
            extra[i + 1] = 0;
            extra[i + 2] = 0;
            extra[i + 3] = 128;
        }
        const uint8_t* composed = nullptr;
        uint32_t composedWidth = 0;
        uint32_t composedHeight = 0;
        check(compat_touch::ComposeOverlayRgba(
                  width, height, &state, extra.data(), 32, 16, &composed,
                  &composedWidth, &composedHeight),
              "compose overlay succeeds");
        check(composed && composedWidth == width && composedHeight == height,
              "composed overlay is the full frame size");

        // The transfer box is composited over the touch overlay.
        const size_t boxOffset = (5u * width + 5u) * 4u;
        check(composed && composed[boxOffset + 3] == 255 &&
                  composed[boxOffset + 0] > 100 &&
                  composed[boxOffset + 1] < 5,
              "extra overlay strip is blended on top");

        // Touch overlay still visible outside the extra box.
        const size_t fireOffset =
            (static_cast<size_t>(fire->y * height) * width +
             static_cast<size_t>(fire->x * width)) * 4;
        check(composed && composed[fireOffset + 3] > 0,
              "touch overlay is preserved outside the extra strip");

        const uint8_t* untouched = nullptr;
        uint32_t w = 99;
        uint32_t h = 99;
        check(!compat_touch::ComposeOverlayRgba(0, height, &state, nullptr, 0,
                                                0, &untouched, &w, &h) &&
                  untouched == nullptr && w == 0 && h == 0,
              "compose overlay rejects zero width and zeroes outputs");
        check(!compat_touch::ComposeOverlayRgba(width, height, nullptr,
                                                nullptr, 0, 0, &untouched, &w,
                                                &h),
              "compose overlay needs at least one source");
        check(compat_touch::ComposeOverlayRgba(width, height, nullptr,
                                               extra.data(), 32, 16,
                                               &untouched, &w, &h),
              "compose overlay accepts an extra strip alone");
        check(!compat_touch::ComposeOverlayRgba(width, height, &state,
                                                extra.data(), 32, 16, nullptr,
                                                &w, &h),
              "compose overlay rejects null output pointer");
    }

    if (failures == 0)
        std::printf("all android touch tests passed\n");
    else
        std::printf("%d android touch test(s) failed\n", failures);
    return failures == 0 ? 0 : 1;
}
