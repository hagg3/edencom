// Places: the spots a player named, kept in the world's `.emod` (record 17 PLACES, docs/emod-file-format.md) and so synced with
// it. The map shows and edits them (MapScreen, PlacesMenu). None in a multiplayer session. Main thread.
#ifndef Eden_Places_h
#define Eden_Places_h

#include "EdenWorldStore.h"

namespace Places {

typedef emod::PlaceEntry Place;

const std::vector<Place>& list();
const char* closed();                           // why no place can be added or changed in this world; NULL = they can
bool full();

Place here();                                   // the player's feet and view, without a name
Place onTop(int x, int z, float top);           // the middle of a block, looking as the player does
void add(Place p, const std::string& typed);    // an empty name becomes freeName(). Not when closed() or full()
void rename(size_t i, const std::string& typed);   // nothing if no name is left
void remove(size_t i);
std::string freeName();
bool go(Place p);                               // saves and loads the land there, as Terrain::warpToPoint; false = it could not

// FileManager's.
void load(const uint8_t* rec, size_t n);        // a world is in; n = 0: it has none
bool needsSave();
std::vector<uint8_t> encode();
void saved();                                   // the commit is durable

extern bool testForget;                         // mutation: a change is never owed to the file

}  // namespace Places

#endif
