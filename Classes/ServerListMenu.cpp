//
//  ServerListMenu.cpp
//  Eden
//
//  MP.6: see ServerListMenu.h. The list is a GLW::ScrollView of uniform two-line rows
//  drawn here (the kit's ListRow is one line); the claim protocol and the MenuFrame panel are the
//  other kit screens'. Every label is rebuilt only when the text it shows changes.
//
#include "ServerListMenu.h"
#include "ServerFormMenu.h"
#include "GLDialog.h"
#include "Graphics.h"
#include "Globals.h"
#include "Input.h"
#include "Menu.h"
#include "World.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>

extern float SCREEN_WIDTH;
extern float SCREEN_HEIGHT;

static const int usage_id=TOUCH_SERVERLIST;
// A row's -> button is hit from this far left of its art to the row's end.
static float osPtInfoPad(){ return GLW::touchFloor()>0.0f?GLW::osPt(10):0.0f; }
static ServerListMenu* s_self=NULL;   // the dialog callbacks' way back (one list exists)

// The selection tint of GLW::ListRow.
static const GLW::Color kSelTint={ 0xe4/255.0f, 0xf7/255.0f, 0xbd/255.0f, 1.0f };

ServerListMenu::ServerListMenu(){
    s_self=this;
    m_open=false;
    m_form=new ServerFormMenu(this);
    m_sel=-1;
    m_pending=0;
    m_tab=TAB_CUSTOM; m_mmPending=0; m_tabHeld=-1; m_mmOn=false;
    m_built=false;
    m_builtU=0;
    m_titleY=0;
    m_rowH=30;
    m_phase=0;
    m_hasName=-1;
    m_listTouch=m_barTouch=m_downRow=-1;
    m_downInfo=false;
    m_infoFocus=0;
    m_connecting=m_debugConn=false;
    m_lockLearnt=false;
    m_cN=0;
    std::memset(&m_js,0,sizeof(m_js));
    m_panel=m_list=m_cPanel=CGRectMake(0,0,0,0);
    for(int k=0;k<SL_MAX_VISIBLE;k++) m_rowUi[k].rect=m_rowUi[k].info=CGRectMake(0,0,0,0);
    m_join_.row=-1;
    m_join_.port=0;
    m_join_.remember=false;
}

ServerListMenu::~ServerListMenu(){ delete m_form; }

void ServerListMenu::open(){
    m_open=true;
    eden_mp_servers_load();
    eden_mp_matchmakers_reload();
    m_mmOn=eden_mp_matchmaker_count()>0;
    // Saved servers first; else the busiest listed ones.
    m_tab=!m_mmOn||eden_mp_servers_count()>0?TAB_CUSTOM:TAB_SUGGESTED;
    if(m_tab!=TAB_CUSTOM) eden_mp_matchmakers_fetch();
    m_tabHeld=-1;
    m_sel=count()>0?0:-1;
    m_scroll.setFirst(0);
    m_listTouch=m_barTouch=m_downRow=-1;
    for(int k=0;k<SL_MAX_VISIBLE;k++) m_rowUi[k].key.clear();
    eden_mp_servers_refresh(-1);   // list plan §4: every row on open, no polling after
    // Back from a session, or from a failed join: on that server.
    if(m_tab==TAB_CUSTOM&&!m_join_.host.empty()) select(eden_mp_servers_find(m_join_.host.c_str(),m_join_.port,-1));
}

void ServerListMenu::close(){
    if(m_form->isOpen()) m_form->close(ServerFormMenu::OUT_BACK);
    m_open=false;
    Input::getInput()->clearAll();
}

bool ServerListMenu::back(){
    if(!m_open) return false;
    if(m_form->isOpen()) return m_form->back();
    if(m_connecting){
        if(m_js.stage<EDEN_MP_JOIN_LOADING){ eden_mp_join_cancel(); m_connecting=m_debugConn=false; }
        return true;
    }
    close();
    if(World::getWorld&&World::getWorld->menu) World::getWorld->menu->showHome(true);   // UI plan §1
    return true;
}

// The listed rows come sorted, most players first.
int ServerListMenu::suggestedCount() const{
    const int n=eden_mp_matchmaker_rows();
    int busy=0;
    EdenMpServerRow r;
    while(busy<n&&busy<10&&eden_mp_matchmaker_get(busy,&r)&&r.players>0) busy++;
    return busy>0?busy:std::min(n,10);
}

int ServerListMenu::count() const{
    if(m_tab==TAB_CUSTOM) return eden_mp_servers_count();
    return m_tab==TAB_SUGGESTED?suggestedCount():eden_mp_matchmaker_rows();
}

// Leaving Custom asks every matchmaker again (no polling after); Suggested and Show all share the answer.
void ServerListMenu::showTab(int t){
    if(t<TAB_SUGGESTED||t>TAB_CUSTOM||(t!=TAB_CUSTOM&&!m_mmOn)||t==m_tab) return;
    const bool fetch=m_tab==TAB_CUSTOM;
    m_tab=t;
    m_scroll.setFirst(0);
    m_listTouch=m_barTouch=m_downRow=-1;
    for(int k=0;k<SL_MAX_VISIBLE;k++) m_rowUi[k].key.clear();
    if(fetch) eden_mp_matchmakers_fetch();
    m_sel=count()>0?0:-1;
}

void ServerListMenu::select(int i){
    if(i<0||i>=count()) return;
    layout();                     // the rows may have grown since the last one
    m_sel=i;
    m_scroll.ensureVisible(i);
}

std::string ServerListMenu::displayName(const EdenMpServerRow& r) const{
    if(r.label[0]) return r.label;
    if(r.name[0]) return r.name;
    char b[300];
    std::snprintf(b,sizeof(b),"%s:%d",r.host,r.port);
    return b;
}

// ---------------------------------------------------------------------------------------------
// layout
// ---------------------------------------------------------------------------------------------
// Builds `l` from `text`, shortened with "..." until it fits `maxW` (labels do not clip).
static void sl_fit(GLW::Label& l,const std::string& text,GLW::Txt style,float maxW){
    l.set(text.c_str(),style,UITextAlignmentLeft);
    if(l.width()<=maxW||text.empty()) return;
    size_t n=(size_t)(text.size()*maxW/std::max(1.0f,l.width()));
    for(int tries=0;tries<6&&n>0;tries++){
        while(n>0&&((unsigned char)text[n]&0xC0)==0x80) n--;
        l.set((text.substr(0,n)+"...").c_str(),style,UITextAlignmentLeft);
        if(l.width()<=maxW) return;
        n=n>4?n-4:0;
    }
}

static const char* sl_statusWord(int st){
    switch(st){
        case EDEN_MP_ST_BASIC: return "Online, no details";
        case EDEN_MP_ST_FULL: return "Server full";
        case EDEN_MP_ST_NOT_RUNNING: return "Not running";
        case EDEN_MP_ST_NO_ANSWER: return "No answer";
        case EDEN_MP_ST_UNKNOWN_HOST: return "Unknown host";
        default: return "";
    }
}

static std::string sl_players(const EdenMpServerRow& r){
    char b[32]="";
    if(r.players>=0&&r.max>=0) std::snprintf(b,sizeof(b),"%d/%d players",r.players,r.max);
    else if(r.players>=0) std::snprintf(b,sizeof(b),"%d player%s",r.players,r.players==1?"":"s");
    else if(r.status==EDEN_MP_ST_FULL&&r.max>0) std::snprintf(b,sizeof(b),"%d/%d players",r.max,r.max);
    return b;
}

// The second line: players - ping - message, each when known.
static std::string sl_detail(const EdenMpServerRow& r,bool listed){
    std::string out;
    auto add=[&](const std::string& part){ if(part.empty()) return; if(!out.empty()) out+="  -  "; out+=part; };
    add(sl_players(r));
    if(!listed){
        char ms[16];
        if(r.status==EDEN_MP_ST_PROBING) add("Checking...");
        else if(r.pingMs>=0){ std::snprintf(ms,sizeof(ms),"%d ms",r.pingMs); add(ms); }
        if(r.status==EDEN_MP_ST_ONLINE||r.status==EDEN_MP_ST_CACHED||r.status==EDEN_MP_ST_PROBING){
            if(r.usesMods) add("Uses mods");
            add(r.motd);
        }else add(sl_statusWord(r.status));
    }
    if(out.empty()){
        char hp[300];
        std::snprintf(hp,sizeof(hp),"%s:%d",r.host,r.port);
        out=hp;
    }
    return out;
}

void ServerListMenu::buildRow(int index){
    using namespace GLW;
    RowUi& ui=m_rowUi[index%SL_MAX_VISIBLE];
    const EdenMpServerRow& r=m_rows[index];
    const std::string title=displayName(r), sub=sl_detail(r,m_tab!=TAB_CUSTOM);
    char key[1024];
    std::snprintf(key,sizeof(key),"%s|%s|%.3f|%.1f",title.c_str(),sub.c_str(),osPt(1),ui.rect.size.width);
    if(ui.key==key) return;
    ui.key=key;
    // Up to the lock's slot, which every row keeps.
    const float textW=ui.info.origin.x-ui.rect.origin.x-osPt(8)-osPt(18)-osPt(8)-osPt(8);
    sl_fit(ui.title,title,TXT_ROW,textW);
    sl_fit(ui.sub,sub,TXT_BODY,textW);
}

void ServerListMenu::layout(){
    using namespace GLW;
    if(!m_built||m_builtU!=osPt(1)*1000.0f+tok(TOK_BAR)){
        m_built=true;
        m_builtU=osPt(1)*1000.0f+tok(TOK_BAR);
        m_title.set("Multiplayer",TXT_TITLE, UITextAlignmentCenter);
        m_back.setLabel("Back"); m_back.sizeToFit();
        m_add.setIcon(UIICON_PLUS);
        m_refresh.setIcon(UIICON_ROTATE_CW);
        m_join.setLabel("Join"); m_join.setTone(GLW::Button::TONE_POSITIVE); m_join.sizeToFit();
        m_emptyAdd.setLabel("+ Add server"); m_emptyAdd.sizeToFit();
        m_empty.set("No servers yet. Add one by its address.",TXT_BODY, UITextAlignmentCenter);
        m_cancel.setLabel("Cancel",TXT_BTN_L); m_cancel.setTone(GLW::Button::TONE_CANCEL);
        static const char* const kTabs[]={"Suggested","Show all","Custom"};
        m_tabs.setTabs(kTabs,3);
        m_hasName=-1;
        for(int k=0;k<SL_MAX_VISIBLE;k++) m_rowUi[k].key.clear();
    }
    char nm[32];
    const int hasName=eden_mp_profile_name(nm,sizeof(nm))?1:0;
    if(hasName!=m_hasName){ m_hasName=hasName; m_profile.setLabel(hasName?"Username":"Set username"); m_profile.sizeToFit(); }

    // The rows' data (cheap: plain structs).
    m_mmOn=eden_mp_matchmaker_count()>0;
    if(!m_mmOn) m_tab=TAB_CUSTOM;
    const int n=count();
    m_rows.resize(n);
    for(int i=0;i<n;i++){
        if(m_tab==TAB_CUSTOM) eden_mp_servers_get(i,&m_rows[i]);
        else eden_mp_matchmaker_get(i,&m_rows[i]);
    }
    if(m_sel>=n) m_sel=n-1;
    if(m_sel<0&&n>0) m_sel=0;

    const MenuFrame f=menuFrame();
    m_panel=f.panel;
    const CGRect& T=f.titlebar;
    // + and refresh are square with a mouse, a floor wide on touch: neighbours' 44 pt hit boxes must not meet.
    const float gap=osPt(6), bh=f.barBtnH, iw=std::max(bh,touchFloor());
    m_back.setRect(f.barButton(T.origin.x));
    m_profile.setRect(f.barButton(m_back.rect().origin.x+m_back.rect().size.width+gap));
    // From the right: the tabs, refresh, +, Join.
    float x=T.origin.x+T.size.width;
    if(m_mmOn){
        const float left=m_profile.rect().origin.x+m_profile.rect().size.width;
        const float taken=m_join.fitWidth()+2.0f*iw+4.0f*gap;
        const float w=std::max(0.0f,std::min((float)osPt(240),(float)(x-left-taken)));
        x-=w;
        m_tabs.setRect(CGRectMake(x,T.origin.y+(T.size.height-bh)*0.5f,w,bh));
        titlebarHit(m_tabs);
        m_tabs.setSelected(m_tab);
        m_tabs.setHeld(m_tabHeld);
        x-=gap;
    }
    x-=iw;
    m_refresh.setRect(f.barButton(x,iw));
    x-=gap+iw;
    m_add.setRect(f.barButton(x,iw));
    x-=gap+m_join.fitWidth();
    m_join.setRect(f.barButton(x));
    { std::vector<GLW::Button*> hb; hb.push_back(&m_back); hb.push_back(&m_profile); hb.push_back(&m_join); hb.push_back(&m_add); hb.push_back(&m_refresh); spreadHits(hb); }
    m_titleY=f.titleY(m_title);

    m_list=f.body;
    m_rowH=tok(TOK_ROW);
    const float listTop=m_list.origin.y+m_list.size.height;
    m_list.size.height=std::min((float)m_list.size.height,(SL_MAX_VISIBLE-2)*m_rowH);
    m_list.origin.y=listTop-m_list.size.height;
    const float barW=barColumn(18);
    m_scroll.setRows(n,m_rowH,m_list.size.height);
    m_scroll.setBarRect(CGRectMake(m_list.origin.x+m_list.size.width-barW,m_list.origin.y,barW,m_list.size.height));
    for(int i=m_scroll.shownFrom();i<m_scroll.shownTo();i++){
        RowUi& ui=m_rowUi[i%SL_MAX_VISIBLE];
        ui.rect=CGRectMake(m_list.origin.x,listTop-m_scroll.rowOffset(i)-m_rowH,
                           m_list.size.width-barW-barColumn(4),m_rowH);
        const float a=tok(TOK_BTN);
        ui.info=CGRectMake(ui.rect.origin.x+ui.rect.size.width-osPt(4)-a,ui.rect.origin.y+(m_rowH-a)*0.5f,a,a);
        buildRow(i);
    }

    const bool hasSel=m_sel>=0&&m_sel<n;
    m_add.setEnabled(eden_mp_servers_count()<eden_mp_servers_cap());
    m_refresh.setEnabled(m_tab==TAB_CUSTOM?(n>0&&m_pending==0):m_mmPending==0);
    m_join.setEnabled(hasSel&&m_rows[m_sel].status!=EDEN_MP_ST_UNKNOWN_HOST);   // no name yet: Join asks for it
    m_emptyAdd.setRect(CGRectMake(m_list.origin.x+(m_list.size.width-m_emptyAdd.fitWidth())*0.5f,
                                  m_list.origin.y+m_list.size.height*0.5f-tok(TOK_BTN)-osPt(6),0,tok(TOK_BTN)));
    { std::vector<GLW::Button*> hb; hb.push_back(&m_emptyAdd); spreadHits(hb); }

    // The Connecting window: an alert, centred in the safe rect, its height set in render.
    const CGRect safe=menuRect();
    const float cw=std::min(osPt(276),(float)safe.size.width-osPt(6)*2.0f);
    m_cPanel.size.width=cw;
    m_cPanel.origin.x=safe.origin.x+(safe.size.width-cw)*0.5f;
}

void ServerListMenu::openDetails(int i){
    if(i<0||i>=(int)m_rows.size()) return;
    m_sel=i;
    if(m_tab==TAB_CUSTOM){ m_form->openEdit(i); return; }
    // A listed server that is already saved opens as saved.
    const int saved=eden_mp_servers_find(m_rows[i].host,m_rows[i].port,-1);
    if(saved>=0) m_form->openEdit(saved);
    else m_form->openPublic(i);
}

// ---------------------------------------------------------------------------------------------
// the join
// ---------------------------------------------------------------------------------------------
void ServerListMenu::join(int row){
    if(row<0||row>=(int)m_rows.size()||m_connecting) return;
    const EdenMpServerRow& r=m_rows[row];
    if(r.status==EDEN_MP_ST_UNKNOWN_HOST) return;
    if(r.usesMods){   // K.3-6 (plan M8): a session loads no packs yet, so a modded server cannot be joined
        static const char* const kOk[]={"OK"};
        GLDialog::show(("Can't join "+displayName(r)).c_str(),"This server uses mods, which don't work in multiplayer yet.",kOk,1,NULL);
        return;
    }
    Pending p;
    p.row=row;
    p.host=r.host;
    p.port=r.port;
    p.label=displayName(r);
    p.locked=r.locked;
    // MP.8: a listed server is a direct connect (Save adds it to the list), unless it is saved already.
    p.row=m_tab==TAB_CUSTOM?row:eden_mp_servers_find(r.host,r.port,-1);
    p.remember=false;
    if(p.row>=0){
        char pw[80];
        p.remember=eden_mp_servers_password(p.row,pw,sizeof(pw))!=0;
        p.password=pw;
    }
    m_join_=p;
    continueJoin();
}

void ServerListMenu::continueJoin(){
    char nm[32];
    if(!eden_mp_profile_name(nm,sizeof(nm))){ m_form->openProfile(true); return; }   // UI plan §4: the first Join
    if(m_join_.locked==1&&m_join_.password.empty()){
        promptPassword("Enter the server password to join.");   // known locked, nothing saved: ask before connecting (§5)
        return;
    }
    startJoin(m_join_);
}

void ServerListMenu::startJoin(const Pending& p){
    char nm[32];
    eden_mp_profile_name(nm,sizeof(nm));
    m_join_=p;
    if(!eden_mp_join(p.host.c_str(),p.port,nm,eden_mp_profile_character(),p.password.c_str())) return;
    m_connecting=true;
    m_debugConn=false;
    m_lockLearnt=false;
    eden_mp_join_state(&m_js);
}

void ServerListMenu::promptPassword(const char* body){
    char title[128];
    std::snprintf(title,sizeof(title),"%s is locked",m_join_.label.c_str());
    static const char* const kSaved[]={"Join","Join and remember","Cancel"};
    static const char* const kDirect[]={"Join","Cancel"};
    const bool saved=m_join_.row>=0;
    GLDialog::prompt(title,body,"",64,
                     saved?kSaved:kDirect,saved?3:2,passwordCb);
    GLDialog::setPromptSecure(true);
}

void ServerListMenu::passwordCb(int chosen,const char* text){
    ServerListMenu* s=s_self;
    if(!s) return;
    const bool saved=s->m_join_.row>=0;
    if(chosen==(saved?2:1)) return;   // Cancel / Escape
    if(!text||!*text){ s->promptPassword("Type a password first."); return; }
    if(std::strchr(text,':')){ s->promptPassword("A password cannot hold a : character."); return; }
    s->m_join_.password=text;
    if(saved&&chosen==1){   // Join and remember: overwrites a saved one that failed (§5)
        EdenMpServerRow r;
        if(!eden_mp_servers_get(s->m_join_.row,&r)) return;
        eden_mp_servers_update(s->m_join_.row,r.label,r.host,r.port,text);
        eden_mp_servers_save();
        s->m_join_.remember=true;
    }
    s->startJoin(s->m_join_);
}

// UI plan §7: one dialog per failure. The button set depends on the cause.
static int s_errKind=0;   // 0 Retry·Edit/Save·Back, 1 Retry·Back, 2 Change name·Back

void ServerListMenu::showError(int err,const char* text){
    char title[128];
    std::snprintf(title,sizeof(title),"Couldn't join %s",m_join_.label.c_str());
    static const char* const kEdit[]={"Retry","Edit server","Back"};
    static const char* const kSave[]={"Retry","Save server","Back"};
    static const char* const kRetry[]={"Retry","Back"};
    static const char* const kName[]={"Change name","Back"};
    if(err==EDEN_MP_ERR_INVALID_NAME){
        s_errKind=2;
        GLDialog::show(title,text,kName,2,errorCb);
    }else if(err==EDEN_MP_ERR_DNS||err==EDEN_MP_ERR_REFUSED||err==EDEN_MP_ERR_TIMEOUT||err==EDEN_MP_ERR_CONNECT_FAILED){
        s_errKind=0;
        GLDialog::show(title,text,m_join_.row>=0?kEdit:kSave,3,errorCb);
    }else{
        s_errKind=1;
        GLDialog::show(title,text,kRetry,2,errorCb);
    }
}

void ServerListMenu::errorCb(int chosen){
    ServerListMenu* s=s_self;
    if(!s) return;
    if(s_errKind==2){ if(chosen==0) s->m_form->openProfile(false); return; }
    if(chosen==0){ s->startJoin(s->m_join_); return; }
    if(s_errKind!=0||chosen!=1) return;
    if(s->m_join_.row>=0){ s->m_form->openEdit(s->m_join_.row); return; }
    // A direct connect's "Save server": into the list as typed, selected.
    const int i=eden_mp_servers_add(s->m_join_.label==s->m_join_.host?"":s->m_join_.label.c_str(),s->m_join_.host.c_str(),
                                    s->m_join_.port,s->m_join_.remember?s->m_join_.password.c_str():"");
    if(i>=0){
        eden_mp_servers_save();
        eden_mp_servers_refresh(i);
        s->showTab(TAB_CUSTOM);
        s->layout();
        s->select(i);
    }
}

void ServerListMenu::pollJoin(){
    if(m_debugConn) return;
    const int st=eden_mp_join_state(&m_js);
    if(!m_connecting){
        // A join this screen did not start (Reconnect from the Disconnected dialog, --mp-join): show it.
        if(st>=EDEN_MP_JOIN_CONNECTING&&st<=EDEN_MP_JOIN_LOADING){
            m_connecting=true;
            m_lockLearnt=false;
            if(m_join_.host!=m_js.host||m_join_.port!=m_js.port){
                m_join_.row=eden_mp_servers_find(m_js.host,m_js.port,-1);
                m_join_.host=m_js.host;
                m_join_.port=m_js.port;
                EdenMpServerRow r;
                m_join_.label=eden_mp_servers_get(m_join_.row,&r)?displayName(r):std::string(m_js.host);
                m_join_.password.clear();
                m_join_.remember=false;
            }
        }
        return;
    }
    // Learnt "locked" (list plan §5): a join that got through says whether a password was needed.
    if((st==EDEN_MP_JOIN_LOADING||st==EDEN_MP_JOIN_PLAYING)&&!m_lockLearnt){
        m_lockLearnt=true;
        if(m_join_.row>=0){
            eden_mp_servers_set_locked(m_join_.row,m_js.usedPassword?1:0);
            eden_mp_servers_save();
        }
    }
    if(st==EDEN_MP_JOIN_PLAYING||st==EDEN_MP_JOIN_IDLE){ m_connecting=false; return; }
    if(st!=EDEN_MP_JOIN_FAILED) return;
    eden_mp_join_ack();
    m_connecting=false;
    if(m_js.err==EDEN_MP_ERR_WRONG_PASSWORD){
        if(m_join_.row>=0){ eden_mp_servers_set_locked(m_join_.row,1); eden_mp_servers_save(); }
        promptPassword(m_join_.password.empty()?"Enter the server password to join.":"Wrong password. Try again.");
        return;
    }
    showError(m_js.err,m_js.text);
}

void ServerListMenu::formClosed(int outcome,int row,bool thenJoin){
    switch(outcome){
        case ServerFormMenu::OUT_SAVED:
            showTab(TAB_CUSTOM);   // where the saved server is
            layout();
            select(row);
            break;
        case ServerFormMenu::OUT_DELETED:
            eden_mp_servers_remove(row);
            eden_mp_servers_save();
            layout();
            break;
        case ServerFormMenu::OUT_JOIN_NOW: {   // direct connect: saves nothing (list plan §6)
            Pending p;
            p.row=-1;
            p.host=m_form->joinHost;
            p.port=m_form->joinPort;
            p.label=m_form->joinLabel;
            p.password=m_form->joinPassword;
            p.remember=m_form->joinRemember;
            p.locked=m_form->joinLocked;
            m_join_=p;
            continueJoin();
            break;
        }
        case ServerFormMenu::OUT_PROFILE_SAVED:
            if(thenJoin) continueJoin();
            break;
        default: break;
    }
}

// ---------------------------------------------------------------------------------------------
// input
// ---------------------------------------------------------------------------------------------
void ServerListMenu::update(float etime){
    if(!m_open) return;
    m_phase+=etime;
    m_pending=eden_mp_servers_poll();
    m_mmPending=eden_mp_matchmakers_poll();
    if(m_form->isOpen()){ m_form->update(etime); return; }
    layout();
    pollJoin();
    Input* input=Input::getInput();
    itouch* touches=input->getTouches();
    if(m_connecting){
        // The Connecting window: Cancel only (not while the world loads: §6).
        m_cancel.setEnabled(m_js.stage<EDEN_MP_JOIN_LOADING);
        for(int i=0;i<MAX_TOUCHES;i++){
            if(touches[i].inuse==0&&touches[i].down==M_DOWN){
                touches[i].inuse=usage_id;
                m_cancel.setPressed(m_cancel.enabled()&&m_cancel.hit(touches[i].mx,touches[i].my));
            }
            if(touches[i].inuse==usage_id&&touches[i].down==M_RELEASE){
                const bool hit=m_cancel.pressed()&&m_cancel.hit(touches[i].mx,touches[i].my);
                touches[i].inuse=0;
                touches[i].down=M_NONE;
                m_cancel.setPressed(false);
                if(hit){ if(!m_debugConn) eden_mp_join_cancel(); m_connecting=m_debugConn=false; }
            }
        }
        return;
    }
    m_scroll.update(etime);
    if(float wheel=eden_ui_take_scroll()) m_scroll.scrollBy(-wheel);
    const int n=(int)m_rows.size();
    GLW::Button* const btns[]={&m_back,&m_add,&m_refresh,&m_join,&m_profile,&m_emptyAdd};
    for(int i=0;i<MAX_TOUCHES;i++){
        if(touches[i].inuse==0&&touches[i].down==M_DOWN){
            touches[i].inuse=usage_id;
            const float mx=touches[i].mx, my=touches[i].my;
            for(GLW::Button* b:btns) b->setPressed(b->enabled()&&b->hit(mx,my)&&(b!=&m_emptyAdd||(n==0&&m_tab==TAB_CUSTOM)));
            m_tabHeld=m_mmOn?m_tabs.hit(mx,my):-1;
            if(m_barTouch<0&&m_scroll.hitBar(mx,my)){
                m_barTouch=i;
                m_scroll.barBegin(my);
            }else if(m_listTouch<0&&n>0&&inbox(mx,my,m_list)){
                m_listTouch=i;
                const bool stopping=m_scroll.gliding();   // the touch stops the list: it is not on a row
                m_scroll.beginContentDrag(my);
                m_downRow=-1;
                m_downInfo=false;
                for(int r=m_scroll.shownFrom();!stopping&&r<m_scroll.shownTo();r++){
                    const RowUi& ui=m_rowUi[r%SL_MAX_VISIBLE];
                    if(!inbox(mx,my,ui.rect)) continue;
                    m_downRow=r;
                    m_downInfo=mx>=ui.info.origin.x-osPtInfoPad();
                }
            }
        }
        if(touches[i].inuse==usage_id&&touches[i].down==M_DOWN){
            if(i==m_barTouch) m_scroll.barDragTo(touches[i].my);
            if(i==m_listTouch&&m_scroll.contentDragTo(touches[i].my)) m_downRow=-1;
        }
        if(touches[i].inuse==usage_id&&touches[i].down==M_RELEASE){
            const float mx=touches[i].mx, my=touches[i].my;
            touches[i].inuse=0;
            touches[i].down=M_NONE;
            GLW::Button* chosen=NULL;
            for(GLW::Button* b:btns){ if(b->pressed()&&b->hit(mx,my)) chosen=b; b->setPressed(false); }
            if(m_tabHeld>=0){
                const int t=m_tabs.hit(mx,my);
                const int held=m_tabHeld;
                m_tabHeld=-1;
                if(t==held&&i!=m_listTouch&&i!=m_barTouch){ showTab(t); continue; }
            }
            if(i==m_barTouch){ m_scroll.endDrag(); m_barTouch=-1; continue; }
            if(i==m_listTouch){
                const bool scrolled=m_scroll.scrolling();
                m_scroll.endDrag();
                m_listTouch=-1;
                const int row=m_downRow;
                m_downRow=-1;
                if(!scrolled&&row>=0&&row<n&&inbox(mx,my,m_list)&&inbox(mx,my,m_rowUi[row%SL_MAX_VISIBLE].rect)){
                    const bool info=mx>=m_rowUi[row%SL_MAX_VISIBLE].info.origin.x-osPtInfoPad();
                    if(m_downInfo){ if(info){ openDetails(row); return; } }
                    else if(row==m_sel) join(row);   // a tap on the selected row joins (the lists' rule)
                    else m_sel=row;
                }
                continue;
            }
            if(!chosen) continue;
            if(chosen==&m_back){ back(); return; }
            if(chosen==&m_add||chosen==&m_emptyAdd){ m_form->openAdd(); return; }
            if(chosen==&m_refresh){ if(m_tab!=TAB_CUSTOM) eden_mp_matchmakers_fetch(); else eden_mp_servers_refresh(-1); continue; }
            if(chosen==&m_join&&m_sel>=0){ join(m_sel); return; }
            if(chosen==&m_profile){ m_form->openProfile(false); return; }
        }
    }
}

// ---------------------------------------------------------------------------------------------
// render
// ---------------------------------------------------------------------------------------------
void ServerListMenu::renderConnecting(){
    using namespace GLW;
    const CGRect safe=safeRect();
    const float pad=osPt(9);
    const float w=m_cPanel.size.width, inner=w-pad*2.0f;
    // Text (rebuilt only on change).
    std::string title=m_join_.label.empty()?std::string(m_js.host):m_join_.label;
    static GLW::Label s_lines[9];
    static std::string s_keys[9];
    if(inner!=m_cInner){ m_cInner=inner; m_cTitleKey.clear(); for(std::string& k:s_keys) k.clear(); }
    if(title!=m_cTitleKey){ m_cTitleKey=title; m_cTitle.set(title.c_str(),TXT_BTN_L, UITextAlignmentLeft,inner); }
    const char* stage=m_js.stage==EDEN_MP_JOIN_CONNECTING?"Connecting...":m_js.stage==EDEN_MP_JOIN_JOINING?"Joining..."
                     :m_js.stage==EDEN_MP_JOIN_RECEIVING?"Receiving world...":m_js.stage==EDEN_MP_JOIN_LOADING?"Loading world...":"";
    char sl[64];
    if(m_js.progress>=0.0f&&m_js.stage>=EDEN_MP_JOIN_RECEIVING) std::snprintf(sl,sizeof(sl),"%s  %d%%",stage,(int)(m_js.progress*100.0f+0.5f));
    else std::snprintf(sl,sizeof(sl),"%s",stage);
    if(m_cStageKey!=sl){ m_cStageKey=sl; m_cStage.set(sl,TXT_DIALOG,UITextAlignmentLeft); }
    // The welcome / MOTD lines (§6), plus the row's flags, oldest dropped to fit the safe rect.
    std::vector<std::string> lines;
    char b[256];
    for(int i=0;i<m_js.lines&&i<8;i++) if(m_debugConn?false:eden_mp_join_line(i,b,sizeof(b))) lines.push_back(b);
    if(m_debugConn) for(int i=0;i<m_cN;i++) lines.push_back(m_cLineKey[i]);
    EdenMpServerRow saved;
    if(m_join_.row>=0&&eden_mp_servers_get(m_join_.row,&saved)){
        std::string fl;
        for(const char* c=saved.flags;*c;c++){
            const char* t=*c=='t'?"TNT off":*c=='f'?"Fire off":*c=='z'?"Protected areas":*c=='p'?"PvP on":NULL;
            if(t){ if(!fl.empty()) fl+=", "; fl+=t; }
        }
        if(!fl.empty()) lines.push_back(fl);
    }
    const float btnH=tok(TOK_BTN_L), barH=osPt(14);
    const float fixed=pad+m_cTitle.height()+m_cStage.height()+osPt(6)+barH+osPt(8)+osPt(8)+btnH+pad;
    const float room=safe.size.height-osPt(12)-fixed;
    // Line labels: rebuilt per slot when their text changes.
    float lh=0;
    const int first=std::max(0,(int)lines.size()-9);
    std::vector<int> idx;
    for(int i=(int)lines.size()-1;i>=first;i--){
        const int slot=i-first;
        if(s_keys[slot]!=lines[i]){ s_keys[slot]=lines[i]; s_lines[slot].set(lines[i].c_str(),TXT_BODY, UITextAlignmentLeft,inner); }
        if(lh+s_lines[slot].height()+osPt(2)>room) break;
        lh+=s_lines[slot].height()+osPt(2);
        idx.insert(idx.begin(),slot);
    }
    const float h=fixed+lh;
    m_cPanel.size.height=h;
    m_cPanel.origin.y=safe.origin.y+(safe.size.height-h)*0.5f;
    const float x=m_cPanel.origin.x+pad;
    float y=m_cPanel.origin.y+h-pad;

    bevel(m_cPanel,BEVEL_WINDOW);
    m_cTitle.drawShadowed(x,y,kText,kWhite);
    y-=m_cTitle.height();
    m_cStage.drawShadowed(x,y,kText,kWhite);
    y-=m_cStage.height()+osPt(6);
    progressBar(CGRectMake(x,y-barH,inner,barH),m_js.stage>=EDEN_MP_JOIN_RECEIVING?m_js.progress:-1.0f,m_phase*0.8f);
    y-=barH+osPt(8);
    for(int s:idx){ s_lines[s].draw(x,y,kTextSecondary); y-=s_lines[s].height()+osPt(2); }
    m_cancel.setRect(CGRectMake(x,m_cPanel.origin.y+pad,inner,btnH));
    m_cancel.setHitRect(hitFor(m_cancel.rect()));
    m_cancel.render();
}

void ServerListMenu::render(){
    if(!m_open) return;
    if(m_form->isOpen()){ m_form->render(); return; }
    layout();

    GLW::begin2D();

    using namespace GLW;
    if(m_connecting){
        // Over the menu backdrop, not the list (UI plan §6).
        Focus::screen(&m_cancel,&m_cancel);   // UX.7: its own owner, so the list's focus does not carry over
        if(m_cancel.enabled()) Focus::hint(Focus::PAD_B,"Cancel");   // not while the world loads
        renderConnecting();
    }else{
        Focus::screen(this,&m_join);   // UX.7: Return = Join
        Focus::hint(Focus::PAD_X,"Add server",&m_add);
        fill(CGRectMake(0,0,SCREEN_WIDTH,SCREEN_HEIGHT),kScrim);
        bevel(m_panel,BEVEL_WINDOW);
        titlebarFace(m_panel);
        m_back.render();
        m_profile.render();
        m_join.render();
        m_add.render();
        m_refresh.render();
        if(m_mmOn) m_tabs.render();
        else{   // centred on the window, when it clears the buttons on both sides
            const float cx=m_panel.origin.x+m_panel.size.width*0.5f;
            const float room=std::min(m_join.rect().origin.x-cx,cx-(m_profile.rect().origin.x+m_profile.rect().size.width))-osPt(6);
            if(m_title.width()*0.5f<=room) m_title.drawCentered(cx,m_titleY,kText);
        }

        bevel(m_list,BEVEL_CONTENT);
        const int n=(int)m_rows.size();
        if(n==0&&m_tab==TAB_CUSTOM){
            m_empty.drawCentered(m_list.origin.x+m_list.size.width*0.5f,m_list.origin.y+m_list.size.height*0.5f+osPt(24),kTextSecondary);
            m_emptyAdd.render();
        }else if(n==0){   // MP.8: asking, or nothing listed, or every matchmaker failed
            char err[160];
            std::string t=m_mmPending>0?"Asking matchmakers...":"No servers are listed right now.";
            if(m_mmPending==0&&eden_mp_matchmaker_error(err,sizeof(err))) t=std::string(err)+".";
            if(t!=m_mmEmptyKey){ m_mmEmptyKey=t; m_emptyMm.set(t.c_str(),TXT_BODY, UITextAlignmentCenter,m_list.size.width-osPt(24)); }
            m_emptyMm.drawCentered(m_list.origin.x+m_list.size.width*0.5f,m_list.origin.y+m_list.size.height*0.5f+m_emptyMm.height()*0.5f,kTextSecondary);
        }
        clipTo(m_list);
        for(int idx=m_scroll.shownFrom();idx<m_scroll.shownTo();idx++){
            const EdenMpServerRow& r=m_rows[idx];
            const RowUi& ui=m_rowUi[idx%SL_MAX_VISIBLE];
            const CGRect R=ui.rect;
            if(idx==m_sel) fill(R,kSelTint);
            Focus::row(this,idx,R,idx==m_sel);   // UX.7: these rows are drawn here, not by GLW::ListRow
            if(idx<n-1) fill(R.origin.x,R.origin.y,R.size.width,keyline(1),kPanelLine);
            const bool dim=r.status==EDEN_MP_ST_CACHED||r.status==EDEN_MP_ST_PROBING;
            const float tx=R.origin.x+osPt(8);
            const float textH=ui.title.lineHeight()*0.7f+ui.sub.height();   // the title's capitals and descenders, then the detail
            const float top=R.origin.y+(R.size.height+textH)*0.5f, topY=top+ui.title.lineHeight()*0.15f;
            ui.title.draw(tx,topY,kText);
            const Color subC=dim?kTextMuted:r.status==EDEN_MP_ST_FULL?kTextWarn:r.status==EDEN_MP_ST_UNKNOWN_HOST?kTextError
                            :(r.status==EDEN_MP_ST_NOT_RUNNING||r.status==EDEN_MP_ST_NO_ANSWER)?kTextHint:kTextSecondary;
            ui.sub.draw(tx,top-ui.title.lineHeight()*0.7f,subC);
            if(r.locked==1){
                const float isz=osPt(18);
                icon(UIICON_LOCK,CGRectMake(ui.info.origin.x-osPt(8)-isz,R.origin.y+(R.size.height-isz)*0.5f,isz,isz),dim?kTextMuted:kText);
            }
            arrowTile(ui.info,m_downInfo&&idx==m_downRow,false,idx==m_sel?&m_infoFocus:NULL);
        }
        clipOff();
        border(m_list,keyline(1),kPanelLine);   // over the cut rows' ends
        m_scroll.render();
    }

    GLW::end2D();
}

// ---------------------------------------------------------------------------------------------
// harness surface
// ---------------------------------------------------------------------------------------------
CGRect ServerListMenu::controlRect(const char* which){
    layout();
    if(!which) return CGRectMake(0,0,0,0);
    if(!std::strcmp(which,"back")) return m_back.rect();
    if(!std::strcmp(which,"add")) return m_add.rect();
    if(!std::strcmp(which,"tabs")) return m_tabs.rect();
    if(!std::strncmp(which,"tab",3)&&which[3]) return m_tabs.tabRect(which[3]-'0');
    if(!std::strcmp(which,"refresh")) return m_refresh.rect();
    if(!std::strcmp(which,"join")) return m_join.rect();
    if(!std::strcmp(which,"profile")) return m_profile.rect();
    if(!std::strcmp(which,"emptyadd")) return m_emptyAdd.rect();
    if(!std::strcmp(which,"list")) return m_list;
    if(!std::strcmp(which,"info")&&m_sel>=0&&m_scroll.wholeRow(m_sel)) return m_rowUi[m_sel%SL_MAX_VISIBLE].info;
    if(!std::strcmp(which,"cancel")) return m_cancel.rect();
    if(!std::strcmp(which,"connecting")) return m_cPanel;
    return CGRectMake(0,0,0,0);
}

bool ServerListMenu::rowRect(int index,CGRect* r){
    layout();
    if(!m_scroll.wholeRow(index)) return false;
    if(r) *r=m_rowUi[index%SL_MAX_VISIBLE].rect;
    return true;
}

void ServerListMenu::debugConnecting(int stage,float progress,const char* const* lines,int n){
    m_connecting=true;
    m_debugConn=true;
    m_js.stage=stage;
    m_js.progress=progress;
    m_cN=std::min(n,8);
    for(int i=0;i<m_cN;i++) m_cLineKey[i]=lines[i];
    if(m_join_.label.empty()&&m_sel>=0&&m_sel<(int)m_rows.size()){
        m_join_.row=m_sel;
        m_join_.label=displayName(m_rows[m_sel]);
    }
}

void ServerListMenu::debugError(int err,const char* text){
    m_connecting=m_debugConn=false;
    if(m_sel>=0&&m_sel<(int)m_rows.size()){ m_join_.row=m_sel; m_join_.label=displayName(m_rows[m_sel]); }
    showError(err,text);
}

void ServerListMenu::debugPassword(bool again){
    if(m_sel>=0&&m_sel<(int)m_rows.size()){ m_join_.row=m_sel; m_join_.label=displayName(m_rows[m_sel]); }
    promptPassword(again?"Wrong password. Try again.":"Enter the server password to join.");
}
