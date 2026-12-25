//
//  FileManagerHelper.h
//  Eden
//
//  Created by Ari Ronen on 5/20/14.
//
//
#ifndef Eden_FileManagerHelper_h
#define Eden_FileManagerHelper_h



#include "FileManager.h"
#include <stdint.h>
#include <vector>


void fmh_init(FileManager* tfm);
void fmh_readColumnFromDefault(int cx,int cz);

// Lands one decoded column in its window slot: chunk planes, small-block hosts, the blockarray mirror, addChunk. `col` is
// the store's layout (per band: type bytes, then paint bytes, CC(x,z,y)); a band whose `mask` bit is clear lands as air.
// addChunk computes the band's empty bit from the voxels and stays its one writer (TerrainChunk.h). `small` may be null.
namespace emod{ struct SmallBlockEntry; }
void fmh_publishColumn(int cx,int cz,const uint8_t* col,uint16_t mask,const std::vector<emod::SmallBlockEntry>* small);

#endif
