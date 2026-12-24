//
//  SettingsMenu.cpp
//  prototype
//
//  Created by Ari Ronen on 11/4/10.
//  Copyright 2010 __MyCompanyName__. All rights reserved.
//
//  A generic list over the shared settings table (port/src/seam/Settings.cpp, through the eden_settings_*
//  accessors): a fixed panel with a titlebar, an IconRail of tabs, and the tab's rows in one GLW::RowList. The
//  Keys tab is KeybindsMenu's list in the same content rect.
//
//  QA.19: the five stock toggles are ordinary rows of that table (stock prefs names kept); load() runs once, at
//  construction. All value writes here go through eden_settings_set(),
//  which clamps, applies (the row's kBindings[] entry) and persists.
//

#include "Hud.h"
#include "SettingsMenu.h"
#include "ActiveInput.h"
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
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>

// The shared settings table, as scalars (Settings.cpp).
#include "eden_settings.h"   // QA.19: one header for the accessors (port/src/seam/Settings.cpp)


// ---------------------------------------------------------------------------------------------
// SX.6: a KIND_CVAR row shows a console variable owned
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
    if(!std::strcmp(eden_settings_key(si),"ui_scale")&&!eden_effective_input_is_touch())
        return "Auto sizes the menus for the window.";
    if(eden_settings_kind(si)==KIND_HEADING&&eden_settings_scope(si)==SCOPE_WORLD&&MpWorld::active())
        return "Temporary: this device only. Not shared with the server or saved.";
    return eden_settings_hint(si);
}

extern float SCREEN_WIDTH;
extern float SCREEN_HEIGHT;
extern float P_ASPECT_RATIO;
extern "C" int eden_display_menu_pct(void);   // port/src/seam/DisplayProfile.cpp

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
    m_choice=-1;
    m_choiceFirst=0;
    m_titleY=0;
    m_builtU=0;
    m_railTouch=-1;
    m_panel=m_content=CGRectMake(0,0,0,0);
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
enum { SM_TABS=(int)(sizeof(kTabs)/sizeof(kTabs[0])), SM_TAB_GAMEPLAY=0, SM_TAB_CONTROLS=2, SM_TAB_KEYS=3, SM_TAB_VIDEO=4, SM_TAB_EXPERIMENTS=5, SM_TAB_WORLD=6 };

// SX.1: sub-pages as data. A page has no rail tile: a
// KIND_PAGE row on its parent tab opens it (the row's `options` is the page `id`), the rail keeps the parent
// selected, the title reads "Parent > Page", and the titlebar Back and Escape go up to the parent (any rail
// tile also leaves). Rows land on a page by their `page` field, which is display placement only: the console
// name still comes from `group`, so moving a row onto a page never renames its cvar. `reset` (or NULL) is the
// page's titlebar Defaults action, as the Keys tab has. Views are indexed tabs first, then pages.
struct SMPage { const char* id; const char* title; int parent; const char* shot; void (*reset)(void); };
static const SMPage kPages[]={
    { "controller", "Controller", SM_TAB_CONTROLS, "controls-controller", eden_controller_reset },            // + the button list (buildRows)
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

// The Controller page has a second list under its settings rows: every controller action and its button.
static bool sm_has_buttons(int v){ const SMPage* p=sm_page(v); return p&&std::strcmp(p->id,"controller")==0; }
static const char* sm_pad_button(int pad){
    const char* l=eden_padbind_code_label(eden_padbind_get(pad));
    return *l?l:"None";
}
// What the row must say besides its button: a fixed second one, or the actions that share it.
static std::string sm_pad_hint(int pad){
    const int code=eden_padbind_get(pad), fixed=eden_padbind_fixed(pad);
    if(fixed!=EDEN_PAD_NONE) return std::string("also ")+eden_padbind_code_label(fixed);
    std::string s;
    if(code!=EDEN_PAD_NONE)
        for(int i=0;i<eden_padbind_count();i++)
            if(i!=pad&&eden_padbind_get(i)==code) s+=(s.empty()?"Shared with ":", ")+std::string(eden_padbind_label(i));
    return s;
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
        m_tabRows[t].push_back(i);
    }
    int icons[SM_TABS];
    for(int t=0;t<SM_TABS;t++) icons[t]=kTabs[t].icon;
    m_rail.setTiles(icons,SM_TABS);
    for(int t=0;t<SM_TABS;t++) m_rail.setEnabled(t,t==SM_TAB_KEYS||!m_tabRows[t].empty());
    if(m_tab<0||m_tab>=SM_VIEWS||(m_tab!=SM_TAB_KEYS&&m_tabRows[m_tab].empty())) m_tab=0;
    m_choice=-1;
    m_builtTab=-1;
}

void SettingsMenu::selectTab(int t){
    build();
    if(t<0||t>=SM_VIEWS||(t!=SM_TAB_KEYS&&m_tabRows[t].empty())) return;
    if(t!=m_tab||m_choice>=0){
        cancelCapture();
        m_tab=t;
        m_choice=-1;
        m_rl.setFirst(0);
        if(m_keys) m_keys->list().setFirst(0);
        m_builtTab=-1;
        GLW::Focus::restart(this);
    }
    m_rail.ensureVisible(sm_parent_tab(t));
}

int SettingsMenu::listRow(int si) const{
    for(int k=0;k<(int)m_si.size();k++) if(m_si[k]==si) return k;
    return -1;
}

void SettingsMenu::showChoice(int si){
    m_choice=si;
    m_builtTab=-1;
    layout();
    const int k=m_choiceFirst+(int)lroundf(sm_get(si));
    showAndHighlight(k);
}

// Row k scrolled into view, with a controller's highlight on it.
void SettingsMenu::showAndHighlight(int k){
    m_rl.showRow(k);
    layout();
    CGRect r;
    if(m_rl.rowRect(k,&r)) GLW::Focus::restart(this,&r);
}

// SX.1: titlebar Back / Escape on a radio page or sub-page: up one level, scrolled to the row that opened it.
bool SettingsMenu::upLevel(){
    if(m_choice>=0){
        const int si=m_choice;
        m_choice=-1;
        m_builtTab=-1;
        layout();
        showAndHighlight(listRow(si));
        return true;
    }
    const SMPage* pg=sm_page(m_tab);
    if(!pg) return false;
    cancelCapture();
    const int parent=pg->parent;
    selectTab(parent);
    layout();
    const std::vector<int>& rows=m_tabRows[parent];
    for(int k=0;k<(int)rows.size();k++)
        if(sm_kind(rows[k])==KIND_PAGE&&!std::strcmp(eden_settings_page_target(rows[k]),pg->id)){
            showAndHighlight(listRow(rows[k]));
            break;
        }
    return true;
}

bool SettingsMenu::capturing() const{ return eden_keybind_capture_active()>=0||eden_padbind_capture_active()>=0; }
void SettingsMenu::cancelCapture(){ eden_keybind_capture_cancel(); eden_padbind_capture_cancel(); }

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

// An ordered scale with more stops than a segmented group holds (Render distance, UI scale: the labels are
// sizes) is a notched slider over the option index.
static bool sm_stepped(int si){
    const int n=sm_enum_count(si);
    return n>4&&std::isdigit((unsigned char)sm_enum_label(si,n-1)[0]);
}
// UI.24: up to 4 options that fit beside a title are a segmented group, else a page of radio rows. Judged
// by the labels' length, so a row is the same control on every screen.
static bool sm_segmented(int si){
    const int n=sm_enum_count(si);
    size_t chars=0;
    for(int j=0;j<n;j++) chars+=std::strlen(sm_enum_label(si,j));
    return n<=4&&chars<=30;
}
static int sm_choice(int si){
    const int n=sm_enum_count(si);
    int idx=(int)lroundf(sm_get(si));
    if(idx>=n) idx=n-1;
    return idx<0?0:idx;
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
    if(m_choice>=0){
        const int on=sm_choice(m_choice);
        for(int j=0;j<sm_enum_count(m_choice);j++) m_rl.setOn(m_choiceFirst+j,j==on);
        return;
    }
    char buf[64];
    static const int usePad=eden_settings_index_of("gamepad");
    for(int k=0;k<(int)m_si.size();k++){
        if(m_pad[k]>=0){
            m_rl.setTextLabel(k,sm_pad_button(m_pad[k]));
            m_rl.setGlyph(k,eden_pad_in_use()?GLW::padGlyphOf(eden_padbind_get(m_pad[k])):-1);
            m_rl.setHint(k,sm_pad_hint(m_pad[k]));
            m_rl.setMuted(k,sm_get(usePad)==0.0f);
            continue;
        }
        const int si=m_si[k];
        if(si<0) continue;
        switch(sm_kind(si)){
        case KIND_TOGGLE: m_rl.setOn(k,sm_get(si)!=0.0f); break;
        case KIND_ENUM:{
            const int idx=sm_choice(si);
            if(sm_stepped(si)){
                m_rl.setValue(k,(float)idx);
                const int shown=m_rl.dragging(k)?(int)lroundf(m_rl.row(k).value):idx;
                const int pct=shown==0&&!std::strcmp(eden_settings_key(si),"ui_scale")?eden_display_menu_pct():0;
                if(pct>0) std::snprintf(buf,sizeof(buf),"Auto (%d%%)",pct);   // the size Auto picked for this window
                else std::snprintf(buf,sizeof(buf),"%s",sm_enum_label(si,shown));
                m_rl.setSliderReadout(k,buf);
            }
            else if(sm_segmented(si)) m_rl.setChoice(k,idx);
            else if(m_rl.row(k).detail!=sm_enum_label(si,idx)){
                GLW::RowList::Row r=m_rl.row(k);
                r.detail=sm_enum_label(si,idx);
                m_rl.setRow(k,r);
            }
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

// Every label of the tab, built ONCE on a tab switch (or a menu scale change), never per frame: a label is
// a texture upload per line, and the worst tab (Video) is ~15 rows of title + hint + value. The
// RowList keeps the widgets; syncRows() feeds them.
void SettingsMenu::buildRows(){
    using namespace GLW;
    m_builtTab=m_tab;
    m_builtU=osPt(1);
    char buf[96];
    if(m_choice>=0)        // UI.24
        std::snprintf(buf,sizeof(buf),"%s > %s",kTabs[sm_parent_tab(m_tab)].title,eden_settings_label(m_choice));
    else if(const SMPage* pg=sm_page(m_tab))   // SX.1: "Parent > Page" (ASCII: the UI fonts have no U+203A)
        std::snprintf(buf,sizeof(buf),"%s > %s",kTabs[pg->parent].title,pg->title);
    else
        std::snprintf(buf,sizeof(buf),"%s Settings",kTabs[m_tab].title);
    m_title.set(buf, TXT_TITLE, UITextAlignmentCenter);
    m_back.setLabel("Back");
    m_back.sizeToFit();
    m_defaults.setLabel("Defaults");
    m_defaults.sizeToFit();
    if(m_tab==SM_TAB_KEYS&&m_keys) m_keys->build();
    std::vector<RowList::Row> list;
    m_si.clear();
    m_pad.clear();
    auto add=[&](const RowList::Row& r,int si,int pad=-1){ list.push_back(r); m_si.push_back(si); m_pad.push_back(pad); };
    auto line=[&](const char* text){   // a sentence on its own row
        RowList::Row r;
        r.kind=RowList::PARAGRAPH;
        r.title=text;
        add(r,-1);
    };
    if(m_choice>=0){
        if(*sm_hint(m_choice)) line(sm_hint(m_choice));
        m_choiceFirst=(int)list.size();
        for(int j=0;j<sm_enum_count(m_choice);j++){
            RowList::Row r;
            r.kind=RowList::RADIO;
            r.title=sm_enum_label(m_choice,j);
            add(r,-1);
        }
    }else for(int si:m_tabRows[m_tab]){   // none on Keys: its rows are KeybindsMenu's
        RowList::Row r;
        r.title=eden_settings_label(si);
        r.hint=sm_hint(si);
        r.child=eden_settings_parent(si)>=0;
        switch(sm_kind(si)){
        case KIND_HEADING:
            r.kind=RowList::SECTION;
            r.hint.clear();
            if(!list.empty()) list.back().noRule=true;   // no hairline over a header
            add(r,si);
            if(*sm_hint(si)) line(sm_hint(si));
            continue;
        case KIND_TOGGLE: r.kind=RowList::TOGGLE; break;
        case KIND_ENUM:
            if(sm_stepped(si)){
                r.kind=RowList::SLIDER;
                r.max=(float)(sm_enum_count(si)-1);
                r.notched=true;
                if(!std::strcmp(eden_settings_key(si),"ui_scale")) r.readoutW=80;   // "Auto (150%)"
            }else if(sm_segmented(si)){
                r.kind=RowList::SEGMENT;
                for(int j=0;j<sm_enum_count(si);j++) r.options.push_back(sm_enum_label(si,j));
            }else{
                r.kind=RowList::ITEM;
                r.arrow=true;
            }
            break;
        case KIND_PAGE: r.kind=RowList::ITEM; r.arrow=true; break;   // SX.1
        case KIND_TEXT: case KIND_ACTION:   // ACTION: a button row
            r.kind=RowList::TEXT;
            r.text=sm_kind(si)==KIND_ACTION?"Show":sm_text_label(si);   // UX.10-2
            break;
        default:
            r.kind=RowList::SLIDER;
            r.min=sm_min(si); r.max=sm_max(si); r.step=sm_step(si);
            break;
        }
        add(r,si);
    }
    if(m_choice<0&&sm_has_buttons(m_tab)){
        m_padCapture.set("Press a button (same = clear, Start = cancel)", TXT_BTN_L, UITextAlignmentCenter);
        const char* group="";
        for(int i=0;i<eden_padbind_count();i++){
            RowList::Row r;
            if(std::strcmp(group,eden_padbind_group(i))!=0){
                group=eden_padbind_group(i);
                r.kind=RowList::SECTION;
                r.title=group;
                if(!list.empty()) list.back().noRule=true;
                add(r,-1);
            }
            r=RowList::Row();
            r.kind=RowList::TEXT;
            r.title=eden_padbind_label(i);
            r.hint=sm_pad_hint(i);
            r.text=sm_pad_button(i);
            r.boxW=96;
            add(r,-1,i);
        }
    }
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
    if(m_builtTab!=m_tab||m_builtU!=osPt(1)) buildRows();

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
    if(k<0||k>=(int)m_si.size()) return;
    if(m_choice>=0){
        if(ev==GLW::RowList::EV_CHOICE) sm_set(m_choice,(float)(k-m_choiceFirst));
        return;
    }
    if(m_pad[k]>=0){
        if(ev==GLW::RowList::EV_TEXT) eden_padbind_capture_begin(m_pad[k]);
        return;
    }
    const int si=m_si[k];
    if(si<0) return;
    switch(ev){
    case GLW::RowList::EV_TOGGLE: sm_toggle(si); break;
    case GLW::RowList::EV_SLIDER: sm_set(si,m_rl.row(k).value); break;
    case GLW::RowList::EV_CHOICE: sm_set(si,(float)m_rl.row(k).choice); break;
    case GLW::RowList::EV_TEXT:   editText(k); break;
    case GLW::RowList::EV_ACTIVATE:   // a -> row
        if(sm_kind(si)==KIND_ENUM) showChoice(si);
        else if(sm_kind(si)==KIND_PAGE){   // SX.1
            const int v=sm_page_view(eden_settings_page_target(si));
            if(v>=0) selectTab(v);
        }
        break;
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
    if(sm_kind(m_si[k])==KIND_ACTION){ eden_pad_card_show(); return; }   // the one action row: gamepad_card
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
    if(!s||chosen!=0||s_textRow<0||s_textRow>=(int)s->m_si.size()) return;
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
    rl.update(etime);
    m_rail.update(etime);
    // While a key or button capture is armed the screen is inert: a touch cancels it and does nothing else.
    // Letting the tap that gets you out of "press a key" also act on what is under it would rebind
    // (or Back out of) whatever you happened to hit.
    const bool armed=capturing();
    const SMPage* page=sm_page(m_tab);
    const bool hasDefaults=keysTab||(m_choice<0&&page&&page->reset);   // the titlebar's Defaults action

    // The wheel scrolls the rows (wheel away = earlier rows).
    if(float wheel=eden_ui_take_scroll()) if(!armed) rl.scrollBy(-wheel);

    Input* input=Input::getInput();
    itouch* touches=input->getTouches();

    for(int i=0;i<MAX_TOUCHES;i++){
        if(touches[i].inuse==0&&touches[i].down==M_DOWN){
            touches[i].inuse=usage_id;
            if(armed) continue;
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
            if(armed){ rl.cancelTouches(); cancelCapture(); continue; }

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
            if(hasDefaults&&page&&page->reset&&m_defaults.hit(mx,my)){ page->reset(); m_builtTab=-1; continue; }   // SX.1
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
    cancelCapture();
    build();
    selectTab(0);
    m_rl.setFirst(0);
    m_rail.stop();
    m_rail.ensureVisible(0);
    m_railTouch=-1;
    m_rl.cancelTouches();
    if(m_keys) m_keys->list().cancelTouches();
    m_rail.setHeld(-1);
}

// U.3: Escape (Input_native.cpp, through eden_settings_menu_back). It used to arrive as a tap on the
// HUD's menu button, which this screen claimed as one of its own touches and dropped — the
// "Escape inside in-game Settings is swallowed" bug. Since U.4 Keys is a tab, so Escape is Back on
// every tab. (Escape during a key capture never gets here: the keybind model consumes it.) SX.1: on a
// sub-page it goes up to the parent tab, as the titlebar Back does.
void SettingsMenu::back(){
    if(capturing()){ cancelCapture(); return; }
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

bool SettingsMenu::padRect(int padbind,CGRect* r){
    showTab(sm_page_view("controller"));
    for(int k=0;k<(int)m_pad.size();k++) if(m_pad[k]==padbind){
        m_rl.showRow(k);
        layout();
        return m_rl.controlRect(k,r);
    }
    return false;
}

bool SettingsMenu::showRow(const char* key,CGRect* control){
    build();
    if(!key) return false;
    for(int t=0;t<SM_VIEWS;t++){
        for(int si:m_tabRows[t]){
            if(std::strcmp(eden_settings_key(si),key)!=0) continue;
            selectTab(t);
            m_choice=-1;
            m_builtTab=-1;
            layout();
            const int k=listRow(si);
            m_rl.showRow(k);
            layout();
            if(control&&!m_rl.controlRect(k,control)) *control=CGRectMake(0,0,0,0);
            return true;
        }
    }
    return false;
}

bool SettingsMenu::openChoice(const char* key){
    if(!showRow(key,NULL)) return false;
    for(int si:m_tabRows[m_tab])
        if(!std::strcmp(eden_settings_key(si),key)){
            if(sm_kind(si)!=KIND_ENUM||sm_segmented(si)) return false;
            showChoice(si);
            return true;
        }
    return false;
}

bool SettingsMenu::choiceRect(int opt,CGRect* r){
    if(m_choice<0||opt<0||opt>=sm_enum_count(m_choice)) return false;
    m_rl.showRow(m_choiceFirst+opt);
    layout();
    return m_rl.rowRect(m_choiceFirst+opt,r);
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
        if(const SMPage* pg=sm_page(m_tab)) if(pg->reset&&m_choice<0) m_defaults.render();   // SX.1
        if(eden_padbind_capture_active()>=0) KeybindsMenu::captureBox(m_panel,m_padCapture);
    }

    GLW::end2D();
}
