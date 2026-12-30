#include "android_touch.h"

#include <cmath>
#include <cstring>
#include <vector>

namespace compat_touch
{
    namespace
    {
        // The on-screen layout.  Positions and radii are fractions of the
        // frame; radii are measured against the smaller frame dimension so
        // buttons stay circular on any aspect ratio.
        //
        // Left side: virtual stick.  Right side: action buttons.  Top-right:
        // small menu buttons.  Any touch in the right half that is not on a
        // button becomes relative mouselook.
        const TouchButton kButtons[] = {
            { kButtonStick, kActionKey, 0, "",
              0.115f, 0.740f, 0.125f },
            { kButtonFire, kActionMouseButton, 0, "FIRE",
              0.845f, 0.760f, 0.085f },
            { kButtonAim, kActionMouseButton, 1, "AIM",
              0.935f, 0.580f, 0.060f },
            { kButtonUse, kActionKey, kDikF, "USE",
              0.755f, 0.600f, 0.055f },
            { kButtonReload, kActionKey, kDikR, "RLD",
              0.645f, 0.760f, 0.050f },
            { kButtonJump, kActionKey, kDikLShift, "JMP",
              0.920f, 0.870f, 0.065f },
            { kButtonDodge, kActionKey, kDikSpace, "DGE",
              0.715f, 0.865f, 0.060f },
            { kButtonMenu, kActionKey, kDikEscape, "ESC",
              0.955f, 0.115f, 0.045f },
            { kButtonEnter, kActionKey, kDikReturn, "GO",
              0.875f, 0.100f, 0.045f },
            { kButtonUp, kActionKey, kDikUp, "^",
              0.600f, 0.075f, 0.035f },
            { kButtonDown, kActionKey, kDikDown, "V",
              0.600f, 0.175f, 0.035f },
            { kButtonLeft, kActionKey, kDikLeft, "<",
              0.548f, 0.125f, 0.035f },
            { kButtonRight, kActionKey, kDikRight, ">",
              0.652f, 0.125f, 0.035f },
        };
        static_assert(static_cast<int>(sizeof(kButtons) / sizeof(kButtons[0])) ==
                          kButtonCount,
                      "button table must match ButtonId");

        struct Glyph
        {
            char character;
            uint8_t rows[7];
        };

        const Glyph kFont[] = {
            { ' ', { 0, 0, 0, 0, 0, 0, 0 } },
            { '-', { 0, 0, 0, 14, 0, 0, 0 } },
            { '<', { 1, 2, 4, 8, 4, 2, 1 } },
            { '>', { 16, 8, 4, 2, 4, 8, 16 } },
            { '^', { 4, 14, 21, 4, 4, 4, 4 } },
            { 'A', { 14, 17, 17, 31, 17, 17, 17 } },
            { 'B', { 30, 17, 17, 30, 17, 17, 30 } },
            { 'C', { 14, 17, 16, 16, 16, 17, 14 } },
            { 'D', { 30, 17, 17, 17, 17, 17, 30 } },
            { 'E', { 31, 16, 16, 30, 16, 16, 31 } },
            { 'F', { 31, 16, 16, 30, 16, 16, 16 } },
            { 'G', { 14, 17, 16, 23, 17, 17, 15 } },
            { 'H', { 17, 17, 17, 31, 17, 17, 17 } },
            { 'I', { 14, 4, 4, 4, 4, 4, 14 } },
            { 'J', { 7, 2, 2, 2, 2, 18, 12 } },
            { 'K', { 17, 18, 20, 24, 20, 18, 17 } },
            { 'L', { 16, 16, 16, 16, 16, 16, 31 } },
            { 'M', { 17, 27, 21, 21, 17, 17, 17 } },
            { 'N', { 17, 25, 21, 19, 17, 17, 17 } },
            { 'O', { 14, 17, 17, 17, 17, 17, 14 } },
            { 'P', { 30, 17, 17, 30, 16, 16, 16 } },
            { 'Q', { 14, 17, 17, 17, 21, 18, 13 } },
            { 'R', { 30, 17, 17, 30, 20, 18, 17 } },
            { 'S', { 15, 16, 16, 14, 1, 1, 30 } },
            { 'T', { 31, 4, 4, 4, 4, 4, 4 } },
            { 'U', { 17, 17, 17, 17, 17, 17, 14 } },
            { 'V', { 17, 17, 17, 17, 17, 10, 4 } },
            { 'W', { 17, 17, 17, 21, 21, 27, 17 } },
            { 'X', { 17, 17, 10, 4, 10, 17, 17 } },
            { 'Y', { 17, 17, 10, 4, 4, 4, 4 } },
            { 'Z', { 31, 1, 2, 4, 8, 16, 31 } },
            { '0', { 14, 17, 17, 17, 17, 17, 14 } },
            { '1', { 4, 12, 4, 4, 4, 4, 14 } },
            { '2', { 14, 17, 1, 2, 4, 8, 31 } },
            { '3', { 30, 1, 1, 14, 1, 1, 30 } },
            { '4', { 2, 6, 10, 18, 31, 2, 2 } },
            { '5', { 31, 16, 30, 1, 1, 17, 14 } },
            { '6', { 6, 8, 16, 30, 17, 17, 14 } },
            { '7', { 31, 1, 2, 4, 8, 8, 8 } },
            { '8', { 14, 17, 17, 14, 17, 17, 14 } },
            { '9', { 14, 17, 17, 15, 1, 2, 12 } },
        };

        const Glyph* FindGlyph(const char c)
        {
            char folded = c;
            if (folded >= 'a' && folded <= 'z')
                folded = static_cast<char>(folded - 'a' + 'A');
            for (const Glyph& glyph : kFont)
                if (glyph.character == folded)
                    return &glyph;
            // Symbols (^, <, >) are stored verbatim, not case-folded.
            for (const Glyph& glyph : kFont)
                if (glyph.character == c)
                    return &glyph;
            return nullptr;
        }

        inline void WritePixel(uint8_t* p, const uint8_t r, const uint8_t g,
                               const uint8_t b, const uint8_t a,
                               const bool blend)
        {
            if (!blend)
            {
                // Overlay image: tightly packed RGBA8.
                p[0] = r;
                p[1] = g;
                p[2] = b;
                p[3] = a;
                return;
            }
            // Frame buffer: ARGB8888/BGRX8888 little-endian bytes B,G,R,A.
            const uint32_t inv = 255u - a;
            p[0] = static_cast<uint8_t>((b * a + p[0] * inv + 127u) / 255u);
            p[1] = static_cast<uint8_t>((g * a + p[1] * inv + 127u) / 255u);
            p[2] = static_cast<uint8_t>((r * a + p[2] * inv + 127u) / 255u);
            p[3] = 255;
        }

        void DrawCircle(uint8_t* const dst, const uint32_t width,
                        const uint32_t height, const uint32_t pitch,
                        const float cx, const float cy, const float radius,
                        const uint8_t fillR, const uint8_t fillG,
                        const uint8_t fillB, const uint8_t fillA,
                        const uint8_t borderR, const uint8_t borderG,
                        const uint8_t borderB, const uint8_t borderA,
                        const bool blend)
        {
            if (!dst || radius <= 0.0f)
                return;
            const float thickness = radius * 0.12f < 3.0f ? 3.0f
                                                          : radius * 0.12f;
            const float inner = radius - thickness;
            const float outer2 = radius * radius;
            const float inner2 = inner > 0.0f ? inner * inner : -1.0f;
            const int x0 = static_cast<int>(cx - radius - 1.0f);
            const int y0 = static_cast<int>(cy - radius - 1.0f);
            const int x1 = static_cast<int>(cx + radius + 1.0f);
            const int y1 = static_cast<int>(cy + radius + 1.0f);
            for (int py = y0; py <= y1; ++py)
            {
                if (py < 0 || static_cast<uint32_t>(py) >= height)
                    continue;
                for (int px = x0; px <= x1; ++px)
                {
                    if (px < 0 || static_cast<uint32_t>(px) >= width)
                        continue;
                    const float dx = static_cast<float>(px) + 0.5f - cx;
                    const float dy = static_cast<float>(py) + 0.5f - cy;
                    const float d2 = dx * dx + dy * dy;
                    if (d2 > outer2)
                        continue;
                    uint8_t* const p =
                        dst + static_cast<size_t>(py) * pitch +
                        static_cast<size_t>(px) * 4u;
                    if (d2 >= inner2)
                        WritePixel(p, borderR, borderG, borderB, borderA,
                                   blend);
                    else
                        WritePixel(p, fillR, fillG, fillB, fillA, blend);
                }
            }
        }

        void DrawLabel(uint8_t* const dst, const uint32_t width,
                       const uint32_t height, const uint32_t pitch,
                       const float cx, const float cy, const float radius,
                       const char* label, const uint8_t r, const uint8_t g,
                       const uint8_t b, const uint8_t a, const bool blend)
        {
            if (!dst || !label || !*label)
                return;
            const int length = static_cast<int>(std::strlen(label));
            int scale = 1;
            for (int candidate = 12; candidate >= 1; --candidate)
            {
                const float textWidth =
                    static_cast<float>(length * 6 - 1) * candidate;
                const float textHeight = 7.0f * candidate;
                if (textWidth <= radius * 1.55f &&
                    textHeight <= radius * 1.05f)
                {
                    scale = candidate;
                    break;
                }
            }
            const int glyphWidth = 5 * scale;
            const int glyphHeight = 7 * scale;
            const int spacing = scale;
            const int totalWidth =
                length * glyphWidth + (length - 1) * spacing;
            const int startX =
                static_cast<int>(cx - totalWidth * 0.5f + 0.5f);
            const int startY =
                static_cast<int>(cy - glyphHeight * 0.5f + 0.5f);
            for (int i = 0; i < length; ++i)
            {
                const Glyph* const glyph = FindGlyph(label[i]);
                if (!glyph)
                    continue;
                const int gx = startX + i * (glyphWidth + spacing);
                for (int row = 0; row < 7; ++row)
                {
                    const uint8_t bits = glyph->rows[row];
                    for (int col = 0; col < 5; ++col)
                    {
                        if ((bits & (1u << (4 - col))) == 0)
                            continue;
                        for (int dy = 0; dy < scale; ++dy)
                        {
                            const int py = startY + row * scale + dy;
                            if (py < 0 ||
                                static_cast<uint32_t>(py) >= height)
                                continue;
                            for (int dx = 0; dx < scale; ++dx)
                            {
                                const int px = gx + col * scale + dx;
                                if (px < 0 ||
                                    static_cast<uint32_t>(px) >= width)
                                    continue;
                                uint8_t* const p =
                                    dst + static_cast<size_t>(py) * pitch +
                                    static_cast<size_t>(px) * 4u;
                                WritePixel(p, r, g, b, a, blend);
                            }
                        }
                    }
                }
            }
        }
    }

    const TouchButton* Buttons(int* count)
    {
        if (count)
            *count = kButtonCount;
        return kButtons;
    }

    TouchStick Stick()
    {
        TouchStick stick = {};
        for (int i = 0; i < kButtonCount; ++i)
        {
            if (kButtons[i].id == kButtonStick)
            {
                stick.x = kButtons[i].x;
                stick.y = kButtons[i].y;
                stick.radius = kButtons[i].radius;
                break;
            }
        }
        return stick;
    }

    ButtonId HitTest(const float x, const float y, const uint32_t width,
                     const uint32_t height)
    {
        if (width == 0 || height == 0)
            return kButtonCount;
        const float px = x * static_cast<float>(width);
        const float py = y * static_cast<float>(height);
        const float minDim = height < width ? static_cast<float>(height)
                                            : static_cast<float>(width);
        for (int i = 0; i < kButtonCount; ++i)
        {
            const TouchButton& button = kButtons[i];
            const float cx = button.x * static_cast<float>(width);
            const float cy = button.y * static_cast<float>(height);
            const float radius = button.radius * minDim;
            const float dx = px - cx;
            const float dy = py - cy;
            if (dx * dx + dy * dy <= radius * radius)
                return button.id;
        }
        return kButtonCount;
    }

    void StickAxes(const float x, const float y, const uint32_t width,
                   const uint32_t height, float* outX, float* outY)
    {
        float axisX = 0.0f;
        float axisY = 0.0f;
        if (width > 0 && height > 0)
        {
            const TouchStick stick = Stick();
            const float minDim = height < width ? static_cast<float>(height)
                                                : static_cast<float>(width);
            const float radius = stick.radius * minDim;
            if (radius > 0.0f)
            {
                axisX = (x * static_cast<float>(width) -
                         stick.x * static_cast<float>(width)) /
                        radius;
                axisY = (y * static_cast<float>(height) -
                         stick.y * static_cast<float>(height)) /
                        radius;
            }
        }
        const float length = std::sqrt(axisX * axisX + axisY * axisY);
        if (length > 1.0f)
        {
            axisX /= length;
            axisY /= length;
        }
        if (outX)
            *outX = axisX;
        if (outY)
            *outY = axisY;
    }

    uint32_t StickKeyMask(const float axisX, const float axisY)
    {
        constexpr float kDeadZone = 0.35f;
        uint32_t mask = 0;
        if (axisY < -kDeadZone)
            mask |= 1u << 0; // W
        if (axisY > kDeadZone)
            mask |= 1u << 1; // S
        if (axisX < -kDeadZone)
            mask |= 1u << 2; // A
        if (axisX > kDeadZone)
            mask |= 1u << 3; // D
        return mask;
    }

    void DragDelta(const float dxPixels, const float dyPixels, int32_t* outX,
                   int32_t* outY)
    {
        // 1:1 pixel drag; the game applies its own mouse sensitivity.
        const float dx = dxPixels >= 0.0f ? dxPixels + 0.5f : dxPixels - 0.5f;
        const float dy = dyPixels >= 0.0f ? dyPixels + 0.5f : dyPixels - 0.5f;
        if (outX)
            *outX = static_cast<int32_t>(dx);
        if (outY)
            *outY = static_cast<int32_t>(dy);
    }

    void PaintOverlay(uint8_t* const dst, const uint32_t width,
                      const uint32_t height, const uint32_t pitch,
                      const bool blend, const OverlayState& state)
    {
        if (!dst || width == 0 || height == 0 || pitch < width * 4u)
            return;
        const float minDim = height < width ? static_cast<float>(height)
                                            : static_cast<float>(width);
        for (int i = 0; i < kButtonCount; ++i)
        {
            const TouchButton& button = kButtons[i];
            const bool active = button.id < kButtonCount &&
                                state.active[button.id];
            if (button.id == kButtonStick)
            {
                const float cx = button.x * static_cast<float>(width);
                const float cy = button.y * static_cast<float>(height);
                const float radius = button.radius * minDim;
                DrawCircle(dst, width, height, pitch, cx, cy, radius,
                           state.stickActive ? 40 : 0,
                           state.stickActive ? 90 : 0,
                           state.stickActive ? 120 : 0,
                           state.stickActive ? 110 : 80, 255, 255, 255,
                           state.stickActive ? 230 : 170, blend);
                float axisX = state.stickX;
                float axisY = state.stickY;
                const float length =
                    std::sqrt(axisX * axisX + axisY * axisY);
                if (length > 1.0f)
                {
                    axisX /= length;
                    axisY /= length;
                }
                const float knobX =
                    cx + axisX * radius * 0.50f;
                const float knobY =
                    cy + axisY * radius * 0.50f;
                DrawCircle(dst, width, height, pitch, knobX, knobY,
                           radius * 0.34f, 255, 255, 255, 210, 220, 220,
                           220, 255, blend);
                continue;
            }
            const float cx = button.x * static_cast<float>(width);
            const float cy = button.y * static_cast<float>(height);
            const float radius = button.radius * minDim;
            if (active)
                DrawCircle(dst, width, height, pitch, cx, cy, radius, 60,
                           170, 255, 125, 255, 255, 255, 255, blend);
            else
                DrawCircle(dst, width, height, pitch, cx, cy, radius, 0, 0,
                           0, 95, 255, 255, 255, 185, blend);
            DrawLabel(dst, width, height, pitch, cx, cy, radius,
                      button.label, 255, 255, 255, 255, blend);
        }
    }

    namespace
    {
        std::vector<uint8_t> g_ComposeOverlay;

        inline void BlendRgbaOver(uint8_t* const dst, const uint8_t* const src)
        {
            const uint32_t sa = src[3];
            if (sa == 0)
                return;
            if (sa == 255)
            {
                dst[0] = src[0];
                dst[1] = src[1];
                dst[2] = src[2];
                dst[3] = 255;
                return;
            }
            const uint32_t inv = 255u - sa;
            dst[0] = static_cast<uint8_t>((src[0] * sa + dst[0] * inv + 127u) /
                                          255u);
            dst[1] = static_cast<uint8_t>((src[1] * sa + dst[1] * inv + 127u) /
                                          255u);
            dst[2] = static_cast<uint8_t>((src[2] * sa + dst[2] * inv + 127u) /
                                          255u);
            dst[3] = 255;
        }
    }

    bool ComposeOverlayRgba(const uint32_t width, const uint32_t height,
                            const OverlayState* const state,
                            const uint8_t* const extraRgba,
                            const uint32_t extraWidth,
                            const uint32_t extraHeight,
                            const uint8_t** const outPixels,
                            uint32_t* const outWidth,
                            uint32_t* const outHeight)
    {
        if (outPixels)
            *outPixels = nullptr;
        if (outWidth)
            *outWidth = 0;
        if (outHeight)
            *outHeight = 0;
        if (!outPixels || !outWidth || !outHeight || width == 0 || height == 0)
            return false;
        if (!state && (!extraRgba || extraWidth == 0 || extraHeight == 0))
            return false;
        g_ComposeOverlay.assign(static_cast<size_t>(width) * height * 4u, 0);
        if (state)
            PaintOverlay(g_ComposeOverlay.data(), width, height, width * 4u,
                         false, *state);
        if (extraRgba && extraWidth && extraHeight)
        {
            // The extra strip was rendered for the same frame dimensions and
            // is clipped to the frame here.
            const uint32_t copyWidth = extraWidth < width ? extraWidth : width;
            const uint32_t copyHeight =
                extraHeight < height ? extraHeight : height;
            for (uint32_t y = 0; y < copyHeight; ++y)
            {
                const uint8_t* const srcRow =
                    extraRgba + static_cast<size_t>(y) * extraWidth * 4u;
                uint8_t* const dstRow =
                    g_ComposeOverlay.data() +
                    static_cast<size_t>(y) * width * 4u;
                for (uint32_t x = 0; x < copyWidth; ++x)
                    BlendRgbaOver(dstRow + x * 4u, srcRow + x * 4u);
            }
        }
        *outPixels = g_ComposeOverlay.data();
        *outWidth = width;
        *outHeight = height;
        return true;
    }
}
