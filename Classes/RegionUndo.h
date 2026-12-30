// RegionUndo: undo and redo for the building tools. A tool writes through edit(), never through Region::write. An entry is
// the box that changed, before and after, packed; the oldest go when the memory limit is reached, all of them when the
// world closes (a warp keeps them). Nothing is allocated before the first edit. Main thread, before the frame's mesh pass,
// like Region. docs/world-and-terrain.md "Undo for boxes".
#ifndef Eden_RegionUndo_h
#define Eden_RegionUndo_h

#include "Region.h"

namespace RegionUndo {

// Region::write, remembered. Refuses what that refuses, and an edit too large to remember. Drops what could be redone.
// A player it buries is lifted to the first free space above, here and in step().
bool edit(int x, int z, int y, const Region::Clip& k, int flags, const uint8_t* mask, Region::Result* res, std::string* why);

void liftPlayer();   // that lift, for a Region::write nobody undoes (a mod script's)

enum Did {
    DONE,
    NOTHING,   // no edit left on that side
    AWAY,      // its area isn't loaded: goThere(), then again
    REFUSED,   // *why says why; the world and the history are as they were
};
struct Outcome {
    int cells = 0;   // put back
    int kept = 0;    // left alone: changed since by someone or something other than a running liquid
    int lost = 0;    // signs and command blocks the world has no room for
};
Did step(bool redo, Outcome* out, std::string* why);
bool can(bool redo);
// Warps the player to the middle of the area step(redo) needs, which loads all of it. False: the save failed and nothing
// moved, or there is no such edit.
bool goThere(bool redo);
// A button or key: step(), the result in the status line, and a dialog that offers goThere() when the area is away.
void press(bool redo);

void reset();        // the world closes
size_t bytes();      // held now
size_t limit();      // 2 MB on Air 2-class devices, 8 MB elsewhere

extern size_t testLimit;    // --region-selftest: a limit of its own (0 = none)
extern bool testClobber;    // --region-mutate=clobber: step() writes over what was changed since
extern bool testKeepNew;    // --region-mutate=keepsigns: step() leaves the signs and command blocks the last write put there

}  // namespace RegionUndo

#endif
