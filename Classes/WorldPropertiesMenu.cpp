//
//  WorldPropertiesMenu.cpp
//  Eden
//
//  Stage H / H.15: the world list's Properties screen. See WorldPropertiesMenu.h for what it is;
//  the shape (RailFrame panel, IconRail, TwoLineRows in a variable-height ScrollView, the usage_id
//  touch claim) is NewWorldMenu.cpp's, which is the one to compare against.
//

#include "WorldPropertiesMenu.h"
#include "ClassicOptions.h"
#include "FileManager.h"
#include "GLDialog.h"
#include "Graphics.h"
#include "Globals.h"
#include "Input.h"
#include "Lighting.h"          // LM.2: LIGHT_MODE_*
#include "Menu.h"
#include "World.h"
#include "Texture2D.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>

extern float SCREEN_WIDTH;
extern float SCREEN_HEIGHT;

// Row kinds. PHOTO is the World tab's first row (its own drawing, no TwoLineRow); VALUE is a
// read-only row with right-aligned text; the rest are New World's controls.
static const NWOption kLamp[]={ { "Legacy", LIGHT_MODE_LEGACY }, { "New Dawn", LIGHT_MODE_NEWDAWN } };   // LM.2: Lamp light

enum { WPK_PHOTO=0, WPK_TEXT=1, WPK_VALUE=2, WPK_CHOICE=3, WPK_SLIDER=4, WPK_TOGGLE=5, WPK_BUTTON=6 };

static const int usage_id=TOUCH_PROPS;
static const int kNameBytes=48; // New World's name rule (NewWorldMenu.cpp kRows "name")

static WorldPropertiesMenu* s_confirming=NULL;   // the screen a confirm dialog answers to
static WorldPropertiesMenu* s_discarding=NULL;   // the screen whose Discard changes? is up (UX.9)

// ---------------------------------------------------------------------------------------------
// formatting
// ---------------------------------------------------------------------------------------------
static std::string wp_thousands(long long v){
    char b[32];
    std::snprintf(b,sizeof(b),"%lld",v<0?-v:v);
    std::string s=b,out;
    for(size_t i=0;i<s.size();i++){
        if(i&&(s.size()-i)%3==0) out+=',';
        out+=s[i];
    }
    return v<0?"-"+out:out;
}
std::string wp_bytes(unsigned long long n){
    char b[32];
    const double v=(double)n;
    if(v>=1073741824.0) std::snprintf(b,sizeof(b),"%.1f GB",v/1073741824.0);
    else if(v>=1048576.0) std::snprintf(b,sizeof(b),"%.1f MB",v/1048576.0);
    else std::snprintf(b,sizeof(b),"%.0f KB",std::max(1.0,v/1024.0));
    return b;
}
static std::string wp_date(long long t){
    if(t<=0) return "unknown";
    const time_t tt=(time_t)t, now=time(NULL);
    struct tm a, b;
#ifdef _WIN32
    localtime_s(&a,&tt); localtime_s(&b,&now);
#else
    localtime_r(&tt,&a); localtime_r(&now,&b);
#endif
    if(a.tm_year==b.tm_year&&a.tm_yday==b.tm_yday) return "today";
    char s[32];
    strftime(s,sizeof(s),a.tm_year==b.tm_year?"%d %b":"%d %b %Y",&a);
    return s[0]=='0'?std::string(s+1):std::string(s);
}
const char* wp_heightName(int h){ return h>=T_HEIGHT_MAX?"New Dawn 256":"Original 64"; }
std::string wp_typeName(const WorldProps& p){
    if(p.kind!=WP_KIND_EMOD&&p.type==WP_TYPE_CLASSIC) return "Classic";
    if(p.type==WP_TYPE_FLAT) return "Flat";
    if(p.type==WP_TYPE_NORMAL) return "Normal";
    if(p.genSource==WP_GEN_VOID) return "Classic (newer Eden CE)";
    return p.gen.profile==CLASSIC_PROFILE_LEGACY?"Classic (1.x)":"Classic";
}
// A UTF-8 string cut to at most n bytes without splitting a character, "..." when cut.
static std::string wp_clip(const std::string& s,size_t n){
    if(s.size()<=n) return s;
    size_t k=n;
    while(k>0&&((unsigned char)s[k]&0xC0)==0x80) k--;
    return s.substr(0,k)+"...";
}

// ---------------------------------------------------------------------------------------------
WorldPropertiesMenu::WorldPropertiesMenu(){
    m_open=false;
    m_tab=TAB_WORLD;
    m_node=NULL;
    m_lastResult=-2;
    m_nAll=0;
    m_labelsBuilt=false;
    m_builtU=0;
    m_builtTab=-1;
    m_photo=NULL;
    m_photoAspect=1.5f;
    m_photoRect=CGRectMake(0,0,0,0);
    m_photoRowTop=0;
    m_panel=m_content=CGRectMake(0,0,0,0);
    m_titleY=0;
    m_railTouch=-1;
    m_props.kind=WP_KIND_EMOD; m_props.type=WP_TYPE_NORMAL; m_props.genSource=WP_GEN_RECORD;
    std::memset(&m_props.gen,0,sizeof(m_props.gen));
    for(int r=0;r<WP_MAX_ROWS;r++){ m_rows[r].kind=WPK_VALUE; m_rows[r].key=""; m_rows[r].opts=NULL; m_rows[r].nOpts=0; m_rows[r].tab=0; }
    static const int icons[TABS]={ UIICON_INFO, UIICON_MOUNTAIN };
    m_rail.setTiles(icons,TABS);
}

WorldPropertiesMenu::~WorldPropertiesMenu(){
    blurFields();
    delete m_photo;
    if(s_confirming==this) s_confirming=NULL;
    if(s_discarding==this) s_discarding=NULL;
}

int WorldPropertiesMenu::rowOf(const char* key) const{
    if(!key) return -1;
    for(int r=0;r<m_nAll;r++) if(!std::strcmp(m_rows[r].key,key)) return r;
    return -1;
}

void WorldPropertiesMenu::blurFields(){ m_rl.blurFields(); }

const GLW::TextField* WorldPropertiesMenu::nameField() const{
    const int r=rowOf("name");
    return r>=0&&m_rows[r].kind==WPK_TEXT?m_rl.field(r):NULL;
}

// A CHOICE row's selected option; a SLIDER row's detent.
int WorldPropertiesMenu::choiceOf(int r) const{
    return m_rows[r].kind==WPK_SLIDER?(int)(m_rl.row(r).value+0.5f):m_rl.row(r).choice;
}

void WorldPropertiesMenu::addRow(int tab,int kind,const char* key,const char* title,const char* hint,
                                 const char* value,const NWOption* opts,int nOpts){
    if(m_nAll>=WP_MAX_ROWS) return;
    Row& R=m_rows[m_nAll++];
    R.tab=tab; R.kind=kind; R.key=key;
    R.title=title?title:""; R.hint=hint?hint:""; R.value=value?value:"";
    R.opts=opts; R.nOpts=nOpts;
}

// ---------------------------------------------------------------------------------------------
// the rows this world gets (plan §2)
// ---------------------------------------------------------------------------------------------
void WorldPropertiesMenu::buildRows(){
    const WorldProps& p=m_props;
    m_nAll=0;
    char buf[160];

    // ---- World
    addRow(TAB_WORLD,WPK_PHOTO,"photo","","");
    if(p.kind==WP_KIND_ARCHIVE)
        addRow(TAB_WORLD,WPK_VALUE,"name","World name","",
               wp_clip(p.name,28).c_str());
    else
        addRow(TAB_WORLD,WPK_TEXT,"name","World name","");
    if(p.type==WP_TYPE_CLASSIC){
        std::snprintf(buf,sizeof(buf),"%d",p.seed);
        addRow(TAB_WORLD,WPK_VALUE,"seed","Seed","",buf);
    }
    addRow(TAB_WORLD,WPK_VALUE,"height","Height","",wp_heightName(p.height));
    if(p.columns>=0){
        std::string v=wp_thousands(p.columns)+(p.columns==1?" column":" columns");
        addRow(TAB_WORLD,WPK_VALUE,"land","Saved land","",v.c_str());
    }
    if(p.signs>=0){
        std::snprintf(buf,sizeof(buf),"%d",p.signs);
        addRow(TAB_WORLD,WPK_VALUE,"signs","Signs","",buf);
    }
    if(p.goldencubes>=0){
        std::snprintf(buf,sizeof(buf),"%d",p.goldencubes);
        addRow(TAB_WORLD,WPK_VALUE,"cubes","Golden cubes held","",buf);
    }
    {
        std::string v=(p.createdUnix>0?wp_date(p.createdUnix):std::string("unknown"))+" / "+wp_date(p.savedUnix);
        addRow(TAB_WORLD,WPK_VALUE,"dates","Created / Last saved","",v.c_str());
    }
    if(p.badges&FileManager::WB_EXP)   // MB.9: the same two flags as the world list's chips
        addRow(TAB_WORLD,WPK_VALUE,"exp","EXP","","Small blocks");
    if(p.badges&FileManager::WB_MOD)
        addRow(TAB_WORLD,WPK_VALUE,"mod","MOD","","Mod blocks");
    if(!p.convertedFrom.empty()){
        std::snprintf(buf,sizeof(buf),"%s (v%d)",wp_clip(p.convertedFrom,28).c_str(),p.convertedVersion);
        addRow(TAB_WORLD,WPK_VALUE,"converted","Converted from","",buf);
    }
    if(p.kind==WP_KIND_EMOD)
        addRow(TAB_WORLD,WPK_TOGGLE,"locktime","Lock time of day","");
    if(p.kind==WP_KIND_EMOD)
        addRow(TAB_WORLD,WPK_TOGGLE,"lockweather","Lock weather","");
    if(p.kind==WP_KIND_EMOD)
        addRow(TAB_WORLD,WPK_CHOICE,"lamplight","Lamp light","Legacy: small pools, New Dawn: wide, smooth pools","",kLamp,2);
    if(p.originalBytes>0)
        addRow(TAB_WORLD,WPK_VALUE,"original","Original kept","",
               wp_bytes(p.originalBytes).c_str());
    if(p.kind==WP_KIND_EMOD)
        addRow(TAB_WORLD,WPK_BUTTON,"plain","Plain copy","For other Eden tools: no mod or small blocks","Save plain copy...");

    // ---- Terrain
    if(p.kind!=WP_KIND_EMOD){
        addRow(TAB_TERRAIN,WPK_VALUE,"type","Terrain","",wp_typeName(p).c_str());
        return;
    }
    if(p.type==WP_TYPE_FLAT){
        addRow(TAB_TERRAIN,WPK_VALUE,"type","Type","","Flat");
        return;
    }
    if(p.type==WP_TYPE_NORMAL){
        addRow(TAB_TERRAIN,WPK_VALUE,"type","Type","","Normal");
        return;
    }
    if(p.genSource==WP_GEN_VOID){
        addRow(TAB_TERRAIN,WPK_VALUE,"type","Type","","Classic");
        return;
    }
    addRow(TAB_TERRAIN,WPK_VALUE,"lead",wp_typeName(p).c_str(),
           "");
    addRow(TAB_TERRAIN,WPK_SLIDER,"hills","Hilliness","","",kHills,5);
    addRow(TAB_TERRAIN,WPK_CHOICE,"caves","Caves","","",kCaves,3);
    addRow(TAB_TERRAIN,WPK_CHOICE,"trees","Trees","","",kTrees,4);
    addRow(TAB_TERRAIN,WPK_TOGGLE,"flowers","Flowers","");
    addRow(TAB_TERRAIN,WPK_TOGGLE,"clouds","Clouds","");
    addRow(TAB_TERRAIN,WPK_CHOICE,"size","Size","","",kSizes,2);
    // Scale: 256z only (hidden at 64, as New World), and read-only on a 1.x world.
    if(p.height>=T_HEIGHT_MAX){
        if(p.gen.profile==CLASSIC_PROFILE_LEGACY)
            addRow(TAB_TERRAIN,WPK_VALUE,"scale","Scale","",
                   kScales[classic_option_index(kScales,5,p.gen.scale4)].label);
        else
            addRow(TAB_TERRAIN,WPK_SLIDER,"scale","Scale","","",kScales,5);
    }
}

// ---------------------------------------------------------------------------------------------
// open / close
// ---------------------------------------------------------------------------------------------
bool WorldPropertiesMenu::open(WorldNode* node){
    if(!node||node->file_name.empty()) return false;
    FileManager* fm=World::getWorld->fm;
    WorldProps p;
    if(!fm->readWorldProperties(node->file_name,&p)) return false;
    printg("properties: %s read in %.1f ms\n",node->file_name.c_str(),p.openMs);
    m_props=p;
    m_node=node;
    m_fileName=node->file_name;
    m_lastResult=-2;
    buildRows();
    buildList();   // the controls start at the world's values
    loadPhoto();
    m_open=true;
    m_tab=TAB_WORLD;
    m_rl.setFirst(0);
    m_rl.cancelTouches();
    m_railTouch=-1;
    m_labelsBuilt=false;
    layout();
    return true;
}

// The world's last in-game photo: camera mode writes `<world file>.png` beside the world (H.16).
// Sized from its IHDR for the aspect fit, as Get Worlds' preview is.
Texture2D* wp_loadPhoto(const std::string& key,float* aspect){
    const std::string path=World::getWorld->fm->documents+"/"+FileManager::photoPathOf(key);
    FILE* f=fopen(path.c_str(),"rb");
    if(!f) return NULL;
    unsigned char b[24];
    const bool ok=fread(b,1,24,f)==24;
    fclose(f);
    if(!ok||!(b[0]==0x89&&b[1]=='P'&&b[2]=='N'&&b[3]=='G')) return NULL;
    const unsigned w=(b[16]<<24)|(b[17]<<16)|(b[18]<<8)|b[19];
    const unsigned h=(b[20]<<24)|(b[21]<<16)|(b[22]<<8)|b[23];
    if(!w||!h) return NULL;
    Texture2D* t=new Texture2D(path,false);
    if(!t->name){ delete t; return NULL; }
    *aspect=(float)w/(float)h;
    return t;
}

void WorldPropertiesMenu::loadPhoto(){
    delete m_photo;
    m_photoAspect=1.5f;
    m_photo=wp_loadPhoto(m_fileName,&m_photoAspect);
}

void WorldPropertiesMenu::close(){
    blurFields();
    m_open=false;
    delete m_photo;
    m_photo=NULL;
    if(s_confirming==this){ s_confirming=NULL; GLDialog::dismiss(); }
    if(s_discarding==this){ s_discarding=NULL; GLDialog::dismiss(); }
    // As NewWorldMenu::close(): Menu::update returned early for every frame this screen was up.
    Input::getInput()->clearAll();
}

static void wp_discard_cb(int chosen){
    WorldPropertiesMenu* s=s_discarding;
    s_discarding=NULL;
    if(chosen==0&&s&&s->isOpen()) s->close();
}

void WorldPropertiesMenu::back(){
    if(!m_open||GLDialog::active()) return;
    if(!saveEnabled()){ close(); return; }
    blurFields();
    static const char* const kBtn[]={"Discard","Keep editing"};
    s_discarding=this;
    GLDialog::show("Discard changes?",NULL,kBtn,2,wp_discard_cb);
    GLDialog::setDanger(0);
}

void WorldPropertiesMenu::selectTab(int t){
    if(t<0||t>=TABS||t==m_tab) return;
    m_tab=t;
    m_rl.setFirst(0);
    m_builtTab=-1;
}

// ---------------------------------------------------------------------------------------------
// what changed
// ---------------------------------------------------------------------------------------------
std::string WorldPropertiesMenu::trimmedName() const{
    const GLW::TextField* nf=nameField();
    const std::string n=nf?nf->text():std::string();
    const size_t a=n.find_first_not_of(" \t"), b=n.find_last_not_of(" \t");
    return a==std::string::npos?std::string():n.substr(a,b-a+1);
}

bool WorldPropertiesMenu::nameChanged() const{
    if(m_props.kind==WP_KIND_ARCHIVE) return false;
    const std::string n=trimmedName();
    return !n.empty()&&n!=m_props.name;
}

void WorldPropertiesMenu::editedGenerator(ClassicGen* g) const{
    *g=m_props.gen;
    for(int r=0;r<m_nAll;r++){
        const Row& R=m_rows[r];
        if(R.kind==WPK_CHOICE){
            const int v=R.opts[choiceOf(r)].value;
            if(!std::strcmp(R.key,"caves")) g->caves=(unsigned char)v;
            if(!std::strcmp(R.key,"trees")) g->trees=(unsigned char)v;
            if(!std::strcmp(R.key,"size"))  g->size=(unsigned char)v;
        }else if(R.kind==WPK_TOGGLE){
            if(!std::strcmp(R.key,"flowers")) g->flowers=m_rl.row(r).on?1:0;
            if(!std::strcmp(R.key,"clouds"))  g->clouds=m_rl.row(r).on?1:0;
        }else if(R.kind==WPK_SLIDER){
            const unsigned char v=(unsigned char)R.opts[choiceOf(r)].value;
            if(!std::strcmp(R.key,"hills")) g->hilliness=v; else g->scale4=v;
        }
    }
    if(g->caves!=m_props.gen.caves) g->flags&=~1;   // no longer the detected caves
}

bool WorldPropertiesMenu::terrainChanged() const{
    if(m_props.kind!=WP_KIND_EMOD||m_props.type!=WP_TYPE_CLASSIC||m_props.genSource==WP_GEN_VOID) return false;
    ClassicGen g;
    editedGenerator(&g);
    unsigned char a[CLASSIC_RECORD_BYTES],b[CLASSIC_RECORD_BYTES];
    classic_encode_record(m_props.gen,a);
    classic_encode_record(g,b);
    return std::memcmp(a,b,sizeof(a))!=0;
}

bool WorldPropertiesMenu::skyLockChanged() const{
    const int r=rowOf("locktime");
    return r>=0&&m_rl.row(r).on!=m_props.skyLocked;
}

bool WorldPropertiesMenu::weatherLockChanged() const{
    const int r=rowOf("lockweather");
    return r>=0&&m_rl.row(r).on!=m_props.weatherLocked;
}

int WorldPropertiesMenu::editedLampMode() const{
    const int r=rowOf("lamplight");
    return r>=0?kLamp[choiceOf(r)].value:m_props.lampMode;
}

bool WorldPropertiesMenu::lampLightChanged() const{ return editedLampMode()!=m_props.lampMode; }

bool WorldPropertiesMenu::saveEnabled() const{ return m_open&&(nameChanged()||terrainChanged()||skyLockChanged()||weatherLockChanged()||lampLightChanged()); }

// ---------------------------------------------------------------------------------------------
// saving (plan §3)
// ---------------------------------------------------------------------------------------------
void WorldPropertiesMenu::confirmCb(int chosen){
    WorldPropertiesMenu* s=s_confirming;
    s_confirming=NULL;
    if(chosen==0&&s&&s->m_open) s->commit();
}

void WorldPropertiesMenu::plainCb(int chosen){
    WorldPropertiesMenu* s=s_confirming;
    s_confirming=NULL;
    if(chosen==0&&s&&s->m_open) s->savePlain();
}

void WorldPropertiesMenu::askPlainCopy(){
    if(GLDialog::active()) return;
    blurFields();
    static const char* const kOk[]={"OK"};
    if(saveEnabled()){   // the copy is made from the saved world, and closing would drop the edits
        GLDialog::show("Save your changes first",NULL,kOk,1,NULL);
        return;
    }
    static const char* const kButtons[]={"Save copy","Cancel"};
    s_confirming=this;
    GLDialog::show("Save a plain copy?",
                   "This makes a second world in which mod blocks and small blocks are empty space, "
                   "so other Eden tools can read it. This world isn't changed.",
                   kButtons,2,plainCb);
}

void WorldPropertiesMenu::savePlain(){
    std::string why;
    if(World::getWorld->fm->savePlainCopy(m_fileName,&why).empty()){
        static const char* const kOk[]={"OK"};
        GLDialog::show("Couldn't save the plain copy",why.c_str(),kOk,1,NULL);
        return;
    }
    Menu* menu=World::getWorld->menu;
    close();
    m_node=NULL;   // the rescan frees the list's nodes
    if(menu){
        menu->loadWorlds();
        menu->sbar->setStatus("Plain copy saved",2);
    }
}

void WorldPropertiesMenu::save(){
    if(!saveEnabled()) return;
    blurFields();
    if(!terrainChanged()){ commit(); return; }
    static const char* const kButtons[]={"Change terrain","Cancel"};
    s_confirming=this;
    GLDialog::show("Change this world's terrain?",
                   "Land you haven't built on will be regenerated with the new settings, everywhere, including places "
                   "you've already explored. Anything you've built or dug stays exactly as it is, so its edges may show. "
                   "Setting these back later brings the old land back.",
                   kButtons,2,confirmCb);
    GLDialog::setDanger(0);   // UX.4 (P2): regenerates land
}

void WorldPropertiesMenu::commit(){
    FileManager* fm=World::getWorld->fm;
    WorldProps e=m_props;
    const std::string n=trimmedName();
    if(!n.empty()) e.name=n;
    editedGenerator(&e.gen);
    {const int lr=rowOf("locktime"); if(lr>=0) e.skyLocked=m_rl.row(lr).on;}
    {const int wr=rowOf("lockweather"); if(wr>=0) e.weatherLocked=m_rl.row(wr).on;}
    e.lampMode=editedLampMode();   // LM.2
    const int r=fm->applyWorldProperties(m_fileName,e);
    m_lastResult=r;
    if(r<0){
        static const char* const kOk[]={"OK"};
        GLDialog::show("Couldn't save the world's properties","Nothing was changed.",kOk,1,NULL);
        return;
    }
    Menu* menu=World::getWorld->menu;
    if((r&WP_WROTE_NAME)&&m_node){
        m_node->display_name=e.name;
    }
    if(menu) menu->sbar->setStatus("Saved",2);
    close();
}

// ---------------------------------------------------------------------------------------------
// layout
// ---------------------------------------------------------------------------------------------
// The RowList's rows, one per m_rows entry, with the controls at the world's values. Both tabs' rows live in
// the one list (the other tab's are hidden), so a control keeps its edit when the tab changes.
void WorldPropertiesMenu::buildList(){
    const WorldProps& p=m_props;
    const ClassicGen& g=p.gen;
    std::vector<GLW::RowList::Row> rows;
    for(int r=0;r<m_nAll;r++){
        const Row& R=m_rows[r];
        GLW::RowList::Row row;
        row.title=R.title;
        row.hint=R.hint;
        switch(R.kind){
        case WPK_PHOTO:   // its own drawing, in a row 110u of picture and 8u above and below
            row.kind=GLW::RowList::CUSTOM;
            row.fixedH=110+2*8;
            break;
        case WPK_TEXT:
            row.kind=GLW::RowList::FIELD;
            row.maxBytes=kNameBytes;
            row.worldName=true;   // FT.3
            row.text=p.name;      // the field holds the name; blank (cleared) keeps it, so the placeholder shows it too
            row.placeholder=p.name;
            break;
        case WPK_VALUE:
            row.kind=GLW::RowList::VALUE;
            row.value_text=R.value;
            break;
        case WPK_CHOICE: {
            row.kind=GLW::RowList::SEGMENT;
            for(int j=0;j<R.nOpts;j++) row.options.push_back(R.opts[j].label);
            int c=0;
            if(!std::strcmp(R.key,"lamplight")) c=classic_option_index(kLamp,2,p.lampMode);
            if(!std::strcmp(R.key,"caves")) c=classic_option_index(kCaves,3,g.caves);
            if(!std::strcmp(R.key,"trees")) c=classic_option_index(kTrees,4,g.trees);
            if(!std::strcmp(R.key,"size"))  c=classic_option_index(kSizes,2,g.size);
            row.choice=c;
            break;
        }
        case WPK_BUTTON:
            row.kind=GLW::RowList::BUTTON;
            row.text=R.value;
            break;
        case WPK_SLIDER:
            row.kind=GLW::RowList::SLIDER;
            row.min=0; row.max=(float)(R.nOpts-1); row.step=1;
            row.value=(float)(!std::strcmp(R.key,"hills")?classic_option_index(kHills,5,g.hilliness):classic_option_index(kScales,5,g.scale4));
            row.notched=true; row.readoutW=72;
            break;
        default:   // WPK_TOGGLE
            row.kind=GLW::RowList::TOGGLE;
            if(!std::strcmp(R.key,"flowers")) row.on=g.flowers!=0;
            if(!std::strcmp(R.key,"clouds"))  row.on=g.clouds!=0;
            if(!std::strcmp(R.key,"locktime")) row.on=p.skyLocked;
            if(!std::strcmp(R.key,"lockweather")) row.on=p.weatherLocked;
            break;
        }
        rows.push_back(row);
    }
    m_rl.setRows(rows);
}

void WorldPropertiesMenu::buildLabels(){
    using namespace GLW;
    m_labelsBuilt=true;
    m_builtU=osPt(1);
    m_builtTab=m_tab;
    const std::string t=wp_clip(m_props.name,24)+" Properties";
    m_title.set(t.c_str(),TXT_TITLE, UITextAlignmentCenter);
    m_back.setLabel("Back");
    m_back.sizeToFit();
    m_save.setLabel("Save");
    m_save.setTone(GLW::Button::TONE_POSITIVE);
    m_save.sizeToFit();
    // The photo row's text: the name, then height, type and file size.
    m_photoName.set(wp_clip(m_props.name,28).c_str(),TXT_TITLE, UITextAlignmentLeft);
    m_photoLine[0].set(wp_heightName(m_props.height),TXT_BODY, UITextAlignmentLeft);
    m_photoLine[1].set(wp_typeName(m_props).c_str(),TXT_BODY, UITextAlignmentLeft);
    m_photoLine[2].set(wp_bytes(m_props.fileBytes).c_str(),TXT_BODY, UITextAlignmentLeft);
    m_noPhoto.set("No picture yet. Take one in camera mode.",TXT_BODY, UITextAlignmentCenter,osPt(150));
}

void WorldPropertiesMenu::layout(){
    using namespace GLW;
    if(!m_labelsBuilt||m_builtTab!=m_tab||m_builtU!=osPt(1)) buildLabels();
    const RailFrame f=railFrame();
    m_panel=f.panel;
    const CGRect& T=f.titlebar;
    m_back.setRect(f.barButton(T.origin.x));
    titlebarHit(m_back);
    m_save.setRect(f.barButton(T.origin.x+T.size.width-m_save.fitWidth()));
    titlebarHit(m_save);
    m_save.setEnabled(saveEnabled());
    m_titleY=f.titleY(m_title);
    m_rail.setRect(f.rail);
    m_rail.setSelected(m_tab);
    m_content=f.content;
    for(int r=0;r<m_nAll;r++){
        m_rl.setHidden(r,m_rows[r].tab!=m_tab);
        if(m_rows[r].kind==WPK_SLIDER) m_rl.setSliderReadout(r,m_rows[r].opts[choiceOf(r)].label);
    }
    m_rl.setKeepVisible(m_panel);
    m_rl.layout(m_content,f.bar);

    // The photo at the fixed 3:2 frame (H.16's aspect), full row height, at the row's left.
    m_photoRect=CGRectMake(0,0,0,0);
    const float photoH=osPt(110), photoPad=osPt(8);
    for(int r=0;r<m_nAll;r++){
        CGRect rr;
        if(m_rows[r].kind!=WPK_PHOTO||!m_rl.rowRect(r,&rr)) continue;
        m_photoRowTop=rr.origin.y+rr.size.height;
        m_photoRect=CGRectMake(m_content.origin.x+osPt(12),m_photoRowTop-photoPad-photoH,photoH*1.5f,photoH);
    }
}

// ---------------------------------------------------------------------------------------------
// input (NewWorldMenu::update's shape)
// ---------------------------------------------------------------------------------------------
void WorldPropertiesMenu::update(float etime){
    if(!m_open) return;
    m_rail.update(etime);
    layout();
    using namespace GLW;

    // Return in the name field is Save (when there is something to save). Escape only leaves it.
    m_rl.update(etime);
    {
        int k; RowList::Event ev;
        while(m_rl.takeChange(&k,&ev)){
            if(ev==RowList::EV_COMMIT){ save(); return; }
            if(ev==RowList::EV_ACTIVATE&&k==rowOf("plain")){ askPlainCopy(); return; }
        }
    }
    if(float wheel=eden_ui_take_scroll()) m_rl.scrollBy(-wheel);

    Input* input=Input::getInput();
    itouch* touches=input->getTouches();
    for(int i=0;i<MAX_TOUCHES;i++){
        if(touches[i].inuse==0&&touches[i].down==M_DOWN){
            touches[i].inuse=usage_id;
            const float mx=touches[i].mx, my=touches[i].my;
            m_back.setPressed(m_back.hit(mx,my));
            m_save.setPressed(m_save.enabled()&&m_save.hit(mx,my));
            if(m_rail.hitRail(mx,my)&&m_railTouch<0){
                m_railTouch=i;
                m_rail.setHeld(m_rail.hit(mx,my));
                m_rail.beginDrag(my);
                continue;
            }
            m_rl.touchDown(i,mx,my);
        }
        if(touches[i].inuse==usage_id&&touches[i].down==M_DOWN){
            const float mx=touches[i].mx, my=touches[i].my;
            m_rl.touchHeld(i,mx,my);
            if(i==m_railTouch&&m_rail.dragTo(my)) m_rail.setHeld(-1);
        }
        if(touches[i].inuse==usage_id&&touches[i].down==M_RELEASE){
            const float mx=touches[i].mx, my=touches[i].my;
            touches[i].inuse=0;
            touches[i].down=M_NONE;
            const bool backHit=m_back.pressed()&&m_back.hit(mx,my);
            const bool saveHit=m_save.pressed()&&m_save.hit(mx,my);
            m_back.setPressed(false);
            m_save.setPressed(false);
            // Every release goes to the list: a tap on the name row focuses its field (on touch anywhere on the
            // row), any other release leaves it, as New World does.
            m_rl.touchUp(i,mx,my);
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
            if(backHit){ back(); return; }
            if(saveHit){ save(); return; }
        }
    }
}

// ---------------------------------------------------------------------------------------------
// render
// ---------------------------------------------------------------------------------------------
void WorldPropertiesMenu::render(){
    if(!m_open) return;
    layout();

    GLW::begin2D();

    using namespace GLW;
    Focus::screen(this, &m_save);   // UX.7
    Focus::hint(Focus::PAD_X, "Save", &m_save);
    fill(CGRectMake(0, 0, SCREEN_WIDTH, SCREEN_HEIGHT), kScrim);
    bevel(m_panel, BEVEL_WINDOW);
    m_back.render();
    m_save.render();
    m_title.drawCentered(m_panel.origin.x+m_panel.size.width*0.5f, m_titleY, kText);
    m_rail.render();

    m_rl.render();
    if(m_photoRect.size.width>0){
        const CGRect& P=m_photoRect;
        clipTo(m_rl.contentRect());
        bevel(P,BEVEL_SUNKEN);
        const float in=osPt(3);
        const CGRect I=CGRectMake(P.origin.x+in,P.origin.y+in,P.size.width-2*in,P.size.height-2*in);
        if(m_photo){
            // Aspect-fit inside the frame (a photo at H.16's 3:2 fills it exactly).
            float w=I.size.width, h=w/m_photoAspect;
            if(h>I.size.height){ h=I.size.height; w=h*m_photoAspect; }
            fill(I,kBlack);
            Pen::textured(true);
            Pen::color(1,1,1,1);
            m_photo->drawInRect(CGRectMake(I.origin.x+(I.size.width-w)*0.5f,I.origin.y+(I.size.height-h)*0.5f,w,h));
        }else{
            fill(I,kKeyline);
            m_noPhoto.drawCentered(I.origin.x+I.size.width*0.5f,I.origin.y+(I.size.height+m_noPhoto.height())*0.5f,kWhite);
        }
        float x=P.origin.x+P.size.width+osPt(14), y=P.origin.y+P.size.height;
        m_photoName.draw(x,y,kText);
        y-=m_photoName.height()+osPt(4);
        for(int i=0;i<3;i++){ m_photoLine[i].draw(x,y,kTextSecondary); y-=m_photoLine[i].height()+osPt(2); }
        clipOff();
    }

    GLW::end2D();
}

// ---------------------------------------------------------------------------------------------
// harness surface
// ---------------------------------------------------------------------------------------------
CGRect WorldPropertiesMenu::controlRect(const char* which){
    layout();
    if(!which) return CGRectMake(0,0,0,0);
    if(!std::strcmp(which,"back")) return m_back.rect();
    if(!std::strcmp(which,"save")) return m_save.rect();
    if(!std::strcmp(which,"photo")) return m_photoRect;
    CGRect r=CGRectMake(0,0,0,0);
    if(!std::strcmp(which,"plain")&&reveal(rowOf("plain"))) m_rl.controlRect(rowOf("plain"),&r);
    if(!std::strcmp(which,"name")&&rowVisible("name")&&m_rows[rowOf("name")].kind==WPK_TEXT) m_rl.controlRect(rowOf("name"),&r);
    return r;
}

CGRect WorldPropertiesMenu::tabRect(int t){ layout(); return m_rail.tileRect(t); }
void WorldPropertiesMenu::showTab(int t){ selectTab(t); layout(); }

bool WorldPropertiesMenu::rowVisible(const char* key) const{
    const int r=rowOf(key);
    return r>=0&&m_rows[r].tab==m_tab;
}

bool WorldPropertiesMenu::rowEditable(const char* key) const{
    const int r=rowOf(key);
    return r>=0&&m_rows[r].kind!=WPK_VALUE&&m_rows[r].kind!=WPK_PHOTO;
}

// Scrolls row r into view (the harness taps what it can see); false when r is not in this tab.
bool WorldPropertiesMenu::reveal(int r){
    layout();
    if(r<0||m_rows[r].tab!=m_tab) return false;
    m_rl.showRow(r);
    layout();
    return true;
}

bool WorldPropertiesMenu::choiceRect(const char* key,int option,CGRect* rect){
    const int r=rowOf(key);
    if(r<0||m_rows[r].kind!=WPK_CHOICE||option<0||option>=m_rows[r].nOpts) return false;
    if(!reveal(r)) return false;
    CGRect c;
    if(!m_rl.optionRect(r,option,&c)) return false;
    if(rect) *rect=c;
    return true;
}

int WorldPropertiesMenu::choice(const char* key) const{
    const int r=rowOf(key);
    return (r>=0&&m_rows[r].kind==WPK_CHOICE)?m_rows[r].opts[choiceOf(r)].value:-1;
}

bool WorldPropertiesMenu::toggleRect(const char* key,CGRect* rect){
    const int r=rowOf(key);
    if(r<0||m_rows[r].kind!=WPK_TOGGLE||!reveal(r)) return false;
    CGRect c;
    if(!m_rl.controlRect(r,&c)) return false;
    if(rect) *rect=c;
    return true;
}

bool WorldPropertiesMenu::toggle(const char* key) const{
    const int r=rowOf(key);
    return r>=0&&m_rows[r].kind==WPK_TOGGLE&&m_rl.row(r).on;
}

bool WorldPropertiesMenu::sliderRect(const char* key,CGRect* rect){
    const int r=rowOf(key);
    if(r<0||m_rows[r].kind!=WPK_SLIDER||!reveal(r)) return false;
    CGRect c;
    if(!m_rl.controlRect(r,&c)) return false;
    if(rect) *rect=c;
    return true;
}

const char* WorldPropertiesMenu::value(const char* key) const{
    const int r=rowOf(key);
    return r>=0?m_rows[r].value.c_str():"";
}

const char* WorldPropertiesMenu::text(const char* key) const{
    const GLW::TextField* nf=(key&&!std::strcmp(key,"name"))?nameField():NULL;
    return nf?nf->text().c_str():"";
}

bool WorldPropertiesMenu::focused(const char* key) const{
    const GLW::TextField* nf=(key&&!std::strcmp(key,"name"))?nameField():NULL;
    return nf&&nf->focused();
}
