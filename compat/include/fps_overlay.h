#pragma once

#include <cstddef>
#include <cstdint>

// Reusable frame-rate overlay for the compatibility layer's present paths.
// The drawing routines only touch CPU pixel memory (no SDL/D3D dependency) so
// the same overlay can be used by future OpenGL/Vulkan present paths.

// Returns true when the overlay is enabled.  It is the OR of
// CompatFpsOverlaySetEnabled(true) (the --show-fps command-line flag) and the
// TOD_COMPAT_SHOW_FPS environment variable (non-empty and not "0").
bool CompatFpsOverlayEnabled();

// Enables the overlay explicitly (used by --show-fps).  The environment
// variable still applies as an independent OR source.
void CompatFpsOverlaySetEnabled(bool enabled);

// Accounts for one presented frame.  While enabled, logs the average FPS for
// the completed interval to stderr about once per second as
// "compat: [<epoch>] fps: <fps>".
void CompatFpsOverlayOnPresent();

// Returns the most recent FPS estimate (0 before any interval has been
// measured).
double CompatFpsOverlayCurrentFps();

// Formats the displayed status text, e.g. "FPS: 123.4".  Writes a
// NUL-terminated string when bufferSize > 0 and returns the number of
// characters written (excluding the terminator).
size_t CompatFpsOverlayFormatText(char* buffer, size_t bufferSize, double fps);

// Draws the overlay (white 5x7 bitmap text over a semi-transparent dark
// background) into the top-left corner of an ARGB8888 pixel buffer (memory
// byte order B,G,R,A, matching SDL_PIXELFORMAT_ARGB8888 on little-endian).
// The buffer is clipped to width/height; pitchBytes must be at least
// width * 4.
void CompatFpsOverlayDrawArgb8888(uint8_t* pixels, uint32_t width,
                                   uint32_t height, uint32_t pitchBytes,
                                   double fps);

// Convenience overload using the latest FPS estimate.
void CompatFpsOverlayDrawArgb8888(uint8_t* pixels, uint32_t width,
                                   uint32_t height, uint32_t pitchBytes);

// Builds a tightly packed RGBA8 overlay image for GPU compositing, aligned so
// that drawing it at the top-left of a frameWidth x frameHeight frame matches
// the layout of CompatFpsOverlayDrawArgb8888.  The image has a transparent
// background except for the semi-transparent dark box behind the text and the
// opaque white glyphs.  On success returns true and sets *pixels (internal
// storage valid until the next call), *width and *height.  Returns false and
// zeroes the outputs for invalid arguments.
bool CompatFpsOverlayBuildRgba(uint32_t frameWidth, uint32_t frameHeight,
                                double fps, const uint8_t** pixels,
                                uint32_t* width, uint32_t* height);
