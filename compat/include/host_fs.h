#pragma once

// Android x86 coexistence between the Windows TEB on %fs and ART's thread
// TLS, which also lives in %fs. When the compatibility layer executes game
// code, %fs points at our Windows TEB. Calls into SDL2 may enter Java/JNI,
// where ART dereferences %fs to find its Thread object; those calls must run
// with the host (ART) selector restored. CompatHostFsScope saves the TEB
// selector, switches to the thread's host selector for the duration of the
// scope, and switches back afterwards. On desktop and non-x86 targets it is a
// no-op.

#if defined(__ANDROID__) && defined(__i386__)
void CompatEnterHostFs();
void CompatLeaveHostFs();

struct CompatHostFsScope
{
    CompatHostFsScope() { CompatEnterHostFs(); }
    ~CompatHostFsScope() { CompatLeaveHostFs(); }
    CompatHostFsScope(const CompatHostFsScope&) = delete;
    CompatHostFsScope& operator=(const CompatHostFsScope&) = delete;
};
#else
struct CompatHostFsScope
{
};
#endif
