#pragma once

#include <cstdint>
#include <string>

// Replaces the first `stolenBytes` bytes of a 32-bit x86 function with an
// absolute jump to `replacementAddress` and returns a callable trampoline in
// `trampolineAddress` that executes the stolen bytes followed by a jump back
// to the instruction after them.
//
// The stolen byte range must cover complete instructions and at least 6 bytes
// (the size of the absolute `push imm32; ret` jump).  The caller is
// responsible for verifying that the target function's prologue matches what
// it expects before calling this.
bool CompatInstallInlineHook(uint32_t targetAddress, uint32_t replacementAddress,
                              uint32_t stolenBytes, uint32_t* trampolineAddress,
                              std::string* error = nullptr);
