// The engine's variants of the compositor's shaders that cut the holes, made on the headset from its own SteamVR
// (needs spirv-dis/spirv-as/spirv-val from SteamOS and python3; share/<app>/gen_holes_spv.py).
#pragma once

namespace peek {

// Makes any variant not there yet. made: one was made now (the compositor uses it after it restarts).
// Returns false if any is missing.
bool ensure_shaders(bool& made);

}  // namespace peek
