#pragma once

#include <cstdint>

// Returns true when TOD_COMPAT_GAME_TRACE is set (non-empty, not "0").
bool CompatGameTraceEnabled();

// Installs optional inline hooks into the loaded game image for debugging:
// TextBox::SetText, TextBox::SetTextSlotIndex, Control::GetStateInfo,
// Node::CallPropertySetter, Node::TriggerScript, Node::TriggerGlobalScript
// and Bullet::Shoot_Impl.  Does nothing unless TOD_COMPAT_GAME_TRACE is
// enabled.
void CompatInstallGameTrace(uint32_t imageBase);
