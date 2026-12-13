//
//  Menu.m
//  prototype
//
//  Created by Ari Ronen on 10/24/10.
//  Copyright 2010 __MyCompanyName__. All rights reserved.
//

#include "Menu.h"
#include "WorldPropertiesMenu.h"   // H.15 (Menu.h only forward-declares it)
#include "ConsoleMenu.h"           // C.3 (likewise)
#include "ModMenuScreen.h"         // K.7-3a: Escape closes a mod's menu first
#include "ServerListMenu.h"        // MP.6 (likewise)
#include "ModsMenu.h"              // K.3-5
#include "MpWorld.h"
#include "GLDialog.h"
#include "Graphics.h"
#include "Globals.h"
#include "Util.h"
#include "UIIcons.h"
#include "World.h"
#include "zpipe.h"
#include "Alert.h"
#include "WorldShare.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include "StrUtil.h"
#include "port/src/shim/foundation/eden_fs.h"
#include <vector>


//@synthesize loading,showsettings,sbar,is_sharing,
//			showlistscreen,selected_world,shared_list,shareutil;
extern float SCREEN_WIDTH; 
extern float SCREEN_HEIGHT;
extern float P_ASPECT_RATIO;
#define AUTO_LOAD false


static float fade_out=0;

// ---------------------------------------------------------------------------------------------
// Stage 5.6 — the main menu on the GL widget kit
// ---------------------------------------------------------------------------------------------
// Stock drew a carousel of atlas "world blocks" with arrow buttons, five icon buttons in the
// corners (options, create, delete, share, get worlds) and two statusbar lines; a world was picked
// by tapping its block, and played by tapping it again. What changes is the drawing and the
// hit-testing; the STATE and the ACTIONS are the stock ones — world_list / selected_world, the
// `loading` ladder in render(), the create branch (since U.5 startNewWorld(), reached through the New World screen), showAlertDeleteConfirm ->
// a_deleteConfirm, showsettings, sbar for status. So web's Menu.cpp accessors, which drive the
// same state, are unaffected, and "tap the selected world again to play" still works.
//
// The shape is the DOM's Load World screen (web-port-final:web/public/eden-menu.js) under the painted title art
// (design-system.md, "Iconography": the logo and the parallax layers stay art): a WINDOW with a
// titlebar, a CONTENT list of ListRows with a scrollbar, and an action bar. Get Worlds is, since
// Stage 5.9, wherever the host can fetch: it opens WorldBrowser (Classes/WorldBrowser.h); the stock
// SharedList/ShareMenu/ShareUtil classes are gone.
//
// Density follows 5.4b: rows and buttons 30u under a mouse, the 44pt floor under a finger, and
// the window shrink-wraps the list instead of filling the screen.
#define MK_MAX_ROWS 24

struct MenuKit {
    GLW::Label      title, status, empty, emptyHint;
    GLW::Button     settings, create, play, del, getWorlds;
    // I.7: the home screen. `settings` and `getWorlds` above moved there (the Settings button and
    // the Get Worlds tile); the list's titlebar has `back` in Settings' old place.
    GLW::Button     back, myWorlds, multiplayer;
    // About screen: placeholder licence/credits text, one Label per paragraph
    static const int ABOUT_PARAS=6;
    GLW::Button     about, aboutBack, modsBtn, quitBtn;   // quitBtn: UX.5, desktop only   // modsBtn: K.3-5, beside About
    GLW::Label      aboutTitle, aboutPara[ABOUT_PARAS];
    CGRect          aboutPanel, aboutContent;
    GLW::IconRail   aboutRail;   // one tile for now: Info
    float           aboutPt, aboutW, aboutH;   // the font size / wrap width the paragraphs were last laid out at
    GLW::Label      subtitle, capWorlds, capMulti, capGet, betaTag;   // betaTag: the Multiplayer tile's BETA badge
    float           homeTopY;   // the bottom of the logo (the space under it is the home screen's)
    CGRect          homePanel;  // the gray WINDOW the home screen's tiles sit in
    float           homeSubY;   // the heading's top edge, inside homePanel
    float           homeTileW;  // the tile width the labels were last fitted to
    GLW::ListRow    rows[MK_MAX_ROWS];
    std::string     rowText[MK_MAX_ROWS];   // what each row's label was built from, so a label
    int             rowBadges[MK_MAX_ROWS]; // MB.9: the chips each row was built with (-1 = none yet)
    bool            rowBuilt[MK_MAX_ROWS];  // is re-rasterised only when its text changes
    GLW::ScrollView scroll;
    CGRect          panel, list;
    float           pitch, btnH, titleY;
    bool            built;
    std::string     shownStatus;
    WorldNode*      lastSelected;
    int             listTouch, barTouch, downRow;
    MenuKit() : aboutPt(0), aboutW(0), aboutH(0), homeTopY(0), homeSubY(0), homeTileW(0), pitch(30), btnH(30), titleY(0), built(false), lastSelected(NULL),
                listTouch(-1), barTouch(-1), downRow(-1) {
        panel=list=homePanel=CGRectMake(0,0,0,0);
        for(int k=0;k<MK_MAX_ROWS;k++) rowBuilt[k]=false, rowBadges[k]=-1;
    }
};

static int menu_world_count(Menu* m){
    int n=0;
    for(WorldNode* p=m->world_list;p;p=p->next) n++;
    return n;
}
static WorldNode* menu_node_at(Menu* m,int index){
    if(index<0) return NULL;
    WorldNode* p=m->world_list;
    while(p&&index-->0) p=p->next;
    return index<0?p:NULL;
}
static int menu_index_of(Menu* m,WorldNode* node){
    int i=0;
    for(WorldNode* p=m->world_list;p;p=p->next,i++) if(p==node) return i;
    return -1;
}

// Pure rect arithmetic from SCREEN_* and the list's length; cheap, run every frame like
// SettingsMenu::layout(), so a display-profile switch or a new world re-flows on the next frame.
void Menu::layoutKit(){
    using namespace GLW;
    MenuKit* k=kit;
    if(!k->built){
        k->built=true;
        k->title.set("My Worlds",du(32),UITextAlignmentCenter);   // I.7: was "Worlds"
        k->back.setLabel("Back",du(22));
        k->settings.setLabel("Settings",du(22));
        k->about.setLabel("About",du(22));
        k->modsBtn.setLabel("Mods",du(22));
        k->quitBtn.setLabel("Quit",du(22));
        k->aboutBack.setLabel("Back",du(20));
        k->aboutBack.sizeToFit();
        k->aboutTitle.set("About Emod",du(32),UITextAlignmentCenter);
        static const int aboutIcons[1]={ UIICON_INFO };
        k->aboutRail.setTiles(aboutIcons,1);
        k->aboutRail.setSelected(0);
        k->myWorlds.setLabel("My Worlds",du(26));
        k->multiplayer.setLabel("Multiplayer",du(22));
        k->getWorlds.setLabel("Get Worlds",du(26));
        k->getWorlds.setTone(GLW::Button::TONE_INFO);
        k->myWorlds.setTone(GLW::Button::TONE_POSITIVE);
        k->subtitle.set("Community Edition",du(22),UITextAlignmentCenter);
        k->capWorlds.set("My Worlds",du(22),UITextAlignmentCenter);
        k->capMulti.set("Multiplayer",du(22),UITextAlignmentCenter);
        k->capGet.set("Get Worlds",du(22),UITextAlignmentCenter);
        k->betaTag.set("BETA",GLW::textPt(12,FACE_DISPLAY),UITextAlignmentCenter);   // UI.6: floored at 15 OS pt
        k->create.setLabel("New",du(22));
        k->play.setLabel("Play",du(22));
        k->play.setTone(GLW::Button::TONE_POSITIVE);
        k->del.setLabel("Delete",du(22));
        k->del.setTone(GLW::Button::TONE_DANGER);   // UX.4 (P2)
        rect_rename.setLabel("Properties",du(22));   // H.15: was "Rename" (N.4.5); the name is on the screen now
        kit_share.setLabel("Share",du(22));
        k->empty.set("No worlds yet",du(24),UITextAlignmentCenter);
        k->emptyHint.set("Choose New to make one.",du(15),UITextAlignmentCenter,0,FACE_BODY);
    }
    k->pitch=tok(TOK_ROW);
    k->btnH=tok(TOK_BTN);
    const float pad=du(12), gap=tokGapBelow(k->btnH), margin=du(12), statusH=du(26), barW=du(20);

    // The window lives between the top of the safe rect (I.7: the logo is the home screen's now)
    // and the status line, and is as tall as its list needs — at least four rows, so a short list
    // does not make a stub of a window, and at most what fits.
    const CGRect safe=safeRect();   // I.2: above the home bar, clear of the island
    const float top=safe.origin.y+safe.size.height-margin;
    const float bottom=safe.origin.y+margin+statusH;
    float cw=du(520);
    const float maxCw=safe.size.width-margin*2.0f-pad*2.0f;
    if(cw>maxCw) cw=maxCw;
    const float fixed=pad+k->btnH+gap+gap+k->btnH+pad;
    int cap=(int)std::floor((top-bottom-fixed)/k->pitch);
    if(cap<2) cap=2;
    if(cap>MK_MAX_ROWS) cap=MK_MAX_ROWS;
    const int count=menu_world_count(this);
    int vis=std::max(count,4);
    if(vis>cap) vis=cap;
    k->scroll.setRows(count,vis);
    k->scroll.setPitch(k->pitch);

    const float listH=vis*k->pitch;
    const float ph=fixed+listH, pw=cw+pad*2.0f;
    float py=bottom+((top-bottom)-ph)*0.5f;
    if(py<bottom) py=bottom;
    k->panel=CGRectMake(safe.origin.x+(safe.size.width-pw)*0.5f,py,pw,ph);
    const float left=k->panel.origin.x+pad, right=left+cw;

    // Titlebar: Back at the left (I.7; Settings until then), the title centred on the window, New
    // at the right. The title gives way when it would run into a button (renderKit).
    const float barY=py+ph-pad-k->btnH;
    k->back.setRect(CGRectMake(left,barY,du(112),k->btnH));
    k->create.setRect(CGRectMake(right-du(80),barY,du(80),k->btnH));
    k->titleY=barY+(k->btnH+k->title.height())*0.5f;

    // The list and its scrollbar, side by side, the bar flush right.
    const float listY=barY-gap-listH;
    k->list=CGRectMake(left,listY,cw-barW-du(6),listH);
    k->scroll.setBarRect(CGRectMake(right-barW,listY,barW,listH));
    for(int r=0;r<MK_MAX_ROWS;r++){
        k->rows[r].setRect(CGRectMake(k->list.origin.x,listY+listH-(r+1)*k->pitch,k->list.size.width,k->pitch));
        k->rows[r].setLast(r==vis-1);
    }

    // Action bar: the destructive and the rare action at the left, Play at the right.
    const float actY=py+pad;
    k->del.setRect(CGRectMake(left,actY,du(96),k->btnH));
    rect_rename.setRect(CGRectMake(left+du(96)+gap,actY,du(110),k->btnH));
    kit_share.setRect(CGRectMake(left+du(96)+gap+du(110)+gap,actY,du(100),k->btnH));
    k->play.setRect(CGRectMake(right-du(120),actY,du(120),k->btnH));
    { std::vector<GLW::Button*> hb; hb.push_back(&k->back); hb.push_back(&k->create); spreadHits(hb); }
    { std::vector<GLW::Button*> hb; hb.push_back(&k->del); hb.push_back(&rect_rename); hb.push_back(&kit_share); hb.push_back(&k->play); spreadHits(hb); }

    const bool idle=(loading==0);
    k->play.setEnabled(idle&&selected_world!=NULL);
    k->del.setEnabled(idle&&selected_world!=NULL);
    rect_rename.setEnabled(idle&&selected_world!=NULL);   // H.15: Properties
    kit_share.setEnabled(idle&&WorldShare::offered(selected_world));
    k->create.setEnabled(idle);
    k->back.setEnabled(idle);

    // Keep the selection on screen when it moved under us (New, a web accessor, a delete).
    if(selected_world!=k->lastSelected){
        k->lastSelected=selected_world;
        k->scroll.ensureVisible(menu_index_of(this,selected_world));
    }
    // Row labels: compared by TEXT, not by node or NSString pointer — a freed node or name can come
    // back at the same address — and re-rasterised only when it changed (scroll, rename, delete).
    const int first=k->scroll.first();
    for(int r=0;r<vis;r++){
        WorldNode* n=menu_node_at(this,first+r);
        std::string t=n?n->display_name:std::string();
        if(n&&n->needs_convert)t+="  (needs conversion)";
        if(n&&n->original_bytes>0){
            // S.5: the hidden original the player kept when it was converted (Share... > Remove original).
            char b[48];
            const double v=(double)n->original_bytes;
            if(v>=1073741824.0) snprintf(b,sizeof(b),"  (+%.1f GB original kept)",v/1073741824.0);
            else snprintf(b,sizeof(b),"  (+%.0f MB original kept)",std::max(1.0,v/1048576.0));
            t+=b;
        }
        if(!k->rowBuilt[r]||t!=k->rowText[r]){
            k->rowBuilt[r]=true;
            k->rowText[r]=t;
            k->rows[r].setTitle(t.c_str(),du(22));
        }
        const int bd=n?n->badges:0;   // MB.9
        if(bd!=k->rowBadges[r]){
            k->rows[r].setBadges((bd&FileManager::WB_EXP)!=0,(bd&FileManager::WB_MOD)!=0,du(13));
            k->rowBadges[r]=bd;
        }
        k->rows[r].setSelected(n!=NULL&&n==selected_world);
    }
}

// A tap on the world at `index`: select it, or — if it already is — play it (stock behaviour).
void Menu::tapRow(int index){
    WorldNode* n=menu_node_at(this,index);
    if(!n||loading) return;
    if(n==selected_world){
        loading=1;
        sbar->setStatus("Loading " ,9999);
    }else{
        selected_world=n;
    }
}

extern "C" int eden_home_quit_offered(void);   // port/src/seam/WindowState_native.cpp (UX.5)
extern "C" void eden_host_quit(void);
static bool homeQuitOffered(){ return eden_home_quit_offered()!=0; }

CGRect Menu::controlRect(const char* which){
    layoutKit();
    if(!strcmp(which,"new"))      return kit->create.rect();
    if(!strcmp(which,"play"))     return kit->play.rect();
    if(!strcmp(which,"delete"))   return kit->del.rect();
    if(!strcmp(which,"rename"))   return rect_rename.rect();   // H.15: the Properties button (the old key kept)
    if(!strcmp(which,"properties"))return rect_rename.rect();
    if(!strcmp(which,"share"))    return kit_share.rect();
    if(!strcmp(which,"list"))     return kit->list;
    if(!strcmp(which,"scrollbar"))return kit->scroll.barRect();
    if(!strcmp(which,"back"))     return kit->back.rect();
    // I.7: the home screen's controls; "settings" and "getworlds" moved there from the list.
    layoutHome();
    if(!strcmp(which,"settings")||!strcmp(which,"home.settings"))   return kit->settings.rect();
    if(!strcmp(which,"getworlds")||!strcmp(which,"home.getworlds")) return kit->getWorlds.rect();
    if(!strcmp(which,"home.myworlds"))    return kit->myWorlds.rect();
    if(!strcmp(which,"home.multiplayer")) return kit->multiplayer.rect();
    if(!strcmp(which,"home.mods"))        return kit->modsBtn.rect();   // K.3-5
    if(!strcmp(which,"home.quit"))        return homeQuitOffered()?kit->quitBtn.rect():CGRectMake(0,0,0,0);   // UX.5
    return CGRectMake(0,0,0,0);
}

bool Menu::rowRect(int index,CGRect* r){
    layoutKit();
    const int k=index-kit->scroll.first();
    if(index<0||k<0||k>=kit->scroll.visible()||index>=kit->scroll.total()) return false;
    if(r) *r=kit->rows[k].rect();
    return true;
}

int Menu::firstVisibleRow(){ return kit->scroll.first(); }
int Menu::visibleRows(){ return kit->scroll.visible(); }

// ---------------------------------------------------------------------------------------------
// Stage I / I.7: the home screen
// ---------------------------------------------------------------------------------------------
// The logo (rect_name), "Community Edition" under it, a row of three tiles and Settings beneath,
// over the same parallax background. A tile is a RAISED kit button with no label of its own: the
// menu art (stock's 70 px corner icons, MENU_* in Resources.h) sits in its upper part and a
// caption under it. My Worlds wears the plain world block the carousel drew (MENU_BLOCK_SELECTED),
// Get Worlds the art of stock's "load shared world" corner (MENU_LOAD_WORLD), and Multiplayer the
// art of stock's "share" corner (MENU_SHARE_WORLD).
void Menu::layoutHome(){
    using namespace GLW;
    if(!kit->built) layoutKit();
    MenuKit* k=kit;
    const CGRect safe=safeRect();
    const float margin=du(12), btnH=tok(TOK_BTN);

    // A gray WINDOW under the logo (the same surface the world list sits in), headed by "Community
    // Edition" and holding a two-column grid: My Worlds | Get Worlds as tall tiles (world sharing is
    // Eden's signature; My Worlds is green like Play, Get Worlds is tinted), then Multiplayer |
    // Settings. On a short window the tall row flattens and the padding tightens before the window
    // would run into the logo.
    k->homeTopY=rect_name.origin.y-du(2);
    const float bottom=safe.origin.y+margin;
    const float avail=k->homeTopY-bottom;
    const float bh=btnH, bg=tokGapBetween(btnH), sh=k->subtitle.height();
    float pad=du(12), gap=du(10), gh=bh*1.6f;
    const float qh=homeQuitOffered()?bh+bg:0.0f;   // UX.5: a full-width Quit row under the grid, desktop only
    if(pad*2.0f+sh+gap+gh+bg*2.0f+bh*2.0f+qh>avail) gh=bh;
    if(pad*2.0f+sh+gap+gh+bg*2.0f+bh*2.0f+qh>avail){ pad=du(8); gap=du(5); }
    const float groupH=gh+bg*2.0f+bh*2.0f+qh;
    const float ph=pad*2.0f+sh+gap+groupH;
    const float gw=std::min((float)du(360),(float)(safe.size.width-margin*2.0f-pad*2.0f));
    const float cw=(gw-bg)*0.5f;
    const float pw=gw+pad*2.0f;
    float py=bottom+std::max(0.0f,(avail-ph)*0.5f);
    k->homePanel=CGRectMake(safe.origin.x+(safe.size.width-pw)*0.5f,py,pw,ph);
    k->homeSubY=py+ph-pad;
    const float x0=k->homePanel.origin.x+pad;
    const float gy=py+pad+qh;   // the grid sits above the Quit row
    float y=gy+bh*2.0f+bg;
    if(qh>0.0f) k->quitBtn.setRect(CGRectMake(x0,py+pad,gw,bh));
    k->about.setRect(CGRectMake(x0,gy,cw,bh));
    k->modsBtn.setRect(CGRectMake(x0+cw+bg,gy,cw,bh));
    k->multiplayer.setRect(CGRectMake(x0,gy+bh+bg,cw,bh));
    k->settings.setRect(CGRectMake(x0+cw+bg,gy+bh+bg,cw,bh));
    y+=bg;
    k->myWorlds.setRect(CGRectMake(x0,y,cw,gh));
    k->getWorlds.setRect(CGRectMake(x0+cw+bg,y,cw,gh));
    k->myWorlds.setTile(true); k->getWorlds.setTile(true);
    { std::vector<GLW::Button*> hb; hb.push_back(&k->about); hb.push_back(&k->modsBtn); hb.push_back(&k->multiplayer); hb.push_back(&k->settings);
      hb.push_back(&k->myWorlds); hb.push_back(&k->getWorlds); if(qh>0.0f) hb.push_back(&k->quitBtn);
      for(size_t i=0;i<hb.size();i++) hb[i]->setHitRect(hitFor(hb[i]->rect())); }   // the gaps already keep the floor-sized hits apart

    // A label never wraps on a tile: when the pair's wider word would not fit, both shrink to it
    // (a wrapped "My / Worlds" in a 30u tile is what a narrow window used to show). Rasterised
    // only when the tile width changes.
    if(k->homeTileW!=cw){
        k->homeTileW=cw;
        const float room=cw-du(20);
        struct Pair { const char* a; const char* b; float pt; GLW::Button* x; GLW::Button* y; };
        Pair pairs[3]={ {"My Worlds","Get Worlds",du(26),&k->myWorlds,&k->getWorlds},
                        {"Multiplayer","Settings",du(22),&k->multiplayer,&k->settings},
                        {"About","Mods",du(22),&k->about,&k->modsBtn} };
        for(int i=0;i<3;i++){
            float pt=pairs[i].pt;
            GLW::Label m;
            const char* words[2]={pairs[i].a,pairs[i].b};
            for(int w=0;w<2;w++){
                m.set(words[w],pt,UITextAlignmentCenter);
                if(m.width()>room&&m.width()>0.0f) pt=std::max(du(11),pt*room/m.width());
            }
            pairs[i].x->setLabel(pairs[i].a,pt);
            pairs[i].y->setLabel(pairs[i].b,pt);
        }
    }

    const bool idle=(loading==0);
    k->myWorlds.setEnabled(idle);
    k->multiplayer.setEnabled(idle);   // MP.6: the server list
    k->getWorlds.setEnabled(idle&&browserOffered());
    k->settings.setEnabled(idle);
    k->about.setEnabled(idle);
    k->modsBtn.setEnabled(idle);
    k->quitBtn.setEnabled(idle);
}

// A tile's art and caption, inside the button it sits on (drawn first).
static void menu_home_tile(const GLW::Button& b,int art,const GLW::Label& cap){
    using namespace GLW;
    const CGRect r=b.rect();
    const float pad=r.size.width*0.10f;
    const float capH=cap.height();
    float a=(float)std::min(r.size.width-pad*2.0f,r.size.height-pad*2.0f-capH-pad*0.5f);
    if(a<0) a=0;
    const float cx=r.origin.x+r.size.width*0.5f;
    const float artY=r.origin.y+pad+capH+pad*0.5f+((r.size.height-pad*2.0f-capH-pad*0.5f)-a)*0.5f;
    // Disabled: the art greyed the way the kit greys a disabled label (a translucent ghost reads
    // as a rendering bug — design-system.md); pressed: darkened with the face.
    const float tint=!b.enabled()?0.45f:(b.pressed()?0.7f:1.0f);
    Pen::color(tint,tint,tint,1.0f);
    Resources::getResources->getMenuTex(art)->drawInRect2(CGRectMake(cx-a*0.5f,artY,a,a));
    Pen::color(1.0f,1.0f,1.0f,1.0f);
    const float capTop=r.origin.y+pad+capH;
    if(!b.enabled())     cap.drawCentered(cx,capTop,kKeyline);
    else if(b.pressed()) cap.drawChrome(cx,capTop,kTextPressed,kBlack);
    else                 cap.drawChrome(cx,capTop,kText,kWhite);
}

void Menu::renderHome(){
    using namespace GLW;
    layoutHome();
    MenuKit* k=kit;

    Pen::blend(true);
    Pen::blendFunc(R::B_ALPHA);

    // The window, its heading on the gray surface in the kit's text colour, then the tiles.
    Focus::screen(&k->homePanel,&k->myWorlds);   // UX.7: Return = My Worlds
    bevel(k->homePanel,BEVEL_WINDOW);
    k->subtitle.drawCentered(k->homePanel.origin.x+k->homePanel.size.width*0.5f,k->homeSubY,kText);
    k->myWorlds.render();
    k->multiplayer.render();
    {   // BETA badge: an amber pill straddling the Multiplayer button's top-right corner
        const CGRect r=k->multiplayer.rect();
        const float h=k->betaTag.height()+du(6), w=k->betaTag.width()+du(16);
        const float x=r.origin.x+r.size.width-w+du(4), y=r.origin.y+r.size.height-h*0.5f;
        const Color amber={0xf5/255.0f,0xa6/255.0f,0x23/255.0f,1.0f};
        fill(x-1,y-1,w+2,h+2,kBlack);
        fill(x,y,w,h,amber);
        k->betaTag.drawCentered(x+w*0.5f,y+h-du(3),kBlack);
    }
    k->getWorlds.render();
    k->settings.render();
    k->about.render();
    k->modsBtn.render();
    if(homeQuitOffered()) k->quitBtn.render();
    Pen::color(1.0f,1.0f,1.0f,1.0f);
}

// CX-14: every full-screen menu in ONE table, in priority order (who gets Escape, and the frame's update and
// draw, when two flags overlap). `update`/`render` are null for a screen the frame loop does not own (the
// console runs over a world; the server list draws in the home slot so the loading ladder runs for a join);
// `back` runs its Back and returns false when it did not consume the key. Menu::update, Menu::render,
// Menu::back, its home fallback and the --ui-selftest Escape leg all walk this list.
extern "C" int eden_settings_menu_back(void);   // port/src/seam/Settings.cpp (its Back also unwinds a Keys capture / sub-page)
struct Screen { const char* name; bool Menu::*shown; void (*update)(Menu*,float); void (*render)(Menu*); bool (*back)(Menu*); };
static const Screen kScreens[] = {
    {"console",  &Menu::showconsole, nullptr, nullptr,
        [](Menu* m){ if(!m->console||!m->console->isOpen()) return false; m->console->back(); return true; }},
    {"settings", &Menu::showsettings,
        [](Menu* m,float t){ m->settings->update(t); },
        [](Menu* m){ m->settings->render(); },
        [](Menu*){ return eden_settings_menu_back()!=0; }},
    {"newworld", &Menu::shownewworld,
        [](Menu* m,float t){ m->newworld->update(t); if(!m->newworld->isOpen()) m->shownewworld=false; },   // Back, or Play (which set loading)
        [](Menu* m){ m->newworld->render(); },
        [](Menu* m){ if(!m->newworld) return false; m->newworld->back(); m->shownewworld=false; return true; }},
    {"props",    &Menu::showprops,
        [](Menu* m,float t){ m->props->update(t); if(!m->props->isOpen()) m->showprops=false; },   // Back, or a save
        [](Menu* m){ m->props->render(); },
        [](Menu* m){ if(!m->props) return false; m->props->back(); if(!m->props->isOpen()) m->showprops=false; return true; }},   // UX.9: a dirty form asks first and stays
    {"servers",  &Menu::showservers,
        [](Menu* m,float t){ m->servers->update(t); if(!m->servers->isOpen()) m->showservers=false; },   // Back (to home)
        nullptr,
        [](Menu* m){
            if(!m->servers||m->loading||GLDialog::active()) return false;
            const bool r=m->servers->back(); if(!m->servers->isOpen()) m->showservers=false; return r; }},
    {"browser",  &Menu::showbrowser,
        [](Menu* m,float t){ m->browser->update(t); if(!m->browser->isOpen()) m->showbrowser=false; },   // Back, or a download handed back a world
        [](Menu* m){ m->browser->render(); },
        [](Menu* m){ if(!m->browser||GLDialog::active()) return false; m->browser->close(); m->showbrowser=false; return true; }},   // FX-10
    {"about",    &Menu::showabout,
        [](Menu* m,float t){ m->updateAbout(t); },
        [](Menu* m){ m->renderAbout(); GLW::drawVersionTag(); },
        [](Menu* m){ if(GLDialog::active()) return false; m->showabout=false; return true; }},
    {"mods",     &Menu::showmods,
        [](Menu* m,float t){ m->mods->update(t); if(!m->mods->isOpen()) m->showmods=false; },   // Back
        [](Menu* m){ m->mods->render(); },
        [](Menu* m){ if(!m->mods||GLDialog::active()) return false; m->mods->back(); m->showmods=false; return true; }},
};
static const int kScreenCount=(int)(sizeof(kScreens)/sizeof(kScreens[0]));

int Menu::screenCount(){ return kScreenCount; }
bool Menu::*Menu::screenFlag(int i){ return kScreens[i].shown; }

int Menu::testBackSkip = -1;

bool Menu::back(){
    World* w=World::getWorld;
    // K.7-3a: a mod's menu screen is over play and over everything the table lists (it closes the Console when
    // it opens), so it takes Escape first; its Back is the script's on_close.
    if(ModMenuScreen::isOpen()&&w&&w->game_mode==GAME_MODE_PLAY){ ModMenuScreen::back(); return true; }
    for(int i=0;i<kScreenCount;i++){
        if(i==testBackSkip) continue;
        const Screen& s=kScreens[i];
        if(!(this->*s.shown)) continue;
        // The console runs over a world; every other screen is a menu-mode screen.
        if(s.shown!=&Menu::showconsole && s.shown!=&Menu::showsettings && (!w||w->game_mode!=GAME_MODE_MENU)) continue;
        if(s.back(this)) return true;
    }
    // Fallback (I.7): the world list goes back to home. Not over any open screen, the home screen,
    // mid-load, under a dialog or in play.
    if(!w||w->game_mode!=GAME_MODE_MENU) return false;
    if(showhome||loading||GLDialog::active()) return false;
    for(int i=0;i<kScreenCount;i++) if(this->*kScreens[i].shown) return false;
    showHome(true);
    return true;
}

void Menu::showHome(bool home){
    showhome=home?true:false;
}

// Split out of the constructor so the point space can change after the Menu exists — see the same
// method on Hud for why (web port audit D1/D4: SCREEN_WIDTH/SCREEN_HEIGHT are derived from the real
// window aspect and a UI-scale setting, not pinned to one device profile). Pure rect arithmetic,
// unchanged from the constructor's; idempotent. The world-list nodes are deliberately NOT re-seeded
// here: Menu::update recomputes their positions from SCREEN_WIDTH every frame anyway, so a
// re-layout that reset them would only stomp the carousel animation mid-flight.
void Menu::layoutForScreen(){
	rect_name.size.width=284*.77f;
	rect_name.size.height=83*.77f;
	rect_name.origin.x=SCREEN_WIDTH/2-rect_name.size.width/2;
    // I.2: under the safe top (a portrait island); the logo is centred, so x needs nothing.
    rect_name.origin.y=GLW::safeRect().origin.y+GLW::safeRect().size.height-rect_name.size.height-10;
    if(IS_IPAD&&!IS_RETINA){
        rect_name.origin.x=SCREEN_WIDTH/2-(591/SCALE_WIDTH)/2.0f;
        rect_name.origin.y-=10;
    }


	rect_loading.size.width=150;
	rect_loading.size.height=40;
	rect_loading.origin.x=SCREEN_WIDTH/2-rect_loading.size.width/2;
	rect_loading.origin.y=SCREEN_HEIGHT-123;
	rect_loading.size.width=SCREEN_WIDTH;
	rect_loading.origin.x=0;
    if(IS_IPAD){
        rect_loading.origin.y-=10;
    }
	sbar->pos=rect_loading;

}

Menu::Menu(){
   
    fade_out=0;
    kit=new MenuKit();
    settings=new SettingsMenu();
    menu_back=new Menu_background();
	sbar=new statusbar(CGRectMake(0,0,0,0));
	this->layoutForScreen();


	world_list=NULL;
	selected_world=NULL;
    session_world_name.clear();   // MP.3a
	this->loadWorlds();
	
	WorldNode* node=world_list;
	while(node!=NULL){
		node->rect.size.width=70;
		node->rect.size.height=70;
		node->rect.origin.x=(SCREEN_WIDTH/2);
		node->rect.origin.y=130;
		node->tex=Resources::getResources->getMenuTex(MENU_BLOCK_UNSELECTED);
		node->anim=node->rect;
		node=node->next;
	}
	
	showsettings=false;
    loading=false;
	
    browser=new WorldBrowser();
    showbrowser=false;
    mods=new ModsMenu();
    showmods=false;
    newworld=new NewWorldMenu();
    shownewworld=false;
    props=new WorldPropertiesMenu();
    showprops=false;
    console=new ConsoleMenu();
    showconsole=false;
    servers=new ServerListMenu();
    showservers=false;
    showhome=true;   // I.7: boot lands on the home screen
    showabout=false;
	
    
    /*
     if(g_terrain_type==0){
     makeDirt();
     }else if(g_terrain_type==1){
     makeMars();
     }else if(g_terrain_type==2){
     makePonyWorld();
     }else if(g_terrain_type==3){
     makeMountains();
     }else if(g_terrain_type==4){
     makeDesert();
     }*/
    
	
}
void Menu::activate(){
    fade_out=0;
    showhome=false;   // I.7: Quit to Menu lands on My Worlds (the player was just in one of them)
    // MP.6 (UI plan §1): leaving a session lands on the server list, so Rejoin is one tap. exitToMenu
    // activates the menu before MpWorld::endSession, so the session still reads as active here.
    if(MpWorld::active()){ showservers=false; openServers(); }   // a fresh open re-probes the list
	sbar->clear();   // UX.4 (P3): "Choose world to load" repeated what the selected row already says
}
void Menu::deactivate(){
    sbar->clear();
}
void Menu::loadWorlds(){
	World::getWorld->fm->cleanConversionTemps();   // a killed conversion's .spill/.converting
	World::getWorld->fm->adoptLooseWorlds();       // K.0w-2: loose .emod -> Worlds/<id>/ (plan §4)
	while(world_list)removeWorld(world_list);   // a rescan frees the old nodes
	world_list=NULL;
	selected_world=NULL;
	world_list_end=NULL;
	std::vector<FileManager::WorldEntry> entries;
	World::getWorld->fm->listWorlds(&entries);   // K.0w-4: the one shared lister (Storage uses it too)
	for(size_t i=0;i<entries.size();i++){
		WorldNode* node=new WorldNode();   // G.2b-2: value-initialised (was malloc + memset 0)
		node->display_name=entries[i].name;
		node->file_name=entries[i].key;
		node->needs_convert=entries[i].needs_convert;
		node->original_bytes=entries[i].original_bytes;
		node->badges=entries[i].badges;
		if(world_list_end==NULL){
			world_list_end=node;
			world_list=node;
			selected_world=node;
		}else{
			world_list_end->next=node;
			node->prev=world_list_end;
			world_list_end=node;
		}
	}
	// An empty Documents folder used to synthesise one placeholder world here (a name from
	// settings->getNewWorldName() and a fresh genhash() file name) so the stock iOS carousel was
	// never empty. Removed 2026-08-06 on a user report: that entry looks exactly like a saved
	// world but has no file behind it, so tapping it drops into loadWorld()'s create-a-new-world
	// branch and stops on the Flat/Normal question -- which read as "loading forever". The list is
	// now honest: nothing appears until the player creates, imports or downloads a world, and both
	// front-ends already have a real empty state for that (public/eden-menu.js's "No worlds yet"
	// card; the GL carousel simply draws nothing, its layout is already NULL-guarded).
	// selected_world stays NULL in that case -- every deref of it reachable from an empty list is
	// guarded; see Menu::activate and the layout block below.
}
void Menu::addWorld(WorldNode* node){
	if(world_list_end==NULL){
		world_list_end=node;
		world_list=node;
		selected_world=node;		
	}else{
		world_list_end->next=node;
		node->prev=world_list_end;
		world_list_end=node;			
	}
}
void Menu::removeWorld(WorldNode* node){
	if(node==NULL)return;
	if(node==selected_world){
		if(node->prev)
			selected_world=node->prev;
		else {
			selected_world=node->next;
		}
	}
	if(node==world_list_end)world_list_end=node->prev;
	if(node==world_list)world_list=node->next;
	if(node->prev){
		node->prev->next=node->next;
	}
	if(node->next){
		node->next->prev=node->prev;
	}
	
	delete node;   // G.2b-2: was free() (which also leaked the two retained names)
}
static const int usage_id=TOUCH_MENU;
#define SPACE 75

// ---------------------------------------------------------------------------------------------
// N.4.5: rename the selected world
// ---------------------------------------------------------------------------------------------
// In the action bar beside Delete since Stage 5.6 (layoutKit places it); offered only where the
// host has GL text entry, so on web the bar is Delete · Play.
bool Menu::renameOffered(){
    if(!selected_world||loading) return false;
    if(!GLDialog::textEntryAvailable()) return false;
    return true;
}

// H.15: the same slot is Properties now (world-properties-plan.md). The screen is the only way in;
// beginRename()/renameSelected() stay as the name's save path for an `.eden` and for the harness.
bool Menu::propertiesOffered(){
    return selected_world!=NULL&&!loading;
}

void Menu::openProperties(){
    if(!propertiesOffered()) return;
    if(props->open(selected_world)) showprops=true;
    else sbar->setStatus("Couldn't read this world",2);
}

// Stage S / S.5: Share sits beside Rename on the hosts that have it (native; WorldShare::offered
// also wants a playable world selected and nothing running). Drawn disabled while it cannot act.
bool Menu::shareShown(){
    return selected_world!=NULL;
}

// ---------------------------------------------------------------------------------------------
// Stage 5.9: Get Worlds
// ---------------------------------------------------------------------------------------------
bool Menu::browserOffered(){
    return WorldBrowser::available();
}

void Menu::openMods(){
    if(loading||MpWorld::active()) return;
    mods->open();
    showmods=true;
}

void Menu::openBrowser(){
    if(!browserOffered()||loading) return;
    browser->open();
    showbrowser=true;
}

static void menu_rename_cb(int chosen,const char* text){
    if(chosen!=0) return;                 // "Cancel" (or Escape)
    World::getWorld->menu->renameSelected(text);
}

void Menu::beginRename(){
    if(!selected_world) return;
    static const char* const kButtons[]={"Rename","Cancel"};
    std::string cur=selected_world->display_name;
    // 49 bytes: WorldFileHeader::name is char[50] and the last byte is the terminator.
    GLDialog::prompt("Rename world",NULL,cur.c_str(),49,kButtons,2,menu_rename_cb);
}

bool Menu::renameSelected(const char* utf8){
    if(!selected_world||!utf8) return false;
    // Trim: a name of only spaces lists as a blank tile, and a trailing space is never meant.
    std::string n(utf8);
    size_t a=n.find_first_not_of(' ');
    size_t b=n.find_last_not_of(' ');
    n=(a==std::string::npos)?std::string():n.substr(a,b-a+1);
    if(n.empty()){
        sbar->setStatus("A world needs a name",2);
        return false;
    }
    const std::string& nn=n;
    if(!utf8_valid(nn)) return false;   // G.2b-2: what stringWithUTF8String's nil refused
    if(!World::getWorld->fm->renameWorld(selected_world->file_name,nn)){
        sbar->setStatus("Couldn't rename the world",2);
        return false;
    }
    selected_world->display_name=nn;
    sbar->setStatus(strf("Renamed to %s",nn.c_str()),2);
    return true;
}
// I.7: the home screen's input. Same claim protocol as the list (usage_id, acted on at release); one press at a time.
void Menu::updateHome(float etime){
    layoutHome();
    MenuKit* k=kit;
    sbar->update(etime);
    itouch* touches=Input::getInput()->getTouches();
    GLW::Button* const tiles[]={&k->myWorlds,&k->multiplayer,&k->getWorlds,&k->settings,&k->about,&k->modsBtn,&k->quitBtn};
    const bool quitOn=homeQuitOffered();
    for(int i=0;i<MAX_TOUCHES;i++){
        if(touches[i].inuse==0&&touches[i].down==M_DOWN){
            touches[i].inuse=usage_id;
            for(GLW::Button* b:tiles) b->setPressed(b->enabled()&&(b!=&k->quitBtn||quitOn)&&b->hit(touches[i].mx,touches[i].my));
        }
        if(touches[i].inuse==usage_id&&touches[i].down==M_RELEASE){
            const float mx=touches[i].mx, my=touches[i].my;
            touches[i].inuse=0;
            touches[i].down=M_NONE;
            GLW::Button* chosen=NULL;
            for(GLW::Button* b:tiles){
                if(b->pressed()&&b->hit(mx,my)) chosen=b;
                b->setPressed(false);
            }
            if(!chosen||loading) continue;
            if(chosen==&k->myWorlds){
                showHome(false);
                return;
            }
            if(chosen==&k->getWorlds){
                openBrowser();
                return;
            }
            if(chosen==&k->multiplayer){
                openServers();   // MP.6
                return;
            }
            if(chosen==&k->about){
                showabout=true;
                return;
            }
            if(chosen==&k->modsBtn){
                openMods();
                return;
            }
            if(chosen==&k->quitBtn){
                eden_host_quit();   // UX.5: nothing is unsaved at the menu
                return;
            }
            if(chosen==&k->settings){
                settings->resetView();
                showsettings=true;
                return;
            }
        }
    }
}

// ---- About: a placeholder licence + credits page (not styled; it exists to carry the notices) ----
static const char* const kAboutText[MenuKit::ABOUT_PARAS]={
    "Eden: Community Edition (Emod) is a fan project. It is not affiliated with or endorsed by Kingly Games or Ari Ronen.",
    "Community Edition is built on Eden: World Builder, (c) Ari Ronen / Kingly Games, whose source code was released under the GNU General Public License v3 (GPLv3). Community Edition is a fork of that code and, as a whole, is distributed under the GPLv3. You may use, study, share and modify it under that licence, and you are entitled to its source code: github.com/hagg3/Edencom. It comes with NO WARRANTY. Full text: gnu.org/licenses/gpl-3.0 (the COPYING file).",
    "Music: Kevin MacLeod (incompetech.com), licensed under Creative Commons: By Attribution 4.0 (creativecommons.org/licenses/by/4.0). The title music was made with Suno.",
    "Additional art by maysunbo.",
    "Third-party code: zstd (BSD 3-Clause), SDL3 (zlib), stb_image / stb_truetype (public domain / MIT), Mesa GLU (SGI Free Software License B), Lucide icons (ISC).",
    "Full notices: the NOTICE file in the source repository.",
};

void Menu::layoutAbout(){
    using namespace GLW;
    if(!kit->built) layoutKit();
    MenuKit* k=kit;
    const RailFrame f=railFrame();
    k->aboutPanel=f.panel;
    k->aboutContent=f.content;
    k->aboutRail.setRect(f.rail);
    const CGRect& T=f.titlebar;
    k->aboutBack.setRect(CGRectMake(T.origin.x,T.origin.y,0,T.size.height));
    titlebarHit(k->aboutBack);
    const float pad=du(12), gap=du(8);
    const float w=f.content.size.width-pad*2.0f;
    const float room=f.content.size.height-pad*2.0f;
    if(k->aboutW==w&&k->aboutPt>0&&k->aboutH==room) return;
    // the largest size at which every paragraph fits; floored so it stays legible
    float pt=du(15);
    for(;;){
        float h=0;
        for(int i=0;i<MenuKit::ABOUT_PARAS;i++){
            k->aboutPara[i].set(kAboutText[i],pt,UITextAlignmentLeft,w);
            h+=k->aboutPara[i].height()+gap;
        }
        if(h<=room||pt<=du(8)) break;
        pt-=du(0.5f);
    }
    k->aboutPt=pt;
    k->aboutW=w;
    k->aboutH=room;
}

void Menu::renderAbout(){
    using namespace GLW;
    layoutAbout();
    MenuKit* k=kit;
    Pen::blend(true);
    Pen::blendFunc(R::B_ALPHA);
    const RailFrame f=railFrame();
    const CGRect p=k->aboutPanel;
    const float pad=du(12), gap=du(8);
    Focus::screen(&k->aboutPanel,&k->aboutBack);   // UX.7
    bevel(p,BEVEL_WINDOW);
    k->aboutBack.render();
    k->aboutTitle.drawCentered(p.origin.x+p.size.width*0.5f,f.titleY(k->aboutTitle),kText);
    k->aboutRail.render();
    const CGRect c=k->aboutContent;
    bevel(c,BEVEL_CONTENT);
    float y=c.origin.y+c.size.height-pad;   // y grows up: text blocks hang from their top
    for(int i=0;i<MenuKit::ABOUT_PARAS;i++){
        k->aboutPara[i].draw(c.origin.x+pad,y,kText);
        y-=k->aboutPara[i].height()+gap;
    }
    Pen::color(1.0f,1.0f,1.0f,1.0f);
}

void Menu::updateAbout(float etime){
    layoutAbout();
    MenuKit* k=kit;
    itouch* touches=Input::getInput()->getTouches();
    for(int i=0;i<MAX_TOUCHES;i++){
        if(touches[i].inuse==0&&touches[i].down==M_DOWN){
            touches[i].inuse=usage_id;
            k->aboutBack.setPressed(k->aboutBack.hit(touches[i].mx,touches[i].my));
        }
        if(touches[i].inuse==usage_id&&touches[i].down==M_RELEASE){
            const bool hit=k->aboutBack.pressed()&&k->aboutBack.hit(touches[i].mx,touches[i].my);
            touches[i].inuse=0;
            touches[i].down=M_NONE;
            k->aboutBack.setPressed(false);
            if(hit) showabout=false;
        }
    }
}

void Menu::update(float etime){
	menu_back->update(etime);
	WorldShare::update();   // S.5: a running export/upload advances a slice per menu frame
    if(loading){
        if(loading>=4&&LOW_MEM_DEVICE)
        fade_out+=etime/2;
        return;
    }
	for(const Screen& sc:kScreens){
		// MP.6: a join started from elsewhere (--mp-join, the Disconnected dialog's Reconnect) shows its
		// Connecting window on the server list.
		if(sc.shown==&Menu::showservers&&!showservers){
			const int js=eden_mp_join_state(NULL);
			if(js>=EDEN_MP_JOIN_CONNECTING&&js<=EDEN_MP_JOIN_RECEIVING) openServers();
		}
		if(sc.update&&this->*sc.shown){ sc.update(this,etime); return; }
	}
	if(showhome){
		updateHome(etime);   // I.7
		return;
	}
	// Stage 5.6: the kit menu's input (the stock carousel's block rects, arrows and corner buttons
	// are no longer hit-tested; see the block comment at the top of this file). Same usage_id claim
	// protocol as before: a free touch is claimed on its down edge, acted on at its release.
	layoutKit();
	MenuKit* k=kit;
	Input* input=Input::getInput();
	itouch* touches=input->getTouches();
	sbar->update(etime);
	if(int wheel=eden_ui_take_wheel()) k->scroll.scrollBy(-wheel);   // wheel away = earlier rows

	for(int i=0;i<MAX_TOUCHES;i++){
		if(touches[i].inuse==0&&touches[i].down==M_DOWN){
			touches[i].inuse=usage_id;
			const float mx=touches[i].mx, my=touches[i].my;
			k->back.setPressed(k->back.hit(mx,my));
			k->create.setPressed(k->create.hit(mx,my));
			k->play.setPressed(k->play.hit(mx,my));
			k->del.setPressed(k->del.hit(mx,my));
			if(propertiesOffered()) rect_rename.setPressed(rect_rename.hit(mx,my));
			if(shareShown()) kit_share.setPressed(kit_share.hit(mx,my));
			if(loading) continue;
			if(k->barTouch<0&&k->scroll.hitBar(mx,my)){
				k->barTouch=i;
				k->scroll.barBegin(my);
			}else if(k->listTouch<0&&inbox(mx,my,k->list)){
				k->listTouch=i;
				k->scroll.beginContentDrag(my);
				k->downRow=-1;
				for(int r=0;r<k->scroll.visible();r++)
					if(k->rows[r].hit(mx,my)) k->downRow=k->scroll.first()+r;
			}
		}
		// Held: the thumb follows its touch; a list touch becomes a scroll once it travels.
		if(touches[i].inuse==usage_id&&touches[i].down==M_DOWN){
			if(i==k->barTouch) k->scroll.barDragTo(touches[i].my);
			if(i==k->listTouch&&k->scroll.contentDragTo(touches[i].my)) k->downRow=-1;
		}
		if(touches[i].inuse==usage_id&&touches[i].down==M_RELEASE){
			const float mx=touches[i].mx, my=touches[i].my;
			touches[i].inuse=0;
			touches[i].down=M_NONE;
			const bool backHit=k->back.pressed()&&k->back.hit(mx,my);
			const bool createHit=k->create.pressed()&&k->create.hit(mx,my);
			const bool playHit=k->play.pressed()&&k->play.hit(mx,my);
			const bool delHit=k->del.pressed()&&k->del.hit(mx,my);
			const bool propsHit=propertiesOffered()&&rect_rename.pressed()&&rect_rename.hit(mx,my);
			const bool shareHit=shareShown()&&kit_share.pressed()&&kit_share.hit(mx,my);
			kit_share.setPressed(false);
			k->back.setPressed(false); k->create.setPressed(false); k->play.setPressed(false);
			k->del.setPressed(false); rect_rename.setPressed(false);

			if(i==k->barTouch){ k->scroll.endDrag(); k->barTouch=-1; continue; }
			if(i==k->listTouch){
				const bool scrolled=k->scroll.scrolling();
				k->scroll.endDrag();
				k->listTouch=-1;
				const int row=k->downRow;
				k->downRow=-1;
				// A tap: released on the row it went down on. A drag that came back is still a drag.
				if(!scrolled&&row>=0){
					const int r=row-k->scroll.first();
					if(r>=0&&r<k->scroll.visible()&&k->rows[r].hit(mx,my)) tapRow(row);
				}
				continue;
			}
			if(propsHit){
				openProperties();       // H.15 (was beginRename(): the name is the screen's first field)
				return;
			}
			if(shareHit&&!loading&&WorldShare::offered(selected_world)){
				WorldShare::begin(selected_world);
				return;
			}
			if(backHit&&!loading){
				showHome(true);   // I.7
				return;
			}
			if(playHit&&selected_world&&loading==0){
				loading=1;
				sbar->setStatus("Loading " ,9999);
			}
			if(delHit&&selected_world){
				showAlertDeleteConfirm(selected_world->display_name.c_str());
				return;
			}
			if(createHit){
				openNewWorld();   // U.5: the entry is made by the screen's Play, not here
				return;
			}
		}
	}
			
	/*Input* input=[Input getInput];
	if(input.click){
		
		
	}*/
	
}

void Menu::renderKit(){
    using namespace GLW;
    layoutKit();
    MenuKit* k=kit;

    Pen::blend(true);
    Pen::blendFunc(R::B_ALPHA);

    Focus::screen(k,&k->play);   // UX.7: Return = Play
    bevel(k->panel,BEVEL_WINDOW);
    k->back.render();
    k->create.render();
    // The title is centred on the window and gives way when it would run into Back or New on a
    // narrow screen (I.7: Get Worlds left this titlebar for the home screen).
    const float cx=k->panel.origin.x+k->panel.size.width*0.5f;
    const float halfTitle=k->title.width()*0.5f;
    const float titleRoom=std::min(k->create.rect().origin.x-cx,
                                   cx-(k->back.rect().origin.x+k->back.rect().size.width))-du(6);
    if(halfTitle<=titleRoom) k->title.drawCentered(cx,k->titleY,kText);

    bevel(k->list,BEVEL_CONTENT);
    const int vis=k->scroll.visible();
    if(k->scroll.total()==0){
        const float cx=k->list.origin.x+k->list.size.width*0.5f;
        const float h=k->empty.height()+du(6)+k->emptyHint.height();
        const float yTop=k->list.origin.y+(k->list.size.height+h)*0.5f;
        k->empty.drawCentered(cx,yTop,kText);
        k->emptyHint.drawCentered(cx,yTop-k->empty.height()-du(6),kTextSecondary);
    }else{
        for(int r=0;r<vis&&k->scroll.first()+r<k->scroll.total();r++) k->rows[r].render();
    }
    k->scroll.render();

    k->del.render();
    if(propertiesOffered()) rect_rename.render();
    if(shareShown()) kit_share.render();
    k->play.render();

    // The status line, over the background art: in-game chrome's inverted palette (light text,
    // dark 1u shadow — design-system.md, "In-game chrome"), centred under the window.
    const std::string* st=sbar->current();
    std::string t=st?*st:std::string();
    const size_t e=t.find_last_not_of(" ");      // "Loading " has a stock trailing space
    t=(e==std::string::npos)?std::string():t.substr(0,e+1);
    if(t!=k->shownStatus){
        k->shownStatus=t;
        if(!t.empty()) k->status.set(t.c_str(),du(20),UITextAlignmentCenter);
        else k->status.clear();
    }
    if(!k->status.empty()){
        const float yTop=k->panel.origin.y-du(6);
        k->status.drawChrome(k->panel.origin.x+k->panel.size.width*0.5f,yTop,kWhite,kBlack);   // I.2: under the window
    }
    Pen::color(1.0f,1.0f,1.0f,1.0f);
}

void Menu::render(){
    Graphics::prepareMenu();
	
    
	Pen::blend(true);
	Pen::blendFunc(R::B_ALPHA);
    
    
    
		Pen::color(1.0, 1.0, 1.0, 1.0f);
	menu_back->render();
	
	
	
	for(const Screen& sc:kScreens){
		if(sc.render&&this->*sc.shown){
			sc.render(this);
			Graphics::endMenu();
			return;
		}
	}
		Pen::color(1.0, 1.0, 1.0, 1.0f);
	//[Graphics drawRect:20:20:SCREEN_WIDTH-20:SCREEN_HEIGHT-20];
	
    // I.7: the logo is the home screen's; the world list ("My Worlds") is drawn without it.
    if(showservers){
        servers->render();   // MP.6: in this slot, so the loading ladder below runs for a join
    }else if(showhome){
    if(IS_IPAD&&!IS_RETINA)
        Resources::getResources->getMenuTex(MENU_LOGO)->drawText(rect_name);
    else
	Resources::getResources->getMenuTex(MENU_LOGO)->drawInRect2(rect_name);
	renderHome();
    }else
	// Stage 5.6: the kit window replaces the carousel, the corner icons and the two statusbar lines
	// (sbar's text is drawn by the kit as the status line; the selection is the selected row).
	renderKit();
    if(!showservers) GLW::drawVersionTag();   // UX.3 (B3): home and the world list only; the server screens have a Back there
    if(AUTO_LOAD&&loading==0){
       
        
        loading=2;
    }
	if(loading){
		if(loading==2){
			if(!session_world_name.empty()){
				loading=4;   // MP.3a: a session world has no file and no list entry
			}else if(selected_world!=NULL){

				//NSString* wname=selected_world->file_name;
                if(World::getWorld->fm->worldExists(selected_world->file_name,true)){
				//[[World getWorld] loadWorld:wname];
                    loading=4;
                }
                else{
                   
                    //loading=4;
                    /*new world prompt
                    if(!World::getWorld->FLIPPED){
                        [UIApplication sharedApplication].statusBarOrientation = UIInterfaceOrientationLandscapeRight;
                    }
                    else{
                        [UIApplication sharedApplication].statusBarOrientation = UIInterfaceOrientationLandscapeLeft;
                        
                    }*/
                    
                    showAlertWorldType();
                    
                    loading++;
                }
				
				//[sbar clear];
			}
		}else if(loading==4){
            if(LOW_MEM_DEVICE){
                if(fade_out>=1.0f){
                    std::string wname=!session_world_name.empty()?session_world_name:selected_world->file_name;   // MP.3a
           
                    World::getWorld->loadWorld(wname);
                }
            }else{
                std::string wname=!session_world_name.empty()?session_world_name:selected_world->file_name;   // MP.3a

                World::getWorld->loadWorld(wname);
            }

            
        }else if(loading<2){
            //NSLog(@"load world %@",selected_world->file_name);
            loading++;
        }
		
	}
    
    if(fade_out>0){
        Graphics::fillScreen(0,0,0,fade_out);
        sbar->render();
    }
	Pen::blend(false);
    Graphics::endMenu();
    
}

void Menu::openServers(){
    if(showservers) return;
    servers->open();
    showservers=true;
}

void Menu::openNewWorld(){
    if(loading) return;
    newworld->open();
    shownewworld=true;
}

// U.5: the body of stock New's rect_create branch (which made "World N" here), plus Play's
// loading=1, so the world is created and started in one step.
void Menu::startNewWorld(const std::string& name){
    if(loading) return;
    WorldNode* new_world;
    new_world=new WorldNode();
    new_world->display_name=name;
    new_world->file_name=FileManager::newWorldFileName(name);   // always .emod (S.8)
    addWorld(new_world);
    selected_world=new_world;
    loading=1;
    sbar->setStatus("Loading " ,9999);
}

void Menu::a_genFlat(bool b){
    World::getWorld->fm->genflat=b;
    loading++;
}
void Menu::a_deleteCancel(){
    sbar->setStatus("" ,2);
}
void Menu::a_deleteConfirm(){
     std::string wname=selected_world->file_name;   // a copy: removeWorld deletes the node
     removeWorld(selected_world);
     
     if(World::getWorld->fm->deleteWorld(wname))
     sbar->setStatus("World deleted" ,2);
     else{
     printg("delete failed\n");
     sbar->setStatus("World deleted"  ,2);
     }
    
}

