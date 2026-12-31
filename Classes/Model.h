#pragma once
#include "Util.h"
#include "Constants.h"   // NUM_CREATURES
#include <string>

// MO-4: one row per creature type (index = M_*). Voices (Resources.cpp) and the model-space boxes stay
// separate tables keyed by the same index.
struct CreatureDef {
    const char* name;         // console / script name
    const char* file;         // .edm in the bundle
    float shadow;             // blob shadow scale
    uint8_t color[3];         // debris colour of an unpainted creature
    const int (*frames)[2];   // [state][start,end] animation frames (indexed by the model's state enum)
};
extern const CreatureDef kCreatureDefs[NUM_CREATURES];




bool LoadModels(const char* pszReadPath);
bool UnloadModels();
bool RenderModels();
void UpdateModels(float etime);
int PointTestModels(float x,float y,float z);
void PickupModel(int idx);

void PlaceModel(int idx);
void ColorModel(int idx,int color);
void HitModel(int idx,Vector hitpoint);
void BurnModel(int idx);
void ExplodeModels(Vector pos,int color);
void SaveModels();
void LoadModels2();
void addMoreCreaturesIfNeeded();
// Web port dev console (row F5, project-audit-2026-07-30): spawn a creature at an exact
// position. See Model.cpp's ResetModel/addMoreCreaturesIfNeeded for the fields this reuses.
bool SpawnCreatureAt(int type,Vector pos);
int CountActiveCreatures();
// K.6-4a: mod-script creature handles (ModScriptApi.cpp; docs/entities-and-creatures.md "Script handles"). A handle is
// (slot, CreatureGen(slot) when it was made); CreatureHandleLive is true while that slot still holds that live creature.
int CreatureSlots();                               // the pool size (slots 0..n-1)
uint32_t CreatureGen(int slot);
bool CreatureHandleLive(int slot,uint32_t gen);
bool CreatureRead(int slot,int* type,Vector* pos);  // false unless the slot holds a live creature
// A slot's movement and AI state, live or dead (--move-dump). False only for a slot that does not exist or never held one.
struct CreatureMotion{
    Vector pos,vel;
    float angle,targetangle,frame,timer,runaway,ragetimer,blinktimer,life,flash,knock;
    int state,gotoDest;
    bool alive,update,insideView,onground,onIce,inLiquid,onfire,justhit,greeted,walking,leaping;
};
bool CreatureMotionRead(int slot,CreatureMotion* m);
bool CreatureTouches(float x0,float x1,float z0,float z1,float y0,float y1);   // is a live creature in this box?
bool RemoveCreature(int slot);                      // silent (no sound, no puff); false unless live
// K.6-4b: move a live creature (docs/entities-and-creatures.md "Script handles"). The caller refuses non-finite values.
#define CREATURE_SPEED_MAX 16.0f                    // h:setvel's clamp (blocks/s): one Move sub-step stays <= 0.4 blocks
bool CreatureVel(int slot,Vector* vel);             // false unless live
int CreatureSetPos(int slot,Vector pos);            // 0 moved; 1 not live; 2 outside the creatures' update window
bool CreatureSetVel(int slot,Vector vel);           // a launch the physics integrates; false unless live
bool CreatureKnocked(int slot);                     // a launch is still running (the AI is held off)
// MX.3b (docs/entities-and-creatures.md "Script handles"): the scripted walk, the name tag and the Use verb. All false /
// NULL unless live; an empty string removes. `owner` is whoever set it, for CreatureForgetScript.
bool CreatureWalkTo(int slot,Vector to);            // straight there, the AI held off until it arrives or gives up
int CreatureColour(int slot);                      // its paint colour, 0 = none or not live
bool CreatureStop(int slot);                        // ends a walk, with no `arrived`
bool CreatureWalking(int slot);
void CreatureSetLabel(int slot,const std::string& text,const void* owner);
const char* CreatureLabel(int slot);
int CreatureLabelCount();
void CreatureSetUsable(int slot,const std::string& verb,const void* owner);
const char* CreatureUseVerb(int slot);              // NULL: not a Use target
void CreatureForgetScript(const void* owner);       // that pack is gone: its labels and verbs with it
bool CreatureBounds(int slot,Vector* lo,Vector* hi);   // the box the pick tests (square round its radius)
uint32_t CreatureSpawns(int* lastSlot);             // SpawnCreatureAt's success count and its latest slot
bool CreatureSlotFree();                            // SpawnCreatureAt would find a slot
// H.12: the third-person player body (Model.cpp's PLAYER_BODY slot, outside every creature loop).
enum { PB_IDLE = 0, PB_WALK, PB_JUMP };
void UpdatePlayerBody(int type,Vector feet,float yaw,int motion,float etime);
void HidePlayerBody(void);
bool PlayerBodyAvailable(void);
bool PlayerBodyShown(Vector* pos);   // the slot is posed this frame (pos = its model origin)
// MP.5: the other players of a multiplayer session, MAX_REMOTE_BODIES slots posed like the player body
// (same rules: outside every creature loop). feet/yaw/motion as UpdatePlayerBody; type is a creature model.
#define MAX_REMOTE_BODIES 16
void UpdateRemoteBody(int slot,int type,Vector feet,float yaw,int motion,float etime);
void HideRemoteBody(int slot);
int RemoteBodiesShown(void);
void setViewNow();
void killCreature(int idx);

void CalcEnvMap(vertexObject* vert);

