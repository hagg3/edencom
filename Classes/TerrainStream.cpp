//
//  TerrainStream.cpp
//  Terrain lifetime, loading and the per-frame update / streaming / meshing pass.
//
//  Split out of Terrain.cpp (CUT.13): a pure move. Shared file-scope state is declared in TerrainInternal.h.
//

#include "Terrain.h"
#include "TerrainInternal.h"
#include "Frustum.h"
#include "Globals.h"
#include "Model.h"
#include "VectorUtil.h"

// The repo-root Lighting.h: the light store's accessors live there.
#include "../Lighting.h"
#include "SignTool.h"
#include "CmdScript.h"
#include "ModScript.h"   // K.4: mod scripts stop with the world
#include "FileManagerHelper.h"   // fmh_defaultBandCount (Stage R / R.2b)
#include "Shadow.h"              // H.2 baked shadows
#include "Precip.h"
#include "Ambient.h"              // AT.7
#include "Clouds.h"              // AT.6 cloud layer + shadows
#include "MpWorld.h"             // MP.3a: the session world (no file behind the window)

// Repo-root Lighting.h is the built one; these explicit decls predate it.
void calculateLighting();
#include "F3Timing.h"
#include "SkyCycle.h"
#include "SkyLook.h"
#include "Weather.h"   // AT.2a: overcast light and sky
#include "PassTimers.h"   // P.1b per-pass instruments
#include "Renderer.h"     // G.5b-6: the terrain passes draw through R::
#include "port/src/shim/foundation/platform_shims.h"   // eden_platform_now_ms
#include "BlockTraits.h"   // K.2-1: per-type behaviour
#include "EdenWorldStore.h"   // MB.2: emod::SMALL_MAX_PER_CHUNK
#include <algorithm>
bool calculateLightingSlice();
void calculateLightingSliceReset();

//@implementation Terrain
//@synthesize home,loaded,world_name,level_seed,tgen,counter,skycolor,final_skycolor,chunkTable,portals,fireworks;

#define BEDROCK_LEVEL 3;




int vertices_rendered=0;
int chunks_rendered=0;
int chunks_rendered2=0;

// B.5b-2: was [13000] -- enough for any window up to 256z at radius 14, overrun at 16 (16,384 chunks;
// ASan, R16 256z walk). Sized to the largest window, like prepareAndLoadGeometry's dirty list.
int idxrl=0;
TerrainChunk* rebuildList[CHUNKS_PER_SIDE_MAX*CHUNKS_PER_SIDE_MAX*CHUNKS_PER_COLUMN_MAX];

static Terrain* singleton;

 bool* columnsToUpdate;
 bool* chunksToUpdate;
//static BOOL* chunksToUpdatefg;


// Puts a chunk back on the dirty lists (ring streaming dropped its geometry).
static void redirtyChunk(int idxn){
    if(!chunksToUpdate||!columnsToUpdate)return;
    if(idxn<0||idxn>=CHUNKS_PER_SIDE*CHUNKS_PER_SIDE*CHUNKS_PER_COLUMN)return;
    chunksToUpdate[idxn]=true;
    columnsToUpdate[idxn/CHUNKS_PER_COLUMN]=true;
}


block8* blockarray;
//static color8* shadowarray;
Vector8* lightarray=NULL;   // R.3: only the self-check's dense mirror now (Lighting.h)
//static map_t chunkMapc;
TerrainChunk** chunkTablec;
bool secondPass;
static double start; // eden_platform_now_ms() at construction (was an NSDate)
extern bool firstframe;
extern bool pendingRespawnSound;




//front face
//back face
//left face
//right face
//bot face
//top face
BurnNode* burnList;

void Terrain::clearBlocks(){
	
	memset(blockarray,0,sizeof(block8)*T_SIZE*T_SIZE*T_HEIGHT);
  //  memset(shadowarray,0,sizeof(color8)*T_SIZE*T_SIZE);
    Precip::reset();  // AT.2b
    Ambient::reset(); // AT.7
    if(!LOW_MEM_DEVICE)
    light_storeClear();   // Stage R / R.3 (Lighting.h); was memset(lightarray,...)
}



// PVRShell functions

extern int g_offcx;
extern int g_offcz;
Terrain::Terrain(){
    g_offcx=T_SIZE*100;
    g_offcz=T_SIZE*100;
    start = eden_platform_now_ms();
    tgen=new TerrainGenerator(this);
	
    
   
    
    
    
    
    liquids=new Liquids();
    portals=new Portal();
    fireworks=new Firework();
	
	singleton=this;
	loaded=false;
	world_name.clear();
	nburn=0;
    chunkTablec=NULL;
    
	
}

void Terrain::allocateMemory(){
    // B.5b-2: every array below is sized from the height and the window radius of the world being
    // entered. A table left over from a different shape cannot be reused (World::exitToMenu frees
    // it, so this is insurance, not a path any caller takes today).
    static int alloc_side=0,alloc_height=0;
    if(chunkTablec!=NULL){
        if(alloc_side==CHUNKS_PER_SIDE&&alloc_height==T_HEIGHT)return;
        printf("allocateMemory: window changed shape under a live table (%d/%d -> %d/%d), reallocating\n",
               alloc_side,alloc_height,CHUNKS_PER_SIDE,T_HEIGHT);
        // deallocateMemory walks the CURRENT CHUNKS_PER_SIDE/T_HEIGHT; free with the old shape.
        const int height=T_HEIGHT,radius=T_RADIUS;
        eden_set_world_height(alloc_height);
        eden_set_window_radius(alloc_side/2);
        deallocateMemory();
        eden_set_world_height(height);
        eden_set_window_radius(radius);
    }
    alloc_side=CHUNKS_PER_SIDE;
    alloc_height=T_HEIGHT;
    chunkTablec=chunkTable=(TerrainChunk**)malloc(sizeof(TerrainChunk*)*CHUNKS_PER_SIDE*CHUNKS_PER_SIDE*CHUNKS_PER_COLUMN);
    const int tbounds[6]={-1,-1,-1,-1,-1,-1};
    for(int i=0;i<CHUNKS_PER_SIDE*CHUNKS_PER_SIDE*CHUNKS_PER_COLUMN;i++)
    {
        chunkTable[i]=new TerrainChunk(tbounds,this);
        
    }
    //memset(chunkTable,0,sizeof(TerrainChunk*)*CHUNKS_PER_SIDE*CHUNKS_PER_SIDE*CHUNKS_PER_COLUMN);
    printf("allocated and zeroed chunks");
    chunksToUpdate=(bool*)malloc(sizeof(bool)*CHUNKS_PER_SIDE*CHUNKS_PER_SIDE*CHUNKS_PER_COLUMN);
    columnsToUpdate=(bool*)malloc(sizeof(bool)*CHUNKS_PER_SIDE*CHUNKS_PER_SIDE);
    // REL.3: malloc'd flags were read before written (a reused heap block made stray chunks dirty).
    memset(chunksToUpdate,0,sizeof(bool)*CHUNKS_PER_SIDE*CHUNKS_PER_SIDE*CHUNKS_PER_COLUMN);
    memset(columnsToUpdate,0,sizeof(bool)*CHUNKS_PER_SIDE*CHUNKS_PER_SIDE);
    blockarray=(block8*)malloc(sizeof(block8)*(T_SIZE+1)*(T_SIZE+1)*(T_HEIGHT+1));
    shadow_buildCasterTable();
    if(!LOW_MEM_DEVICE)
    light_storeAllocate();   // Stage R / R.3: a brick table, not the dense lightarray (Lighting.h)
}

void Terrain::deallocateMemory(){
    for(int i=0;i<CHUNKS_PER_SIDE*CHUNKS_PER_SIDE*CHUNKS_PER_COLUMN;i++){
        if(chunkTablec[i]!=NULL){
            delete chunkTablec[i];
            
            chunkTablec[i]=NULL;
        }
    }
    free(chunkTablec);
    chunkTablec=NULL;
    chunkTable=NULL;
    
    free(chunksToUpdate);
    chunksToUpdate=NULL;
    free(columnsToUpdate);
    columnsToUpdate=NULL;
    free(blockarray);
    blockarray=NULL;
    Precip::reset();  // AT.2b: the rain's texture and buffer
    Clouds::reset();  // AT.6: the cloud map and quad
    Ambient::reset(); // AT.7: the particle pool
    if(!LOW_MEM_DEVICE)
light_storeFree();   // R.3: the only place a light brick is freed (Lighting.h)
    
}

void Terrain::unloadTerrain(bool exitToMenu){
    loaded=false;
    CmdScript::reset(); //D.4c: a world that closes or warps stops every command-block script
	if(exitToMenu){
        ModScript::reset(); //K.4: mod scripts outlive a warp, not the world

        // Only wipe the portal/firework registries when actually leaving the world. Portal::addPortal only runs when a chunk's mesh is actually rebuilt
        // (TerrainChunk.cpp), which most portals never get again after their first meshing unless
        // their chunk is dirtied or streams back in fresh -- so clearing the registry on every
        // unloadTerrain(FALSE) call (warpToHome, column streaming, etc., which keep the cached
        // meshes and never remesh an untouched portal's chunk again) permanently orphaned any
        // portal whose chunk wasn't freshly remeshed afterward: proximity ambience (and actual
        // teleport, Portal::enterPortal) would both silently stop finding it.
        portals->removeAllPortals();
        fireworks->removeAllFireworks();
	}
	
	//release ur memz!
		
}

bool update_lighting=false;

// TRUE while prepareAndLoadGeometry is part-way through a bulk window reload (the count>140 path)
// and still owes the window some columns. See the long comment at the reload itself: the reload
// used to read+mesh every stale column inside one call, which measured a 104-124 ms main-thread
// block on a teleport; it now spends a per-frame budget and takes several frames instead.
// Reset on load so a world that was mid-reload when it got unloaded can't leave this latched.
static bool bulk_reload_active=false;
// Set by the meshing pass when the per-frame budget stopped it short, i.e. that reload still owes
// the window geometry even if every column has been read.
static bool bulk_reload_meshing=false;
// QA.9: a whole-window re-mesh was requested outside a bulk reload (terrain_requestWindowRemesh: the
// day/night flip, paintSky, the region walk). While it is owed the mesh pass keeps the bulk reload's
// per-frame budget, so the window streams in over a few frames instead of meshing and uploading in one
// (42-50 ms on an M2, 330 ms on an Air 2). Cleared by the first mesh pass that defers nothing, and
// on load. It is not bulk_reload_active: it stages no reads, holds no autosave and no lighting sweep.
static bool window_remesh_owed=false;
bool Terrain::testUnbudgetedRemesh=false;
// Diagnostics (--console-selftest's QA.9 leg): the most budget-counted chunks one mesh pass took
// since the harness last zeroed it, and the budget itself.
int Terrain::meshPassWorst=0;
void terrain_requestWindowRemesh(){
    if(!chunksToUpdate||!columnsToUpdate)return;   // DN.5: the watcher can run before allocateMemory
    memset(chunksToUpdate,true,sizeof(bool)*CHUNKS_PER_SIDE*CHUNKS_PER_SIDE*CHUNKS_PER_COLUMN);
    memset(columnsToUpdate,true,sizeof(bool)*CHUNKS_PER_SIDE*CHUNKS_PER_SIDE);
    window_remesh_owed=!Terrain::testUnbudgetedRemesh;
}
// B.5b-1a ring streaming (prepareAndLoadGeometry), its two follow-ups.
// A window shift has happened and its creature top-up is owed once the ring has caught up (stale
// count back to 0): the top-up's randomised ground search would otherwise put creatures on columns
// that have not streamed in yet.
static bool ring_creatures_owed=false;
// Diagnostics (eden_debug_terrain_geometry): columns the ring has landed, and bulk reloads started,
// since launch. A walk that streams leaves the second unchanged; that is gate 1's "it really rang".
int g_ring_columns_landed=0;
int g_bulk_reloads=0;
// B.5b-1b diagnostics (--evict-selftest): evict-saves the ring ran, dynamics nodes it dropped,
// autosaves the timer ran.
int g_ring_evict_saves=0;
int g_ring_evict_held=0;   // QA.5: columns that waited because their occupant's save failed
int g_ring_dynamics_dropped=0;
int g_autosaves=0;
bool Terrain::testNoEvictSave=false;
bool Terrain::testNoDropDynamics=false;
// Stage R / R.2b: count the reload's column reads in occupied chunks (see the read loop in
// prepareAndLoadGeometry). false is the stock count of BULK_RELOAD_CHUNK_BUDGET/CHUNKS_PER_COLUMN
// columns a frame. OFF by default since R.4 (2026-10-04): on an iPad Air 2 it took the 256z walk
// reload from 27 frames to 10 but its worst frame from 33-39 ms to 69-97 ms (64z: 52-67), because
// a frame then reads up to 4x the bytes. Revisit with S.4 (.emod drops the 8 KB air bands).
// Written only by diagnostics (native --read-budget-bands=1).
bool g_read_budget_bands=false;

void updateLightingBegin(){
    if(LOW_MEM_DEVICE)return;
    update_lighting=true;
    { F3Scope _f3(&g_f3.lit_begin_ms); g_f3.lit_begin_calls++;
    light_storeClear(); }
    calculateLightingSliceReset();   // restart the sliced sweep from column 0
}

void Terrain::loadTerrain(const std::string& name,bool fromArchive){
    
    double start_time=((eden_platform_now_ms()-start)/1000.0);
	if(loaded)unloadTerrain(false);
   
    World::getWorld->hud->goldencubes=10;
	counter=0;
	//skycolor=MakeVector(-1,-1,-1);
    
    Vector v=skycolor=MakeVector(1.0,1.0,1.0);
     extern Vector colorTable[256];
    if(v_equals(final_skycolor,colorTable[14]))
        v=MakeVector(0.5,0.72,0.9);
    float clr2[4]={v.x-.03f, v.y-.03f, v.z-.03f, 1.0f};
    Graphics::setFogColor(clr2);
    
	burnList=NULL;
	nburn=0;
    g_orphan80=0;   // MB.2: counted per load
   
    
	world_name=name;   // G.2b-2: a copy (safe when `name` is world_name itself: warp/reload pass it)
	World::getWorld->fm->loadWorld(name,fromArchive);
    
   /* for(int x=0;x<T_SIZE;x++){
        for(int z=0;z<T_SIZE;z++){
            for(int y=T_HEIGHT-1;y>=0;y--){
                if(blockarray[x*T_SIZE*T_HEIGHT+z*T_HEIGHT+y]>0&&blockarray[x*T_SIZE*T_HEIGHT+z*T_HEIGHT+y]!=TYPE_CLOUD){
                    shadowarray[x*T_SIZE+z]=y;
                    break;
                }
            }
        }
    }*/
    
    firstframe=true;
    //hashmap_iterate(chunkMap,extraGeneration,NULL);
	//startDynamics];
   
    void updateLightingBegin();
    updateLightingBegin();
    double end_time=((eden_platform_now_ms()-start)/1000.0);
    extern bool loaded_new_terrain;
    loaded_new_terrain=true;
    
	loaded=1;
    // loadWorld just filled the whole window, so no bulk reload is outstanding -- and a latched
    // TRUE from the previous world would run a slice against a window this world never staged.
    bulk_reload_active=false;
    bulk_reload_meshing=false;
    window_remesh_owed=false;
    // Likewise the ring's follow-up (B.5b-1a): a load places creatures itself.
    ring_creatures_owed=false;
    World::getWorld->hud->justLoaded=1;
    
	//NSLog(@"dict entries: %d",hashmap_length(chunkMap));
	//NSLog(@"%f",[NSThread threadPriority]);
    
    
    float ttime=end_time-start_time;
    ttime++;
  // printg("loadtime: %f  \n",ttime);
	
	
}
// QA.5: a warp reloads the whole window from the file, so it goes ahead only on a committed save: on
// a failed one the player stays put with every edit still resident (and the status line saying why).
bool Terrain::warpToPoint(float x,float z,float y){
    Vector pp;
	pp.x=(x+.5f);
	pp.z=(z+.5f);
	pp.y=(y+1);
	//World::getWorld->player.pos=pp;
    f3_begin("E1");
    if(!World::getWorld->fm->saveWorld(pp)&&!(g_save_test_ignore&SAVE_TEST_IGNORE_EXIT))return false;
	unloadTerrain(false);
    
	loadTerrain(world_name,false);
    //[World::getWorld->player reset];
    
    World::getWorld->player->groundPlayer();
    return true;
}
// QA.5: does the window hold an edit no commit has? (The autosave's question, and the bulk reload's.)
bool Terrain::anyChunkModified(){
    for(int i=0;i<CHUNKS_PER_SIDE*CHUNKS_PER_SIDE*CHUNKS_PER_COLUMN;i++)
        if(chunkTable[i]&&chunkTable[i]->modified)return true;
    return false;
}
bool Terrain::warpToHome(){
	Vector pp;
	pp.x=(home.x+.5f);
	pp.z=(home.z+.5f);
	pp.y=(home.y+1);
	//World::getWorld->player.pos=pp;
    f3_begin("E1");
	if(!World::getWorld->fm->saveWorld(pp)&&!(g_save_test_ignore&SAVE_TEST_IGNORE_EXIT))return false;   // QA.5, as warpToPoint
	unloadTerrain(false);
    
	loadTerrain(world_name,false);
    //[World::getWorld->player reset];

    World::getWorld->player->groundPlayer();
    return true;
}
Vector gcrot={0};
Vector portal_rot={0};
const float BURN_SPREAD_TIME=1.0f;
float blending_alpha;
bool blending=false;
float last_etime;

bool Terrain::update(float etime){
    last_etime=etime;
    etime/=4;
    portal_rot.z-=5*etime;
    if(portal_rot.z>2*M_PI)portal_rot.z-=2*M_PI;
    if(portal_rot.z<0)portal_rot.z+=2*M_PI;
    
    gcrot.x+=2*etime;
    if(gcrot.x>2*M_PI)gcrot.x-=2*M_PI;
    gcrot.y+=1*etime;
    if(gcrot.y>2*M_PI)gcrot.y-=2*M_PI;
    gcrot.z+=.5f*etime;
    if(gcrot.z>2*M_PI)gcrot.z-=2*M_PI;
   etime*=4;
	BurnNode* prev=NULL;
	BurnNode* node=burnList;
	while(node!=NULL){
		if(node->time > node->life-BURN_SPREAD_TIME &&node->time-etime<=node->life-BURN_SPREAD_TIME&&!(blockinfo[node->type]&IS_BLOCKTNT)){
			burnBlock(node->x+1 ,node->z ,node->y ,false);
			burnBlock(node->x-1 ,node->z ,node->y ,false);
			burnBlock(node->x ,node->z+1 ,node->y ,false);
			burnBlock(node->x ,node->z-1 ,node->y ,false);
			burnBlock(node->x ,node->z ,node->y+1 ,false);
			burnBlock(node->x ,node->z ,node->y-1 ,false);

		}
		
		if(nburn>300){			
			endDynamics(false);
            
			break;
		}
		node->time-=etime;
		int tz=getLandc(node->x ,node->z ,node->y);
		if(node->time<=0||tz==TYPE_NONE){
			// MP.4 (E10): our own burn's mine goes out when its fuse runs out on time, never when the
			// cell went air first (a server restore's or a peer's mine).
			if(node->mpLit&&node->time<=0&&tz!=TYPE_NONE)MpWorld::burnFuseOut(node->x,node->y,node->z);
			if(prev==NULL)
				burnList=node->next;
			else
				prev->next=node->next;
			if(node->type==TYPE_TNT){
					
				explode(node->x ,node->z ,node->y);
				
			}else if(node->type==TYPE_FIREWORK){
            
                shootFirework(node->x ,node->z ,node->y);
            }else if(blockinfo[node->type]&IS_BLOCKTNT){
                blocktntexplode(node->x ,node->z ,node->y ,node->type);
            }
			nburn--;
			Resources::getResources->endBurnId(node->sid);
			World::getWorld->effects->removeFire(node->pid);
			if(tz!=TYPE_NONE){
				updateChunks(node->x ,node->z ,node->y ,TYPE_NONE);
			}
			free(node);			
			node=NULL;
			if(prev!=NULL)
			node=prev->next;
		}else {
			prev=node;
			node=node->next;
		}		
	}
   
    liquids->update(etime);
    fireworks->update(etime);
    // B.5b-1b autosave (decision 1): with edits pending and g_autosave_seconds since the last commit
    // of any kind, save -- without endDynamics. Stock's only periodic save was the walk reload's,
    // which the ring retired; this puts a bound back on how much a crash can lose. Not mid-bulk-
    // reload (that path saved at its start) and not mid-load. The clock restarts either way, so a
    // world with nothing to save pays one scan of the window a period.
    g_seconds_since_save+=etime;
    if(g_autosave_seconds>0&&g_seconds_since_save>=g_autosave_seconds&&loaded&&!bulk_reload_active){
        g_seconds_since_save=0;
        if(anyChunkModified()){
            World::getWorld->fm->saveWorldKeepDynamics();
            g_autosaves++;
        }
    }
    extern Vector colorTable[256];
    if(interpolatev(&skycolor,final_skycolor,.25f,etime)){
         
        Vector v=skycolor;
        if(v_equals(final_skycolor,colorTable[14]))
        v=MakeVector(0.5,0.72,0.9);
        float clr[4]={v.x-.03f, v.y-.03f, v.z-.03f, 1.0f};
        
        Graphics::setFogColor(clr);
       // printg("TRUE\n");
    }
    if(SkyCycle::enabled()){   // DN.3: the fog follows the clock's horizon colour (plan §5)
        float fclr[4];
        SkyLook::fogColor(fclr);
        Graphics::setFogColor(fclr);
    }
    
    if(v_equals(final_skycolor,colorTable[14])){
       
            blending_alpha-=.04f*etime*60;
         
    }else{
       
        //    extern Vector colorTable[256];
        
        if(blending){
                       blending_alpha+=.04f*etime*60;
                   }
    }
	return false;
}

void Terrain::endDynamics(bool endLiquids){
	nburn=0;
    if(endLiquids)
    liquids->clearLiquids();
	while(burnList!=NULL){
		BurnNode* node=burnList->next;
		burnList->next=NULL;
		updateChunks(burnList->x ,burnList->z ,burnList->y ,TYPE_NONE);
		free(burnList);
		
		burnList=node;
		
	}
    World::getWorld->effects->clearAllEffects();
	Resources::getResources->endBurn();
	
}
int Terrain::dropDynamicsInColumn(int cx,int cz){
    int n=0;
    BurnNode* prev=NULL;
    BurnNode* node=burnList;
    while(node!=NULL){
        BurnNode* next=node->next;
        if(node->x/CHUNK_SIZE==cx&&node->z/CHUNK_SIZE==cz){
            if(prev==NULL)burnList=next; else prev->next=next;
            nburn--;
            Resources::getResources->endBurnId(node->sid);
            World::getWorld->effects->removeFire(node->pid);
            updateChunks(node->x ,node->z ,node->y ,TYPE_NONE);   // as endDynamics: the block burns out
            free(node);
            n++;
        }else prev=node;
        node=next;
    }
    return n+liquids->dropColumn(cx,cz);
}
bool Terrain::landColumn(int cx,int cz,bool& saveFailed){
    World* world=World::getWorld;
    // B.5b-1b, in this order:
    // 1. Drop the departing occupant's dynamics. Its burn and liquid nodes are keyed by absolute
    //    coordinates and read through the toroidal arrays, so left alone they would simulate against
    //    the column landing in this slot -- write water or air into it, dirty it, and get it saved.
    //    Before the save, because a burn node ends as air (endDynamics' rule), and that air belongs
    //    in the evict-save.
    // 2. Save-before-stream: if the occupant holds edits, save them before readColumn overwrites them
    //    (readColumn clears `modified`) -- without endDynamics, so fire and water elsewhere in the
    //    window carry on. One save covers every modified column in the window, so it runs at most
    //    once per edit. The bulk reload saved once at its start, so this only fires there for an edit
    //    made to a still-stale slot during its slices (command blocks, Lua, an MP writeResident).
    //    QA.5: if that save fails (or is held after a failure), the occupant keeps its slot and the
    //    column waits: a full disk stalls streaming over an edit rather than drop it.
    TerrainChunk* occ=chunkTable[threeToOne(cx,0,cz)];
    if(occ&&!testNoDropDynamics)
        g_ring_dynamics_dropped+=dropDynamicsInColumn(occ->pbounds[0]/CHUNK_SIZE,occ->pbounds[2]/CHUNK_SIZE);
    for(int cy=0;cy<CHUNKS_PER_COLUMN&&!testNoEvictSave;cy++){
        TerrainChunk* c=chunkTable[threeToOne(cx,cy,cz)];
        if(c&&c->modified){
            if(!saveFailed){
                g_ring_evict_saves++;
                saveFailed=!world->fm->saveWorldKeepDynamics();
            }
            if(saveFailed&&!(g_save_test_ignore&SAVE_TEST_IGNORE_STREAM)){ g_ring_evict_held++; return false; }
            break;
        }
    }
    world->fm->readColumn(cx,cz);
    return true;
}
int Terrain::dynamicsOutsideWindow(){
    int n=0;
    for(BurnNode* node=burnList;node!=NULL;node=node->next)
        if(!isColumnResident(node->x,node->z))n++;
    return n+liquids->countOutsideWindow();
}
static double time1,time2,time3;
static int hit_load_counter=0;

// How much of a bulk window reload one frame is allowed to do, counted in CHUNKS rather than in
// columns so the budget stays honest at 256z: a column is CHUNKS_PER_COLUMN chunks of BOTH the
// read (32 KB at 64z, 131 KB at 256z) and the mesh work, so a column budget would cost 4x as
// much per frame in a tall world. 96 chunks = 24 columns at 64z, 6 at 256z.
#define BULK_RELOAD_CHUNK_BUDGET 96
const int Terrain::meshChunkBudget=BULK_RELOAD_CHUNK_BUDGET;
// H.4: the bulk reload's per-frame time for Classic-generated columns (generator-plan.md §2.1).
// 4 ms is ~11 legacy columns a frame on the iPad Air 2 (0.36 ms each); tune on the device.
#define GEN_FRAME_BUDGET_MS 4.0

// One stale column of the resident window, plus its squared chunk-space distance to the player,
// so a budgeted slice can take the nearest ones first (see the reload).
struct StaleColumn{
    int cx,cz;
    int d2;
};
static int compare_stale_column(const void* a,const void* b){
    int da=((const StaleColumn*)a)->d2;
    int db=((const StaleColumn*)b)->d2;
    if(da<db)return -1;
    if(da>db)return 1;
    return 0;
}

// Is toroidal chunk-table column (x,z) holding the column the window wants this frame, and are its
// four laterals? B.5b-1a made this permanent (it used to be asked only mid-bulk-reload) and stopped
// the laterals folding round the window: an outer-ring column's outward neighbour is outside the
// window, so the ring is never meshed -- it is data for its inner neighbour. Folding used to mesh an
// edge column against the OPPOSITE edge's data. Under ring streaming the outer ring is where columns
// land, so each column is meshed once, when it becomes inner, not on landing and again a row later.
// (CHUNKS_PER_SIDE == T_RADIUS*2, so a toroidal slot maps 1:1 onto a window slot. Unlike
// threeToOne's fixed +50*CHUNKS_PER_SIDE bias, this one really does have to fold the modulus
// twice: x is a small toroidal index and ox is an absolute chunk coordinate in the thousands.)
//
// This asks about the column AND the four lateral neighbours rebuild2() reads across, so a chunk
// is meshed exactly once instead of once per adjacent column that lands later: measured 1296
// rebuilds per burst instead of 1949, i.e. 144 ms of mesh CPU down to 107 ms (same-session A/B,
// tools/headless-mesh-burst-probe.js against build-relwdiag, 4 runs each).
//
// Pass 70 wrote exactly this, measured it, and REVERTED it, because it crashed the release build
// with an intermittent out-of-bounds inside the frame tick. That crash is now root-caused and
// fixed, and it was never about the neighbourhood test: deferring a RESIDENT column is the only
// way this engine ever draws a chunk that has not been meshed since it was allocated, and
// TerrainChunk's constructor left the whole mesh-count block uninitialised, so render()'s
// `n_vertices==0` guard read garbage and the index memcpy walked off allIndices. See the
// constructor in TerrainChunk.cpp. The narrow test only hid it by guaranteeing every drawn chunk
// had been meshed at least once.
//
// Keep that in mind before assuming a similar deferral is safe: what makes THIS one safe is that
// a deferred chunk's geometry still belongs to its own pbounds, and the chunk is now empty rather
// than garbage until it is meshed.
static bool columnMeshable(int x,int z,int ox,int oz,
                           const bool isloaded[CHUNKS_PER_SIDE_MAX][CHUNKS_PER_SIDE_MAX]){
    int wx=((x-ox)%CHUNKS_PER_SIDE+CHUNKS_PER_SIDE)%CHUNKS_PER_SIDE;
    int wz=((z-oz)%CHUNKS_PER_SIDE+CHUNKS_PER_SIDE)%CHUNKS_PER_SIDE;
    if(!isloaded[wx][wz])return false;
    // The four laterals -- rebuild2() reads one block across each side face, so a column whose
    // neighbour is still stale would have to be meshed again when it lands. A lateral outside the
    // window is never resident (no fold, see above).
    for(int d=0;d<4;d++){
        static const int dx[4]={-1,1,0,0};
        static const int dz[4]={0,0,-1,1};
        int nx=wx+dx[d];
        int nz=wz+dz[d];
        if(nx<0||nx>=CHUNKS_PER_SIDE||nz<0||nz>=CHUNKS_PER_SIDE)return false;
        if(!isloaded[nx][nz])return false;
    }
    // H.2: with shadows on, a column's top faces read the shadow tops of all 8 neighbours
    // (Shadow.h), so it also waits for the 4 diagonals. Off, this is the stock 4-wait.
    if(g_shadow_mode!=SHADOW_OFF&&g_shadow_test_mutation!=4){
        for(int d=0;d<4;d++){
            const int nx=wx+((d&1)?1:-1);
            const int nz=wz+((d&2)?1:-1);
            if(nx<0||nx>=CHUNKS_PER_SIDE||nz<0||nz>=CHUNKS_PER_SIDE)return false;
            if(!isloaded[nx][nz])return false;
        }
    }
    return true;
}

// B.5b-1a: the window origin prepareAndLoadGeometry chose this frame, for slotOnOuterRing (asked by
// f3_frameEnd, which only sees chunk slots).
static int g_win_ox=0,g_win_oz=0;
// Is toroidal column slot (x,z) on the window's outer ring -- the data-only band columnMeshable
// never meshes, and whose dirty flags therefore stay set for as long as it is on the ring?
static bool slotOnOuterRing(int x,int z){
    int wx=((x-g_win_ox)%CHUNKS_PER_SIDE+CHUNKS_PER_SIDE)%CHUNKS_PER_SIDE;
    int wz=((z-g_win_oz)%CHUNKS_PER_SIDE+CHUNKS_PER_SIDE)%CHUNKS_PER_SIDE;
    return wx==0||wx==CHUNKS_PER_SIDE-1||wz==0||wz==CHUNKS_PER_SIDE-1;
}

// B.5b-1a ring streaming: columns landed per frame while the window is short of 1..140 columns,
// which is all the time while walking. A straight walk needs < 0.4 a frame (18 columns per chunk
// crossing, one crossing per ~2.7 s), a diagonal ~0.8. One is the plan's starting point
// (WORKING/render-distance-runtime-plan-2026-10-11.md §3.2); the device round (T.B15) tunes it from
// the worst frame. Counted when a read STARTS, like the bulk budget.
#define RING_COLUMN_BUDGET 1

static void f3_frameEnd(bool loaded);   // end of this pass: the F3 event bookkeeping (was the upload pass's tail)
void Terrain::prepareAndLoadGeometry(){
    time1=time2=((eden_platform_now_ms()-start)/1000.0);
    World* world=World::getWorld;
    Player* player=world->player;

    
    
    
    int m_chunkOffsetX=0;
    int m_chunkOffsetZ=0;
    // Hoisted out of the load block below because the meshing pass reads it too: mid-bulk-reload
    // it is the record of which columns of the window are resident RIGHT NOW, which is what tells
    // the mesher which chunks are worth meshing yet (see BULK_RELOAD_CHUNK_BUDGET).
    // B.5b-2: sized to the largest window; only [0,2*T_RADIUS) of each axis is used.
    bool isloaded[CHUNKS_PER_SIDE_MAX][CHUNKS_PER_SIDE_MAX];

    ///////////load geom from file or gen
    if(loaded){
        m_chunkOffsetX=windowOriginChunk(player->pos.x);
        m_chunkOffsetZ=windowOriginChunk(player->pos.z);
        g_win_ox=m_chunkOffsetX;
        g_win_oz=m_chunkOffsetZ;

                int r=T_RADIUS;
        int count=0;
        //NSLog(@"player p
        for(int x=0;x<2*r;x++){
            for(int z=0;z<2*r;z++){
                //	NSLog(@"lch:%d",asdf++);
                TerrainChunk* chunk;
                chunk=chunkTable[threeToOne(x+m_chunkOffsetX,0,z+m_chunkOffsetZ)];
                // hashmap_get(world.terrain.chunkMap, threeToOne(x+chunkOffsetX, 0, z+chunkOffsetZ), (any_t)&chunk);
                if(chunk){
                   // printf("found chunk with wrong bounds");
                    
                    if( chunk->pbounds[0]!=(x+m_chunkOffsetX)*CHUNK_SIZE||
                       chunk->pbounds[2]!=(z+m_chunkOffsetZ)*CHUNK_SIZE)
                        
                        
                    {
                        
                        //   printg("(%d,%d)=?=(%d,%d)\n",chunk.pbounds[0],chunk.pbounds[2],(x+chunkOffsetX)*CHUNK_SIZE,(z+chunkOffsetZ)*CHUNK_SIZE);
                        
                        count++;
                        isloaded[x][z]=false;
                        //  printg("overwriting a chunk\n");
                        
                    }
                    else
                        isloaded[x][z]=true;
                    
                }
                else{
                    count++;
                    isloaded[x][z]=false;
                }

            }
        }

        // B.5b-1a: once per window shift (a chunk crossing), not once per bulk reload as stock did.
        // fm->chunkOffset is the RENDER origin (camera, chunk translates, creature rebase) and
        // "the window" for creature activation; any value works for drawing because meshes are
        // chunk-local, but it has to change between frames, and this is before render. The sky
        // region check rides on it too; the creature top-up waits for the ring to catch up.
        {
            FileManager* fm=world->fm;
            if(fm->chunkOffsetX!=m_chunkOffsetX||fm->chunkOffsetZ!=m_chunkOffsetZ){
                fm->chunkOffsetX=m_chunkOffsetX;
                fm->chunkOffsetZ=m_chunkOffsetZ;
                extern bool loaded_new_terrain;
                loaded_new_terrain=true;
                ring_creatures_owed=true;
            }
        }

        // The bulk window reload. This used to save, read EVERY stale column and then mesh all of
        // them inside this one call -- one engine frame -- which tools/headless-mesh-burst-probe.js
        // measured at a 104-124 ms main-thread block on a teleport (324 columns / 1296 chunks:
        // ~60% mesh CPU, ~20-30% column read/decode, the rest the save that precedes it). It is
        // now frame-budgeted: the save still happens once, up front and before anything is
        // overwritten (that ordering is the one correctness rule here), and the read+mesh loop
        // spends BULK_RELOAD_CHUNK_BUDGET chunks' worth of columns per frame until the window is
        // whole again. No new concurrency -- this is cooperative slicing on the same thread.
        //
        // Why a partly-filled window is safe: the engine ALREADY tolerates up to 140 stale slots
        // at all times (that is what this threshold means -- a slot whose pbounds say some other
        // world position, drawn where its pbounds put it, i.e. outside the view distance). A
        // slice only extends that tolerated state by a handful of frames. The one thing that
        // must not wait is the ground under the player, hence the nearest-first ordering below.
        // B.5b-2: stock's 140 and 300 of 324 slots, kept as fractions of the window (exactly 140
        // and 300 at the default radius), so a jump is a jump at every radius.
        const int ncols=4*r*r;
        if(count*324>140*ncols||bulk_reload_active) {
            if(!bulk_reload_active){
                hit_load_counter++;
                if(hit_load_counter==1){
                    World::getWorld->hud->sb->setStatus("Loading",999);
                    if(count*324>300*ncols){
                        hit_load_counter++;
                    }

                }
                // QA.5: the reload overwrites every stale slot, so with edits resident it starts only on a
                // committed save. A failed one leaves the window as it is and retries after the hold
                // (hit_load_counter stays 1); with nothing modified a failed save loses nothing here.
                bool startBulk=false;
                if(hit_load_counter>=2){
                    const bool dirty=anyChunkModified();
                    if(dirty&&World::getWorld->fm->saveHeld()){
                        hit_load_counter=1;
                    }else{
                        World::getWorld->hud->sb->clear();
                        f3_begin("E2");
                        const bool saved=World::getWorld->fm->saveWorld();
                        if(!saved&&dirty&&!(g_save_test_ignore&SAVE_TEST_IGNORE_STREAM))hit_load_counter=1;
                        else startBulk=true;
                    }
                }
                if(startBulk){
                    hit_load_counter=0;

                    World::getWorld->fm->chunkOffsetX=m_chunkOffsetX;
                    World::getWorld->fm->chunkOffsetZ=m_chunkOffsetZ;

                    // Zero the light array NOW, before the first column lands, so every chunk this
                    // reload meshes bakes the same zeroed light the single-frame version gave it.
                    // Only the "recompute the lights" half is deferred to the final slice: running
                    // calculateLighting() against a half-read window would miss every lightbox in
                    // a column that hasn't streamed in yet.
                    void updateLightingBegin();
                    updateLightingBegin();
                    update_lighting=false;
                    // The bulk path tops up creatures at its end, which covers anything the ring
                    // still owed.
                    ring_creatures_owed=false;
                    g_bulk_reloads++;

                    bulk_reload_active=true;
                }
            }
            if(bulk_reload_active){
              //  printf("chunks to load:%d\n",count);
                // Nearest-first. Budgeting means some columns wait a few frames, and the ones the
                // player is standing in must not be the ones that wait -- collision reads
                // blockarray directly, so a far-away column can be late but the player's own
                // column cannot.
                static StaleColumn stale[CHUNKS_PER_SIDE_MAX*CHUNKS_PER_SIDE_MAX];
                int nstale=0;
                int pcx=player->pos.x/CHUNK_SIZE;
                int pcz=player->pos.z/CHUNK_SIZE;
                for(int x=0;x<2*r;x++){
                    for(int z=0;z<2*r;z++){
                        if(!isloaded[x][z]){
                            int cx=x+m_chunkOffsetX;
                            int cz=z+m_chunkOffsetZ;
                            stale[nstale].cx=cx;
                            stale[nstale].cz=cz;
                            stale[nstale].d2=(cx-pcx)*(cx-pcx)+(cz-pcz)*(cz-pcz);
                            nstale++;
                        }
                    }
                }

                if(nstale==0){
                    // Reads are done. The reload is only over once the geometry they dirtied has
                    // been meshed too, or the deferred backlog would all come due in one frame --
                    // which is the burst again, just moved to the end (measured: it was).
                    if(!bulk_reload_meshing){
                        bulk_reload_active=false;
                        addMoreCreaturesIfNeeded();
                        if(!LOW_MEM_DEVICE)update_lighting=true;
                        extern bool loaded_new_terrain;
                        loaded_new_terrain=true;
                    }
                }else{

                    qsort(stale,nstale,sizeof(StaleColumn),compare_stale_column);

                    int budget=BULK_RELOAD_CHUNK_BUDGET/CHUNKS_PER_COLUMN;
                    if(budget<1)budget=1;
                    // Stage R / R.2b: the read half of the budget, counted in OCCUPIED chunks.
                    // A column that lands costs its non-empty bands (typesEmpty, R.2, refreshed by
                    // addChunk as it lands; at least 1), so a 256z column of 64z-shaped terrain
                    // costs what the 64z column costs and the reload reads ~24 columns a frame
                    // instead of 6. It cannot be known before the read, so the column that crosses
                    // the budget still lands (<= CHUNKS_PER_COLUMN-1 over, as the mesh pass's last
                    // chunk can be). Capped at the 64z column count, so no frame reads more columns
                    // than a 64z frame does and 64z itself is unchanged. What grows is BYTES per
                    // frame at 256z (.eden stores air bands as 8 KB of zeros): up to 4x, which is
                    // the device cost R.4 must time. g_read_budget_bands=false is the old count.
                    extern bool g_read_budget_bands;
                    const bool byBands=g_read_budget_bands;
                    if(byBands){
                        budget=BULK_RELOAD_CHUNK_BUDGET/(T_HEIGHT_DEFAULT/CHUNK_SIZE);
                        if(budget<1)budget=1;
                    }
                    int spent=0;
                    // H.4 (generator-plan.md §2.1): a column the Classic generator makes is charged
                    // by measured time, not chunks -- GEN_FRAME_BUDGET_MS of generation a frame,
                    // always at least one column -- so a jump into unexplored land takes a few more
                    // frames instead of one long one. Saved and bundled columns keep the chunk budget.
                    double genMs=0; int genCols=0;
                    if(budget>nstale)budget=nstale;
                    bool evictSaveFailed=false;
                    for(int i=0,taken=0;i<nstale&&taken<budget&&
                                        (!byBands||spent<BULK_RELOAD_CHUNK_BUDGET);i++){
                        if(world->fm->columnWillGenerate(stale[i].cx,stale[i].cz)){
                            if(genCols>0&&genMs>=GEN_FRAME_BUDGET_MS)continue;
                            double g0=eden_platform_now_ms();
                            if(!landColumn(stale[i].cx,stale[i].cz,evictSaveFailed))continue;
                            genMs+=eden_platform_now_ms()-g0;
                            genCols++;
                            isloaded[stale[i].cx-m_chunkOffsetX][stale[i].cz-m_chunkOffsetZ]=true;
                            continue;
                        }
                        if(!landColumn(stale[i].cx,stale[i].cz,evictSaveFailed))continue;
                        isloaded[stale[i].cx-m_chunkOffsetX][stale[i].cz-m_chunkOffsetZ]=true;
                        if(byBands){
                            int occupied=0;
                            for(int cy=0;cy<CHUNKS_PER_COLUMN;cy++){
                                TerrainChunk* c=chunkTable[threeToOne(stale[i].cx,cy,stale[i].cz)];
                                if(!c||!c->typesEmpty)occupied++;
                            }
                            spent+=occupied>0?occupied:1;
                        }
                        taken++;
                    }
                }
            }
            time2=((eden_platform_now_ms()-start)/1000.0);
            
        }else if(count>0){
            // B.5b-1a ring streaming. Stock left up to 140 slots stale -- a walk showed bare sky
            // 1-2 chunks ahead from the 3rd crossing on (plan §1.1) -- and then reloaded ~144 of them
            // in one burst. Now every frame lands the nearest stale columns under RING_COLUMN_BUDGET,
            // so the window keeps up with a walk; the bulk path above is left for jumps (teleport,
            // console tp, ice faster than the budget), and warps stay synchronous.
            static StaleColumn ring[CHUNKS_PER_SIDE_MAX*CHUNKS_PER_SIDE_MAX];
            int nring=0;
            int pcx=player->pos.x/CHUNK_SIZE;
            int pcz=player->pos.z/CHUNK_SIZE;
            for(int x=0;x<2*r;x++){
                for(int z=0;z<2*r;z++){
                    if(!isloaded[x][z]){
                        int cx=x+m_chunkOffsetX;
                        int cz=z+m_chunkOffsetZ;
                        ring[nring].cx=cx;
                        ring[nring].cz=cz;
                        ring[nring].d2=(cx-pcx)*(cx-pcx)+(cz-pcz)*(cz-pcz);
                        nring++;
                    }
                }
            }
            qsort(ring,nring,sizeof(StaleColumn),compare_stale_column);
            bool evictSaveFailed=false;   // QA.5: one failed evict-save a frame, then dirty occupants wait
            for(int i=0,taken=0;i<nring&&taken<RING_COLUMN_BUDGET;i++){
                const int cx=ring[i].cx,cz=ring[i].cz;
                if(!landColumn(cx,cz,evictSaveFailed))continue;
                isloaded[cx-m_chunkOffsetX][cz-m_chunkOffsetZ]=true;
                g_ring_columns_landed++;
                taken++;
            }
        }else{
            // The window is whole. Settle what the ring owes now that every column is resident.
            if(ring_creatures_owed){
                ring_creatures_owed=false;
                addMoreCreaturesIfNeeded();
            }
        }

        // B.5b-1c: light per landed column (plan §3.3 step 4). Every slot that changed occupant
        // since its light was computed -- a ring landing above -- has its 3x3 of slots re-lit, and the chunks whose light changed
        // are dirtied, so this has to run before the meshing pass below. Not while a full sweep is
        // owed or running (a bulk reload, a load, a warp): that sweep lights the whole window, and
        // whatever lands during it is caught here the frame after it finishes (Lighting.cpp).
        if(!LOW_MEM_DEVICE&&!update_lighting&&!bulk_reload_active)
            light_syncLandedColumns();

        // B.5b-1a: the outer ring is data-only (columnMeshable), so nothing on it may be drawn: a
        // trailing column that was inner last crossing still holds its mesh. Drop what is there and leave the chunk dirty, so that when a
        // shift back makes it inner again it is meshed rather than left as a hole. (Belt and braces:
        // a column only turns inner again when the column beyond it re-lands, and that addChunk
        // dirties it too -- the walk gate passes with this redirty removed.) Idempotent and cheap
        // (68 columns of pointer tests) once the ring is clean.
        for(int x=0;x<2*r;x++){
            for(int z=0;z<2*r;z+=(x==0||x==2*r-1)?1:2*r-1){
                for(int cy=0;cy<CHUNKS_PER_COLUMN;cy++){
                    const int n=threeToOne(x+m_chunkOffsetX,cy,z+m_chunkOffsetZ);
                    TerrainChunk* c=chunkTable[n];
                    if(!c||!c->holdsGeometry())continue;
                    c->dropGeometry();
                    redirtyChunk(n);
                }
            }
        }
        //[sf_lock unlock];
        
        
        /*for(int x=0;x<2*r;x++){
         for(int z=0;z<2*r;z++){
         if(!isloaded[x][z]){
         int dirx=-T_RADIUS*2;
         int dirz=-T_RADIUS*2;
         if(x<r)dirx=-dirx;
         if(z<r)dirz=-dirz;
         TerrainChunk* chunk;
         hashmap_get(world.terrain.chunkMap, threeToOne(x+chunkOffsetX+dirx, 0, z+chunkOffsetZ), (any_t)&chunk);
         if(chunk){
         
         for(int i=0;i<CHUNKS_PER_COLUMN;i++)
         [terrain addToDeleteList:x+chunkOffsetX+dirx:i:z+chunkOffsetZ];
         
         }
         
         hashmap_get(world.terrain.chunkMap, threeToOne(x+chunkOffsetX, 0, z+chunkOffsetZ+dirz), (any_t)&chunk);
         if(chunk){
         
         for(int i=0;i<CHUNKS_PER_COLUMN;i++)
         [terrain addToDeleteList:x+chunkOffsetX+dirx:i:z+chunkOffsetZ+dirz];
         
         }
         
         //  [rebuild_lock lock];
         //  [NSThread sleepForTimeInterval:0.10f];
         
         //  [rebuild_lock unlock];
         }
         }
         }*/
        
        
        
    }
   
    
    
    
    //////////////////build geom
    if(loaded){
        int num=0;
        // B1: this used to be int list[2000], filled with no bounds check, against a worst case of
        // CHUNKS_PER_SIDE^2*CHUNKS_PER_COLUMN -- 1296 at 64z (already 65% full, one bulk-dirty
        // event from overrunning) and 5184 at 256z. Sized to that worst case now, and the fill is
        // guarded: dropping a dirty chunk costs one stale frame, overrunning the stack costs the tab.
        static int list[CHUNKS_PER_SIDE_MAX*CHUNKS_PER_SIDE_MAX*CHUNKS_PER_COLUMN_MAX];
        const int list_max=CHUNKS_PER_SIDE*CHUNKS_PER_SIDE*CHUNKS_PER_COLUMN;
        // While a bulk reload is in flight the same per-frame budget that limits its column reads
        // limits its meshing, using the deferral list_max already had. Outside a reload this is
        // list_max, i.e. the pass drains everything exactly as it always did -- an edit, an
        // explosion and the initial world load are all unbudgeted. QA.9: a requested whole-window
        // re-mesh (window_remesh_owed) is budgeted the same way until a pass defers nothing.
        const int frame_max=(bulk_reload_active||window_remesh_owed)&&BULK_RELOAD_CHUNK_BUDGET<list_max
                            ?BULK_RELOAD_CHUNK_BUDGET:list_max;
        // Stage R / R.2: what frame_max counts. An all-air chunk (typesEmpty) costs rebuild2() a
        // few instructions now, not a scan, so it no longer spends the budget: at 256z ~80% of a
        // reload's dirty chunks are air, and counting them made the mesh span 4x the 64z one for
        // the same terrain. `num` still counts everything, because list[] is sized by list_max.
        extern bool g_empty_shortcut;
        int budgeted=0;

        idxrl=0;
        bulk_reload_meshing=false;

            for(int x=0;x<CHUNKS_PER_SIDE;x++){
                for(int z=0;z<CHUNKS_PER_SIDE;z++){
                    if(columnsToUpdate[getColIndex(x,z)]){
                        // Mid-bulk-reload the window is deliberately part-resident. A column that
                        // has not streamed in yet gets dirtied anyway, by every neighbouring
                        // column that HAS (addChunk marks the four laterals), and meshing it now
                        // just builds geometry for data that is about to be replaced: measured,
                        // the sliced reload meshed 4188 chunks instead of 2016 without this.
                        // Deferring is free -- the dirty flags stay set, and readColumn re-sets
                        // them when the column really lands.
                        // B.5b-1a: asked every frame now, not only mid-bulk-reload -- the ring
                        // keeps the window part-resident all the time, and the outer ring is
                        // never meshable (columnMeshable).
                        if(!columnMeshable(x,z,m_chunkOffsetX,m_chunkOffsetZ,isloaded))
                            continue;
                        // Set if any chunk of this column had to be left dirty (the frame_max
                        // deferral below), so the column flag survives to the next frame.
                        bool column_deferred=false;
                        for(int y=0;y<CHUNKS_PER_COLUMN;y++){
                            if(chunksToUpdate[threeToOne(x,y,z)]){

                                int n=threeToOne(x,y,z);

                                if(n>=CHUNKS_PER_SIDE*CHUNKS_PER_SIDE*CHUNKS_PER_COLUMN||n<0){
                                    printg("out of bounds index: %d\n",n);
                                }
                                const bool budgetFree=g_empty_shortcut&&chunkTable[n]&&
                                                      chunkTable[n]->typesEmpty;
                                if(num>=list_max){
                                    // Leave chunksToUpdate/columnsToUpdate set for what didn't fit,
                                    // so the next frame picks it up instead of losing it forever.
                                    printg("dirty-chunk list full at %d, deferring the rest\n",num);
                                    goto list_full;
                                }
                                if(!budgetFree&&budgeted>=frame_max){
                                    // Over budget: leave this one dirty for the next frame, same
                                    // as the old goto did -- but keep walking (R.2), so the air
                                    // chunks further on still clear this frame instead of each
                                    // waiting behind a non-empty one.
                                    bulk_reload_meshing=true;
                                    column_deferred=true;
                                    continue;
                                }
                                list[num++]=n;
                                if(!budgetFree)budgeted++;

                                chunksToUpdate[threeToOne(x,y,z)]=false;
                            }

                        }
                        if(!column_deferred)
                            columnsToUpdate[getColIndex(x,z)]=false;
                        // if(num>=1000){printg("1234overflow\n");break;}
                        
                    }
                }
            }
            list_full:
            // QA.9: the requested re-mesh is done once a pass left nothing behind for the budget (a
            // full list[] is a deferral too). Only the budget is released: dirty bits are untouched.
            if(window_remesh_owed&&!bulk_reload_meshing&&num<list_max)window_remesh_owed=false;
            if(budgeted>meshPassWorst)meshPassWorst=budgeted;



            // goto cleanup;
            
            
            
            for(int i=0;i<num;i++){
                TerrainChunk* chunk=NULL;
                if(list[i]<0||list[i]>=CHUNKS_PER_SIDE*CHUNKS_PER_SIDE*CHUNKS_PER_COLUMN){
                    printg("out of bounds access list[%d]=%d  num: %d idxrl: %d  max:%d\n",i,list[i],num,idxrl, CHUNKS_PER_SIDE*CHUNKS_PER_SIDE*CHUNKS_PER_COLUMN);
                    //  continue;
                }
                //issue #3 continued
                chunk=chunkTable[list[i]];
                //=malloc(sizeof(TerrainChunk*)*CHUNKS_PER_SIDE*CHUNKS_PER_SIDE*CHUNKS_PER_COLUMN);
                if(chunk){
                    rebuildList[idxrl++]=chunk;
                    chunk->idxn=list[i];
                }else{
                    printg("null chunk marked for updating??\n");
                }
            }
        
      
    

        for(int i=0;i<idxrl;i++){
            
                   double _f3m0=f3_now();
                   int _f3r=rebuildList[i]->rebuild2();
                   { double _d=f3_now()-_f3m0;
                     if(rebuildList[i]->n_vertices+rebuildList[i]->n_vertices2==0){g_f3.mesh_e_n++;g_f3.mesh_e_ms+=_d;}
                     else{g_f3.mesh_ne_n++;g_f3.mesh_ne_ms+=_d;}
                     if(g_f3.mesh_first<0)g_f3.mesh_first=g_f3.frames;
                     g_f3.mesh_last=g_f3.frames; }
                   if(_f3r==-1){
                    //    chunksToUpdate[rebuildList[i].idxn]=TRUE;
                     //   columnsToUpdate[rebuildList[i].idxn/CHUNKS_PER_COLUMN]=TRUE;
                       printg("fail update on chunk: %d    bounds %d %d %d   rebuildCounter: %d\n",i,rebuildList[i]->pbounds[0],rebuildList[i]->pbounds[1],rebuildList[i]->pbounds[2],rebuildList[i]->rebuildCounter);
                    }else{
                        // Mesh-before-upload by construction: the VBO upload follows its own rebuild2().
                        pass_begin(P_U_UPLOAD);
                        { F3Scope _f3(&g_f3.up_ms); g_f3.up_n++;
                        rebuildList[i]->prepareVBO(); }
                        pass_end(P_U_UPLOAD);
                    }
              
                
               // if(idxrl==0)break;
                
            }
         //printg("idxrl:%d\n",idxrl);
        
        idxrl=0;
        
        
    }
    if(update_lighting){
        // Sliced: the lightbox sweep is O(window volume) and was one unbudgeted ~20ms (64z) /
        // ~80ms (256z) frame per teleport/warp -- the actual 256z bulk-reload spike (the chunk
        // mesh budget was already height-scaled). calculateLightingSlice does a budgeted strip of
        // columns per frame and returns TRUE only once the whole window is swept.
        double _f3l0=f3_now();
        bool _f3ld=calculateLightingSlice();
        g_f3.lit_slice_ms+=f3_now()-_f3l0; g_f3.lit_slice_calls++;
        if(_f3ld){
            update_lighting=false;
            g_f3.lit_done_frame=(int)g_f3.frames;
        }
        // hit_load_counter=0;
    }

    
    time3=((eden_platform_now_ms()-start)/1000.0);
    f3_frameEnd(loaded);
}
// F3: end-of-frame bookkeeping. An event is over once the window is resident, nothing is dirty,
// and the lighting sweep has returned TRUE. 1800-frame safety cap.
static void f3_frameEnd(bool loaded){
    if(!g_f3.active)return;
    g_f3.frames++;
    if(!loaded)return;
    if(bulk_reload_active||bulk_reload_meshing||update_lighting){
        if(g_f3.frames>=1800)f3_end(true);
        return;
    }
    const int n=CHUNKS_PER_SIDE*CHUNKS_PER_SIDE*CHUNKS_PER_COLUMN;
    for(int i=0;i<n;i++)
        // B.5b-1a: the outer ring is never meshed, so its dirty bits never clear; it is not owed work.
        if(chunksToUpdate[i]&&!slotOnOuterRing(i/(CHUNKS_PER_SIDE*CHUNKS_PER_COLUMN),
                                               (i/CHUNKS_PER_COLUMN)%CHUNKS_PER_SIDE)){
            if(g_f3.frames>=1800)f3_end(true);
            return;
        }
    f3_end(false);
}
Terrain::~Terrain(){
	if(loaded)
        unloadTerrain(false);
		
	//free(landscape);
	//landscape=NULL;
	
}

