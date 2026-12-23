#pragma once
#include <cstdint>

// Install the compatibility hooks that expose the widescreen display modes in
// the game's display-mode list and settings menu.
void CompatResolutionInstall(uint32_t imageBase);

// Replace a resolution text-box label (when `slot` is one of the original
// resolution text slots) with the label of the current compatibility mode.
bool CompatResolutionOverrideTextSlot(void* textBox, int slot);
