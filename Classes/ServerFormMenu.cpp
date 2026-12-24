//
//  ServerFormMenu.cpp
//  Eden
//
//  MP.6: see ServerFormMenu.h.
//
#include "ServerFormMenu.h"
#include "ServerListMenu.h"
#include "MpServers.h"
#include "GLDialog.h"
#include "Graphics.h"
#include "Globals.h"
#include "Input.h"
#include "ActiveInput.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <vector>

extern float SCREEN_WIDTH;
extern float SCREEN_HEIGHT;

static const int usage_id=TOUCH_SERVERFORM;

// characterType 0..6 is one of each shipped model (MpWorld::avatarModel; 7..10 repeat them).
static const char* const kCharacters[7]={ "Green", "Moof", "Batty", "Nergle", "Stumpy", "Charger", "Stalker" };

static ServerFormMenu* s_confirming=NULL;   // the form whose Remove confirm is up
static ServerFormMenu* s_discarding=NULL;   // the form whose Discard changes? is up (UX.9)

ServerFormMenu::ServerFormMenu(ServerListMenu* list){
    m_list=list;
    m_open=false;
    m_thenJoin=false;
    m_mode=MODE_ADD;
    m_row=-1;
    m_character=0;
    m_locked=-1;
    m_builtU=0;
    m_valid=false;
    m_initRemember=true;
    m_iLabel=m_iAddr=m_iPass=m_iRemember=m_iUp=m_iDown=m_iRemove=m_iName=m_iChar=-1;
    m_titleY=0;
    m_kbTop=0;
    m_kbRow=-1;
    joinPort=0;
    joinLocked=-1;
    joinRemember=false;
    m_panel=m_content=CGRectMake(0,0,0,0);
}

ServerFormMenu::~ServerFormMenu(){ blurFields(); }

void ServerFormMenu::blurFields(){ m_rl.blurFields(); }

// The line about a server: what the list's row has no room for.
static std::string sf_about(const EdenMpServerRow& r){
    std::string out;
    auto add=[&](const std::string& s){ if(!out.empty()) out+=". "; out+=s; };
    char b[96];
    if(r.status==EDEN_MP_ST_ONLINE){
        if(r.players>=0&&r.max>=0){ std::snprintf(b,sizeof(b),"Online, %d of %d playing",r.players,r.max); add(b); }
        else add("Online");
    }else if(r.status==EDEN_MP_ST_FULL) add("Server full");
    else if(r.status==EDEN_MP_ST_NOT_RUNNING) add("Not running");
    else if(r.status==EDEN_MP_ST_NO_ANSWER) add("No answer");
    else if(r.status==EDEN_MP_ST_UNKNOWN_HOST) add("Unknown host");
    std::string fl;
    for(const char* c=r.flags;*c;c++){
        const char* w=*c=='t'?"TNT off":*c=='f'?"Fire off":*c=='z'?"Protected areas":*c=='p'?"PvP on":NULL;
        if(!w) continue;
        if(!fl.empty()) fl+=", ";
        fl+=w;
    }
    if(!fl.empty()) add(fl);
    if(r.motd[0]) add(std::string("\"")+r.motd+"\"");
    if(r.fromCache&&r.seen>0){
        const long long ago=(long long)time(NULL)-r.seen;
        if(ago<120) std::snprintf(b,sizeof(b),"Last seen just now");
        else if(ago<7200) std::snprintf(b,sizeof(b),"Last seen %lld min ago",ago/60);
        else if(ago<172800) std::snprintf(b,sizeof(b),"Last seen %lld h ago",ago/3600);
        else std::snprintf(b,sizeof(b),"Last seen %lld days ago",ago/86400);
        add(b);
    }
    return out;
}

static std::string sf_address(const char* host,int port){
    char a[300];
    if(std::strchr(host,':')) std::snprintf(a,sizeof(a),"[%s]:%d",host,port);   // a v6 literal
    else if(port!=27015) std::snprintf(a,sizeof(a),"%s:%d",host,port);
    else std::snprintf(a,sizeof(a),"%s",host);
    return a;
}

void ServerFormMenu::build(){
    using namespace GLW;
    std::vector<RowList::Row> rows;
    m_iLabel=m_iAddr=m_iPass=m_iRemember=m_iUp=m_iDown=m_iRemove=m_iName=m_iChar=-1;
    auto add=[&](const RowList::Row& r){ rows.push_back(r); return (int)rows.size()-1; };
    auto field=[&](const char* title,const std::string& value,const std::string& holder,int maxBytes){
        RowList::Row r;
        r.kind=RowList::FIELD;
        r.title=title;
        r.text=value;
        r.placeholder=holder;
        r.maxBytes=maxBytes;
        return add(r);
    };
    auto button=[&](const char* title,const char* label,bool enabled,bool danger){
        RowList::Row r;
        r.kind=RowList::BUTTON;
        r.title=title;
        r.text=label;
        r.enabled=enabled;
        r.danger=danger;
        return add(r);
    };
    if(m_mode==MODE_PROFILE){
        m_iName=field("Multiplayer name",m_initName,"Your name",20);
        RowList::Row h;
        h.kind=RowList::SECTION;
        h.title="Character";
        add(h);
        for(int i=0;i<7;i++){
            RowList::Row r;
            r.kind=RowList::RADIO;
            r.title=kCharacters[i];
            r.on=i==m_character;
            const int k=add(r);
            if(i==0) m_iChar=k;
        }
    }else{
        if(!m_about.empty()){
            RowList::Row r;
            r.kind=RowList::PARAGRAPH;
            r.title=m_about;
            add(r);
        }
        m_iLabel=field("Name",m_initLabel,m_labelHolder,48);
        rows[(size_t)m_iLabel].hint="Shown in your list.";
        m_iAddr=field("Address",m_initAddr,"host or host:port",260);
        m_iPass=field("Password",m_initPass,"None",64);
        RowList::Row t;
        t.kind=RowList::TOGGLE;
        t.title="Remember password";
        t.on=m_initRemember;
        m_iRemember=add(t);
        if(m_mode==MODE_EDIT){
            const int n=eden_mp_servers_count();
            m_iUp=button("Move up in your list","Move up",m_row>0,false);
            m_iDown=button("Move down in your list","Move down",m_row>=0&&m_row<n-1,false);
            m_iRemove=button("Remove this server","Remove",true,true);
        }
    }
    m_rl.setRows(rows);
    for(int k:{m_iLabel,m_iAddr,m_iName}) if(k>=0) m_rl.field(k)->setKind(EDEN_TEXT_KIND_USERNAME);
    if(m_iPass>=0) m_rl.field(m_iPass)->setSecure(true);
}

void ServerFormMenu::open(Mode m){
    m_mode=m;
    m_open=true;
    m_builtU=0;   // rebuild the bar for this mode
    m_kbRow=-1;
    m_kbTop=0;
    build();
    layout();
    m_snap=snapshot();
    // Under a pointer the first field is one keystroke away; on touch the keyboard would cover the
    // screen unasked (New World's rule).
    if(GLW::touchFloor()==0.0f&&!eden_pad_in_use()){
        if(m==MODE_PROFILE) m_rl.field(m_iName)->focus();
        else if(m==MODE_ADD) m_rl.field(m_iAddr)->focus();
    }
}

void ServerFormMenu::openAdd(){
    m_row=-1;
    m_locked=-1;
    m_initLabel=m_initAddr=m_initPass=m_about="";
    m_labelHolder="Optional";
    m_initRemember=true;
    open(MODE_ADD);
}

void ServerFormMenu::openEdit(int row){
    EdenMpServerRow r;
    if(!eden_mp_servers_get(row,&r)) return;
    m_row=row;
    m_locked=-1;
    m_initLabel=r.label;
    m_initAddr=sf_address(r.host,r.port);
    char pw[80];
    eden_mp_servers_password(row,pw,sizeof(pw));
    m_initPass=pw;
    m_labelHolder=r.name[0]?r.name:"Optional";
    m_initRemember=r.hasPassword!=0;
    m_about=sf_about(r);
    open(MODE_EDIT);
}

void ServerFormMenu::openPublic(int listed){
    EdenMpServerRow r;
    if(!eden_mp_matchmaker_get(listed,&r)) return;
    m_row=-1;
    m_locked=r.locked;
    m_initLabel=r.label;
    m_initAddr=sf_address(r.host,r.port);
    m_initPass="";
    m_labelHolder="Optional";
    m_initRemember=true;
    char b[96]="";
    if(r.players>=0) std::snprintf(b,sizeof(b),"%d playing. ",r.players);
    m_about=std::string(b)+"Listed "+r.motd+(r.locked==1?". Needs a password.":".");
    open(MODE_PUBLIC);
}

void ServerFormMenu::openProfile(bool thenJoin){
    m_thenJoin=thenJoin;
    char n[32];
    eden_mp_profile_name(n,sizeof(n));
    m_initName=n;
    m_character=eden_mp_profile_character();
    open(MODE_PROFILE);
}

void ServerFormMenu::close(Outcome o){
    blurFields();
    m_rl.setRows(std::vector<GLW::RowList::Row>());   // a typed password stays only as long as the form
    m_initPass="";
    m_open=false;
    // As NewWorldMenu::close: a touch live when the screen opened may still be claimed.
    Input::getInput()->clearAll();
    const bool thenJoin=m_thenJoin;
    m_thenJoin=false;
    m_list->formClosed(o,m_row,thenJoin);
}

std::string ServerFormMenu::text(int row) const{
    return row>=0&&row<m_rl.count()?m_rl.field(row)->text():std::string();
}

std::string ServerFormMenu::snapshot() const{
    char c[16];
    std::snprintf(c,sizeof(c),"%d",m_character);
    return text(m_iLabel)+'\n'+text(m_iAddr)+'\n'+text(m_iPass)+'\n'+text(m_iName)+'\n'+
           (m_iRemember>=0&&m_rl.row(m_iRemember).on?"1":"0")+'\n'+c;
}

bool ServerFormMenu::dirty() const{ return m_open&&snapshot()!=m_snap; }

static void sf_discard_cb(int chosen){
    ServerFormMenu* f=s_discarding;
    s_discarding=NULL;
    if(chosen==0&&f&&f->isOpen()) f->close(ServerFormMenu::OUT_BACK);
}

// UX.9: Back / Escape. A form with edits asks first (Escape in the dialog = its last button = Keep editing).
bool ServerFormMenu::back(){
    if(!m_open) return false;
    if(GLDialog::active()) return true;
    if(!dirty()){ close(OUT_BACK); return true; }
    blurFields();
    static const char* const kBtn[]={"Discard","Keep editing"};
    s_discarding=this;
    GLDialog::show("Discard changes?",NULL,kBtn,2,sf_discard_cb);
    GLDialog::setDanger(0);
    return true;
}

// ---------------------------------------------------------------------------------------------
// validation (UI plan §3.1, §4)
// ---------------------------------------------------------------------------------------------
void ServerFormMenu::validate(){
    using namespace GLW;
    if(m_mode==MODE_PROFILE){
        const std::string name=text(m_iName);
        char err[96];
        bool bad=false;
        if(eden_mp_name_problem(name.c_str(),err,sizeof(err))){
            m_nameHint=name.empty()?"What other players see. 1-20 letters, no : [ ]":err;
            bad=!name.empty();
            m_valid=false;
        }else{
            m_nameHint="What other players see. 1-20 letters, no : [ ]";
            m_valid=true;
        }
        m_rl.setHint(m_iName,m_nameHint);
        m_rl.setHintColor(m_iName,bad?kTextError:kText);
        return;
    }
    const std::string addr=text(m_iAddr), pass=text(m_iPass);
    char host[260], err[96];
    int port=0;
    Color ink=kText;
    if(!eden_mp_parse_address(addr.c_str(),host,sizeof(host),&port,err,sizeof(err))){
        m_addrHint=addr.empty()?"host or host:port. Port 27015 if none.":err;
        if(!addr.empty()) ink=kTextError;
        m_valid=false;
    }else{
        const int dup=eden_mp_servers_find(host,port,m_mode==MODE_EDIT?m_row:-1);
        EdenMpServerRow r;
        if(dup>=0&&eden_mp_servers_get(dup,&r)){
            m_addrHint=std::string("Already in your list as ")+(r.label[0]?r.label:r.host);
            ink=kTextWarn;
        }else m_addrHint="host or host:port. Port 27015 if none.";
        m_valid=true;
    }
    m_rl.setHint(m_iAddr,m_addrHint);
    m_rl.setHintColor(m_iAddr,ink);
    // The protocol's JOIN line is ':'-separated: a ':' in the password cannot be sent.
    const bool colon=pass.find(':')!=std::string::npos;
    if(colon) m_valid=false;
    m_rl.setHint(m_iPass,colon?"A password cannot hold a :":"Leave blank if none.");
    m_rl.setHintColor(m_iPass,colon?kTextError:kText);
}

bool ServerFormMenu::saveEnabled() const{ return m_valid; }

const char* ServerFormMenu::hint(const char* which) const{
    if(which&&!std::strcmp(which,"name")) return m_nameHint.c_str();
    return m_addrHint.c_str();
}

GLW::TextField* ServerFormMenu::field(const char* which){
    if(!which||!m_open) return NULL;
    const int k=!std::strcmp(which,"label")?m_iLabel:!std::strcmp(which,"address")?m_iAddr
               :!std::strcmp(which,"password")?m_iPass:!std::strcmp(which,"name")?m_iName:-1;
    return k>=0?m_rl.field(k):NULL;
}

// ---------------------------------------------------------------------------------------------
// layout
// ---------------------------------------------------------------------------------------------
void ServerFormMenu::layout(){
    using namespace GLW;
    validate();
    if(m_builtU!=osPt(1)){
        m_builtU=osPt(1);
        m_title.set(m_mode==MODE_ADD?"Add server":m_mode==MODE_EDIT?"Edit server":m_mode==MODE_PUBLIC?"Server":"Profile",
                    TXT_TITLE, UITextAlignmentCenter);
        m_back.setLabel("Back"); m_back.sizeToFit();
        m_save.setLabel("Save"); m_save.setTone(GLW::Button::TONE_POSITIVE); m_save.sizeToFit();
        m_join.setLabel("Join now"); m_join.sizeToFit();
    }
    const RailFrame f=railFrame();
    m_panel=f.panel;
    const CGRect& T=f.titlebar;
    m_back.setRect(f.barButton(T.origin.x));
    titlebarHit(m_back);
    m_save.setRect(f.barButton(T.origin.x+T.size.width-m_save.fitWidth()));
    titlebarHit(m_save);
    m_save.setEnabled(m_valid);
    m_join.setRect(f.barButton(m_save.rect().origin.x-osPt(6)-m_join.fitWidth()));
    titlebarHit(m_join);
    m_join.setEnabled(m_valid&&m_mode!=MODE_PROFILE);
    m_titleY=f.titleY(m_title);

    // No rail: its column and the scrollbar's are the form's.
    const float left=f.rail.origin.x, right=f.bar.origin.x+f.bar.size.width;
    CGRect C=CGRectMake(left,f.content.origin.y,right-left-barColumn(18),f.content.size.height);

    // Keyboard avoidance: a keyboard reaching into the panel takes the bottom of the list.
    int focus=-1;
    for(int k:{m_iLabel,m_iAddr,m_iPass,m_iName}) if(k>=0&&k<m_rl.count()&&m_rl.field(k)->focused()) focus=k;
    float kb=focus>=0?eden_text_input_keyboard_top():0.0f;
    const CGRect safe=safeRect();
    if(kb<0.0f) kb=safe.origin.y+safe.size.height*0.5f;   // pending: keep to where none can reach
    if(kb>m_panel.origin.y){
        const float top=(float)(C.origin.y+C.size.height);
        const float bot=std::min(top-osPt(40),std::max((float)C.origin.y,kb+osPt(6)));
        C=CGRectMake(C.origin.x,bot,C.size.width,top-bot);
    }
    m_content=C;
    const CGRect bar=CGRectMake(C.origin.x+C.size.width,C.origin.y,barColumn(18),C.size.height);
    m_rl.setKeepVisible(m_panel);
    m_rl.layout(C,bar);
    if(focus!=m_kbRow||kb!=m_kbTop){   // once per change, so the player can still scroll away
        m_kbRow=focus;
        m_kbTop=kb;
        if(focus>=0){ m_rl.showRow(focus); m_rl.layout(C,bar); }
    }
}

// ---------------------------------------------------------------------------------------------
// actions
// ---------------------------------------------------------------------------------------------
void ServerFormMenu::save(){
    if(!m_valid) return;
    if(m_mode==MODE_PROFILE){
        eden_mp_profile_set(text(m_iName).c_str(),m_character);
        close(OUT_PROFILE_SAVED);
        return;
    }
    char host[260], err[96];
    int port=0;
    if(!eden_mp_parse_address(text(m_iAddr).c_str(),host,sizeof(host),&port,err,sizeof(err))) return;
    std::string label=text(m_iLabel);
    const size_t a=label.find_first_not_of(' '), b=label.find_last_not_of(' ');
    label=a==std::string::npos?std::string():label.substr(a,b-a+1);
    // Remember off: the stored password is cleared on Save (UI plan §3.1).
    const std::string pw=m_rl.row(m_iRemember).on?text(m_iPass):std::string();
    if(m_mode!=MODE_EDIT){
        const int i=eden_mp_servers_add(label.c_str(),host,port,pw.c_str());
        if(i<0){
            static const char* const kOk[]={"OK"};
            GLDialog::show("List full","Remove a server to add another (100 at most).",kOk,1,NULL);
            return;
        }
        m_row=i;
        if(m_locked>=0) eden_mp_servers_set_locked(i,m_locked);
    }else{
        eden_mp_servers_update(m_row,label.c_str(),host,port,pw.c_str());
    }
    eden_mp_servers_save();
    eden_mp_servers_refresh(m_row);
    close(OUT_SAVED);
}

void ServerFormMenu::joinNow(){
    if(!m_valid||m_mode==MODE_PROFILE) return;
    char host[260], err[96];
    int port=0;
    if(!eden_mp_parse_address(text(m_iAddr).c_str(),host,sizeof(host),&port,err,sizeof(err))) return;
    joinHost=host;
    joinPort=port;
    joinPassword=text(m_iPass);
    joinLabel=text(m_iLabel).empty()?std::string(host):text(m_iLabel);
    joinRemember=m_rl.row(m_iRemember).on;
    joinLocked=m_locked;
    close(OUT_JOIN_NOW);
}

static void sf_delete_cb(int chosen){
    ServerFormMenu* f=s_confirming;
    s_confirming=NULL;
    if(!f||chosen!=0||!f->isOpen()) return;
    f->close(ServerFormMenu::OUT_DELETED);
}

void ServerFormMenu::confirmRemove(){
    EdenMpServerRow r;
    char body[128];
    std::snprintf(body,sizeof(body),"Remove \"%s\" from your list?",
                  eden_mp_servers_get(m_row,&r)?(r.label[0]?r.label:r.host):"this server");
    static const char* const kBtn[]={"Remove","Cancel"};
    s_confirming=this;
    GLDialog::show("Remove server",body,kBtn,2,sf_delete_cb);
}

void ServerFormMenu::applyChange(int k,GLW::RowList::Event ev){
    if(ev==GLW::RowList::EV_COMMIT){   // Return moves on: Address -> Password; Password / Name is Save
        if(k==m_iLabel) m_rl.field(m_iAddr)->focus();
        else if(k==m_iAddr) m_rl.field(m_iPass)->focus();
        else{ validate(); save(); }
    }else if(ev==GLW::RowList::EV_CHOICE){
        m_character=k-m_iChar;
    }else if(ev==GLW::RowList::EV_ACTIVATE){
        if(k==m_iRemove) confirmRemove();
        else if((k==m_iUp||k==m_iDown)&&eden_mp_servers_move(m_row,k==m_iUp?-1:1)){
            m_row+=k==m_iUp?-1:1;
            eden_mp_servers_save();
            const int n=eden_mp_servers_count();
            GLW::RowList::Row up=m_rl.row(m_iUp), down=m_rl.row(m_iDown);
            up.enabled=m_row>0;
            down.enabled=m_row<n-1;
            m_rl.setRow(m_iUp,up);
            m_rl.setRow(m_iDown,down);
        }
    }
}

void ServerFormMenu::update(float etime){
    if(!m_open) return;
    layout();
    using namespace GLW;
    m_rl.update(etime);
    if(float wheel=eden_ui_take_scroll()) m_rl.scrollBy(-wheel);

    Input* input=Input::getInput();
    itouch* touches=input->getTouches();
    GLW::Button* const btns[]={&m_back,&m_save,&m_join};
    for(int i=0;i<MAX_TOUCHES&&m_open;i++){
        if(touches[i].inuse==0&&touches[i].down==M_DOWN){
            touches[i].inuse=usage_id;
            const float mx=touches[i].mx, my=touches[i].my;
            bool onBar=false;
            for(GLW::Button* b:btns){ b->setPressed(b->hit(mx,my)); onBar=onBar||b->pressed(); }
            if(!onBar) m_rl.touchDown(i,mx,my);
        }
        if(touches[i].inuse==usage_id&&touches[i].down==M_DOWN&&m_rl.owns(i)) m_rl.touchHeld(i,touches[i].mx,touches[i].my);
        if(touches[i].inuse==usage_id&&touches[i].down==M_RELEASE){
            const float mx=touches[i].mx, my=touches[i].my;
            touches[i].inuse=0;
            touches[i].down=M_NONE;
            GLW::Button* chosen=NULL;
            for(GLW::Button* b:btns){ if(b->pressed()&&b->hit(mx,my)) chosen=b; b->setPressed(false); }
            if(m_rl.owns(i)) m_rl.touchUp(i,mx,my);
            else blurFields();
            if(chosen==&m_back){ back(); return; }
            if(chosen==&m_save){ save(); return; }
            if(chosen==&m_join){ joinNow(); return; }
        }
    }
    int k; RowList::Event ev;
    while(m_open&&m_rl.takeChange(&k,&ev)) applyChange(k,ev);
}

void ServerFormMenu::render(){
    if(!m_open) return;
    layout();

    GLW::begin2D();
    using namespace GLW;
    Focus::screen(this, &m_save);   // UX.7
    Focus::hint(Focus::PAD_X, "Save", &m_save);
    fill(CGRectMake(0, 0, SCREEN_WIDTH, SCREEN_HEIGHT), kScrim);
    bevel(m_panel, BEVEL_WINDOW);
    titlebarFace(m_panel);
    m_back.render();
    if(m_mode!=MODE_PROFILE) m_join.render();
    m_save.render();
    // The title gives way when it would run into the buttons (a phone's bar).
    const float cx=m_panel.origin.x+m_panel.size.width*0.5f;
    const CGRect& rb=m_mode!=MODE_PROFILE?m_join.rect():m_save.rect();
    const float room=std::min(rb.origin.x-cx,cx-(m_back.rect().origin.x+m_back.rect().size.width))-osPt(6);
    if(m_title.width()*0.5f<=room) m_title.drawCentered(cx, m_titleY, kText);
    m_rl.render();
    GLW::end2D();
}

CGRect ServerFormMenu::controlRect(const char* which){
    layout();
    CGRect none=CGRectMake(0,0,0,0);
    if(!which) return none;
    if(!std::strcmp(which,"back")) return m_back.rect();
    if(!std::strcmp(which,"save")) return m_save.rect();
    if(!std::strcmp(which,"joinnow")) return m_join.rect();
    int k=-1;
    if(!std::strcmp(which,"label")) k=m_iLabel;
    else if(!std::strcmp(which,"address")) k=m_iAddr;
    else if(!std::strcmp(which,"password")) k=m_iPass;
    else if(!std::strcmp(which,"name")) k=m_iName;
    else if(!std::strcmp(which,"remember")) k=m_iRemember;
    else if(!std::strcmp(which,"up")) k=m_iUp;
    else if(!std::strcmp(which,"down")) k=m_iDown;
    else if(!std::strcmp(which,"delete")) k=m_iRemove;
    else if(!std::strncmp(which,"character.",10)&&m_iChar>=0) k=m_iChar+(which[10]-'0');
    if(k<0||k>=m_rl.count()) return none;
    m_rl.showRow(k);
    layout();
    CGRect r;
    return m_rl.controlRect(k,&r)?r:none;
}
