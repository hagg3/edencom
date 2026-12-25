// PrefabMenu: the building tools' list of prefabs: save the box as one, place, rename or delete one. It is a ModMenuScreen
// over the running world, so every input works as it does there. Main thread. docs/player-input-camera.md "Prefabs".
#ifndef Eden_PrefabMenu_h
#define Eden_PrefabMenu_h

namespace PrefabMenu {

enum { SERIAL = -2 };   // ModMenuScreen::serial() while it is up

void open();
bool isOpen();
void close();           // and lets go of the pictures; nothing if it is not open
void update();          // once a frame in Select mode: a picture at a time, and files that came or went

// The rows, for the harness: SAVE, FOLDER (a computer's only), then the prefabs in Prefab::list()'s order.
int saveRow();
int rowOf(const char* name);   // -1 = not listed

}  // namespace PrefabMenu

#endif
