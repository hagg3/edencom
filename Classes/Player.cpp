//
//  Player.m
//  prototype
//
//  Created by Ari Ronen on 10/14/10.
//  Copyright 2010 __MyCompanyName__. All rights reserved.
//

#include "Player.h"
#include "Util.h"
#include "Globals.h"
#include "Model.h"
#include "TerrainGen2.h" //for sky color change
#include "SignTool.h"
#include "BuildTools.h"
#include "CmdScript.h"
#include "SkyCycle.h"
#include "MpWorld.h"   // MP.3a: session gates; MP.4: the intent sites
#include "TouchLook.h"   // Stage L: the touch drag camera
#include "Renderer.h"    // G.5b-4: Player::render's cube bracket
#include "BlockTraits.h"   // K.2-1: per-type behaviour
#include "SmallPick.h"   // MB.4: cell lookups
#include "Weather.h"       // AT.1b: eden_default_region
#include "port/src/seam/ActiveInput.h"   // the controller's vibration
#define MOVE_SPEED 35.0f
#define CLIMB_SPEED 3.0f
#define SPEED_M 4.5f

#define JUMP_SPEED 6.7f

#define YAW_ANIM_SPEED 360
#define FLOW_SPEED 5

static int nest_count;
static bool onground;
static bool eyeWasGround=false;   // MB.13: grounded at the end of the last frame
static float eyeStepLift=0;       // MB.13: what vertc() lifted the player onto small blocks since the last postMove
float player_eye_offset=0;       // MB.13: the eye's lag behind a step (<= 0 after a step up), decays to 0; view only, never collision
#define EYE_STEP_TIME 0.12f
static bool onramp;
static bool jumpandbuild;
void player_ground_state(bool* ground,bool* ramp){ *ground=onground;*ramp=onramp; }
double PLAYER_GROUND_FRICTION=.90;   // what is left of the sideways velocity after each step on the ground; --move-mutate=friction changes it

bool FLY_MODE=true;     // flying: Fly or Noclip
bool FLY_UP=true;
bool FLY_DOWN=true;
bool NOCLIP_MODE=false; // Noclip (a state of FLY_MODE): Player::noclipUpdate, never move()
bool FLY_ALLOWED=false; // Settings > Gameplay > Allow fly; V / the cycle button do nothing when false
// FM.2 noclip tuning (no Settings rows). Keep NOCLIP_SPEED·FLY_ACCEL_MULT well under 100.5 b/s:
// update()'s substep split clamps |vel| to JUMP_SPEED*15.
float NOCLIP_SPEED=60;  // blocks/s at full input (×1.3 sprint). Fly cruises at ~97.5 (the clamp)
bool NOCLIP_MUTATE_MOVE=false;   // --fly-mutate=move (FM.4): noclip falls through to move() again; --fly-selftest must FAIL
float NOCLIP_RATE=10;   // 1/s: velocity approaches the target by 1-e^(-rate·t)
// Fly tuning (Settings › Gameplay). Defaults reproduce the original feel exactly.
float FLY_ACCEL_MULT=1;      // × the stock 10× walk acceleration
float FLY_MAX_SPEED=0;       // horizontal blocks/s cap; 0 = unlimited
float FLY_BRAKING=0;         // 0 = stock .995 drag per 60 Hz frame, 1 = .80
float FLY_VERTICAL_MULT=1;   // × the stock JUMP_SPEED*3 rise/fall
// Web port crouch key (held, Source-engine style — set from src/seam/Input.cpp). Halves
// boxheight in Player::preupdate below so the player fits through 1-block-tall gaps/vents.
bool CROUCH_HELD=false;
// Experiments tab toggle (Settings.cpp's "crouch" row, group "Experiments") — off by default.
// Gates both the keyboard path (CROUCH_HELD) and the HUD button's m_crouch below, and Hud.cpp hides
// the on-screen button entirely while this is false.
bool CROUCH_ENABLED=false;
// A controller's crouch button (Input_native.cpp): works without the toggle above.
bool CROUCH_PAD=false;
// Settings toggle (Settings.cpp's "touch_controls_sound" row) -- off by default. Gates the
// joystick begin/release and jump-button press/release sounds (Joystick.cpp, Hud.cpp); those also
// separately require the touch to be a real one (EdenTouch::isReal), so this setting can never
// make Space/mouse trigger them even if turned on.
bool touchControlsSoundEnabled=false;
// Settings toggle ("night_ambience", Audio) -- off by default. The night loop is repetitive, so
// until it's turned on the bed layer keeps playing AMBIENT_OPEN at night (the pre-night behaviour).
// Only gates the isNight substitution below; biome/cave/underwater/sky-high beds are untouched.
bool nightAmbienceEnabled=false;
#define STAND_BOX_HEIGHT (BLOCK_SIZE*1.85f)
#define CROUCH_BOX_HEIGHT (BLOCK_SIZE*0.925f)
// Full stand<->crouch transition takes this long, eased by Player::preupdate rate-limiting
// boxheight's approach to its target each frame (camera reads boxheight directly, so this alone
// smooths the eye-height change too — see cam->py below).
#define CROUCH_ANIM_TIME 0.25f
static Point3D buildpoint;
static int buildtype,buildpaint;   // the hand at the jump-build's tap
float yawanimation;

Polyhedra testbox;
Polyhedra pbox;
Player::Player(World* lworld){
	world=lworld;
	boxbase=(BLOCK_SIZE*2.0f)/3.0f;
	boxheight=STAND_BOX_HEIGHT;
	autojump_option=true;
	crouching=false;
    testbox=makeBox(0,0,0,0,0,0);
   
	
}

// FM.1: the one place fly state changes (0 Off, 1 Fly, 2 Noclip), so V, a controller, the touch
// button and Settings cannot disagree. Thrust flags are cleared on every transition.
int fly_get_state(){ return NOCLIP_MODE?2:(FLY_MODE?1:0); }
void fly_set_state(int s){
    bool leavingNoclip=NOCLIP_MODE&&s!=2;
    FLY_MODE=(s==1||s==2);
    NOCLIP_MODE=(s==2);
    FLY_UP=FLY_DOWN=false;
    if(leavingNoclip){
        World* w=World::getWorld;
        if(w&&w->player)w->player->unstick();   // FM.2
    }
}
static void fly_choose_state(int s){   // the player's own change: only when allowed, with a toast
    if(!FLY_ALLOWED) return;
    fly_set_state(s);
    World* w=World::getWorld;
    if(w&&w->hud&&w->hud->sb)
        w->hud->sb->setStatus(s==1?"Fly ON":(s==2?"NOCLIP on":"Fly OFF"),1.5f);
}
void fly_cycle_state(){ fly_choose_state((fly_get_state()+1)%3); }
void fly_toggle_state(){ fly_choose_state(fly_get_state()?0:1); }   // a controller's double-tap jump

void Player::reset(){
    NOCLIP_MODE=false;   // FM.2: no unstick here; the caller places the player
    fly_set_state(0);
	jumpandbuild=false;
	lpos.x=pos.x;
	lpos.y=pos.y;
	lpos.z=pos.z;
	yawanimation=0;
    life=1;
    dead=false;
	pitch=-15;
	jumping=false;
    climbing=false;
    inLiquid=false;
    inPortal=false;
    onramp=false;
    onIce=false;
	vel.x=vel.y=vel.z=0;
    float bot=pos.y-boxheight/2;
	float top=pos.y+boxheight/2;
	float left=pos.x-boxbase/2;
	float right=pos.x+boxbase/2;
	float front=pos.z-boxbase/2;
	float back=pos.z+boxbase/2;
    
    pbox=makeBox(left,right,back,front,bot,top);
    testbox=makeBox(left,right,back,front,bot,top);
    accel=MakeVector(0,0,0);
    walk_force=MakeVector(0,0,0);
    max_walk_speed=0;
    flash=0; 
	
}
extern Vector minTranDist;

bool Player::test(float tx,float ty,float tz,float r){
    float bot=pos.y-boxheight/2;
	float top=pos.y+boxheight/2;
	float left=pos.x-boxbase/2;
	float right=pos.x+boxbase/2;
	float front=pos.z-boxbase/2;
	float back=pos.z+boxbase/2;
    int type=World::getWorld->hud->blocktype;
    testbox=makeBox(left,right,back,front,bot,top);
    return collidePolyhedra(testbox,blockShape(type,tx,tx+r,tz+r,tz,ty,ty+r))&&!(v_length2(minTranDist)<.1f);
}

// MB.5: does an axis box overlap a non-air cell of the host at (x,z,y)? Strict, so standing on a cell's top does not count.
static bool hostOverlaps(Terrain* ter,int x,int z,int y,float l,float r,float f,float b,float bot,float top){
    const SmallHost* h=ter->hostAt(x,z,y);
    if(!h)return false;
    const float s=1.0f/h->n;
    for(int cx=0;cx<h->n;cx++)for(int cz=0;cz<h->n;cz++)for(int cy=0;cy<h->n;cy++){
        if(h->type(sh_index(h->n,cx,cz,cy))<=0)continue;
        const float x0=x+cx*s,z0=z+cz*s,y0=y+cy*s;
        if(l<x0+s-.0005f&&r>x0+.0005f&&f<z0+s-.0005f&&b>z0+.0005f&&bot<y0+s-.0005f&&top>y0+.0005f)return true;
    }
    return false;
}

// Is the player's box, `padX` and `padZ` wider on each side, in this one? Strict, so leaning on it does not count.
bool Player::touches(float x0,float x1,float z0,float z1,float y0,float y1,float padX,float padZ){
    const float e=.01f,rx=boxbase/2+padX,rz=boxbase/2+padZ,h=boxheight/2;   // e: a float this far from 0 steps by 1/128
    return pos.x-rx<x1-e&&pos.x+rx>x0+e&&pos.z-rz<z1-e&&pos.z+rz>z0+e&&pos.y-h<y1-e&&pos.y+h>y0+e;
}

// MB.5: autojump only onto a host whose top cell row is full (a slab or a lower step is walked, not jumped).
static bool hostTopRowFull(const SmallHost* h){
    if(!h)return false;
    for(int cx=0;cx<h->n;cx++)for(int cz=0;cz<h->n;cz++)
        if(h->type(sh_index(h->n,cx,cz,h->n-1))<=0)return false;
    return true;
}

// Can the player's box grow from its current boxheight up to testHeight (feet planted at
// pos.y-boxheight/2) without poking into solid terrain? Only scans the newly-added slice above the
// current top, since anything below that already fit. Used to rate-limit the stand-up animation in
// preupdate so releasing crouch under a 1-block ceiling freezes the growth instead of snapping the
// box into the ceiling block and popping the player through the world.
bool Player::canFit(float testHeight){
    float feet=pos.y-boxheight/2;
    float bot=feet+boxheight;
    float top=feet+testHeight;
    if(top<=bot)return true;
    float left=pos.x-boxbase/2;
    float right=pos.x+boxbase/2;
    float front=pos.z-boxbase/2;
    float back=pos.z+boxbase/2;
    Polyhedra box=makeBox(left,right,back,front,bot,top);
    for(int x=(int)left;x<=(int)(right+.5f);x++){
        for(int z=(int)front;z<=(int)(back+.5f);z++){
            for(int y=(int)bot;y<=(int)(top+.5f);y++){
                int type=getLandc2(x,z,y);
                if(type<=0)continue;
                if(blockinfo[type]&IS_LIQUID)continue;
                if(type==TYPE_CUSTOM){
                    if(hostOverlaps(world->terrain,x,z,y,left,right,front,back,bot,top))return false;
                    continue;
                }
                Polyhedra pbox2;
                if(blockinfo[type]&IS_DOOR){
                    Terrain::DoorPanel p;
                    if(!world->terrain->doorBlocks(x,z,y,&p))continue;
                    pbox2=makeBox(p.x0,p.x1,p.z1,p.z0,y,y+1);
                }else
                    pbox2=blockShape(type,x,x+1,z+1,z,y,y+1);
                if(collidePolyhedra(box,pbox2))return false;
            }
        }
    }
    return true;
}

static const int usage_id=TOUCH_PLAYER;
extern int fwc_result;
void Player::setSpeed(Vector walk_dir, float walk_speed){
    walk_force=walk_dir;
    walk_force.z=walk_force.y;
    walk_force.y=0;
    max_walk_speed=walk_speed*SPEED_M*1.3f;

}

// Mine, Paint and Burn act on the block hit (Build on the voxel in front of it).
static bool editsBlocks(int mode){ return mode==MODE_MINE||mode==MODE_PAINT||mode==MODE_BURN; }
// Air, or a liquid that is not a full block: a new block goes over it.
static bool buildsOver(int type){ return type==TYPE_NONE||(type>0&&blockinfo[type]&IS_LIQUID&&getLevel(type)<4); }
// MB.4: the whole-voxel placement test at the current Build size is Player::test; a small cell passes its own origin and edge.
static bool pickPlaceable(const Point3D& point,const FwcCell& fc){
    Terrain* t=World::getWorld->terrain;
    if(fc.m)return t->smallCellFree(point.x,point.z,point.y,fc.m,fc.cx,fc.cz,fc.cy);
    if(World::getWorld->hud->smallDiv()>1)return false;   // a liquid or other non-exact hit at a small size
    return buildsOver(t->getLand(point.x,point.z,point.y));
}
// What a touch previews: the voxel, and at a small size the cell in it (Player::render draws the box).
static void setPreview(itouch& t,const Point3D& point,const FwcCell& fc,int type){
    t.preview=point;
    t.previewtype=type;
    t.previewDiv=fc.m?fc.m:1;
    t.previewcell[0]=fc.cx;t.previewcell[1]=fc.cy;t.previewcell[2]=fc.cz;
}

// MB.4: one tap at a small size: place, mine or paint a 1/m cell of voxel (x,z,y). The pick (findWorldCoords) named
// the cell; Terrain::setCell does the edit and refuses what it must (docs/world-and-terrain.md "Small blocks").
void Player::smallEdit(int mode,const Point3D& point,const FwcCell& fc){
    Terrain* terrain=World::getWorld->terrain;
    Hud* hud=World::getWorld->hud;
    const int x=point.x,z=point.z,y=point.y;
    std::string why;
    if(mode==MODE_BUILD){
        const int type=hud->blocktype;
        if(!pickPlaceable(point,fc))return;
        const float s=1.0f/fc.m;
        if(test(x+fc.cx*s,y+fc.cy*s,z+fc.cz*s,s))return;   // the cell would be inside the player
        if(!hud->confirmSmallBlocks())return;
        if(MpWorld::intentCell(0,x,z,y,fc.m,fc.cx,fc.cz,fc.cy,type,hud->block_paintcolor,&why))
            Resources::getResources->playSound(trait_buildSound(type));
        else if(!why.empty())hud->sb->setStatus(why.c_str(),2.0f);
        return;
    }
    const SmallHost* h=terrain->hostAt(x,z,y);
    const int ct=h?sp_cellType(*h,fc.m,fc.cx,fc.cz,fc.cy):terrain->getLand(x,z,y);
    if(ct<=0)return;
    if(mode==MODE_MINE){
        if(trait_unbreakable(ct))return;
        // MB.17: a split flags the world like a small build does (a block that can't split is refused below, unasked)
        if(trait_smallCellAllowed(ct)&&!hud->confirmSmallBlocks())return;
        if(MpWorld::intentCell(1,x,z,y,fc.m,fc.cx,fc.cz,fc.cy,0,0,&why)){
            Resources::getResources->playSound(trait_breakSound(ct));
            eden_pad_rumble(EDEN_RUMBLE_BREAK,1);
        }else if(!why.empty())hud->sb->setStatus(why.c_str(),2.0f);
    }else if(mode==MODE_PAINT){
        // no early out on `cp`: it is one cell's paint, and the others under this one may differ
        const bool splits=trait_smallCellAllowed(ct)&&(h||terrain->getColor(x,z,y)!=hud->paintColor);
        if(splits&&!hud->confirmSmallBlocks())return;
        if(MpWorld::intentCell(2,x,z,y,fc.m,fc.cx,fc.cz,fc.cy,ct,hud->paintColor,&why))
            Resources::getResources->playSound(S_PAINT_BLOCK);
        else if(!why.empty())hud->sb->setStatus(why.c_str(),2.0f);
    }
}

void Player::processInput(float etime){
	const int mode=World::getWorld->hud->mode;
	itouch* touches=Input::getInput()->getTouches();

	if(jumpandbuild)placeJumpBuild(mode);

	int num=0;
	for(int i=0;i<MAX_TOUCHES;i++){
		itouch& t=touches[i];
		if(t.inuse==0&&t.down==M_DOWN){
			t.inuse=usage_id;
			touchlook_begin(i);   // Stage L: a fresh filter; a touch-down stops any glide
			previewTouch(t,mode,true);
		}
		if(t.inuse==usage_id&&t.down==M_DOWN)num++;
	}
	if(num>1&&!(TOUCH_LOOK_MUTATE&TL_MUT_MULTI)){
		for(int i=0;i<MAX_TOUCHES;i++){
			// L.7: a look already latched keeps looking when another finger lands (a tap to
			// build while dragging); only the fingers still inside their slop give up the camera.
			if(touches[i].inuse==usage_id&&touches[i].down==M_DOWN&&
			   (!touches[i].looklatched||(TOUCH_LOOK_MUTATE&TL_MUT_CLEARLATCH))){
				touches[i].movecam=false;
			}
		}
	}
	for(int i=0;i<MAX_TOUCHES;i++){
		itouch& t=touches[i];
		if(t.inuse!=usage_id||t.down!=M_RELEASE)continue;
		float dyaw,dpitch;
		// Stage L: a look ending turns by the motion its last frame delivered (the look loop below
		// comes too late for it) plus the smoothing remainder.
		if(t.movecam&&t.looklatched){
			touchlook_end(i,&t,&dyaw,&dpitch);
			turn(dyaw,dpitch);
		}
		t.down=M_NONE;
		t.inuse=0;
		if(!t.placeBlock)continue;
		if(mode==MODE_CAMERA)World::getWorld->hud->take_screenshot=true;
		else if(mode==MODE_SELECT)BuildTools::tap(t);
		else if(mode==MODE_BUILD||editsBlocks(mode))tap(t,mode);
	}
	{   // Stage L: an opt-in glide after a look ends (TOUCH_LOOK_GLIDE); a touch-down stops it
		float dyaw,dpitch;
		touchlook_glide(etime,&dyaw,&dpitch);
		turn(dyaw,dpitch);
	}
	for(int i=0;i<MAX_TOUCHES;i++){
		itouch& t=touches[i];
		// Stage L: a latched look also runs on frames with no new event, so smoothing settles.
		if(t.inuse==usage_id&&(t.moved||(t.movecam&&t.looklatched&&t.down==M_DOWN))){
			if(t.movecam)lookTouch(i,t,etime);
			else previewTouch(t,mode,false);
		}
	}
}

// Turns the view by a look's degrees; Invert look flips both axes.
void Player::turn(float dyaw,float dpitch){
	if(invertcam){ yaw-=dyaw; pitch-=dpitch; }
	else{ yaw+=dyaw; pitch+=dpitch; }
}

// The jump half of a jump-build is up: place the block as soon as the player is clear of it.
void Player::placeJumpBuild(int mode){
	// A hand switched since the tap drops the build: the new one may be a tool, never a block.
	const Hud* h=World::getWorld->hud;
	if(vel.y>0&&jumping&&!onground&&mode==MODE_BUILD&&h->blocktype==buildtype&&h->block_paintcolor==buildpaint){
		if(test(buildpoint.x,buildpoint.y,buildpoint.z,1))return;
		Resources::getResources->playSound(trait_buildSound(h->blocktype));   // K.2-1
		MpWorld::intentBuild(buildpoint.x,buildpoint.z,buildpoint.y);   // MP.4: an intent site
	}
	jumpandbuild=false;
}

// What touch `t` would build or hit where it is now. `down`: it has just landed (a drag leaves a build preview's clock running).
void Player::previewTouch(itouch& t,int mode,bool down){
	if(mode==MODE_BUILD){
		const Point3D point=findWorldCoords(t.my,t.mx,FC_PLACE);
		if(point.x==-1||!pickPlaceable(point,fwc_cell))return;   // FIX.3: a miss is sky, or inside stone
		const int type=World::getWorld->hud->blocktype;
		setPreview(t,point,fwc_cell,hud_picker_is_tool(type)?TYPE_NONE:type);
		if(down)t.etime=0;
	}else if(editsBlocks(mode)){
		const Point3D point=findWorldCoords(t.my,t.mx,FC_DESTROY);
		if(point.x==-1||World::getWorld->terrain->getLand(point.x,point.z,point.y)==TYPE_NONE)return;
		setPreview(t,point,fwc_cell,TYPE_CLOUD);
		t.etime=0;
	}
}

// One frame of a touch that turns the camera (Classes/TouchLook.h). One slop, in window points, for tap and look:
// a wiggle inside it is a tap and turns nothing. Crossing it ends the tap and latches the look until release.
void Player::lookTouch(int slot,itouch& t,float etime){
	t.moved=false;
	const float slop=touchlook_slop_engine_pts();
	const float ex=t.lfx-t.ffx;
	const float ey=t.lfy-t.ffy;
	const bool outside=fabsf(ex)>slop||fabsf(ey)>slop;
	if(outside&&!(TOUCH_LOOK_MUTATE&TL_MUT_NOCLEAR))t.placeBlock=false;
	const bool lookOutside=(TOUCH_LOOK_MUTATE&TL_MUT_NOSLOP)?(ex!=0||ey!=0):outside;
	if(!lookOutside&&(!t.looklatched||(TOUCH_LOOK_MUTATE&TL_MUT_UNLATCHED))){
		touchlook_discard(slot,&t);   // no jump on crossing
		return;
	}
	if(!t.looklatched){
		// Only the travel past the slop's edge turns, so crossing it does not jump.
		const float s=(TOUCH_LOOK_MUTATE&TL_MUT_NOSLOP)?0:slop;
		const float ox=ex>s?ex-s:(ex<-s?ex+s:0);
		const float oy=ey>s?ey-s:(ey<-s?ey+s:0);
		t.ldx-=ox;
		t.ldy-=oy;
		touchlook_discard(slot,&t);
		t.ldx=ox;
		t.ldy=oy;
		t.looklatched=true;
	}
	float dyaw,dpitch;
	touchlook_step(slot,&t,etime,&dyaw,&dpitch);
	turn(dyaw,dpitch);
}

// A tap on a creature (findWorldCoords' fwc_result): pick it up, hit, paint or burn it.
void Player::tapCreature(int mode){
	if(mode==MODE_BUILD)PickupModel(fwc_result);
	else if(mode==MODE_MINE)HitModel(fwc_result,pos);
	else if(mode==MODE_PAINT){
		Resources::getResources->playSound(S_PAINT_BLOCK);
		ColorModel(fwc_result,World::getWorld->hud->paintColor);
	}else if(mode==MODE_BURN){
		Resources::getResources->playSound(S_ATTEMPT_FIRE);
		BurnModel(fwc_result);
	}
}

// Paint mode's tap on nothing paints the sky.
static void tapSky(){
	Hud* hud=World::getWorld->hud;
	if(SkyCycle::enabled()){   // DN.6 (U4): the clock owns the sky; region colours stay saved
		hud->sb->setStatus("The day/night cycle is on: it sets the sky. Turn it off in Settings > Gameplay to paint it.",3);
	}else if(!MpWorld::active()){   // MP.3a: no sky paint in a session (no wire form)
		Resources::getResources->playSound(S_PAINT_BLOCK);
		paintSky(hud->paintColor);
	}
}

// Build at a picked voxel; under the player's own feet, jump first and place on the way up (placeJumpBuild).
void Player::tapBuild(const Point3D& point){
	Hud* hud=World::getWorld->hud;
	if(!test(point.x,point.y,point.z,1)){
		Resources::getResources->playSound(trait_buildSound(hud->blocktype));   // K.2-1
		MpWorld::intentBuild(point.x,point.z,point.y);   // MP.4: an intent site
	}else if(pitch<-50&&onground&&!jumping&&!hud->m_jump&&getLandc2(point.x,point.z,point.y+2)<=0){
		hud->m_jump=true;
		jumpandbuild=true;
		buildpoint=point;
		buildtype=hud->blocktype;
		buildpaint=hud->block_paintcolor;
	}
}

// A tap in Build, Mine, Paint or Burn: one edit, or what the tapped creature or sky does instead.
void Player::tap(const itouch& t,int mode){
	Hud* hud=World::getWorld->hud;
	if(mode==MODE_BUILD){
		// K.2-5: a mod block chosen in the picker takes its palette id at this first placement.
		if(hud_picker_is_mod(hud->blocktype)&&!hud->resolveModBlock())return;
		if(hud_picker_is_tool(hud->blocktype)){
			// D.3c: a tool armed in the picker, never a block (and never a table index).
			if(hud->blocktype==HUD_TOOL_SIGN)SignTool::tap(t.mx,t.my,yaw);
			else if(hud->blocktype==HUD_TOOL_CMD)CmdTool::tap(t.mx,t.my); //D.4b
			return;
		}
	}
	const Point3D point=findWorldCoords(t.my,t.mx,mode==MODE_BUILD?FC_PLACE:FC_DESTROY);
	if(mode==MODE_BUILD&&hud->holding_creature&&hud->blocktype==TYPE_CLOUD){
		PlaceModel(hud->holding_creature-1);
		return;
	}
	if(fwc_result!=-1){
		tapCreature(mode);
		return;
	}
	if(point.x==-1){
		if(mode==MODE_PAINT)tapSky();
		return;
	}
	if(fwc_cell.m&&mode!=MODE_BURN){   // MB.4: a small cell
		smallEdit(mode,point,fwc_cell);
		return;
	}
	const int type=mode==MODE_BUILD?World::getWorld->terrain->getLand(point.x,point.z,point.y):getLandc(point.x,point.z,point.y);
	if(type==-1)return;
	if(mode==MODE_BUILD){
		if(buildsOver(type))tapBuild(point);
	}else if(mode==MODE_BURN){
		Resources::getResources->playSound(S_ATTEMPT_FIRE);
		MpWorld::intentBurn(point.x,point.z,point.y);   // MP.4: an intent site (E10)
		if(blockinfo[type]&IS_FLAMMABLE)Resources::getResources->playSound(type==TYPE_FIREWORK?S_FIREWORK_FUSE:S_FIRE_SUCCEED);
		else World::getWorld->effects->addSmoke(point.x,point.z,point.y);
	}else if(mode==MODE_MINE){
		if(trait_unbreakable(type))return;   // K.2-1
		Resources::getResources->playSound(trait_breakSound(type));
		MpWorld::intentMine(point.x,point.z,point.y);   // MP.4: an intent site
		eden_pad_rumble(EDEN_RUMBLE_BREAK,1);
	}else{
		Resources::getResources->playSound(type==TYPE_LIGHTBOX?S_CHANGE_LIGHT:S_PAINT_BLOCK);
		MpWorld::intentPaint(point.x,point.z,point.y,hud->paintColor);   // MP.4: an intent site
	}
}

Vector getFlowDirection(int x,int z,int y){
    Vector dir;
    dir.x=dir.y=dir.z=0;
    int dx[]={-1,1,0,0};
    int dz[]={0,0,1,1};
    
 
    
    if(getBaseType(getLandc(x,z,y+1))==TYPE_WATER)return dir;
    int type=getLandc(x,z,y);
    if(getBaseType(type)!=TYPE_WATER){
        for(int i=0;i<4;i++){
            if(getBaseType(getLandc(x+dx[i],z+dz[i],y))==TYPE_WATER){
                x+=dx[i];
                z+=dz[i];
                break;
            }
        }
        type=getLandc(x,z,y);
        if(getBaseType(type)!=TYPE_WATER)return dir;
    }
    int level=getLevel(type);
    int canflow[4];
    
    int n3=0;
    int n2=0;
    for(int i=0;i<4;i++){
        int ntype=getLandc(x+dx[i],z+dz[i],y);      
        if(getBaseType(ntype)==TYPE_WATER&&getLevel(ntype)<level){            
            canflow[i]=3;         
            n3++;
        }else if(ntype==0){
            canflow[i]=2;
            n2++;
        }else{
            canflow[i]=0;
        }
    }
    
    
    if(n3>0){
        for(int i=0;i<4;i++){
            if(canflow[i]==3){
                dir.x=dx[i];
                dir.z=dz[i];
                return dir;
            }
        }
    }
    if(n2>0){
        for(int i=0;i<4;i++){
            if(canflow[i]==2){
                dir.x=dx[i];
                dir.z=dz[i];
                return dir;
            }
        }
    }
    return dir;
    
    
    
}
static  bool lastjump;
static float ladderCount=0;
static float walkCount=0;
static bool ladderIsVine=false;
static bool lastOnIce;

void Player::takeDamage(float damage,int cause){
    if(NOCLIP_MODE)return;   // FM.2: noclip is invulnerable to every cause
    life-=damage;
    if(!dead)eden_pad_rumble(EDEN_RUMBLE_DAMAGE,.4f+damage);
    if(!health_option){
        if(life<.36){
            life=.36f;
        }
    }
    if(life<0){
        // H.6: by cause, not by comparing the damage float (creatures deal .333/.5, so the old
        // damage==.2f test made S_DEATH_BY_CREATURE unreachable).
        if(cause==DEATH_LAVA){
            Resources::getResources->playSound(S_DEATH_BY_LAVA);
        }else if(cause==DEATH_CREATURE){
            Resources::getResources->playSound(S_DEATH_BY_CREATURE);
        }else if(cause==DEATH_TNT){
            Resources::getResources->playSound(S_DEATH_BY_TNT);
        }
        dead=true;
        World::getWorld->hud->fade_out=0;
    }
    
}

bool Player::preupdate(float etime){
    // Crouch: ease boxheight toward its target (CROUCH_BOX_HEIGHT/STAND_BOX_HEIGHT) over
    // CROUCH_ANIM_TIME seconds, keeping the FEET (bot=pos.y-boxheight/2) planted by shifting pos.y
    // by half the per-frame height delta. Growing (standing up) is rate-limited by canFit() so that
    // releasing crouch under a 1-block ceiling just freezes the animation instead of snapping the
    // full-height box into the ceiling block — the old instant-toggle version popped the player
    // through the world here. Shrinking (crouching down) never collides with anything the player
    // wasn't already standing clear of, so it's never gated.
    bool wantCrouch=CROUCH_PAD||(CROUCH_ENABLED&&(CROUCH_HELD||World::getWorld->hud->m_crouch));
    float targetHeight=wantCrouch?CROUCH_BOX_HEIGHT:STAND_BOX_HEIGHT;
    if(boxheight!=targetHeight){
        float maxDelta=(STAND_BOX_HEIGHT-CROUCH_BOX_HEIGHT)*etime/CROUCH_ANIM_TIME;
        float newHeight;
        if(targetHeight<boxheight){
            newHeight=boxheight-maxDelta;
            if(newHeight<targetHeight)newHeight=targetHeight;
        }else{
            newHeight=boxheight+maxDelta;
            if(newHeight>targetHeight)newHeight=targetHeight;
            if(!canFit(newHeight))newHeight=boxheight;
        }
        if(newHeight!=boxheight){
            pos.y-=(boxheight-newHeight)/2.0f;
            boxheight=newHeight;
        }
    }
    crouching=(boxheight!=STAND_BOX_HEIGHT);
    if(life<0){
        flash=1;
        
    }else
    if(life<1){
        life+=.1*etime;
        flash=1-life;
    }else{
        flash=0;
    }
    
    if(dead){
        HidePlayerBody();   // H.12
        return true;
    }
    const bool split=this->update(etime);
    updateAmbience(etime);
    return split;
}

bool Player::update(float etime){
 
    float displacement=etime*sqrt(v_length2(vel));
    if(displacement>.1f&&1.0f/etime<500/*180*/){
        if(v_length2(vel)>JUMP_SPEED*15*JUMP_SPEED*15){
            NormalizeVector(&vel);
            vel=v_mult(vel,JUMP_SPEED*15);
        }
        this->update(etime/2.0f);
        this->update(etime/2.0f);
        return true;
    }
	static float gravity=GRAVITY;
    
    this->processInput(etime);
	
    
    if(yawanimation!=0){
        float dyaw=0;
        float edyaw=YAW_ANIM_SPEED*etime;
        if(yawanimation>0){
            if(yawanimation>edyaw){
                dyaw=edyaw;
                yawanimation-=edyaw;
            }else{
                dyaw=yawanimation;           
                yawanimation=0;
            }
            
            
        }else{
            if(yawanimation<-edyaw){
                dyaw=-edyaw;
                 yawanimation+=edyaw;
            }else{
                dyaw=yawanimation;           
                yawanimation=0;

            }
            
            
        }
        yaw+=dyaw;


    }
    // FM.2: noclip never calls move(), which is where collision, gravity, liquids, ladders,
    // pickups, portals, lava and footsteps all live.
    if(NOCLIP_MODE&&!NOCLIP_MUTATE_MOVE){
        noclipUpdate(etime);
        postMove(etime);
        return false;
    }
	Hud* hud=World::getWorld->hud;

	speed=hspeed=vspeed=0;	
	
		
            
            if(onIce||!onground){
                speed=walk_force.z*MOVE_SPEED/2;
                hspeed=walk_force.x*MOVE_SPEED/2;
            }else{
			speed=walk_force.z*MOVE_SPEED;
			hspeed=walk_force.x*MOVE_SPEED;
            }
            
		
	
    if(climbing){
        vspeed=speed*.66f;
        speed*=.66f;
        hspeed*=.66f;
        if(speed<0){
            speed=-speed;
        }
    }else if(onramp){
        
        speed*=1.2f;
        
    } else if(inLiquid){
            float f=speed;
            speed=f*cos(D2R(pitch));
            vspeed=f*sin(D2R(pitch));
            speed*=.66f;
            hspeed*=.66f;

            vspeed*=.66f;
    }else if(FLY_MODE){
        speed*=10*FLY_ACCEL_MULT;
        hspeed*=10*FLY_ACCEL_MULT;
    }
    
	if(yaw>=360)yaw-=360;
	if(yaw<=-360)yaw+=360;
	if(pitch<=-80)pitch=-80;
	if(pitch>=80)pitch=80;
	float cosYaw=cos(D2R(yaw));
	float sinYaw=sin(D2R(yaw));
	float cosYaw90=cos(D2R(yaw+90));
	float sinYaw90=sin(D2R(yaw+90));
	accel.x=cosYaw*speed;
	accel.z=sinYaw*speed;	
	accel.x+=cosYaw90*hspeed;
	accel.z+=sinYaw90*hspeed;
    if(!onIce&&!inLiquid&&!climbing&&onground&&speed>hspeed){
        int x=pos.x+cosYaw*1.25f;
        int z=pos.z+sinYaw*1.25f;
        int y=pos.y-boxheight/2+.01;
        int type=getLandc2(x,z,y);
        if(autojump_option&&onground&&!jumping&&!World::getWorld->hud->m_jump&&type!=TYPE_NONE&&!trait_climbable(type)&&type!=TYPE_FLOWER&&type!=TYPE_LAVA&&type!=TYPE_GOLDEN_CUBE&&!(blockinfo[type]&IS_DOOR)&&type>0&&!(type>=TYPE_STONE_RAMP1&&type<=TYPE_ICE_SIDE4)&&!(blockinfo[type]&IS_WATER)&&getLandc2(x,z,y+1)<=0&&(type!=TYPE_CUSTOM||hostTopRowFull(world->terrain->hostAt(x,z,y)))){
            // K.2-2: climbables (ladder, vine) never trigger an autojump
            
            if(getLandc2(x,z,y+2)<=0&&getLandc2(pos.x,pos.z,pos.y+2)<=0&&speed>18){
               hud->m_jump=true;
            }
        }
            
    }
    if(hud->m_jump)
	{
		if ((lastjump!=true && !jumping)||climbing){
            if(vel.y<JUMP_SPEED)
                vel.y=JUMP_SPEED;
            if(onground){
                vel.x*=.9;
                vel.z*=.9;
                Resources::getResources->playSound(S_JUMP);   // H.6: the shipped player_jump_1/2
            }
			jumping=true;
            climbing=false;
		}
		
	}
    lastjump=jumping;

    accel.y=0;
    Vector vlateral=MakeVector(vel.x,0,vel.z);
    if(!FLY_MODE)
    if(v_length2(vlateral)>max_walk_speed*max_walk_speed){
        if(jumping||(!onground&&!onIce)){
            if(sign(vel.x)==sign(accel.x))
            accel.x=0;
            if(sign(vel.z)==sign(vel.z))
            accel.z=0;
        }else if(!onIce&&onground&&max_walk_speed!=0){
        NormalizeVector(&vel);
        vel.x*=max_walk_speed;
        vel.z*=max_walk_speed;
        vel.y*=max_walk_speed;
        }
    }
        
        
   
    
    if(!onIce&&(onground||climbing)){
        vel.x*=PLAYER_GROUND_FRICTION;
        vel.z*=PLAYER_GROUND_FRICTION;
    }else if(onIce&&onground){
        vel.x*=.99;
        vel.z*=.99;
    }else if(inLiquid){
        vel.x*=.95;
        vel.z*=.95;
        
        Vector flowdir=getFlowDirection(pos.x,pos.z,pos.y-boxheight/2+.01);
        vel.x+=flowdir.x*FLOW_SPEED*etime;
        vel.z+=flowdir.z*FLOW_SPEED*etime;
        
    }else if(FLY_MODE){
        float drag=.995f+(.80f-.995f)*FLY_BRAKING;
        if(FLY_BRAKING>0)drag=powf(drag,etime*60);   // stock path stays per-frame so default is bit-identical
        vel.x*=drag;
        vel.z*=drag;
        if(FLY_MAX_SPEED>0){
            float l2=vel.x*vel.x+vel.z*vel.z;
            if(l2>FLY_MAX_SPEED*FLY_MAX_SPEED){
                float k=FLY_MAX_SPEED/sqrtf(l2);
                vel.x*=k;
                vel.z*=k;
            }
        }
    }
    
    if(climbing){
       
        accel.y+=vspeed;
        if(accel.y==0||sign(accel.y)!=sign(vel.y)){
            vel.y=0+sign(vel.y)/1000.0f;
        }
        if(absf(vel.y)>0.5f){
            ladderCount+=etime;
            if(ladderCount>=.4f){
                ladderCount=0;
                Resources::getResources->playSound(ladderIsVine?S_VINE:S_LADDER);
            }
        }else{
            ladderCount=0;
        }
    }
    else if(inLiquid){
       
        accel.y+=vspeed;
        accel.y+=gravity/3;
    
        if(vel.y>JUMP_SPEED/4)
        vel.y=JUMP_SPEED/4;
        if(vel.y<-JUMP_SPEED*2)
            vel.y=-JUMP_SPEED*2;
    }else if(FLY_MODE){
        vel.y=0;
        if(FLY_UP||World::getWorld->hud->m_flyup){
            vel.y+=JUMP_SPEED*3*FLY_VERTICAL_MULT;
            
        }if (FLY_DOWN||World::getWorld->hud->m_flydown) {
            vel.y+=-JUMP_SPEED*3*FLY_VERTICAL_MULT;
            
        }
    }
    else{
        if(onground)
            accel.y+=-gravity/2;
        else
            accel.y+=-gravity;
    }
	
	lpos.x=pos.x;
	lpos.y=pos.y;
	lpos.z=pos.z;
    this->move(etime);
    postMove(etime);
    return false;
}

// The edge wall round the bundled map.
void Player::keepOnMap(){
    // X.6: worlds with data outside the bundled square (post-2.1 clients) have no edge wall.
    // H.4: a Classic world made "2880 square" has the same wall (its land ends there).
    TerrainGenerator* tg=World::getWorld->terrain->tgen;
    if((tg->LEVEL_SEED==DEFAULT_LEVEL_SEED&&!World::getWorld->fm->worldUnbounded)||
       (tg->LEVEL_SEED!=0&&tg->classicState==TerrainGenerator::CLASSIC_STATE_SET&&tg->classic.size==1)){
        if(pos.x<4096*CHUNK_SIZE-GSIZE/2){
           pos.x=4096*CHUNK_SIZE-GSIZE/2;
        }else if(pos.x>=4096*CHUNK_SIZE+GSIZE/2){
            pos.x=4096*CHUNK_SIZE+GSIZE/2;
        }
        
        if(pos.z<4096*CHUNK_SIZE-GSIZE/2){
            pos.z=4096*CHUNK_SIZE-GSIZE/2;
        }else if(pos.z>=4096*CHUNK_SIZE+GSIZE/2){
            pos.z=4096*CHUNK_SIZE+GSIZE/2;
        }
    }
}

// The camera at the player's eye, or behind it in third person.
void Player::placeCamera(float etime){
	Camera* cam=world->cam;
	cam->px=pos.x;
	{   // MB.13: a step onto small blocks lifts the body at once and the eye catches up over EYE_STEP_TIME.
		// Only that lift counts: a ramp also changes pos.y while grounded, every frame, and must not lag the eye.
		if(FLY_MODE||!onground)player_eye_offset=0;
		else if(eyeWasGround)player_eye_offset-=eyeStepLift;
		eyeStepLift=0;
		eyeWasGround=onground;
		const float k=etime/EYE_STEP_TIME;
		player_eye_offset=k>=1?0:player_eye_offset*(1-k);
		if(fabsf(player_eye_offset)<0.002f)player_eye_offset=0;
	}
	cam->py=pos.y+3*boxheight/10+player_eye_offset;
	cam->pz=pos.z;
	cam->yaw=yaw;
	cam->pitch=pitch;
	cam->mode=THIRD_PERSON?CAMERA_VIEW:0;
	// H.12: here, not in Camera::update (which runs before preupdate and would see last frame's pos).
	cam->updateThirdPerson(etime);
}

// The third-person body.
void Player::poseBody(float etime){
	if(THIRD_PERSON){
		float hspeed2=vel.x*vel.x+vel.z*vel.z;
		int motion=(!onground&&!FLY_MODE)?PB_JUMP:(hspeed2>.25f?PB_WALK:PB_IDLE);
		UpdatePlayerBody(M_GREEN,MakeVector(pos.x,pos.y-boxheight/2,pos.z),yaw,motion,etime);
	}else{
		HidePlayerBody();
	}
}

// Held touches' preview clocks: Player::render draws a preview once its clock has run.
static void agePreviews(float etime){
	itouch* touches=Input::getInput()->getTouches();
	for(int i=0;i<MAX_TOUCHES;i++){
		if(touches[i].inuse==usage_id&&
		   touches[i].down==M_DOWN&&
		   touches[i].placeBlock&&
		   touches[i].previewtype!=TYPE_NONE){
			touches[i].etime+=etime;
		}
	}
}

// FM.2: everything a step does after move(), shared with the noclip branch: a change here reaches both paths.
void Player::postMove(float etime){
    keepOnMap();
    updateSkyColor2(this,false,etime);
    placeCamera(etime);
    poseBody(etime);
    agePreviews(etime);
}

// The first water or lava found up to 4 blocks away, from below the feet upwards and outwards at each height.
static void liquidAmbience(const Vector& pos){
    int x=pos.x;
    int z=pos.z;
    int y=pos.y;
    for(int h=-1;h<=2;h++){
        for(int size=0;size<5;size++){
            for(int xx=x-size;xx<=x+size;xx++){
                for(int zz=z-size;zz<=z+size;zz++){
                    int type=getLandc2(xx,zz,y+h);
                    if(type>=0&&blockinfo[type]&(IS_WATER|IS_LAVA)){
                        Resources::getResources->soundEventProximity(blockinfo[type]&IS_WATER?AMBIENT_RIVER:AMBIENT_LAVA,
                                                                     MakeVector(xx+.5f,y+h+.5f,zz+.5f));
                        return;
                    }
                }
            }
        }
    }
    Resources::getResources->soundEventProximity(AMBIENT_NONE,pos);   // none near: the layer fades out by itself
}

// Portals keep their own position registry (rare, and paired for teleport), so a linear scan of it is cheap.
static void portalAmbience(const Vector& pos){
    Vector portalPos=pos;
    bool foundPortal=World::getWorld->terrain->portals->nearestPortal(pos,&portalPos);
    if(foundPortal&&v_length2(v_sub(portalPos,pos))>15.0f*15.0f)foundPortal=false;
    Resources::getResources->soundEventPortalProximity(foundPortal,portalPos);
}

// Treasure cubes are plain voxels (TYPE_GOLDEN_CUBE) with no position registry, so this needs a real block scan: a single
// flat pass over the 15-block box, to find the true nearest, throttled to 4/sec (the ambience fade is slow enough that this
// reads as continuous). The heights match liquidAmbience's: a cube on the ground while the player stands a block or two above it
// (stairs, slopes, an adjacent block) needs that full window.
static void treasureAmbience(const Vector& pos,float etime){
    static float treasureScanTimer=0;
    static bool foundTreasure=false;
    static Vector treasurePos;
    treasureScanTimer-=etime;
    if(treasureScanTimer<=0){
        treasureScanTimer=.25f;
        int tx=pos.x,tz=pos.z,ty=pos.y;
        float bestd2=-1;
        foundTreasure=false;
        for(int h=-1;h<=2;h++){
            for(int xx=tx-15;xx<=tx+15;xx++){
                for(int zz=tz-15;zz<=tz+15;zz++){
                    if(getLandc2(xx,zz,ty+h)!=TYPE_GOLDEN_CUBE)continue;
                    const Vector cand=MakeVector(xx+.5f,ty+h+.5f,zz+.5f);
                    float d2=v_length2(v_sub(cand,pos));
                    if(!foundTreasure||d2<bestd2){
                        bestd2=d2;
                        treasurePos=cand;
                        foundTreasure=true;
                    }
                }
            }
        }
    }
    Resources::getResources->soundEventTreasureProximity(foundTreasure,treasurePos);
}

// The bed of a region of the bundled map (AMBIENT_OPEN: none of its own).
static int regionBed(int px,int pz){
    if(px==0)return pz==0?AMBIENT_SNOWMOUNTAIN:pz==1?AMBIENT_PYRAMID:pz==2?AMBIENT_OASIS:AMBIENT_OPEN;
    if(px>3)return AMBIENT_OPEN;
    if(pz==0)return AMBIENT_GRASSBADLANDS;
    if(px==3)return pz==1?AMBIENT_GRASSBADLANDS:pz==2?AMBIENT_MARSHBADLANDS:pz==3?AMBIENT_LAVABADLANDS:AMBIENT_OPEN;
    return pz==3?AMBIENT_BEACH:AMBIENT_OPEN;
}

// The bed below the sky: the cave, a region's own, or the open one, which the night loop replaces at night.
static void landBed(const Vector& pos){
    if(pos.y<15){
        Resources::getResources->soundEventBed(AMBIENT_CAVE,MakeVector(pos.x,6,pos.z));
        return;
    }
    int px,pz;
    int bed=eden_default_region(pos.x,pos.z,&px,&pz)?regionBed(px,pz):AMBIENT_OPEN;
    if(bed==AMBIENT_OPEN&&nightAmbienceEnabled&&sky_isNight())bed=AMBIENT_NIGHT;
    Resources::getResources->soundEventBed(bed,pos);
}

// The four ambience layers (docs/resources-and-audio.md), once a frame, from where the frame's last step left the player.
void Player::updateAmbience(float etime){
    Resources* res=Resources::getResources;
    const bool underwater=World::getWorld->hud->underLiquid;
    if(underwater||pos.y>T_HEIGHT-9){
        if(underwater)res->soundEventBed(AMBIENT_UNDERWATER);
        else res->soundEventBed(AMBIENT_SKYHIGH,MakeVector(pos.x,T_HEIGHT-1,pos.z));
        // AUD.3b: no proximity scans here, so switch those layers off or they freeze.
        res->soundEventProximity(AMBIENT_NONE,pos);
        res->soundEventPortalProximity(false,pos);
        res->soundEventTreasureProximity(false,pos);
        return;
    }
    liquidAmbience(pos);
    portalAmbience(pos);
    treasureAmbience(pos,etime);
    landBed(pos);   // whatever is near: lava can sound inside a cave's bed
}

extern Vector colorTable[256];
static bool endClimb=false;
static bool lastInLiquid;
static bool hitLadder=false;      // vertc: the player moves against a climbable block
static bool ladderExists=false;   // vertc: one is within reach
// vertc()'s boxes are relative to the world's chunk offset: smaller numbers, finer floats.
static float poffsetx=0;
static float poffsetz=0;

static bool isRamp(int type){ return type>=TYPE_STONE_RAMP1&&type<=TYPE_ICE_RAMP4; }
static bool isIceRamp(int type){ return type>=TYPE_ICE_RAMP1&&type<=TYPE_ICE_RAMP4; }

// The deepest overlap a pass of vertc() has found: the block's type and the way out of it.
struct Player::Push{
    int type=0;
    Vector mtd=MakeVector(0,0,0);
    void deepen(int t){   // from collidePolyhedra's answer
        if(v_length2(minTranDist)>v_length2(mtd)){
            type=t;
            mtd=minTranDist;
        }
    }
};
// MB.5: what is low enough to step onto: the highest one's lift and, should the lift be refused, the push they owe (as a wall).
struct Player::StepUp{
    float lift=0;
    Push push;
};

static bool ladderInReach(float left,float right,float front,float back,float bot,float top){
    for(int x=(int)(left-.5f);x<=(int)(right+.5f);x++){
        for(int z=(int)(front-.5f);z<=(int)(back+.5f);z++){
            for(int y=(int)(bot);y<=(int)(top+.5f);y++){
                int type=getLandc2(x,z,y);
                if(type>0&&trait_climbable(type))return true;   // K.2-1
            }
        }
    }
    return false;
}

// Is the overlap collidePolyhedra just found a sideways one with something whose top, `rise` above the feet, can be stepped onto?
bool Player::canStep(float rise){
    const float highest=.52f;   // 1/2, and the little that gravity sinks the feet into the floor each step
    return !FLY_MODE&&!inLiquid&&minTranDist.y==0&&rise>0&&rise<=highest;
}

// Does a small cell carry the player? (bot: their feet.)
bool Player::onSmallBlock(float bot){
    const float left=pos.x-boxbase/2,right=pos.x+boxbase/2,front=pos.z-boxbase/2,back=pos.z+boxbase/2;
    const int y=(int)floorf(bot-.05f);
    for(int x=(int)left;x<=(int)right;x++)for(int z=(int)front;z<=(int)back;z++)
        if(getLandc2(x,z,y)==TYPE_CUSTOM&&hostOverlaps(world->terrain,x,z,y,left,right,front,back,bot-.05f,bot))return true;
    return false;
}

// A block with a flat top to step onto (not a slope, a door, a portal, a liquid or something climbed).
static bool isStepBlock(int type){
    return !(blockinfo[type]&(IS_RAMP|IS_SIDE|IS_RAMPORSIDE|IS_LIQUID|IS_LAVA|IS_DOOR|IS_PORTAL))&&type!=TYPE_GOLDEN_CUBE&&!trait_climbable(type);
}

// MB.5: a small-block host collides as one box per non-air cell; a cell no higher than 1/2 above the feet is stepped onto.
void Player::collideHost(int x,int z,int y,float bot,Push& push,StepUp& step){
    const SmallHost* hh=world->terrain->hostAt(x,z,y);
    if(!hh)return;
    const float cs=1.0f/hh->n;
    for(int cx=0;cx<hh->n;cx++)for(int cz=0;cz<hh->n;cz++)for(int cy=0;cy<hh->n;cy++){
        const int ct=hh->type(sh_index(hh->n,cx,cz,cy));
        if(ct<=0)continue;
        const float cx0=x+cx*cs,cz0=z+cz*cs,cy0=y+cy*cs;
        const float bx0=cx0-poffsetx,bx1=cx0+cs-poffsetx,bz0=cz0-poffsetz,bz1=cz0+cs-poffsetz;
        // A cell apart from the player's box cannot collide: for two boxes the test's axes are x, y, z
        const Vector &lo=pbox.points[0],&hi=pbox.points[6];
        if(bx0>hi.x||bx1<lo.x||bz0>hi.z||bz1<lo.z||cy0>hi.y||cy0+cs<lo.y)continue;
        Polyhedra cbox=makeBox(bx0,bx1,bz1,bz0,cy0,cy0+cs);
        if(!collidePolyhedra(pbox,cbox))continue;
        const float rise=cy0+cs-bot;
        if(canStep(rise)){
            if(rise>step.lift)step.lift=rise;
            step.push.deepen(ct);
            continue;
        }
        push.deepen(ct);
    }
}

void Player::touchWater(int x,int z,int y){
    if(!lastInLiquid&&minTranDist.y>0&&vel.y<-5){
        lastInLiquid=true;
        Resources::getResources->playSound(vel.y<-8?S_SPLASH_BIG:S_SPLASH_SMALL);
    }
    inLiquid=true;
    const int color=world->terrain->getColor(x,z,y);
    Vector clr=colorTable[color];
    if(color==0){
        clr.x=(float)blockColor[TYPE_WATER][0]/255;
        clr.y=(float)blockColor[TYPE_WATER][1]/255;
        clr.z=(float)blockColor[TYPE_WATER][2]/255;
    }
    World::getWorld->hud->liquidColor=clr;
}

static void takeGoldenCube(int x,int z,int y){
    Terrain* ter=World::getWorld->terrain;
    Hud* hud=World::getWorld->hud;
    hud->goldencubes++;
    hud->flash=.95f;
    Resources::getResources->playSound(S_TREASURE_PICKUP);
    const int color=ter->getColor(x,z,y);
    const uint8_t* c=blockColor[TYPE_GOLDEN_CUBE];
    hud->flashcolor=color==0?MakeVector(c[0]/255.0f,c[1]/255.0f,c[2]/255.0f):colorTable[color];
    ter->updateChunks(x,z,y,TYPE_NONE);
}

// Is the player coming in by the portal's open side? (bot: their feet.)
static bool throughPortalFront(int type,int x,int z,int y,float bot){
    if(!(absf(v_length2(minTranDist))>.000000000001))return false;
    const float eps=.000000000001;
    if(type==TYPE_PORTAL_TOP){
        type=getLandc2(x,z,y-1);
        if(bot+.1f>y)type=-1;
    }
    return (type==TYPE_PORTAL1&&minTranDist.z<-eps)||(type==TYPE_PORTAL2&&minTranDist.x>eps)||
           (type==TYPE_PORTAL3&&minTranDist.z>eps)||(type==TYPE_PORTAL4&&minTranDist.x<-eps);
}

// Collides the player's box with one whole block: what touching it does, then its push.
void Player::collideBlock(int type,int x,int z,int y,float bot,Push& push,StepUp& step){
    Polyhedra shape;
    if(blockinfo[type]&IS_DOOR){
        Terrain::DoorPanel p;
        if(!world->terrain->doorBlocks(x,z,y,&p))return;
        shape=makeBox(p.x0-poffsetx,p.x1-poffsetx,p.z1-poffsetz,p.z0-poffsetz,y,y+1);
    }else
        shape=blockShape(type,x-poffsetx,x+1-poffsetx,z+1-poffsetz,z-poffsetz,y,y+1);
    if(!collidePolyhedra(pbox,shape))return;

    // K.2-1. Standing on top of a ladder without climbing is not a hit.
    if(trait_climbable(type)&&(accel.x!=0||vspeed!=0||accel.z!=0)&&!(vspeed==0&&y+1<bot+.05f))hitLadder=true;
    if(blockinfo[type]&IS_WATER){
        touchWater(x,z,y);
        return;
    }
    if(type==TYPE_GOLDEN_CUBE){
        // MP.3a: in a session a streamed golden cube is scenery you walk through (the purse is per-world local state).
        if(MpWorld::active())return;
        takeGoldenCube(x,z,y);
    }else if(type==TYPE_FLOWER){
        return;
    }else if(blockinfo[type]&IS_PORTAL&&throughPortalFront(type,x,z,y,bot)){
        return;
    }
    // MB.15: from a small block a whole one is a step too. Only from there: a ramp's side and a jump keep their wall.
    const float rise=y+1-bot;
    if(canStep(rise)&&!jumping&&isStepBlock(type)&&onSmallBlock(bot)){
        if(rise>step.lift)step.lift=rise;
        step.push.deepen(type);
        return;
    }
    push.deepen(type);
}

// Lifts the player onto the step; under a low ceiling or against a wall behind it, it pushes like a wall instead.
void Player::stepUp(const StepUp& step,Push& push){
    const Vector& in=step.push.mtd;
    if(in.x==0&&in.z==0)return;   // only touched: nothing to climb yet, nothing to push
    // Room above is judged wider along the way in, so a wall the box only grazes this frame still stops the climb, and
    // narrower across it, so a wall the player leans on does not (far out a float steps by 1/128: 0 would still touch).
    const float pad=.02f;
    pos.y+=step.lift+.002f;
    if(boxBlocked(in.x!=0?pad:-pad,in.z!=0?pad:-pad)){
        pos.y-=step.lift+.002f;
        // Pressed deeper than that into a wall beside the step: out of the wall first, the next pass tries the step again.
        if(push.type&&push.mtd.y==0&&dotProduct(push.mtd,in)==0)return;
        if(v_length2(step.push.mtd)>v_length2(push.mtd))push=step.push;
    }else{
        eyeStepLift+=step.lift;
        if(vel.y<0)vel.y=0;
        onground=true;
        push.type=0;   // the lift replaced the sideways push
    }
}

// Moves the player out of a block, takes the speed into it away (lava and trampolines throw back), and lands them on its top.
void Player::pushOut(const Push& push){
    const bool fromTop=push.mtd.y>0;
    if(fromTop&&trait_slippery(push.type))onIce=true;   // K.2-1

    pos=v_add(pos,push.mtd);
    Vector normal=push.mtd;
    NormalizeVector(&normal);
    float n=dotProduct(vel,normal);
    if(blockinfo[push.type]&IS_LAVA){
        takeDamage(.08f,DEATH_LAVA);
        n*=1.8;
        Resources::getResources->playSound(S_LAVA_BURN);
        if(fromTop){
            if(n>-10&&n<0)n=-5;
            jumping=false;
        }
    }
    if(trait_bouncy(push.type)){   // K.2-1
        n*=2;
        Resources::getResources->playSound(S_BOUNCE);
        if(fromTop){
            if(n>-12&&n<0)n=-6;
            jumping=false;
        }
    }
    vel=v_sub(vel,v_mult(normal,n));

    if(!fromTop||(vel.y>0&&!isRamp(push.type)))return;
    if(isIceRamp(push.type))onIce=true;
    if(!onIce){
        onground=true;
        if(isRamp(push.type))onramp=true;
    }
    if(climbing){
        climbing=false;
        endClimb=true;
    }
    if(jumping||vel.y<-1.0f){
        const int landSound=trait_landSound(push.type);   // K.2-1
        if(landSound>=0&&!onIce)
            Resources::getResources->playSound(landSound);
        jumping=false;
    }
}

// After the first pass: start or stop climbing. `collided`: the type that pushed.
void Player::updateClimbing(int collided){
    if(!ladderExists)climbing=false;
    if(!endClimb&&hitLadder&&!inLiquid&&(speed>=0||climbing)){
        ladderIsVine=collided==TYPE_VINE;
        climbing=true;
    }
    endClimb=false;
}

// Collision: finds the deepest overlap with the blocks round the player, pushes out of it, and repeats (up to 10 times) until none is left.
bool Player::vertc(){
    nest_count++;
    if(nest_count>10){ nest_count--; return false;}
    const float bot=pos.y-boxheight/2;
    const float top=pos.y+boxheight/2;
    const float left=pos.x-boxbase/2;
    const float right=pos.x+boxbase/2;
    const float front=pos.z-boxbase/2;
    const float back=pos.z+boxbase/2;
    pbox=makeBox(left-poffsetx,right-poffsetx,back-poffsetz,front-poffsetz,bot,top);
    if(nest_count==1){
        hitLadder=false;
        ladderExists=ladderInReach(left,right,front,back,bot,top);
    }

    Push push;
    StepUp step;
    for(int x=(int)left;x<=(int)(right+.5f);x++){
        for(int z=(int)front;z<=(int)(back+.5f);z++){
            for(int y=(int)bot;y<=(int)(top+.5f);y++){
                const int type=getLandc2(x,z,y);
                if(type<=0)continue;
                if(type==TYPE_CUSTOM)collideHost(x,z,y,bot,push,step);
                else collideBlock(type,x,z,y,bot,push,step);
            }
        }
    }
    if(step.lift>0)stepUp(step,push);
    if(push.type){
        pushOut(push);
        vertc();
    }
    if(nest_count==1){
        testbox=makeBox(left,right,back,front,bot,top);
        updateClimbing(push.type);
    }
    nest_count--;
    return push.type;
}

bool Player::checkCollision(){
    int bx=(int)roundf(pos.x/BLOCK_SIZE-.5f);
	int bz=(int)roundf(pos.z/BLOCK_SIZE-.5f);
	Terrain* ter=world->terrain;

	float bot=pos.y-boxheight/2;
	int bh=(int)floorf(bot/BLOCK_SIZE);
	for(int k=0;k<2;k++){
		int ih=bh+k;
		for(int i=0;i<3;i++){
			for(int j=0;j<3;j++){
				int cx=i+bx-1;
				int cz=j+bz-1;
				if(ter->getLand(cx ,cz ,ih)<=0){continue;}
                
               
                return true;
				
				
			}
		}
		
		
	}
   
    return false;

}
void Player::groundPlayer(){
    while(!checkCollision()&&pos.y>=0){
        pos.y-=1;
    }
    // B2: the cap used to be a literal 100 (T_HEIGHT+36 at the only height that existed). In a
    // 256-tall world a warp target above 100 would stop searching while still inside solid blocks
    // and leave the player embedded -- every portal/home warp comes through here.
    while(checkCollision()&&pos.y<=T_HEIGHT+36){
        pos.y+=1;
    }
}
// FM.2: is the player's box inside something vertc() would push it out of? Only the blocks the
// box overlaps (checkCollision()'s 3x3 would also count a wall beside the player). Liquids,
// flowers, open doors, portals, golden cubes and ladders/vines don't count, so leaving noclip under
// water stays under water.
bool Player::boxBlocked(float padX,float padZ,bool doors){
    const float rx=boxbase/2+padX,rz=boxbase/2+padZ;
    float bot=pos.y-boxheight/2;
    float top=pos.y+boxheight/2;
    for(int x=(int)floorf(pos.x-rx);x<=(int)floorf(pos.x+rx-.001f);x++){
        for(int z=(int)floorf(pos.z-rz);z<=(int)floorf(pos.z+rz-.001f);z++){
            for(int y=(int)floorf(bot);y<=(int)floorf(top-.001f);y++){
                int type=getLandc2(x,z,y);
                if(type<=0)continue;
                if(blockinfo[type]&(IS_LIQUID|IS_PORTAL))continue;
                if(blockinfo[type]&IS_DOOR){
                    Terrain::DoorPanel p;
                    if(!doors||!world->terrain->doorBlocks(x,z,y,&p)||!touches(p.x0,p.x1,p.z0,p.z1,y,y+1,padX,padZ))continue;
                }
                if(type==TYPE_FLOWER||type==TYPE_GOLDEN_CUBE||trait_climbable(type))continue;   // K.2-2: climbables pass
                if(type==TYPE_CUSTOM&&!hostOverlaps(world->terrain,x,z,y,pos.x-rx,pos.x+rx,pos.z-rz,pos.z+rz,bot,top))continue;
                return true;
            }
        }
    }
    return false;
}
// FM.2: leaving noclip inside solid pops straight up to air. Not groundPlayer(): its first loop
// drops the player to the floor, which would snap a mid-air exit down. A shut door doesn't count: vertc() pushes the
// player off its panel sideways, not two blocks up onto its top.
void Player::unstick(){
    bool moved=false;
    while(boxBlocked(0,0,false)&&pos.y<=T_HEIGHT+36){
        pos.y+=1;
        moved=true;
    }
    if(moved){   // SRC.0: momentum survives leaving noclip/fly; only a real unstick stops the player
        vel=MakeVector(0,0,0);
        lpos=pos;
    }
}
// FM.2: Srclike noclip. Velocity approaches the 3D wish direction (look pitch included)
// exponentially, so it is frame-rate independent and stops crisply when input stops.
void Player::noclipUpdate(float etime){
    if(yaw>=360)yaw-=360;
    if(yaw<=-360)yaw+=360;
    if(pitch<=-80)pitch=-80;
    if(pitch>=80)pitch=80;
    float cp=cos(D2R(pitch));
    Vector fwd=MakeVector(cos(D2R(yaw))*cp,sin(D2R(pitch)),sin(D2R(yaw))*cp);
    Vector right=MakeVector(cos(D2R(yaw+90)),0,sin(D2R(yaw+90)));
    float up=((FLY_UP||World::getWorld->hud->m_flyup)?1.0f:0.0f)-((FLY_DOWN||World::getWorld->hud->m_flydown)?1.0f:0.0f);
    // walk_force is only a direction here: the keyboard seam folds a frame-rate factor into its
    // length and the joystick passes a unit vector. The stick/sprint magnitude is in
    // max_walk_speed (setSpeed: walk_speed·SPEED_M·1.3), so 1 = normal, 1.3 = sprint/full stick.
    float fz=walk_force.z,fx=walk_force.x;
    float fl=sqrtf(fz*fz+fx*fx);
    float m=0;
    if(fl>.0001f){
        fz/=fl;fx/=fl;
        m=max_walk_speed/(SPEED_M*1.3f);
        if(m>1.3f)m=1.3f;
        if(m<0)m=0;
    }
    Vector wish;
    wish.x=(fwd.x*fz+right.x*fx)*m;
    wish.y=fwd.y*fz*m+up;
    wish.z=(fwd.z*fz+right.z*fx)*m;
    float wmax=m>1?m:1;   // diagonals and forward+rise are not faster
    float wl2=v_length2(wish);
    if(wl2>wmax*wmax){
        float k=wmax/sqrtf(wl2);
        wish.x*=k;wish.y*=k;wish.z*=k;
    }
    float target=NOCLIP_SPEED*FLY_ACCEL_MULT;
    float a=1-expf(-NOCLIP_RATE*etime);
    vel.x+=(wish.x*target-vel.x)*a;
    vel.y+=(wish.y*target-vel.y)*a;
    vel.z+=(wish.z*target-vel.z)*a;
    if(FLY_MAX_SPEED>0){
        float l2=v_length2(vel);
        if(l2>FLY_MAX_SPEED*FLY_MAX_SPEED){
            float k=FLY_MAX_SPEED/sqrtf(l2);
            vel.x*=k;vel.y*=k;vel.z*=k;
        }
    }
    accel=MakeVector(0,0,0);
    speed=hspeed=vspeed=0;
    onground=onramp=false;
    climbing=inLiquid=onIce=jumping=false;
    World::getWorld->hud->underLiquid=false;
    lpos=pos;
    pos.x+=vel.x*etime;
    pos.y+=vel.y*etime;
    pos.z+=vel.z*etime;
    if(pos.y<1){
        pos.y=1;
        if(vel.y<0)vel.y=0;
    }else if(pos.y>T_HEIGHT+8){
        pos.y=T_HEIGHT+8;
        if(vel.y>0)vel.y=0;
    }
}
static int icesound=0;


void Player::move(float etime){
	
	bool last=lastInLiquid=inLiquid;
    lastOnIce=onIce;
	inLiquid=false;
    onIce=false;
    World::getWorld->hud->underLiquid=false;
    
    Vector lvel=vel;
    vel.x+=accel.x*etime;
    vel.y+=accel.y*etime;
    vel.z+=accel.z*etime;

    if(climbing&&vel.y>CLIMB_SPEED)vel.y=CLIMB_SPEED;
    if(climbing&&vel.y<-CLIMB_SPEED)vel.y=-CLIMB_SPEED;
    if(climbing){
        if(vel.x>.30f)vel.x=.30f;
        if(vel.z>.30f)vel.z=.30;
        if(vel.x<-.30f)vel.x=-.30f;
        if(vel.z<-.30f)vel.z=-.30f;
    }
    if(onground){
        if(absf(vel.x)>.1f||absf(vel.z)>.1f)
        walkCount+=etime;
        float vv2=sqrtf(vel.x*vel.x+vel.z*vel.z);
        if(walkCount>.35+(6.0f-vv2)/12.0f){
            
          
            int x=pos.x;
            int z=pos.z;
            int y=pos.y-boxheight/2+.01;
            int collided=getLandc2(x,z,y-1);
            
            const int stepSound=trait_stepSound(collided);   // K.2-1
            if(stepSound>=0)
                Resources::getResources->playSound(stepSound);
           
            walkCount=0;

        }
        
    }
       
    
    float mag=0;
    mag=sqrt(v_length2(vel));
	pos.y+=vel.y*etime;
    pos.x+=vel.x*etime;
	pos.z+=vel.z*etime;
    nest_count=0;
    onground=false;
    onramp=false;
    poffsetx=World::getWorld->fm->chunkOffsetX*CHUNK_SIZE;
    poffsetz=World::getWorld->fm->chunkOffsetZ*CHUNK_SIZE;
    vertc();
    
    if(inLiquid)onIce=false;
    static float iceTimer=.15f;
    if(!onIce&&!lastOnIce){
        if(icesound!=0){
            iceTimer-=etime;
            if(iceTimer<0){
                Resources::getResources->stopSound(icesound);
                icesound=0;
                
            }
        }
    }
    if((vel.x!=0||vel.z!=0)&&(onIce)){
        Vector vdir=vel;
        Vector volddir=lvel;
        vdir.y=0;
        volddir.y=0;
        NormalizeVector(&vdir);
        NormalizeVector(&volddir);
        Vector crossp=crossProduct(vdir,volddir);

        if(absf(absf(crossp.y)-.707107f)<.00003f){
            if(crossp.y>0)yawanimation+=45;
            else yawanimation-=45;
            // This is the wedge/sideways-ramp auto-turn on ice: vdir/volddir realign within a
            // frame or two of a genuine turn, so this branch only fires once per turn event.
            Resources::getResources->playSound(S_ICE_TURN);

        }
        if(yawanimation>360)yawanimation-=360;
        if(yawanimation<-360)yawanimation+=360;


    }
    if(mag!=0&&onIce){
        // Speed buckets for which ice_slide_loop_*.caf plays -- thresholds are a heuristic off
        // max_walk_speed's ~5.85 (SPEED_M*1.3) baseline, since ice sliding has no speed cap and can
        // run well past it on long slopes.
        int iceBucket=(mag<4.0f)?S_ICE_LOOP_SLOW:((mag<8.0f)?S_ICE_LOOP_MEDIUM:S_ICE_LOOP_FAST);
        static int lastIceBucket=-1;
        static float iceBucketHoldTimer=0;
        if(iceBucketHoldTimer>0)iceBucketHoldTimer-=etime;
        if(!lastOnIce||(iceBucket!=lastIceBucket&&iceBucketHoldTimer<=0)){
            if(icesound!=0){
                Resources::getResources->stopSound(icesound);
                icesound=0;
            }
            icesound=Resources::getResources->playLoopedSound(iceBucket);
            lastIceBucket=iceBucket;
            // Debounce, not just a bucket check: the web port's playEffect (SimpleAudioEngine_
            // web.mm) fetches+decodes asynchronously before actually calling start(), so a
            // stop+restart within the same frame or two (mag hovering right on a threshold,
            // re-evaluated every frame) cancels the new voice before its fetch even resolves --
            // its id is already deleted from A.voices by the time the promise lands, so it never
            // audibly starts. That's why only whichever bucket mag stayed in longest (medium, in
            // practice) was ever actually heard, and why an occasional fast-bucket switch that
            // *did* survive long enough to start sounded like a brief, quiet blip before flicking
            // back. Holding each bucket for at least .4s gives a freshly started voice time to
            // actually load and play before another switch can cancel it.
            iceBucketHoldTimer=.4f;
            iceTimer=.15f;
            lastOnIce=true;
        }
        float dp=dotProduct(lvel,vel);
        if(dp>0){
        NormalizeVector(&vel);
        vel.x*=mag;
        vel.z*=mag;
        vel.y*=mag;
        }else{
        }
    }else if(!onground){
       
    }else{
        if(onground&& accel.x==0&&accel.z==0&&v_length2(v_sub(pos,lpos))<.002&&mag<2){
            pos=lpos;
            vel.x=0;
            vel.z=0;
            vel.y=0;
        }
       // 
    }
    if(last){
        jumping=false;
    }
    int type=World::getWorld->terrain->getLand(pos.x
                                              ,pos.z
                                              ,pos.y+boxbase/2);
    // G.2s (UBSan): getLand answers -1 (invalid) outside the world, e.g. flying above it; stock read blockinfo[-1].
    if(type>=0&&blockinfo[type]&IS_WATER){
        World::getWorld->hud->underLiquid=true;
    }
    
    
    
    
    float cosYaw=cos(D2R(yaw));
	float sinYaw=sin(D2R(yaw));
    
    if((vel.x>0&&cosYaw<0)||(vel.x<0&&cosYaw>0)){
        cosYaw=cos(D2R(yaw+180));
        sinYaw=sin(D2R(yaw+180));
    }
	
	Vector dirv;

	dirv.x=cosYaw;
	dirv.z=sinYaw;	
    
    type=World::getWorld->terrain->getLand(pos.x +dirv.x/5.3f
                                              ,pos.z +dirv.z/5.3f
                                              ,pos.y+boxbase/2);
    if(type==TYPE_PORTAL_TOP){
        
        if(!inPortal){
            pos.x=pos.x+dirv.x/5.3f;
            pos.z=pos.z+dirv.z/5.3f;
            inPortal=true;
            Resources::getResources->playSound(S_ENTER_PORTAL);
            Vector2 ret=World::getWorld->terrain->portals->enterPortal(pos.x
                                             ,pos.y+boxbase/2
                                                                     ,pos.z,vel);
            
            World::getWorld->hud->flash=1;
            int color=World::getWorld->terrain->getColor(pos.x
                                             ,pos.z
                                             ,pos.y+boxbase/2);
            
            if(color==0){
                World::getWorld->hud->flashcolor=MakeVector(1.0,1.0,1.0);
            }else
            World::getWorld->hud->flashcolor=colorTable[color];
            
            pos.x=ret.x;
            pos.y=ret.y;
            pos.z=ret.z;
            vel.x=ret.x2;
            vel.y=ret.y2;
            vel.z=ret.z2;
            MpWorld::intentMine(pos.x,pos.z,pos.y);   // MP.4: the exit clears room, and says so in a session
            MpWorld::intentMine(pos.x,pos.z,pos.y-1);
            
        }
    }else inPortal=false;
    
	if(pos.y <-10){ //darn, popped out of bounds
		pos.y=T_HEIGHT+3;
        vel.y=0;
		
	}else if(pos.y>T_HEIGHT*3){
        if(vel.y>0)vel.y=0;
    }
    
}
extern Vector fpoint;

void Player::render(){
    Graphics::startPreview();
    
	// H.12: the fallback body, only when the creature PODs are not loaded (Creatures off, or no
	// GL_OES_matrix_palette until G.5b-5); otherwise RenderModels draws a Green in Model.cpp's PLAYER_BODY slot.
	// TYPE_CLOUD with buildsize -1 is what reaches Graphics::drawCube's player-box scale branch.
	if(THIRD_PERSON&&!PlayerBodyAvailable()){
	float bx= pos.x-boxbase/2;
	float by= pos.y-boxheight/2;
	float bz= pos.z-boxbase/2;
        
        // G.5b-4: drawCube is an R:: draw in startPreview's state; the body is drawn without culling
        // (was glDisable/glEnable(GL_CULL_FACE) around it; drawCube sets its own colour).
        R::State noCull = { R::B_ALPHA, true, true, false, 0.0f, 0.0f };
        R::setState(noCull);
        R::mv().push();
      
        Graphics::drawCube(bx,by,bz,TYPE_CLOUD,-1);
       
        R::mv().pop();

        noCull.cull = true;
        R::setState(noCull);
	}
    Input* input=Input::getInput();
	itouch* touches=input->getTouches();
	Pen::color(1.0, 1.0, 1.0, .4f);   // the shim's colour when no preview draws (unported code inherits it)
	
    bool drewPreview=false;
	for(int i=0;i<MAX_TOUCHES;i++){
		if(touches[i].inuse==usage_id&&
		   touches[i].down==M_DOWN&&
		   touches[i].placeBlock&&
		   touches[i].previewtype!=TYPE_NONE&&touches[i].etime>0){
            drewPreview=true;
            if(World::getWorld->hud->holding_creature&&touches[i].previewtype==TYPE_CLOUD&&World::getWorld->hud->mode==MODE_BUILD){
                PlaceModel(-1);
            }else{
                const int pd=touches[i].previewDiv;   // MB.4: at a small size the box is the cell
                const float cs=pd>1?1.0f/pd:0.0f;
                Graphics::drawCube((touches[i].preview.x+touches[i].previewcell[0]*cs)*BLOCK_SIZE
							  ,(touches[i].preview.y+touches[i].previewcell[1]*cs)*BLOCK_SIZE
							  ,(touches[i].preview.z+touches[i].previewcell[2]*cs)*BLOCK_SIZE
							  ,touches[i].previewtype
                              ,pd);
            }
        }
		
	}
    if(!drewPreview){
        PlaceModel(-2);
    }
    Graphics::endPreview();
	
	

}

