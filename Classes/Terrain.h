//
//  Terrain.h
//  prototype
//
//  Created by Ari Ronen on 10/11/10.
//  Copyright 2010 __MyCompanyName__. All rights reserved.
//
#ifndef Eden_Terrain_h
#define Eden_Terrain_h



#include <stdint.h>
#include <array>
#include <atomic>
#include <functional>
#include <set>
#include "Texture2D.h"
#include "Graphics.h"
#include "TerrainChunk.h"
#include "SmallHost.h"   // MB.2: the host API
#include "Player.h"
#include "Util.h"
#include "TerrainGenerator.h"
#include "Globals.h"
#include "Liquids.h"
#include "Portal.h"
#include "Firework.h"
//#import "Constants.h"
class Player;
class TerrainChunk;
class TerrainGenerator;
class Portal;
class Firework;

// g_xz_stride is T_SIZE*T_HEIGHT precomputed (Constants.h): the world height is a runtime
// per-world value now, and this macro is the hottest thing in the engine -- keeping the
// x-stride as its own global costs one load instead of a multiply on every block access.
#define GBLOCKIDXCLEAN(x,z,y)  ((x+g_offcx)%T_SIZE)*g_xz_stride + ((z+g_offcz)%T_SIZE)*g_world_height + y
#define GBLOCKIDX(x,z,y) GBLOCKIDXCLEAN((x),(z),(y))
#define GBLOCK(x,z,y) blockarray[GBLOCKIDX(x,z,y)]
#define GBLOCK_SAFE(x,z,y) blockarray[(GBLOCKIDX(x,z,y)+T_BLOCKS)%T_BLOCKS]
#define GBLOCKR(x,z,y) GBLOCK((int)(x),(int)(z),(int)(y))

// B.5b-1a: the resident window's first chunk on one axis, for a player at block coordinate p.
// Stock was floor(p/16)-T_RADIUS, which spans [pc-9, pc+9): the +edge is only 128-144 blocks
// away. Centring on the nearest chunk CORNER instead puts it 136-152 blocks away on every side,
// so the meshed region (the window minus its data-only outer ring) reaches 120-136, past every
// fog end. EVERY site that picks the window must use this, or a load and the streamer disagree
// about which columns belong and one of them streams a whole row back
// (WORKING/render-distance-runtime-plan-2026-10-11.md §1.3).
static inline int windowOriginChunk(float p){
    return (int)floorf((p+CHUNK_SIZE*0.5f)/CHUNK_SIZE)-T_RADIUS;
}

class Terrain  {
public:
	TerrainGenerator* tgen;
	int n_chunks;
	bool loaded;
	Vector home;
	int level_seed;
	int nburn;
    Vector skycolor,final_skycolor;
    TerrainChunk **chunkTable;

	std::string world_name;   // G.2b-2: the open world's file name ("" = none; was a retained NSString*)
    Liquids* liquids;
    Portal* portals;
    Firework* fireworks;
    std::atomic<int> counter;   // QA.7: columns loaded; the load pthread counts, the menu's progress reads
    
    Terrain();
    ~Terrain();
    void loadTerrain(const std::string& name);
    bool update(float etime);
    void setLand(int x,int z,int y,int type, bool chunkToo);
    bool setColor(int x,int z,int y, color8 color);
    void buildBlock(int x,int z,int y);
    void paintBlock(int x,int z,int y, int color);
    void destroyBlock(int x,int z,int y,bool blast=false);   // blast: an explosion's removal
    void burnBlock(int x,int z,int y, bool causedByExplosion);
    void updateChunks(int x,int z,int y,int type);
    // MP.3b: one cell to (type, color) with no refusals and no effects -- liquid source out/in,
    // lightbox light out/in, updateChunks (air drops signs/CMB1), the paint, the light refresh.
    // CmdScript's setCell (after its refusals) and MpWorld's remote apply share it. color<0 on air
    // leaves the cell's colour alone (updateChunks already zeroes it); on a block it means 0.
    void setCellState(int x,int z,int y,int type,int color);
    int getLand(int x,int z,int y);
    int getColor(int x,int z,int y);
    void refreshChunksInRadius(int x,int z,int y,int radius);
    bool warpToPoint(float x,float z,float y);   // false = the save failed, nothing moved (QA.5), or the load did: to the menu (EFF.21)
    void blocktntexplode(int x,int z,int y,int type);
    void explode(int x,int z,int y);
    void addToUpdateList(int cx,int cy,int cz);
    void prepareAndLoadGeometry();
    void addChunk(TerrainChunk* chunk,int cx,int cy,int cz, bool rebuild);
    // ---- MB.2: small-block hosts (SmallHost.h; docs/world-and-terrain.md "Small blocks") ----
    // The host at a voxel, or null (not a host, not resident).
    const SmallHost* hostAt(int x,int z,int y);
    // One cell of size 1/m (m 2 or 4) at (cx,cz,cy) in that size's grid of voxel (x,z,y) becomes (type, paint);
    // type 0 removes it. A plain voxel (air or an allowed block) becomes a host of its own type first; a 1/4 cell
    // upgrades a 1/2 host; the result is stored canonical (D7: a uniform host collapses to its block or to air, a
    // 1/4 host that fits 1/2 becomes 1/2). Refused (false, *why) in a multiplayer session, for a type that cannot be
    // small, a block that cannot be split, a column not resident, the 257th host in a chunk, and when the world
    // file cannot take small blocks (FileManager::prepareSmallBlocks). Marks the chunk modified and re-meshes it.
    bool setCell(int x,int z,int y,int m,int cx,int cz,int cy,int type,int paint,std::string* why);
    // setCell for paint alone: the non-air cells under the 1/m cell take `paint`; types and air stay (a plain block is
    // split first, under setCell's rules). False with *why empty when no paint would change.
    bool paintCell(int x,int z,int y,int m,int cx,int cz,int cy,int paint,std::string* why);
    // The host at (x,z,y) becomes air (a size-1 mine). False if it is not a host.
    bool clearHost(int x,int z,int y);
    // MB.4: can a 1/m cell (m 2 or 4) go at (cx,cz,cy) of voxel (x,z,y)? An air voxel yes; a host yes when every cell the
    // new one covers is air; anything else (a block, a liquid, an unloaded column) no.
    bool smallCellFree(int x,int z,int y,int m,int cx,int cz,int cy);
    // MB.4: every non-air cell of the host at (x,z,y) takes `paint` (a size-1 paint); stored canonical like setCell. False if none changed.
    bool paintHost(int x,int z,int y,int paint);
    // addChunk's first step: drop entries whose voxel is not 80, and set each 80 without an entry (an orphan: an
    // unflagged world, a damaged record) to (0, 0) WITHOUT marking the chunk modified, counted in g_orphan80.
    void resolveHosts(TerrainChunk* chunk);
    // ---- Doors (docs/world-and-terrain.md "Doors"). Every call takes either half. ----
    // Open: since *Use* opened it, until *Use* again or the world closes (never saved). In a multiplayer session: while
    // the player is next to it.
    bool doorIsOpen(int x,int z,int y);
    // What stops the player: a shut door's thin panel, on the side it is drawn on. False = nothing does (an open
    // door, and every door in a session).
    struct DoorPanel{float x0,x1,z0,z1;};
    bool doorBlocks(int x,int z,int y,DoorPanel* panel);
    // *Use* on a door, with its sound. False, and nothing happens, while the player or a creature is where it would shut.
    bool toggleDoor(int x,int z,int y);
    void render();
    void render2();
    void unloadTerrain(bool exitToMenu);
    bool warpToHome();   // QA.5: as warpToPoint
    bool anyChunkModified();   // QA.5: an edit in the window that no commit holds
    void clearBlocks();
    void colort(float r,float g,float b);
    void endDynamics(bool endLiquids);
    // B.5b-1b ring streaming: chunk column (cx,cz) is leaving the window. Its burn nodes end the way
    // endDynamics ends them (the block becomes air) and its liquid nodes are dropped, so nothing
    // keyed by its absolute coordinates outlives it to simulate against the column that lands in
    // its slot. Returns the number of nodes dropped. dynamicsOutsideWindow() is the probe (must be 0).
    int dropDynamicsInColumn(int cx,int cz);
    // A bulk edit (Region.h) has just written every cell `at` accepts: fires there go out (the block stays), liquid
    // nodes there are forgotten, and doors with either half there are shut.
    void dropDynamicsAt(const std::function<bool(int x,int z,int y)>& at);
    // FX-8: the one way a column lands in its slot, for the ring and the bulk reload alike: drop the
    // occupant's dynamics, evict-save it if it holds edits, then readColumn. false = the occupant kept
    // its slot because the save failed (saveFailed latches it for the rest of this frame's landings).
    bool landColumn(int cx,int cz,bool& saveFailed);
    int dynamicsOutsideWindow();
    // --evict-selftest's bug-put-back switches (gate 6): skip the evict-save / the node dropping.
    static bool testNoEvictSave, testNoDropDynamics;
    // --console-selftest's QA.9 bug-put-back switch (mutation flipburst): the mesh pass is unbudgeted again.
    static bool testUnbudgetedMesh;
    static double meshFrameMs;           // OPT.F1: the mesh pass's time cap a frame (0 = none)
    static double streamFrameMs;         // OPT.F12: a bulk reload's read cap a frame, from the pass's start (0 = none)
    static int meshPassWorst;            // most budget-counted chunks one mesh pass took (the harness zeroes it)
    static const int meshChunkBudget;    // BULK_RELOAD_CHUNK_BUDGET
    void allocateMemory();
    void deallocateMemory();
    void shootFirework(int x,int z,int y);
    
    
private:
    bool editCell(int x,int z,int y,int m,int cx,int cz,int cy,int type,int paint,bool paintOnly,std::string* why);
    std::set<std::array<int,3>> openDoors;   // bottom halves, (x,z,y); main thread only
    int tntSoundForBlast(int x,int z,int y);
};

float calcLight(int x,int z,int y,float shadow,int coord);
void calcLight3(int x,int z,int y,float shadow,float out[3]);   // Q.1 F26: one light fetch, three channels
 int getLandc(int x,int z,int y);
 int getLandc2(int x,int z,int y);
// B.5b-1b: does the window's slot for block column (x,z) hold that column right now?
bool isColumnResident(int x,int z);
// MB.2: host voxels loaded as air since the last loadTerrain (Terrain::resolveHosts); the first one is logged.
extern int g_orphan80;
int getColorc(int x,int z,int y);
bool isOnFire(int x ,int z, int y);
int getRampType(int x,int z,int y, int t, bool fullWhenEnclosed=false);

#endif


