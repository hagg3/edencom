//
//  SettingsMenu.cpp
//  prototype
//
//  Created by Ari Ronen on 11/4/10.
//  Copyright 2010 __MyCompanyName__. All rights reserved.
//
//  Phase N Stage 2.5 (WORKING/native-migration-plan-2026-09-04.md): render()/update() were a
//  fixed five-row panel of hand-placed ON/OFF images with a hard-coded `if` chain. They are now a
//  generic paginated list over the shared settings table — the same data
//  port/src/seam/Settings.cpp feeds public/eden-settings.js, reached here through the
//  eden_settings_* accessors (added in that file's portable half, so both targets link them).
//
//  Stage 5.4 (WORKING/ROADMAP.md) reskinned it onto the GL widget kit: a WINDOW panel with a
//  titlebar, CONTENT strips per row, and the kit's Toggle / Slider / Stepper as the three row
//  controls — a real draggable slider for KIND_RANGE replacing the Stage 2.5 [-] [+] stepper.
//  Every pixel is a GLW:: call; the shape is KeybindsMenu.cpp's, which is the one to copy.
//
//  Stage U.3 (WORKING/ui-rework-plan-2026-10-11.md) replaced the paged list with the reference
//  layout: a fixed panel, a 7-tab IconRail, two-line rows (title + hint) in a row-snapped
//  variable-height ScrollView, dependents indented and muted while their parent is off. U.4 made
//  the Keys tab the keybinds list (KeybindsMenu, embedded in the content rect) with a Defaults
//  action in the titlebar.
//
//  On WEB this code does not run: Settings.cpp --wrap's SettingsMenu::update/render to no-ops
//  (the DOM panel owns settings there). It is the native build's real settings UI, and the
//  fallback for any future host without a DOM.
//
//  QA.19: the five stock toggles are ordinary rows of that table (stock prefs names kept); `properties[]`
//  and save() are gone and load() runs once, at construction. All value writes here go through eden_settings_set(),
//  which clamps, applies (the row's kBindings[] entry) and persists.
//

#include "SettingsMenu.h"
#include "GLWidgets.h"
#include "Graphics.h"
#include "KeybindsMenu.h"
#include "Globals.h"
#include "Util.h"
#include "World.h"
#include "MpWorld.h"   // MP.3a: the creature gate
#include "MpServers.h"   // MP.8: eden_mp_matchmakers_validate
#include "GLDialog.h"
#include "Menu.h"   // K.3-5: Settings > Mods opens the manager
#include "Console.h"
#include "SettingsKinds.h"   // SX.6: KIND_CVAR rows read and write a console variable
#include "Terrain.h"   // SX.6: world-scoped rows need a world in play
#include <string>
#include "eden_prefs.h"   // G.2b-1: one flat prefs file on every target (de-ObjC plan D7)

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

// The shared settings table, as scalars (Settings.cpp).
#include "eden_settings.h"   // QA.19: one header for the accessors (port/src/seam/Settings.cpp)


// ---------------------------------------------------------------------------------------------
// SX.6 (WORKING/settings-ux-audit-2026-11-06.md §4.2): a KIND_CVAR row shows a console variable owned
// elsewhere (world.time, weather.now...). It draws as the cvar's own kind (toggle / range / enum) with the
// cvar's range and options, and reads and writes through the cvar's get/set. Every row access below goes
// through these sm_* wrappers, which pass an ordinary row straight to eden_settings_*. A missing cvar
// draws as a heading (no control) and says so once on stderr.
// ---------------------------------------------------------------------------------------------
static const Console::Cvar* sm_cvar(int si){
    if(eden_settings_kind(si)!=KIND_CVAR) return NULL;
    Console::init();   // idempotent; the registry is otherwise built on the console's first open
    static std::vector<int> idx;   // per row: cvar index + 1, 0 = not looked up yet
    if(idx.empty()) idx.assign(eden_settings_count(),0);
    if(si<0||si>=(int)idx.size()) return NULL;
    if(idx[si]==0){
        const int ci=Console::cvarIndex(eden_settings_cvar(si));
        idx[si]=ci>=0?ci+1:-1;   // -1 = a miss, not looked up again
        if(ci<0){ std::fprintf(stderr,"[eden-settings] row '%s' shows cvar '%s', which is not registered\n",
                                         eden_settings_key(si),eden_settings_cvar(si)); }
    }
    return idx[si]>0?Console::cvarAt(idx[si]-1):NULL;
}
static int sm_kind(int si){
    const int k=eden_settings_kind(si);
    if(k!=KIND_CVAR) return k;
    const Console::Cvar* c=sm_cvar(si);
    return (c&&c->kind<=KIND_ENUM)?c->kind:KIND_HEADING;
}
static float sm_min(int si){ const Console::Cvar* c=sm_cvar(si); return c?c->min:eden_settings_min(si); }
static float sm_max(int si){ const Console::Cvar* c=sm_cvar(si); return c?c->max:eden_settings_max(si); }
static float sm_step(int si){ const Console::Cvar* c=sm_cvar(si); return c?c->step:eden_settings_step(si); }
static float sm_def(int si){ const Console::Cvar* c=sm_cvar(si); return c?c->def:eden_settings_def(si); }
static float sm_get(int si){
    if(eden_settings_kind(si)!=KIND_CVAR) return eden_settings_get(si);
    const Console::Cvar* c=sm_cvar(si);
    return (c&&c->get)?c->get(c->tag):0.0f;
}
static void sm_set(int si,float v){
    if(eden_settings_kind(si)!=KIND_CVAR){ eden_settings_set(si,v); return; }
    const Console::Cvar* c=sm_cvar(si);
    if(!c||!c->set||c->apply==Console::APPLY_READONLY) return;
    if(v<c->min) v=c->min;
    if(v>c->max) v=c->max;
    c->set(c->tag,v);
}
static void sm_toggle(int si){
    if(eden_settings_kind(si)!=KIND_CVAR){ eden_settings_toggle(si); return; }
    sm_set(si,sm_get(si)!=0.0f?0.0f:1.0f);
}
static int sm_enum_count(int si){
    const Console::Cvar* c=sm_cvar(si);
    return c?(int)optionList(c->options).size():eden_settings_enum_count(si);
}
static const char* sm_enum_label(int si,int j){
    const Console::Cvar* c=sm_cvar(si);
    if(!c) return eden_settings_enum_label(si,j);
    static std::string lab;
    const std::vector<std::string> o=optionList(c->options);
    lab=(j>=0&&j<(int)o.size())?o[j]:"";
    return lab.c_str();
}
// SX.6: is a world in play (the scope of the This world rows)? The same test the console's world() makes.
static bool sm_world_open(){
    World* w=World::getWorld;
    return w&&w->terrain&&w->terrain->loaded&&w->fm;
}
static bool sm_row_in_scope(int si,bool worldOpen){
    const int sc=eden_settings_scope(si);
    return sc==SCOPE_ALWAYS||(sc==SCOPE_WORLD)==worldOpen;
}
// U3: in a multiplayer session the This world rows stay, and their heading says why they are temporary.
static const char* sm_hint(int si){
    if(eden_settings_kind(si)==KIND_HEADING&&eden_settings_scope(si)==SCOPE_WORLD&&MpWorld::active())
        return "Temporary: this device only. Not shared with the server or saved.";
    return eden_settings_hint(si);
}

extern float SCREEN_WIDTH;
extern float SCREEN_HEIGHT;
extern float P_ASPECT_RATIO;

// ---------------------------------------------------------------------------------------------
SettingsMenu::SettingsMenu(){
	rect_settings.size.width=246;
	rect_settings.size.height=45;
	rect_settings.origin.x=SCREEN_WIDTH/2-rect_settings.size.width/2;
	rect_settings.origin.y=SCREEN_HEIGHT-rect_settings.size.height-3;

    m_built=false;
    m_builtWorld=-1;
    m_builtMp=-1;
    m_builtTouch=-1;
    m_seeded=false;
    m_tab=0;
    m_builtTab=-1;
    m_nRows=0;
    m_titleY=0;
    m_builtU=0;
    m_railTouch=-1;
    m_panel=m_content=CGRectMake(0,0,0,0);
    for(int k=0;k<SM_MAX_ROWS;k++) m_si[k]=-1;
    m_keys=new KeybindsMenu();

	this->load();
}

SettingsMenu::~SettingsMenu(){
    delete m_keys;
}

// ---------------------------------------------------------------------------------------------
// tabs (U.3)
// ---------------------------------------------------------------------------------------------
// The rail's seven tabs (plan D5), in rail order. `group` is the kSettings[] group string a row
// must carry to land on the tab; Interface's rows (crosshair, block preview, legacy UI) go to Video,
// mapped here rather than by retitling them so the DOM panel's sections are untouched (U.2). Keys
// has no settings rows: its content is the embedded KeybindsMenu (U.4).
struct SMTab { const char* title; const char* group; int icon; const char* shot; };
static const SMTab kTabs[]={
    { "Gameplay",    "Gameplay",    UIICON_WRENCH,        "gameplay"    },
    { "Audio",       "Audio",       UIICON_VOLUME_2,      "audio"       },
    { "Controls",    "Controls",    UIICON_GAMEPAD_2,     "controls"    },
    { "Keys",        NULL,          UIICON_KEYBOARD,      "keys"        },
    { "Video",       "Video",       UIICON_MONITOR,       "video"       },
    { "Experiments", "Experiments", UIICON_FLASK_CONICAL, "experiments" },
    { "World",       "World",       UIICON_TREES,         "world"       },
};
enum { SM_TABS=(int)(sizeof(kTabs)/sizeof(kTabs[0])), SM_TAB_GAMEPLAY=0, SM_TAB_KEYS=3, SM_TAB_VIDEO=4, SM_TAB_EXPERIMENTS=5, SM_TAB_WORLD=6 };

// SX.1 (WORKING/settings-ux-audit-2026-11-06.md §4.1): sub-pages as data. A page has no rail tile: a
// KIND_PAGE row on its parent tab opens it (the row's `options` is the page `id`), the rail keeps the parent
// selected, the title reads "Parent > Page", and the titlebar Back and Escape go up to the parent (any rail
// tile also leaves). Rows land on a page by their `page` field, which is display placement only: the console
// name still comes from `group`, so moving a row onto a page never renames its cvar. `reset` (or NULL) is the
// page's titlebar Defaults action, as the Keys tab has. Views are indexed tabs first, then pages.
struct SMPage { const char* id; const char* title; int parent; const char* shot; void (*reset)(void); };
static const SMPage kPages[]={
    { "atmosphere", "Atmosphere details", SM_TAB_VIDEO, "video-atmosphere", NULL },                           // SX.5
    { "online",   "Online sources",  SM_TAB_EXPERIMENTS, "experiments-online",   NULL },                      // SX.4
    { "weathertune", "Weather tuning", SM_TAB_WORLD,     "world-weather",        eden_weather_tuning_reset },  // SX.6
};
enum { SM_PAGES=(int)(sizeof(kPages)/sizeof(kPages[0])), SM_VIEWS=SM_TABS+SM_PAGES };

static const SMPage* sm_page(int v){ return (v>=SM_TABS&&v<SM_VIEWS)?&kPages[v-SM_TABS]:NULL; }
static int sm_parent_tab(int v){ const SMPage* p=sm_page(v); return p?p->parent:v; }

static int sm_page_view(const char* id){
    for(int p=0;p<SM_PAGES;p++) if(std::strcmp(kPages[p].id,id)==0) return SM_TABS+p;
    return -1;
}

static int sm_tab_of_group(const char* g){
    if(std::strcmp(g,"Interface")==0) g="Video";
    for(int t=0;t<SM_TABS;t++)
        if(kTabs[t].group&&std::strcmp(kTabs[t].group,g)==0) return t;
    return -1;
}

// Where row i is drawn: its `page` (a page id, or another tab's group) when set, else its group's tab.
static int sm_view_of_row(int i){
    const char* pg=eden_settings_page(i);
    if(pg[0]){
        int v=sm_page_view(pg);
        if(v<0) v=sm_tab_of_group(pg);
        if(v>=0) return v;
        std::fprintf(stderr,"[eden-settings] row '%s': page '%s' is unknown; shown on its group's tab\n",
                     eden_settings_key(i),pg);
    }
    return sm_tab_of_group(eden_settings_group(i));
}

void SettingsMenu::build(){
    if(m_built) return;
    m_built=true;
    m_builtWorld=sm_world_open()?1:0;
    m_builtMp=MpWorld::active()?1:0;
    m_builtTouch=eden_effective_input_is_touch()?1:0;
    m_tabRows.assign(SM_VIEWS,std::vector<int>());
    const int count=eden_settings_count();
    for(int i=0;i<count;i++){
        if(eden_settings_native_hidden(i)) continue;
        if(!sm_row_in_scope(i,m_builtWorld!=0)) continue;   // SX.6: This world rows only with a world in play
        if(sm_kind(i)==KIND_PAGE&&sm_page_view(eden_settings_page_target(i))<0)
            std::fprintf(stderr,"[eden-settings] row '%s' opens page '%s', which kPages[] lacks\n",
                         eden_settings_key(i),eden_settings_page_target(i));
        int t=sm_view_of_row(i);
        if(t<0){
            // A new group string with no tab: shown (on Gameplay) rather than silently dropped.
            std::fprintf(stderr,"[eden-settings] group '%s' has no tab; row '%s' shown on Gameplay\n",
                         eden_settings_group(i),eden_settings_key(i));
            t=0;
        }
        if((int)m_tabRows[t].size()>=SM_MAX_ROWS){
            std::fprintf(stderr,"[eden-settings] tab '%s' is over SM_MAX_ROWS; row '%s' dropped\n",
                         sm_page(t)?sm_page(t)->title:kTabs[t].title,eden_settings_key(i));
            continue;
        }
        m_tabRows[t].push_back(i);
    }
    int icons[SM_TABS];
    for(int t=0;t<SM_TABS;t++) icons[t]=kTabs[t].icon;
    m_rail.setTiles(icons,SM_TABS);
    for(int t=0;t<SM_TABS;t++) m_rail.setEnabled(t,t==SM_TAB_KEYS||!m_tabRows[t].empty());
    if(m_tab<0||m_tab>=SM_VIEWS||(m_tab!=SM_TAB_KEYS&&m_tabRows[m_tab].empty())) m_tab=0;
    m_builtTab=-1;
}

void SettingsMenu::selectTab(int t){
    build();
    if(t<0||t>=SM_VIEWS||(t!=SM_TAB_KEYS&&m_tabRows[t].empty())) return;
    if(t!=m_tab){
        if(m_keys) m_keys->cancelCapture();
        m_tab=t;
        m_rl.setFirst(0);
        if(m_keys) m_keys->list().setFirst(0);
        m_builtTab=-1;
    }
    m_rail.ensureVisible(sm_parent_tab(t));
}

// SX.1: titlebar Back / Escape on a page: back to the parent tab, scrolled to the row that opened it.
bool SettingsMenu::upLevel(){
    const SMPage* pg=sm_page(m_tab);
    if(!pg) return false;
    if(m_keys) m_keys->cancelCapture();
    const int parent=pg->parent;
    selectTab(parent);
    layout();
    const std::vector<int>& rows=m_tabRows[parent];
    for(int k=0;k<(int)rows.size();k++)
        if(sm_kind(rows[k])==KIND_PAGE&&!std::strcmp(eden_settings_page_target(rows[k]),pg->id)){
            m_rl.showRow(k);
            layout();
            break;
        }
    return true;
}

bool SettingsMenu::rowMuted(int k) const{
    const int p=eden_settings_parent(m_si[k]);
    return p>=0&&sm_get(p)==0.0f;
}

// A slider's readout: a 0..1 range is a volume and reads as a percentage; anything else is a multiplier or a
// count, printed in the precision its step implies. SX.6: world.time reads as a 24-hour clock.
static void sm_readout(int si,float v,char* buf,size_t cap){
    if(eden_settings_kind(si)==KIND_CVAR&&!std::strcmp(eden_settings_cvar(si),"world.time")){
        const int mins=((int)lroundf(v*1440.0f))%1440;
        std::snprintf(buf,cap,"%02d:%02d",mins/60,mins%60);
    }else if(sm_min(si)==0.0f&&sm_max(si)==1.0f)
        std::snprintf(buf,cap,"%d%%",(int)lroundf(v*100.0f));
    else{   // SX.2: 2 decimals when the step is fractional OR the default is (66.67 would read "67")
        const float d=sm_def(si);
        const bool frac=sm_step(si)<1.0f||d!=floorf(d);
        std::snprintf(buf,cap,frac?"%.2f":"%.0f",v);
    }
}

// A TEXT row's button label ("None, Add" / "2 addresses, Edit": the native raster is ASCII, no middle dot).
static std::string sm_text_label(int si){
    char buf[64];
    int n=0;
    const char* t=eden_settings_text(si);
    const char* key=eden_settings_key(si);
    if(!std::strcmp(key,"mods_catalogue_url")){ std::snprintf(buf,sizeof(buf),*t?"Set, Edit":"None, Add"); return buf; }   // K.3-6
    for(bool word=false;*t;t++){ if(*t==','){ word=false; } else if(*t!=' '&&!word){ word=true; n++; } }
    if(n==0) std::snprintf(buf,sizeof(buf),"None, Add");
    else std::snprintf(buf,sizeof(buf),"%d address%s, Edit",n,n==1?"":"es");
    return buf;
}

// Every row's value, readout, label and mute from the model, every frame: a KIND_CVAR row's value moves on
// its own (the clock runs, a weather spell ends), an enum can drive others (the graphics preset sets render
// distance), and a refused write must not leave the widget showing it. The list only re-rasters a text that
// changed, and a slider being dragged keeps its thumb.
void SettingsMenu::syncRows(){
    char buf[64];
    for(int k=0;k<m_nRows;k++){
        const int si=m_si[k];
        switch(sm_kind(si)){
        case KIND_TOGGLE: m_rl.setOn(k,sm_get(si)!=0.0f); break;
        case KIND_ENUM:{
            int idx=(int)lroundf(sm_get(si));
            const int n=sm_enum_count(si);
            if(idx<0) idx=0; if(n>0&&idx>=n) idx=n-1;
            m_rl.setChoice(k,idx);
            break;
        }
        case KIND_PAGE: case KIND_ACTION: case KIND_HEADING: break;
        case KIND_TEXT: m_rl.setTextLabel(k,sm_text_label(si)); break;
        default:{
            const float v=sm_get(si);
            m_rl.setValue(k,v);
            sm_readout(si,v,buf,sizeof(buf));
            m_rl.setSliderReadout(k,buf);
            break;
        }
        }
        m_rl.setMuted(k,rowMuted(k));
    }
}

// Every label of the tab, built ONCE on a tab switch (or a u() change), never per frame: a label is
// a texture upload per line, and the worst tab (Video) is ~15 rows of title + hint + value. The
// RowList keeps the widgets; syncRows() feeds them.
void SettingsMenu::buildRows(){
    using namespace GLW;
    m_builtTab=m_tab;
    m_builtU=u();
    char buf[64];
    if(const SMPage* pg=sm_page(m_tab))   // SX.1: "Parent > Page" (ASCII: the UI fonts have no U+203A)
        std::snprintf(buf,sizeof(buf),"%s > %s",kTabs[pg->parent].title,pg->title);
    else
        std::snprintf(buf,sizeof(buf),"%s Settings",kTabs[m_tab].title);
    m_title.set(buf, du(32), UITextAlignmentCenter);
    m_back.setLabel("Back", du(20));
    m_back.sizeToFit();
    m_defaults.setLabel("Defaults", du(20));
    m_defaults.sizeToFit();
    if(m_tab==SM_TAB_KEYS&&m_keys) m_keys->build();
    const std::vector<int>& rows=m_tabRows[m_tab];
    m_nRows=(int)rows.size();       // 0 on Keys: its rows are KeybindsMenu's
    std::vector<RowList::Row> list;
    for(int k=0;k<m_nRows;k++){
        const int si=rows[k];
        m_si[k]=si;
        RowList::Row r;
        r.title=eden_settings_label(si);
        r.hint=sm_hint(si);
        r.child=eden_settings_parent(si)>=0;
        switch(sm_kind(si)){
        case KIND_TOGGLE: r.kind=RowList::TOGGLE; break;
        case KIND_ENUM:{
            r.kind=RowList::CHOICE;
            const int n=sm_enum_count(si);
            for(int j=0;j<n;j++) r.options.push_back(sm_enum_label(si,j));
            break;
        }
        case KIND_TEXT: case KIND_PAGE: case KIND_ACTION:   // PAGE: opens a sub-page; ACTION: a button row
            r.kind=RowList::TEXT;
            r.text=sm_kind(si)==KIND_PAGE?"Open":sm_kind(si)==KIND_ACTION?"Restore":sm_text_label(si);   // UX.10-2, SX.1
            break;
        case KIND_HEADING: r.kind=RowList::HEADING; break;
        default:
            r.kind=RowList::SLIDER;
            r.min=sm_min(si); r.max=sm_max(si); r.step=sm_step(si);
            break;
        }
        list.push_back(r);
    }
    for(int k=m_nRows;k<SM_MAX_ROWS;k++) m_si[k]=-1;
    m_rl.setRows(list);
    syncRows();
}

void SettingsMenu::layout(){
    using namespace GLW;
    if(!m_seeded&&eden_settings_loaded()){ m_seeded=true; m_builtTab=-1; }
    // SX.6: a world opened or closed under the screen (Settings is reachable from both) re-sorts the rows by
    // scope; entering or leaving a session re-labels them (the This world heading's badge).
    if(m_built&&(m_builtWorld!=(sm_world_open()?1:0)||m_builtMp!=(MpWorld::active()?1:0)||m_builtTouch!=(eden_effective_input_is_touch()?1:0))){
        m_built=false;
        build();
    }
    if(m_builtTab!=m_tab||m_builtU!=u()) buildRows();

    // THE PANEL IS FIXED (plan D3, §3.1): the 783x587u design frame less a 12u margin, centred, the
    // same on every tab so switching never resizes it. Since U.5 the arithmetic is the kit's
    // railFrame(), shared with New World.
    const RailFrame f=railFrame();
    m_panel=f.panel;
    const CGRect& T=f.titlebar;

    // Titlebar: Back shrink-wrapped at the left, the title centred on the WINDOW. On touch the hit box
    // grows to the 44pt floor, the art does not.
    m_back.setRect(f.barButton(T.origin.x));
    titlebarHit(m_back);
    // Defaults (Keys only), shrink-wrapped at the right: the tab's titlebar action (plan §3, U.4).
    m_defaults.setRect(f.barButton(T.origin.x+T.size.width-m_defaults.fitWidth()));
    titlebarHit(m_defaults);
    m_titleY=f.titleY(m_title);

    // Body: rail | content | scrollbar, 6u apart.
    m_rail.setRect(f.rail);
    m_rail.setSelected(sm_parent_tab(m_tab));
    m_content=f.content;
    if(m_tab==SM_TAB_KEYS){
        if(m_keys) m_keys->layout(m_content,f.bar);
        return;
    }
    syncRows();
    m_rl.layout(m_content,f.bar);
}

// What the player did to row k, written to the model (set() clamps + commits + side effects).
void SettingsMenu::applyChange(int k,GLW::RowList::Event ev){
    if(k<0||k>=m_nRows) return;
    const int si=m_si[k];
    switch(ev){
    case GLW::RowList::EV_TOGGLE: sm_toggle(si); break;
    case GLW::RowList::EV_SLIDER: sm_set(si,m_rl.row(k).value); break;
    case GLW::RowList::EV_CHOICE: sm_set(si,(float)m_rl.row(k).choice); break;
    case GLW::RowList::EV_TEXT:   editText(k); break;
    default: break;
    }
}

// MP.8: Experiments > Matchmakers. A prompt over the current string; Save validates the whole list
// (the same address rule as the server form) and rejects it with a one-button dialog naming the
// bad entries. Stored under mp_matchmakers as the cleaned "host:port, host:port" text.
static SettingsMenu* s_textOwner=NULL;
static int s_textRow=-1;
static void sm_noop(int){}

void SettingsMenu::editText(int k){
    const char* key=eden_settings_key(m_si[k]);
    if(sm_kind(m_si[k])==KIND_PAGE){   // SX.1
        const int v=sm_page_view(eden_settings_page_target(m_si[k]));
        if(v>=0) selectTab(v);
        return;
    }
    if(sm_kind(m_si[k])==KIND_ACTION) return;   // no action rows now (KIND_ACTION stays reserved)
    if(!GLDialog::textEntryAvailable()) return;
    s_textOwner=this;
    s_textRow=k;
    static const char* const kBtn[]={"Save","Cancel"};
    if(!std::strcmp(key,"mods_catalogue_url")){   // K.3-6
        GLDialog::prompt("Get Mods catalogue","Address of a mod catalogue (http or https). Empty turns Get Mods off.",
                         eden_settings_text(m_si[k]),512,kBtn,2,textPromptCb);
        return;
    }
    GLDialog::prompt("Matchmakers","Addresses of matchmakers, separated by commas (host or host:port, default port 27020). Empty turns it off.",
                     eden_settings_text(m_si[k]),512,kBtn,2,textPromptCb);
}

void SettingsMenu::textPromptCb(int chosen,const char* text){
    SettingsMenu* s=s_textOwner;
    if(!s||chosen!=0||s_textRow<0||s_textRow>=s->m_nRows) return;
    if(!std::strcmp(eden_settings_key(s->m_si[s_textRow]),"mods_catalogue_url")){
        std::string u=text?text:"";
        while(!u.empty()&&u.back()==' ') u.pop_back();
        while(!u.empty()&&u[0]==' ') u.erase(0,1);
        if(!u.empty()&&u.compare(0,7,"http://")!=0&&u.compare(0,8,"https://")!=0){
            static const char* const kOk[]={"OK"};
            GLDialog::show("Get Mods catalogue","The address must start with http:// or https://.",kOk,1,sm_noop);
            return;
        }
        eden_settings_set_text(s->m_si[s_textRow],u.c_str());
        s->syncRows();
        return;
    }
    char clean[600], err[160];
    if(!eden_mp_matchmakers_validate(text?text:"",clean,sizeof(clean),err,sizeof(err))){
        static const char* const kOk[]={"OK"};
        GLDialog::show("Matchmakers",err,kOk,1,sm_noop);
        return;
    }
    eden_settings_set_text(s->m_si[s_textRow],clean);
    s->syncRows();
}

static const int usage_id=TOUCH_SETTINGS;

void SettingsMenu::update(float etime){
    build();
    layout();
    const bool keysTab=m_tab==SM_TAB_KEYS&&m_keys;
    GLW::RowList& rl=keysTab?m_keys->list():m_rl;
    if(keysTab) m_keys->poll();
    // While a key capture is armed the screen is inert: a touch cancels it and does nothing else.
    // Letting the tap that gets you out of "press a key" also act on what is under it would rebind
    // (or Back out of) whatever you happened to hit.
    const bool capturing=keysTab&&m_keys->capturing();
    const SMPage* page=sm_page(m_tab);
    const bool hasDefaults=keysTab||(page&&page->reset);   // the titlebar's Defaults action

    // The wheel scrolls the rows (wheel away = earlier rows). The settings rail fits its seven
    // tiles at any u (plan §3.1), so it has no wheel of its own here.
    if(int wheel=eden_ui_take_wheel()) if(!capturing) rl.scrollBy(-wheel);

    Input* input=Input::getInput();
    itouch* touches=input->getTouches();

    for(int i=0;i<MAX_TOUCHES;i++){
        if(touches[i].inuse==0&&touches[i].down==M_DOWN){
            touches[i].inuse=usage_id;
            if(capturing) continue;
            const float mx=touches[i].mx, my=touches[i].my;
            m_back.setPressed(m_back.hit(mx,my));
            if(hasDefaults) m_defaults.setPressed(m_defaults.hit(mx,my));
            if(m_rail.hitRail(mx,my)&&m_railTouch<0){
                m_railTouch=i;
                m_rail.setHeld(m_rail.hit(mx,my));
                m_rail.beginDrag(my);
                continue;
            }
            // The scrollbar, a slider's thumb, a key or text button pressed on the down edge (acted on at
            // release, so a drag that starts on one still scrolls), else a content drag that is still a tap
            // until it travels past the slop.
            rl.touchDown(i,mx,my);
        }
        if(touches[i].inuse==usage_id&&touches[i].down==M_DOWN){
            const float mx=touches[i].mx, my=touches[i].my;
            if(rl.owns(i)){
                rl.touchHeld(i,mx,my);   // a slider keeps its thumb when the finger wanders off the track
                int k; GLW::RowList::Event ev;
                if(!keysTab) while(m_rl.takeChange(&k,&ev)) applyChange(k,ev);
            }
            if(i==m_railTouch&&m_rail.dragTo(my)) m_rail.setHeld(-1);
        }
        if(touches[i].inuse==usage_id&&touches[i].down==M_RELEASE){
            const float mx=touches[i].mx, my=touches[i].my;
            touches[i].inuse=0;
            touches[i].down=M_NONE;
            m_back.setPressed(false);
            m_defaults.setPressed(false);
            if(capturing){ rl.cancelTouches(); m_keys->cancelCapture(); continue; }

            if(rl.owns(i)){
                rl.touchUp(i,mx,my);          // a muted (dependent) row still works: muting is display-only (plan §5)
                if(keysTab) m_keys->pump();
                else{
                    int k; GLW::RowList::Event ev;
                    while(m_rl.takeChange(&k,&ev)) applyChange(k,ev);
                    syncRows();
                }
                continue;
            }
            if(i==m_railTouch){
                const bool scrolled=m_rail.scrolling();
                m_rail.endDrag();
                m_rail.setHeld(-1);
                m_railTouch=-1;
                if(scrolled) continue;
                const int t=m_rail.hit(mx,my);
                if(t>=0) selectTab(t);
                continue;
            }
            if(m_back.hit(mx,my)){
                if(upLevel()) return;         // SX.1: on a page, Back goes up one level
                // save() + showsettings=FALSE, plus the two things a bare save() misses: it
                // re-applies the port settings load() stomps (invertcam, use_joystick — harmless
                // on the title screen, wrong in a world since Stage 5.5 opens this in-game) and
                // clears the touch table so the release does not land on the screen beneath.
                eden_settings_menu_close();
                return;
            }
            if(page&&page->reset&&m_defaults.hit(mx,my)){ page->reset(); m_builtTab=-1; continue; }   // SX.1
            if(keysTab&&m_defaults.hit(mx,my)){ eden_keybind_reset_all(); m_keys->refresh(); continue; }
        }
    }
}

// QA.19: runs once, from the constructor. The five stock toggles are rows of Settings.cpp's table, read and
// applied here through eden_settings_boot_stock() so the title tune (World's ctor, next) obeys Music; the
// whole model loads later in eden_settings_init. invertcam/use_joystick are boot values only: their rows
// (Invert look, the input profile) set them when the model loads. Stock's save() re-ran this after every
// toggle, and these two lines then stomped the port's rows (A4-02).
void SettingsMenu::load(){
	world_counter=eden_prefs_get_int("new_world_counter",0);
    eden_settings_boot_stock();
	World::getWorld->player->invertcam=false;
	World::getWorld->hud->use_joystick=true;
}
void SettingsMenu::showKeybinds(){
    selectTab(SM_TAB_KEYS);
    layout();
}

void SettingsMenu::resetView(){
    if(m_keys) m_keys->cancelCapture();
    build();
    selectTab(0);
    m_rl.setFirst(0);
    m_rail.ensureVisible(0);
    m_railTouch=-1;
    m_rl.cancelTouches();
    if(m_keys) m_keys->list().cancelTouches();
    m_rail.endDrag();
    m_rail.setHeld(-1);
}

// U.3: Escape (Input_native.cpp, through eden_settings_menu_back). It used to arrive as a tap on the
// HUD's menu button, which this screen claimed as one of its own touches and dropped — the
// "Escape inside in-game Settings is swallowed" bug. Since U.4 Keys is a tab, so Escape is Back on
// every tab. (Escape during a key capture never gets here: the keybind model consumes it.) SX.1: on a
// sub-page it goes up to the parent tab, as the titlebar Back does.
void SettingsMenu::back(){
    if(m_keys&&m_keys->capturing()){ m_keys->cancelCapture(); return; }
    if(upLevel()) return;
    eden_settings_menu_close();
}

// --shot / --ui-selftest entry points (see the header). They lay the tab out immediately so a
// caller can read rects back without waiting a frame.
int SettingsMenu::tabCount() const{
    return SM_VIEWS;   // SX.1: the rail's tabs, then the sub-pages
}

const char* SettingsMenu::tabName(int t) const{
    if(const SMPage* pg=sm_page(t)) return pg->shot;   // "<tab>-<page>"
    return (t>=0&&t<SM_TABS)?kTabs[t].shot:"";
}

int SettingsMenu::tabRowCount(int t){
    build();
    return (t>=0&&t<SM_VIEWS)?(int)m_tabRows[t].size():0;
}

int SettingsMenu::railTabCount() const{
    return SM_TABS;
}

void SettingsMenu::showTab(int t){
    build();
    selectTab(t);
    layout();
}

bool SettingsMenu::keyRect(int keybind,CGRect* r){
    showKeybinds();
    return m_keys&&m_keys->keyRect(keybind,r);
}

bool SettingsMenu::showRow(const char* key,CGRect* control){
    build();
    if(!key) return false;
    for(int t=0;t<SM_VIEWS;t++){
        for(int k=0;k<(int)m_tabRows[t].size();k++){
            const int si=m_tabRows[t][k];
            if(std::strcmp(eden_settings_key(si),key)!=0) continue;
            selectTab(t);
            layout();
            m_rl.showRow(k);
            layout();
            if(control&&!m_rl.controlRect(k,control)) *control=CGRectMake(0,0,0,0);
            return true;
        }
    }
    return false;
}

const char* SettingsMenu::rowHint(const char* key){
    build();
    layout();   // applies a pending scope change first
    if(!key) return NULL;
    for(int t=0;t<SM_VIEWS;t++)
        for(int k=0;k<(int)m_tabRows[t].size();k++)
            if(!std::strcmp(eden_settings_key(m_tabRows[t][k]),key)) return sm_hint(m_tabRows[t][k]);
    return NULL;
}

std::string SettingsMenu::getNewWorldName(){
	world_counter++;

	eden_prefs_set_int("new_world_counter",world_counter);
	return strf("World %d",world_counter);
}

void SettingsMenu::render(){
    build();
    layout();

    GLW::begin2D();

    using namespace GLW;
    Focus::screen(this);   // UX.7: no default action here (Return acts on the focused control)
    fill(CGRectMake(0, 0, SCREEN_WIDTH, SCREEN_HEIGHT), kScrim);
    bevel(m_panel, BEVEL_WINDOW);

    m_back.render();
    m_title.drawCentered(m_panel.origin.x+m_panel.size.width*0.5f, m_titleY, kText);
    m_rail.render();

    // One CONTENT surface; the rows are hairline-separated on it, no box per row (the RowList draws both).
    if(m_tab==SM_TAB_KEYS&&m_keys){
        m_keys->render();
        m_defaults.render();
        m_keys->renderCapture(m_panel);
    }else{
        m_rl.render();
        if(const SMPage* pg=sm_page(m_tab)) if(pg->reset) m_defaults.render();   // SX.1
    }

    GLW::end2D();
}
