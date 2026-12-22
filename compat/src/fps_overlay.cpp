#include "fps_overlay.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

namespace
{
    struct Glyph
    {
        char character;
        uint8_t rows[7]; // bit 4 = leftmost column, bit 0 = rightmost
    };

    // Built-in 5x7 bitmap font covering A-Z (lowercase is folded to upper),
    // digits and the punctuation used by status strings.
    const Glyph kFont[] = {
        { ' ', { 0, 0, 0, 0, 0, 0, 0 } },
        { '!', { 4, 4, 4, 4, 4, 0, 4 } },
        { '%', { 25, 26, 4, 4, 8, 11, 19 } },
        { '+', { 0, 4, 4, 31, 4, 4, 0 } },
        { '-', { 0, 0, 0, 14, 0, 0, 0 } },
        { '.', { 0, 0, 0, 0, 0, 4, 4 } },
        { '/', { 1, 1, 2, 4, 8, 16, 16 } },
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
        { ':', { 0, 0, 4, 0, 0, 4, 0 } },
        { '?', { 14, 17, 1, 2, 4, 0, 4 } },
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
        { '_', { 0, 0, 0, 0, 0, 0, 31 } },
    };

    const Glyph* FindGlyph(char character)
    {
        if (character >= 'a' && character <= 'z')
            character = static_cast<char>(character - 'a' + 'A');
        for (const Glyph& glyph : kFont)
        {
            if (glyph.character == character)
                return &glyph;
        }
        return nullptr;
    }

    double MonotonicSeconds()
    {
        struct timespec ts = {};
        clock_gettime(CLOCK_MONOTONIC, &ts);
        return static_cast<double>(ts.tv_sec) +
               static_cast<double>(ts.tv_nsec) / 1e9;
    }

    double RealtimeSeconds()
    {
        struct timespec ts = {};
        clock_gettime(CLOCK_REALTIME, &ts);
        return static_cast<double>(ts.tv_sec) +
               static_cast<double>(ts.tv_nsec) / 1e9;
    }

    struct FpsState
    {
        bool explicitEnabled = false;
        bool started = false;
        double intervalStart = 0.0;
        uint64_t intervalFrames = 0;
        double currentFps = 0.0;
    };

    FpsState g_Fps;

    bool ReadEnvEnabled()
    {
        const char* const value = std::getenv("TOD_COMPAT_SHOW_FPS");
        return value && *value && std::strcmp(value, "0") != 0;
    }

    void BlendBackground(uint8_t* const pixels, const uint32_t width,
                          const uint32_t height, const uint32_t pitch,
                          const int x, const int y, const int w, const int h)
    {
        const int x0 = x < 0 ? 0 : x;
        const int y0 = y < 0 ? 0 : y;
        const int x1 = x + w > static_cast<int>(width)
                            ? static_cast<int>(width) : x + w;
        const int y1 = y + h > static_cast<int>(height)
                            ? static_cast<int>(height) : y + h;
        for (int py = y0; py < y1; ++py)
        {
            uint8_t* const row = pixels + static_cast<size_t>(py) * pitch;
            for (int px = x0; px < x1; ++px)
            {
                uint8_t* const pixel = row + static_cast<size_t>(px) * 4;
                // Semi-transparent black: keep ~37% of the original colour.
                pixel[0] = static_cast<uint8_t>(
                    (static_cast<uint32_t>(pixel[0]) * 95u) / 255u);
                pixel[1] = static_cast<uint8_t>(
                    (static_cast<uint32_t>(pixel[1]) * 95u) / 255u);
                pixel[2] = static_cast<uint8_t>(
                    (static_cast<uint32_t>(pixel[2]) * 95u) / 255u);
            }
        }
    }

    void FillWhiteRect(uint8_t* const pixels, const uint32_t width,
                        const uint32_t height, const uint32_t pitch,
                        const int x, const int y, const int w, const int h)
    {
        const int x0 = x < 0 ? 0 : x;
        const int y0 = y < 0 ? 0 : y;
        const int x1 = x + w > static_cast<int>(width)
                            ? static_cast<int>(width) : x + w;
        const int y1 = y + h > static_cast<int>(height)
                            ? static_cast<int>(height) : y + h;
        for (int py = y0; py < y1; ++py)
        {
            uint8_t* const row = pixels + static_cast<size_t>(py) * pitch;
            for (int px = x0; px < x1; ++px)
            {
                uint8_t* const pixel = row + static_cast<size_t>(px) * 4;
                pixel[0] = 255;
                pixel[1] = 255;
                pixel[2] = 255;
                pixel[3] = 255;
            }
        }
    }
}

bool CompatFpsOverlayEnabled()
{
    return g_Fps.explicitEnabled || ReadEnvEnabled();
}

void CompatFpsOverlaySetEnabled(const bool enabled)
{
    g_Fps.explicitEnabled = enabled;
}

void CompatFpsOverlayOnPresent()
{
    if (!CompatFpsOverlayEnabled())
        return;

    const double now = MonotonicSeconds();
    if (!g_Fps.started)
    {
        g_Fps.started = true;
        g_Fps.intervalStart = now;
        g_Fps.intervalFrames = 0;
        g_Fps.currentFps = 0.0;
        return;
    }

    ++g_Fps.intervalFrames;
    const double elapsed = now - g_Fps.intervalStart;
    if (elapsed > 0.0)
        g_Fps.currentFps = static_cast<double>(g_Fps.intervalFrames) / elapsed;

    if (elapsed >= 1.0)
    {
        const double fps = static_cast<double>(g_Fps.intervalFrames) / elapsed;
        g_Fps.currentFps = fps;
        std::fprintf(stderr, "compat: [%.3f] fps: %.1f\n",
                     RealtimeSeconds(), fps);
        std::fflush(stderr);
        g_Fps.intervalStart = now;
        g_Fps.intervalFrames = 0;
    }
}

double CompatFpsOverlayCurrentFps()
{
    return g_Fps.currentFps;
}

size_t CompatFpsOverlayFormatText(char* const buffer, const size_t bufferSize,
                                   const double fps)
{
    if (!buffer || bufferSize == 0)
        return 0;
    const int written = std::snprintf(buffer, bufferSize, "FPS: %.1f", fps);
    if (written <= 0)
        buffer[0] = '\0';
    const size_t length = written < 0
                               ? 0
                               : static_cast<size_t>(written);
    return length < bufferSize ? length : bufferSize - 1;
}

void CompatFpsOverlayDrawArgb8888(uint8_t* const pixels, const uint32_t width,
                                   const uint32_t height,
                                   const uint32_t pitchBytes, const double fps)
{
    if (!pixels || width == 0 || height == 0 || pitchBytes < width * 4u)
        return;

    char text[64];
    const size_t length = CompatFpsOverlayFormatText(text, sizeof(text), fps);
    const int scale = height >= 240 ? 2 : 1;
    const int glyphWidth = 5 * scale;
    const int glyphHeight = 7 * scale;
    const int spacing = scale;
    const int padding = 4;
    const int border = 3;

    int textWidth = 0;
    if (length > 0)
    {
        textWidth = static_cast<int>(length) * glyphWidth +
                     static_cast<int>(length - 1) * spacing;
    }
    const int backgroundX = border;
    const int backgroundY = border;
    const int backgroundWidth = textWidth + padding * 2;
    const int backgroundHeight = glyphHeight + padding * 2;

    BlendBackground(pixels, width, height, pitchBytes, backgroundX,
                     backgroundY, backgroundWidth, backgroundHeight);

    for (size_t i = 0; i < length; ++i)
    {
        const Glyph* const glyph = FindGlyph(text[i]);
        if (!glyph)
            continue;
        const int glyphX = backgroundX + padding +
                            static_cast<int>(i) * (glyphWidth + spacing);
        const int glyphY = backgroundY + padding;
        for (int row = 0; row < 7; ++row)
        {
            const uint8_t bits = glyph->rows[row];
            for (int column = 0; column < 5; ++column)
            {
                if ((bits & (1u << (4 - column))) == 0)
                    continue;
                FillWhiteRect(pixels, width, height, pitchBytes,
                               glyphX + column * scale, glyphY + row * scale,
                               scale, scale);
            }
        }
    }
}

void CompatFpsOverlayDrawArgb8888(uint8_t* const pixels, const uint32_t width,
                                   const uint32_t height,
                                   const uint32_t pitchBytes)
{
    CompatFpsOverlayDrawArgb8888(pixels, width, height, pitchBytes,
                                  CompatFpsOverlayCurrentFps());
}
