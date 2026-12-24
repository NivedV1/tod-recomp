#pragma once

#include <cstdint>

// Built-in Ghost Rider first version (--ghost-rider / --mode=ghost-rider).
//
// - Runtime texture override: decodes the original D3D9 textures on first use
//   and replaces the player's four RAM textures (and the generic car
//   effect-map textures) with Ghost Rider-styled textures.  Custom PNG/BMP/JPG
//   images can be dropped into mods/ghost_rider/textures/<name>.<ext>.
// - Screen-space Hellfire overlay: draws animated flames around the player
//   character's projected on-screen bounding box.
// - Uses the game's existing vehicles as the Hellcycle: the generic vehicle
//   body/detail textures are overridden with charred/fiery versions, draws
//   using them get wheel/exhaust flames, and a moving vehicle leaves a fading
//   Hellfire trail.
// - Flame Chain: a 16-node Verlet rope drawn from the player's right hand
//   toward a moving target (or latched onto the Hellcycle when it is visible).
//   Pressing G or the middle mouse button while the player is on screen
//   performs a Flame Chain strike: the chain lashes to the aim point and the
//   game's own attack input is pulsed so the strike can deal real damage
//   through the game's weapon handling.

void CompatGhostRiderRequest();
bool CompatGhostRiderRequested();

// Loads custom textures (if present) and builds the built-in replacement
// textures.  Safe to call once before the game runs.
void CompatGhostRiderInit();

// Called from TextureRgba() after a texture's RGBA8 pixels have been decoded.
// Returns true when the texture matched a Ghost Rider target and `rgba` was
// replaced in place.
bool CompatGhostRiderOverrideTexture(uint32_t width, uint32_t height,
                                      uint8_t* rgba,
                                      const char** matchedName);

// Screen-space rectangle of the player draws seen during the current frame.
void CompatGhostRiderRecordScreenRect(float minX, float minY, float maxX,
                                       float maxY);

// Screen-space rectangle of draws using the overridden vehicle textures seen
// during the current frame (the existing-vehicle Hellcycle).
void CompatGhostRiderRecordVehicleRect(float minX, float minY, float maxX,
                                        float maxY);

// Builds a full-frame RGBA overlay containing the Hellfire effect around the
// recorded player rectangle.  Returns nullptr when no player draw was seen.
// The returned buffer is owned by the module and stays valid until the next
// call or until CompatGhostRiderEndFrame().
uint8_t* CompatGhostRiderBuildOverlay(uint32_t frameWidth,
                                       uint32_t frameHeight,
                                       uint32_t* width, uint32_t* height);

// Called after a frame is presented: resets the recorded rectangle and
// advances the flame animation.
bool CompatGhostRiderPlayerDrawn();
void CompatGhostRiderEndFrame();
