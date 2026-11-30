//
//  TerrainInternal.h
//  File-scope state shared by TerrainStream.cpp, TerrainOps.cpp and TerrainRender.cpp
//  (the three files Terrain.cpp was split into). Not for use outside those files.
//
#pragma once
#include "Terrain.h"

extern int vertices_rendered, chunks_rendered, chunks_rendered2;
extern bool* columnsToUpdate;
extern bool* chunksToUpdate;
extern block8* blockarray;
extern TerrainChunk** chunkTablec;
extern int g_offcx, g_offcz;
extern float last_etime;
extern Vector gcrot;
extern float blending_alpha;
extern bool blending;
extern BurnNode* burnList;
extern bool update_lighting;
extern bool secondPass;
extern Vector portal_rot;
extern bool firstframe;
extern bool pendingRespawnSound;
