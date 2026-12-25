// PlacesMenu: the map's list of saved places: save where you are, go to, rename or delete one. A ModMenuScreen over the map, like
// PrefabMenu. Main thread. docs/ui.md "The map".
#ifndef Eden_PlacesMenu_h
#define Eden_PlacesMenu_h

#include "Places.h"

namespace PlacesMenu {

enum { SERIAL = -3 };   // ModMenuScreen::serial() while it is up

void open();
void close();           // nothing if it is not open
void save(const Places::Place& p);   // asks for its name; the list, if open, then shows it
int rowOf(size_t place);             // row 0 saves

}  // namespace PlacesMenu

#endif
