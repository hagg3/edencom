// Prefab: a Region::Clip as a file, `.epfab`, the format VuencEdit saves and opens, in the folder Prefabs beside Worlds.
// The bytes, the reading of files from outside, and the folder; no UI (PrefabMenu). Main thread. docs/prefab-file-format.md.
#ifndef Eden_Prefab_h
#define Eden_Prefab_h

#include <stddef.h>
#include <stdint.h>
#include <string>
#include <vector>
#include "Region.h"

namespace Prefab {

// Where the clip was copied: its lowest corner in the world's (x, z, y), and VuencEdit's round-trip mark.
struct Origin { int x = 0, z = 0, y = 0; uint8_t source = 0; uint64_t trip = 0; };

struct Loaded {
    Region::Clip clip;        // only stock blocks; Clip::columns for a shaped one
    Origin origin;
    bool hasOrigin = false;
    int standIns = 0;         // blocks and small cells no world knows, now stone
    bool badRecords = false;  // its signs and command blocks are damaged, and left out
};

// Stock blocks only: a mod block becomes the stand-in its name carries, small ones too. How many did.
int stock(Region::Clip* k);

// The file before it is packed, and packed. The clip must be stock(). One with a shape is version 2, any other version 1.
std::vector<uint8_t> encode(const Region::Clip& k, const Origin& at);
std::vector<uint8_t> pack(const std::vector<uint8_t>& raw);
// Packed or not. False: *why, for the player. Nothing is allocated on the word of a header that is over the size limit
// (Region::maxCells()), and no more is unpacked than its size can need.
bool decode(const uint8_t* data, size_t n, Loaded* out, std::string* why);

bool measure(const uint8_t* data, size_t n, int* nx, int* nz, int* ny, std::string* why);   // from the file's first bytes; refuses as decode() does

// ---- the folder
struct Entry {
    std::string name;         // without .epfab
    std::string file;         // in dir()
    int nx = 0, nz = 0, ny = 0;
    std::string why;          // not empty: it can't be used
};
std::string dir();
std::vector<Entry> list();    // by name; a bad file is listed with its reason. Makes the folder
std::string cleanName(const std::string& typed);   // what a file on any system may be called; "" if nothing is left
std::string freeName();       // "Prefab 1", or the next one that is free
bool taken(const std::string& name, std::string* as = nullptr);   // upper and lower case are the same name; *as: how it is written
bool save(const std::string& name, const Region::Clip& k, const Origin& at, std::string* why);   // replaces
bool load(const std::string& file, Loaded* out, std::string* why);
bool rename(const std::string& file, const std::string& name, std::string* why);                 // never replaces
bool remove(const std::string& file);

extern bool testAxes;         // --region-mutate=prefabaxes: files in a clip's own order

}  // namespace Prefab

#endif
