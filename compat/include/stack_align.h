#pragma once

// The 32-bit Windows code only guarantees 4-byte stack alignment, while SDL2
// and FFmpeg may execute aligned SSE instructions.  Functions that call into
// those libraries are annotated so GCC emits a stack-realignment prologue.
#if defined(__i386__) && defined(__GNUC__)
#define COMPAT_ALIGNED_STACK __attribute__((force_align_arg_pointer))
#else
#define COMPAT_ALIGNED_STACK
#endif
