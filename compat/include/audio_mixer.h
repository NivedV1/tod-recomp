#pragma once

#include <cstdint>

// Software DirectSound mixer backed by SDL2 audio output.
//
// Each DirectSound buffer owns a CompatAudioBuffer describing its PCM data and
// playback state. Buffers are registered when created and unregistered when
// released; the mixer mixes every registered buffer whose PLAYING status bit is
// set.
struct CompatAudioBuffer
{
    uint8_t* data = nullptr;
    uint32_t byteLength = 0;

    uint32_t sampleRate = 44100;
    uint16_t channels = 2;
    uint16_t bitsPerSample = 16;

    // Position in bytes from the start of the buffer, fractional while mixing.
    double position = 0.0;
    // Effective playback frequency in Hz (DirectSound SetFrequency). 0 means
    // sampleRate.
    uint32_t frequency = 0;
    // DirectSound volume in hundredths of a decibel (0 = full scale,
    // -10000 = minimum).
    int32_t volume = 0;
    // DirectSound pan from -10000 (left) through 0 (center) to +10000 (right).
    int32_t pan = 0;
    // DSBSTATUS_* flags.
    uint32_t status = 0;
    // True while the buffer is registered with the mixer.
    bool registered = false;
    // Monotonic timestamp (nanoseconds) of the last mixer position update.
    // Used to interpolate GetCurrentPosition between audio callbacks.
    uint64_t lastMixTimestampNs = 0;
    // Completed loop lengths keep the mixer and reported cursors on an
    // unwrapped timeline, so callback jitter cannot masquerade as a wrap.
    double loopedBytes = 0.0;
    uint64_t lastReportedAbsolute = 0;
    uint64_t lastReportedTimestampNs = 0;
    bool hasReportedPosition = false;
};

constexpr uint32_t kCompatDsbStatusPlaying = 0x00000001u;
constexpr uint32_t kCompatDsbStatusLooping = 0x00000004u;

// Converts a DirectSound hundredths-of-a-decibel volume to a linear gain.
float CompatAudioVolumeToGain(int32_t volume);

// Converts a DirectSound pan value (-10000..10000) to linear left/right gains.
void CompatAudioPanToGains(int32_t pan, float* left, float* right);

// Registers/detaches a buffer with the mixer. Registration is required before
// the buffer is audible. Detaching waits for the audio callback to release the
// buffer, so the caller may free it afterwards.
bool CompatAudioMixerRegister(CompatAudioBuffer* buffer);
void CompatAudioMixerUnregister(CompatAudioBuffer* buffer);

// Serializes access to buffer state between game threads and the SDL audio
// callback. The lock is recursive and only guards short state updates; it is
// never held while the game writes PCM data.
void CompatAudioMixerLock();
void CompatAudioMixerUnlock();

// Returns the play cursor in bytes at monotonic time `nowNs`, interpolated
// between mixer callbacks so callers polling faster than the audio callback
// rate see a smooth cursor. Updates the buffer's reported-position guard.
uint32_t CompatAudioPlayPositionAt(CompatAudioBuffer* buffer, uint64_t nowNs);

// Mixes `frames` stereo S16 frames at `deviceRate` into `out` (interleaved
// left/right). Advances the position of every playing buffer and clears
// PLAYING on non-looping buffers that reach their end. Does not require the
// SDL audio device to be running, which makes it usable from unit tests.
void CompatAudioMixerMix(int16_t* out, uint32_t frames, uint32_t deviceRate);

// Starts/stops the SDL2 audio device. Start is lazy and safe to call
// repeatedly; if no audio device can be opened, Start logs the failure once
// and starts the silent fallback clock so buffer cursors and end-of-stream
// flags still advance (the game keeps running silently).
bool CompatAudioMixerStart();
void CompatAudioMixerStop();
bool CompatAudioMixerIsRunning();
bool CompatAudioMixerUsingSilentFallback();
uint32_t CompatAudioMixerDeviceRate();

// Optional overrides (Android diagnostics):
// - SetDriver forces the SDL audio backend name (e.g. "dummy" or a nonexistent
//   name to exercise the silent fallback).
// - SetTrace logs the interval, min, max and average between audio mixer
//   callbacks (TOD_COMPAT_AUDIO_TRACE) to measure Android AAudio jitter.
void CompatAudioMixerSetDriver(const char* driver);
void CompatAudioMixerSetTrace(bool enabled);
