//
//  FileManagerHelper.m  (G.2b-4: .mm -> .cpp, Foundation -> EdenFile/eden_fs_*/eden_bundle_path)
//  Eden
//
//  Created by Ari Ronen on 5/20/14.
//
//

#include "FileManagerHelper.h"
#include "F3Timing.h"
#include "FileManager.h"
#include "World.h"
#include "TerrainGen2.h"   // GSIZE
#include "EdenWorldStore.h"   // S.6: the bundled map is Eden.emod
#include "port/src/shim/foundation/eden_fs.h"   // G.2b-4: EdenFile, eden_fs_*, eden_bundle_path (was NSFileHandle/NSFileManager/NSBundle)
#include <algorithm>
#include <cstring>
#include <vector>


FileManager* fm;

//This helper opens up the default world gen and keeps it open, then loads data from it when default world gen chunks are needed.
//All file handles refer to the default world gen, NOT the currently active world, even though the names are the same as FileManager
// S.6: the bundled map is `Eden.emod` (docs/emod-file-format.md; baked by `emod.py bake-default`).
// This store answers every column read; `Eden.eden` (the RLE source, "never regenerate" data) is not
// bundled and only `emod.py bake-default` reads it.
static emod::EdenWorldStore* s_store=NULL;

void fmh_init(FileManager* t_fm){
    fm=t_fm;
    
   
    // S.6: Eden.eden.gz and its 52.5 MiB inflated Documents/Eden.eden.cache are gone (Stage 4.4 added
    // them because the bundle is charged against install size; Eden.emod is 11.8 MB and is read in
    // place from the bundle, so there is nothing to inflate). Delete the cache an earlier build
    // left behind -- once, here, and silently when there is none.
    {
        std::string stale=fm->documents+"/Eden.eden.cache";
        if(eden_fs_exists(stale)){
            if(eden_fs_remove(stale))printg("fmh init: removed the stale Eden.eden.cache\n");
        }
    }
    // G.2b-4: eden_bundle_path returns "" on a miss (as Apple's pathForResource returns nil; the old
    // shim synthesized a path, hence the exists check, kept).
    std::string emod_name=eden_bundle_path("Eden.emod");
    if(!emod_name.empty()&&eden_fs_exists(emod_name)){
        emod::EdenWorldStore* st=new emod::EdenWorldStore();
        if(st->open(emod_name.c_str(),false)){
            s_store=st;
            printg("fmh init: bundled map Eden.emod, %d columns, %d bands, open %.1f ms\n",
                   (int)st->columnCount(),st->bands(),st->openMs());
            return;
        }
        printg("fmh init: Eden.emod refused (%s)\n",st->error().c_str());
        delete st;
    }
}
// The one bundled column being read, in the store's layout (per band: type bytes, then paint bytes, CC(x,z,y)).
// Main thread or the load thread, never both at once, like FileManager's emodColBuf.
static uint8_t fmh_col[(size_t)CHUNKS_PER_COLUMN_MAX*emod::BAND];

void fmh_publishColumn(int cx,int cz,const uint8_t* col,uint16_t mask,const std::vector<emod::SmallBlockEntry>* small){
    Terrain* ter=World::getWorld->terrain;
    extern int g_offcx;
    extern int g_offcz;
    extern block8* blockarray;

    for(int cy=0;cy<CHUNKS_PER_COLUMN;cy++){
        int bounds[6]={cx*CHUNK_SIZE,cy*CHUNK_SIZE,cz*CHUNK_SIZE,(cx+1)*CHUNK_SIZE,(cy+1)*CHUNK_SIZE,(cz+1)*CHUNK_SIZE};
        TerrainChunk* chunk=ter->chunkTable[threeToOne(cx,cy,cz)];
        if(!chunk){
            printf("crittcler error re-allocating terrain chunk\n");
            continue;
        }
        chunk->setBounds(bounds);   // also empties the slot's hosts
        const uint8_t* band=col+(size_t)cy*emod::BAND;
        if(mask&(1u<<cy))chunk->landPlanes(band,band+CHUNK_SIZE3*sizeof(block8));
        else chunk->landPlanes(NULL,NULL);
        // this band's entries (pos order within one band is CC order, so the vector stays sorted)
        for(size_t i=0;small&&i<small->size();i++){
            const emod::SmallBlockEntry& e=(*small)[i];
            if(e.y()/CHUNK_SIZE!=cy)continue;
            SmallHost h;
            memset(&h,0,sizeof(h));
            h.idx=(uint16_t)CC(e.lx(),e.lz(),e.y()%CHUNK_SIZE);
            h.n=e.n;
            memcpy(h.cells,e.cells.data(),std::min(e.cells.size(),sizeof(h.cells)));
            chunk->hosts.push_back(h);
        }
        for(int x=0;x<CHUNK_SIZE;x++){
            for(int z=0;z<CHUNK_SIZE;z++){
                memcpy(blockarray+
                       ((x+bounds[0]+g_offcx)%T_SIZE)*T_SIZE*T_HEIGHT+
                       ((z+bounds[2]+g_offcz)%T_SIZE)*T_HEIGHT+bounds[1],
                       chunk->pblocks+(x*CHUNK_SIZE*CHUNK_SIZE+z*CHUNK_SIZE),
                       CHUNK_SIZE);
            }
        }
        ter->addChunk(chunk,cx,cy,cz,true);
    }
}

void fmh_readColumnFromDefault(int cx,int cz){
    Terrain* ter=World::getWorld->terrain;
    if(twoToOne(cx,cz)==0)return;

    if(!(s_store&&s_store->hasColumn(cx,cz))){
        F3Scope _f3(&g_f3.gen_ms); g_f3.cols_empty++;
        ter->tgen->generateEmptyColumn(cx,cz);
        return;
    }

    g_f3.cols_def++;
    const double t0=f3_now();
    uint16_t mask=0;
    const emod::EdenWorldStore::ReadResult rr=s_store->readColumn(cx,cz,fmh_col,&mask);
    const double t1=f3_now(); g_f3.rd_ms+=t1-t0;
    if(rr!=emod::EdenWorldStore::READ_OK)printg("fmh: bundled column %d,%d damaged (%d)\n",cx,cz,(int)rr);
    g_f3.rd_bytes+=(long)s_store->bands()*emod::BAND;
    // Eden.emod is a 64z map: a 256z world gets its 4 bands and, their mask bits clear, air above them.
    fmh_publishColumn(cx,cz,fmh_col,mask,NULL);
    g_f3.pub_ms+=f3_now()-t1;
}

// ---- S.6 gate -----------------------------------------------------------------------------------
// The baked map through the store's own read, column by column: the whole (GSIZE/CHUNK_SIZE)^2 square must be
// present and every record must decode intact. (The RLE `Eden.eden` side-by-side compare went with the RLE
// reader; `emod.py verify-default` still checks the bake against `Eden.eden`.) Returns the number of bad
// columns, -1 if the file will not open, and puts the column count in *compared.
int fmh_selftestReadAll(const char* emodPath,int* compared){
    if(compared)*compared=0;
    emod::EdenWorldStore st;
    if(!st.open(emodPath,false)){printg("selftest: %s: %s\n",emodPath,st.error().c_str());return -1;}
    int bad=0;
    const int want=(GSIZE/CHUNK_SIZE)*(GSIZE/CHUNK_SIZE);
    if((int)st.columnCount()!=want){printg("selftest: %d columns, expected %d\n",(int)st.columnCount(),want);bad++;}
    std::vector<unsigned char> col((size_t)st.bands()*emod::BAND);
    std::vector<std::pair<int32_t,int32_t> > keys=st.columnKeys();
    for(size_t i=0;i<keys.size();i++){
        if(st.readColumn(keys[i].first,keys[i].second,col.data())!=emod::EdenWorldStore::READ_OK){
            if(bad<10)printg("selftest: column %d,%d is damaged\n",(int)keys[i].first,(int)keys[i].second);
            bad++;
        }
    }
    if(compared)*compared=(int)keys.size();
    return bad;
}
