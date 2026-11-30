//
//  TerrainChunk.h
//  prototype
//
//  Created by Ari Ronen on 10/18/10.
//  Copyright 2010 __MyCompanyName__. All rights reserved.
//
#ifndef Eden_TerrainChunk_h
#define Eden_TerrainChunk_h


#include <stdint.h>

#include "Terrain.h"
#include "glu.h"
#include "Resources.h"
#include "Util.h"
#include "Globals.h"
#include "Renderer.h"   // G.5b-6: the chunk buffers are R::Buf
#include "SmallHost.h"  // MB.2

class Terrain;
typedef struct _static_object{
    Vector pos;
    int type;
    int ani;
    int dir;
    bool open;
    color8 color;
    float rot;
}StaticObject;

#define CC(x,z,y) ((int)(x)*(CHUNK_SIZE*CHUNK_SIZE)+(int)(z)*(CHUNK_SIZE)+(int)(y))

class TerrainChunk {
	
public:
	
    block8 pblocks[CHUNK_SIZE*CHUNK_SIZE*CHUNK_SIZE];
    color8 pcolors[CHUNK_SIZE*CHUNK_SIZE*CHUNK_SIZE];
    // MB.2 (SmallHost.h): the cells of every type-80 voxel in this chunk, sorted by CC index; empty for almost every
    // chunk. Written by the load (FileManager::readColumn), the host API (Terrain::setCell / clearHost) and the choke
    // in Terrain::setLand (a non-80 write onto a host erases its entry); emptied by setBounds and resetForReuse, so
    // a column landing in the slot never inherits its predecessor's hosts. <= SMALL_MAX_PER_CHUNK entries.
    std::vector<SmallHost> hosts;

    vertexStructSmall* verticesbg;
    vertexStructSmall* verticesbg2;
   
    StaticObject* objects;   // the published door/portal/flower/golden-cube list, freed by clearMeshes()
    int num_objects;
	int n_vertices,n_vertices2;
    int num_vertices[7];
    int face_idx[7];
    int num_vertices2[7];
    int face_idx2[7];
    bool visibleFaces[7];
    int vis_vertices;
    int rebuildCounter;
    
    int idxn;
    
    bool needsVBO;
    // Phase N Stage 1 (WORKING/native-migration-plan-2026-09-04.md): a content fingerprint of the
    // vertex data this chunk last PUBLISHED, folded in prepareVBO() just before the CPU-side
    // arrays are freed. It has to live here because that is the only moment the data exists: the
    // mesher builds verticesbg/verticesbg2, prepareVBO() uploads them to the VBO and free()s them,
    // and from then on the only copy is inside a GL buffer a headless run cannot read back.
    //
    // `geomHash` covers position + texcoord (pure functions of block type and face visibility,
    // so identical between any two runs over the same world at the same origin, on any platform);
    // `fullHash` adds the baked vertex colours, which carry incrementally-propagated lighting
    // and therefore only converge after the same number of settled frames. Read together by
    // eden_debug_mesh_checksum(); see that export in port/src/harness/probes.cpp for why the
    // split is the useful part.
    //
    // OFF BY DEFAULT and off the hot path: computing them costs a pass over every vertex, so
    // prepareVBO() only does it when eden_debug_set_mesh_checksum(1) has been called.
    unsigned long long geomHash;
    unsigned long long fullHash;
    bool clearOldVerticesOnly;
    
    // Stage R / R.2: TRUE only if every pblocks byte is known to be 0 (air). Conservative: FALSE
    // means "not known", never "known non-empty". Types only -- paint on air does not mesh, and
    // rebuild2()'s own empty early-out has always looked at types alone. It lets an all-air chunk
    // skip rebuild2()'s scan and stay off the bulk-reload mesh budget. Who keeps it true:
    //   Terrain::addChunk  -- recomputed from the voxels, the moment a column lands (readColumn,
    //                         fmh_publishColumnFromDefault, every TerrainGenerator path);
    //   Terrain::setLand / TerrainChunk::setLand -- a non-zero write clears it at once;
    //   rebuild2()         -- a main-thread scan that finds nothing sets it (that is how a chunk
    //                         dug back to air becomes empty again; a set-to-0 never sets it).
    // Any NEW writer of pblocks owes one of those. eden_debug_chunk_state() audits it.
    bool typesEmpty;
    bool in_view;
    bool has_light;
    // AT.8 (plan S1): the first few TYPE_LIGHTBOX cells (chunk-local x,y,z) the last rebuild2 scan saw, for lamp halos.
    // Written only in that scan's first loop (outside the count/fill pair); reset wherever has_light is.
    enum { MAX_LAMPS=4 };
    uint8_t num_lamps;
    uint8_t lamps[MAX_LAMPS][3];
    bool modified;
    // DN.5 (day/night cycle): the night bit (sky_isNight) the live vertex colours were baked with, so
    // Terrain::render can pick the R::setWorldLight that makes a day- and a night-baked chunk match
    // (SkyCycle::worldLight). rebuild2 records it in pendingNight; prepareVBO publishes it with the
    // upload. Colours only: the counting/fill passes never see it.
    bool bakedNight,pendingNight;
	R::Buf    vertexBuffer,vertexBuffer2,elementBuffer;   // G.5b-6: renderer buffers (0 = none)
    bool      idx32;   // FX-2: elementBuffer holds u32 indices (n_vertices > 65536), else u16
    // M3(a) (ROADMAP Phase M): byte capacity each GL buffer name is currently sized for, so
    // prepareVBO() can re-upload into a persistent name instead of delete/recreating it every
    // re-mesh. Never shrinks; reset to 0 wherever the name is actually deleted.
    int       vbCapacity,vb2Capacity;
   // BOOL needsRebuild;

	int pbounds[6];
    
	float rbounds[6];	
    
   
    
   
    TerrainChunk(const int* boundz,Terrain* terrain);
    ~TerrainChunk();
    int getLand(int x,int z,int y);
    void setLand(int x,int z,int y,int type);
    void resetForReuse();
    int rebuild2();
    void setBounds(int* boundz);
    void clearMeshes();
    int render();
    void render2();
    // B.5b-1a: forget the drawn mesh (CPU side and counts), keeping the GL buffer names for reuse
    // the way M3(a)'s prepareVBO does. For a chunk whose geometry belongs nowhere any more: a slot a
    // new column has just landed in, or one on the window's unmeshed outer ring. holdsGeometry()
    // is the "anything left to drop?" test, so a per-frame sweep can skip a dropped chunk cheaply.
    void dropGeometry();
    bool holdsGeometry() const;
    void prepareVBO();
    static bool testNoCeilingTop;   // QA.24 mutation: skip the world-ceiling top faces (rebuild2)
};

typedef struct bnode{
	int x,y,z;
	float time;	
	float life;
	int pid;
	int sid;
	int type;
	int mpLit;   // MP.4: lit by this player in a session (its fuse running out sends the follow-up mine)
	struct bnode* next;
}BurnNode;


void tc_initGeometry();

// Stage R / R.2: is a chunk's type plane all air? Word-at-a-time over the 4 KB plane (~0.1 us),
// against the ~4 us (Mac) / ~11 us (A8X) rebuild2() scan it lets an empty chunk skip.
static inline bool tc_typesAllZero(const block8* blocks){
    const unsigned long long* w=(const unsigned long long*)blocks;
    unsigned long long acc=0;
    for(int i=0;i<(int)(CHUNK_SIZE*CHUNK_SIZE*CHUNK_SIZE*sizeof(block8)/8);i++)acc|=w[i];
    return acc==0;
}
// Recompute the bit from the voxels. Main thread only.
static inline void tc_refreshTypesEmpty(TerrainChunk* chunk){
    if(chunk)chunk->typesEmpty=tc_typesAllZero(chunk->pblocks);
}

#endif

