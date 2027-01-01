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
#include "ServerMenu.h"
#include "ModMenuScreen.h"         // K.7-3a: Escape closes a mod's menu first
#include "MapScreen.h"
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

extern "C" {   // port/src/seam/Input_native.cpp: the system's file picker (AND.8)
int eden_pick_world_available(void);
void eden_pick_world_begin(void);
int eden_pick_zip_busy(void);
const char* eden_pick_zip_take(void);
}

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include "StrUtil.h"
#include "port/src/shim/foundation/eden_fs.h"
#include <vector>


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
// The list screen is built like Get Worlds (UI.28): a MenuFrame whose bar holds Back, the title and
// New; the world list; and the selected world's pane (photo, facts, Play over Properties / Share /
// Delete). About is a form screen of paragraphs.
#define MK_MAX_ROWS 80   // a 4K window at 1x shows about 70; world v is drawn by rows[v % MK_MAX_ROWS]
#define MK_META 4

struct MenuKit {
    GLW::Label      title, empty, emptyHint, noPhoto;
    GLW::Button     settings, create, play, del, getWorlds;
    // I.7: the home screen. `settings` and `getWorlds` above moved there (the Settings button and
    // the Get Worlds button); the list's titlebar has `back` in Settings' old place.
    GLW::Button     back, myWorlds, multiplayer;
    GLW::Button     importBtn;   // AND.8: beside New, where the host has a picker
    bool            importWait;  // it is open
    static const int ABOUT_PARAS=8;
    GLW::Button     about, aboutBack, modsBtn, quitBtn;   // quitBtn: UX.5, desktop only   // modsBtn: K.3-5, beside About
    GLW::Label      aboutTitle;
    GLW::RowList    aboutText;
    CGRect          aboutPanel;
    GLW::Label      subtitle, betaTag;   // betaTag: the Multiplayer button's BETA badge
    CGRect          logo;
    CGRect          homePanel;  // the gray WINDOW the home screen's buttons sit in
    float           homeSubY;   // the heading's top edge, inside homePanel
    GLW::ListRow    rows[MK_MAX_ROWS];
    std::string     rowText[MK_MAX_ROWS];   // what each row's label was built from, so a label
    int             rowBadges[MK_MAX_ROWS]; // MB.9: the chips each row was built with (-1 = none yet)
    bool            rowBuilt[MK_MAX_ROWS];  // is re-rasterised only when its text changes
    GLW::ScrollView scroll;
    CGRect          panel, listBox, list, detail, photoBox;
    float           pitch, titleY, builtU;
    bool            built;
    // The pane's facts, re-read only when `detailKey` moves (the selection, or forgetDetail()).
    std::string     detailKey;
    GLW::Label      name, meta[MK_META];
    Texture2D*      photo;
    float           photoAspect;
    GLW::Toast      toast;       // sbar's line, over the window
    WorldNode*      lastSelected;
    int             listTouch, barTouch, downRow;
    MenuKit() : homeSubY(0), pitch(30), titleY(0), builtU(0), built(false), photo(NULL), photoAspect(1.5f),
                lastSelected(NULL), listTouch(-1), barTouch(-1), downRow(-1) {
        importWait=false;
        logo=aboutPanel=panel=listBox=list=detail=photoBox=homePanel=CGRectMake(0,0,0,0);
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

// The pane's photo and text for the selected world. readWorldProperties() is a header read, but it is
// still a file read: only when the selection (or what it shows) changes.
static void menu_detail(MenuKit* k,WorldNode* n,float tw){
    using namespace GLW;
    char key[64];
    std::snprintf(key,sizeof(key),"|%.0f|%d|%lld",tw,n?(int)n->needs_convert:0,n?(long long)n->original_bytes:0LL);
    const std::string want=n?n->file_name+"|"+n->display_name+key:std::string();
    if(want==k->detailKey) return;
    k->detailKey=want;
    k->name.clear();
    for(int i=0;i<MK_META;i++) k->meta[i].clear();
    delete k->photo;
    k->photo=NULL;
    if(!n) return;
    k->name.set(n->display_name.c_str(),TXT_ROW,UITextAlignmentLeft,tw);
    k->photo=wp_loadPhoto(n->file_name,&k->photoAspect);
    std::string lines[MK_META];
    int c=0;
    if(n->needs_convert) lines[c++]="Needs conversion";
    WorldProps p;
    if(World::getWorld->fm->readWorldProperties(n->file_name,&p)){
        lines[c++]=wp_typeName(p)+", "+wp_heightName(p.height);
        lines[c++]=wp_bytes(p.fileBytes);
    }
    // S.5: the hidden original the player kept when it was converted (Share... > Remove original).
    if(n->original_bytes>0) lines[c++]=wp_bytes(n->original_bytes)+" original kept";
    for(int i=0;i<c;i++) k->meta[i].set(lines[i].c_str(),TXT_BODY,UITextAlignmentLeft,tw);
}

void Menu::forgetDetail(){ kit->detailKey="?"; }

// Pure rect arithmetic from SCREEN_* plus the labels' one-time rasters; run every frame like
// SettingsMenu::layout(), so a display-profile switch or a new world re-flows on the next frame.
void Menu::layoutKit(){
    using namespace GLW;
    MenuKit* k=kit;
    if(!k->built){
        k->built=true;
        k->title.set("My Worlds",TXT_TITLE, UITextAlignmentCenter);   // I.7: was "Worlds"
        k->back.setLabel("Back");
        k->back.sizeToFit();
        k->settings.setLabel("Settings",TXT_BTN_L);
        k->about.setLabel("About",TXT_BTN_L);
        k->modsBtn.setLabel("Mods",TXT_BTN_L);
        k->quitBtn.setLabel("Quit",TXT_BTN_L);
        k->aboutBack.setLabel("Back");
        k->aboutBack.sizeToFit();
        k->aboutTitle.set("About Eden CE",TXT_TITLE, UITextAlignmentCenter);
        k->myWorlds.setLabel("My Worlds",TXT_BTN_L);
        k->multiplayer.setLabel("Multiplayer",TXT_BTN_L);
        k->getWorlds.setLabel("Get Worlds",TXT_BTN_L);
        k->getWorlds.setTone(GLW::Button::TONE_INFO);
        k->myWorlds.setTone(GLW::Button::TONE_WORLDS);
        k->subtitle.set("Community Edition",TXT_BTN_L,UITextAlignmentCenter);
        k->betaTag.set("BETA",TXT_BADGE,UITextAlignmentLeft);
        k->create.setIcon(UIICON_PLUS);
        k->importBtn.setLabel("Import");
        k->importBtn.sizeToFit();
        k->play.setLabel("Play",TXT_BTN_L);
        k->play.setTone(GLW::Button::TONE_POSITIVE);
        k->del.setLabel("Delete");
        k->del.setTone(GLW::Button::TONE_DANGER);   // UX.4 (P2)
        rect_rename.setLabel("Properties");   // H.15: was "Rename" (N.4.5); the name is on the screen now
        kit_share.setLabel("Share");
        k->empty.set("No worlds yet",TXT_TITLE,UITextAlignmentCenter);
        k->emptyHint.set("Choose + to make one.",TXT_BODY, UITextAlignmentCenter);
        k->noPhoto.set("No picture yet",TXT_BODY, UITextAlignmentCenter);
    }
    if(k->builtU!=osPt(1)){ k->builtU=osPt(1); forgetDetail(); }
    k->pitch=tok(TOK_ROW);
    const MenuFrame f=menuFrame();
    k->panel=f.panel;

    // The bar: Back, the title, New.
    const float barL=f.titlebar.origin.x, barR=barL+f.titlebar.size.width;
    k->back.setRect(f.barButton(barL));
    titlebarHit(k->back);
    k->create.setRect(f.barButton(barR-osPt(36),osPt(36)));
    titlebarHit(k->create);
    if(eden_pick_world_available()){
        const float w=k->importBtn.rect().size.width;
        k->importBtn.setRect(f.barButton(k->create.rect().origin.x-osPt(6)-w,w));
        titlebarHit(k->importBtn);
    }
    k->titleY=f.titleY(k->title);

    // The body: list | pane, as Get Worlds.
    const float left=f.body.origin.x, cw=f.body.size.width, bottom=f.body.origin.y;
    const float top=bottom+f.body.size.height, colGap=osPt(4), pad=osPt(3);
    const float paneW=std::max((float)osPt(186),std::min(std::floor(cw*0.34f),(float)osPt(300)));
    const float listW=cw-paneW-colGap;
    k->listBox=CGRectMake(left,bottom,listW,top-bottom);
    k->detail=CGRectMake(left+listW+colGap,bottom,paneW,top-bottom);
    const float listH=std::min((float)(top-bottom),(MK_MAX_ROWS-2)*k->pitch);
    const float listY=top-listH, barW=barColumn(16);
    k->list=CGRectMake(left,listY,listW-barW,listH);
    k->scroll.setBarRect(CGRectMake(left+listW-barW,listY,barW,listH));
    k->scroll.setRows(menu_world_count(this),k->pitch,listH);

    // The pane's foot: Play over Properties | Share | Delete.
    const float inW=paneW-2.0f*pad, x=k->detail.origin.x+pad;
    const float bh=tok(TOK_BTN), bhL=tok(TOK_BTN_L), g=osPt(6);
    const float rowY=bottom+pad;
    const float rowGap=std::max(g,touchFloor()-(bh+bhL)*0.5f);   // the two hit boxes stay apart
    k->play.setRect(CGRectMake(x,rowY+bh+rowGap,inW,bhL));
    k->play.setHitRect(hitFor(k->play.rect()));
    const float unit=(inW-2.0f*g)/25.0f;
    rect_rename.setRect(CGRectMake(x,rowY,unit*11,bh));
    kit_share.setRect(CGRectMake(x+unit*11+g,rowY,unit*7,bh));
    k->del.setRect(CGRectMake(x+unit*18+2.0f*g,rowY,unit*7,bh));
    { std::vector<GLW::Button*> hb; hb.push_back(&rect_rename); hb.push_back(&kit_share); hb.push_back(&k->del); spreadHits(hb); }
    const float phgt=std::min(inW/1.5f,std::max((float)osPt(40),(float)k->detail.size.height-bh-bhL-rowGap-(float)osPt(70)));
    k->photoBox=CGRectMake(x,top-pad-phgt,inW,phgt);

    const bool idle=(loading==0);
    k->play.setEnabled(idle&&selected_world!=NULL);
    k->del.setEnabled(idle&&selected_world!=NULL);
    rect_rename.setEnabled(idle&&selected_world!=NULL);   // H.15: Properties
    kit_share.setEnabled(idle&&WorldShare::offered(selected_world));
    k->create.setEnabled(idle);
    k->importBtn.setEnabled(idle&&!k->importWait);
    k->back.setEnabled(idle);

    // Keep the selection on screen when it moved under us (New, a web accessor, a delete).
    if(selected_world!=k->lastSelected){
        k->lastSelected=selected_world;
        k->scroll.ensureVisible(menu_index_of(this,selected_world));
    }
    // Row labels: compared by TEXT, not by node or NSString pointer — a freed node or name can come
    // back at the same address — and re-rasterised only when it changed (scroll, rename, delete).
    int v=k->scroll.shownFrom();
    const int to=k->scroll.shownTo();
    for(WorldNode* n=menu_node_at(this,v);n&&v<to;n=n->next,v++){
        const int r=v%MK_MAX_ROWS;
        k->rows[r].setRect(CGRectMake(k->list.origin.x,listY+listH-k->scroll.rowOffset(v)-k->pitch,k->list.size.width,k->pitch));
        k->rows[r].setLast(k->rows[r].rect().origin.y<listY+0.5f);
        std::string t=n->display_name;
        if(n->needs_convert)t+="  (needs conversion)";
        if(!k->rowBuilt[r]||t!=k->rowText[r]){
            k->rowBuilt[r]=true;
            k->rowText[r]=t;
            k->rows[r].setTitle(t.c_str());
        }
        const int bd=n->badges;   // MB.9
        if(bd!=k->rowBadges[r]){
            k->rows[r].setBadges((bd&FileManager::WB_EXP)!=0,(bd&FileManager::WB_MOD)!=0);
            k->rowBadges[r]=bd;
        }
        k->rows[r].setSelected(n==selected_world);
    }
    menu_detail(k,selected_world,paneW-2.0f*osPt(4));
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
    if(!kit->scroll.wholeRow(index)) return false;
    if(r) *r=kit->rows[index%MK_MAX_ROWS].rect();
    return true;
}

int Menu::firstVisibleRow(){ return kit->scroll.first(); }
int Menu::visibleRows(){ return kit->scroll.visible(); }
const GLW::ScrollView& Menu::listScroll(){ return kit->scroll; }

// ---------------------------------------------------------------------------------------------
// Stage I / I.7: the home screen
// ---------------------------------------------------------------------------------------------
// The logo, then a window headed "Community Edition" holding a two-column grid of large buttons
// (My Worlds | Get Worlds, Multiplayer | Settings, About | Mods, and Quit on a desktop), the pair
// centred over the parallax background. My Worlds is green like Play and Get Worlds is tinted: world
// sharing is Eden's signature.
void Menu::layoutHome(){
    using namespace GLW;
    if(!kit->built) layoutKit();
    MenuKit* k=kit;
    const CGRect safe=menuRect();
    const float bh=tok(TOK_BTN_L), gap=osPt(6), side=osPt(9), head=k->subtitle.height()+osPt(14);
    const float qh=homeQuitOffered()?bh+gap:0.0f;   // UX.5: a full-width Quit row under the grid, desktop only
    const float ph=head+bh*3.0f+gap*2.0f+qh+side;
    // The logo is art: it keeps its aspect and grows a little on a tall window.
    float lh=std::max((float)osPt(38),std::min((float)(safe.size.height*0.12f),(float)osPt(64)));
    float lgap=osPt(24);
    const float over=lh+lgap+ph-safe.size.height+osPt(12);
    if(over>0.0f) lgap=std::max((float)osPt(4),lgap-over);
    const float lw=lh*284.0f/83.0f;
    const float total=lh+lgap+ph;
    const float py=safe.origin.y+std::max(0.0f,(float)(safe.size.height-total)*0.5f);
    const float gw=std::min((float)osPt(258),(float)safe.size.width-2.0f*side);
    const float pw=gw+side*2.0f, cw=(gw-gap)*0.5f;
    k->homePanel=CGRectMake(safe.origin.x+(safe.size.width-pw)*0.5f,py,pw,ph);
    k->logo=CGRectMake(safe.origin.x+(safe.size.width-lw)*0.5f,py+ph+lgap,lw,lh);
    k->homeSubY=py+ph-osPt(8);
    const float x0=k->homePanel.origin.x+side, x1=x0+cw+gap;
    const float gy=py+side+qh;   // the grid sits above the Quit row
    if(qh>0.0f) k->quitBtn.setRect(CGRectMake(x0,py+side,gw,bh));
    k->about.setRect(CGRectMake(x0,gy,cw,bh));
    k->modsBtn.setRect(CGRectMake(x1,gy,cw,bh));
    k->multiplayer.setRect(CGRectMake(x0,gy+bh+gap,cw,bh));
    k->settings.setRect(CGRectMake(x1,gy+bh+gap,cw,bh));
    k->myWorlds.setRect(CGRectMake(x0,gy+(bh+gap)*2.0f,cw,bh));
    k->getWorlds.setRect(CGRectMake(x1,gy+(bh+gap)*2.0f,cw,bh));
    { std::vector<GLW::Button*> hb; hb.push_back(&k->about); hb.push_back(&k->modsBtn); hb.push_back(&k->multiplayer); hb.push_back(&k->settings);
      hb.push_back(&k->myWorlds); hb.push_back(&k->getWorlds); if(qh>0.0f) hb.push_back(&k->quitBtn);
      for(size_t i=0;i<hb.size();i++) hb[i]->setHitRect(hitFor(hb[i]->rect()));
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

void Menu::renderHome(){
    using namespace GLW;
    layoutHome();
    MenuKit* k=kit;

    Pen::blend(true);
    Pen::blendFunc(R::B_ALPHA);

    Pen::color(1.0f,1.0f,1.0f,1.0f);
    Resources::getResources->getMenuTex(MENU_LOGO)->drawInRect2(k->logo);

    // The window, its heading on the gray surface in the kit's text colour, then the buttons.
    Focus::screen(&k->homePanel,&k->myWorlds);   // UX.7: Return = My Worlds
    Focus::hint(Focus::PAD_B,NULL);   // B: nowhere to go back to
    bevel(k->homePanel,BEVEL_WINDOW);
    k->subtitle.drawCentered(k->homePanel.origin.x+k->homePanel.size.width*0.5f,k->homeSubY,kText);
    k->myWorlds.render();
    k->multiplayer.render();
    {   // the BETA badge straddles the Multiplayer button's top-right corner
        const CGRect r=k->multiplayer.rect();
        badge(r.origin.x+r.size.width-badgeWidth(k->betaTag)+osPt(4),r.origin.y+r.size.height,k->betaTag,kBadgeAmber);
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
        [](Menu* m){ m->renderAbout(); },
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
    if(ServerMenu::isOpen()&&w&&w->game_mode==GAME_MODE_PLAY){ ServerMenu::back(); return true; }
    if(ModMenuScreen::isOpen()&&w&&w->game_mode==GAME_MODE_PLAY){ ModMenuScreen::back(); return true; }
    if(MapScreen::isOpen()){ MapScreen::back(); return true; }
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
	rect_loading.size.width=SCREEN_WIDTH;
	rect_loading.size.height=40;
	rect_loading.origin.x=0;
	rect_loading.origin.y=SCREEN_HEIGHT-133;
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
	
    
}
void Menu::activate(){
    fade_out=0;
    showhome=false;   // I.7: Quit to Menu lands on My Worlds (the player was just in one of them)
    forgetDetail();   // the world just left has a new size, maybe a new photo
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
	forgetDetail();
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
void Menu::importWorld(const std::string& path){
	FileManager* fm=World::getWorld->fm;
	std::string name,err;
	if(!fm->importWorldFile(path,&name,&err)){
		sbar->setStatus(err,6);
		return;
	}
	loadWorlds();
	const std::string key=fm->adoptedKeyOf(name);
	for(WorldNode* n=world_list;n;n=n->next)
		if(n->file_name==key){
			selected_world=n;
			sbar->setStatus("Imported "+n->display_name,4);
		}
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
                k->aboutText.cancelTouches();
                k->aboutText.setFirst(0);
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

// ---- About: the licence and credits notices, a form screen of paragraphs ----
static const char* const kAboutText[MenuKit::ABOUT_PARAS]={
    "Eden: Community Edition (CE) is a fan project. It is not affiliated with or endorsed by Kingly Games or Ari Ronen.",
    "Community Edition is built on Eden: World Builder, (c) Ari Ronen / Kingly Games, whose source code was released under the GNU General Public License v3 (GPLv3). Community Edition is a fork of that code and, as a whole, is distributed under the GPLv3. You may use, study, share and modify it under that licence, and you are entitled to its source code: github.com/hagg3/Edencom. It comes with NO WARRANTY. Full text: gnu.org/licenses/gpl-3.0 (the COPYING file).",
    "Music: \"Ether Vox\" by Kevin MacLeod (incompetech.com), licensed under Creative Commons: By Attribution 4.0 (creativecommons.org/licenses/by/4.0).",
    "Additional art by maysunbo.",
    "Controller button pictures: \"Input Prompts Pixel 16x\" by Kenney (kenney.nl), CC0. Rain sound: \"Rain (loopable)\" by Ylmir (opengameart.org), CC0.",
    "Fonts: Rubik (The Rubik Project Authors) and Jersey 10 (The Soft Type Project Authors), SIL Open Font License 1.1. Icons: Lucide (ISC; portions from Feather, MIT).",
    "Third-party code: Lua (MIT, Lua.org, PUC-Rio), zstd (BSD 3-Clause, Meta Platforms), SDL3 (zlib), stb_image / stb_truetype (public domain / MIT, Sean Barrett), dr_mp3 / dr_wav (public domain, David Reid), Mesa GLU (SGI Free Software License B).",
    "Full notices: the NOTICE file in the source repository.",
};

void Menu::layoutAbout(){
    using namespace GLW;
    if(!kit->built) layoutKit();
    MenuKit* k=kit;
    if(k->aboutText.count()==0){
        std::vector<RowList::Row> rows(MenuKit::ABOUT_PARAS);
        for(int i=0;i<MenuKit::ABOUT_PARAS;i++){
            rows[i].kind=RowList::PARAGRAPH;
            rows[i].title=kAboutText[i];
            rows[i].noRule=true;
        }
        k->aboutText.setRows(rows);
    }
    const RailFrame f=railFrame();
    k->aboutPanel=f.panel;
    const CGRect& T=f.titlebar;
    k->aboutBack.setRect(f.barButton(T.origin.x));
    titlebarHit(k->aboutBack);
    const CGRect c=CGRectMake(f.rail.origin.x,f.content.origin.y,
                              f.content.origin.x+f.content.size.width-f.rail.origin.x,f.content.size.height);
    k->aboutText.layout(c,f.bar);
}

void Menu::renderAbout(){
    using namespace GLW;
    layoutAbout();
    MenuKit* k=kit;
    Pen::blend(true);
    Pen::blendFunc(R::B_ALPHA);
    const RailFrame f=railFrame();
    const CGRect p=k->aboutPanel;
    Focus::screen(&k->aboutPanel,&k->aboutBack);   // UX.7
    bevel(p,BEVEL_WINDOW);
    k->aboutBack.render();
    k->aboutTitle.drawCentered(p.origin.x+p.size.width*0.5f,f.titleY(k->aboutTitle),kText);
    k->aboutText.render();
    Pen::color(1.0f,1.0f,1.0f,1.0f);
}

void Menu::updateAbout(float etime){
    layoutAbout();
    MenuKit* k=kit;
    k->aboutText.update(etime);
    if(float wheel=eden_ui_take_scroll()) k->aboutText.scrollBy(-wheel);
    itouch* touches=Input::getInput()->getTouches();
    for(int i=0;i<MAX_TOUCHES;i++){
        if(touches[i].inuse==0&&touches[i].down==M_DOWN){
            touches[i].inuse=usage_id;
            k->aboutBack.setPressed(k->aboutBack.hit(touches[i].mx,touches[i].my));
            k->aboutText.touchDown(i,touches[i].mx,touches[i].my);
        }
        if(touches[i].inuse==usage_id&&touches[i].down==M_DOWN) k->aboutText.touchHeld(i,touches[i].mx,touches[i].my);
        if(touches[i].inuse==usage_id&&touches[i].down==M_RELEASE){
            const bool hit=k->aboutBack.pressed()&&k->aboutBack.hit(touches[i].mx,touches[i].my);
            k->aboutText.touchUp(i,touches[i].mx,touches[i].my);
            touches[i].inuse=0;
            touches[i].down=M_NONE;
            k->aboutBack.setPressed(false);
            if(hit) showabout=false;
        }
    }
}

void Menu::update(float etime){
	menu_back->update(etime);
	kit->toast.update(etime);   // before the loading return: "Loading" fades in too
	WorldShare::update();   // S.5: a running export/upload advances a slice per menu frame
	if(kit->importWait&&!eden_pick_zip_busy()){   // AND.8: the picker answered
		kit->importWait=false;
		const std::string path=eden_pick_zip_take();   // "" = cancelled
		if(!path.empty()) importWorld(path);
	}
    if(loading){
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
	kit->scroll.update(etime);
	layoutKit();
	MenuKit* k=kit;
	Input* input=Input::getInput();
	itouch* touches=input->getTouches();
	sbar->update(etime);
	if(float wheel=eden_ui_take_scroll()) k->scroll.scrollBy(-wheel);   // wheel away = earlier rows

	for(int i=0;i<MAX_TOUCHES;i++){
		if(touches[i].inuse==0&&touches[i].down==M_DOWN){
			touches[i].inuse=usage_id;
			const float mx=touches[i].mx, my=touches[i].my;
			k->back.setPressed(k->back.hit(mx,my));
			k->create.setPressed(k->create.hit(mx,my));
			k->importBtn.setPressed(eden_pick_world_available()&&k->importBtn.enabled()&&k->importBtn.hit(mx,my));
			k->play.setPressed(k->play.hit(mx,my));
			k->del.setPressed(k->del.hit(mx,my));
			rect_rename.setPressed(rect_rename.hit(mx,my));
			kit_share.setPressed(kit_share.hit(mx,my));
			if(loading) continue;
			if(k->barTouch<0&&k->scroll.hitBar(mx,my)){
				k->barTouch=i;
				k->scroll.barBegin(my);
			}else if(k->listTouch<0&&inbox(mx,my,k->list)){
				k->listTouch=i;
				k->scroll.beginContentDrag(my);
				k->downRow=-1;
				for(int v=k->scroll.shownFrom();v<k->scroll.shownTo();v++)
					if(k->rows[v%MK_MAX_ROWS].hit(mx,my)) k->downRow=v;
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
			const bool importHit=k->importBtn.pressed()&&k->importBtn.hit(mx,my);
			const bool playHit=k->play.pressed()&&k->play.hit(mx,my);
			const bool delHit=k->del.pressed()&&k->del.hit(mx,my);
			const bool propsHit=rect_rename.pressed()&&rect_rename.hit(mx,my);
			const bool shareHit=kit_share.pressed()&&kit_share.hit(mx,my);
			kit_share.setPressed(false);
			k->back.setPressed(false); k->create.setPressed(false); k->importBtn.setPressed(false); k->play.setPressed(false);
			k->del.setPressed(false); rect_rename.setPressed(false);

			if(i==k->barTouch){ k->scroll.endDrag(); k->barTouch=-1; continue; }
			if(i==k->listTouch){
				const bool scrolled=k->scroll.scrolling();
				k->scroll.endDrag();
				k->listTouch=-1;
				const int row=k->downRow;
				k->downRow=-1;
				// A tap: released on the row it went down on. A drag that came back is still a drag.
				if(!scrolled&&row>=0&&inbox(mx,my,k->list)&&k->rows[row%MK_MAX_ROWS].hit(mx,my)) tapRow(row);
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
			if(importHit&&!loading){
				k->importWait=true;
				eden_pick_world_begin();
				return;
			}
			if(createHit){
				openNewWorld();   // U.5: the entry is made by the screen's Play, not here
				return;
			}
		}
	}
}

void Menu::renderKit(){
    using namespace GLW;
    layoutKit();
    MenuKit* k=kit;

    Pen::blend(true);
    Pen::blendFunc(R::B_ALPHA);

    Focus::screen(k,&k->play);   // UX.7: Return = Play
    Focus::hint(Focus::PAD_X,"New world",&k->create);
    bevel(k->panel,BEVEL_WINDOW);
    k->back.render();
    k->create.render();
    if(eden_pick_world_available()) k->importBtn.render();
    k->title.drawCentered(k->panel.origin.x+k->panel.size.width*0.5f,k->titleY,kText);

    bevel(k->listBox,BEVEL_CONTENT);
    if(k->scroll.total()==0){
        const float cx=k->list.origin.x+k->list.size.width*0.5f;
        const float h=k->empty.height()+osPt(6)+k->emptyHint.height();
        const float yTop=k->list.origin.y+(k->list.size.height+h)*0.5f;
        k->empty.drawCentered(cx,yTop,kText);
        k->emptyHint.drawCentered(cx,yTop-k->empty.height()-osPt(6),kTextSecondary);
    }else{
        clipTo(k->list);
        for(int v=k->scroll.shownFrom();v<k->scroll.shownTo();v++) k->rows[v%MK_MAX_ROWS].render();
        clipOff();
    }
    border(k->listBox,keyline(1),kPanelLine);   // over the cut rows' ends
    k->scroll.render();

    // The selected world's pane.
    bevel(k->detail,BEVEL_CONTENT);
    if(selected_world){
        const CGRect pb=k->photoBox;
        fill(pb,rgb(0x2c2b2b));
        if(k->photo){
            float w=pb.size.width, h=w/k->photoAspect;
            if(h>pb.size.height){ h=pb.size.height; w=h*k->photoAspect; }
            Pen::color(1,1,1,1);
            k->photo->drawInRect(CGRectMake(pb.origin.x+(pb.size.width-w)*0.5f,pb.origin.y+(pb.size.height-h)*0.5f,w,h));
        }else{
            k->noPhoto.drawCentered(pb.origin.x+pb.size.width*0.5f,pb.origin.y+(pb.size.height+k->noPhoto.height())*0.5f,kTextPressed);
        }
        border(pb,keyline(1),kPanelLine);
        // The lines stop above Play, dropping from the end rather than running under it.
        const float tx=k->detail.origin.x+osPt(4), floorY=k->play.rect().origin.y+k->play.rect().size.height+osPt(2);
        float yTop=pb.origin.y-osPt(4);
        if(yTop-k->name.height()>=floorY) k->name.draw(tx,yTop,kText);
        yTop-=k->name.height()+osPt(4);
        for(int i=0;i<MK_META;i++){
            if(k->meta[i].empty()) continue;
            if(yTop-k->meta[i].height()<floorY) break;
            k->meta[i].draw(tx,yTop,kText);
            yTop-=k->meta[i].height();
        }
    }
    k->play.render();
    rect_rename.render();
    kit_share.render();
    k->del.render();

    // sbar's line, as a toast over the window.
    const std::string* st=sbar->current();
    std::string t=st?*st:std::string();
    const size_t e=t.find_last_not_of(" ");      // "Loading " has a stock trailing space
    t=(e==std::string::npos)?std::string():t.substr(0,e+1);
    if(t.empty()) k->toast.clear();
    else k->toast.show(t.c_str(),10.0f);
    k->toast.render();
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
	
    // I.7: the logo is the home screen's; the world list ("My Worlds") is drawn without it.
    if(showservers){
        servers->render();   // MP.6: in this slot, so the loading ladder below runs for a join
    }else if(showhome){
	renderHome();
    }else
	// Stage 5.6: the kit window replaces the carousel, the corner icons and the two statusbar lines
	// (sbar's text is drawn by the kit as the status line; the selection is the selected row).
	renderKit();
    if(showhome&&!showservers) GLW::drawVersionTag();   // home only: every other screen has its bar there
    if(AUTO_LOAD&&loading==0){
       
        
        loading=2;
    }
	if(loading){
		if(loading==2){
			if(!session_world_name.empty()){
				loading=4;   // MP.3a: a session world has no file and no list entry
			}else if(selected_world!=NULL){

                if(World::getWorld->fm->worldExists(selected_world->file_name)){
                    loading=4;
                }
                else{
                   
                    showAlertWorldType();
                    
                    loading++;
                }
				
			}
		}else if(loading==4){
            std::string wname=!session_world_name.empty()?session_world_name:selected_world->file_name;   // MP.3a
            World::getWorld->loadWorld(wname);
        }else if(loading<2){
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

