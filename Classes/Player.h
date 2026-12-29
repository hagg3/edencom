//
//  Player.h
//  prototype
//
//  Created by Ari Ronen on 10/14/10.
//  Copyright 2010 __MyCompanyName__. All rights reserved.
//
#ifndef Eden_Player_h
#define Eden_Player_h


#include <math.h>
#include "Util.h"
#include "Terrain.h"
#include "World.h"
#include "Camera.h"
#include "Input.h"
#include "OpenGL_Internal.h"
class World;

// Player::takeDamage cause, picks the death sound (H.6).
enum DEATH_CAUSES{DEATH_NONE=0,DEATH_LAVA=1,DEATH_CREATURE=2,DEATH_TNT=3};
// FM.1 fly state: 0 Off, 1 Fly, 2 Noclip. Cycle is a no-op unless FLY_ALLOWED.
int  fly_get_state();
void fly_set_state(int s);
void fly_cycle_state();
void fly_toggle_state();
void player_ground_state(bool* ground,bool* ramp);   // standing on something, and on a ramp (--move-dump)

class Player {
public:
	float boxbase;
	float boxheight;
    float max_walk_speed;
	Vector pos,lpos,vel,accel;
    Vector walk_force;
	float yaw,pitch;	
	float speed,hspeed,vspeed;	
	bool jumping;
	World* world;
    
	int invertcam;
    bool inPortal;
    bool climbing;
    bool inLiquid;
    float flash;
    bool onIce;
    bool dead;
    bool autojump_option;
    bool health_option;
    float life;
    bool crouching;  // web port crouch key (CROUCH_HELD, Player.cpp) halves boxheight to fit 1x1 gaps
    
    void groundPlayer();
    void reset();
    bool preupdate(float etime);
    bool vertc();
    void processInput(float etime);
    bool update(float etime);
    Player(World* world);
    bool test(float x,float y,float z,float r);   // does a box of edge r at (x, y, z) overlap the player (MB.4: r < 1 for a small cell)
    void smallEdit(int mode,const Point3D& point,const struct FwcCell& fc);   // MB.4
    bool canFit(float testHeight);
    void move(float etime);
    void takeDamage(float damage,int cause=DEATH_NONE);
    void render();
    void setSpeed(Vector svel,float speed);
    bool checkCollision();
    void postMove(float etime);       // FM.2: a step's tail after move(), shared with noclip
    void updateAmbience(float etime); // once a frame
    void noclipUpdate(float etime);   // FM.2
    bool boxBlocked(float padX=0,float padZ=0,bool doors=true); // FM.2: box (padded per axis) overlaps a block vertc() treats as solid
    bool touches(float x0,float x1,float z0,float z1,float y0,float y1,float padX=0,float padZ=0);   // the player's box is in this one
    void unstick();                   // FM.2: pop up out of solid on leaving noclip
private:
    struct Push;
    struct StepUp;
    // processInput's steps
    void turn(float dyaw,float dpitch);
    void placeJumpBuild(int mode);
    void previewTouch(itouch& t,int mode,bool down);
    void lookTouch(int slot,itouch& t,float etime);
    void tap(const itouch& t,int mode);
    void tapBuild(const Point3D& point);
    void tapCreature(int mode);
    // vertc's steps
    void collideHost(int x,int z,int y,float bot,Push& push,StepUp& step);
    void collideBlock(int type,int x,int z,int y,float bot,Push& push,StepUp& step);
    bool canStep(float rise);
    bool onSmallBlock(float bot);
    void touchWater(int x,int z,int y);
    void stepUp(const StepUp& step,Push& push);
    void pushOut(const Push& push);
    void updateClimbing(int collided);
    // postMove's steps
    void keepOnMap();
    void placeCamera(float etime);
    void poseBody(float etime);
};


Vector getFlowDirection(int x,int z,int y);

#endif

