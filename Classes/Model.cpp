
///Modified PVRT Skinning/Bone mesh Example code.
// LG.7 (2026-10-27): the PowerVR SDK is gone. The models are CreatureModel (.edm, converted from the
// .pod art by port/tools/pod2edm.py) and the vector types are VecMath.h's, both bit-identical to the
// SDK's results (--creature-selftest).


#include <chrono>
#include <math.h>
#include <cmath>
#include <string.h>
#include <string>
#include "CreatureModel.h"
#include "Renderer.h"

#include "Model.h"
#include "ModScript.h"
#include "Util.h"
#include "Graphics.h"
#include "Terrain.h"
#include "Globals.h"
#include "Frustum.h"
#include "MpWorld.h"   // MP.5: MpWorld::active()


#include "Resources.h"
#include "TerrainGen2.h"
#include "SkyCycle.h"
#include "BlockTraits.h"   // K.2-1: per-type behaviour

#define START_LIFE 5
#define C_PI 3.14159f
#define DEFAULT_DAMAGE 5
#define DEFAULT_IDLE_START 3
#define DEFAULT_WALK 1
#define DEFAULT_JUMP 2
#define ROTATE_SPEED 1.14f
#define GREEN_WALK 1
#define GREEN_JUMP 2
#define GREEN_IDLE1 3
#define GREEN_IDLE2 4
#define GREEN_DAMAGE 5
#define GREEN_NONE 0

#define MOOF_WALK 1
#define MOOF_JUMP 2
#define MOOF_IDLE1 3
#define MOOF_IDLE2 4
#define MOOF_DAMAGE 5
#define MOOF_NONE 0

#define BATTY_NONE 0
#define BATTY_WALK 1
#define BATTY_JUMP 2
#define BATTY_IDLE1 3
#define BATTY_IDLE2 4
#define BATTY_DAMAGE 5

#define CHARGER_NONE 0
#define CHARGER_WALK 1
#define CHARGER_JUMP 2
#define CHARGER_IDLE1 3
#define CHARGER_IDLE2 4
#define CHARGER_DAMAGE 5

#define STALKER_NONE 0
#define STALKER_WALK 1
#define STALKER_JUMP 2
#define STALKER_IDLE1 3
#define STALKER_IDLE2 4
#define STALKER_DAMAGE 5

/*
 
 
 Stumpy's frames:
 Walk 1-80
 Jump  81-120
 Idle 1  121-240  
 Idle 2  241-300
 Damage  301-330
 
 Green guy's new frames:
 walk trans:  1-9
 walk 10-90
 jump 100-150
 idle_1 150-190
 idle_2 190-285
 Damage  310-340

 Charger frames:
 Movement:  1-40
 Jump:  40-80
 Idle:  81-121
 Take Damage:  121-141
 
 Stalker frames:
 Walk Cycle:  1-35
 Jump:  36-90
 Idle:  91-151
 Take Damage:152-182
 Attack:  183-233
 */

static int stalker_states[6][2]={
    [STALKER_WALK]={1,35},
    [STALKER_JUMP]={36,90},
    [STALKER_IDLE1]={91,151},
    [STALKER_IDLE2]={183,233},
    [STALKER_DAMAGE]={152,182},
    [STALKER_NONE]={91,91},
};

static int charger_states[6][2]={
    [CHARGER_WALK]={1,40},
    [CHARGER_JUMP]={40,80},
    [CHARGER_IDLE2]={81,218},
    [CHARGER_IDLE1]={81,218},
    [CHARGER_DAMAGE]={218,237},
    [CHARGER_NONE]={121,121},
};

static int nergle_states[6][2]={
    [GREEN_WALK]={11,90},
    [GREEN_JUMP]={91,140},
    [GREEN_IDLE2]={141,260},
    [GREEN_IDLE1]={261,300},
    [GREEN_DAMAGE]={300,325},
    [GREEN_NONE]={141,141},
};
static int stumpy_states[6][2]={
    [GREEN_WALK]={1,80},
    [GREEN_JUMP]={81,120},
    [GREEN_IDLE2]={121,240},
    [GREEN_IDLE1]={241,300},
    [GREEN_DAMAGE]={301,329},
    [GREEN_NONE]={240,240},
};
static int green_states[6][2]={
    [GREEN_WALK]={9,89},
    [GREEN_JUMP]={99,149},
    [GREEN_IDLE1]={149,189},
    [GREEN_IDLE2]={189,309},
    [GREEN_DAMAGE]={309,339},
    [GREEN_NONE]={150,150},
};

static int moof_states[6][2]={
    [MOOF_WALK]={248,293},
    [MOOF_JUMP]={0,40},
    [MOOF_IDLE1]={41,121},
    [MOOF_IDLE2]={122,247},
    [MOOF_DAMAGE]={0,40},
    [MOOF_NONE]={140,140},
};
static int batty_states[6][2]={
    [BATTY_NONE]={0,0},
    [BATTY_IDLE1]={0,40},  
    [BATTY_IDLE2]={0,40},  
    [BATTY_WALK]={0,40},  
    [BATTY_JUMP]={0,40},  
    
    [BATTY_DAMAGE]={40,59},
};
const CreatureDef kCreatureDefs[NUM_CREATURES]={
    [M_MOOF]   ={"moof",    "Moof.edm",    1.0f,  { 70, 70,255}, moof_states},
    [M_BATTY]  ={"batty",   "Batty.edm",   .64f,  {255, 70,255}, batty_states},
    [M_GREEN]  ={"green",   "Green.edm",   .8f,   {115,206, 74}, green_states},
    [M_NERGLE] ={"nergle",  "Nergle.edm",  .8f,   {255, 70,255}, nergle_states},
    [M_STUMPY] ={"stumpy",  "Stumpy.edm",  .64f,  {255,165,  0}, stumpy_states},
    [M_CHARGER]={"charger", "Charger.edm", .9f,   {235, 20,  0}, charger_states},
    [M_STALKER]={"stalker", "Stalker.edm", .7f,   {235, 20,  0}, stalker_states},
};
static int getFrame(int type,int state, int idx){
    if(type<0||type>=NUM_CREATURES)return 0;
    return kCreatureDefs[type].frames[state][idx];
}
    /*
     JUMP:  1-40
     IDLE BREATHE:  41-121
     IDLE LOOK:  122-247
     MOVE:  248-294
                
                Walk:  1-80
                Jump:  90-140
                Idle 1:  140-180
                Idle 2:  180-30
                Damage:  300-330*/
typedef struct _entity{
    float angle;
    float targetangle;
    Vec3f pos;
    Vec3f lpos;
    Vec3f vel;
    Vec3f acc;
    int model_type;
    int state;
    int idx;
    float life;
    float flash;
    float frame;
    float timer;
    int fireidx;
    bool onground;
    bool onIce;
    bool alive;
    bool touched;
    int color;
    bool inLiquid;
    bool onfire;
    bool justhit;
    bool update;
    bool insideView;
    bool excited;
    bool greeted;
    float runaway;
    float ragetimer;
    float blinktimer;
    Vec3f dest;
    int gotoDest;
   
    Polyhedra box;
    float knock;   // K.6-4b: seconds left of a script launch (h:setvel); >0 = the AI neither walks nor decides (runtime only)
    // h:walkto, a script's walk; while `walking` the AI is held off (runtime only)
    bool walking;
    Vec3f walkTo;
    float walkBest,walkStall;   // the closest it has been (horizontal), and for how long it has got no closer
    
}Entity;
#define nguys 300
// H.12: guys[nguys] is the placement ghost; guys[PLAYER_BODY] is the third-person player body.
// Both sit OUTSIDE every `i<nguys` loop, which is what keeps the body out of saving, AI updates,
// PointTestModels (the player cannot mine/paint/burn themself) and CountActiveCreatures. A future
// `i<=nguys` loop would start treating the body as a creature. Never pass it to setState
// (walkVoiceLast[] is sized nguys+1).
#define PLAYER_BODY (nguys+1)
// MP.5: the remote players' bodies, after the player body and under the same rules.
#define REMOTE_BODY(i) (nguys+2+(i))
static Entity guys[nguys+2+MAX_REMOTE_BODIES];
// K.6-4a: mod-script creature handles are (slot, generation) (docs/entities-and-creatures.md "Script handles").
// slotGen[i] moves on whenever slot i stops holding the same live creature: ResetModel (every reuse and every
// load), a death or pick-up, a removal, and `update` going true->false when its cell leaves the resident window.
// Never saved (rule 5: not in EntityData) and never reset, so a handle from an earlier world or slot use can't match.
static uint32_t slotGen[nguys];
static uint32_t spawnCount=0;
static int lastSpawnSlot=-1;
// What scripts hang on a creature (h:label, h:usable); it goes with the slot's generation, or with the pack that set it.
struct CreatureScript {
    std::string label,verb;
    const void* labelOwner;
    const void* useOwner;
};
static CreatureScript creatureScript[nguys];
static int creatureLabels=0;   // slots with a label: 0 = nothing to draw
static void setLabel(int i,const std::string& text,const void* owner){
    creatureLabels+=(int)!text.empty()-(int)!creatureScript[i].label.empty();
    creatureScript[i].label=text;
    creatureScript[i].labelOwner=owner;
}
static inline void slotChanged(int i){
    if(i<0||i>=nguys)return;
    slotGen[i]++;
    setLabel(i,std::string(),NULL);
    creatureScript[i].verb.clear();
    guys[i].walking=false;
}
// The live creature in slot i is going: tell the scripts, then retire its handles.
static void slotGone(int i,int why){
    if(i<0||i>=nguys)return;
    ModScript::noteGone(i,slotGen[i],why);
    slotChanged(i);
}
// K.6-4b: a script launch (h:setvel) lasts until the creature is down and slower than KNOCK_SETTLED blocks/s, or KNOCK_MAX s.
#define KNOCK_MAX 3.0f
#define KNOCK_SETTLED 0.5f
// h:walkto: it has arrived within WALK_ARRIVE (horizontal; and WALK_HEIGHT vertically, else it failed), and gives up
// after WALK_GIVE_UP s in which it got no WALK_PROGRESS closer.
#define WALK_ARRIVE 0.5f
#define WALK_HEIGHT 2.0f
#define WALK_PROGRESS 0.25f
#define WALK_GIVE_UP 2.0f
static Vector min[NUM_CREATURES];
static Vector max[NUM_CREATURES];

static Vec3f cmin[NUM_CREATURES];
static Vec3f cmax[NUM_CREATURES];
static Vec3f dmin[NUM_CREATURES];

static Vec3f dmax[NUM_CREATURES];
static Vec3f centers[NUM_CREATURES];

static float mradius[NUM_CREATURES];

static Polyhedra mpolys[NUM_CREATURES];

CreatureModel		models[NUM_CREATURES];

	// View and Projection Matrices
	Mat4f			m_mView;

	// Model transformation variables
	Mat4f			m_mTransform;
	
 

	// Vertex Buffer Object (VBO) handles (G.5b-5: renderer buffers) and each mesh's vertex layout
	R::Buf*	m_puiVbo[NUM_CREATURES];
	R::Buf*	m_puiIndexVbo[NUM_CREATURES];
	R::VertexFormat* m_meshFmt[NUM_CREATURES];

	// Array to lookup the textures for each material in the scene
	
inline Vec3f vpv(Vector v){
    return Vec3f(v.x,v.y,v.z);
}
inline Vec3f MakePVR(Vector v){
    return Vec3f(v.x,v.y,v.z);
}
	
Vector MakeVector2(Vec3f v2){
    Vector v;
    v.x=v2.x;
    v.y=v2.y;
    v.z=v2.z;
    return v;
    
}

Mat4f envView;
void setViewNow(){
	// G.5b-5: the renderer's modelview (what glGetFloatv(GL_MODELVIEW_MATRIX) answered)
	envView = Mat4f(R::mv().top().m).inverse().transpose();
    
}
void CalcEnvMap(vertexObject* vert){
 
    // pV, pN and pTC point to the XYZ, Normal and Texture Coordinate attributes of a single vertex.
    
     // Calculate the vector from Object Space Eye to the Vertex
        Vec3f _refFrameEye(World::getWorld->player->pos.x-World::getWorld->fm->chunkOffsetX*CHUNK_SIZE,
                              World::getWorld->player->pos.y+3*1.85f/10,
                              World::getWorld->player->pos.z-World::getWorld->fm->chunkOffsetZ*CHUNK_SIZE);
    Vec3f pV(vert->position[0]/4.0f,vert->position[1]/4.0f,vert->position[2]/4.0f);
    
        Vec3f viewVec = _refFrameEye - pV;
   
    viewVec.normalize();
        
    Vec3f pN(vert->normal[0],vert->normal[1],vert->normal[2]);
        // Reflect it
        float d = viewVec.dot(pN );
        Vec3f reflectedVec1 = pN * (2.f*d) - viewVec;
    
    
        
    Vec4f reflectedVec(reflectedVec1.x,reflectedVec1.y,reflectedVec1.z,1.0f);
        // Transform it to World Space
        reflectedVec=envView*reflectedVec;
    
        // Index into Sphere Map.  Optimization: this code takes the Reciprocal Square Root instead of the 1 / sqrt()
        float p = rsqrt(
                                reflectedVec.x * reflectedVec.x +
                                reflectedVec.y * reflectedVec.y +
                                (reflectedVec.z+1) * (reflectedVec.z+1) ) * .5f;
    vert->texs[0]= .5f + reflectedVec.x * p;
    vert->texs[1]= (.5f + reflectedVec.y * p)*ATLAS_TILES;   // Q.1 F18 (was *32)
    
   
    
        
    
    
}
static int nest_count;
extern Vector minTranDist;
 static float scale=1/16.0f;
static int renderlistc[nguys];
extern EntityData creatureData[MAX_CREATURES_SAVED_MAX];  //max-sized, live count is MAX_CREATURES_SAVED
EntityData inventory;
bool isFacingPlayer(int idx){
    int a=R2D(guys[idx].angle);
    int b=World::getWorld->player->yaw;
    
    a=(a+360+90+180)%360;
    b=(b+360)%360;
    if(a>b)
    {
        int t=a;
        a=b;
        b=t;
    }
    if(absf(a-b)>180){
        if(absf((a+360)-b)<45){
            return true;
        }
        
        
    }else if(absf(a-b)<45){
        return true;
    }
    return false;


    
}
void PlaySound(int idx,int sound){
    if(guys[idx].alive&&(guys[idx].insideView||sound==VO_WALKING)&&guys[idx].update){
        if((sound==VO_IDLE||sound==VO_STRETCHING)){
            if(guys[idx].model_type!=M_BATTY&&isFacingPlayer(idx))
           Resources::getResources->voSound(sound,guys[idx].model_type,MakeVector2(guys[idx].pos));
        }
        else
           Resources::getResources->voSound(sound,guys[idx].model_type,MakeVector2(guys[idx].pos));
    }
        
}
void SaveModels(){
    int slot=0;
    for(int i=0;i<nguys;i++){
         if(slot>=MAX_CREATURES_SAVED)break;
        if(guys[i].alive&&guys[i].touched){
            creatureData[slot].type=guys[i].model_type;
            creatureData[slot].color=guys[i].color;
            creatureData[slot].pos=MakeVector(guys[i].pos.x,guys[i].pos.y,guys[i].pos.z);
            creatureData[slot].vel=MakeVector(guys[i].vel.x,guys[i].vel.y,guys[i].vel.z);
            creatureData[slot].angle=guys[i].angle;
            creatureData[slot].touched=1;
            slot++;
        }
    }
    for(int i=0;i<nguys;i++){
        if(slot>=MAX_CREATURES_SAVED)break;
        if(guys[i].alive&&!guys[i].touched){
            creatureData[slot].type=guys[i].model_type;
            creatureData[slot].color=guys[i].color;
            creatureData[slot].pos=MakeVector(guys[i].pos.x,guys[i].pos.y,guys[i].pos.z);
            creatureData[slot].vel=MakeVector(guys[i].vel.x,guys[i].vel.y,guys[i].vel.z);
            creatureData[slot].angle=guys[i].angle;
             creatureData[slot].touched=0;
            slot++;
        }
            
    }
    while(slot<MAX_CREATURES_SAVED){
        creatureData[slot].type=-1;
        slot++;
    }
    
}

static bool slotLive(int i);
void ResetModel(int i){
    if(slotLive(i))slotGone(i,ModScript::GONE_UNLOADED);   // LoadModels2 again in a world that is open
    else slotChanged(i);
    guys[i].model_type=-1;
    guys[i].angle=0;
    guys[i].pos=Vec3f(0,0,0);    
    guys[i].alive=true;
    guys[i].color=0;    
    guys[i].timer=0;
    guys[i].flash=0;
    guys[i].idx=i;
    guys[i].touched=false;
    guys[i].life=START_LIFE;
    guys[i].alive=true;
    guys[i].update=true;
    guys[i].state=0;
    guys[i].greeted=false;
    guys[i].excited=false;
    guys[i].blinktimer=1;
    guys[i].justhit=false;
    guys[i].ragetimer=0;
    guys[i].runaway=0;
    if(i==nguys)
        guys[i].blinktimer=0;
    guys[i].gotoDest=0;
    guys[i].vel=Vec3f(0,0,0);
    guys[i].acc=Vec3f(0,0,0);
    guys[i].onground=guys[i].onIce=0;
    guys[i].onfire=false;
    guys[i].knock=0;
    guys[i].walking=false;
}
// EFF.13: the one test for a slot a new creature may take. A dead slot is always free; a live one only if nothing has
// marked it (touched) and it is outside the window.
static bool slotFree(int i){
    return !guys[i].alive||(!guys[i].touched&&(guys[i].model_type==-1||!guys[i].update));
}
static int findFreeSlot(){
    for(int i=0;i<nguys;i++)
        if(slotFree(i))return i;
    return -1;
}
static bool inWindow(const Entity& e){
    const float adjx=e.pos.x-World::getWorld->fm->chunkOffsetX*CHUNK_SIZE;
    const float adjz=e.pos.z-World::getWorld->fm->chunkOffsetZ*CHUNK_SIZE;
    return adjx>=0&&adjx<T_SIZE&&adjz>=0&&adjz<T_SIZE;
}
// Web port dev console (row F5): spawns a creature at an EXACT position, bypassing
// addMoreCreaturesIfNeeded's randomized ground-search and biome-based type selection below (the
// caller already knows the position is valid — e.g. the player's own feet). Reuses the same
// slot-scavenging condition and the same post-ResetModel fields (targetangle/model_type/frame)
// the ambient spawner sets; ResetModel itself already covers alive/update/touched/idx/life/
// color/vel/acc/onground, so this only sets what ResetModel leaves as a sentinel (-1) or a
// default (0) that the ambient spawner also overrides.
bool SpawnCreatureAt(int type,Vector pos){
    if(type<0||type>=NUM_CREATURES)return false;
    const int gc=findFreeSlot();
    if(gc<0)return false;
    ResetModel(gc);
    guys[gc].pos=Vec3f(pos.x,pos.y,pos.z);
    guys[gc].targetangle=randf(3.14f*2);
    guys[gc].model_type=type;
    guys[gc].timer=1;
    guys[gc].frame=getFrame(type,0,0);
    lastSpawnSlot=gc;
    spawnCount++;
    return true;
}
// Web port dev console (row F5): a read-only count for the console's "world stats" command.
// Same liveness test addMoreCreaturesIfNeeded's own totalactive scan uses (model_type!=-1 and
// either actively updating or a nearby touched/saved one), just exposed instead of file-local.
// K.6-4a: what a script handle reads (Model.h). A live creature is a slot with a model that is alive and updating.
static bool slotLive(int i){
    return i>=0&&i<nguys&&guys[i].alive&&guys[i].update&&guys[i].model_type>=0&&guys[i].model_type<NUM_CREATURES;
}
int CreatureSlots(){ return nguys; }
uint32_t CreatureGen(int slot){ return slot>=0&&slot<nguys?slotGen[slot]:0; }
bool CreatureHandleLive(int slot,uint32_t gen){
    if(slot<0||slot>=nguys||slotGen[slot]!=gen)return false;
    if(slotLive(slot))return true;
    slotChanged(slot);   // a transition no hook saw: the handle is gone for good, even if the slot comes back
    return false;
}
bool CreatureRead(int slot,int* type,Vector* pos){
    if(!slotLive(slot))return false;
    if(type)*type=guys[slot].model_type;
    if(pos)*pos=MakeVector(guys[slot].pos.x,guys[slot].pos.y,guys[slot].pos.z);
    return true;
}
bool CreatureMotionRead(int slot,CreatureMotion* m){
    if(slot<0||slot>=nguys||guys[slot].model_type<0)return false;
    const Entity& e=guys[slot];
    *m={MakeVector(e.pos.x,e.pos.y,e.pos.z),MakeVector(e.vel.x,e.vel.y,e.vel.z),
        e.angle,e.targetangle,e.frame,e.timer,e.runaway,e.ragetimer,e.blinktimer,e.life,e.flash,e.knock,
        e.state,e.gotoDest,
        e.alive,e.update,e.insideView,e.onground,e.onIce,e.inLiquid,e.onfire,e.justhit,e.greeted,e.state==DEFAULT_WALK,e.state==DEFAULT_JUMP};
    return true;
}
bool RemoveCreature(int slot){
    if(!slotLive(slot))return false;
    guys[slot].alive=false;   // as killCreature, without its sound and puff; not saved (SaveModels skips the dead)
    slotGone(slot,ModScript::GONE_REMOVED);
    return true;
}
void setState(int idx,int state);
bool CreatureVel(int slot,Vector* vel){
    if(!slotLive(slot))return false;
    if(vel)*vel=MakeVector(guys[slot].vel.x,guys[slot].vel.y,guys[slot].vel.z);
    return true;
}
// K.6-4b: a script teleport. The caller has checked the cell is loaded and not solid; this checks the AI's own window
// (UpdateModels' test), so a creature moved here still updates next frame. It lands as from a spawn: still, airborne.
int CreatureSetPos(int slot,Vector pos){
    if(!slotLive(slot))return 1;
    const float adjx=pos.x-World::getWorld->fm->chunkOffsetX*CHUNK_SIZE;
    const float adjz=pos.z-World::getWorld->fm->chunkOffsetZ*CHUNK_SIZE;
    if(!(adjx>0&&adjx<T_SIZE&&adjz>0&&adjz<T_SIZE&&pos.y>=0&&pos.y<T_HEIGHT))return 2;
    Entity& e=guys[slot];
    e.pos=e.lpos=Vec3f(pos.x,pos.y,pos.z);
    e.vel=Vec3f(0,0,0);
    e.onground=e.onIce=false;
    e.knock=0;
    e.gotoDest=0;
    e.walking=false;
    return 0;
}
// K.6-4b: a script launch, the way HitModel knocks a creature back: the velocity is set once and then gravity, friction,
// liquid and collisions integrate it while the AI holds off (Entity::knock). The caller has refused non-finite values;
// the length is clamped to CREATURE_SPEED_MAX so no Move sub-step passes 0.4 blocks at the 1/20 s etime cap.
bool CreatureSetVel(int slot,Vector vel){
    if(!slotLive(slot))return false;
    Entity& e=guys[slot];
    const float len=sqrtf(vel.x*vel.x+vel.y*vel.y+vel.z*vel.z);
    const float k=len>CREATURE_SPEED_MAX?CREATURE_SPEED_MAX/len:1.0f;
    e.vel=Vec3f(vel.x*k,vel.y*k,vel.z*k);
    e.onground=false;   // Move runs this frame even out of view
    e.knock=KNOCK_MAX;
    e.gotoDest=0;
    e.walking=false;
    if(e.state==DEFAULT_WALK||e.state==DEFAULT_JUMP)setState(slot,DEFAULT_IDLE_START);
    return true;
}
bool CreatureKnocked(int slot){ return slotLive(slot)&&guys[slot].knock>0; }
// A scripted walk ends: on the spot, idle, and the AI decides again when that has played.
static void endWalk(int i){
    Entity& e=guys[i];
    e.walking=false;
    e.vel.x=e.vel.z=0;
    e.targetangle=e.angle;
    e.timer=1;
    if(e.state!=DEFAULT_DAMAGE)setState(i,DEFAULT_IDLE_START);
}
bool CreatureWalkTo(int slot,Vector to){
    if(!slotLive(slot))return false;
    Entity& e=guys[slot];
    e.walking=true;
    e.walkTo=Vec3f(to.x,to.y,to.z);
    e.walkBest=hypotf(to.x-e.pos.x,to.z-e.pos.z);
    e.walkStall=0;
    e.knock=0;
    e.gotoDest=0;
    e.justhit=false;
    e.runaway=e.ragetimer=0;
    return true;
}
bool CreatureStop(int slot){
    if(!slotLive(slot))return false;
    if(guys[slot].walking)endWalk(slot);
    return true;
}
bool CreatureWalking(int slot){ return slotLive(slot)&&guys[slot].walking; }
// One tick of h:walkto, after the animation: head straight for the point (Move walks, and hops a step, as for the AI).
static void walkCreature(int i,float etime,bool endCycle){
    Entity& e=guys[i];
    e.justhit=false;
    e.runaway=e.ragetimer=0;
    e.gotoDest=0;
    if(e.state==DEFAULT_DAMAGE&&!endCycle)return;   // a hit's flinch plays out first
    const float dx=e.pos.x-e.walkTo.x,dz=e.pos.z-e.walkTo.z,d=hypotf(dx,dz);
    bool ok=false;
    if(d<=WALK_ARRIVE){
        ok=fabsf(e.pos.y-e.walkTo.y)<=WALK_HEIGHT;
    }else{
        if(d<e.walkBest-WALK_PROGRESS){ e.walkBest=d; e.walkStall=0; }
        else e.walkStall+=etime;
        if(e.walkStall<WALK_GIVE_UP){
            e.targetangle=atan2(dz,dx)+M_PI_2;
            if(e.state!=DEFAULT_JUMP||endCycle)setState(i,DEFAULT_WALK);
            if(e.model_type==M_MOOF&&e.onground&&endCycle)e.vel.y=6.0f;
            return;
        }
    }
    endWalk(i);
    ModScript::noteArrived(i,slotGen[i],ok);
}
int CreatureColour(int slot){ return slotLive(slot)?guys[slot].color:0; }
void CreatureSetLabel(int slot,const std::string& text,const void* owner){
    if(slotLive(slot))setLabel(slot,text,owner);
}
void CreatureSetUsable(int slot,const std::string& verb,const void* owner){
    if(!slotLive(slot))return;
    creatureScript[slot].verb=verb;
    creatureScript[slot].useOwner=owner;
}
const char* CreatureUseVerb(int slot){
    return slotLive(slot)&&!creatureScript[slot].verb.empty()?creatureScript[slot].verb.c_str():NULL;
}
const char* CreatureLabel(int slot){
    return slotLive(slot)&&!creatureScript[slot].label.empty()?creatureScript[slot].label.c_str():NULL;
}
int CreatureLabelCount(){ return creatureLabels; }
void CreatureForgetScript(const void* owner){
    for(int i=0;i<nguys;i++){
        CreatureScript& s=creatureScript[i];
        if(s.labelOwner==owner)setLabel(i,std::string(),NULL);
        if(s.useOwner==owner)s.verb.clear();
    }
}
bool CreatureBounds(int slot,Vector* lo,Vector* hi){
    if(!slotLive(slot))return false;
    const Entity& e=guys[slot];
    const float r=mradius[e.model_type];
    if(lo)*lo=MakeVector(e.pos.x-r,e.pos.y+dmin[e.model_type].y,e.pos.z-r);
    if(hi)*hi=MakeVector(e.pos.x+r,e.pos.y+dmax[e.model_type].y,e.pos.z+r);
    return true;
}
uint32_t CreatureSpawns(int* lastSlot){
    if(lastSlot)*lastSlot=lastSpawnSlot;
    return spawnCount;
}
bool CreatureSlotFree(){ return findFreeSlot()>=0; }
int CountActiveCreatures(){
    int n=0;
    for(int i=0;i<nguys;i++){
        if(guys[i].model_type!=-1&&guys[i].update&&guys[i].alive)n++;   // alive: SpawnCreatureAt reuses a dead-but-updating slot, which made a spawn count 0 (Linux CI flake)
    }
    return n;
}
void addMoreCreaturesIfNeeded(){
    if(MpWorld::active())return;   // FIX.8: a session has no creatures (MP.13): none at load, none as it streams
    int totalactive=0;
    int gc=0;
    int nTouched=0;
    for(int i=0;i<nguys;i++){
        Entity& e=guys[i];
        if(e.model_type==-1)continue;
        if(!e.alive){   // EFF.13: the dead count toward the 15 until their spot unloads, then are forgotten
            if(inWindow(e))totalactive++;
            else e.model_type=-1;
        }else if(e.update||(e.touched&&nTouched<150)){
            if(!e.touched)totalactive++;
            else{
                nTouched++;
                if(inWindow(e)){
                    totalactive++;
                    e.update=true;
                }
            }
        }
    }
    int oobTries=0;   // H.4: 20 random columns with no ground retried the SAME slot forever (a void world hung its load)
    while(totalactive<15&&gc<nguys){
        const bool countedDead=!guys[gc].alive&&guys[gc].model_type!=-1;   // EFF.13: still holds its place in the 15
        if(!slotFree(gc)||countedDead){
            gc++;
            continue;
        }
        ResetModel(gc);
        
        guys[gc].targetangle=randf(3.14f*2);
        
        int ly=-1;
        for(int i=0;i<20;i++){
        guys[gc].pos=Vec3f((int)(arc4random()%T_SIZE)+World::getWorld->fm->chunkOffsetX*CHUNK_SIZE,T_HEIGHT-15,(int)(arc4random()%T_SIZE)+World::getWorld->fm->chunkOffsetZ*CHUNK_SIZE);   // QA.2 (A2-05): int, or a negative offset wraps the uint32 sum
            for(int y=T_HEIGHT-1;y>0;y--){
                int t=getLandc2(guys[gc].pos.x,guys[gc].pos.z,y);
                if(t>0){
                    if(((blockinfo[t]&IS_LIQUID))  ||  t==TYPE_LEAVES){
                        ly=-1;
                        break;
                        
                    }else{
                        ly=y;
                        goto escapenest;
                    }
                    
                }
            }
        }
    escapenest:
        if(ly==-1){
            printg("oob model gen\n");
            if(++oobTries>=40)break;
            continue;
        }
        guys[gc].pos.y=ly+2;
         guys[gc].color=0;
       
        if(World::getWorld->terrain->tgen->LEVEL_SEED==DEFAULT_LEVEL_SEED){
            
            int ppx=guys[gc].pos.x-4096*CHUNK_SIZE+GSIZE/2;
            int ppz=guys[gc].pos.z-4096*CHUNK_SIZE+GSIZE/2;
            ppx=ppx/(GSIZE/4);
            ppz=ppz/(GSIZE/4);
            if(ppx>4)ppx=4;
            if(ppz>4)ppz=4;
            if(ppx<0)ppx=0;
            if(ppz<0)ppz=0;
            if(ppx==0&&ppz==0){
                guys[gc].model_type=M_MOOF;
                guys[gc].color=COLOR_BWG1;
            }else if(ppx==0&&(ppz==2||ppz==1)){
                if(arc4random()%2==0)
                guys[gc].color=COLOR_ORANGE1+arc4random()%2;
                 guys[gc].model_type=arc4random()%(NUM_CREATURES);
            }
            else if(ppx==0&&ppz==3){
               
                guys[gc].color=COLOR_PINK1+arc4random()%2;
                 guys[gc].model_type=arc4random()%(NUM_CREATURES);
            }else if(ppx==3&&ppz!=0){
                do{
                 guys[gc].model_type=arc4random()%(NUM_CREATURES);
                }while(guys[gc].model_type!=M_STALKER&&guys[gc].model_type!=M_CHARGER);
            }else
            {
                 guys[gc].model_type=arc4random()%(NUM_CREATURES);
            }
            
        }else guys[gc].model_type=arc4random()%(NUM_CREATURES);

        guys[gc].state=0;
        guys[gc].touched=false;
       
        guys[gc].life=START_LIFE;
        guys[gc].timer=1;
        guys[gc].frame=getFrame(guys[gc].model_type,guys[gc].state,0);
        totalactive++;
        guys[gc].update=true;
        
        gc++;
    }
}
// QA.2 (A3-02): a creature record with a NaN/huge pos, vel or angle reaches `(int)` casts in CheckCollision.
static bool creatureFinite(const EntityData& e){
    const float v[7]={e.pos.x,e.pos.y,e.pos.z,e.vel.x,e.vel.y,e.vel.z,e.angle};
    for(int i=0;i<7;i++)if(!std::isfinite(v[i])||fabsf(v[i])>10000000.0f)return false;
    return true;
}
void LoadModels2(){
    int gc=0;
    int totalactive=0;
    for(int i=0;i<nguys;i++){
        ResetModel(i);
        guys[i].update=false;
        guys[i].alive=false;
        guys[i].model_type=-1;
    }
    guys[nguys].model_type=-1;
    guys[PLAYER_BODY].model_type=-1;   // H.12
    for(int i=0;i<MAX_REMOTE_BODIES;i++)guys[REMOTE_BODY(i)].model_type=-1;   // MP.5
    for(int i=0;i<MAX_CREATURES_SAVED;i++){
        if( creatureData[i].type>-1&&creatureData[i].type<NUM_CREATURES&&creatureData[i].color>=0&&creatureData[i].color<256&&creatureFinite(creatureData[i])){
            
            ResetModel(gc);
            
            guys[gc].model_type=creatureData[i].type;
            guys[gc].pos=vpv(creatureData[i].pos);
            guys[gc].vel=vpv(creatureData[i].vel);
            guys[gc].color=creatureData[i].color;
            guys[gc].angle=creatureData[i].angle;
            guys[gc].targetangle=creatureData[i].angle;
            if(creatureData[i].touched==1)
                guys[gc].touched=true;
            else 
                guys[gc].touched=false;
            guys[gc].life=START_LIFE;
            
            float adjx=creatureData[i].pos.x-World::getWorld->fm->chunkOffsetX*CHUNK_SIZE;
            float adjz=creatureData[i].pos.z-World::getWorld->fm->chunkOffsetZ*CHUNK_SIZE;
            if(adjx>0&&adjx<T_SIZE&&adjz>0&&adjz<T_SIZE ){
                
               
                totalactive++;
                 guys[gc].update=true;
            }else {
                guys[gc].update=false;
            }
            
            gc++;
            
            
            if(gc==nguys)break;
        }
        
    }
    for(int i=gc;i<nguys;i++){
        guys[i].update=false;
    }
    addMoreCreaturesIfNeeded();
    while(totalactive<40&&gc<nguys){
        if(guys[gc].update){
            totalactive++;
        }else if(!guys[gc].touched){
            ResetModel(gc);
            guys[gc].alive=false;
            guys[gc].update=false;
        }
        gc++;
    }
   
}

// H.11 Experiments toggle ("creature_walk_voices", Settings.cpp), off by default. One VO_WALKING
// per creature per CREATURE_WALK_VOICE_GAP seconds on the transition into DEFAULT_WALK. PlaySound does not
// require the creature to be on screen for VO_WALKING (voSound's 12-block range is the gate), so a
// creature just behind or beside you is heard.
bool CREATURE_WALK_VOICES=false;
#define CREATURE_WALK_VOICE_GAP 8.0
static double walkVoiceLast[nguys+1];
static double walkVoiceNow(){
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
void setState(int idx,int state){
    if(guys[idx].state!=state){
        if(CREATURE_WALK_VOICES&&state==DEFAULT_WALK&&guys[idx].model_type!=M_BATTY){
            double now=walkVoiceNow();
            if(now-walkVoiceLast[idx]>CREATURE_WALK_VOICE_GAP){
                walkVoiceLast[idx]=now;
                PlaySound(idx,VO_WALKING);
            }
        }
        if(state==DEFAULT_WALK&&(guys[idx].model_type==M_GREEN||guys[idx].model_type==M_NERGLE)){
            guys[idx].frame=0;
        }else
        guys[idx].frame=getFrame(guys[idx].model_type,state,0);
        guys[idx].state=state;
    }
    
}
int PointTestModels(float x,float y,float z){
    if(!CREATURES_ON)return -1;   // FIX.8: creatures off (always so in a session) are never drawn, so never picked
    for(int i=0;i<nguys;i++){
        if(!guys[i].alive||!guys[i].update)continue;
        Entity* e=&guys[i];
        float ax=e->pos.x-x;
        float az=e->pos.z-z;
        float bot=e->pos.y+dmin[e->model_type].y;
        float top=e->pos.y+dmax[e->model_type].y;
        if(ax*ax+az*az<=mradius[e->model_type]*mradius[e->model_type]&&y>=bot&&y<=top)
            return i;
    }
    return -1;
}
void ExplodeModels(Vector p,int color){
    if(!CREATURES_ON)return;   // FIX.8: as PointTestModels, a blast never reaches a creature nobody sees
    for(int i=0;i<nguys;i++){
        if(!guys[i].alive||!guys[i].update)continue;
        Entity* e=&guys[i];
        Vec3f pos=Vec3f(p);
        pos=(e->pos+centers[e->model_type])-pos;
        if(pos.lenSqr()<EXPLOSION_RADIUS*EXPLOSION_RADIUS){
            if(color==0){
                float hit_force=(EXPLOSION_RADIUS*EXPLOSION_RADIUS)-pos.lenSqr();
                pos=pos.normalize();
                e->state=0;
                setState(e->idx,DEFAULT_DAMAGE);
                e->life--;
                if(e->life<=0){
                    killCreature(e->idx);
                }else
                    PlaySound(e->idx,VO_HIT);
                
                
                e->vel+=hit_force*pos;
                
                e->vel.y+=6;
                e->flash=1.0f;
            }else{
                ColorModel(e->idx,color);
            }
           
        }
        
    }
    Player* e=World::getWorld->player;
    Vec3f player_pos=MakePVR(World::getWorld->player->pos);
    Vec3f pos=Vec3f(p);
    pos=player_pos-p;
    extern Vector colorTable[256];
    if(pos.lenSqr()<EXPLOSION_RADIUS*EXPLOSION_RADIUS){
        if(color!=0){
            World::getWorld->hud->flash=.3f;
            World::getWorld->hud->flashcolor=colorTable[color];
            
         
        }else{
            
            
            float hit_force=((EXPLOSION_RADIUS*EXPLOSION_RADIUS)-pos.lenSqr())*.85f;
            if(trait_info(getLandc2(p.x,p.z,p.y))&IS_BLOCKTNT){
                hit_force/=3.0f;
            }
            pos=pos.normalize();
            
            pos*=hit_force;
            Vector vel=e->vel;
            vel.x+=pos.x;
            vel.y+=pos.y+6;
            vel.z+=pos.z;
            e->vel=vel;
            Resources::getResources->playSound(S_HIT);
            if(World::getWorld->player->life>.5f)
                World::getWorld->player->takeDamage(.38f,DEATH_TNT);
            else
                World::getWorld->player->takeDamage(.05f,DEATH_TNT);
       
        }
    }

    
}
void UpdateBoxes(Entity* e);
extern Polyhedra testbox;
// A door a creature walks through. In a session every door is a wall to it.
static bool doorOpenAt(int x,int z,int y,int type){
    return type>0&&(blockinfo[type]&IS_DOOR)&&!MpWorld::active()&&World::getWorld->terrain->doorIsOpen(x,z,y);
}
bool CreatureTouches(float x0,float x1,float z0,float z1,float y0,float y1){
    if(!CREATURES_ON)return false;
    const float e=.02f;   // standing against it does not count
    const Polyhedra box=makeBox(x0+e,x1-e,z1-e,z0+e,y0+e,y1-e);
    for(int i=0;i<nguys;i++){
        if(!slotLive(i))continue;
        UpdateBoxes(&guys[i]);
        if(collidePolyhedra(guys[i].box,box))return true;
    }
    return false;
}
bool CheckCollision(Entity* e){
    nest_count++;
    if(nest_count>10)return false;
    if(e->model_type<0||e->model_type>NUM_CREATURES)return false;
   float mrad=mradius[e->model_type];
    float bot=e->pos.y-mrad+centers[e->model_type].y;
	float top=e->pos.y+mrad+centers[e->model_type].y;
	float left=e->pos.x-mrad;
	float right=e->pos.x+mrad;
	float front=e->pos.z-mrad;
	float back=e->pos.z+mrad;
    
    UpdateBoxes(e);
    
    // EFF.14: testbox stays where Noclip was switched on (noclip never calls vertc), so it is nobody there.
    const bool playerSolid=fly_get_state()!=2;
    if(playerSolid&&e->ragetimer>0){
    
        if(collidePolyhedra(e->box,testbox)){
            
            e->ragetimer=0;
        
            Player* ep=World::getWorld->player;
            Vec3f player_pos=MakePVR(World::getWorld->player->pos);
            Vec3f pos=player_pos-e->pos;
            
                float hit_force=(EXPLOSION_RADIUS*EXPLOSION_RADIUS)/6;
                pos=pos.normalize();
                
                pos*=hit_force;
                Vector vel=ep->vel;
                vel.x+=pos.x;
                vel.y+=pos.y+4;
                vel.z+=pos.z;
                ep->vel=vel;
                if(e->model_type==M_CHARGER||e->model_type==M_STALKER)
                ep->takeDamage(.33333333f,DEATH_CREATURE);
                else
                ep->takeDamage(.5f,DEATH_CREATURE);
            
                ep->flash=0.6f;
                Resources::getResources->playSound(S_HIT);
            
        }
       
    }
    
    
    Vector minminTranDist=MakeVector(0,0,0);
    int collided=0;
    for(int x=(int)left;x<=(int)right;x++){
        for(int z=(int)front;z<=(int)back;z++){
            for(int y=(int)bot;y<=(int)top;y++){
                int type=getLandc2(x,z,y);
                if(type<=0)continue;
                if(type==TYPE_FLOWER||doorOpenAt(x,z,y,type))continue;
                if(collidePolyhedra(e->box,blockShape(type,x,x+1,z+1,z,y,y+1))){
                    if(blockinfo[type]&IS_WATER){
                        e->inLiquid=true;
                        continue;
                    }
                    if(v_length2(minTranDist)>v_length2(minminTranDist)){
                        collided=type;
                        minminTranDist=minTranDist;
                    }            
                    
                    
                }
            }
        }
    }
    if(!collided){
       
    if(playerSolid&&collidePolyhedra(e->box,testbox)){
       
        if(v_length2(minTranDist)>v_length2(minminTranDist)){
           
            
            collided=999999;
            minminTranDist=minTranDist;
        }            
        
        
    }
    }
    
    if(collided){        
        
        if(minminTranDist.y>0){
            if(trait_slippery(collided)){   // K.2-1
                e->onIce=true;
            }
        }
        
        Vec3f vtran(minminTranDist.x,minminTranDist.y,minminTranDist.z);
        
        e->pos+=vtran;     
        Vec3f normal=vtran.normalized();
     
        float n=e->vel.dot(normal);
        
        if(collided<256&&blockinfo[collided]&IS_LAVA){   // 999999 = the box-collision sentinel (UBSan: blockinfo[999999])
            n*=1.8;
            if(e->state!=DEFAULT_DAMAGE){
                e->state=0;
                setState(e->idx,DEFAULT_DAMAGE);
                e->life--;
                if(e->life<=0){        
                    killCreature(e->idx);
                } else
                     PlaySound(e->idx,VO_HIT);        
            e->flash=1.0f;
            }
            if(minminTranDist.y>0){
                if(n>-10&&n<0)n=-5;
            }
        }
        if(trait_bouncy(collided)){   // K.2-1
            n*=2;
            
            if(minminTranDist.y>0){
                
                if(n>-12&&n<0)n=-6;
            }
        }
        
        Vec3f vel2=normal*n;
        
        e->vel=e->vel-vel2;
        
        if(minminTranDist.y>0&&(e->vel.y<=0||(collided>=TYPE_STONE_RAMP1&&collided<=TYPE_ICE_RAMP4))){
            
            if(collided>=TYPE_STONE_RAMP1&&collided<=TYPE_ICE_RAMP4){
                if(absf(e->lpos.y-e->pos.y)<.1||(collided<TYPE_ICE_RAMP1||collided>TYPE_ICE_RAMP4)){
                    if(!e->onIce){
                        e->onground=true;
                        
                    }                    
                }            
                
            }else{
                if(!e->onIce){                   
                    e->onground=true;
                }
                
            }
        }
        
      
        CheckCollision(e);
        nest_count--;
        
    } 
    
	return collided; 
	

    
}
int nestmove=0;

void Move(Entity* e,float etime){
   
   
    if(ABS(e->vel.y)*etime>.4f||ABS(e->vel.x)*etime>.4f||ABS(e->vel.z)*etime>.4f){
        nestmove++;
        if(nestmove<2){
        Move(e,etime/2);
        Move(e,etime/2);
        nestmove--;
        return;
        }else{
            etime/=2;
        }
    }
    float move_speed=2;
    float jump_speed=8.5f;
    float JUMP_SPEED= 7.0f;
    float FLOW_SPEED=5.0f;
    if(e->inLiquid){
        
        
        e->acc.y=GRAVITY/3.0f;
        
        if(e->vel.y>JUMP_SPEED/4)
            e->vel.y=JUMP_SPEED/4;
        if(e->vel.y<-JUMP_SPEED*2)
            e->vel.y=-JUMP_SPEED*2;
        
        Vector flowdir=getFlowDirection(e->pos.x,e->pos.z,e->pos.y+min[e->model_type].y*scale+.01);
        e->vel.x+=flowdir.x*FLOW_SPEED*etime;
        e->vel.z+=flowdir.z*FLOW_SPEED*etime;
    }else{
        
         e->acc.y=-GRAVITY;
        
    }
    
    if((e->state==DEFAULT_WALK||e->state==DEFAULT_JUMP)&&e->knock<=0){   // K.6-4b: a launched creature is not steering
        float cosYaw=cos(e->angle+C_PI/2.0f );
        float sinYaw=sin(e->angle+C_PI/2.0f);
        if(e->runaway>0||e->ragetimer>0)move_speed*=2.0f;
        if(e->inLiquid)move_speed/=3.0f;
        if(e->walking)move_speed*=fmaxf(0.0f,cosf(e->targetangle-e->angle));   // turn first, or it circles a near point
        e->vel.x=cosYaw*move_speed;
        e->vel.z=sinYaw*move_speed;
        
        if(e->onground){
            Vector vpos=MakeVector(e->pos.x,e->pos.y,e->pos.z);
            int x=vpos.x+cosYaw*1.2f;
            int z=vpos.z+sinYaw*1.2f;
            
            
            int y=min[e->model_type].y*scale+vpos.y+.01;
            int type=getLandc2(x,z,y );
            if(doorOpenAt(x,z,y,type))type=TYPE_NONE;
            if(!e->onIce){
            if(type!=TYPE_NONE&&type!=TYPE_FLOWER&&!trait_climbable(type)&&type!=TYPE_LAVA&&type>0&&!(type>=TYPE_STONE_RAMP1&&type<=TYPE_ICE_SIDE4)&&!(blockinfo[type]&IS_WATER)&&getLandc2(x,z,y+1)<=0){   // K.2-2: climbables
                
                if(getLandc2(x,z,y+2)<=0&&getLandc2(vpos.x,vpos.z,vpos.y+2)<=0){
                    e->vel.y=jump_speed;
                    setState(e->idx,DEFAULT_JUMP);
                }
                
            }
            }
        }
    }else if(e->onIce&&e->onground){
        e->vel.x*=.99;
        e->vel.z*=.99;
    }else if(e->onground||e->inLiquid){
        e->vel.x*=.9f;
        e->vel.z*=.9f;
    }
    
    e->onIce=false;
    Vec3f lvel=e->vel;
    e->vel.x+=e->acc.x*etime;
    e->vel.y+=e->acc.y*etime;
    e->vel.z+=e->acc.z*etime;
    e->lpos=e->pos; 
    e->pos.y+=e->vel.y*etime;
    e->pos.x+=e->vel.x*etime;
    e->pos.z+=e->vel.z*etime;
    
    e->onground=false;
    nest_count=0;
    e->inLiquid=false;
    float mag=0;
    mag=e->vel.length();
    CheckCollision(e);  
    
    
    
    if(mag!=0&&e->onIce){
        
        float dp=lvel.dot(e->vel);
        if(dp>0){
            e->vel.normalize();
            e->vel*=mag;
           
        }
        float EXCITE_SPEED=5.0f;
               if(!e->excited&&e->vel.lenSqr()>=EXCITE_SPEED){
              PlaySound(e->idx,VO_EXCITED);
            e->excited=true;
        }
    }
    if(!e->onIce||mag==0)
        e->excited=false;
    
    
    if(e->inLiquid&&e->onfire){
        e->onfire=false;
        e->runaway=0;
        e->life=START_LIFE;
          PlaySound(e->idx,VO_RELIEVED);
        World::getWorld->effects->removeFire(e->fireidx);
    }
    
    
    
    if(e->onfire){
        Vec3f upos=e->pos;
        
        Vector sigh;
        sigh.x=upos.x;
        sigh.y=upos.y+centers[e->model_type].y;
        sigh.z=upos.z;
        World::getWorld->effects->updateFire(e->fireidx,sigh);
    }
    
    
    if(e->pos.y <-10){ //darn, popped out of bounds
        e->pos.y=T_HEIGHT+3;
        e->vel.y=0;
        
    }
    
    
}

int model_render_count=0;
// One tick's timers, blink, animation frame and hit flash; true when the current animation (or idle timer) ran out.
static bool animateCreature(int i,float etime){
    bool endCycle=false;
    guys[i].timer-=etime;
    guys[i].runaway-=etime;
    guys[i].ragetimer-=etime;
    guys[i].blinktimer+=etime;
    if(guys[i].blinktimer>=.2f){
        guys[i].blinktimer=-(float)((arc4random()%4+1));
    }
    if(guys[i].state!=0){
        int end=getFrame(guys[i].model_type,guys[i].state,1);
        int start=getFrame(guys[i].model_type,guys[i].state,0);
        if(guys[i].runaway>0||guys[i].ragetimer>0){
            guys[i].frame+=etime*60*2.0f;
        }else{
        guys[i].frame+=etime*60;
        }
        if(guys[i].frame>=end){
            guys[i].frame=start+  (guys[i].frame-end);
            endCycle=true;
        }
    }else{
        if(guys[i].timer<0){
            endCycle=true;
        }
    }
    if(guys[i].flash>0){
        guys[i].flash-=etime*2;
        if(guys[i].flash<0)guys[i].flash=0;
    }
    return endCycle;
}
// Turns angle towards targetangle the short way round.
static void turnCreature(int i,float etime){
    if(guys[i].angle!=guys[i].targetangle){
        if(guys[i].angle<0)guys[i].angle+=M_PI*2.0f;
        if(guys[i].targetangle<0)guys[i].targetangle+=M_PI*2.0f;
        if(guys[i].angle>=M_PI*2.0f)guys[i].angle-=M_PI*2.0f;
        if(guys[i].targetangle>=M_PI*2.0f)guys[i].targetangle-=M_PI*2.0f;
        if(guys[i].angle!=guys[i].targetangle){
            float dir=1;
            if(guys[i].angle>guys[i].targetangle){
                if(absf(guys[i].angle-guys[i].targetangle)<absf(guys[i].angle-(guys[i].targetangle+M_PI*2.0f)))
                dir=-1;
            }else{
                if(absf(guys[i].angle-guys[i].targetangle)>absf((guys[i].angle+M_PI*2.0f)-(guys[i].targetangle)))
                dir=-1;
            }
            int before=sign(guys[i].angle-guys[i].targetangle);
            // Three expressions on purpose: folding the rate in changes the multiply-add's rounding (--move-dump).
            if(guys[i].walking){
                guys[i].angle+=dir*ROTATE_SPEED*etime*3.0f;
            }else if(guys[i].runaway>0||guys[i].ragetimer>0){
                guys[i].angle+=dir*ROTATE_SPEED*etime*2.0f;
            }else{
                guys[i].angle+=dir*ROTATE_SPEED*etime;
            }
            int after=sign(guys[i].angle-guys[i].targetangle);
            if(before!=after){
                guys[i].angle=guys[i].targetangle;
            }
        }
    }
}
// What a grounded or swimming creature does next, once its cycle has ended.
static void decideCreature(int i,bool endCycle){
    Vec3f player_pos=MakePVR(World::getWorld->player->pos);
    if((guys[i].onground||guys[i].inLiquid)&&endCycle&&!guys[i].onIce){
        float distance=(player_pos-guys[i].pos).lenSqr();
        float distance_fade=4.0f;
        if(guys[i].model_type==M_STALKER||guys[i].model_type==M_CHARGER){
            if(distance/2<distance_fade*distance_fade&&guys[i].insideView&&guys[i].ragetimer<=0)
            guys[i].justhit=true;
        }else
        if(distance<distance_fade*distance_fade&&guys[i].insideView&&guys[i].ragetimer<=0){
            if(!guys[i].greeted){
                  guys[i].greeted=true;
                if(isFacingPlayer(i)&&guys[i].ragetimer<=0&&!guys[i].onfire){
                    PlaySound(i,VO_APPROACH);
                }
                Vector dir;
                dir.x=guys[i].pos.x-player_pos.x;
                dir.z=guys[i].pos.z-player_pos.z;
                guys[i].targetangle=(atan2(dir.z,dir.x)-atan2(0,1))+M_PI_2;
            }
        }else
            guys[i].greeted=false;
        guys[i].timer=0;
        if(guys[i].justhit){
            guys[i].justhit=false;
            int response=arc4random()%6;
            if(guys[i].model_type==M_CHARGER||guys[i].model_type==M_STALKER){
                response=1;
            }
            if(response==4||response==5){
                guys[i].runaway=2;
                 PlaySound(i,VO_SCARED);
            }else if(response<=2){
                guys[i].ragetimer=10;
          PlaySound(i,VO_ANGRY);
            }
        }
        if(guys[i].runaway>0||guys[i].ragetimer>0){
            if(guys[i].model_type==M_MOOF){
                guys[i].vel.y=6.0f;
            }
            Vector dir;
            if(guys[i].gotoDest){
                dir.x=guys[i].pos.x-guys[i].dest.x;
                dir.z=guys[i].pos.z-guys[i].dest.z;
            }else{
            dir.x=guys[i].pos.x-player_pos.x;
            dir.z=guys[i].pos.z-player_pos.z;
            }
            if(guys[i].ragetimer>0||guys[i].gotoDest>0){
                guys[i].targetangle=(atan2(dir.z,dir.x)-atan2(0,1))+M_PI_2;
            }
            else{
            guys[i].targetangle=(atan2(dir.z,dir.x)-atan2(0,1))-M_PI_2;
            }
            setState(i,DEFAULT_WALK);
        }else{
            guys[i].gotoDest=0;
            int decision=arc4random()%7;
            if(decision==0||decision==1){
                if(decision==1){
                    if(arc4random()%3==0)
                     PlaySound(i,VO_STRETCHING);
                    else
                     PlaySound(i,VO_IDLE);
                }
                setState(i,DEFAULT_IDLE_START+decision);
                if(guys[i].model_type==M_BATTY)guys[i].timer=1.5f;
            }else if(decision==2||decision==3){
                int degrees=arc4random()%200-100;
                float radians=DEGREES_TO_RADIANS(degrees);
                guys[i].targetangle+=radians;
                guys[i].timer=1.5f;
                setState(i,DEFAULT_IDLE_START);
            }else if(decision==4||decision==5){
                if(guys[i].model_type==M_MOOF){
                    guys[i].vel.y=6.0f;
                }
                setState(i,DEFAULT_WALK);
                guys[i].timer=1;
            }else{
                guys[i].timer=1;
                setState(i,DEFAULT_IDLE_START);
            }
        }
    }else if(endCycle){
        guys[i].timer=1;
        setState(i,DEFAULT_IDLE_START);
    }
}
void UpdateModels(float etime){
    for(int i=0;i<nguys;i++){
        if(!guys[i].alive||!guys[i].update)continue;
        float adjx=guys[i].pos.x-World::getWorld->fm->chunkOffsetX*CHUNK_SIZE;
        float adjz=guys[i].pos.z-World::getWorld->fm->chunkOffsetZ*CHUNK_SIZE;
        if(!(adjx>0&&adjx<T_SIZE&&adjz>0&&adjz<T_SIZE)){
            guys[i].update=false;
            slotGone(i,ModScript::GONE_UNLOADED);
            continue;
        }
        nestmove=0;
        if(guys[i].insideView||(!guys[i].onground||guys[i].onIce||guys[i].ragetimer>0||guys[i].onfire||guys[i].knock>0||guys[i].walking))
        Move(&guys[i],etime);
        if(guys[i].model_type<0||guys[i].model_type>NUM_CREATURES){guys[i].alive=false;slotGone(i,ModScript::GONE_REMOVED);}
    }
    for(int i=0;i<nguys;i++){
        if(!guys[i].alive||!guys[i].update)continue;
        if(guys[i].onfire){
            guys[i].life-=etime/2;
            if(guys[i].life<=0){
                killCreature(guys[i].idx);
            }
        }
        bool endCycle=animateCreature(i,etime);
        turnCreature(i,etime);
        if(guys[i].onground&&(guys[i].justhit||guys[i].runaway>0||guys[i].ragetimer>0)&&guys[i].state!=DEFAULT_WALK){
            endCycle=true;
        }
        if(guys[i].knock>0){   // K.6-4b: a script launch runs out when it has settled (or after KNOCK_MAX); then the AI decides again
            guys[i].knock-=etime;
            const bool settled=(guys[i].onground||guys[i].inLiquid)&&guys[i].vel.x*guys[i].vel.x+guys[i].vel.z*guys[i].vel.z<KNOCK_SETTLED*KNOCK_SETTLED;
            if(settled||guys[i].knock<=0){
                guys[i].knock=0;
                endCycle=true;
            }else continue;
        }
        if(guys[i].walking){
            walkCreature(i,etime,endCycle);
            continue;
        }
        decideCreature(i,endCycle);
    }
}
void LoadVbos(int idx);
void DrawModel(int idx);
Polyhedra boxFromBox(Polyhedra* box,Vec3f pos,float angle){
    Polyhedra p=*box;
    for(int i=0;i<p.n_points;i++){
        Vec4f pt=Vec4f(box->points[i].x,box->points[i].y,box->points[i].z,1);
        Mat4f mat4=Mat4f::Translation(pos.x, pos.y, pos.z)*Mat4f::RotationY(angle);
        pt=mat4*pt;
       
       
        p.points[i]=MakeVector(pt.x,pt.y,pt.z);
    }
    return p;
}
void UpdateBoxes(Entity* e){
   
    e->box=boxFromBox(&mpolys[e->model_type],e->pos,e->angle);
    
}


bool LoadModels(const char* pszReadPath)
{

	// G.5b-5: the GL_OES_matrix_palette gate is gone; every target skins in R::drawSkinned.
    for(int i=0;i<NUM_CREATURES;i++){
        const char* file=kCreatureDefs[i].file;
        if(!models[i].ReadFromFile((std::string(pszReadPath)+file).c_str()))
        {
            return false;
        }
    }
     
    for(int i=0;i<NUM_CREATURES;i++){
        m_puiVbo[i]=NULL;
        m_puiIndexVbo[i]=NULL;
        m_meshFmt[i]=NULL;
	LoadVbos(i);
    }
    for(int i=0;i<NUM_CREATURES;i++){
        cmin[i]=vpv(min[i])*scale;
        cmax[i]=vpv(max[i])*scale;
        if(i==M_MOOF){
            cmin[i].x=-.3f;
            cmax[i].x=.3f;
        }
        if(i==M_NERGLE){
            cmin[i].x=-.4f;
            cmax[i].x=.4f;
            cmax[i].y-=.28f;
        }
        if(i==M_BATTY){
            cmin[i].x=-.45f;
            cmax[i].x=.45f;
            cmin[i].z=-.15f;
            cmax[i].z=.15f;
            cmin[i].z+=.1f;
            cmax[i].z+=.1f;
             cmax[i].y+=.05f;
        }
         if(i==M_GREEN){
             cmin[i].x=-.43f;
             cmax[i].x=.43f;
             cmin[i].z=-.19f;
             cmax[i].z=.19f;
             
            
             
         }
        if(i==M_STUMPY){
             cmin[i].x=-.43f;
             cmax[i].x=.43f;
         }
        if(i==M_CHARGER){
            cmin[i].x=-.3f;
            cmax[i].x=.3f;
            
            cmin[i].z=-.3f;
            cmax[i].z=.3f;
        }
        if(i==M_STALKER){
            cmin[i].x=-.3f;
            cmax[i].x=.3f;
        }
        
        centers[i].x=(cmin[i].x+cmax[i].x)/2.0f;
        centers[i].y=(cmin[i].y+cmax[i].y)/2.0f;
        centers[i].z=(cmin[i].z+cmax[i].z)/2.0f;
        mradius[i]=0;
        mradius[i]=MAX(mradius[i],ABS(centers[i].x-cmin[i].x));
        mradius[i]=MAX(mradius[i],ABS(centers[i].y-cmin[i].y));
        mradius[i]=MAX(mradius[i],ABS(centers[i].z-cmin[i].z));
        mradius[i]=MAX(mradius[i],ABS(centers[i].x-cmax[i].x));
        mradius[i]=MAX(mradius[i],ABS(centers[i].y-cmax[i].y));
        mradius[i]=MAX(mradius[i],ABS(centers[i].z-cmax[i].z));
        mpolys[i]=makeBox(cmin[i].x,cmax[i].x,cmax[i].z,cmin[i].z,cmin[i].y,cmax[i].y);    
        
        
        
        dmin[i]=vpv(min[i])*scale;
        dmax[i]=vpv(max[i])*scale;
       
        if(dmin[i].x<dmin[i].z)dmin[i].z=dmin[i].x;
        else dmin[i].x=dmin[i].z;
        if(dmax[i].x<dmax[i].z)dmax[i].x=dmax[i].z;
        else dmax[i].z=dmax[i].x;
    }
    
	return true;
}


bool UnloadModels()
{
    for(int i=0;i<NUM_CREATURES;i++){
        for(int j=0;j<(int)models[i].nNumMesh;j++){
            R::bufDestroy(m_puiVbo[i][j]);
            R::bufDestroy(m_puiIndexVbo[i][j]);
        }
        
        delete[] (m_puiVbo[i]);
        delete[] (m_puiIndexVbo[i]);
        delete[] (m_meshFmt[i]);
        m_puiVbo[i]=NULL;
        m_puiIndexVbo[i]=NULL;
        m_meshFmt[i]=NULL;
        
    }
    for(int i=0;i<NUM_CREATURES;i++)
        models[i].Destroy();
    return true;
}
extern Vector fpoint;
void PlaceModel(int idx){
    if(idx==-2){
        guys[nguys].model_type=-1;
        return;
    }
    if(idx!=-1){
        guys[nguys].model_type=-1;
        idx=findFreeSlot();
        if(idx<0)return;   // EFF.13: every slot is alive; the creature stays in hand
    }else{
        idx=nguys;
    }
    ResetModel(idx);
    guys[idx].model_type=inventory.type;
    guys[idx].alive=true;
    guys[idx].life=START_LIFE;
    guys[idx].touched=true;
    guys[idx].pos.x=fpoint.x;
    guys[idx].pos.y=fpoint.y;
    guys[idx].pos.z=fpoint.z;
    guys[idx].angle=D2R(World::getWorld->player->yaw+90);
    guys[idx].targetangle=guys[idx].angle;
    guys[idx].color=World::getWorld->hud->creature_color;
    if(idx!=nguys)
        Resources::getResources->playSound(S_BUILD_GENERIC);
    
    if(idx!=nguys){
    guys[idx].vel.y=3;
    World::getWorld->hud->blocktype=TYPE_CLOUD;
    World::getWorld->hud->holding_creature=false;
       
    }else{
        guys[idx].vel.y=0;
       
    }
    
   
    
    
}
#define SEARCH_SIZE 35
void BurnModel(int idx){
    guys[idx].touched=true;
    Entity* e=&guys[idx];
    if(e->onfire)return;
    Vec3f upos=e->pos;
    e->fireidx=World::getWorld->effects->addFire(upos.x ,e->pos.z ,upos.y+centers[e->model_type].y ,1 ,e->life*2);
    e->onfire=true;
    e->runaway= e->life*2;
    if(e->model_type==M_CHARGER||e->model_type==M_STALKER){
        e->justhit=true;
    }
   if(!e->inLiquid)
      PlaySound(e->idx,VO_ONFIRE);
    Vector vpos=MakeVector(e->pos.x,e->pos.y,e->pos.z);
    int x=vpos.x;
    int z=vpos.z;
    int y=min[e->model_type].y*scale+vpos.y+.01;
    e->gotoDest=0;
    for(int h=-1;h<=1;h++){
        for(int size=0;size<SEARCH_SIZE;size++){
            for(int xx=x-size;xx<=x+size;xx++){
                // only the ring at this distance (the smaller squares are read), in the full square's order
                const int step=(xx==x-size||xx==x+size)?1:2*size;
                for(int zz=z-size;zz<=z+size;zz+=step){
                    int type=getLandc2(xx,zz,y+h);
                    if(type>=0&&(blockinfo[type]&IS_WATER)){
                        e->dest=Vec3f(xx+.5f,y+h+.5f,zz+.5f);
                        e->gotoDest=1;
                        return;
                    }
                }
            }
        }
    }
}
void killCreature(int idx){
    const bool was=guys[idx].alive;
    guys[idx].alive=false;
    if(was)slotGone(idx,ModScript::GONE_DIED);
    Resources::getResources->playSound(S_CREATURE_VANISH);
    Vec3f upos=guys[idx].pos;
    World::getWorld->effects->addCreatureVanish(upos.x,upos.z,guys[idx].pos.y,guys[idx].color,guys[idx].model_type);
    
    
}
void HitModel(int idx,Vector hitpoint){
    if(idx>=0&&idx<nguys){
        guys[idx].touched=true;
        Vector dir;
        dir.x=guys[idx].pos.x-hitpoint.x;
        dir.z=guys[idx].pos.z-hitpoint.z;
        dir.y=0;
        NormalizeVector(&dir);
        guys[idx].state=0;
        setState(idx,DEFAULT_DAMAGE);
        guys[idx].life--;
        guys[idx].justhit=true;
        
        
        if(guys[idx].life<=0){        
            killCreature(idx);
            
        }else
            PlaySound(idx,VO_HIT);
        float hit_force=6;
        guys[idx].vel.x=dir.x*hit_force;
        guys[idx].vel.z=dir.z*hit_force;
        guys[idx].vel.y=6;
        guys[idx].flash=1.0f;
    }
    else
        printg("bad creature idx for hitModel\n");
    
}
void ColorModel(int idx,int color){
    if(idx>=0&&idx<nguys){
        guys[idx].touched=true;
        guys[idx].color=color;

       
    }
    else
        printg("bad creature idx for ColorModel\n");
    
}

void PickupModel(int idx){
    if(idx>=0&&idx<nguys){
        guys[idx].alive=false;
        slotGone(idx,ModScript::GONE_PICKED_UP);
        World::getWorld->hud->blocktype=TYPE_CLOUD;
        World::getWorld->hud->creature_color=guys[idx].color;
        World::getWorld->hud->holding_creature=idx+1;
        inventory.pos=MakeVector(guys[idx].pos.x,guys[idx].pos.y,guys[idx].pos.z);
        inventory.color=guys[idx].color;
        inventory.type=guys[idx].model_type;
          Resources::getResources->playSound(S_CREATURE_PICKEDUP);
    }
    else
        printg("bad creature idx for PickupModel\n");
    
}

static void CalcBox(
                              const EdmAttrib		&data,
                              const void			* const pInter,
                              const int			nNumVertex,int type)
{
    unsigned int	nSrcStride	= data.nStride;
    const char		*pSrc		= (char*)pInter + (size_t)data.nOffset;
    
    if(!nSrcStride)
        return;
    
    for(int i = 0; i < nNumVertex; ++i){
        float* p=(float*)(pSrc + i * nSrcStride);
        Vector pt=MakeVector(*p,*(p+1),*(p+2));
        if(pt.x<min[type].x)min[type].x=pt.x;
        if(pt.y<min[type].y)min[type].y=pt.y;
        if(pt.z<min[type].z)min[type].z=pt.z;
        if(pt.x>max[type].x)max[type].x=pt.x;
        if(pt.y>max[type].y)max[type].y=pt.y;
        if(pt.z>max[type].z)max[type].z=pt.z;
        
    }
}

// G.5b-5: a mesh's interleaved block as a renderer vertex format, with the types the ES 1.1 draw
// named (float, bone indices unsigned byte). The .edm attributes share the block's stride (pod2edm
// writes one interleaved block).
static R::Attr edmAttr(const EdmAttrib& a,uint8_t type){
    if(a.n==0)return R::Attr{R::A_NONE,0,0};
    return R::Attr{type,(uint8_t)a.n,(uint16_t)a.nOffset};
}
static R::VertexFormat meshFormat(const EdmMesh& m){
    static bool warned=false;
    if(!warned&&((m.sNormals.n&&m.sNormals.nStride!=m.sVertex.nStride)||(m.sUVW.n&&m.sUVW.nStride!=m.sVertex.nStride)||
                 (m.sBoneIdx.n&&m.sBoneIdx.nStride!=m.sVertex.nStride)||(m.sBoneWeight.n&&m.sBoneWeight.nStride!=m.sVertex.nStride))){
        warned=true;
        printg("creature mesh attributes with different strides: drawn with the position stride\n");
    }
    const R::Attr none={R::A_NONE,0,0};
    R::VertexFormat f={(uint16_t)m.sVertex.nStride,edmAttr(m.sVertex,R::A_F32),none,edmAttr(m.sUVW,R::A_F32),
                       edmAttr(m.sNormals,R::A_F32),none,edmAttr(m.sBoneIdx,R::A_U8),edmAttr(m.sBoneWeight,R::A_F32)};
    return f;
}

void LoadVbos(int idx)
{
	if(!m_puiVbo[idx])
		m_puiVbo[idx] = new R::Buf[models[idx].nNumMesh];

	if(!m_puiIndexVbo[idx])
		m_puiIndexVbo[idx] = new R::Buf[models[idx].nNumMesh];

	if(!m_meshFmt[idx])
		m_meshFmt[idx] = new R::VertexFormat[models[idx].nNumMesh];

	/*
		Load vertex data of all meshes in the scene into VBOs

		The meshes have been exported with the "Interleave Vectors" option,
		so all data is interleaved in the buffer at pMesh->pInterleaved.
		Interleaving data improves the memory access pattern and cache efficiency,
		thus it can be read faster by the hardware.
	*/
    max[idx]=MakeVector(-9999,-99999,-9999999);
    min[idx]=MakeVector(99999,99999,9999999);
	for(unsigned int i = 0; i <models[idx].nNumMesh; ++i)
	{
		// Load vertex data into buffer object
		EdmMesh& Mesh = models[idx].pMesh[i];
		unsigned int uiSize = Mesh.nNumVertex * Mesh.sVertex.nStride;

       
		CalcBox(Mesh.sVertex, &Mesh.pInterleaved[0], Mesh.nNumVertex,idx);
        
		m_puiVbo[idx][i] = R::bufCreate(R::BK_VERTEX, R::U_STATIC);
		R::bufData(m_puiVbo[idx][i], &Mesh.pInterleaved[0], uiSize);
		m_meshFmt[idx][i] = meshFormat(Mesh);

		// Load index data into buffer object if available
		m_puiIndexVbo[idx][i] = 0;

		if(!Mesh.pFaces.empty())
		{
			m_puiIndexVbo[idx][i] = R::bufCreate(R::BK_INDEX, R::U_STATIC);
			uiSize = (unsigned int)Mesh.pFaces.size() * sizeof(unsigned short);
			R::bufData(m_puiIndexVbo[idx][i], &Mesh.pFaces[0], uiSize);
		}
	}
    if(idx==M_GREEN){
        min[idx].x-=117.5;
        max[idx].x-=117.5;
    }
    if(idx==M_CHARGER){
        min[idx].x+=48;
        max[idx].x+=48;
    }
}

static int max_render;
void DrawShadows(){
    // G.5b-5: each shadow is an R::drawWorld strip: alpha-blended, depth-tested but not written, culled,
    // fog off (RenderModels turned it off first), white at .4 alpha.
    const R::State shadowState = { R::B_ALPHA, true, false, true, 0.0f, 0.0f };
    R::setState(shadowState);
    R::fogOff();
    const R::Tex shadowTex = Resources::getResources->getTex(ICO_SHADOW)->name;
    for(int j=0;j<=max_render;j++){
       
        int i=renderlistc[j];
        if(j==max_render){
            if(guys[nguys].model_type!=-1){
                i=nguys;
                
            }else
            {
                continue;}
        }else{
            if(!guys[i].alive||!guys[i].update||!guys[i].insideView){
                continue;}
       	}
        Vector vpos=MakeVector(guys[i].pos.x,guys[i].pos.y,guys[i].pos.z);
        float x=ABS(vpos.x-World::getWorld->fm->chunkOffsetX*CHUNK_SIZE);
        float z=ABS(vpos.z-World::getWorld->fm->chunkOffsetZ*CHUNK_SIZE);
        float y=(int)(min[guys[i].model_type].y*scale+vpos.y+.01)+.01f;
         Vector point;
        point.x=x;
        point.z=z;
        point.y=y;
        if((int)x<=0||(int)y<=0){
            
            continue;}
        if(y<=1)y=3;
        int type;
        int landx=vpos.x;
        int landz=vpos.z;
        if(trait_info(getLandc2(landx,landz,y))&IS_LIQUID)type=-1;
        else
        for(int k=0;k<5;k++){
           type=getLandc2(landx,landz,y-1-k);
            if(type<=0||blockinfo[type]&IS_RAMP){
                
                point.y--;
                continue;
            }
            if(blockinfo[type]&IS_LIQUID){
                type=-1;
                break;
            }
            
        }
        if(type==-1){
           
            continue;};
        float dist=(min[guys[i].model_type].y*scale+vpos.y)-point.y;
        if(dist>4){
            
            continue;}
        dist=(4-dist)/4.0f;
        
        float				coordinates[] = {
            0,				1,
           
            0,				0,
             1,			1,
            1,			0
        };
        float				width = dist*kCreatureDefs[guys[i].model_type].shadow,
        height = dist*kCreatureDefs[guys[i].model_type].shadow;
        float				vertices[] = {
            -width / 2 + point.x,	point.y,	-height / 2 + point.z,		
           	
            -width / 2 + point.x,	point.y,	height / 2 + point.z,	
             width / 2 + point.x,	point.y,	-height / 2 + point.z,	
            width / 2 + point.x,	point.y,	height / 2 + point.z,		
        };
        float quad[4*5];   // interleaved for R::kFmtUI3UV: x,y,z,u,v
        for(int k=0;k<4;k++){
            memcpy(&quad[k*5], &vertices[k*3], 3*sizeof(float));
            memcpy(&quad[k*5+3], &coordinates[k*2], 2*sizeof(float));
        }
        const R::Geometry g = { &R::kFmtUI3UV, 0, quad, 0, nullptr, R::I_NONE, 0, 4, R::TRIANGLE_STRIP };
        R::drawWorld(g, shadowTex, R::Rgba{1, 1, 1, .4f});
        
    }

}
int compare_creatures (const void *a, const void *b)
{
    
    int first=*((int*)(a));
    int second=*((int*)(b));
    
    Vector player_pos=World::getWorld->player->pos;
 
    
    Vector cam=player_pos;
    Vector center=MakeVector(guys[first].pos.x,guys[first].pos.y,guys[first].pos.z);
    
    float dist=(cam.x-center.x)*(cam.x-center.x)+
    (cam.y-center.y)*(cam.y-center.y)+
    (cam.z-center.z)*(cam.z-center.z);
    
    center=MakeVector(guys[second].pos.x,guys[second].pos.y,guys[second].pos.z);
    
    dist-=((cam.x-center.x)*(cam.x-center.x)+
           (cam.y-center.y)*(cam.y-center.y)+
           (cam.z-center.z)*(cam.z-center.z));
    
    if (dist > 0)
        return 1;
    else if (dist < 0)
        return -1;
    else
        return 0;
}

// G.5b-5: DrawModel's tint (the glColor4f RenderModels used to set around each DrawModel).
static R::Rgba g_modelTint={1,1,1,1};
static void modelTint(float r,float g,float b,float a){ g_modelTint=R::Rgba{r,g,b,a}; }

bool RenderModels()
{

	// G.5b-5: the creatures are R::drawSkinned draws (DrawModel), stated from 2.1's ES 1.1 state:
	// opaque, depth-tested and written, culled; the world fog (Graphics::applyWorldFog, the values
	// beginTerrain stated this frame: G.5b-7); LIGHT0 a point light at
	// the eye, model ambient 0.2 (ES 1.1's default: nothing sets it), GL_COLOR_MATERIAL, smooth,
	// normalised. The tint replaces glColor4f (modelTint).
	const R::State opaque = { R::B_OFF, true, true, true, 0.0f, 0.0f };
	R::setState(opaque);
	Graphics::applyWorldFog();   // stock glEnable(GL_FOG)'d here: fog is on with the world's values

	// Calculate the model view matrix
    R::mv().push();
    R::mv().scale(scale,scale,scale);
    modelTint(1,1,1,1);
    Vec4f lightPosition = Vec4f(0.0f,0.0f, 0.0f, 1.0f);
    Vec4f lightAmbient  = Vec4f(0.3f, 0.3f, 0.3f, 1.0f);
    Vec4f lightDiffuse  = Vec4f(0.7f, 0.7f, 0.7f, 1.0f);
    if(SkyCycle::enabled()){
        // DN.5: the stock day/night pair blended for the clock (SkyCycle::blendLight).
        const float dA[3]={0.3f,0.3f,0.3f}, nA[3]={0.2f,0.2f,0.2f};
        const float dD[3]={0.7f,0.7f,0.7f}, nD[3]={0.35f,0.35f,0.35f};
        float a[3],d[3];
        SkyCycle::blendLight(dA,nA,a);
        SkyCycle::blendLight(dD,nD,d);
        lightAmbient  = Vec4f(a[0], a[1], a[2], 1.0f);
        lightDiffuse  = Vec4f(d[0], d[1], d[2], 1.0f);
    }else if(sky_isNight()){
       lightAmbient  = Vec4f(0.2f, 0.2f, 0.2f, 1.0f);
       lightDiffuse  = Vec4f(0.35f, 0.35f, 0.35f, 1.0f);
    }
    
    R::LightSet ls = {};
    ls.light[0].on = true;
    memcpy(ls.light[0].pos, lightPosition.ptr(), sizeof ls.light[0].pos);   // loaded under an identity modelview: eye space
    memcpy(ls.light[0].ambient, lightAmbient.ptr(), sizeof ls.light[0].ambient);
    memcpy(ls.light[0].diffuse, lightDiffuse.ptr(), sizeof ls.light[0].diffuse);
    ls.modelAmbient[0] = ls.modelAmbient[1] = ls.modelAmbient[2] = 0.2f; ls.modelAmbient[3] = 1.0f;
    R::setLights(ls);
    
	// Set up the projection matrix
	m_mView = Mat4f(R::mv().top().m);
	
	// Draw the model
    float bounds[6];
    int renderidx=0;
    model_render_count=0;
    
    const int creature_slots=MpWorld::active()?0:nguys;   // MP.13: a session has no creatures (LoadModels2 places none)
    for(int i=0;i<creature_slots;i++){
        if(!guys[i].alive)continue;
        if(!guys[i].update)continue;
       
        Vector AA=min[guys[i].model_type];
        Vector BB=max[guys[i].model_type];
        bounds[0]=guys[i].pos.x+AA.x*scale;
        bounds[1]=guys[i].pos.y+AA.y*scale;
        bounds[2]=guys[i].pos.z+AA.z*scale;
        bounds[3]=guys[i].pos.x+BB.x*scale;
        bounds[4]=guys[i].pos.y+BB.y*scale;
        bounds[5]=guys[i].pos.z+BB.z*scale;
        
        int vtr=(ViewTestAABB(bounds,0));
        if(!(vtr&VT_OUTSIDE)){
            guys[i].insideView=true;
            renderlistc[renderidx++]=i;
             model_render_count++;
            
        }else{
             guys[i].insideView=false;
        }
        
       
    }
     qsort (renderlistc, renderidx, sizeof (int), compare_creatures);
    max_render=renderidx;
    int mmax=50;
    extern bool SUPPORTS_OGL2;
    if(!SUPPORTS_OGL2)mmax=10;
    if(max_render>mmax)max_render=mmax;
    for(int j=0;j<max_render;j++){
          
        int i=renderlistc[j];
        
        guys[i].pos.x-=World::getWorld->fm->chunkOffsetX*CHUNK_SIZE;
        guys[i].pos.z-=World::getWorld->fm->chunkOffsetZ*CHUNK_SIZE;
        
        if(guys[i].color==0||guys[i].ragetimer>0){
            if(guys[i].flash!=0){
                modelTint(1,1-guys[i].flash,1-guys[i].flash,1);
                DrawModel(i);
                modelTint(1,1,1,1);
            }else{
                if(guys[i].onfire){
                    modelTint(.5f,.5f,.5f,1);
                    DrawModel(i);
                    modelTint(1,1,1,1);
                }else
                    DrawModel(i); 
            }
        }else{
            Vector clr=MakeVector(1.0f,1.0f,1.0f);
            if(guys[i].flash!=0){
                clr.y-=guys[i].flash;
                clr.z-=guys[i].flash;
                if(clr.y-guys[i].flash<0)clr.y=0;
                if(clr.z-guys[i].flash<0)clr.z=0;
                modelTint(clr.x,clr.y,clr.z,1);
                
                
            }else {
                if(guys[i].onfire){
                    modelTint(clr.x/2.0f,clr.y/2.0f,clr.z/2.0f,1);
                    
                }else
                   
                modelTint(clr.x,clr.y,clr.z,1);
                
            }
            
            
            DrawModel(i);
            modelTint(1,1,1,1);
        }
        
        guys[i].pos.x+=World::getWorld->fm->chunkOffsetX*CHUNK_SIZE;
        guys[i].pos.z+=World::getWorld->fm->chunkOffsetZ*CHUNK_SIZE;
    
    }
    
    if(guys[nguys].model_type!=-1){
        const R::State ghost = { R::B_ALPHA, true, true, true, 0.0f, 0.0f };
        R::setState(ghost);
            modelTint(1.0f,1.0f,1.0f,.5f);
        guys[nguys].pos.z-=World::getWorld->fm->chunkOffsetZ*CHUNK_SIZE;
        guys[nguys].pos.x-=World::getWorld->fm->chunkOffsetX*CHUNK_SIZE;
        DrawModel(nguys);
       guys[nguys].pos.z+=World::getWorld->fm->chunkOffsetZ*CHUNK_SIZE;
        guys[nguys].pos.x+=World::getWorld->fm->chunkOffsetX*CHUNK_SIZE;
        R::setState(opaque);
    }
    // H.12: the third-person body. No frustum test (it is always at the camera); skipped when the
    // pull-in has put the camera inside it.
    if(guys[PLAYER_BODY].model_type!=-1&&World::getWorld->cam->dist>=1.0f){
        modelTint(1,1,1,1);
        guys[PLAYER_BODY].pos.z-=World::getWorld->fm->chunkOffsetZ*CHUNK_SIZE;
        guys[PLAYER_BODY].pos.x-=World::getWorld->fm->chunkOffsetX*CHUNK_SIZE;
        DrawModel(PLAYER_BODY);
        guys[PLAYER_BODY].pos.z+=World::getWorld->fm->chunkOffsetZ*CHUNK_SIZE;
        guys[PLAYER_BODY].pos.x+=World::getWorld->fm->chunkOffsetX*CHUNK_SIZE;
    }
    // MP.5: the other players of a multiplayer session (no frustum test: at most MAX_REMOTE_BODIES).
    for(int i=0;i<MAX_REMOTE_BODIES;i++){
        Entity* r=&guys[REMOTE_BODY(i)];
        if(r->model_type==-1)continue;
        modelTint(1,1,1,1);
        r->pos.z-=World::getWorld->fm->chunkOffsetZ*CHUNK_SIZE;
        r->pos.x-=World::getWorld->fm->chunkOffsetX*CHUNK_SIZE;
        DrawModel(REMOTE_BODY(i));
        r->pos.z+=World::getWorld->fm->chunkOffsetZ*CHUNK_SIZE;
        r->pos.x+=World::getWorld->fm->chunkOffsetX*CHUNK_SIZE;
    }
    R::mv().pop();
    DrawShadows();
		return true;
}

// Each type's {normal, blink, rage} skin.
static const int kSkins[NUM_CREATURES][3]={
    [M_MOOF]   ={SKIN_MOOF,    SKIN_MOOFBLINK,    SKIN_MOOFRAGE},
    [M_BATTY]  ={SKIN_BATTY,   SKIN_BATTYBLINK,   SKIN_BATTYRAGE},
    [M_GREEN]  ={SKIN_GREEN,   SKIN_GREENBLINK,   SKIN_GREENRAGE},
    [M_NERGLE] ={SKIN_NERGLE,  SKIN_NERGLEBLINK,  SKIN_NERGLERAGE},
    [M_STUMPY] ={SKIN_STUMPY,  SKIN_STUMPYBLINK,  SKIN_STUMPYRAGE},
    [M_CHARGER]={SKIN_CHARGER, SKIN_CHARGERBLINK, SKIN_CHARGERRAGE},
    [M_STALKER]={SKIN_STALKER, SKIN_STALKERBLINK, SKIN_STALKERRAGE},
};

/*******************************************************************************
 * Function Name  : DrawModel
 * Description    : Draws the model
 *******************************************************************************/
void DrawModel(int mi)
{
    float frame=guys[mi].frame;
    float angle=guys[mi].angle;
    Vec3f position=guys[mi].pos;
    int modelType=guys[mi].model_type;
    if(modelType==-1){
        printg("error drawing -1 model\n");
        return;
    }
	//Set the frame number
    if(modelType==M_BATTY){
    m_mTransform = Mat4f::Translation(position.x*1/scale,(position.y+.2f)*1/scale, position.z*1/scale) * Mat4f::RotationY(angle);
    }else{
       m_mTransform = Mat4f::Translation(position.x*1/scale,position.y*1/scale, position.z*1/scale) * Mat4f::RotationY(angle); 
    }
	models[modelType].SetFrame(frame);

	// Painted creatures use a recoloured skin (normal or blink); unpainted, raging, Charger and Stalker the table.
	int tex=-1;
    const bool rage=guys[mi].ragetimer>0, blink=guys[mi].blinktimer>0;
    if(!rage&&guys[mi].color!=0&&modelType!=M_CHARGER&&modelType!=M_STALKER)
        tex=Resources::getResources->getSkin(modelType,guys[mi].color,blink?1:0);
    else
        tex=Resources::getResources->getTex(kSkins[modelType][rage?2:blink?1:0])->name;
    // -1 = no skin: R::drawSkinned then draws untextured.
    const R::Tex skin = tex!=-1 ? (R::Tex)tex : 0;

	//Iterate through all the mesh nodes in the scene
	for(int iNode = 0; iNode < (int)models[modelType].nNumMeshNode; ++iNode)
	{
		//Get the mesh node.
		EdmNode* pNode = &models[modelType].pNode[iNode];
       
		//Get the mesh that the mesh node uses.
		EdmMesh* pMesh = &models[modelType].pMesh[pNode->nIdx];

		// G.5b-5: the mesh's VBO + index buffer and its layout (LoadVbos), drawn per bone batch with
		// R::drawSkinned: each palette entry maps object space straight to eye space.
        if(pMesh->sVertex.n==0||pMesh->sUVW.n==0)continue;
        R::Geometry g = { &m_meshFmt[modelType][pNode->nIdx], m_puiVbo[modelType][pNode->nIdx], nullptr,
                          m_puiIndexVbo[modelType][pNode->nIdx], nullptr, R::I_U16, 0, 0, R::TRIANGLES };
        const int bonesPerVertex = pMesh->sBoneWeight.n;

		// Draw

		
        
		for(int i32Batch = 0; i32Batch < pMesh->sBoneBatches.nBatchCnt; ++i32Batch)
		{ 
			// If the mesh is used for skining then set up the matrix palettes.
            
            float palette[16*16];
            Mat4f	mBoneWorld;
            int			i32NodeID;
            int nmat = pMesh->sBoneBatches.pnBatchBoneCnt[i32Batch];
            if(nmat > 16){   // the palette's size (ES 1.1's own minimum was 9; pod2edm batches to fit)
                static bool warned = false;
                if(!warned){ warned = true; printg("creature bone batch of %d bones > 16; truncated\n", nmat); }
                nmat = 16;
            }
            
            //	Iterate through all the bones in the batch
            for(int j = 0; j < nmat; ++j)
            {
                // Generates the world matrix for the given bone in this batch.
                i32NodeID = pMesh->sBoneBatches.pnBatches[i32Batch * pMesh->sBoneBatches.nBatchBoneMax + j];
                models[modelType].GetBoneWorldMatrix(mBoneWorld, *pNode, models[modelType].pNode[i32NodeID]);
                
                // Multiply the bone's world matrix by our transformation matrix and the view matrix
                mBoneWorld = m_mView * m_mTransform * mBoneWorld;
                
                // Palette entry j (was glCurrentPaletteMatrixOES(j) + glLoadMatrixf).
                memcpy(&palette[j*16], mBoneWorld.f, sizeof(mBoneWorld.f));
                
            }
			
			// Calculate the number of triangles in the current batch
			int i32Tris;

			if(i32Batch + 1 < pMesh->sBoneBatches.nBatchCnt)
				i32Tris = pMesh->sBoneBatches.pnBatchOffset[i32Batch+1] - pMesh->sBoneBatches.pnBatchOffset[i32Batch];
			else
				i32Tris = pMesh->nNumFaces - pMesh->sBoneBatches.pnBatchOffset[i32Batch];

			// Indexed Triangle list (pod2edm refuses strips)
			{
                g.first = 3 * pMesh->sBoneBatches.pnBatchOffset[i32Batch];
                g.count = i32Tris * 3;
                R::drawSkinned(g, skin, g_modelTint, palette, nmat, bonesPerVertex);
			}
			
		}

		
		
	}


	
}

// H.12 ---------------------------------------------------------------------------------------
// The third-person player body: a creature model in the PLAYER_BODY slot, posed by the player
// rather than by UpdateModels. Frame advance is UpdateModels' own start/end wrap; the state is
// set directly (not via setState: no walk voices, and walkVoiceLast[] has no slot for it).
bool PlayerBodyAvailable(){
    return (CREATURES_ON||MpWorld::active())&&models[M_GREEN].nNumMesh>0;   // MP.5: a session loads models without creatures
}
void HidePlayerBody(){
    guys[PLAYER_BODY].model_type=-1;
}
bool PlayerBodyShown(Vector* pos){   // for --camera-selftest
    if(guys[PLAYER_BODY].model_type==-1)return false;
    if(pos)*pos=MakeVector(guys[PLAYER_BODY].pos.x,guys[PLAYER_BODY].pos.y,guys[PLAYER_BODY].pos.z);
    return true;
}
// MP.5: one body slot posed from (type, feet, yaw, motion); the player's and every remote player's.
static void PoseBody(int idx,int type,Vector feet,float yaw,int motion,float etime){
    Entity* e=&guys[idx];
    int state=motion==PB_JUMP?DEFAULT_JUMP:(motion==PB_WALK?DEFAULT_WALK:DEFAULT_IDLE_START);
    if(e->model_type!=type){
        ResetModel(idx);
        e->model_type=type;
        e->state=-1;
        e->blinktimer=-1;
    }
    int start=getFrame(type,state,0);
    int end=getFrame(type,state,1);
    if(e->state!=state){
        e->state=state;
        e->frame=start;
    }else{
        e->frame+=etime*60;
        if(e->frame>=end)e->frame=start+(e->frame-end);
        if(e->frame>=end||e->frame<start)e->frame=start;
    }
    e->blinktimer+=etime;
    if(e->blinktimer>=.2f)
        e->blinktimer=-(float)((arc4random()%4+1));
    // Creatures move along angle+90deg (Move), i.e. they face angle+90deg: face the player's yaw.
    e->angle=e->targetangle=D2R(yaw-90);
    e->pos.x=feet.x;
    e->pos.y=feet.y-min[type].y*scale;
    e->pos.z=feet.z;
    e->color=0;
    e->flash=0;
    e->ragetimer=0;
    e->onfire=false;
}
void UpdatePlayerBody(int type,Vector feet,float yaw,int motion,float etime){
    if(!PlayerBodyAvailable()||type<0||type>=NUM_CREATURES){
        HidePlayerBody();
        return;
    }
    PoseBody(PLAYER_BODY,type,feet,yaw,motion,etime);
}
void UpdateRemoteBody(int slot,int type,Vector feet,float yaw,int motion,float etime){
    if(slot<0||slot>=MAX_REMOTE_BODIES)return;
    if(!PlayerBodyAvailable()||type<0||type>=NUM_CREATURES){
        guys[REMOTE_BODY(slot)].model_type=-1;
        return;
    }
    PoseBody(REMOTE_BODY(slot),type,feet,yaw,motion,etime);
}
void HideRemoteBody(int slot){
    if(slot>=0&&slot<MAX_REMOTE_BODIES)guys[REMOTE_BODY(slot)].model_type=-1;
}
int RemoteBodiesShown(){
    int n=0;
    for(int i=0;i<MAX_REMOTE_BODIES;i++)if(guys[REMOTE_BODY(i)].model_type!=-1)n++;
    return n;
}
