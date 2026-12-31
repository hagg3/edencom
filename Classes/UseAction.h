// UseAction.h - the *Use* action: what the player could use right now, and doing it. One action on every input: a key,
// a controller button, or the round button on the thing itself (touch). Rules: docs/player-input-camera.md "Use".
#ifndef Eden_UseAction_h
#define Eden_UseAction_h

#include <cstdint>

namespace UseAction {

// a command block; a mod block with the `usable` trait; a door (its bottom half); a creature a script made usable
enum Kind { NONE, COMMAND, BLOCK, DOOR, CREATURE };
struct Target {
    int kind = NONE;
    int x = 0, z = 0, y = 0;          // the voxel, in Terrain's argument order
    int slot = -1;                    // CREATURE: its slot and generation (Model.h)
    uint32_t gen = 0;
    float sx = 0, sy = 0;             // its centre on the screen (point space, y up); touch only
};

constexpr float REACH = 3.0f;         // blocks, from the player's eye

const Target& target();               // this frame's; kind NONE = nothing to use
const char* verb();                   // what using it does, for the hint and the button
void press();                         // use it, in this frame's update(). Works with any tool or none in hand
void hold();                          // a finger is on the button: keep this target. Call every frame it is
bool held();                          // hold() was called since the last update()
void update();                        // World::update, once a frame, after the player moved

}

#endif
