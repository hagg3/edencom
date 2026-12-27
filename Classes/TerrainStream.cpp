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
#include "BuildTools.h"
#include "RegionUndo.h"          // the building tools' history ends with the world
#include "Places.h"
#include "ModScript.h"   // K.4: mod scripts stop with the world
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
#include <span>
bool calculateLightingSlice();
void calculateLightingSliceReset();

#define BEDROCK_LEVEL 3;




int vertices_rendered=0;
int chunks_rendered=0;
int chunks_rendered2=0;

// The chunks one mesh pass rebuilds (pickDirtyChunks -> meshPickedChunks). Sized to the largest window: a pass
// picks each chunk at most once.
static TerrainChunk* rebuildList[CHUNKS_PER_SIDE_MAX*CHUNKS_PER_SIDE_MAX*CHUNKS_PER_COLUMN_MAX];

static Terrain* singleton;

 bool* columnsToUpdate;
 bool* chunksToUpdate;

// Puts a chunk back on the dirty lists (ring streaming dropped its geometry).
static void redirtyChunk(int idxn){
    if(!chunksToUpdate||!columnsToUpdate)return;
    if(idxn<0||idxn>=CHUNKS_PER_SIDE*CHUNKS_PER_SIDE*CHUNKS_PER_COLUMN)return;
    chunksToUpdate[idxn]=true;
    columnsToUpdate[idxn/CHUNKS_PER_COLUMN]=true;
}


block8* blockarray;
Vector8* lightarray=NULL;   // R.3: only the self-check's dense mirror now (Lighting.h)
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
    Precip::reset();  // AT.2b
    Ambient::reset(); // AT.7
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
    chunksToUpdate=(bool*)malloc(sizeof(bool)*CHUNKS_PER_SIDE*CHUNKS_PER_SIDE*CHUNKS_PER_COLUMN);
    columnsToUpdate=(bool*)malloc(sizeof(bool)*CHUNKS_PER_SIDE*CHUNKS_PER_SIDE);
    // REL.3: malloc'd flags were read before written (a reused heap block made stray chunks dirty).
    memset(chunksToUpdate,0,sizeof(bool)*CHUNKS_PER_SIDE*CHUNKS_PER_SIDE*CHUNKS_PER_COLUMN);
    memset(columnsToUpdate,0,sizeof(bool)*CHUNKS_PER_SIDE*CHUNKS_PER_SIDE);
    blockarray=(block8*)malloc(sizeof(block8)*(T_SIZE+1)*(T_SIZE+1)*(T_HEIGHT+1));
    shadow_buildCasterTable();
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
    light_storeFree();   // R.3: the only place a light brick is freed (Lighting.h)
    
}

void Terrain::unloadTerrain(bool exitToMenu){
    loaded=false;
    CmdScript::reset(exitToMenu); //D.4c: a world that closes or warps stops every command-block script
	if(exitToMenu){
        ModScript::reset(); //K.4: mod scripts outlive a warp, not the world
        openDoors.clear();
        RegionUndo::reset();
        BuildTools::reset();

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
// Set by the meshing pass when a per-frame limit stopped it short (OPT.F1: the chunk budget or the
// time cap), i.e. the window still owes geometry even if every column has been read. A bulk reload
// is only over once this is clear too.
static bool mesh_backlog=false;
bool Terrain::testUnbudgetedMesh=false;
// OPT.F1: the mesh pass's time cap per frame, checked between chunks (one chunk can overshoot it by its
// own cost, ~0.1 ms on an M2). 6 ms keeps an M2's mesh frames under 8 ms; on an Air 2 (~5-10x slower
// per chunk) it is ~10-20 non-empty chunks a frame, so a radius-9 load fills in over ~1 s instead of
// freezing for 0.2-0.4 s in one frame.
#define MESH_FRAME_BUDGET_MS 6.0
// OPT.F1: the mesh pass's time cap (ms of rebuild + upload a frame; 0 = none). Harness: --mesh-frame-ms=.
double Terrain::meshFrameMs=MESH_FRAME_BUDGET_MS;
// OPT.F12: a bulk reload's frame shares one clock, started before its save. Column reads stop once the
// pass has run this long (0 = the chunk budget only; harness: --stream-frame-ms=)...
#define STREAM_FRAME_BUDGET_MS 4.0
double Terrain::streamFrameMs=STREAM_FRAME_BUDGET_MS;
// ...and meshing at the latest this long after that, so save + reads + meshing do not add up. A frame that
// only meshes, or lands a walk's one column, never reaches it.
#define PASS_MESH_AFTER_STREAM_MS 4.0
// Diagnostics: bulk-reload frames the read cap cut short since launch.
int g_stream_time_cuts=0;
// Diagnostics (--perf-* runs): passes the time cap cut short since launch.
int g_mesh_time_cuts=0;
// Diagnostics (--console-selftest's QA.9 leg): the most budget-counted chunks one mesh pass took
// since the harness last zeroed it, and the budget itself.
int Terrain::meshPassWorst=0;
// A whole-window re-mesh (the day/night flip, paintSky, the region walk): every chunk dirty. The
// mesh pass's budget spreads it over a few frames (QA.9; since OPT.F1 every pass is budgeted).
void terrain_requestWindowRemesh(){
    if(!chunksToUpdate||!columnsToUpdate)return;   // DN.5: the watcher can run before allocateMemory
    memset(chunksToUpdate,true,sizeof(bool)*CHUNKS_PER_SIDE*CHUNKS_PER_SIDE*CHUNKS_PER_COLUMN);
    memset(columnsToUpdate,true,sizeof(bool)*CHUNKS_PER_SIDE*CHUNKS_PER_SIDE);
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
    update_lighting=true;
    { F3Scope _f3(&g_f3.lit_begin_ms); g_f3.lit_begin_calls++;
    light_storeClear(); }
    calculateLightingSliceReset();   // restart the sliced sweep from column 0
}

void Terrain::loadTerrain(const std::string& name){
    
    double start_time=((eden_platform_now_ms()-start)/1000.0);
	if(loaded)unloadTerrain(false);
   
    World::getWorld->hud->goldencubes=10;
	counter=0;
    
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
	World::getWorld->fm->loadWorld(name);
    
    firstframe=true;
   
    void updateLightingBegin();
    updateLightingBegin();
    double end_time=((eden_platform_now_ms()-start)/1000.0);
    extern bool loaded_new_terrain;
    loaded_new_terrain=true;
    
	loaded=1;
    // loadWorld just filled the whole window, so no bulk reload is outstanding -- and a latched
    // TRUE from the previous world would run a slice against a window this world never staged.
    bulk_reload_active=false;
    mesh_backlog=false;
    // Likewise the ring's follow-up (B.5b-1a): a load places creatures itself.
    ring_creatures_owed=false;
    World::getWorld->hud->justLoaded=1;
    
    float ttime=end_time-start_time;
    ttime++;
	
}
extern "C" int eden_load_failed(void);   // port/src/seam/LoadFailure.cpp
extern bool exit_to_menu;   // World.cpp: renderFrame's end leaves the world
// QA.5: a warp reloads the whole window from the file, so it goes ahead only on a committed save: on
// a failed one the player stays put with every edit still resident (and the status line saying why).
bool Terrain::warpToPoint(float x,float z,float y){
    Vector pp;
	pp.x=(x+.5f);
	pp.z=(z+.5f);
	pp.y=(y+1);
    f3_begin("E1");
    if(!World::getWorld->fm->saveWorld(pp)&&!(g_save_test_ignore&SAVE_TEST_IGNORE_EXIT))return false;
	unloadTerrain(false);
    
	loadTerrain(world_name);
    if(eden_load_failed()){   // EFF.21: nothing to play; the frame's end leaves for the menu, which says why
        exit_to_menu=true;
        return false;
    }
    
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
    return warpToPoint(home.x,home.z,home.y);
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
        if(anyChunkModified()||Places::needsSave()){   // a place is saved on purpose, unlike the clock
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
    }
    if(SkyCycle::enabled()){   // DN.3: the fog follows the clock's horizon colour (plan §5)
        float fclr[4];
        SkyLook::fogColor(fclr);
        Graphics::setFogColor(fclr);
    }
    
    if(v_equals(final_skycolor,colorTable[14])){
       
            blending_alpha-=.04f*etime*60;
         
    }else{
       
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
void Terrain::dropDynamicsAt(const std::function<bool(int x,int z,int y)>& at){
    BurnNode* prev=NULL;
    for(BurnNode* node=burnList;node!=NULL;){
        BurnNode* next=node->next;
        if(at(node->x,node->z,node->y)){
            if(prev==NULL)burnList=next; else prev->next=next;
            nburn--;
            Resources::getResources->endBurnId(node->sid);
            World::getWorld->effects->removeFire(node->pid);
            free(node);
        }else prev=node;
        node=next;
    }
    liquids->dropAt(at);
    for(auto it=openDoors.begin();it!=openDoors.end();){
        const std::array<int,3>& d=*it;
        if(at(d[0],d[1],d[2])||at(d[0],d[1],d[2]+1))it=openDoors.erase(it); else ++it;
    }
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
    PassScope _passStream(P_U_STREAM);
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

// The resident window as one prepareAndLoadGeometry sees it: its origin in chunks, and which of its columns are
// resident RIGHT NOW (the landings below set theirs). The mesh pass reads it too: that is what tells it which
// chunks are worth meshing yet. Sized to the largest window; only [0,CHUNKS_PER_SIDE) of each axis is used.
struct ResidentWindow{
    int ox,oz;
    int stale;   // columns not resident when the pass began
    bool resident[CHUNKS_PER_SIDE_MAX][CHUNKS_PER_SIDE_MAX];
};
// Toroidal chunk-table index -> window index, on one axis. CHUNKS_PER_SIDE == T_RADIUS*2, so slots map 1:1.
// (Unlike threeToOne's fixed +50*CHUNKS_PER_SIDE bias, this one really does have to fold the modulus
// twice: slot is a small toroidal index and origin is an absolute chunk coordinate in the thousands.)
static int windowIndex(int slot,int origin){
    return ((slot-origin)%CHUNKS_PER_SIDE+CHUNKS_PER_SIDE)%CHUNKS_PER_SIDE;
}

// Is toroidal chunk-table column (x,z) holding the column the window wants this frame, and are its
// four laterals? B.5b-1a made this permanent (it used to be asked only mid-bulk-reload) and stopped
// the laterals folding round the window: an outer-ring column's outward neighbour is outside the
// window, so the ring is never meshed -- it is data for its inner neighbour. Folding used to mesh an
// edge column against the OPPOSITE edge's data. Under ring streaming the outer ring is where columns
// land, so each column is meshed once, when it becomes inner, not on landing and again a row later.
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
static bool columnMeshable(int x,int z,const ResidentWindow& win){
    const int wx=windowIndex(x,win.ox);
    const int wz=windowIndex(z,win.oz);
    if(!win.resident[wx][wz])return false;
    // The four laterals -- rebuild2() reads one block across each side face, so a column whose
    // neighbour is still stale would have to be meshed again when it lands. A lateral outside the
    // window is never resident (no fold, see above).
    for(int d=0;d<4;d++){
        static const int dx[4]={-1,1,0,0};
        static const int dz[4]={0,0,-1,1};
        int nx=wx+dx[d];
        int nz=wz+dz[d];
        if(nx<0||nx>=CHUNKS_PER_SIDE||nz<0||nz>=CHUNKS_PER_SIDE)return false;
        if(!win.resident[nx][nz])return false;
    }
    // H.2: with shadows on, a column's top faces read the shadow tops of all 8 neighbours
    // (Shadow.h), so it also waits for the 4 diagonals. Off, this is the stock 4-wait.
    if(g_shadow_mode!=SHADOW_OFF&&g_shadow_test_mutation!=4){
        for(int d=0;d<4;d++){
            const int nx=wx+((d&1)?1:-1);
            const int nz=wz+((d&2)?1:-1);
            if(nx<0||nx>=CHUNKS_PER_SIDE||nz<0||nz>=CHUNKS_PER_SIDE)return false;
            if(!win.resident[nx][nz])return false;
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
    const int wx=windowIndex(x,g_win_ox);
    const int wz=windowIndex(z,g_win_oz);
    return wx==0||wx==CHUNKS_PER_SIDE-1||wz==0||wz==CHUNKS_PER_SIDE-1;
}

// B.5b-1a ring streaming: columns landed per frame while the window is short of 1..140 columns,
// which is all the time while walking. A straight walk needs < 0.4 a frame (18 columns per chunk
// crossing, one crossing per ~2.7 s), a diagonal ~0.8. Counted when a read STARTS, like the bulk budget.
#define RING_COLUMN_BUDGET 1

// ---- prepareAndLoadGeometry's steps, in the order it runs them ----

extern bool loaded_new_terrain;
extern bool g_empty_shortcut;

static void scanWindow(ResidentWindow& win){
    const Player* player=World::getWorld->player;
    win.ox=g_win_ox=windowOriginChunk(player->pos.x);
    win.oz=g_win_oz=windowOriginChunk(player->pos.z);
    win.stale=0;
    for(int x=0;x<CHUNKS_PER_SIDE;x++){
        for(int z=0;z<CHUNKS_PER_SIDE;z++){
            const TerrainChunk* chunk=chunkTablec[threeToOne(x+win.ox,0,z+win.oz)];
            win.resident[x][z]=chunk&&chunk->pbounds[0]==(x+win.ox)*CHUNK_SIZE
                                    &&chunk->pbounds[2]==(z+win.oz)*CHUNK_SIZE;
            if(!win.resident[x][z])win.stale++;
        }
    }
}

// B.5b-1a: once per window shift (a chunk crossing), not once per bulk reload as stock did.
// fm->chunkOffset is the RENDER origin (camera, chunk translates, creature rebase) and
// "the window" for creature activation; any value works for drawing because meshes are
// chunk-local, but it has to change between frames, and this is before render. The sky
// region check rides on it too; the creature top-up waits for the ring to catch up.
static void followWindowShift(const ResidentWindow& win){
    FileManager* fm=World::getWorld->fm;
    if(fm->chunkOffsetX==win.ox&&fm->chunkOffsetZ==win.oz)return;
    fm->chunkOffsetX=win.ox;
    fm->chunkOffsetZ=win.oz;
    loaded_new_terrain=true;
    ring_creatures_owed=true;
}

// The window's stale columns, nearest to the player first. Landing is budgeted, so some columns wait a few
// frames, and the ones the player is standing in must not be the ones that wait: collision reads blockarray
// directly, so a far-away column can be late but the player's own column cannot. Valid until the next call.
static std::span<const StaleColumn> staleNearestFirst(const ResidentWindow& win){
    static StaleColumn stale[CHUNKS_PER_SIDE_MAX*CHUNKS_PER_SIDE_MAX];
    const Player* player=World::getWorld->player;
    const int pcx=player->pos.x/CHUNK_SIZE;
    const int pcz=player->pos.z/CHUNK_SIZE;
    int n=0;
    for(int x=0;x<CHUNKS_PER_SIDE;x++){
        for(int z=0;z<CHUNKS_PER_SIDE;z++){
            if(win.resident[x][z])continue;
            const int cx=x+win.ox,cz=z+win.oz;
            stale[n++]={cx,cz,(cx-pcx)*(cx-pcx)+(cz-pcz)*(cz-pcz)};
        }
    }
    qsort(stale,n,sizeof(StaleColumn),compare_stale_column);
    return {stale,(size_t)n};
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
// must not wait is the ground under the player, hence staleNearestFirst.
//
// Is the window short of so many columns that this is a jump, not a walk? Stock's 140 of 324 slots, kept as a
// fraction of the window (exactly 140 at the default radius), so a jump is a jump at every radius.
static bool windowJumped(const ResidentWindow& win){
    return win.stale*324>140*CHUNKS_PER_SIDE*CHUNKS_PER_SIDE;
}
// Starts the reload: the "Loading" status one frame, the save and the latch the next (at once when nearly the
// whole window is stale: stock's 300 of 324).
static void startBulkReload(const ResidentWindow& win){
    World* world=World::getWorld;
    hit_load_counter++;
    if(hit_load_counter==1){
        world->hud->sb->setStatus("Loading",999);
        if(win.stale*324>300*CHUNKS_PER_SIDE*CHUNKS_PER_SIDE)hit_load_counter++;
    }
    if(hit_load_counter<2)return;
    // QA.5: the reload overwrites every stale slot, so with edits resident it starts only on a
    // committed save. A failed one leaves the window as it is and retries after the hold
    // (hit_load_counter stays 1); with nothing modified a failed save loses nothing here.
    const bool dirty=world->terrain->anyChunkModified();
    if(dirty&&world->fm->saveHeld()){
        hit_load_counter=1;
        return;
    }
    world->hud->sb->clear();
    f3_begin("E2");
    const bool saved=world->fm->saveWorld();
    if(!saved&&dirty&&!(g_save_test_ignore&SAVE_TEST_IGNORE_STREAM)){
        hit_load_counter=1;
        return;
    }
    hit_load_counter=0;

    world->fm->chunkOffsetX=win.ox;
    world->fm->chunkOffsetZ=win.oz;

    // Zero the light array NOW, before the first column lands, so every chunk this
    // reload meshes bakes the same zeroed light the single-frame version gave it.
    // Only the "recompute the lights" half is deferred to the final slice: running
    // calculateLighting() against a half-read window would miss every lightbox in
    // a column that hasn't streamed in yet.
    updateLightingBegin();
    update_lighting=false;
    // The bulk path tops up creatures at its end, which covers anything the ring
    // still owed.
    ring_creatures_owed=false;
    g_bulk_reloads++;

    bulk_reload_active=true;
}
// One frame of the reload: land what the budgets allow, or finish it.
static void bulkReloadSlice(ResidentWindow& win,double passStart){
    World* world=World::getWorld;
    Terrain* terrain=world->terrain;
    const std::span<const StaleColumn> stale=staleNearestFirst(win);
    const int nstale=(int)stale.size();
    if(nstale==0){
        // Reads are done. The reload is only over once the geometry they dirtied has
        // been meshed too, or the deferred backlog would all come due in one frame --
        // which is the burst again, just moved to the end (measured: it was).
        if(!mesh_backlog){
            bulk_reload_active=false;
            addMoreCreaturesIfNeeded();
            update_lighting=true;
            loaded_new_terrain=true;
        }
        return;
    }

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
    const bool byBands=g_read_budget_bands;
    if(byBands){
        budget=BULK_RELOAD_CHUNK_BUDGET/(T_HEIGHT_DEFAULT/CHUNK_SIZE);
        if(budget<1)budget=1;
    }
    int spent=0;
    // H.4: a column the Classic generator makes is charged by measured time, not
    // chunks -- GEN_FRAME_BUDGET_MS of generation a frame,
    // always at least one column -- so a jump into unexplored land takes a few more
    // frames instead of one long one. Saved and bundled columns keep the chunk budget.
    double genMs=0; int genCols=0;
    if(budget>nstale)budget=nstale;
    bool evictSaveFailed=false;
    int landed=0;
    for(int i=0,taken=0;i<nstale&&taken<budget&&
                        (!byBands||spent<BULK_RELOAD_CHUNK_BUDGET);i++){
        // OPT.F12: out of time. The 3x3 around the player always lands (collision reads
        // it), and so does one column a frame, so a slow device still makes progress.
        if(stale[i].d2>2&&landed>0&&Terrain::streamFrameMs>0&&
           eden_platform_now_ms()-passStart>=Terrain::streamFrameMs){
            g_stream_time_cuts++;
            break;
        }
        if(world->fm->columnWillGenerate(stale[i].cx,stale[i].cz)){
            if(genCols>0&&genMs>=GEN_FRAME_BUDGET_MS)continue;
            double g0=eden_platform_now_ms();
            if(!terrain->landColumn(stale[i].cx,stale[i].cz,evictSaveFailed))continue;
            genMs+=eden_platform_now_ms()-g0;
            genCols++;
            landed++;
            win.resident[stale[i].cx-win.ox][stale[i].cz-win.oz]=true;
            continue;
        }
        if(!terrain->landColumn(stale[i].cx,stale[i].cz,evictSaveFailed))continue;
        win.resident[stale[i].cx-win.ox][stale[i].cz-win.oz]=true;
        if(byBands){
            int occupied=0;
            for(int cy=0;cy<CHUNKS_PER_COLUMN;cy++){
                TerrainChunk* c=chunkTablec[threeToOne(stale[i].cx,cy,stale[i].cz)];
                if(!c||!c->typesEmpty)occupied++;
            }
            spent+=occupied>0?occupied:1;
        }
        taken++;
        landed++;
    }
}

// B.5b-1a ring streaming: every frame lands the nearest stale columns under RING_COLUMN_BUDGET, so the window
// keeps up with a walk. The bulk path above is left for jumps (teleport, console tp, ice faster than the
// budget), and warps stay synchronous.
static void ringSlice(ResidentWindow& win){
    bool evictSaveFailed=false;   // QA.5: one failed evict-save a frame, then dirty occupants wait
    int taken=0;
    for(const StaleColumn& c:staleNearestFirst(win)){
        if(taken>=RING_COLUMN_BUDGET)break;
        if(!World::getWorld->terrain->landColumn(c.cx,c.cz,evictSaveFailed))continue;
        win.resident[c.cx-win.ox][c.cz-win.oz]=true;
        g_ring_columns_landed++;
        taken++;
    }
}

// B.5b-1a: the outer ring is data-only (columnMeshable), so nothing on it may be drawn: a
// trailing column that was inner last crossing still holds its mesh. Drop what is there and
// leave the chunk dirty, so that when a shift back makes it inner again it is meshed rather
// than left as a hole. (Belt and braces:
// a column only turns inner again when the column beyond it re-lands, and that addChunk
// dirties it too -- the walk gate passes with this redirty removed.) Idempotent and cheap
// (68 columns of pointer tests) once the ring is clean.
static void dropOuterRingMeshes(const ResidentWindow& win){
    const int last=CHUNKS_PER_SIDE-1;
    for(int x=0;x<=last;x++){
        for(int z=0;z<=last;z+=(x==0||x==last)?1:last){
            for(int cy=0;cy<CHUNKS_PER_COLUMN;cy++){
                const int n=threeToOne(x+win.ox,cy,z+win.oz);
                TerrainChunk* c=chunkTablec[n];
                if(!c||!c->holdsGeometry())continue;
                c->dropGeometry();
                redirtyChunk(n);
            }
        }
    }
}

// The dirty columns the mesh pass may mesh, nearest to the player first. cx,cz are the toroidal slot; d2 is
// measured from its window position. Valid until the next call.
static std::span<const StaleColumn> dirtyNearestFirst(const ResidentWindow& win){
    static StaleColumn dirty[CHUNKS_PER_SIDE_MAX*CHUNKS_PER_SIDE_MAX];
    const Player* player=World::getWorld->player;
    const int pcx=player->pos.x/CHUNK_SIZE;
    const int pcz=player->pos.z/CHUNK_SIZE;
    int n=0;
    for(int x=0;x<CHUNKS_PER_SIDE;x++){
        for(int z=0;z<CHUNKS_PER_SIDE;z++){
            if(!columnsToUpdate[getColIndex(x,z)])continue;
            // The window is part-resident all the time (the ring; a bulk reload): a column whose
            // data or laterals have not landed would be meshed again when they do, and the outer
            // ring is never meshed (columnMeshable). Its dirty flags stay set until then.
            if(!columnMeshable(x,z,win))continue;
            const int cx=win.ox+windowIndex(x,win.ox);
            const int cz=win.oz+windowIndex(z,win.oz);
            dirty[n++]={x,z,(cx-pcx)*(cx-pcx)+(cz-pcz)*(cz-pcz)};
        }
    }
    qsort(dirty,n,sizeof(StaleColumn),compare_stale_column);
    return {dirty,(size_t)n};
}

// OPT.F1: every pass is budgeted -- a load's first frame, a bulk reload, the ring, a flight, a
// whole-window re-mesh (the day/night flip, paintSky, a Shadows change) and an edit alike. A
// whole window in one frame is 37-54 ms at radius 9 and ~140 at 16 on an M2, ~0.2-0.4 s at
// radius 9 on an Air 2. Two limits, both taken nearest column first so the ground near the
// player is never what waits: at most BULK_RELOAD_CHUNK_BUDGET counted chunks are picked, and
// meshPickedChunks stops once meshFrameMs has gone. An edit dirties a few chunks next to
// the player, so it still meshes in its own frame.
//
// Moves this frame's share of the dirty chunks to rebuildList; returns how many.
static int pickDirtyChunks(const ResidentWindow& win){
    const int all=CHUNKS_PER_SIDE*CHUNKS_PER_SIDE*CHUNKS_PER_COLUMN;
    const int frame_max=!Terrain::testUnbudgetedMesh&&BULK_RELOAD_CHUNK_BUDGET<all
                        ?BULK_RELOAD_CHUNK_BUDGET:all;
    // Stage R / R.2: what frame_max counts. An all-air chunk (typesEmpty) costs rebuild2() a
    // few instructions now, not a scan, so it no longer spends the budget: at 256z ~80% of a
    // reload's dirty chunks are air, and counting them made the mesh span 4x the 64z one for
    // the same terrain.
    int budgeted=0;
    int num=0;
    mesh_backlog=false;
    for(const StaleColumn& col:dirtyNearestFirst(win)){
        // Set if any chunk of this column had to be left dirty (the frame_max deferral below), so
        // the column flag survives to the next frame.
        bool column_deferred=false;
        for(int y=0;y<CHUNKS_PER_COLUMN;y++){
            const int n=threeToOne(col.cx,y,col.cz);
            if(!chunksToUpdate[n])continue;
            TerrainChunk* chunk=chunkTablec[n];
            const bool budgetFree=g_empty_shortcut&&chunk&&chunk->typesEmpty;
            if(!budgetFree&&budgeted>=frame_max){
                // Over budget: leave this one dirty for the next frame, but keep walking (R.2), so
                // the air chunks further on still clear this frame instead of each waiting behind a
                // non-empty one.
                mesh_backlog=true;
                column_deferred=true;
                continue;
            }
            if(!budgetFree)budgeted++;
            chunksToUpdate[n]=false;
            if(!chunk){
                printg("null chunk marked for updating??\n");
                continue;
            }
            chunk->idxn=n;
            rebuildList[num++]=chunk;
        }
        if(!column_deferred)
            columnsToUpdate[getColIndex(col.cx,col.cz)]=false;
    }
    if(budgeted>Terrain::meshPassWorst)Terrain::meshPassWorst=budgeted;
    return num;
}
// Rebuilds and uploads the picked chunks until the frame's time is up.
static void meshPickedChunks(int num,double passStart){
    const double meshStart=eden_platform_now_ms();
    double meshEnd=meshStart+Terrain::meshFrameMs;
    if(Terrain::streamFrameMs>0)   // OPT.F12: a frame that also saved or read columns has less left
        meshEnd=std::min(meshEnd,passStart+Terrain::streamFrameMs+PASS_MESH_AFTER_STREAM_MS);
    for(int i=0;i<num;i++){
        // OPT.F1: out of time. What is left is the far end of the list: dirty again, for the next
        // frame. The first chunk always meshes, so a slow device still makes progress.
        if(i>0&&Terrain::meshFrameMs>0&&!Terrain::testUnbudgetedMesh&&eden_platform_now_ms()>=meshEnd){
            for(int j=i;j<num;j++)redirtyChunk(rebuildList[j]->idxn);
            mesh_backlog=true;
            g_mesh_time_cuts++;
            break;
        }
        double _f3m0=f3_now();
        int _f3r=rebuildList[i]->rebuild2();
        rebuildList[i]->meshed=true;   // RD.7c
        { double _d=f3_now()-_f3m0;
          if(rebuildList[i]->n_vertices+rebuildList[i]->n_vertices2==0){g_f3.mesh_e_n++;g_f3.mesh_e_ms+=_d;}
          else{g_f3.mesh_ne_n++;g_f3.mesh_ne_ms+=_d;}
          if(g_f3.mesh_first<0)g_f3.mesh_first=g_f3.frames;
          g_f3.mesh_last=g_f3.frames; }
        if(_f3r==-1){
            printg("fail update on chunk: %d    bounds %d %d %d   rebuildCounter: %d\n",i,rebuildList[i]->pbounds[0],rebuildList[i]->pbounds[1],rebuildList[i]->pbounds[2],rebuildList[i]->rebuildCounter);
        }else{
            // Mesh-before-upload by construction: the VBO upload follows its own rebuild2().
            pass_begin(P_U_UPLOAD);
            { F3Scope _f3(&g_f3.up_ms); g_f3.up_n++;
            rebuildList[i]->prepareVBO(); }
            pass_end(P_U_UPLOAD);
        }
    }
}

// Sliced: the lightbox sweep is O(window volume) and was one unbudgeted ~20ms (64z) /
// ~80ms (256z) frame per teleport/warp -- the actual 256z bulk-reload spike (the chunk
// mesh budget was already height-scaled). calculateLightingSlice does a budgeted strip of
// columns per frame and returns TRUE only once the whole window is swept.
static void lightingSlice(){
    double _f3l0=f3_now();
    bool _f3ld=calculateLightingSlice();
    g_f3.lit_slice_ms+=f3_now()-_f3l0; g_f3.lit_slice_calls++;
    if(_f3ld){
        update_lighting=false;
        g_f3.lit_done_frame=(int)g_f3.frames;
    }
}

static void f3_frameEnd(bool loaded);   // end of this pass: the F3 event bookkeeping (was the upload pass's tail)
// The step order is load-bearing: save before stream, land before light, light before mesh, mesh before upload.
void Terrain::prepareAndLoadGeometry(){
    const double passStart=eden_platform_now_ms();   // the clock a bulk reload's frame shares (streamFrameMs)
    if(loaded){
        ResidentWindow win;
        scanWindow(win);
        followWindowShift(win);

        if(bulk_reload_active||windowJumped(win)){
            if(!bulk_reload_active)startBulkReload(win);
            if(bulk_reload_active)bulkReloadSlice(win,passStart);
        }else if(win.stale>0){
            ringSlice(win);
        }else if(ring_creatures_owed){
            // The window is whole: settle what the ring owes now that every column is resident.
            ring_creatures_owed=false;
            addMoreCreaturesIfNeeded();
        }

        // B.5b-1c: light per landed column. Every slot that changed occupant since its light was
        // computed -- a ring landing above -- has its 3x3 of slots re-lit, and the chunks whose light
        // changed are dirtied, so this has to run before the meshing pass below. Not while a full sweep is
        // owed or running (a bulk reload, a load, a warp): that sweep lights the whole window, and
        // whatever lands during it is caught here the frame after it finishes (Lighting.cpp).
        if(!update_lighting&&!bulk_reload_active){
            PassScope _passLight(P_U_LIGHT);
            light_syncLandedColumns();
            light_relightSlice();   // a bulk edit's lamps
        }

        dropOuterRingMeshes(win);
        meshPickedChunks(pickDirtyChunks(win),passStart);
    }
    if(update_lighting)lightingSlice();
    f3_frameEnd(loaded);
}
// F3: end-of-frame bookkeeping. An event is over once the window is resident, nothing is dirty,
// and the lighting sweep has returned TRUE. 1800-frame safety cap.
static void f3_frameEnd(bool loaded){
    if(!g_f3.active)return;
    g_f3.frames++;
    if(!loaded)return;
    if(bulk_reload_active||mesh_backlog||update_lighting){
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
		
}

