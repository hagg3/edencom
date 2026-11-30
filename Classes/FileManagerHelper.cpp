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
#include "hashmap.h"
#include "zpipe.h"
#include "EdenWorldStore.h"   // S.6: the bundled map is Eden.emod
#include "port/src/shim/foundation/eden_fs.h"   // G.2b-4: EdenFile, eden_fs_*, eden_bundle_path (was NSFileHandle/NSFileManager/NSBundle)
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
     //Terrain* ter=[World::getWorld->terrain];
    
     //Player* player=[World::getWorld->player];
    printg("fmh init...\n");
   
 //  NSString* file_name=[NSString stringWithFormat:@"%@/Eden.eden",fm.documents];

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
// ---- B3 Stage 3: the column read, split into read / decode / publish -------------------------
// Same work, same order, same bytes as the single function this replaced -- see
// FileManagerHelper.h for why it is in three pieces and which piece can leave the main thread.
// The split dates from the retired worker-thread decode (MeshPool, see git history); the pieces
// stay because the column reader and the A/B check below both call them.

int fmh_defaultBandCount(){
    // How many RLE bands the BUNDLED map actually stores per column -- derived from its own header,
    // not from the world being played. Eden.eden is a 64z (4-band) file and is deliberately NOT
    // regenerated for 256z: the offline TerrainGen2 bake would need ~4 GB and would produce a
    // differently-shaped world needing an art pass (see the 256z plan, Stage 2 item 6). A 256z
    // world seeded from the default map therefore gets those 4 bands and air above them.
    if(!s_store)return 0;
    int b=s_store->bands();
    if(b>CHUNKS_PER_COLUMN)b=CHUNKS_PER_COLUMN;
    return b;
}

bool fmh_readColumnRawFromDefault(int cx,int cz,unsigned char* raw,int* lens){
    int n=twoToOne(cx,cz);
    if(n==0)return false;
    if(!s_store)return false;
    // S.6: the zstd decode happens HERE (main thread: the store is single-owner); what reaches
    // fmh_decodeColumnBands is already planar CC(x,z,y), flagged with FMH_LEN_PLANAR, so the worker's
    // share is a copy.
    if(!s_store->hasColumn(cx,cz))return false;
    const int bands=fmh_defaultBandCount();
    std::vector<unsigned char> col((size_t)s_store->bands()*emod::BAND);
    emod::EdenWorldStore::ReadResult rr=s_store->readColumn(cx,cz,col.data());
    if(rr==emod::EdenWorldStore::READ_ABSENT)return false;
    if(rr!=emod::EdenWorldStore::READ_OK)printg("fmh: bundled column %d,%d damaged (%d)\n",cx,cz,(int)rr);
    for(int cy=0;cy<bands;cy++){
        memcpy(raw+(size_t)cy*FMH_BAND_RAW_MAX,col.data()+(size_t)cy*emod::BAND,emod::BAND);
        lens[cy]=emod::BAND|FMH_LEN_PLANAR;
    }
    return true;
}

void fmh_decodeColumnBands(const unsigned char* raw,const int* lens,int bands,
                           block8* outBlocks,color8* outColors,int* status){
    for(int cy=0;cy<bands;cy++){
        const unsigned char* buf=raw+(size_t)cy*FMH_BAND_RAW_MAX;
        if(lens[cy]&FMH_LEN_PLANAR){
            // S.6: an Eden.emod band -- 4,096 type bytes then 4,096 paint bytes, already CC(x,z,y).
            memcpy(outBlocks+(size_t)cy*CHUNK_SIZE3,buf,CHUNK_SIZE3*sizeof(block8));
            memcpy(outColors+(size_t)cy*CHUNK_SIZE3,buf+CHUNK_SIZE3,CHUNK_SIZE3*sizeof(color8));
            status[cy]=1;
            continue;
        }
        status[cy]=0;   // not a planar band: nothing to decode (the RLE bands went with Eden.eden's reader)
    }
}

void fmh_publishColumnFromDefault(int cx,int cz,const block8* blocks,const color8* colors,
                                  int bands,const int* status){
    Terrain* ter=World::getWorld->terrain;
    extern int g_offcx;
    extern int g_offcz;
    extern block8* blockarray;

    for(int cy=0;cy<CHUNKS_PER_COLUMN ;cy++){
        int bounds[6];

        bounds[0]=cx*CHUNK_SIZE;
        bounds[1]=cy*CHUNK_SIZE;
        bounds[2]=cz*CHUNK_SIZE;
        bounds[3]=(cx+1)*CHUNK_SIZE;
        bounds[4]=(cy+1)*CHUNK_SIZE;
        bounds[5]=(cz+1)*CHUNK_SIZE;

        TerrainChunk* chunk;
        //issue #3 continued
        TerrainChunk* old=ter->chunkTable[threeToOne(cx,cy,cz)];
        if(old){chunk=old;
            chunk->setBounds(bounds);

        }
        else{
          //  chunk=new TerrainChunk(bounds,cx,cz,ter,TRUE);
            printf("crittcler error re-allocating terrain chunk\n");
            continue;
        }

        if(cy>=bands){
            // Above the bundled map's top band: air, and no read at all (there is nothing there
            // to read -- the next bytes belong to the next column).
            memset(chunk->pblocks,0,CHUNK_SIZE3*sizeof(block8));
            memset(chunk->pcolors,0,CHUNK_SIZE3*sizeof(color8));
        }else if(status[cy]==1){
            memcpy(chunk->pblocks,blocks+(size_t)cy*CHUNK_SIZE3,CHUNK_SIZE3*sizeof(block8));
            memcpy(chunk->pcolors,colors+(size_t)cy*CHUNK_SIZE3,CHUNK_SIZE3*sizeof(color8));
        }else if(status[cy]==2)putchar('>');
        else putchar('<');

       /* for(int i=0;i<CHUNK_SIZE3;i++){
            if(i%255==0){
                chunk.pblocks[i]=TYPE_BRICK;
                chunk.pcolors[i]=0;
            }else{
                chunk.pblocks[i]=0;
                chunk.pcolors[i]=0;
            }
        }*/

        for(int x=0;x<CHUNK_SIZE;x++){
            for(int z=0;z<CHUNK_SIZE;z++){
                if((x+bounds[0]+g_offcx)<0||(z+bounds[0]+g_offcz)<0){
                    printg("over/underflowing...\n");
                }
                memcpy(

                       blockarray+
                       ((x+bounds[0]+g_offcx)%T_SIZE)*T_SIZE*T_HEIGHT+
                       ((z+bounds[2]+g_offcz)%T_SIZE)*T_HEIGHT+bounds[1],
                       chunk->pblocks+(x*CHUNK_SIZE*CHUNK_SIZE+z*CHUNK_SIZE),
                       CHUNK_SIZE);

            }
        }


        ter->addChunk(chunk,cx,cy,cz,true);

    }
}

// Scratch for the synchronous path. One shared set of buffers because this is main-thread-only and
// re-entered once per column.
static unsigned char fmh_raw[(size_t)CHUNKS_PER_COLUMN_MAX*FMH_BAND_RAW_MAX];
static block8 fmh_blocks[(size_t)CHUNKS_PER_COLUMN_MAX*CHUNK_SIZE3];
static color8 fmh_colors[(size_t)CHUNKS_PER_COLUMN_MAX*CHUNK_SIZE3];

void fmh_readColumnFromDefault(int cx,int cz){
    Terrain* ter=World::getWorld->terrain;
	int n= twoToOne(cx,cz);
	if(n==0){
		printg("mm\n");
		return;
	}

	if(!(s_store&&s_store->hasColumn(cx,cz))){
        { F3Scope _f3(&g_f3.gen_ms); g_f3.cols_empty++;
        ter->tgen->generateEmptyColumn(cx,cz); }
        return;
    }

    int lens[CHUNKS_PER_COLUMN_MAX];
    int status[CHUNKS_PER_COLUMN_MAX];
    const int bands=fmh_defaultBandCount();
    for(int i=0;i<CHUNKS_PER_COLUMN_MAX;i++){lens[i]=0;status[i]=0;}
    g_f3.cols_def++;
    double _t0=f3_now();
    bool _ok=fmh_readColumnRawFromDefault(cx,cz,fmh_raw,lens);
    double _t1=f3_now(); g_f3.rd_ms+=_t1-_t0;
    for(int i=0;i<bands;i++)g_f3.rd_bytes+=lens[i]+2;
    if(!_ok)return;
    fmh_decodeColumnBands(fmh_raw,lens,bands,fmh_blocks,fmh_colors,status);
    double _t2=f3_now(); g_f3.dec_ms+=_t2-_t1;
    fmh_publishColumnFromDefault(cx,cz,fmh_blocks,fmh_colors,bands,status);
    g_f3.pub_ms+=f3_now()-_t2;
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
