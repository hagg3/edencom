//
//  Hud.m
//  prototype
//
//  Created by Ari Ronen on 10/16/10.
//  Copyright 2010 __MyCompanyName__. All rights reserved.
//

extern bool pendingRespawnSound;
#include "Hud.h"
#include "DebugMenu.h"
#include "GLWidgets.h"
#include <algorithm>
#include <map>
#include <cstring>
#include "Globals.h"
#include "Frustum.h"
#include "TerrainGen2.h"


#include "Alert.h"
#include "GLDialog.h"
#include "NameTags.h"
#include "MpWorld.h"   // MP.3a: pause-menu gates
#include "ServerMenu.h"
#include "ChatFeed.h"   // MP.7: the feed and the chat button
#include "Menu.h"
#include "BlockTraits.h"   // K.2-1: per-type behaviour
#include "ContentPack.h"   // K.2-5: the Mods page
#include "BlockRegistry.h"
#include "Hotbar.h"
#include "ToolWheel.h"
#include "PassTimers.h"
#include "BuildTools.h"
#include "MapScreen.h"
#include "UseAction.h"
#include "ModScript.h"   // K.7-3b: the Mods page
// UX.8-3: applyHand / noteHand
#include "SmallPick.h"   // MB.4: the Build-size cycle
#include "BlockIcon.h"   // UX.8-1: the build button's block picture

// FM.3: fly state for the jump/crouch/cycle buttons (Player.cpp; fly_* are declared in Player.h)
extern bool FLY_ALLOWED;
static inline bool consoleBtnShown(){ return DEV_TOOLS_ALLOWED&&!MpWorld::active(); }
extern bool FLY_MODE;
int  fly_get_state();
void fly_cycle_state();

extern float SCREEN_WIDTH; 
extern float SCREEN_HEIGHT;
extern float P_ASPECT_RATIO;

static float HUDR_X= 427.0f;
static float HUD_BOX_SIZE= 45.0f;
static float HUDR_NUM= 5.0f;
static int BLOCK_ICON_SPACING =15;
static int BLOCK_ICON_SIZE =38;
static int COLOR_ICON_SPACING =9;
static int COLOR_ICON_SIZE =32;
// K.2-3: the two picker pages and hudBlocksMap (a picker cell's BT "second block" variant; -1 none)
// come from the stock pack's "picker_pages" and each block's "bt" (media/packs/eden/pack.json;
// ContentPack::commitStock -> setPickerPages at boot). Page 1 is the stock grid of 35 cells; page 2 is
// D.2p's 2026 second page in ID order, H.14's grass3, FT.1's weeds, then the sign and command tools.
static int hudBlocks[NUM_DISPLAY_BLOCKS];
extern "C" int hudBlocksMap[BLOCK_IDS]={};
static int hudBlocks2[NUM_PICKER_PAGE2_CELLS];
void Hud::setPickerPages(const std::vector<int>& page0,const std::vector<int>& page1){
    for(int i=0;i<NUM_DISPLAY_BLOCKS;i++) hudBlocks[i]=i<(int)page0.size()?page0[i]:TYPE_NONE;
    for(int i=0;i<NUM_PICKER_PAGE2_CELLS;i++) hudBlocks2[i]=i<(int)page1.size()?page1[i]:TYPE_NONE;
}
// K.2-5 (D13): the Mods pages. Cells are the loaded mod blocks whose pack says "picker": true, in load
// order, 35 to a page after the two stock pages; none in a multiplayer session (a session loads no packs).
static std::string s_modSel;          // the selected mod block's full name, kept across worlds
static bool s_smallConfirmed=false;    // MB.8: the first-small-block confirm was answered OK
static bool s_modConfirmed=false;     // this world's first-placement confirm was answered OK
static std::vector<int> modCells(){
    std::vector<int> v;
    if(MpWorld::active()) return v;
    const ContentPack::ModReport& r=ContentPack::modReport();
    if(r.session) return v;
    for(size_t i=0;i<r.blocks.size();i++) if(r.blocks[i].picker) v.push_back((int)i);
    return v;
}
int Hud::pickerPageCount(){
    const int n=(int)modCells().size();
    return NUM_PICKER_PAGES+(n+NUM_DISPLAY_BLOCKS-1)/NUM_DISPLAY_BLOCKS;
}
const std::string& Hud::modSelection(){ return s_modSel; }
std::string Hud::modCellName(int type){
    const ContentPack::ModReport& r=ContentPack::modReport();
    const int i=type-HUD_MOD_BASE;
    return (i>=0&&i<(int)r.blocks.size())?r.blocks[i].name:std::string();
}
static int mod_sentinel_of(const std::string& name){
    const ContentPack::ModReport& r=ContentPack::modReport();
    for(size_t i=0;i<r.blocks.size();i++) if(r.blocks[i].name==name) return HUD_MOD_BASE+(int)i;
    return -1;
}
int Hud::pickerCellCount(int page){
    if(page>=NUM_PICKER_PAGES){
        const int n=(int)modCells().size()-(page-NUM_PICKER_PAGES)*NUM_DISPLAY_BLOCKS;
        return n<0?0:(n>NUM_DISPLAY_BLOCKS?NUM_DISPLAY_BLOCKS:n);
    }
    return page==1?NUM_PICKER_PAGE2_CELLS:NUM_DISPLAY_BLOCKS;
}
int Hud::pickerCell(int page,int i){
    if(i<0||i>=pickerCellCount(page)) return -1;
    if(page>=NUM_PICKER_PAGES) return HUD_MOD_BASE+modCells()[(page-NUM_PICKER_PAGES)*NUM_DISPLAY_BLOCKS+i];
    return page==1?hudBlocks2[i]:hudBlocks[i];
}
// The cells of `page` into out[NUM_DISPLAY_BLOCKS]; returns the count.
static int page_cells(int page,int* out){
    const int n=Hud::pickerCellCount(page);
    for(int i=0;i<n;i++) out[i]=Hud::pickerCell(page,i);
    return n;
}
// SIGN landed with D.3c, CMD with D.4b. Both need a text prompt (a sign's text, a command block's
// script), so both stay veiled on a host with no GL text input (web, until 5.9's web text-input
// seam -- un-veiling there is this line's job); a veiled cell's tap does nothing.
bool Hud::pickerToolEnabled(int type){
    if(type==HUD_TOOL_SIGN||type==HUD_TOOL_CMD) return GLDialog::textEntryAvailable();
    return false;
}
// The BT ("second block") variant of a picker cell, -1 for none — and always -1 for a tool,
// which must never index hudBlocksMap.
static int picker_bt(int type){ return hud_picker_is_tool(type)?-1:hudBlocksMap[type]; }
static CGRect picker_hit(CGRect r){
    const float h=std::max((float)r.size.height,GLW::touchFloor());
    const float w=std::max((float)r.size.width,GLW::touchFloor());
    // Grown DOWNWARD only: centred, it would reach into the grid's last row and steal its taps.
    return CGRectMake(r.origin.x+(r.size.width-w)*0.5f,r.origin.y+r.size.height-h,w,h);
}
// K.2-3: the page a cell is on, from the pages themselves (was a hard-coded id list of page 2).
static int picker_page_of(int type){
    if(type>STOCK_BLOCK_MAX&&!hud_picker_is_tool(type)&&!s_modSel.empty()) type=mod_sentinel_of(s_modSel);   // a resolved mod id
    if(hud_picker_is_mod(type)){
        const std::vector<int> v=modCells();
        for(size_t i=0;i<v.size();i++) if(HUD_MOD_BASE+v[i]==type) return NUM_PICKER_PAGES+(int)i/NUM_DISPLAY_BLOCKS;
        return 0;
    }
    for(int i=0;i<NUM_PICKER_PAGE2_CELLS;i++) if(hudBlocks2[i]==type) return 1;
    return 0;
}

static int marginVert=10;
static int marginLeft=10;
static int marginLeft2=10-6;
Vector colorTable[256];





extern bool IS_WIDESCREEN;

void Hud::genColorTable(){
   
    int c;
    int r;
    c=r=0;
    colorTable[0].x=1.0f;
    colorTable[0].y=1.0f;
    colorTable[0].z=1.0f;
    for(int i=0;i<NUM_COLORS;i++){
		
		        float red,g,b;
        if(c==8){
            if(r==5)
                HSVtoRGB(&red,&g,&b,1,0,0.01f);
            else
                HSVtoRGB(&red,&g,&b,1,0,1.0f-r/5.0f);
        }else{
            float hu=c;
            if(c==2)
                hu-=.6f;
            if(r<3)
                HSVtoRGB(&red,&g,&b,360.0f*(float)hu/8,(float)(r+1)/3,1);
            else
                HSVtoRGB(&red,&g,&b,360.0f*(float)hu/8,1,1.0f-(float)(r-2)/4);
        }
        colorTable[i+1].x=red;
        colorTable[i+1].y=g;
        colorTable[i+1].z=b;
        
		c++;
		if(c>8){
			c=0;
			r++;
		}
	}

    
    
}
// ---------------------------------------------------------------------------------------------
// Stage 5.5 — the in-game (pause) menu on the GL widget kit.
// ---------------------------------------------------------------------------------------------
// The buttons (rresume/rsave/rhome/rmap/rcam/rsettings/rmods/rdebug/rexit) are hit rects, hit-tested by handlePickMenu():
// the claim on touch-down (inbox3, 4 pt of slop a side), the action on release (inbox2). layoutPauseMenu() places an
// alert-width window, Resume over a two-column grid of large buttons; renderMenuScreen() draws the art.
//
// Two actions are new, both from the DOM pause menu (web-port-final:web/public/eden-pausemenu.js): Resume, and
// Settings — the GL SettingsMenu as an in-game modal (World::update).
extern "C" int eden_get_hotbar_shown(void);       // Settings.cpp: Settings > Gameplay > Hotbar (UX.8-4)
extern "C" int eden_get_crosshair(void);           // Settings.cpp: Settings > Interface > Crosshair
extern "C" void eden_console_menu_open(void);      // Menu.cpp (C.3): opens ConsoleMenu over the world
#include "ActiveInput.h"
extern "C" int  eden_profile_touch_chrome(void);   // DisplayProfile.cpp (UX.3): hide the jump button on keyboard + mouse
extern "C" int  eden_chat_open(int slash);          // Menu.cpp (MP.7): the Console screen on its Chat tile

enum { PM_RESUME, PM_SAVE, PM_HOME, PM_MAP, PM_PHOTO, PM_SETTINGS, PM_MODS, PM_DEBUG, PM_QUIT, PM_COUNT };
static const char* kPauseLabels[PM_COUNT] = {
    "Resume", "Save game", "Warp home", "Map", "Take photo", "Settings", "Mods", "Debug", "Quit to menu"   // ui-label
};

struct HudPauseKit {
    GLW::Label  title;
    GLW::Button btn[PM_COUNT];
    CGRect      panel;
    CGRect      art[PM_COUNT];   // drawn rects; zero-width = not offered
    float       titleTop;
    float       builtU;   // u() the labels were set at: a point-space change re-sets them
    HudPauseKit() : art(), titleTop(0), builtU(0) { panel = CGRectMake(0, 0, 0, 0); }
};

Hud::Hud(){
    pauseKit=new HudPauseKit();

    fps=60;
	flash=-1;
    buildDiv=1;
    pickerBack=MODE_BUILD;
    flashcolor=MakeVector(1.0,1.0,1.0);
	hideui=false;
	ttime=0;
    blocktype_pressed=-1;
    pickerPage=0;
    justLoaded=1;
    inmenu=false;
    underLiquid=false;
    m_crouch=false;
    m_flyup=m_flydown=false;
    // G.2s (UBSan): stock never set these; Hud is heap-new'd, so update()'s first wasJumpPressed and
    // render()'s first take_screenshot test read garbage (a load of "190" as bool was the report).
    m_jump=false;
    take_screenshot=false;
    ruse.origin=CGPointMake(0,0);ruse.size=CGSizeMake(0,0);ruse.pressed=false;
    // G.5b-0 (--scene-shot found it): the same class. ObjC's alloc zeroed paintColor, so stock started
    // with no paint colour; heap garbage here drew the paint button in a random colour each launch.
    paintColor=0;
    fade_out=0;
	mode=MODE_MINE;
	blocktype=TYPE_BRICK;
    holding_creature=false;
    block_paintcolor=0;

    Hud::genColorTable();

    // Both of these size themselves from layoutForScreen() below (statusbar::pos is public, and
    // Joystick::layoutForScreen() moves the pad in from the safe left edge, I.2), so they are
    // constructed once here and merely repositioned on a later re-layout rather than being rebuilt.
	sb= new statusbar(CGRectMake(0,0,0,0));
    sb->useToast();   // N.5.11: every HUD message is the GL kit's toast (GLWidgets.h)
	joystick=new Joystick();

    this->layoutForScreen();
}

// Everything below used to live inline in the constructor above. It is unchanged arithmetic except
// where marked "adaptive point space": the original only ever ran against one of two hard-coded
// profiles (480x320 or 568x320 points), so a handful of offsets were hand-tuned constants for the
// wider of the two. Those now keep their stock value at exactly 568 points and split any width
// beyond it evenly, which is what makes a derived, window-shaped point space (web port: audit
// D1/D4) land the same UI in the same place instead of pinning it to the left edge.
void Hud::layoutForScreen(){
    // The margins are file-scope statics that the body below MUTATES (marginLeft2 += ...). Reset
    // them from their compile-time values first or a second call compounds the adjustment.
    marginVert=10;
    marginLeft=10;
    marginLeft2=10-6;

    // I.2: every edge-anchored element anchors to the SAFE rect (the screen less the island,
    // rounded corners and home bar; GLW::safeRect). With no insets sR/sT are SCREEN_WIDTH/HEIGHT
    // and s0x/s0y are 0, so every number below is the stock one.
    const CGRect safe=GLW::safeRect();
    const float s0x=safe.origin.x, s0y=safe.origin.y;
    const float sR=safe.origin.x+safe.size.width, sT=safe.origin.y+safe.size.height;

	HUDR_X=sR-HUD_BOX_SIZE-13;

	rjumprender.origin.x=HUDR_X;
	rjumprender.origin.y=s0y;
	rjumprender.size.width=45;
	rjumprender.size.height=45;
        rjumprender.origin.y+=23;
        rjumprender.origin.x-=17;
    
    rmenu.origin.x=s0x;
    rmenu.origin.y=sT-45;
    rmenu.size.width=45;
    rmenu.size.height=45;
    rchat.origin.x=s0x+50;   // MP.7
    rchat.origin.y=sT-45;
    rchat.size.width=45;
    rchat.size.height=45;
    rservermenu=rchat;
    rservermenu.origin.x+=50;
    rcons=rchat;   // the singleplayer console button takes the chat button's place
    rtools=rmenu;   // under the gear
    rtools.origin.y-=50;
    rsize=rtools;
    placeSizeButton();
    // FM.3: the jump, crouch/down and fly-cycle buttons sit HUD_FLY_GAP points apart. inbox2/inbox3 add
    // 4pt of slop on every side, so a gap under 8 made neighbouring hit rects overlap (a thumb hit
    // both); 10 leaves 2pt of dead zone. Hit rects equal the render rects (jump's runs on to the
    // screen edge and bottom, as stock).
    const float flyGap=10;
    rjumphit.origin.x=rjumprender.origin.x;
	rjumphit.origin.y=s0y;
	rjumphit.size.width=sR- rjumphit.origin.x;
	rjumphit.size.height=45+rjumprender.origin.y-s0y;

    // Crouch button: same icon as jump, drawn mirrored on the X axis, sitting just to its left.
    // While flying this slot is Fly down.
    rcrouchrender.origin.x=rjumprender.origin.x-45-flyGap;
    rcrouchrender.origin.y=rjumprender.origin.y;
    rcrouchrender.size.width=45;
    rcrouchrender.size.height=45;
    rcrouchhit.origin.x=rcrouchrender.origin.x;
    rcrouchhit.origin.y=s0y;
    rcrouchhit.size.width=45;
    rcrouchhit.size.height=45+rcrouchrender.origin.y-s0y;

    // FM.3 fly-mode cycle button, left of the crouch/down slot.
    rflyrender.origin.x=rcrouchrender.origin.x-45-flyGap;
    rflyrender.origin.y=rjumprender.origin.y;
    rflyrender.size.width=45;
    rflyrender.size.height=45;
    rflyhit.origin.x=rflyrender.origin.x;
    rflyhit.origin.y=s0y;
    rflyhit.size.width=45;
    rflyhit.size.height=45+rflyrender.origin.y-s0y;
    rflyrender.pressed=false;

	CGRect sbrect;
	sbrect.origin.x=s0x+20;
	sbrect.size.width=safe.size.width-40;
    
	sbrect.origin.y=s0y;
	sbrect.size.height=25;
	
    int roffy=3;
    // Adaptive point space: stock spread this four-button column PROPORTIONALLY down the right
    // edge — `k*SCREEN_HEIGHT/HUDR_NUM - HUD_BOX_SIZE - roffy` for k = 5,4,3,2. At the 320-point
    // height the engine was drawn for, that is a 64-point pitch running down from the top edge and
    // it reads as one toolbar; scaled into a taller point space the buttons stay 45 points but the
    // gaps grow with the screen, so it stops reading as a group. Keep the pitch the 320-point
    // layout had and anchor the column to the top edge, which is where it already sat (`k==5` is
    // flush against it). Identical to the stock arithmetic at SCREEN_HEIGHT==320.
    const float hudr_pitch=(float)IPHONE_HEIGHT/(HUDR_NUM);
    const float hudr_top=sT-(int)(HUD_BOX_SIZE)-roffy;
	rbuild.origin.x=HUDR_X;
	rbuild.origin.y=hudr_top-hudr_pitch*2;
	rbuild.size.width=rbuild.size.height=HUD_BOX_SIZE;
	rmine.origin.x=HUDR_X;
	rmine.origin.y=hudr_top-hudr_pitch;
	rmine.size.width=rmine.size.height=HUD_BOX_SIZE;
	rburn.origin.x=HUDR_X;
	rburn.origin.y=hudr_top;
	rburn.size.width=rburn.size.height=HUD_BOX_SIZE;
    rpaint.origin.x=HUDR_X;
	rpaint.origin.y=hudr_top-hudr_pitch*3+5;
	rpaint.size.width=rpaint.size.height=HUD_BOX_SIZE;
	int c=0;
	int r=0;
    if(IS_WIDESCREEN){
        marginLeft2+=57;

    }
    // Adaptive point space: the +57 above is the hand-tuned nudge that re-centred the 7-column
    // block/colour grid when the iPhone-5 profile added 88 points of width over the 480 one. Any
    // width past that profile is split evenly here, so the grid (and rpaintframe, which shares
    // marginLeft2) keeps the same position relative to the screen centre at any width, and 568
    // points still produces byte-identical numbers to the stock layout.
    // I.2: centred on the safe rect (the same centre while the insets are symmetric).
    marginLeft2+=(int)s0x;
    if(safe.size.width>IPHONE5_WIDTH)
        marginLeft2+=(int)((safe.size.width-IPHONE5_WIDTH)/2.0f);
	for(int i=0;i<NUM_DISPLAY_BLOCKS;i++){
		
		blockBounds[i].origin.x=7+BLOCK_ICON_SPACING+marginLeft2+(BLOCK_ICON_SPACING+BLOCK_ICON_SIZE)*c;
		blockBounds[i].origin.y=-3+sT-marginVert-BLOCK_ICON_SPACING-BLOCK_ICON_SIZE-
        (                                                                                                BLOCK_ICON_SPACING+BLOCK_ICON_SIZE)*r;									 ;
		blockBounds[i].size.height=BLOCK_ICON_SIZE;
		blockBounds[i].size.width=BLOCK_ICON_SIZE;

		c++;
		if(c>6){
			c=0;
			r++;
		}
	}
    // D.2p: the page strip, under the grid's last row: ◀ under the first column, ▶ under the
    // last, the page dots between them (renderBlockScreen). The grid itself is untouched, so page
    // 1's hit rects stay byte-identical (headless-display-profile-test pins them).
    {
        const CGRect first=blockBounds[NUM_DISPLAY_BLOCKS-7], last=blockBounds[NUM_DISPLAY_BLOCKS-1];
        const float h=22.0f;
        // I.2: never into the home-bar band; on a 320-point phone that eats into the 6-point gap.
        const float py=std::max((float)(first.origin.y-6.0f-h),s0y+std::max(0.0f,GLW::touchFloor()-h));   // the hit grows downward to the floor: keep it inside the safe rect
        pickerPrev=CGRectMake(first.origin.x,py,first.size.width,h);
        pickerNext=CGRectMake(last.origin.x,py,last.size.width,h);
    }

    c=r=0;
    for(int i=0;i<NUM_COLORS;i++){
		
		colorBounds[i].origin.x=5+4+COLOR_ICON_SPACING+marginLeft2+(COLOR_ICON_SPACING+COLOR_ICON_SIZE)*c;
		colorBounds[i].origin.y=(-5)+(-5)+sT-marginVert-BLOCK_ICON_SPACING-COLOR_ICON_SIZE-
        (                                                                                                COLOR_ICON_SPACING+COLOR_ICON_SIZE)*r;									 ;
		colorBounds[i].size.height=COLOR_ICON_SIZE;
		colorBounds[i].size.width=COLOR_ICON_SIZE;
        		c++;
		if(c>8){
			c=0;
			r++;
		}
	}
   	rhome.origin.y=rsave.origin.y=rexit.origin.y=rcam.origin.y=marginVert+26;
	int magic_number=40;
	
	rhome.origin.x=marginLeft+8*magic_number-30;
	rsave.origin.x=marginLeft+2*magic_number-30;
	rexit.origin.x=marginLeft+6*magic_number-30;
	rcam.origin.x=marginLeft+4*magic_number-30;
	rcam.size.width=rhome.size.width=rsave.size.width=rexit.size.width=45;
	rcam.size.height=rhome.size.height=rsave.size.height=rexit.size.height=45;
	sb->pos=sbrect;

	rpaintframe.origin.x=marginLeft2;
	rpaintframe.origin.y=marginVert+10;
	rpaintframe.size.width=402;
	rpaintframe.size.height=282;
    // Adaptive point space, and this one is not cosmetic. rpaintframe is the fixed 402x282 card
    // drawn BEHIND the colour swatch grid (and, via renderBlockScreen, behind the block grid). The
    // grids are anchored to the TOP of the screen — every one of their Y values is computed as
    // `SCREEN_HEIGHT - margins - ...` — while this constant Y anchors the card to the BOTTOM. At
    // 320 points the two coincide exactly, which is why the coupling was invisible for 15 years; at
    // any taller point space the card slides out from under its own contents and you get an empty
    // panel with a grid of swatches floating above it. Anchor it to the edge the grids use.
    if(sT>IPHONE_HEIGHT)
        rpaintframe.origin.y+=sT-IPHONE_HEIGHT;


    rmenuframe.origin.x=110;
  
	rmenuframe.origin.y=40;
	rmenuframe.size.width=SCREEN_WIDTH-200;
    
    if(IS_WIDESCREEN){
        rmenuframe.origin.x+=50;
        rmenuframe.size.width=SCREEN_WIDTH-300;
    }
	rmenuframe.size.height=SCREEN_HEIGHT-80;
    // Adaptive point space: the in-game menu panel is a fixed-size card, not a stretch-to-fit one
    // (its frame texture and its four buttons are all absolute sizes), so past the profile it was
    // drawn for it keeps that size and centres instead of growing to fill the screen.
    if(SCREEN_WIDTH>IPHONE5_WIDTH){
        rmenuframe.origin.x+=(SCREEN_WIDTH-IPHONE5_WIDTH)/2.0f;
        rmenuframe.size.width-=(SCREEN_WIDTH-IPHONE5_WIDTH);
    }
    if(SCREEN_HEIGHT>IPHONE_HEIGHT){
        rmenuframe.origin.y+=(SCREEN_HEIGHT-IPHONE_HEIGHT)/2.0f;
        rmenuframe.size.height-=(SCREEN_HEIGHT-IPHONE_HEIGHT);
    }
    layoutPauseMenu();
    if(joystick) joystick->layoutForScreen();   // I.2: the stick pad follows the safe left edge
}

void Hud::layoutPauseMenu(){
    using namespace GLW;
    ::Button* r[PM_COUNT]={&rresume,&rsave,&rhome,&rmap,&rcam,&rsettings,&rmods,&rdebug,&rexit};
    // MP.3a: a multiplayer session has no world file, no home and no thumbnail (engine plan §11), so
    // Save Game (which also sets home), Warp Home and Take Photo go the way Settings does without a GL screen.
    const bool session=MpWorld::active();
    auto hidden=[&](int k){ return (k==PM_DEBUG&&!DebugMenu::shown())||(k==PM_MODS&&!ModScript::modsPageAvailable())||(k==PM_MAP&&!MapScreen::available())||(session&&(k==PM_SAVE||k==PM_HOME||k==PM_PHOTO)); };
    int n=0;
    for(int k=0;k<PM_COUNT;k++) if(!hidden(k)) n++;
    const float pad=osPt(9), gap=osPt(6), titleH=osPt(36);
    const float artH=tok(TOK_BTN_L), pitch=std::max(artH+gap,touchFloor());
    const CGRect safe=menuRect();   // I.2: centred on the safe rect
    const float pw=std::min<float>(osPt(276),safe.size.width-osPt(12)), fullW=pw-pad*2.0f, colW=(fullW-gap)*0.5f;
    const int rows=1+n/2;                             // Resume, then the n-1 others in pairs
    const float ph=pad+titleH+artH+(rows-1)*pitch+pad;
    const float px=safe.origin.x+(safe.size.width-pw)*0.5f, py=safe.origin.y+(safe.size.height-ph)*0.5f;
    pauseKit->panel=CGRectMake(px,py,pw,ph);
    pauseKit->titleTop=py+ph-pad;
    const float top=py+ph-pad-titleH-artH;            // Resume's bottom edge
    // inbox2/inbox3 add 4pt of slop on every side, and handlePickMenu runs every matching action: the hit rects stay
    // over 8pt apart, pulled in from the art where the gap is narrower than that.
    const float ix=std::max(0.0f,(9.0f-gap)*0.5f), iy=std::max(0.0f,(9.0f-(pitch-artH))*0.5f);
    int slot=0;   // visible-button counter
    for(int k=0;k<PM_COUNT;k++){
        if(hidden(k)){
            r[k]->origin.x=r[k]->origin.y=-10000;          // off-screen: never hit
            r[k]->size.width=r[k]->size.height=0;
            pauseKit->art[k]=CGRectMake(0,0,0,0);
            continue;
        }
        CGRect a=CGRectMake(px+pad,top,fullW,artH);
        if(slot>0){
            const int row=1+(slot-1)/2, col=(slot-1)%2;
            a.origin.y=top-row*pitch;
            if(col==1||slot!=n-1){ a.origin.x+=col*(colW+gap); a.size.width=colW; }   // an odd last one spans both
        }
        pauseKit->art[k]=a;
        r[k]->origin.x=a.origin.x+ix; r[k]->origin.y=a.origin.y+iy;
        r[k]->size.width=a.size.width-2.0f*ix; r[k]->size.height=a.size.height-2.0f*iy;
        slot++;
    }
}
bool Hud::pauseArtRect(int j,CGRect* out) const{
    if(j<0||j>=PM_COUNT||pauseKit->art[j].size.width<=0) return false;
    *out=pauseKit->art[j];
    return true;
}
static float at1=0,at2=0,at3=0;
void Hud::worldLoaded(){
    buildDiv=1;   // MB.4: the size is not saved
    blocktype_pressed=-1;
    inmenu=false;
    pickSecondBlock=false;
    at1=0;
    // K.2-5: a new world has its own palette and its own first-placement confirm; a mod selection is
    // re-pointed by NAME (the sentinel's index and the resolved id both belong to the previous load).
    s_modConfirmed=false;
    s_smallConfirmed=false;
    if(blocktype>STOCK_BLOCK_MAX&&!hud_picker_is_tool(blocktype)||hud_picker_is_mod(blocktype)){
        const int s=s_modSel.empty()?-1:mod_sentinel_of(s_modSel);
        blocktype=(s>=0&&!MpWorld::active())?s:TYPE_BRICK;
    }
	if(mode==MODE_PICK_BLOCK){
		mode=MODE_BUILD;
	}
    if(mode==MODE_PICK_COLOR){
        mode=MODE_PAINT;
    }
	
}
// K.2-5 (D13): the palette id is taken at the first PLACEMENT, never at selection. In an unflagged world
// that placement rewrites the file once (flag compaction), so the first one asks. Failures reuse the
// console's wording (BlockRegistry::acquire's `why`: palette full, locked, session) as a status toast.
static std::string s_modAsking;   // the mod block the dialog is about
static int mod_acquire_now(Hud* h,const std::string& name){
    std::string why;
    const int id=BlockRegistry::acquire(name,&why);
    if(id<0) h->sb->setStatus(why.empty()?"Could not use this mod block":why.c_str(),4);
    return id;
}
static void mod_confirm_cb(int chosen){
    if(chosen!=0) return;
    s_modConfirmed=true;
    Hud* h=World::getWorld->hud;
    const int id=mod_acquire_now(h,s_modAsking);
    if(id>=0&&hud_picker_is_mod(h->blocktype)&&Hud::modCellName(h->blocktype)==s_modAsking) h->blocktype=id;
}
// MB.8: a world without small blocks asks once before a player's first edit that makes one (build, mine, paint, paste);
// OK lets the next try do it, Cancel changes nothing.
static void small_confirm_cb(int chosen){ if(chosen==0) s_smallConfirmed=true; }
bool Hud::confirmSmallBlocks(){
    FileManager* f=World::getWorld->fm;
    if(s_smallConfirmed||MpWorld::active()||!f||f->smallBlocksFlagged()) return true;
    if(!GLDialog::active()){
        static const char* const kBtn[]={"Continue","Cancel"};
        GLDialog::show("Use small blocks?",
                       "This world will need Eden CE 0.7+; older Eden CE builds refuse to open it.",
                       kBtn,2,small_confirm_cb);
    }
    return false;
}
bool Hud::resolveModBlock(){
    if(!hud_picker_is_mod(blocktype)) return true;
    const std::string name=modCellName(blocktype);
    if(name.empty()){ blocktype=TYPE_BRICK; return false; }
    s_modSel=name;
    const int id=modBlockId(name);
    if(id<0) return false;
    blocktype=id;
    return true;
}
int Hud::modBlockId(const std::string& name){
    const int have=BlockRegistry::idOf(name);
    if(have>=0) return have;
    if(MpWorld::active()){ sb->setStatus("Mod blocks are not available in a multiplayer world",4); return -1; }
    if(!s_modConfirmed&&World::getWorld->fm&&!World::getWorld->fm->paletteFlagged()){
        if(!GLDialog::active()){
            static const char* const kBtn[]={"Place it","Cancel"};
            s_modAsking=name;
            GLDialog::show("Use a mod block?",
                           "Worlds with mod blocks can't be opened by Eden CE builds older than 0.4.",
                           kBtn,2,mod_confirm_cb);
        }
        return -1;
    }
    return mod_acquire_now(this,name);
}

// UX.8-3: the hotbar's side of the hand (Classes/Hotbar.h).
bool Hud::handAvailable(const HotbarSlot& s){
    if(s.kind==HOTBAR_COLOUR) return s.colour>=1&&s.colour<=NUM_COLORS;
    if(s.kind!=HOTBAR_BLOCK) return false;
    if(!s.mod.empty()) return !MpWorld::active()&&!ContentPack::modReport().session&&mod_sentinel_of(s.mod)>=0;
    if(s.type==HUD_TOOL_SIGN||s.type==HUD_TOOL_CMD) return pickerToolEnabled(s.type);
    if(s.type==TYPE_GOLDEN_CUBE) return goldencubes>0;   // as the picker
    return s.type>0&&s.type<=STOCK_BLOCK_MAX&&s.type!=TYPE_BEDROCK;
}
bool Hud::applyHand(const HotbarSlot& s,bool keepMode){
    if(!handAvailable(s)){
        if(!keepMode&&s.kind==HOTBAR_BLOCK&&!s.mod.empty())
            sb->setStatus(MpWorld::active()?"Mod blocks are not available in a multiplayer world"
                                           :"This mod block is not installed",4);
        return false;
    }
    if(s.kind==HOTBAR_COLOUR){
        paintColor=s.colour;
        if(!keepMode) mode=MODE_PAINT;
    }else{
        if(!s.mod.empty()){
            blocktype=mod_sentinel_of(s.mod);   // a palette id only at the first placement (resolveModBlock)
            s_modSel=s.mod;
        }else blocktype=s.type;
        block_paintcolor=s.colour;
        if(!keepMode) mode=MODE_BUILD;
    }
    if(!keepMode){   // an open picker is closed: nothing of it may commit later
        blocktype_pressed=-1;
        pickSecondBlock=false;
    }
    return true;
}
HotbarSlot Hud::handSlot(){
    if(mode==MODE_PAINT)
        return (paintColor>=1&&paintColor<=NUM_COLORS)?HotbarSlot::paint(paintColor):HotbarSlot();
    return blockSlot();
}
HotbarSlot Hud::blockSlot(){
    const int c=(block_paintcolor>=0&&block_paintcolor<=NUM_COLORS)?block_paintcolor:0;
    if(hud_picker_is_mod(blocktype)){
        const std::string n=modCellName(blocktype);
        return n.empty()?HotbarSlot():HotbarSlot::modBlock(n,c);
    }
    if(blocktype==HUD_TOOL_SIGN||blocktype==HUD_TOOL_CMD) return HotbarSlot::block(blocktype,c);
    if(blocktype>STOCK_BLOCK_MAX){   // a resolved mod block: by name, never by this world's id
        const char* n=BlockRegistry::nameOf(blocktype);
        return n?HotbarSlot::modBlock(n,c):HotbarSlot();
    }
    if(blocktype<=0||blocktype==TYPE_BEDROCK) return HotbarSlot();
    return HotbarSlot::block(blocktype,c);
}
void Hud::noteHand(){ Hotbar::get().noteHand(handSlot()); }

static const int usage_id=TOUCH_HUD;
static const int usage_id2=TOUCH_HUD2;
static const int usage_hb=TOUCH_HOTBAR;   // UX.8-5: a touch that went down on the hotbar strip
static int delayedaction=0;
static int delayedtimer=0;

// QA.5 (A2-01): Save & Quit whose save failed stays in the world and asks. Before, it tore the world
// down regardless, and every edit since the last commit went with it. "Leave without saving" is the
// way out when the disk cannot be freed; it goes through exit_to_menu, as the MP link's exit does.
extern bool exit_to_menu;   // World.cpp: renderFrame's end leaves the world
static void save_fail_exit_cb(int chosen){
    World* w=World::getWorld;
    if(chosen==0){                       // Try again: the same delayed Save & Quit
        delayedtimer=1;
        delayedaction=5;
        w->hud->sb->setStatus("Saving and quitting...",999);
    }else if(chosen==1){                 // Leave without saving
        fprintf(stderr,"emod: left the world without saving (%s)\n",w->fm->lastSaveError().c_str());
        exit_to_menu=true;
        Resources::getResources->playSound(S_EXIT_WORLD);
    }                                    // Stay: the status line already says why
}
static void show_save_fail_exit(){
    static const char* const kBtn[]={"Try again","Leave without saving","Stay"};
    static std::string body;
    body="The changes since the last save are still here. "+
         std::string(World::getWorld->fm->lastSaveError().find("disk full")!=std::string::npos
                     ?"The device may be full: free some space, then try again."
                     :"Reason: "+World::getWorld->fm->lastSaveError());
    GLDialog::show("Could not save this world",body.c_str(),kBtn,3,save_fail_exit_cb);
}
extern int chunks_rendered;
extern int chunks_rendered2;
extern int vertices_rendered;
extern float P_ZFAR;
extern bool SUPPORTS_OGL2;

int flamecount=0;
static int lmode=MODE_NONE;

struct HbLayout{
    bool touch;
    int n,start;
    float cell,gap,left,y,stripW;
    CGRect strip;
};
static int s_hbSlide=-1,s_hbSlideSel=-2;   // UX.8-5: slid window start; the selection it was slid under
static float s_hbLabelT=0;                  // UX.8-4: seconds left on the strip's name label
static bool s_hbChoosing=false;   // UX.8-5: a picker is open for a slot (its status line is up)
static int hbCell[MAX_TOUCHES],hbBase[MAX_TOUCHES];   // UX.8-5: per-touch strip state (slot or chevron, window start at down)
static float hbHeld[MAX_TOUCHES];
static bool hbDone[MAX_TOUCHES],hbMoved[MAX_TOUCHES];

// MB.4: the grid the pick, preview and edit use right now. 1 for whole blocks and wherever the size does not apply: a
// multiplayer session, a creature in hand, a tool, a block that cannot be small (D9), and every mode but build, mine, paint.
bool SMALL_BLOCKS_ENABLED=false;   // Settings > Experiments > Small blocks (default off): off = whole blocks only, existing hosts stay
int Hud::smallDiv(){
    if(!SMALL_BLOCKS_ENABLED||buildDiv==1||MpWorld::active()||holding_creature)return 1;
    if(mode==MODE_BUILD)return (hud_picker_is_tool(blocktype)||hud_picker_is_mod(blocktype)||!trait_smallCellAllowed(blocktype))?1:buildDiv;
    if(mode==MODE_MINE||mode==MODE_PAINT)return buildDiv;
    return 1;
}
void Hud::cycleBuildDiv(){ setBuildDiv(sp_nextDiv(buildDiv)); }
void Hud::setBuildDiv(int div){
    if(!SMALL_BLOCKS_ENABLED){buildDiv=1;sb->setStatus("Small blocks are off (Settings > Experiments)",2.0f);return;}
    if(MpWorld::active()){sb->setStatus("Small blocks are single-player only",2.0f);return;}
    buildDiv=div;
    sb->setStatus(buildDivName(buildDiv),1.5f);
}
bool Hud::sizeButtonShown(){ return SMALL_BLOCKS_ENABLED&&!MpWorld::active()&&!inmenu&&mode!=MODE_SELECT&&!BuildTools::picking(); }
void Hud::placeSizeButton(){ rsize.origin.y=(BuildTools::available()?rtools.origin.y:rmenu.origin.y)-50; }   // no gap where the tools' button is not
const char* Hud::buildDivName(int div){ return div==1?"Whole blocks":(div==2?"Half blocks":"Quarter blocks"); }
void Hud::fireButtonTap(){
    if(++flamecount==25) flamecount=0;
    mode=mode==MODE_BURN?MODE_NONE:MODE_BURN;
    inmenu=false;
}
void Hud::buildButtonTap(){
    if(mode==MODE_PAINT){
        block_paintcolor=paintColor;
        mode=MODE_BUILD;
        noteHand();   // UX.8-3: the painted block is a hotbar item
    }else if(mode!=MODE_PICK_BLOCK){
        openPicker(false,MODE_BUILD);
        sb->clear();
    }else
        mode=MODE_BUILD;
    blocktype_pressed=-1;
    Input::getInput()->clearAll();
}

// Per-frame timers and animation: fades, the FPS counter, the menu/picker slide factors.
void Hud::updateTimers(float& etime){
    if(s_hbLabelT>0) s_hbLabelT-=etime;
    placeSizeButton();   // Building tools can be switched on and off in a world
    if(s_hbChoosing&&mode!=MODE_PICK_BLOCK&&mode!=MODE_PICK_COLOR){   // UX.8-5: picker closed (commit or Escape)
        s_hbChoosing=false;
        Hotbar::get().setPickerTarget(-1);
        sb->clear();
    }
	if(flash>0){
		flash-=etime;
	}
    if(pickSecondBlock&&mode!=MODE_PICK_BLOCK){
        pickSecondBlock=false;
        sb->clear();
    }
	if(World::getWorld->player->dead){
        if(fade_out<1){
            fade_out+=etime/4;
        }else if(fade_out>=1){
            // QA.5: a respawn is a warp. On a failed save the player stays down and it retries after
            // the hold, rather than reload the window over the unsaved edits.
            if(!World::getWorld->fm->saveHeld()&&World::getWorld->terrain->warpToHome()){
                pendingRespawnSound=true;   // H.9: played by Terrain::render once firstframe clears
            }
        }
    }else{
        if(fade_out>0){
            if(etime>.1f)etime=.1f;
            fade_out-=etime/2.5f;
            if(fade_out<0)fade_out=0;
        }
    }
	ttime+=World::getWorld->realtime;
	fpsc++;
    if(justLoaded){
        ttime=0;
        fpsc=0;
        justLoaded++;
        if(justLoaded==3){
            justLoaded=0;
        }
    }
    if(inmenu){
        
        
        at1+=etime*6;
        if(at1>=1){
            at1=1;
        }
        
        
        
    }else {
        at1-=etime*6;
        if(at1<=0)
            at1=0;
    }
    
    // D.2p: the wheel over an open block picker turns its page (away from the user = back).
    // Native only: eden_ui_take_wheel() is 0 on web, whose wheel reaches eden_picker_page_step.
    if(mode==MODE_PICK_BLOCK){
        if(int wheel=eden_ui_take_wheel()) pickerPageStep(wheel>0?-1:1);
    }
    if(mode==MODE_PICK_BLOCK){
        at2+=etime*9;
        if(at2>=1)
            at2=1;
    }else{
        at2-=etime*9;
        if(at2<=0)at2=0;
    }
    
    if(mode==MODE_PICK_COLOR){
        at3+=etime*9;
        if(at3>=1)
            at3=1;
    }else{
        at3-=etime*9;
        if(at3<=0)at3=0;
    }
    
    heartbeat=false;
	if(ttime>=1.0f){
        heartbeat=true;
		fps=fpsc;
		fpsc=0;
		ttime=0;
        
	}
}

// A touch the Use button claimed: it acts on release, if the finger is still on it.
void Hud::touchUseButton(itouch* touches,int i){
    UseAction::hold();
    const bool on=ruse.size.width>0&&inbox2(touches[i].mx,touches[i].my,&ruse);
    ruse.pressed=on;
    if(touches[i].down==M_RELEASE){
        ruse.pressed=false;
        if(on) UseAction::press();
        touches[i].inuse=0;
        touches[i].down=M_NONE;
    }
}

// A touch one of Select mode's buttons claimed. Out and In act while it is held, the others on release, if the finger is
// still on them.
static int btAction[MAX_TOUCHES];
void Hud::touchTools(itouch* touches,int i){
    const int a=btAction[i];
    const bool rel=touches[i].down==M_RELEASE,on=BuildTools::hit((float)touches[i].mx,(float)touches[i].my)==a;
    const bool held=a==BuildTools::OUT||a==BuildTools::IN;
    BuildTools::setTouched(on&&!rel?a:-1);
    if(held) BuildTools::hold(a,on&&!rel,BuildTools::BY_TOUCH);
    if(!rel) return;
    if(!held&&on) BuildTools::press(a);
    touches[i].inuse=0;
    touches[i].down=M_NONE;
}

// A touch the hotbar strip claimed (UX.8-5).
void Hud::touchHotbar(itouch* touches,int i,float etime){
            hbHeld[i]+=etime;
            const bool rel=touches[i].down==M_RELEASE;
            const int c=hbCell[i];
            const float dx=(float)(touches[i].mx-touches[i].fx);
            HbLayout L;
            if(!hbDone[i]&&!rel&&c>=0&&!hbMoved[i]&&hbHeld[i]>=0.5f){   // long-press: clear
                hbDone[i]=true;
                Hotbar::get().clear(c);
                sb->setStatus("Slot "+std::to_string(c+1)+" cleared",2.0f);
                Resources::getResources->playSound(S_MENU_BUTTON_RELEASE);
            }
            if(!hbDone[i]&&fabsf(dx)>10.0f&&hotbarLayout(&L)&&L.n<Hotbar::SLOTS){   // swipe: slide, never select
                hbMoved[i]=true;
                int st=hbBase[i]-(int)floorf(dx/(L.cell+L.gap)+0.5f);
                if(st<0)st=0;
                if(st>Hotbar::SLOTS-L.n)st=Hotbar::SLOTS-L.n;
                s_hbSlide=st;s_hbSlideSel=Hotbar::get().selected();
            }
            if(rel){
                if(!hbDone[i]&&!hbMoved[i]){
                    if(c>=0) hotbarActivate(c);
                    else if(hotbarLayout(&L)){   // chevron: slide by a window
                        int st=L.start+(c==-2?-L.n:L.n);
                        if(st<0)st=0;
                        if(st>Hotbar::SLOTS-L.n)st=Hotbar::SLOTS-L.n;
                        s_hbSlide=st;s_hbSlideSel=Hotbar::get().selected();
                        Resources::getResources->playSound(S_MENU_BUTTON_PRESS);
                    }
                }
                touches[i].inuse=0;
                touches[i].down=M_NONE;
            }
}

// Release of a touch the menu buttons (usage_id2) claimed.
void Hud::touchMenuRelease(itouch* touches,int i){
            bool handled=false;
            Resources::getResources->playSound(S_MENU_BUTTON_RELEASE);
            if(inmenu){
                if(handlePickMenu(touches[i].mx,touches[i].my)){
                    
                    handled=true;
                }
                
            }
            if(FLY_ALLOWED&&!inmenu&&inbox2(touches[i].mx,touches[i].my,&rflyhit)){   // FM.3
                fly_cycle_state();
                rflyhit.pressed=false;
            }
            if(MpWorld::active()&&!inmenu&&inbox2(touches[i].mx,touches[i].my,&rchat)){   // MP.7
                eden_chat_open(0);
                rchat.pressed=false;
            }
            if(ServerMenu::offered()&&!inmenu&&inbox2(touches[i].mx,touches[i].my,&rservermenu)){
                rservermenu.pressed=false;
                if(ServerMenu::open()) Input::getInput()->clearAll();
            }
            if(consoleBtnShown()&&!inmenu&&inbox2(touches[i].mx,touches[i].my,&rcons)){
                rcons.pressed=false;
                eden_console_menu_open();
                Input::getInput()->clearAll();
            }
            if(BuildTools::available()&&!inmenu&&inbox2(touches[i].mx,touches[i].my,&rtools)){
                rtools.pressed=false;
                BuildTools::toggle();
            }
            if(sizeButtonShown()&&inbox2(touches[i].mx,touches[i].my,&rsize)){
                rsize.pressed=false;
                cycleBuildDiv();
            }
            if(inbox2(touches[i].mx,touches[i].my,&rmenu)){	
                inmenu=!inmenu;
                if(inmenu==true){
                    rcam.pressed=rhome.pressed=rsave.pressed=rexit.pressed=false;
                    rresume.pressed=rsettings.pressed=rmods.pressed=rdebug.pressed=rmap.pressed=false;
                    if(BuildTools::picking()) closePicker();   // back to Select mode, under the pause menu
                    if(mode==MODE_PICK_BLOCK){
                        mode=MODE_BUILD;
                        
                    }
                    if(mode==MODE_PICK_COLOR){
                        mode=MODE_PAINT;
                        
                    }
                    if(mode==MODE_CAMERA){
                        mode=lmode;
                    }
                    blocktype_pressed=-1;
                }else{
                    
                }
                handled=true;
            }
                       if(handled){
                           Input::getInput()->clearAll();
                          
                touches[i].down=M_NONE;
            }
             touches[i].down=M_NONE;
            touches[i].inuse=0;
}

// A touch that went down unclaimed: the hotbar/build/menu buttons claim it, the tool buttons act at once.
// Returns 0 to carry on, 1 for the loop's `continue`, 2 for its `break`.
int Hud::touchClaim(itouch* touches,int i,Input* input){
            if(!inmenu){   // UX.8-5: the hotbar strip claims the touch (no placing, no camera turn)
                const int hc=hotbarCellAt((float)touches[i].mx,(float)touches[i].my);
                if(hc!=-1){
                    HbLayout L;
                    touches[i].inuse=usage_hb;
                    touches[i].down=M_NONE;
                    hbCell[i]=hc;hbHeld[i]=0;hbDone[i]=false;hbMoved[i]=false;
                    hbBase[i]=hotbarLayout(&L)?L.start:0;
                    return 1;
                }
            }
            {
                const int a=BuildTools::hit((float)touches[i].mx,(float)touches[i].my);
                if(a>=0){
                    btAction[i]=a;
                    touches[i].inuse=TOUCH_HUD_TOOLS;
                    touches[i].down=M_NONE;
                    touchTools(touches,i);
                    return 1;
                }
            }
            if(ruse.size.width>0&&inbox3(touches[i].mx,touches[i].my,&ruse)){
                UseAction::hold();
                touches[i].inuse=TOUCH_HUD_USE;
                touches[i].down=M_NONE;
                return 1;
            }
            if(inmenu){
                if(inbox3(touches[i].mx,touches[i].my,&rresume)||
                   inbox3(touches[i].mx,touches[i].my,&rsettings)||
                   inbox3(touches[i].mx,touches[i].my,&rmods)||
                   inbox3(touches[i].mx,touches[i].my,&rdebug)||
                   inbox3(touches[i].mx,touches[i].my,&rmap)||
                   inbox3(touches[i].mx,touches[i].my,&rcam)||
                   inbox3(touches[i].mx,touches[i].my,&rhome)||
                   inbox3(touches[i].mx,touches[i].my,&rsave)||
                   inbox3(touches[i].mx,touches[i].my,&rexit))
                {
                    inbox3(touches[i].mx,touches[i].my,&rresume);
                    inbox3(touches[i].mx,touches[i].my,&rsettings);
                    inbox3(touches[i].mx,touches[i].my,&rmods);
                    inbox3(touches[i].mx,touches[i].my,&rdebug);
                    inbox3(touches[i].mx,touches[i].my,&rmap);
                    inbox3(touches[i].mx,touches[i].my,&rcam);
                    inbox3(touches[i].mx,touches[i].my,&rhome);
                    inbox3(touches[i].mx,touches[i].my,&rsave);
                    inbox3(touches[i].mx,touches[i].my,&rexit);
                    touches[i].inuse=usage_id2;
                    touches[i].down=M_NONE;
                    Resources::getResources->playSound(S_MENU_BUTTON_PRESS);
                }
            }
            if(inbox3(touches[i].mx,touches[i].my,&rmenu)){
                touches[i].inuse=usage_id2;
                touches[i].down=M_NONE;
                Resources::getResources->playSound(S_MENU_BUTTON_PRESS);
            }
            if(FLY_ALLOWED&&!inmenu&&inbox3(touches[i].mx,touches[i].my,&rflyhit)){   // FM.3: claims the touch
                touches[i].inuse=usage_id2;
                touches[i].down=M_NONE;
                Resources::getResources->playSound(S_MENU_BUTTON_PRESS);
            }
            if(consoleBtnShown()&&!inmenu&&inbox3(touches[i].mx,touches[i].my,&rcons)){   // claims the touch
                touches[i].inuse=usage_id2;
                touches[i].down=M_NONE;
                Resources::getResources->playSound(S_MENU_BUTTON_PRESS);
            }
            if(MpWorld::active()&&!inmenu&&inbox3(touches[i].mx,touches[i].my,&rchat)){   // MP.7: claims the touch
                touches[i].inuse=usage_id2;
                touches[i].down=M_NONE;
                Resources::getResources->playSound(S_MENU_BUTTON_PRESS);
            }
            if(ServerMenu::offered()&&!inmenu&&inbox3(touches[i].mx,touches[i].my,&rservermenu)){   // likewise
                touches[i].inuse=usage_id2;
                touches[i].down=M_NONE;
                Resources::getResources->playSound(S_MENU_BUTTON_PRESS);
            }
            if(BuildTools::available()&&!inmenu&&inbox3(touches[i].mx,touches[i].my,&rtools)){   // claims the touch
                touches[i].inuse=usage_id2;
                touches[i].down=M_NONE;
            }
            if(sizeButtonShown()&&inbox3(touches[i].mx,touches[i].my,&rsize)){   // claims the touch
                touches[i].inuse=usage_id2;
                touches[i].down=M_NONE;
                Resources::getResources->playSound(S_MENU_BUTTON_PRESS);
            }
            if(mode==MODE_SELECT) return 0;   // the tool buttons are not there
			bool handled=false;
            if(BuildTools::picking()){   // for the tools: Build and Paint switch or close the picker; Mine and Burn are not there
                const bool build=inbox2(touches[i].mx,touches[i].my,&rbuild),paint=inbox2(touches[i].mx,touches[i].my,&rpaint);
                if(build||paint){ BuildTools::openPicker(paint); return 2; }
            }else{
            if(inbox2(touches[i].mx,touches[i].my,&rburn)){	
                fireButtonTap();
                handled=true;
			}
            if(inbox2(touches[i].mx,touches[i].my,&rbuild)){
                buildButtonTap();
                return 2;
			}
            
            if(inbox2(touches[i].mx,touches[i].my,&rpaint)){
				if(mode!=MODE_PICK_COLOR)
                    openPicker(true,MODE_PAINT);
                else
                    mode=MODE_PAINT;
                blocktype_pressed=-1;
                input->clearAll();
                
                return 2;
			}
			if(inbox2(touches[i].mx,touches[i].my,&rmine)){	
                if(mode==MODE_MINE)mode=MODE_NONE;
                else
                    mode=MODE_MINE;
                inmenu=false;
                handled=true;
			}
            }

			if(mode==MODE_PICK_BLOCK){
				if(handlePickBlock(touches[i].mx,touches[i].my)){
                    if(!pickSecondBlock){
                    inmenu=false;
                     sb->clear();
                    }
					handled=true;
				}				
			}
            if(mode==MODE_PICK_COLOR){
                
				if(handlePickColor(touches[i].mx,touches[i].my)){
                    inmenu=false;
					handled=true;
				}				
			}
			
			
            
			if(handled){
				touches[i].inuse=usage_id;
                touches[i].moved=false;
				touches[i].down=M_NONE;	
				return 2;
			}
    return 0;
}

// A moved touch the HUD owns while the colour picker is open.
void Hud::touchPickDrag(itouch* touches){
    if(mode!=MODE_PICK_COLOR) return;
    for(int i=0;i<MAX_TOUCHES;i++){
        if(touches[i].inuse==usage_id&&touches[i].moved&&handlePickColor(touches[i].mx,touches[i].my)) touches[i].moved=false;
    }
}

// The jump and crouch (fly up / down) slots, re-derived from touches every frame.
void Hud::touchJumpCrouch(itouch* touches){
    // m_jump is re-derived from touches every frame (level, not edge -- it stays TRUE every frame
    // the button is held), so the press/release sounds below need their own prev-frame latch.
    // touchControlsSoundEnabled (Settings) gates both this and the joystick begin/release sounds,
    // default off; jumpIsRealTouch additionally makes sure the sounds only fire for an actual
    // touchscreen tap on the button, never a keyboard-synthesized press (EdenTouch::isReal is false for
    // Input.cpp's synthetic kJumpTouchIdentity touch that drives Space, same for mouse/HUD-tap
    // identities) -- so e.g. Space-to-jump on desktop stays silent even with the setting on.
    bool wasJumpPressed=m_jump||m_flyup;
    static bool jumpIsRealTouch=false;
	m_jump=false;
    m_flyup=false;
    bool jumpTouchReal=false;
	for(int i=0;i<MAX_TOUCHES;i++){
		if((touches[i].inuse==0||touches[i].inuse==usage_id)&&touches[i].down==M_DOWN){
			if(inbox2(touches[i].mx,touches[i].my,&rjumphit)){
				if(FLY_MODE)m_flyup=true;   // FM.3: while flying the jump slot is Fly up
				else m_jump=true;
                inmenu=false;
				touches[i].inuse=usage_id;
                if(touches[i].touch_id&&touches[i].touch_id->isReal)jumpTouchReal=true;
			}

		}

	}
    extern bool touchControlsSoundEnabled;
    const bool jumpPressedNow=m_jump||m_flyup;
    if(jumpPressedNow&&!wasJumpPressed){
        jumpIsRealTouch=jumpTouchReal;
        if(jumpIsRealTouch&&touchControlsSoundEnabled)
            Resources::getResources->playSound(S_JUMP_BUTTON_PRESS);
    }else if(!jumpPressedNow&&wasJumpPressed){
        if(jumpIsRealTouch&&touchControlsSoundEnabled)
            Resources::getResources->playSound(S_JUMP_BUTTON_RELEASE);
    }

	m_crouch=false;
	m_flydown=false;
	extern bool CROUCH_ENABLED;
	if(CROUCH_ENABLED||FLY_MODE){   // FM.3: the slot is Fly down while flying, even with Crouch off
		for(int i=0;i<MAX_TOUCHES;i++){
			if((touches[i].inuse==0||touches[i].inuse==usage_id)&&touches[i].down==M_DOWN){
				if(inbox2(touches[i].mx,touches[i].my,&rcrouchhit)){
					if(FLY_MODE)m_flydown=true;
					else m_crouch=true;
					inmenu=false;
					touches[i].inuse=usage_id;
				}
			}
		}
	}
}

// Release of a touch the HUD owns: commits a block or colour pick.
void Hud::touchPickRelease(itouch* touches){
	for(int i=0;i<MAX_TOUCHES;i++){
		
		if(touches[i].inuse==usage_id&&touches[i].down==M_RELEASE){
			if(blocktype_pressed!=-1&&BuildTools::picking()){
                BuildTools::picked(mode==MODE_PICK_COLOR,blocktype_pressed);
                blocktype_pressed=-1;
            }else if(blocktype_pressed!=-1){
                const int pickedIn=mode;
                if(mode==MODE_PICK_BLOCK&&pickSecondBlock==false){
                    
                    
                    if(blocktype_pressed==TYPE_GOLDEN_CUBE){
                        if(goldencubes>0){
                           
                            block_paintcolor=20;
                            mode=MODE_BUILD;
                            blocktype=blocktype_pressed;
                          
                        }
                    }else if(blocktype_pressed==TYPE_DOOR_TOP){
                      block_paintcolor=20;
                        mode=MODE_BUILD;
                        blocktype=blocktype_pressed;

                        
                    }else{
                        // The SIGN tool takes the last picked colour (paintColor is the index, 0 = none).
                        block_paintcolor=(blocktype_pressed==HUD_TOOL_SIGN)?paintColor:0;
                    
                        mode=MODE_BUILD;
                        blocktype=blocktype_pressed;
                        if(hud_picker_is_mod(blocktype)) s_modSel=modCellName(blocktype);   // K.2-5: by name
                    }
                    
                }
                if(mode==MODE_PICK_COLOR){
                    mode=MODE_PAINT;
                    paintColor=blocktype_pressed+1;
                    
                }
                if(mode!=pickedIn) noteHand();   // UX.8-3: a committed pick (block or colour) reaches the hotbar
                blocktype_pressed=-1;
                
            }
            touches[i].inuse=0;
			touches[i].down=M_NONE;
		}
		
		
	}
}

bool Hud::update(float etime){
    updateTimers(etime);
	if(delayedtimer==1){
        delayedtimer=0;

        
		if(delayedaction==6){
            // Play before warpToHome(): it calls loadTerrain(), which sets firstframe=TRUE for the
            // rest of this frame, and Resources::playSound drops everything while firstframe is set
            // -- called after, this sound was silently discarded every time.
            Resources::getResources->playSound(S_WARP_HOME_ACTIVATED);
			if(World::getWorld->terrain->warpToHome())sb->clear();   // QA.5: a failed save keeps its status line
		}else if(delayedaction==5){
            mode=MODE_NONE;
			if(!World::getWorld->requestExit()){   // K.6-2: `leave`, the save, exitToMenu
                show_save_fail_exit();   // QA.5: stay in the world; the dialog offers retry / leave / stay
            }else{
                Resources::getResources->playSound(S_EXIT_WORLD);
                sb->clear();
            }
			
		}
        delayedaction=0;
				return false;
		
	}
  

    
    if(delayedtimer>1){delayedtimer--; return false;}
	
	Input* input=Input::getInput();
    itouch* touches=input->getTouches();
	
	
	
	
	for(int i=0;i<MAX_TOUCHES;i++){
        if(touches[i].inuse==TOUCH_HUD_USE){touchUseButton(touches,i);continue;}
        if(touches[i].inuse==TOUCH_HUD_TOOLS){touchTools(touches,i);continue;}
        if(touches[i].inuse==usage_hb){touchHotbar(touches,i,etime);continue;}
        if(touches[i].inuse==usage_id2&&touches[i].down==M_RELEASE)touchMenuRelease(touches,i);
        if(touches[i].inuse==0&&touches[i].down==M_DOWN){
            const int c=touchClaim(touches,i,input);
            if(c==1)continue;
            if(c==2)break;
        }
    }
    touchPickDrag(touches);
    touchJumpCrouch(touches);
	if(use_joystick&&!eden_pad_in_use()&&mode!=MODE_PICK_BLOCK&&mode!=MODE_PICK_COLOR){   // UX.2 (B11): the picker window covers the pad; it must not take (or draw under) the touch
		joystick->update((float)etime);
	}
	sb->update(etime);
	touchPickRelease(touches);
	return false;
}

extern uint8_t blockColor[BLOCK_IDS][3];
    
bool Hud::handlePickColor(int x,int y){
    bool handled=false;
    
    
   
    for(int i=0;i<NUM_COLORS;i++){
     if(inbox(x,y,colorBounds[i])){
         blocktype_pressed=i;
         
         handled=true;
     }
     }
    return handled;
}
bool Hud::handlePickMenu(int x,int y){
    bool handled=false;
    if(inbox2(x,y,&rresume)){
        inmenu=false;
        return true;
    }
    if(inbox2(x,y,&rsettings)){
        // The menu stays open underneath: Settings' Back returns here, as on web.
        World::getWorld->menu->settings->resetView();
        World::getWorld->menu->showsettings=true;
        Input::getInput()->clearAll();
        return true;
    }
    if(inbox2(x,y,&rmods)&&ModScript::modsPageAvailable()){
        // K.7-3b (U2): the Mods page replaces the pause menu; its Back returns to play.
        inmenu=false;
        rmods.pressed=false;
        Input::getInput()->clearAll();
        ModScript::openModsPage();
        return true;
    }
    if(inbox2(x,y,&rmap)&&MapScreen::available()){   // likewise
        inmenu=false;
        rmap.pressed=false;
        MapScreen::open();
        return true;
    }
    if(inbox2(x,y,&rdebug)&&DebugMenu::shown()){
        // The Debug menu replaces the pause menu (its pages are GLDialogs over the frozen world); Close returns to play.
        inmenu=false;
        rdebug.pressed=false;
        Input::getInput()->clearAll();
        DebugMenu::open();
        return true;
    }
    if(inbox2(x,y,&rcam)){
        
        rcam.pressed=false;
        
		mode=MODE_CAMERA;
		if(!SUPPORTS_OGL2){
            Graphics::setZFAR(75);
           
        }
		else Graphics::setZFAR(120);
        inmenu=false;
		handled=true;
	}
	if(inbox2(x,y,&rhome)){	
        rhome.pressed=false;
        showAlertWarpHome();
        
		inmenu=false;
		handled=true;
	}
	if(inbox2(x,y,&rsave)){
        rsave.pressed=false;
		const bool saved=World::getWorld->fm->saveWorld();
        if(saved)Resources::getResources->playSound(S_WORLD_SAVED);
        Input::getInput()->clearAll();
        
		if(saved)sb->setStatus("World Saved" ,3);   // QA.5: else saveFailed's status line stays
        
        
        
        
        inmenu=false;
		handled=true;
	}
	if(inbox2(x,y,&rexit)){	
        rexit.pressed=false;
		delayedtimer=1;
		delayedaction=5;
		sb->setStatus("Saving and quitting..." ,999);
        inmenu=false;
		handled=true;
        
	}
	

    
    return handled;
}

extern "C" int eden_build_tool_mode(void);   // Input.cpp

bool Hud::closePicker(){
    if(mode!=MODE_PICK_BLOCK&&mode!=MODE_PICK_COLOR) return false;
    mode=pickerBack;
    blocktype_pressed=-1;
    Input::getInput()->clearAll();
    return true;
}

namespace {
// While the building tools pick, the pickers and the build and paint buttons show their block and colour, not the hand's,
// for as long as this lives.
struct ShowToolsBlock {
    Hud* h;
    const bool on;
    int type=0,colour=0;
    color8 paint=0;
    std::string sel;
    explicit ShowToolsBlock(Hud* hud):h(hud),on(BuildTools::picking()){
        if(!on) return;
        type=h->blocktype; colour=h->block_paintcolor; paint=h->paintColor; sel=s_modSel;
        const BuildTools::Block b=BuildTools::block();
        h->blocktype=b.type; h->block_paintcolor=b.paint; h->paintColor=b.paint;
        if(hud_picker_is_mod(b.type)) s_modSel=Hud::modCellName(b.type);
        else if(b.type>STOCK_BLOCK_MAX&&!hud_picker_is_tool(b.type)){ const char* n=BlockRegistry::nameOf(b.type); s_modSel=n?n:""; }
    }
    ~ShowToolsBlock(){
        if(!on) return;
        h->blocktype=type; h->block_paintcolor=colour; h->paintColor=paint; s_modSel=sel;
    }
};
}

void Hud::openPicker(bool colours,int back){
    pickerBack=back;
    if(colours) mode=MODE_PICK_COLOR;
    else{
        mode=MODE_PICK_BLOCK;
        const ShowToolsBlock show(this);
        pickerPage=picker_page_of(blocktype);   // D.2p: open on the current block's page
        pickSecondBlock=false;
    }
    inmenu=false;
    blocktype_pressed=-1;
    Input::getInput()->clearAll();
}

void Hud::openToolMenu(){
    // Not `mode`: mining sets it to MODE_MINE with paint still in hand.
    const int tool=eden_build_tool_mode();
    openPicker(mode!=MODE_NONE&&tool==MODE_PAINT,mode==MODE_NONE?MODE_NONE:tool);
}

bool Hud::switchPicker(){
    if(mode!=MODE_PICK_BLOCK&&mode!=MODE_PICK_COLOR) return false;
    openPicker(mode==MODE_PICK_BLOCK,pickerBack);
    return true;
}

bool Hud::pickerPageStep(int delta){
    if(mode!=MODE_PICK_BLOCK||delta==0) return false;
    const int np=pickerPageCount();
    pickerPage=((pickerPage+delta)%np+np)%np;
    blocktype_pressed=-1;
    return true;
}

// PAD.6: a cell a pick leaves unveiled; while Block TNT's second block is being picked, only what it takes.
static bool picker_veiled(int type,bool second){
    if(hud_picker_is_mod(type)) return second;
    if(hud_picker_is_tool(type)) return second||!Hud::pickerToolEnabled(type);
    return second&&picker_bt(type)==-1;
}
static bool picker_stop(int page,int i,bool second){
    const int t=Hud::pickerCell(page,i);
    return t>0&&t!=TYPE_CUSTOM&&!picker_veiled(t,second);
}
static bool picker_sideways_cb(int key,const void* obj){ return World::getWorld->hud->pickerSideways(key,obj); }

bool Hud::pickerSideways(int key,const void* obj){
    const int cols=7,dir=key==GLW::Focus::K_LEFT?-1:1;
    int at=-1;
    for(int i=0;i<NUM_DISPLAY_BLOCKS;i++) if(obj==&blockBounds[i]) at=i;
    if(at<0) return false;
    for(int i=at+dir;i>=0&&i/cols==at/cols;i+=dir)
        if(picker_stop(pickerPage,i,pickSecondBlock)) return false;   // more on this row
    for(int n=pickerPageCount();n>0;n--){
        pickerPageStep(dir);
        // Same row, entered from the other side; a page too short for it: the rows above.
        for(int row=at/cols;row>=0;row--)
            for(int c=0;c<cols;c++){
                const int i=row*cols+(dir>0?c:cols-1-c);
                if(!picker_stop(pickerPage,i,pickSecondBlock)) continue;
                GLW::Focus::restart(blockBounds,&blockBounds[i]);
                return true;
            }
    }
    return true;
}

bool Hud::pickerAssignFocused(){
    if(pickSecondBlock||BuildTools::picking()) return false;
    const void* obj=GLW::Focus::focused();
    const CGRect* cell=NULL;
    if(mode==MODE_PICK_BLOCK){
        for(int i=0;i<NUM_DISPLAY_BLOCKS;i++) if(obj==&blockBounds[i]) cell=&blockBounds[i];
    }else if(mode==MODE_PICK_COLOR){
        for(int i=0;i<NUM_COLORS;i++) if(obj==&colorBounds[i]) cell=&colorBounds[i];
    }
    if(!cell) return false;
    Hotbar& hb=Hotbar::get();
    const int slot=hb.pickerTarget()>=0?hb.pickerTarget():std::max(hb.selected(),0);
    if(!hotbarAssignAt(slot,(int)(cell->origin.x+cell->size.width*0.5f),(int)(cell->origin.y+cell->size.height*0.5f)))
        return false;
    if(slot==hb.selected()){   // into the slot in hand: the hand holds it on closing
        applyHand(hb.slot(slot),true);
        pickerBack=hb.slot(slot).kind==HOTBAR_COLOUR?MODE_PAINT:MODE_BUILD;
    }
    return true;
}

bool Hud::handlePickBlock(int x,int y){
	bool handled=false;
	// D.2p: the page arrows. A page turn keeps the picker (and a pending second-block pick) open.
	// The art is 22 points tall; the hit box meets the touch floor (design-system.md).
	if(inbox(x,y,picker_hit(pickerPrev))) return pickerPageStep(-1);
	if(inbox(x,y,picker_hit(pickerNext))) return pickerPageStep(1);
	int cells[NUM_DISPLAY_BLOCKS];
	page_cells(pickerPage,cells);
	for(int i=0;i<pickerCellCount(pickerPage);i++){
		if(inbox(x,y,blockBounds[i])){
            if(hud_picker_is_mod(cells[i])){
                // K.2-5: a mod block cell. Not a second-block candidate (no BT variant); consumed either way.
                if(!pickSecondBlock) blocktype_pressed=cells[i];
            }else
            if(hud_picker_is_tool(cells[i])){
                // A tool cell: consumed either way, picks only once its row has landed.
                if(pickerToolEnabled(cells[i])&&!pickSecondBlock) blocktype_pressed=cells[i];
            }else
            if(cells[i]==TYPE_BLOCK_TNT){
                pickSecondBlock=true;
                handled=true;
            }else{
                if(pickSecondBlock){
                    int nr=picker_bt(cells[i]);
                    
                    
                    if(nr==-1){
                        blocktype_pressed=cells[i];
                    }else{ blocktype_pressed=nr;
                    }
                    
                    pickSecondBlock=false;
                        
                    
                    
                }else{
                    blocktype_pressed=cells[i];
                }
            }
           
			 handled=true;
            break;
		}
	}
		return handled;
    
}

// ---------------------------------------------------------------------------------------------
// Stage 5.7 — the block and colour pickers on the GL widget kit.
// ---------------------------------------------------------------------------------------------
// Same trick as the pause menu (5.5): the HIT-TEST PATH IS UNTOUCHED. blockBounds[] / colorBounds[]
// are laid out by layoutForScreen() exactly as before (headless-display-profile-test pins them at
// the classic profile), handlePickBlock / handlePickColor and Hud::update's release logic are
// unchanged. Only the drawing moves:
//   - the 2010 card texture (ICO_COLOR_SELECT_BACKGROUND over rpaintframe) -> a WINDOW bevel that
//     shrink-wraps the grid (rpaintframe is still computed; nothing draws it any more);
//   - each cell's border art (ICO_BLOCK_BORDER*, ICO_TRIANGLE_BORDER*, ICO_COLOR_BLOCK_BORDER*,
//     and the TNT "pick a second block" glow ICO_*_BORDER_ACTIVE) -> a RAISED cell, PRESSED while
//     held AND for the current choice (design-system.md: pressed == selected — stock only showed
//     the press), a lime ring for a block the second-block pick accepts, a grey veil for one it
//     does not;
//   - the swatches and block faces are the atlas art and stay the atlas art, drawn inside the cell.
// The kit snaps (design-system.md, "Motion"): drawn while the picker is open, not during the
// at2/at3 fade-out, which would leave full-opacity chrome over the game for a few frames.
static float picker_scale(){ return IS_IPAD ? SCALE_WIDTH : 1.0f; }

// The window around a grid: the union of its cells, padded.
static CGRect picker_panel(const CGRect* cells,int n){
    float x0=1e9f,y0=1e9f,x1=-1e9f,y1=-1e9f;
    for(int i=0;i<n;i++){
        x0=std::min(x0,(float)cells[i].origin.x); y0=std::min(y0,(float)cells[i].origin.y);
        x1=std::max(x1,(float)(cells[i].origin.x+cells[i].size.width));
        y1=std::max(y1,(float)(cells[i].origin.y+cells[i].size.height));
    }
    const float pad=GLW::du(10);
    return CGRectMake(x0-pad,y0-pad,(x1-x0)+pad*2.0f,(y1-y0)+pad*2.0f);
}

// The art's box inside a cell: clear of the 2u keyline, nudged down-right while the cell is
// pressed so the face moves with the bevel.
static CGRect picker_inner(CGRect cell,bool pressed){
    const float in=GLW::du(2)+2.0f, o=pressed?GLW::u():0.0f;
    return CGRectMake(cell.origin.x+in+o,cell.origin.y+in-o,cell.size.width-in*2.0f,cell.size.height-in*2.0f);
}

// One atlas face (tex point tp, the stock coordinate convention) as a quad — or, for a ramp, the
// stock's lower-left triangle — into a point-space box.
static void picker_face(CGRect r,CGPoint tp,bool triangle){
    const float s=picker_scale();
    const float x0=r.origin.x*s, y0=r.origin.y*s, x1=(r.origin.x+r.size.width)*s, y1=(r.origin.y+r.size.height)*s;
    float coordinates[] = { 0, tp.y+tp.x,  1, tp.y+tp.x,  0, tp.x,  1, tp.x };
    float vertices[] = { x0,y0,0,  x1,y0,0,  x0,y1,0,  x1,y1,0 };
    Pen::strip(vertices, coordinates, 0, triangle?3:4);
}

// K.2-5: a mod block's icon straight from its definition (it has no table row until placed): the +Y
// face, in the atlas the definition names, tinted like a stock cell unless its art carries colour.
static void mod_icon(const std::string& name,CGRect in){
    const BlockRegistry::BlockDef* d=BlockRegistry::findDef(name);
    if(!d) return;
    Resources* res=Resources::getResources;
    const int f=d->faces[5];
    Pen::texture((d->info&IS_ATLAS2)?res->atlas2->name:res->atlas->name);
    const CGPoint tp=IS_NEWBLOCK_TEX(f)?res->getBlockTex(NEWBLOCK_COLOR_TEX(f)):res->getBlockTex(f);
    if(d->paintArt&ART_PICKER) Pen::color(1.0f,1.0f,1.0f,1.0f);
    else Pen::colorub(d->color[0],d->color[1],d->color[2],255);
    picker_face(in,tp,false);
}
// Is picker cell `type` the block a build would place? (A mod cell: by name; the selection is either
// still the sentinel or already resolved to this world's id.)
static bool picker_cell_on(int type,int blocktype,bool pickSecondBlock,int blocktype_pressed){
    if(blocktype_pressed==type) return true;
    if(pickSecondBlock) return false;
    if(hud_picker_is_mod(type)){
        const std::string n=Hud::modCellName(type);
        if(n.empty()||n!=s_modSel) return false;
        return blocktype==type||(blocktype>STOCK_BLOCK_MAX&&!hud_picker_is_tool(blocktype)&&BlockRegistry::idOf(n)==blocktype);
    }
    return type==blocktype;
}

void Hud::renderColorPickScreen(){
    if(mode!=MODE_PICK_COLOR) return;
    using namespace GLW;
    Pen::blend(true);
    Pen::blendFunc(R::B_ALPHA);

    const CGRect panel=picker_panel(colorBounds,NUM_COLORS);
    hudBevel(panel,BEVEL_WINDOW);
    const int current=(int)paintColor-1;           // paintColor is the colour index + 1, 0 = none
    // PAD.6: keys=false, the keyboard keeps its own bindings here; a controller's highlight starts on the current colour.
    Focus::screen(colorBounds,NULL,false,current>=0&&current<NUM_COLORS?&colorBounds[current]:NULL);
    Focus::ownSounds();
    Focus::hint(Focus::PAD_B,"Close");
    Focus::hint(Focus::PAD_LB,"Blocks");
    if(!BuildTools::picking()) Focus::hint(Focus::PAD_X,"Put in slot");
    Focus::hintsUnder(panel);
    for(int i=0;i<NUM_COLORS;i++){
        hudBevel(colorBounds[i],(blocktype_pressed==i||current==i)?BEVEL_PRESSED:BEVEL_RAISED);
        Focus::button(&colorBounds[i],colorBounds[i],false);
    }

    Pen::textured(true);
    Pen::texture(Resources::getResources->atlas->name);
    const CGPoint tp=Resources::getResources->getBlockTex(blockTypeFaces[TYPE_CLOUD][5]);
    for(int i=0;i<NUM_COLORS;i++){
        const Vector hudColor=colorTable[i+1];
        Pen::color(hudColor.x,hudColor.y,hudColor.z,1.0f);
        picker_face(picker_inner(colorBounds[i],blocktype_pressed==i||current==i),tp,false);
    }
    Pen::color(1.0f,1.0f,1.0f,1.0f);
    Pen::blend(true);
}
void Hud::renderBlockAndBorder(CGRect recto){
    int type=blocktype;
    if(hud_picker_is_mod(type)){
        // K.2-5: a mod block not yet placed: the build background, then its icon from the definition.
        Pen::color(1.0f,1.0f,1.0f,1.0f);
        Resources::getResources->getTex((mode==MODE_BUILD||mode==MODE_PICK_BLOCK)?ICO_BUILD2_ACTIVE:ICO_BUILD2)->drawTextHalfsies(recto);
        const float sz=fminf(recto.size.width,recto.size.height)*0.6f;
        Pen::textured(true);
        mod_icon(modCellName(type),CGRectMake(recto.origin.x+(recto.size.width-sz)*0.5f,recto.origin.y+(recto.size.height-sz)*0.5f,sz,sz));
        Pen::color(1.0f,1.0f,1.0f,1.0f);
        return;
    }
    if(hud_picker_is_tool(type)){
        // D.3c: a tool is never a table index -- the build background, then its picture (a caption
        // until the Maysunbo art, 2026-10-27).
        Pen::color(1.0f,1.0f,1.0f,1.0f);
        Resources::getResources->getTex((mode==MODE_BUILD||mode==MODE_PICK_BLOCK)?ICO_BUILD2_ACTIVE:ICO_BUILD2)->drawTextHalfsies(recto);
        const float sz=fminf(recto.size.width,recto.size.height)*0.6f;
        Resources::getResources->getArtTex(type==HUD_TOOL_SIGN?ART_SIGN_ICON:ART_CMD_BLOCK)->drawInRect(
            CGRectMake(recto.origin.x+(recto.size.width-sz)*0.5f,recto.origin.y+(recto.size.height-sz)*0.5f,sz,sz));
        return;
    }
    
    
	Pen::color(1.0f,1.0f,1.0f,1.0f);
    if(BlockIcon::isFlat(type)){
        float offsetx;
        float offsety;
        float osize=90;
        if(type!=TYPE_FLOWER)osize=70;
        if(IS_IPAD&&!SUPPORTS_RETINA){
            offsetx=(128-osize)/2.0f/SCALE_WIDTH;
            offsety=(128-osize)/2.0f/SCALE_HEIGHT;
        }else{
            offsetx=(128-osize)/2.0f/2.0f;
            offsety=(128-osize)/2.0f/2.0f;
        }
        
        if(mode==MODE_BUILD||mode==MODE_PICK_BLOCK){
            int tid=ICOICO_FLOWER_ACTIVE;   // QA.23: a flat type outside the four (palette block) gets the flower icon
            if(type==TYPE_GOLDEN_CUBE){
                tid=ICOICO_GOLDCUBE_ACTIVE;
            }else if(type==TYPE_PORTAL_TOP){
                tid=ICOICO_PORTAL_ACTIVE;
            }else if(type==TYPE_DOOR_TOP){
                tid=ICOICO_DOOR_ACTIVE;
            }
            CGRect offrect=recto;
            offrect.origin.x-=offsetx;
            offrect.origin.y-=offsety;
            Resources::getResources->getTex(tid)->drawTextHalfsies(offrect);
        }
        // UI.17: recto is in points, so this is stock's drawTextHalfsies (the art's own size), not
        // BlockIcon::flat, which takes raw pass units and drew a half-scale copy in the 3D view.
        Resources::getResources->getPaintedTex(type,block_paintcolor)->drawTextHalfsies(recto);
        Resources::getResources->getTex(ICO_BUILD_PLUS)->drawTextHalfsies(recto);
        if(type==TYPE_GOLDEN_CUBE){
            CGRect num_rect=recto;
            num_rect.origin.x+=18;
            if(goldencubes!=10){
                num_rect.origin.x+=3;
            }
            num_rect.origin.y-=2;
            if(goldencubes==0){
                Pen::color(1.0f,1.0f,1.0f,.3f);
                Resources::getResources->getTex(TEXT_NUMBERS)->drawNumbers(num_rect,goldencubes);
                Pen::color(1.0f,1.0f,1.0f,1.0f);
            }else{
                Resources::getResources->getTex(TEXT_NUMBERS)->drawNumbers(num_rect,goldencubes);
            }
        }
        return;
    }else
    if(type>=TYPE_STONE_RAMP1&&type<=TYPE_ICE_RAMP4){
        float offsetx;
        float offsety;
        if(IS_IPAD&&!SUPPORTS_RETINA){
            offsetx=(128-90)/2.0f/SCALE_WIDTH;
            offsety=(128-90)/2.0f/SCALE_HEIGHT;
            
            
        }else{
            offsetx=(128-90)/2.0f/2.0f;
            offsety=(128-90)/2.0f/2.0f;
            
        }
        if(mode==MODE_BUILD||mode==MODE_PICK_BLOCK){
            
            recto.origin.x-=offsetx;
           recto.origin.y-=offsety;
            Resources::getResources->getTex(ICO_BUILD3_ACTIVE)->drawTextHalfsies(recto);
            
            recto.origin.x+=offsetx;
            recto.origin.y+=offsety;
        }else{
            Resources::getResources->getTex(ICO_BUILD3)->drawTextHalfsies(recto);
            
        }
    }else{
        float offsetx;
        float offsety;
        
        if(IS_IPAD&&!SUPPORTS_RETINA){
            offsetx=(128-90)/2.0f/SCALE_WIDTH;
            offsety=(128-90)/2.0f/SCALE_HEIGHT;
            
            
        }else{
            offsetx=(128-90)/2.0f/2.0f;
            offsety=(128-90)/2.0f/2.0f;
            
        }
        
        if(mode==MODE_BUILD||mode==MODE_PICK_BLOCK){
            
            recto.origin.x-=offsetx;
            recto.origin.y-=offsety;
            Resources::getResources->getTex(ICO_BUILD2_ACTIVE)->drawTextHalfsies(recto);
            
            recto.origin.x+=offsetx;
            recto.origin.y+=offsety;
        }else{
            Resources::getResources->getTex(ICO_BUILD2)->drawTextHalfsies(recto);
        }
    }
	
    // UX.8-1: the cube itself is BlockIcon's; these are the stock sizes that fit this button's frame art.
    BlockIcon::Geo geo;
    int size=29;
    geo.off=2;
    geo.offx=0;
    geo.offy=4;
    int depth=24;

    CGRect rect=recto;
    if(!IS_RETINA&&SUPPORTS_RETINA){
        depth/=2;
        geo.offy-=2;
    }
    if(IS_IPAD){
        rect.origin.x*=SCALE_WIDTH;
        rect.origin.y*=SCALE_HEIGHT;
        size*=2;
        geo.off*=2;
    }
    geo.x=rect.origin.x;
    geo.y=rect.origin.y;
    geo.size=size;
    geo.depth=depth;
    geo.cory=-3;

    if(type==TYPE_CLOUD&&holding_creature){
        BlockIcon::cube(type,block_paintcolor,geo,BlockIcon::FRONT_ONLY);
        Resources::getResources->getTex(ICO_MOOF)->drawTextNoScale(
         CGRectMake(rect.origin.x+geo.off-geo.offx, rect.origin.y+geo.off-geo.offy,32, 32));
    }else
        BlockIcon::cube(type,block_paintcolor,geo);

    Pen::color(1.0f,1.0f,1.0f,1.0f);
    if(type>=TYPE_STONE_RAMP1&&type<=TYPE_ICE_RAMP4){
             
        Resources::getResources->getTex(ICO_BUILD3_TOP)->drawTextHalfsies(recto);
        Resources::getResources->getTex(ICO_BUILD_PLUS)->drawTextHalfsies(recto);
    }else{
        Resources::getResources->getTex(ICO_BUILD2_TOP)->drawTextHalfsies(recto);
        
         Resources::getResources->getTex(ICO_BUILD_PLUS)->drawTextHalfsies(recto);
    }
    
}

void Hud::renderMenuScreen(){
    // The kit snaps, it does not fade (design-system.md, "Motion"): drawn while the menu is open
    // and not during at1's fade-out, which would leave a full-opacity panel for a few frames.
    if(!inmenu) return;
    using namespace GLW;
    layoutPauseMenu();   // cheap; keeps up with a display-profile switch mid-game
    HudPauseKit* k=pauseKit;
    if(k->builtU!=osPt(1)){
        k->builtU=osPt(1);
        k->title.set("Paused", TXT_BTN_L, UITextAlignmentLeft);
        for(int j=0;j<PM_COUNT;j++) k->btn[j].setLabel(kPauseLabels[j], TXT_BTN_L);
        k->btn[PM_RESUME].setTone(GLW::Button::TONE_CANCEL);   // the default, and what Escape does
    }
    ::Button* r[PM_COUNT]={&rresume,&rsave,&rhome,&rmap,&rcam,&rsettings,&rmods,&rdebug,&rexit};

    // Same GL set-up as GLDialog::render, minus the projection: the HUD's ortho (Graphics::
    // beginHud) is already SCREEN*2, the space GLW draws in.
    Pen::blend(true);
    Pen::blendFunc(R::B_ALPHA);
    Pen::color(1.0f,1.0f,1.0f,1.0f);

    Focus::screen(k,&k->btn[0]);   // UX.7: Return = Resume
    Focus::ownSounds();
    fill(CGRectMake(0,0,SCREEN_WIDTH,SCREEN_HEIGHT), kScrim);
    bevel(k->panel, BEVEL_WINDOW);
    k->title.drawShadowed(k->panel.origin.x+osPt(9), k->titleTop, kText, kWhite);

    for(int j=0;j<PM_COUNT;j++){
        const CGRect art=k->art[j];
        if(art.size.width<=0) continue;
        k->btn[j].setRect(art);
        // The touch area: the hit rect and inbox2's slop.
        k->btn[j].setHitRect(CGRectMake(r[j]->origin.x-4,r[j]->origin.y-4,r[j]->size.width+8,r[j]->size.height+8));
        k->btn[j].setPressed(r[j]->pressed);
        k->btn[j].render();
    }
    Pen::color(1.0f,1.0f,1.0f,1.0f);
}


// D.2p: the page strip's chrome. Rasterised once (and the arrows again only when the layout moves
// them), never per frame. (The tool cells' SIGN / CMD captions became pictures, 2026-10-27.)
struct HudPickerKit {
    GLW::Button prev,next;
    CGRect      prevAt,nextAt;
    int         keyHint;   // what the arrows name: 0 nothing (touch), 1 the keys, 2 the controller's triggers; -1 = not built
    int         glyph;     // the left trigger's picture then
    HudPickerKit() : keyHint(-1), glyph(-1) { prevAt=nextAt=CGRectMake(0,0,0,0); }
};
static HudPickerKit* pickerKit=NULL;
void Hud::renderBlockScreen(){
    if(mode!=MODE_PICK_BLOCK) return;
    using namespace GLW;
    Resources* res=Resources::getResources;
    Pen::blend(true);
    Pen::blendFunc(R::B_ALPHA);

    if(!pickerKit) pickerKit=new HudPickerKit();
    HudPickerKit* k=pickerKit;
    const int lt=eden_pad_in_use()?padGlyphOf(Focus::PAD_LT):-1, keyHint=eden_pad_in_use()?2:eden_profile_touch_chrome()?0:1;
    if(k->keyHint!=keyHint||k->glyph!=lt){
        k->prev.setHudLabel(keyHint==2?"":keyHint==1?"[ <":"<",18.0f);
        k->next.setHudLabel(keyHint==2?"":keyHint==1?"> ]":">",18.0f);
        k->prev.setGlyph(lt);
        k->next.setGlyph(keyHint==2?padGlyphOf(Focus::PAD_RT):-1);
        k->keyHint=keyHint; k->glyph=lt;
    }
    // The art is token-sized under the grid's last row; the hit is picker_hit's (grown downward to the floor).
    auto place=[](GLW::Button& b,CGRect r){
        const float ah=std::min<float>(r.size.height,GLW::osPt(GLW::touchFloor()>0.0f?30:36));
        b.setRect(CGRectMake(r.origin.x,r.origin.y+r.size.height-ah,r.size.width,ah));
        b.setHitRect(picker_hit(r));
    };
    if(memcmp(&k->prevAt,&pickerPrev,sizeof(CGRect))){ k->prevAt=pickerPrev; place(k->prev,pickerPrev); }
    if(memcmp(&k->nextAt,&pickerNext,sizeof(CGRect))){ k->nextAt=pickerNext; place(k->next,pickerNext); }

    // The window is page 1's on both pages (the 2026 game's), grown down over the page strip.
    CGRect panel;
    {
        CGRect cells[NUM_DISPLAY_BLOCKS+2];
        memcpy(cells,blockBounds,sizeof(blockBounds));
        cells[NUM_DISPLAY_BLOCKS]=pickerPrev;
        cells[NUM_DISPLAY_BLOCKS+1]=pickerNext;
        panel=picker_panel(cells,NUM_DISPLAY_BLOCKS+2);
        hudBevel(panel,BEVEL_WINDOW);
    }
    int hudBlocks[NUM_DISPLAY_BLOCKS];
    const int ncells=page_cells(pickerPage,hudBlocks);

    // PAD.6: the controller's highlight, on the current block when it is on this page (keys=false: see the colour picker).
    const CGRect* first=NULL;
    for(int i=0;i<ncells;i++)
        if(picker_stop(pickerPage,i,pickSecondBlock)&&picker_cell_on(hudBlocks[i],blocktype,pickSecondBlock,blocktype_pressed))
            first=&blockBounds[i];
    Focus::screen(blockBounds,NULL,false,first);
    Focus::ownSounds();
    Focus::sideways(picker_sideways_cb);
    Focus::hint(Focus::PAD_B,"Close");
    Focus::hint(Focus::PAD_LB,"Colours");
    if(!pickSecondBlock&&!BuildTools::picking()) Focus::hint(Focus::PAD_X,"Put in slot");   // LT / RT are on the page arrows
    Focus::hintsUnder(panel);

    // Pass 1, chrome: the second-block ring, then the cell. TYPE_CUSTOM is a blank slot, as stock.
    // "Current" is the block a build would place; while a second block is being picked there is
    // no current one (the TNT cell is what started the pick).
    int golden_cubei=-1;
    for(int i=0;i<ncells;i++){
        const int type=hudBlocks[i];
        if(type==TYPE_GOLDEN_CUBE) golden_cubei=i;
        if(type==TYPE_CUSTOM) continue;
        const bool on=picker_cell_on(type,blocktype,pickSecondBlock,blocktype_pressed);
        if(pickSecondBlock&&picker_bt(type)!=-1){
            const float g=du(3);
            const CGRect c=blockBounds[i];
            fill(CGRectMake(c.origin.x-g,c.origin.y-g,c.size.width+g*2.0f,c.size.height+g*2.0f),rgb(0x89c31f));
        }
        hudBevel(blockBounds[i],on?BEVEL_PRESSED:BEVEL_RAISED);
        if(picker_stop(pickerPage,i,pickSecondBlock)) Focus::button(&blockBounds[i],blockBounds[i],false);
    }

    // Pass 2, art: the atlas face (or the item's own icon) inside each cell.
    Pen::textured(true);
    for(int i=0;i<ncells;i++){
        const int type=hudBlocks[i];
        if(type==TYPE_CUSTOM) continue;
        const bool on=picker_cell_on(type,blocktype,pickSecondBlock,blocktype_pressed);
        const CGRect in=picker_inner(blockBounds[i],on);
        if(hud_picker_is_mod(type)){
            mod_icon(modCellName(type),in);
            continue;
        }
        if(hud_picker_is_tool(type)){
            // D.2p captioned these; since 2026-10-27 they are pictured (Maysunbo art).
            Pen::color(1.0f,1.0f,1.0f,1.0f);
            res->getArtTex(type==HUD_TOOL_SIGN?ART_SIGN_ICON:ART_CMD_BLOCK)->drawInRect(in);
            continue;
        }
        if(type==TYPE_FLOWER||type==TYPE_GOLDEN_CUBE||type==TYPE_PORTAL_TOP||type==TYPE_DOOR_TOP){
            int tid=ICO_FLOWER_ICO;
            if(type==TYPE_GOLDEN_CUBE)     tid=ICO_GOLDCUBE;
            else if(type==TYPE_PORTAL_TOP) tid=ICO_PORTAL2;
            else if(type==TYPE_DOOR_TOP)   tid=ICO_DOOR2;
            Pen::color(1.0f,1.0f,1.0f,(type==TYPE_GOLDEN_CUBE&&goldencubes==0)?0.3f:1.0f);
            res->getTex(tid)->drawInRect(in);
            continue;
        }
        Pen::texture((blockinfo[type]&IS_ATLAS2)?res->atlas2->name:res->atlas->name);
        CGPoint tp;
        if(type==TYPE_TNT)                 tp=res->getBlockTex(TEX_TNT_SIDE_COLOR);
        else if(type==TYPE_FIREWORK)       tp=res->getBlockTex(TEX_FIREWORK);
        else if(type==TYPE_BLOCK_TNT)      tp=res->getBlockTex(TEX_BLOCKTNT);
        else if(type==TYPE_LADDER)         tp=res->getBlockTex(blockTypeFaces[type][3]);
        else if(type==TYPE_BRICK)          tp=res->getBlockTex(TEX_BRICK_COLOR);
        else if(IS_NEWBLOCK_TEX(blockTypeFaces[type][5])) tp=res->getBlockTex(NEWBLOCK_COLOR_TEX(blockTypeFaces[type][5]));
        else                               tp=res->getBlockTex(blockTypeFaces[type][5]);
        // Faces whose art already carries its colour draw white; the rest take blockColor, as stock.
        if(trait_paintArtPicker(type))   // K.2-1
            Pen::color(1.0f,1.0f,1.0f,1.0f);
        else
            Pen::colorub(blockColor[type][0],blockColor[type][1],blockColor[type][2],255);
        picker_face(in,tp,type>=TYPE_STONE_RAMP1&&type<=TYPE_ICE_RAMP4);
        if(type==TYPE_CLOUD&&holding_creature){
            const float s=picker_scale();
            Pen::color(1.0f,1.0f,1.0f,1.0f);
            res->getTex(ICO_MOOF)->drawTextNoScale(CGRectMake(in.origin.x*s,in.origin.y*s,32,32));
        }
    }
    Pen::color(1.0f,1.0f,1.0f,1.0f);

    // Pass 3: blocks the second-block pick will not take are veiled rather than faded — the kit's
    // chrome stays solid (design-system.md, "Placeholders and disabled controls").
    // D.2p: a tool cell is veiled the same way until its row lands, and always during that pick.
    for(int i=0;i<ncells;i++){
        const int type=hudBlocks[i];
        if(type==TYPE_CUSTOM) continue;
        if(picker_veiled(type,pickSecondBlock)) fill(blockBounds[i],rgb(0xc9c9c9,0.6f));
    }

    // D.2p: the page strip — the arrows (kit buttons) and one dot per page, the current one filled.
    k->prev.render();
    k->next.render();
    {
        const float d=du(8),gap=du(8);
        const float x0=(pickerPrev.origin.x+pickerPrev.size.width+pickerNext.origin.x)*0.5f
                       -(pickerPageCount()*d+(pickerPageCount()-1)*gap)*0.5f;
        const float y=pickerPrev.origin.y+(pickerPrev.size.height-d)*0.5f;
        for(int p=0;p<pickerPageCount();p++){
            const float x=x0+p*(d+gap);
            fill(CGRectMake(x,y,d,d),rgb(0x000000));
            if(p!=pickerPage) fill(CGRectMake(x+u(),y+u(),d-2.0f*u(),d-2.0f*u()),rgb(0xc9c9c9));
        }
    }
    Pen::color(1.0f,1.0f,1.0f,1.0f);

    // The golden-cube count, where stock put it on that cell.
    if(golden_cubei>=0){
        CGRect num_rect=blockBounds[golden_cubei];
        num_rect.origin.x+=18;
        if(goldencubes!=10){
            num_rect.origin.x+=3;
        }
        num_rect.origin.y-=2;
        Pen::color(1.0f,1.0f,1.0f,goldencubes==0?.3f:1.0f);
        Resources::getResources->getTex(TEXT_NUMBERS)->drawNumbers(num_rect,goldencubes);
        Pen::color(1.0f,1.0f,1.0f,1.0f);
    }
	
	
	return;
}

// ---- UX.8-4: the hotbar strip (docs/ui.md "Hotbar"). Drawn in the HUD's point space; the icons are
// BlockIcon's, which draw in raw pass units (point x `sc`). No hit rects yet (UX.8-5).
#include "eden_settings.h"   // the keybind accessors (QA.19)

// UX.8-5: where the strip is this frame. Shared by renderHotbar and every hit test, so a cell is
// exactly where it is drawn. `start` is the first visible slot (the window follows the selection until a
// swipe or chevron slides it; the slide is dropped when the selection changes).

// PAD.8: the button hints in play (docs/ui.md "Button pictures and the hint bar").
extern float eden_gamepad_hints;             // Settings.cpp
extern "C" int eden_display_menu_pct(void);  // DisplayProfile.cpp
extern "C" int eden_ui_wants_cursor(void);
static bool nothingOverPlay(const Hud* h){
    return !h->hideui&&!h->inmenu&&at1<=0&&at2<=0&&at3<=0&&h->mode!=MODE_PICK_BLOCK&&h->mode!=MODE_PICK_COLOR&&!eden_ui_wants_cursor();
}
static bool padHintsShown(const Hud* h){ return eden_pad_in_use()&&eden_gamepad_hints!=0.0f&&nothingOverPlay(h); }
static float padHintRow(){ return GLW::padGlyphSize()+GLW::du(4); }   // the row the trigger hints take by the strip

bool Hud::hotbarLayout(HbLayout* L){
    using namespace GLW;
    if(!eden_get_hotbar_shown()||inmenu||at1>0||mode==MODE_NONE||mode==MODE_SELECT||BuildTools::picking()||hideui) return false;
    const bool touch=eden_profile_touch_chrome()!=0;
    const CGRect safe=GLW::safeRect();
    const float s0x=safe.origin.x,s0y=safe.origin.y;
    const float sT=s0y+safe.size.height;
    const float gap=2*GLW::u();
    const int NS=Hotbar::SLOTS;
    int n=NS;
    float cell,y,left;
    if(!touch){   // desktop: bottom centre
        cell=du(40);
        y=s0y+du(8);
        left=s0x+(safe.size.width-(NS*cell+(NS-1)*gap))*0.5f;
        left=floorf(left);
    }else{        // touch: top centre, between the corner buttons and the mode column; 9, else 7, else 5 cells
        const float tagEnd=s0x+((consoleBtnShown()||MpWorld::active())?175.0f:121.0f)+(ServerMenu::offered()?50.0f:0.0f);
        const float ends=padHintsShown(this)?padGlyphSize()+gap:0.0f;   // PAD.8: LB and RB
        const float lo=tagEnd+8+ends,hi=HUDR_X-8-ends;
        const int tiers[3]={9,7,5};
        cell=0;
        for(int t=0;t<3;t++){
            const float c=floorf(fminf(44.0f,(hi-lo-gap*(tiers[t]-1))/tiers[t]));
            n=tiers[t];
            cell=c;
            if(c>=36.0f) break;
        }
        if(cell<20.0f) return false;   // below the guard tier nothing sensible fits
        y=sT-cell;
        left=floorf(lo+((hi-lo)-(n*cell+(n-1)*gap))*0.5f);
    }
    const float stripW=n*cell+(n-1)*gap;
    const CGRect strip=CGRectMake(left,y,stripW,cell+du(2));
    // A picker hides the strip when its panel is in the way (always, on the touch top strip).
    if(mode==MODE_PICK_BLOCK||mode==MODE_PICK_COLOR||at2>0||at3>0){
        const CGRect& p=rpaintframe;
        if(touch||(strip.origin.x<p.origin.x+p.size.width&&strip.origin.x+strip.size.width>p.origin.x&&
                   strip.origin.y<p.origin.y+p.size.height&&strip.origin.y+strip.size.height>p.origin.y)) return false;
    }
    const int sel=Hotbar::get().selected();
    int start=0;
    if(n<NS){
        if(s_hbSlide>=0&&s_hbSlideSel==sel) start=s_hbSlide;
        else{
            start=(sel>=0?sel:0)-n/2;
            if(start<0)start=0;
            if(start>NS-n)start=NS-n;
        }
    }
    L->touch=touch;L->n=n;L->start=start;L->cell=cell;L->gap=gap;L->left=left;L->y=y;L->stripW=stripW;L->strip=strip;
    return true;
}

// Hit rects, in the HUD's point space (y up): the nine cells abut (each takes half a gap either side) so no
// two overlap, and on touch each is at least touchFloor() tall, hanging down from the top edge. The chevrons
// sit just outside the strip, between its ends and the neighbouring HUD buttons.
Button Hud::hotbarButton(int idx){
    Button b;
    b.origin=CGPointMake(0,0);b.size=CGSizeMake(0,0);b.pressed=false;
    HbLayout L;
    if(idx<0||idx>10||!hotbarLayout(&L)) return b;
    const float pitch=L.cell+L.gap;
    float top,h;
    if(L.touch){
        h=fmaxf(L.cell,GLW::touchFloor());
        top=L.y+L.cell;
    }else{
        h=L.cell+2*GLW::u();
        top=L.y+h;
    }
    const float y0=top-h;
    if(idx<9){
        const int k=idx-L.start;
        if(k<0||k>=L.n) return b;
        const float x0=L.left+k*pitch-(k==0?0:L.gap*0.5f);
        const float x1=L.left+k*pitch+L.cell+(k==L.n-1?0:L.gap*0.5f);
        b.origin=CGPointMake(x0,y0);b.size=CGSizeMake(x1-x0,h);
        return b;
    }
    if(L.n>=Hotbar::SLOTS) return b;
    const float w=GLW::du(14);
    if(idx==9&&L.start>0){b.origin=CGPointMake(L.left-L.gap-w,y0);b.size=CGSizeMake(w,h);}
    if(idx==10&&L.start+L.n<Hotbar::SLOTS){b.origin=CGPointMake(L.left+L.stripW+L.gap,y0);b.size=CGSizeMake(w,h);}
    return b;
}

static bool hb_in(float x,float y,const Button& b){
    return b.size.width>0&&x>=b.origin.x&&x<b.origin.x+b.size.width&&y>=b.origin.y&&y<b.origin.y+b.size.height;
}

// The strip target under a point: a slot 0-8, -1 none, -2/-3 the left/right chevron.
int Hud::hotbarCellAt(float x,float y){
    if(hb_in(x,y,hotbarButton(9))) return -2;
    if(hb_in(x,y,hotbarButton(10))) return -3;
    for(int i=0;i<Hotbar::SLOTS;i++) if(hb_in(x,y,hotbarButton(i))) return i;
    return -1;
}

void Hud::hotbarTarget(int i){
    Hotbar::get().setPickerTarget(i);
    s_hbChoosing=true;
    char buf[40];
    std::snprintf(buf,sizeof(buf),"Choosing for slot %d",i+1);
    sb->setStatus(buf,999);
}

bool Hud::hotbarActivate(int i){
    if(i<0||i>=Hotbar::SLOTS) return false;
    Hotbar& hb=Hotbar::get();
    const HotbarSlot& s=hb.slot(i);
    if(mode==MODE_PICK_BLOCK||mode==MODE_PICK_COLOR){hotbarTarget(i);return true;}
    const bool inUse=(mode==MODE_BUILD||mode==MODE_PAINT);
    if(s.kind==HOTBAR_EMPTY||(i==hb.selected()&&inUse)){   // H7: open the picker for this slot
        const bool colours=s.kind==HOTBAR_COLOUR;
        openPicker(colours,colours?MODE_PAINT:MODE_BUILD);
        Resources::getResources->playSound(S_MENU_BUTTON_PRESS);
        hotbarTarget(i);
        return true;
    }
    return hb.select(i);
}

bool Hud::hotbarAssignAt(int slot,int x,int y){
    if(slot<0||slot>=Hotbar::SLOTS) return false;
    HotbarSlot hs;
    if(mode==MODE_PICK_COLOR){
        for(int i=0;i<NUM_COLORS;i++)
            if(inbox(x,y,colorBounds[i])){hs=HotbarSlot::paint(i+1);break;}
    }else if(mode==MODE_PICK_BLOCK){
        int cells[NUM_DISPLAY_BLOCKS];
        page_cells(pickerPage,cells);
        for(int i=0;i<pickerCellCount(pickerPage);i++){
            if(!inbox(x,y,blockBounds[i])) continue;
            const int t=cells[i];
            if(hud_picker_is_mod(t)){
                const std::string nm=modCellName(t);
                if(!nm.empty()) hs=HotbarSlot::modBlock(nm);
            }else if(hud_picker_is_tool(t)){
                if(pickerToolEnabled(t)) hs=HotbarSlot::block(t,t==HUD_TOOL_SIGN?paintColor:0);
            }else if(t==TYPE_GOLDEN_CUBE){
                if(goldencubes>0) hs=HotbarSlot::block(t,20);
            }else if(t==TYPE_DOOR_TOP){
                hs=HotbarSlot::block(t,20);
            }else if(t!=TYPE_BLOCK_TNT&&t!=TYPE_CUSTOM&&t>0){
                hs=HotbarSlot::block(t,0);
            }
            break;
        }
    }
    if(hs.kind==HOTBAR_EMPTY) return false;
    Hotbar::get().assign(slot,hs);
    sb->setStatus("Slot "+std::to_string(slot+1)+": "+Hotbar::label(hs),2.0f);
    return true;
}

void Hud::drawSlotIcon(const HotbarSlot& sl,CGRect in){
    const float sc=IS_IPAD?SCALE_WIDTH:1.0f;
    const CGRect raw=CGRectMake(in.origin.x*sc,in.origin.y*sc,in.size.width*sc,in.size.height*sc);
    Pen::textured(true);
    Pen::color(1,1,1,1);
    if(sl.kind==HOTBAR_EMPTY){
        BlockIcon::drawEmpty(raw);
    }else if(sl.kind==HOTBAR_COLOUR){
        BlockIcon::drawSwatch(sl.colour,raw);
    }else if(!sl.mod.empty()){
        BlockIcon::drawMod(sl.mod,sl.colour,raw);
        if(sl.colour) BlockIcon::chip(sl.colour,raw);
    }else if(hud_picker_is_tool(sl.type)){
        Resources::getResources->getArtTex(sl.type==HUD_TOOL_SIGN?ART_SIGN_ICON:ART_CMD_BLOCK)->drawInRect(in);
    }else{
        BlockIcon::draw(sl.type,sl.colour,raw);
        if(sl.colour) BlockIcon::chip(sl.colour,raw);
    }
}

CGRect Hud::playRect(){
    CGRect r=GLW::safeRect();
    HbLayout L;
    if(!hotbarLayout(&L)) return r;
    const float row=padHintsShown(this)?padHintRow():0.0f,top=r.origin.y+r.size.height;
    if(L.touch) r.size.height=L.y-GLW::du(4)-row-r.origin.y;
    else{
        r.origin.y=L.y+L.cell+GLW::du(8)+row;
        r.size.height=top-r.origin.y;
    }
    return r;
}

// Behind HUD words that sit on the world: white alone is lost against a bright sky.
static void wordPlate(float x,float yMid,float w,float h){
    GLW::fill(x-GLW::du(3),yMid-h*0.5f-GLW::du(2),w+GLW::du(6),h+GLW::du(4),GLW::rgb(0x000000,0.6f));
    Pen::textured(true);
}

void Hud::renderHotbar(){
    using namespace GLW;
    GLW::Toast::setLift(0);
    const bool hints=padHintsShown(this);
    HbLayout L;
    if(!hotbarLayout(&L)) return;
    const bool touch=L.touch;
    const float hintRow=hints?padHintRow():0.0f;
    const int NS=Hotbar::SLOTS;
    const int n=L.n;
    const float cell=L.cell,gap=L.gap,left=L.left,y=L.y,stripW=L.stripW;
    if(!touch) GLW::Toast::setLift(cell+du(8)+du(8)+hintRow);   // the status toast sits above the strip

    Hotbar& hb=Hotbar::get();
    const int sel=hb.selected();
    const int start=L.start;
    static int lastSel=-2;
    if(sel!=lastSel){
        if(lastSel!=-2&&sel>=0) s_hbLabelT=1.5f;
        lastSel=sel;
    }
    const float sc=IS_IPAD?SCALE_WIDTH:1.0f;
    const bool inUse=(mode==MODE_BUILD||mode==MODE_PAINT||mode==MODE_PICK_BLOCK||mode==MODE_PICK_COLOR);
    const float u1=GLW::u();
    Pen::color(1,1,1,1);
    Pen::blend(true);
    Pen::blendFunc(R::B_ALPHA);
    static GLW::Label hintLbl[Hotbar::SLOTS];
    static std::string hintTxt[Hotbar::SLOTS];
    static float hintPt=0;
    static GLW::Label chevL,chevR;
    // OPT.F3: the shadows and fills of every slot are one draw, the dim veils and borders another; the icons
    // between them keep their own order (a cell never reaches its neighbour's, so the pixels are the same).
    GLW::FillBatch under,over;
    for(int k=0;k<n;k++){
        const int i=start+k;
        const bool cur=(i==sel);
        const CGRect r=CGRectMake(left+k*(cell+gap),y+(cur?2*u1:0),cell,cell);
        under.add(r.origin.x+2*u1,r.origin.y-2*u1,r.size.width,r.size.height,GLW::rgb(0x000000,0.35f));   // the hard drop shadow
        under.add(r,GLW::rgb(cur?0x2c2b2b:0x000000,cur?0.8f:0.55f));
    }
    under.flush();
    for(int k=0;k<n;k++){
        const int i=start+k;
        const HotbarSlot& sl=hb.slot(i);
        const bool cur=(i==sel);
        CGRect r=CGRectMake(left+k*(cell+gap),y+(cur?2*u1:0),cell,cell);
        const float pad=fmaxf(2.0f,floorf(cell*0.12f));
        const CGRect in=CGRectMake(r.origin.x+pad,r.origin.y+pad,r.size.width-pad*2,r.size.height-pad*2);
        const CGRect raw=CGRectMake(in.origin.x*sc,in.origin.y*sc,in.size.width*sc,in.size.height*sc);
        const bool ok=sl.kind==HOTBAR_EMPTY||handAvailable(sl);
        drawSlotIcon(sl,in);
        Pen::textured(false);
        Pen::color(1,1,1,1);
        Pen::blend(true);
        Pen::blendFunc(R::B_ALPHA);
        if(!ok){   // not holdable here (a mod block this world lacks): dimmed
            GLW::fill(r,GLW::rgb(0x000000,0.6f));
            Pen::textured(true);
            BlockIcon::drawEmpty(raw);
            Pen::textured(false);
        }
        if(cur) over.border(r,3*u1,GLW::rgb(0x89c31f,inUse?1.0f:0.45f));   // the picker's "chosen" lime; dim when the hand is a mine/burn tool
        else    over.border(r,2*u1,GLW::rgb(0x646464));
        char nm[16];
        std::snprintf(nm,sizeof(nm),"hotbar%d",i+1);
        if(eden_pad_in_use()){   // PAD.8: the slot's button, if the player gave it one, in the number's place
            const int g=hints?padGlyph(nm):-1;
            if(g>=0){
                Pen::textured(true);
                drawPadGlyph(g,r.origin.x+u1,r.origin.y+r.size.height-padGlyphSize()*0.5f);
                Pen::textured(false);
            }
        }else if(!touch){   // key hint: the live binding of hotbarN
            const char* kl=eden_keybind_code_label(eden_keybind_get(eden_keybind_index(nm)));
            if(kl&&*kl){
                const float hpt=GLW::textPt(11,FACE_DISPLAY);   // the 15 pt display floor, UI.9
                if(hintTxt[i]!=kl||hintPt!=hpt){hintTxt[i]=kl;hintPt=hpt;hintLbl[i].set(kl,hpt,UITextAlignmentLeft);}
                hintLbl[i].draw(r.origin.x+3*u1+(cur?3*u1:0),r.origin.y+r.size.height-2*u1-(cur?3*u1:0),GLW::rgb(0xffffff,0.85f));
            }
        }
    }
    over.flush();
    if(n<NS){   // more slots that way
        if(chevL.empty()){chevL.set("<",du(14),UITextAlignmentCenter);chevR.set(">",du(14),UITextAlignmentCenter);}
        const auto chevron=[&](const GLW::Label& l,float cx){
            wordPlate(cx-GLW::du(2),y+cell*0.5f,GLW::du(4),l.height());
            l.drawCentered(cx,y+cell*0.5f+l.height()*0.5f,GLW::kWhite);
        };
        if(start>0) chevron(chevL,left-GLW::du(6));
        if(start+n<NS) chevron(chevR,left+stripW+GLW::du(6));
    }
    // The item name for 1.5 s after a selection change; above the strip (desktop) or below it (touch).
    static GLW::Label nameLbl;
    static std::string nameTxt;
    if(s_hbLabelT>0&&sel>=0){
        const std::string t=Hotbar::label(hb.slot(sel));
        if(t!=nameTxt||nameLbl.empty()){nameTxt=t;nameLbl.set(t.c_str(),du(16),UITextAlignmentCenter);}
        const float cx=left+stripW*0.5f;
        const float yTop=touch?y-du(6)-hintRow:y+cell+du(2)*2+du(6)+hintRow+nameLbl.height();
        wordPlate(cx-nameLbl.width()*0.5f,yTop-nameLbl.height()*0.5f,nameLbl.width(),nameLbl.height());
        nameLbl.drawCentered(cx,yTop,GLW::kWhite);
    }
    Pen::textured(true);
    Pen::color(1,1,1,1);
}

// MX.3a: eden.hud's panels (ModScript holds what they say; the place and the look are decided here). Side by side at
// the top of the play area, so even the four-row limit stays clear of the crosshair, between the corner buttons and
// the tool column. One fill batch, one word sheet, one icon batch.
static GLW::WordSheet& modHudWords(){ static GLW::WordSheet w; return w; }
static std::string modHudValue(const ModScript::HudRow& r){
    if(r.type!=ModScript::HUD_TIMER) return r.type==ModScript::HUD_TEXT?r.text:std::string();
    // a countdown shows 0:01 until it ends; a count-up shows the seconds gone by
    const long s=(long)(r.run<0?ceil(r.num-1e-4):floor(r.num+1e-4));
    char b[32];
    if(s>=3600) std::snprintf(b,sizeof b,"%ld:%02ld:%02ld",s/3600,s/60%60,s%60);
    else std::snprintf(b,sizeof b,"%ld:%02ld",s/60,s%60);
    return b;
}
// `s` cut to `room`, ending "..".
static std::string modHudFit(const std::string& s,float room){
    if(s.empty()||modHudWords().width(s)<=room) return s;
    std::string head=s;
    while(!head.empty()){
        while(!head.empty()&&((unsigned char)head.back()&0xC0)==0x80) head.pop_back();
        if(!head.empty()) head.pop_back();
        if(modHudWords().width(head+"..")<=room) break;
    }
    return head+"..";
}
struct ModHudBox { ModScript::HudPanel* panel; CGRect r; int rows; float iconW,labelW,valueW; };
static_assert(ModScript::HUD_PANELS_SHOWN==2,"Hud::ModHudDrawn::rect");
static int modHudLayout(Hud* h,ModHudBox out[ModScript::HUD_PANELS_SHOWN]){
    using namespace GLW;
    ModScript::HudPanel* panel[ModScript::HUD_PANELS_SHOWN];
    const int have=ModScript::hudPanels(panel);
    if(!have||!nothingOverPlay(h)||h->mode==MODE_SELECT||h->mode==MODE_CAMERA||ToolWheel::isOpen()) return 0;
    const float pad=osPt(6),gap=osPt(6),sep=osPt(10),rowH=osPt(18),iconW=osPt(12)+osPt(4);
    int n=0,used=0,most=0;
    for(int i=0;i<have&&used<ModScript::HUD_ROWS_SHOWN;i++){
        ModHudBox& b=out[n++];
        b.panel=panel[i];
        b.rows=std::min((int)panel[i]->rows.size(),ModScript::HUD_ROWS_SHOWN-used);
        used+=b.rows;
        most=std::max(most,b.rows);
        b.iconW=b.labelW=b.valueW=0;
        for(int k=0;k<b.rows;k++){
            const ModScript::HudRow& r=panel[i]->rows[k];
            if(r.icon>=0) b.iconW=iconW;
            b.labelW=fmaxf(b.labelW,modHudWords().width(r.label));
            b.valueW=fmaxf(b.valueW,r.type==ModScript::HUD_BAR?osPt(56):modHudWords().width(modHudValue(r)));
        }
    }
    const CGRect safe=safeRect(),area=h->playRect();
    const float top=floorf(area.origin.y+area.size.height-du(4)),low=top-(most*rowH+2*osPt(4));
    float lo=safe.origin.x+gap,hi=safe.origin.x+safe.size.width-gap;
    const auto beside=[&](const ::Button& b){ return b.size.width>0&&b.origin.y<top&&b.origin.y+b.size.height>low; };
    float corner=safe.origin.x;   // the gear, and the console button by it
    for(const ::Button* b:{&h->rmenu,&h->rcons}){
        if(b==&h->rcons&&!consoleBtnShown()) continue;
        corner=fmaxf(corner,b->origin.x+b->size.width);
    }
    const bool tagRow=top>safe.origin.y+safe.size.height-du(24);   // the version tag, right of those buttons
    lo=fmaxf(lo,corner+gap+(tagRow?du(6)+osPt(72):0.0f));
    for(const ::Button* b:{&h->rmine,&h->rburn,&h->rbuild,&h->rpaint})
        if(beside(*b)) hi=fminf(hi,b->origin.x-gap);
    float want[ModScript::HUD_PANELS_SHOWN],all=0;
    for(int i=0;i<n;i++){
        ModHudBox& b=out[i];
        want[i]=fmaxf(fmaxf(2*pad+b.iconW+b.labelW+sep+b.valueW,osPt(130)),b.panel->widthPt*osPt(1));
        b.panel->widthPt=want[i]/osPt(1);
        all+=want[i];
    }
    const float space=hi-lo-gap*(n-1);
    float total=gap*(n-1);
    for(int i=0;i<n;i++){
        ModHudBox& b=out[i];
        // an equal share, or more when the other panel leaves it
        const float w=floorf(fminf(want[i],fmaxf(space/n,space-(all-want[i])))),inner=w-2*pad-b.iconW-sep;
        if(b.labelW+b.valueW>inner) b.labelW=fminf(b.labelW,fmaxf(inner-b.valueW,inner*0.5f));
        b.valueW=inner-b.labelW;
        const float high=b.rows*rowH+2*osPt(4);
        b.r=CGRectMake(0,top-high,w,high);
        total+=w;
    }
    float x=floorf(fmaxf(lo,fminf(safe.origin.x+(safe.size.width-total)*0.5f,hi-total)));
    for(int i=0;i<n;i++){ out[i].r.origin.x=x; x+=out[i].r.size.width+gap; }
    return n;
}
void Hud::renderModHud(){
    using namespace GLW;
    ModHudBox box[ModScript::HUD_PANELS_SHOWN];
    const int n=modHudLayout(this,box);
    if(!n) return;
    const auto draws=[](){ long t=0; for(long d:R::counts().draws) t+=d; return t; };
    const long before=draws();
    const float pad=osPt(6),sep=osPt(10),rowH=osPt(18),isz=osPt(12);
    Pen::blend(true);
    Pen::blendFunc(R::B_ALPHA);
    FillBatch fills;
    IconBatch icons;
    for(int i=0;i<n;i++){
        const ModHudBox& b=box[i];
        fills.add(b.r,rgb(0x2c2b2b,0.8f));
        fills.border(b.r,2*u(),rgb(0x646464));
        for(int k=0;k<b.rows;k++){
            const ModScript::HudRow& r=b.panel->rows[k];
            const float mid=b.r.origin.y+b.r.size.height-osPt(4)-(k+0.5f)*rowH;
            if(r.icon>=0) icons.add(r.icon,CGRectMake(b.r.origin.x+pad,mid-isz*0.5f,isz,isz),kWhite);
            if(r.type==ModScript::HUD_BAR){
                const float bx=b.r.origin.x+pad+b.iconW+b.labelW+sep,bh=osPt(8);
                fills.add(bx,mid-bh*0.5f,b.valueW,bh,rgb(0x000000,0.6f));
                if(r.num>0) fills.add(bx,mid-bh*0.5f,b.valueW*(float)r.num,bh,rgb(0x89c31f));
            }
        }
        modHud.rect[i]=b.r;
        modHud.rows+=b.rows;
    }
    fills.flush();
    icons.flush();
    WordSheet& words=modHudWords();
    for(int i=0;i<n;i++){
        const ModHudBox& b=box[i];
        for(int k=0;k<b.rows;k++){
            const ModScript::HudRow& r=b.panel->rows[k];
            const float yTop=b.r.origin.y+b.r.size.height-osPt(4)-(k+0.5f)*rowH+words.height()*0.5f;
            words.draw(modHudFit(r.label,b.labelW),b.r.origin.x+pad+b.iconW,yTop,rgb(0xc8c8c8));
            if(r.type==ModScript::HUD_BAR) continue;
            const std::string v=modHudFit(modHudValue(r),b.valueW);
            if(!v.empty()) words.draw(v,b.r.origin.x+b.r.size.width-pad-words.width(v),yTop,kWhite);
        }
    }
    words.flush();
    modHud.panels=n;
    modHud.draws=draws()-before;
    Pen::textured(true);
    Pen::color(1,1,1,1);
}

// PAD.8: LB and RB at the ends of the hotbar, and what the triggers and the pick button do now, by the strip
// (above it at the bottom of the screen, below it at the top; with no strip, at the bottom). Pictures follow
// the bindings; a button without one is named, an unbound action has no hint. With an empty hand, only the way back:
// the tool wheel. Under the wheel: its own fixed buttons.
// PAD.12: the controls card. "Bigger text" is for a couch: a full-screen desktop, a step of UI scale at a time.
static int padCardBiggerStep(){   // the ui_scale choice above the size in use; 0 = not offered
    static const int kMenuPct[]={100,125,150,175,200};   // ui_scale's choices after Auto
    const int full=eden_settings_index_of("fullscreen");
    const int pct=eden_display_menu_pct();   // 0 on touch
    if(!pct||full<0||eden_settings_get(full)==0.0f) return 0;
    for(int i=0;i<5;i++) if(kMenuPct[i]>pct) return i+1;
    return 0;
}
static void padCardChosen(int j){
    const int step=padCardBiggerStep();
    if(j!=0||!step) return;   // Done
    eden_settings_set(eden_settings_index_of("ui_scale"),(float)step);
    eden_pad_card_show();     // again, at the new size
}
void eden_pad_card_show(){
    static const char* const kDone[]={"Done"};
    static const char* const kBigger[]={"Bigger text","Done"};
    const bool bigger=padCardBiggerStep()!=0;
    GLDialog::show("Controller",NULL,bigger?kBigger:kDone,bigger?2:1,padCardChosen);
    const auto code=[](const char* a){
        const int i=eden_padbind_index(a);
        const int c=eden_padbind_get(i);
        return c>=0?c:eden_padbind_fixed(i);
    };
    const int stickL=7,stickR=8;   // the stick pictures: SDL's stick-click buttons
    GLDialog::setPadList({
        {stickL,-1,"Walk (left stick)"},{stickR,-1,"Look (right stick)"},{code("jump"),-1,"Jump"},{code("crouch"),-1,"Crouch"},
        {code("sprint"),-1,"Sprint"},{code("cameraView"),-1,"Camera view"},{code("menu"),-1,"Pause"},
        {code("mine"),-1,"Mine"},{code("build"),-1,"Build, paint"},{code("hotbarPrev"),code("hotbarNext"),"Hotbar"},
        {code("toolMenu"),-1,"Blocks, colours"},{code("toolWheel"),-1,"Tool wheel"},{code("pickBlock"),-1,"Pick block"},
        {code("use"),-1,"Use"},        {code("fireTool"),-1,"Fire"},
    });
}

// What Use would do (UseAction::target()): under the crosshair with a keyboard or a controller, by the live binding;
// on touch a round button on the thing itself.
extern float eden_key_hints;                 // Settings.cpp
static int useCode(){
    return eden_pad_in_use()?eden_padbind_get(eden_padbind_index("use")):eden_keybind_get(eden_keybind_index("use"));
}
// The verb as text: one label, re-set when it changes (a mod's creature names its own, so the hint cache would grow).
static const GLW::Label& useLabel(){
    static GLW::Label label;
    static std::string was;
    const char* verb=UseAction::verb();
    if(label.empty()||was!=verb){ was=verb; label.set(verb,GLW::TXT_BTN,UITextAlignmentLeft); }
    return label;
}
bool Hud::useHintShown(){
    if(!UseAction::target().kind||eden_touch_controls_shown()||!nothingOverPlay(this)) return false;
    return eden_pad_in_use()?eden_gamepad_hints!=0.0f&&useCode()>=0:eden_key_hints!=0.0f&&useCode()!=0;
}

// The Use button goes on the thing's middle, or as near to it as the screen's edges and the other buttons leave room. It
// keeps still under a finger.
void Hud::placeUseButton(){
    const UseAction::Target& t=UseAction::target();
    if(!t.kind||!eden_touch_controls_shown()||!nothingOverPlay(this)){
        ruse.size=CGSizeMake(0,0);
        ruse.pressed=false;
        return;
    }
    if(UseAction::held()&&ruse.size.width>0) return;
    ruse.pressed=false;
    extern bool CROUCH_ENABLED;
    extern CGRect padbounds;   // Joystick.cpp
    const float side=45,apart=9;   // past the 4 points of slop each button's hit rect has (inbox2)
    const float wide=fmaxf(side,ceilf(useLabel().width())+16);   // a mod's verb may be longer than "Close"
    std::vector<CGRect> taken;
    const auto add=[&](CGRect r){
        if(r.size.width>0) taken.push_back(CGRectMake(r.origin.x-apart,r.origin.y-apart,r.size.width+2*apart,r.size.height+2*apart));
    };
    for(const Button* b:{&rmine,&rburn,&rbuild,&rpaint,&rmenu,&rjumphit}) add(RectFromButton(*b));
    if(CROUCH_ENABLED||FLY_MODE) add(RectFromButton(rcrouchhit));
    if(FLY_ALLOWED) add(RectFromButton(rflyhit));
    if(consoleBtnShown()) add(RectFromButton(rcons));
    if(BuildTools::available()) add(RectFromButton(rtools));
    if(sizeButtonShown()) add(RectFromButton(rsize));
    if(use_joystick) add(padbounds);
    for(int i=0;i<=10;i++) add(RectFromButton(hotbarButton(i)));
    ModHudBox panels[ModScript::HUD_PANELS_SHOWN];   // MX.3a: not over a mod's panel either
    for(int i=0,n=modHudLayout(this,panels);i<n;i++) add(panels[i].r);
    const CGRect area=playRect();
    const float x0=area.origin.x,x1=x0+area.size.width-wide,y0=area.origin.y,y1=y0+area.size.height-side;
    const float wx=fminf(fmaxf(t.sx-wide/2,x0),x1),wy=fminf(fmaxf(t.sy-side/2,y0),y1);
    const auto free=[&](float x,float y){
        for(const CGRect& r:taken)
            if(x<r.origin.x+r.size.width&&x+wide>r.origin.x&&y<r.origin.y+r.size.height&&y+side>r.origin.y) return false;
        return true;
    };
    float bx=wx,by=wy;
    if(!free(wx,wy)){   // the nearest free spot lies against the side of something, or of two things
        std::vector<float> xs={wx},ys={wy};
        for(const CGRect& r:taken){
            for(float x:{r.origin.x-wide,r.origin.x+r.size.width}) if(x>=x0&&x<=x1) xs.push_back(x);
            for(float y:{r.origin.y-side,r.origin.y+r.size.height}) if(y>=y0&&y<=y1) ys.push_back(y);
        }
        float best=1e9f;
        for(float x:xs) for(float y:ys){
            const float d=hypotf(x-wx,y-wy);
            if(d<best&&free(x,y)){best=d;bx=x;by=y;}
        }
    }
    ruse.origin=CGPointMake(bx,by);
    ruse.size=CGSizeMake(wide,side);
}

void Hud::renderUse(){
    using namespace GLW;
    m_useHint.clear();
    const bool button=ruse.size.width>0;
    if(!button&&!useHintShown()) return;
    Pen::color(1,1,1,1);
    Pen::blend(true);
    Pen::blendFunc(R::B_ALPHA);
    const char* verb=UseAction::verb();
    const Label& text=useLabel();
    if(button){
        const float r=ruse.size.height*0.5f,cx=ruse.origin.x+ruse.size.width*0.5f,cy=ruse.origin.y+r,step=u();
        const float mid2=ruse.size.width*0.5f-r;   // half the straight part: 0 = a circle
        FillBatch disc;
        const auto rows=[&](float radius,Color c){   // a circle, or a capsule, of one-line strips
            for(float y=-radius;y<radius;y+=step){
                const float mid=y+step*0.5f,half=sqrtf(fmaxf(radius*radius-mid*mid,0));
                disc.add(cx-mid2-half,cy+y,2*(mid2+half),step,c);
            }
        };
        rows(r,rgb(0xffffff,0.9f));
        rows(r-2*step,rgb(ruse.pressed?0x89c31f:0x2c2b2b));
        disc.flush();
        text.draw(cx-text.width()*0.5f,cy+text.height()*0.5f,kWhite);
    }else{
        const int c=useCode();
        const bool pad=eden_pad_in_use()!=0;
        const char* name=pad?eden_padbind_code_label(c):eden_keybind_code_label(c);
        const float size=padGlyphSize(),near=du(4);
        const float w=hintButtonWidth(c,pad);
        const float all=w+near+text.width();
        const float x=floorf(SCREEN_WIDTH*0.5f-all*0.5f),yMid=floorf(SCREEN_HEIGHT*0.5f-du(32));
        fill(x-near,yMid-size*0.5f-du(3),all+2*near,size+du(6),rgb(0x000000,0.6f));
        drawHintButton(c,pad,x,yMid,kWhite);
        Pen::textured(true);
        text.draw(x+w+near,yMid+text.height()*0.5f,kWhite);
        m_useHint=std::string(name)+" "+verb;
    }
    Pen::textured(true);
    Pen::color(1,1,1,1);
}

void Hud::renderPadHints(){
    using namespace GLW;
    if(!padHintsShown(this)||(mode==MODE_SELECT&&!ToolWheel::isOpen())) return;   // Select mode's buttons carry their own
    struct PadHint { int code; const char* text; };
    const auto code=[](const char* a){ return eden_padbind_get(eden_padbind_index(a)); };
    const int tool=eden_build_tool_mode();
    const std::vector<PadHint> hints=ToolWheel::isOpen()?std::vector<PadHint>{{Focus::PAD_A,"Take"},{Focus::PAD_B,"Cancel"}}
        :mode==MODE_NONE?std::vector<PadHint>{{code("toolWheel"),"Tools"}}
        :std::vector<PadHint>{{code("mine"),"Mine"},
            {code("build"),tool==MODE_PAINT?"Paint":tool==MODE_BURN?"Burn":"Build"},
            {code("pickBlock"),"Pick"}};
    const auto width=[](int c){ return hintButtonWidth(c,true); };
    const auto button=[](int c,float x,float yMid){ drawHintButton(c,true,x,yMid,kWhite); };
    const float sz=padGlyphSize(),near=du(3),apart=du(12),u1=GLW::u();
    Pen::color(1,1,1,1);
    Pen::blend(true);
    Pen::blendFunc(R::B_ALPHA);

    const CGRect safe=safeRect();
    float cx=safe.origin.x+safe.size.width*0.5f;
    float yMid=safe.origin.y+du(8)+sz*0.5f;
    HbLayout L;
    if(hotbarLayout(&L)){
        cx=L.left+L.stripW*0.5f;
        yMid=L.touch?L.y-du(2)-sz*0.5f:L.y+L.cell+2*u1+du(4)+sz*0.5f;
        const float out=L.n<Hotbar::SLOTS?du(14):0.0f;   // past the chevrons
        const float mid=L.y+L.cell*0.5f;
        const int prev=code("hotbarPrev"),next=code("hotbarNext");
        const auto side=[&](int c,float x){   // a button with no picture is a word, so it gets a plate
            if(padGlyphOf(c)<0) wordPlate(x,mid,width(c),sz);
            button(c,x,mid);
        };
        if(prev>=0){ side(prev,L.left-L.gap-out-width(prev)); m_padHints+="prev "; }
        if(next>=0){ side(next,L.left+L.stripW+L.gap+out); m_padHints+="next "; }
    }else GLW::Toast::setLift(padHintRow()+du(8));

    float w=-apart;
    for(const PadHint& h:hints) if(h.code>=0) w+=apart+width(h.code)+near+hintLabel(h.text).width();
    float x=cx-w*0.5f;
    if(w>0) wordPlate(x,yMid,w,sz);
    for(const PadHint& h:hints){
        const int c=h.code;
        if(c<0) continue;
        button(c,x,yMid);
        x+=width(c)+near;
        const Label& t=hintLabel(h.text);
        t.draw(x,yMid+t.height()*0.5f,kWhite);
        x+=t.width()+apart;
        m_padHints+=h.text; m_padHints+=' ';
    }
    Pen::textured(true);
    Pen::color(1,1,1,1);
}

// A button of the column under the gear: its picture, and with a keyboard its key in the corner.
static void columnButton(::Button b,int art,const char* action){
    using namespace GLW;
    const int key=eden_touch_controls_shown()||eden_pad_in_use()||eden_key_hints==0.0f?0:eden_keybind_get(eden_keybind_index(action));
    const float right=b.origin.x+b.size.width,bottom=b.origin.y;
    if(art==ART_FLAG_ACTIVE){   // the halo's margin: a 128 px picture of a 90 px one
        b.origin.x-=(128-90)/4.0f;
        b.origin.y-=(128-90)/4.0f;
    }
    Pen::blend(true);
    Pen::blendFunc(R::B_ALPHA);
    Pen::textured(true);
    Pen::color(1,1,1,1);
    Resources::getResources->getArtTex(art)->drawButton(b);
    if(key>0){
        const Label& t=hintLabel(eden_keybind_code_label(key));
        t.drawShadowed(right-t.width()-2,bottom+t.height()+1,kWhite,rgb(0x000000));
    }
    Pen::textured(true);
    Pen::color(1,1,1,1);
}

void Hud::render(){
    m_padHints.clear();
    modHud=ModHudDrawn();
    Graphics::beginHud();
   
	if(mode==MODE_CAMERA){
        Graphics::setCameraFog();
		if(take_screenshot){
			if(!SUPPORTS_OGL2){
                Graphics::setZFAR(40);
                
              
                if(World::getWorld->terrain->tgen->LEVEL_SEED== 0){
                     Graphics::setZFAR(55);
                    
                }
            }
			if(DebugMenu::wantsCapture()) DebugMenu::captureNow();   // full size, to Documents/Screenshots
			else takeScreenshot();
			flash=1.0;
            flashcolor=MakeVector(1.0,1.0,1.0);
			take_screenshot=false;
			mode=MODE_BUILD;
			Resources::getResources->playSound(S_CAMERA);
		}
        Pen::blendFunc(R::B_ALPHA);
        sb->render();
        Graphics::endHud();
		
		return;
	}else{
        if(!SUPPORTS_OGL2){
            Graphics::setZFAR(40);
            
            
            if(World::getWorld->terrain->tgen->LEVEL_SEED== 0){
                Graphics::setZFAR(55);
                
            }
        }else{
            Graphics::setZFAR(40);
            
        }
    }
    lmode=mode;
	if(hideui){
        Graphics::endHud();
       
      return;  
    }

    MpWorld::renderPeerTags();   // MP.5: first, so a far player's tag never covers a control

	Pen::color(1.0, 1.0, 1.0, 1.0f);
	Pen::blendFunc(R::B_ALPHA);
	
    Resources* res=Resources::getResources;
	
	Texture2D* tmine=res->getTex(ICO_MINE);
	Texture2D* tburn=res->getTex(ICO_BURN);
	Texture2D* tjump=res->getTex(ICO_JUMP);
    const ShowToolsBlock show(this);
    Texture2D* tpaint=res->getPaintTex(paintColor);
	
	Pen::color(1.0, 1.0, 1.0, 1.0f);
    Button glowbox;
	if(mode==MODE_PICK_BLOCK||mode==MODE_BUILD){
        glowbox=rbuild;
        
    }else if(mode==MODE_BURN){
        glowbox=rburn;
        
    }else if(mode==MODE_PAINT||mode==MODE_PICK_COLOR){
        glowbox=rpaint;
    }else if(mode==MODE_MINE){
        glowbox=rmine;
    }
    
    const bool tools=mode!=MODE_SELECT&&!show.on;   // the column of tools on the right; Select mode has its own there
	Pen::color(1.0, 1.0, 1.0, 1.0f);
    if(tools||show.on) renderBlockAndBorder(RectFromButton(rbuild));
	Pen::color(1.0, 1.0, 1.0, 1.0f);
    float offsetx;
    float offsety;

    if(IS_IPAD&&!SUPPORTS_RETINA){
       offsetx=(128-90)/2.0f/SCALE_WIDTH;
        offsety=(128-90)/2.0f/SCALE_HEIGHT;

        
    }else{
        offsetx=(128-90)/2.0f/2.0f;
      offsety=(128-90)/2.0f/2.0f;

    }
	if(mode==MODE_MINE){
        glowbox=rmine;
        glowbox.origin.x-=offsetx;
        glowbox.origin.y-=offsety;
        res->getTex(ICO_MINE_ACTIVE)->drawButton(glowbox);
    }else if(tools)
	tmine->drawButton( rmine);
	
    
	if(mode==MODE_BURN){
        glowbox=rburn;
        glowbox.origin.x-=offsetx;
        glowbox.origin.y-=offsety;
        res->getTex(ICO_BURN_ACTIVE)->drawButton(glowbox);
    }else if(tools)
	tburn->drawButton(rburn);
    
    
	if(mode==MODE_PAINT||mode==MODE_PICK_COLOR){
        glowbox=rpaint;
        glowbox.origin.x-=offsetx;
        glowbox.origin.y-=offsety;
        res->getTex(ICO_PAINT_ACTIVE)->drawButton(glowbox);
        tpaint->drawButton( rpaint);
    }else if(tools||show.on)
   	tpaint->drawButton( rpaint);
    
	
	if(m_jump||m_flyup){
        rjumprender.pressed=true;
        if(eden_touch_controls_shown()) res->getTex(ICO_JUMP_ACTIVE)->drawButton(rjumprender);   // UX.3 (P6): no dead chrome on keyboard + mouse; the hit rect stays (Space drives it)
	}else{
        rjumprender.pressed=false;
        if(eden_touch_controls_shown()) tjump->drawButton(rjumprender);
    }

    // Crouch button: its own art (Maysunbo, 2026-10-27; it was jump's, mirrored, with the shadow on
    // the wrong side). Hidden entirely when the "Crouch mode" experiment is off
    // (Settings.cpp's "crouch" row) — the button doesn't just no-op, it disappears.
    extern bool CROUCH_ENABLED;
    const bool padHides=eden_profile_touch_chrome()&&!eden_touch_controls_shown();   // PAD.3: a pad player's touch buttons go
    if((CROUCH_ENABLED||FLY_MODE)&&!padHides){   // FM.3: also the Fly down button while flying
        if(m_crouch||m_flydown){
            rcrouchrender.pressed=true;
            res->getArtTex(ART_CROUCH_ACTIVE)->drawButton(rcrouchrender);
        }else{
            rcrouchrender.pressed=false;
            res->getArtTex(ART_CROUCH)->drawButton(rcrouchrender);
        }
    }

    // FM.3: the fly-mode cycle button (only when Allow fly is on), in jump's and crouch's style.
    if(FLY_ALLOWED&&!inmenu){
        static const int kFlyArt[3]={ART_FLY_OFF,ART_FLY,ART_NOCLIP};
        rflyrender.pressed=rflyhit.pressed;
        res->getArtTex(kFlyArt[fly_get_state()])->drawButton(rflyrender);
    }

    if(tools&&buildDiv!=1&&SMALL_BLOCKS_ENABLED&&!MpWorld::active()&&!inmenu){   // MB.4: the size badge on Build, and on Mine and Paint, which it also applies to
        static GLW::Label lbl[2];
        const int k=buildDiv==2?0:1;
        static float lblPt=0;
        const float pt=GLW::textPt(11,GLW::FACE_DISPLAY);   // the 15 pt display floor (UI.9)
        if(pt!=lblPt){lblPt=pt;lbl[0].set("1/2",pt,UITextAlignmentCenter);lbl[1].set("1/4",pt,UITextAlignmentCenter);}
        const Button* bs[3]={&rbuild,&rmine,&rpaint};
        Pen::blend(true);
        Pen::blendFunc(R::B_ALPHA);
        for(int b=0;b<3;b++){
            const float pad=GLW::du(3),w=lbl[k].width()+2*pad,h=lbl[k].height()+pad;
            const float x=bs[b]->origin.x+bs[b]->size.width-w,y=bs[b]->origin.y+bs[b]->size.height-h;
            GLW::fill(x,y,w,h,GLW::rgb(0x000000,0.7f));
            lbl[k].drawCentered(x+w/2,y+h-pad*0.5f,GLW::rgb(0xc6f175));
        }
        Pen::color(1,1,1,1);
    }

	res->getTex(ICO_OPEN_MENU)->drawButton(rmenu);
    if(inmenu||at1>0){


        renderMenuScreen();
    }
	
	if(use_joystick&&!eden_pad_in_use()&&mode!=MODE_PICK_BLOCK&&mode!=MODE_PICK_COLOR){
		Pen::blendFunc(R::B_ALPHA);
		joystick->render();
	}
	else{
		Pen::blendFunc(R::B_ADD);
		Pen::blendFunc(R::B_ALPHA);
	}
	
	Pen::color(1.0, 1.0, 1.0, 1.0);
    
    if(nothingOverPlay(this)) NameTags::renderCreatures();   // h:label
    const bool consoleUp=World::getWorld->menu&&World::getWorld->menu->showconsole;   // its bar is translucent: nothing behind its text
    if(consoleBtnShown()&&!inmenu&&!consoleUp){   // developer console button (singleplayer), where chat sits in a session
        Pen::textured(true);
        if(rcons.pressed) Pen::color(0.7f,0.7f,0.7f,1.0f); else Pen::color(1.0f,1.0f,1.0f,1.0f);
        Resources::getResources->getArtTex(ART_CONSOLE)->drawInRect(CGRectMake(rcons.origin.x,rcons.origin.y,rcons.size.width,rcons.size.height));
        Pen::color(1.0f,1.0f,1.0f,1.0f);
    }
    if(BuildTools::available()&&!inmenu) columnButton(rtools,BuildTools::inMode()?ART_FLAG_ACTIVE:ART_FLAG,"buildTools");
    if(sizeButtonShown()) columnButton(rsize,buildDiv==1?ART_SIZE_WHOLE:ART_SIZE_SMALL,"buildSize");
    if(MpWorld::active()){   // MP.7: the chat feed (inert) and the touch button
        const bool panelUp=consoleUp||ServerMenu::isOpen();
        ChatFeed::renderHud(panelUp);
        if(!inmenu&&!panelUp){
            ChatFeed::renderButton(CGRectMake(rchat.origin.x,rchat.origin.y,rchat.size.width,rchat.size.height),rchat.pressed);
            if(ServerMenu::offered()) ServerMenu::renderButton(CGRectMake(rservermenu.origin.x,rservermenu.origin.y,rservermenu.size.width,rservermenu.size.height),rservermenu.pressed);
        }
    }
    renderHotbar();   // UX.8-4 (sets the toast lift before the toast draws)
    renderPadHints();
    renderModHud();
    { PassScope ps(P_R_TOOLBAR); BuildTools::render(); }   // likewise
    ToolWheel::render();
    renderUse();
	sb->render();
    // Crosshair: a small cross with a gap at the screen centre (where mouse mine/build aims), drawn
    // dark first then light so it reads on any background. Hidden with no tool in hand (unless there is
    // something to use) and while a picker or the pause menu is open.
    if(eden_get_crosshair()&&!ToolWheel::isOpen()&&(mode!=MODE_NONE||useHintShown())&&mode!=MODE_PICK_BLOCK&&mode!=MODE_PICK_COLOR&&!inmenu&&at2<=0&&at3<=0){
        float cw=SCREEN_WIDTH,ch=SCREEN_HEIGHT;
        if(IS_IPAD){
            if(IS_RETINA){cw=SCREEN_WIDTH*2;ch=SCREEN_HEIGHT*2;}
            else{cw=IPAD_WIDTH;ch=IPAD_HEIGHT;}
        }
        const float u=IS_IPAD?2.0f:1.0f;   // 1 px on a 1x phone, 2 on the 2x UI scale
        const float gap=3*u,len=7*u;
        const float cx=floorf(cw*0.5f),cy=floorf(ch*0.5f);
        for(int pass=0;pass<2;pass++){
            const float t=(pass==0?1.5f:0.5f)*u;   // shadow is wider than the light core
            const float cr=pass==0?0.0f:1.0f, ca=pass==0?0.55f:0.9f;
            Graphics::fillRect(cx-gap-len,cy-t,cx-gap,cy+t,cr,cr,cr,ca);
            Graphics::fillRect(cx+gap,cy-t,cx+gap+len,cy+t,cr,cr,cr,ca);
            Graphics::fillRect(cx-t,cy-gap-len,cx+t,cy-gap,cr,cr,cr,ca);
            Graphics::fillRect(cx-t,cy+gap,cx+t,cy+gap+len,cr,cr,cr,ca);
        }
        Pen::color(1.0,1.0,1.0,1.0);
    }
	if(mode==MODE_PICK_BLOCK||at2>0){
		renderBlockScreen();
	}
    if(mode==MODE_PICK_COLOR||at3>0){
       renderColorPickScreen();
    }
    if(underLiquid){
		Graphics::fillScreen(liquidColor.x, liquidColor.y, liquidColor.z, 0.5f);   // AT.8: unchanged; the underwater fog uses the same colour, so far terrain and this fill agree (AT.9 retunes)

    }
	if(flash>0||World::getWorld->player->flash>0){
        
		if(flash>0)
			Graphics::fillScreen(flashcolor.x, flashcolor.y, flashcolor.z, flash);
		else
			Graphics::fillScreen(1.0f, 0.0f, 0.0f, World::getWorld->player->flash);
        
		
	}
    // P.5: the warp home loads + meshes synchronously (330 / 222 ms). Dim the last frames before it so the
    // freeze reads as "Saving and warping home.." rather than a hang (delayedtimer 2 -> 1 -> fires).
    float cover=fade_out;
    if(delayedtimer>0&&delayedaction==6&&cover<.8f)cover=.8f;
    if(cover>0){
        Graphics::fillScreen(0,0,0,cover);
        if(cover>fade_out)sb->render(); // status text was drawn before the overlay; redraw on top

    }
    Pen::color(1.0f,1.0f,1.0f,1.0f);
  
    Pen::textured(true);
    // UX.3 (B2): right of the corner buttons (menu gear, then chat/console), not over the gear.
    if(mode!=MODE_SELECT&&!(World::getWorld->menu&&World::getWorld->menu->showconsole)) GLW::drawVersionTag((ServerMenu::offered()?rservermenu.origin.x+rservermenu.size.width:consoleBtnShown()||MpWorld::active()?rchat.origin.x+rchat.size.width:rmenu.origin.x+rmenu.size.width)-rmenu.origin.x+6);
    
    Graphics::endHud();
    
}

void Hud::asetHome(){
    if(MpWorld::active())return;   // MP.3a: the server's SPAWN is a session's home
    Vector thome;
    Vector pp=World::getWorld->player->pos;
    thome.x=pp.x-.5f;
    thome.z=pp.z-.5f;
    thome.y=pp.y-1;
    World::getWorld->terrain->home=thome;
    const bool saved=World::getWorld->fm->saveWorld();   // QA.5: home is set either way; the next save carries it
    Input::getInput()->clearAll();

    Resources::getResources->playSound(S_WARP_HOME_LOCATION_SET);
    if(saved)sb->setStatus("World Saved",3);

}
void Hud::awarpHome(){
    if(MpWorld::active())return;   // MP.3a: no Warp Home in a session (death still respawns at SPAWN)
    delayedtimer=2;
    delayedaction=6;
    
    
    sb->setStatus("Saving and warping home.." ,999);
}

//@end
