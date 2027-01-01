//
//  ServerMenu.cpp
//  Emod -- MPR.10a: see ServerMenu.h.
//
#include "ServerMenu.h"
#include "ActiveInput.h"
#include "ChatFeed.h"
#include "ConsoleMenu.h"
#include "GLDialog.h"
#include "Globals.h"
#include "Graphics.h"
#include "Hotbar.h"
#include "Hud.h"
#include "Input.h"
#include "Menu.h"
#include "ModMenuScreen.h"
#include "MpServers.h"
#include "MpWorld.h"
#include "Resources.h"
#include "World.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <vector>

using namespace GLW;
using eden_net::MpMenu;
using eden_net::MpMenuRow;

extern "C" int eden_hud_in_menu(void);   // Input.cpp

namespace ServerMenu {

int answerMs = 3000;

namespace {

const int usage_id = TOUCH_SERVERMENU;
const size_t kMaxReplies = 64;
enum { ROW_NONE = -1, ROW_PIN = -2 };

struct State {
    bool open = false;
    bool have = false;              // `menu` is this server's last answer
    MpMenu menu;
    int tab = 0;
    long long askedMs = 0;          // 0 = nothing asked, or answered
    bool late = false;              // ... and the server took too long
    std::vector<int> rowItem;       // the list's rows: an index into the tab's rows, or ROW_*
    int pinRow = -1;
    bool form = false;
    MpMenuRow item;                 // the form's: a copy, the menu may change under it
    std::vector<int> fieldRow;      // the form's fields' rows
    int commandRow = -1, errorRow = -1;
    bool sendOk = false;
    std::string command;            // as shown
    std::vector<std::string> values;    // the form's picked fields (the typed ones keep theirs in their TextField)
    int picking = -1;                   // the field whose page is up, -1 = none
    std::vector<std::string> pickValue; // that page's rows: what a tap puts in the field
    std::vector<HotbarSlot> pickIcon;   // ... and the block or paint drawn beside it
    std::vector<bool> pickHas;
    std::string sure, sureBody;         // the command the "are you sure" dialog holds, and its words
    bool sureMoves = false;
    std::vector<std::string> said;
    RowList list, page, pick, strip;
    TabRail tabs;
    GLW::Button back, send;
    Label title;
    std::string shownTitle;
    float titleW = -1, titleY = 0, labelsU = 0, tabsW = -1;
    CGRect panel, content, replies;
    int touchTabs = -1;
    const TextField* kbField = NULL;
    float kbTop = 0;
    State() { panel = content = replies = CGRectMake(0, 0, 0, 0); }
};
State* g_st = NULL;
State& st() { if (!g_st) g_st = new State(); return *g_st; }

long long nowMs() {
    return (long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Not echoed: the player pressed a button, they typed nothing. One question at a time.
void ask(bool again) {
    State& s = st();
    if (!offered() || (s.askedMs && !again)) return;
    MpWorld::link()->sendLine("MSG:/emod");
    s.askedMs = nowMs();
    s.late = false;
}

int loginTab(const MpMenu& m) {     // where the login state goes: the tab that logs in, else the server's own "You"
    for (int pass = 0; pass < 2; ++pass)
        for (size_t t = 0; t < m.tabs.size(); ++t) {
            if (pass) { if (m.tabs[t].title == "You") return (int)t; continue; }
            for (const MpMenuRow& r : m.tabs[t].rows) if (!r.run.empty() && r.verb() == "/login") return (int)t;
        }
    return 0;
}

std::string loginText(const MpMenu& m) {
    char name[64] = "";
    eden_mp_session_name(name, sizeof name);
    std::string t = m.login == MpMenu::Done ? "Logged in as " : "Playing as ";
    t += std::string(name[0] ? name : "yourself") + ".";
    if (m.login == MpMenu::Needed) t += " Not logged in: this name needs its PIN.";
    else if (m.login == MpMenu::None) t += " This name has no PIN.";
    else if (m.level == 1) t += " You are a moderator.";
    else if (m.level >= 2) t += " You are an operator.";
    if (m.frozen) t += " Staff have frozen you, so you can't build for now.";
    return t;
}

RowList::Row paragraph(const std::string& text) {
    RowList::Row r;
    r.kind = RowList::PARAGRAPH;
    r.title = text;
    return r;
}

void buildList() {
    State& s = st();
    std::vector<RowList::Row> rows;
    s.rowItem.clear();
    s.pinRow = -1;
    auto add = [&](const RowList::Row& r, int item) { rows.push_back(r); s.rowItem.push_back(item); };
    if (!s.have) add(paragraph(notice()), ROW_NONE);
    else {
        const bool here = s.menu.tabs.empty() || s.tab == loginTab(s.menu);
        bool pin = false;
        if (here) {
            add(paragraph(loginText(s.menu)), ROW_NONE);
            if (s.menu.login == MpMenu::Needed) {
                RowList::Row r;
                r.kind = RowList::FIELD;
                r.title = "PIN";
                r.detail = "Log in";
                r.maxBytes = 64;
                s.pinRow = (int)rows.size();
                add(r, ROW_PIN);
                pin = true;
            }
        }
        if (s.menu.tabs.empty()) add(paragraph("This server's menu has nothing for you right now."), ROW_NONE);
        else {
            const std::vector<MpMenuRow>& src = s.menu.tabs[(size_t)s.tab].rows;
            for (size_t i = 0; i < src.size(); ++i) {
                if (src[i].run.empty()) { add(paragraph(src[i].text), ROW_NONE); continue; }
                if (pin && src[i].verb() == "/login") continue;   // the field above
                RowList::Row r;
                r.kind = RowList::ITEM;
                r.title = src[i].text;
                r.hint = src[i].hint;
                r.arrow = !src[i].fields.empty();
                add(r, (int)i);
            }
        }
    }
    s.list.setRows(rows);
    if (s.pinRow >= 0) s.list.field(s.pinRow)->setSecure(true);
}

void setNotice() { if (!st().have) buildList(); }

void buildStrip() {
    State& s = st();
    std::vector<RowList::Row> rows;
    const std::string old = s.have ? notice() : std::string();
    if (!old.empty()) rows.push_back(paragraph(old));
    for (const std::string& l : s.said) rows.push_back(paragraph(l));
    if (!rows.empty()) {
        RowList::Row h;
        h.kind = RowList::SECTION;
        h.title = "The server says";
        rows.insert(rows.begin(), h);
    }
    s.strip.setRows(rows);
}

// A tab's label within its tile: a server may send eight long ones.
std::string fitted(const std::string& text, float w) {
    Label l;
    l.set(text.c_str(), TXT_BTN, UITextAlignmentLeft);
    if (l.width() <= w) return text;
    std::string t = text;
    while (t.size() > 1) {
        size_t n = t.size() - 1;
        while (n > 0 && ((unsigned char)t[n] & 0xC0) == 0x80) --n;
        t.resize(n);
        l.set((t + "...").c_str(), TXT_BTN, UITextAlignmentLeft);
        if (l.width() <= w) return t + "...";
    }
    return t;
}

// A field chosen on a page of its own rather than typed into the form.
bool picked(const eden_net::MpMenuField& f) { return f.type == "player" || f.type == "block" || f.type == "color" || f.choice(); }

std::vector<std::string> typed() {
    State& s = st();
    std::vector<std::string> v;
    for (size_t i = 0; i < s.fieldRow.size(); ++i)
        v.push_back(picked(s.item.fields[i]) ? s.values[i] : s.page.field(s.fieldRow[i])->text());
    return v;
}

const char* hintFor(const eden_net::MpMenuField& f) { return f.type == "number" ? "A number." : f.type == "word" ? "One word." : ""; }

// The paint ids the wire carries, as the server names them: a row of nine hues in six tones (Hud::genColorTable).
std::string colourName(int c) {
    static const char* const tone[] = {"Pale ", "Light ", "", "Dark ", "Deep ", "Darkest "};
    static const char* const hue[] = {"red", "orange", "yellow", "green", "cyan", "blue", "purple", "pink", "grey"};
    if (c == 0) return "No paint";
    if (c == 9) return "White";
    if (c == Hotbar::MAX_COLOUR) return "Black";
    std::string n = std::string(tone[(c - 1) / 9]) + hue[(c - 1) % 9];
    if (n[0] >= 'a') n[0] = (char)(n[0] - 'a' + 'A');
    return n;
}

int smallNumber(const std::string& v) {   // 0..999, else -1
    if (v.empty() || v.size() > 3 || v.find_first_not_of("0123456789") != std::string::npos) return -1;
    return std::atoi(v.c_str());
}

std::string blockName(int id) { return id == 0 ? std::string("Air") : Hotbar::label(HotbarSlot::block(id)); }

// What a picked field's row says of its value.
std::string valueName(const eden_net::MpMenuField& f, const std::string& v) {
    const int n = smallNumber(v);
    if (f.type == "block" && n >= 0 && n <= STOCK_BLOCK_MAX) return blockName(n);
    if (f.type == "color" && n >= 0 && n <= Hotbar::MAX_COLOUR) return colourName(n);
    return v;
}

// The form follows its fields: which can be used yet, what is wrong, the command as it will be sent.
void checkForm() {
    State& s = st();
    const std::vector<std::string> v = typed();
    std::string cmd, why, shown, unused;
    int bad = -1, none = -1;
    s.sendOk = eden_net::fillMenuRun(s.item, v, cmd, bad, why);
    eden_net::fillMenuRun(s.item, v, shown, none, unused, true);
    s.command = shown;
    bool gap = false;
    for (size_t i = 0; i < s.fieldRow.size(); ++i) {
        const eden_net::MpMenuField& f = s.item.fields[i];
        const int k = s.fieldRow[i];
        const bool wrong = bad == (int)i && !why.empty();
        s.page.setHint(k, wrong ? why : hintFor(f));
        s.page.setHintColor(k, wrong ? kTextError : kText);
        const bool usable = !gap || s.item.prose(i) || !v[i].empty();   // one with text in it stays, to be emptied
        const std::string says = !picked(f) ? std::string() : !v[i].empty() ? valueName(f, v[i]) : f.optional ? "Optional" : "Choose";
        if (s.page.row(k).enabled != usable || (picked(f) && s.page.row(k).detail != says)) {
            RowList::Row r = s.page.row(k);
            r.enabled = usable;
            if (picked(f)) r.detail = says;
            s.page.setRow(k, r);
        }
        gap = gap || (f.optional && v[i].find_first_not_of(" \t") == std::string::npos);
    }
    const std::string line = "Sends: " + shown;
    if (s.page.row(s.commandRow).title != line) s.page.setRow(s.commandRow, paragraph(line));
    const std::string err = bad < 0 ? why : std::string();
    if (s.page.row(s.errorRow).title != err) {
        RowList::Row r = paragraph(err);
        r.hintColor = kTextError;
        s.page.setRow(s.errorRow, r);
    }
    s.page.setHidden(s.errorRow, err.empty());
}

void openForm(const MpMenuRow& item) {
    State& s = st();
    s.list.blurFields();
    s.item = item;
    s.form = true;
    s.fieldRow.clear();
    std::vector<RowList::Row> rows;
    if (!item.hint.empty()) rows.push_back(paragraph(item.hint));
    for (const eden_net::MpMenuField& f : item.fields) {
        RowList::Row r;
        r.title = f.label;
        if (picked(f)) {
            r.kind = RowList::ITEM;
            r.arrow = true;
        } else {
            r.kind = RowList::FIELD;
            r.placeholder = f.optional ? "Optional" : "";
            r.maxBytes = (int)eden_net::kMenuMaxRun;
        }
        s.fieldRow.push_back((int)rows.size());
        rows.push_back(r);
    }
    s.commandRow = (int)rows.size();
    rows.push_back(paragraph("Sends:"));
    s.errorRow = (int)rows.size();
    rows.push_back(paragraph(""));
    s.values.assign(item.fields.size(), std::string());
    s.picking = -1;
    s.page.setRows(rows);
    for (size_t i = 0; i < item.fields.size(); ++i) {
        TextField* f = s.page.field(s.fieldRow[i]);
        if (!f) continue;
        if (item.fields[i].type == "pin") f->setSecure(true);
        else if (!s.item.prose(i)) f->setKind(EDEN_TEXT_KIND_USERNAME);
    }
    checkForm();
    if (touchFloor() == 0.0f && !eden_pad_in_use() && !s.fieldRow.empty() && s.page.field(s.fieldRow[0])) s.page.field(s.fieldRow[0])->focus();   // as ServerFormMenu
    Focus::restart(g_st);
}

void closePick() {
    State& s = st();
    s.pick.blurFields();
    s.pick.setRows(std::vector<RowList::Row>());
    s.pickValue.clear();
    s.pickIcon.clear();
    s.pickHas.clear();
    s.picking = -1;
}

void closeForm() {
    State& s = st();
    closePick();
    s.values.clear();
    s.page.blurFields();
    s.page.setRows(std::vector<RowList::Row>());   // a typed PIN goes with it
    s.fieldRow.clear();
    s.form = false;
}

// --- the pages a picked field opens ------------------------------------------------------------

const float kPickIcon = 30.0f, kPickIconX = 8.0f;   // OS points, the row's picture and its left margin

// The blocks on the block picker's grid (stock ones: a session has no mod blocks).
std::vector<int> pickableBlocks() {
    std::vector<int> out;
    for (int page = 0; page < NUM_PICKER_PAGES; ++page)
        for (int i = 0; i < Hud::pickerCellCount(page); ++i) {
            const int t = Hud::pickerCell(page, i);   // past STOCK_BLOCK_MAX: a tool
            if (t > 0 && t <= STOCK_BLOCK_MAX && t != TYPE_CUSTOM && std::find(out.begin(), out.end(), t) == out.end()) out.push_back(t);
        }
    return out;
}

std::vector<std::string> playersSeen() {
    std::vector<std::string> out;
    MpWorld::PeerView p;
    for (int i = 0; i < MpWorld::peerCount(); ++i) if (MpWorld::peerView(i, &p)) out.push_back(p.name);
    std::sort(out.begin(), out.end());
    return out;
}

void openPick(int i) {
    State& s = st();
    const eden_net::MpMenuField& f = s.item.fields[(size_t)i];
    const std::string now = s.values[(size_t)i];
    s.page.blurFields();
    s.picking = i;
    s.pickValue.clear();
    s.pickIcon.clear();
    s.pickHas.clear();

    Hud* hud = World::getWorld->hud;
    std::string inHand;
    if (f.type == "block") {
        const HotbarSlot h = hud->blockSlot();
        if (h.kind == HOTBAR_BLOCK && h.mod.empty() && h.type > 0 && h.type <= STOCK_BLOCK_MAX) inHand = std::to_string(h.type);
    } else if (f.type == "color") {
        const int c = hud->mode == MODE_PAINT ? (int)hud->paintColor : hud->block_paintcolor;
        if (c > 0 && c <= Hotbar::MAX_COLOUR) inHand = std::to_string(c);
    }

    std::vector<RowList::Row> rows;
    int at = -1;   // the row to start on: what is chosen, else what is in hand
    auto plain = [&](const RowList::Row& r) {
        rows.push_back(r);
        s.pickValue.push_back("");
        s.pickIcon.push_back(HotbarSlot());
        s.pickHas.push_back(false);
    };
    auto option = [&](const std::string& value, const std::string& title, const HotbarSlot* picture) {
        RowList::Row r;
        r.kind = RowList::ITEM;
        r.title = title;
        const bool chosen = !value.empty() && value == now, held = !value.empty() && value == inHand;
        r.detail = chosen ? "Chosen" : held ? "In hand" : "";
        if (picture) r.pictureH = kPickIcon;
        if (chosen || (held && at < 0)) at = (int)rows.size();
        plain(r);
        s.pickValue.back() = value;
        if (picture) { s.pickIcon.back() = *picture; s.pickHas.back() = true; }
    };

    if (f.type == "player" || f.type == "block") {   // someone offline, or a block the list lacks
        RowList::Row r;
        r.kind = RowList::FIELD;
        r.title = f.type == "player" ? "Name" : "Name or number";
        r.detail = "Use";
        r.maxBytes = (int)eden_net::kMenuMaxRun;
        r.text = now;
        plain(r);
    }
    if (f.optional) option("", "Leave empty", NULL);
    if (f.type == "player") {
        const std::vector<std::string> seen = playersSeen();
        if (seen.empty()) plain(paragraph("You can't see any other player right now."));
        for (const std::string& n : seen) option(n, n, NULL);
    } else if (f.type == "block") {
        const HotbarSlot air;
        option("0", "Air", &air);
        std::vector<int> blocks = pickableBlocks();
        const int held = smallNumber(inHand);
        if (held > 0 && std::find(blocks.begin(), blocks.end(), held) == blocks.end()) blocks.insert(blocks.begin(), held);
        for (int t : blocks) {
            const HotbarSlot b = HotbarSlot::block(t);
            option(std::to_string(t), blockName(t), &b);
        }
    } else if (f.type == "color") {
        const HotbarSlot none;
        option("0", colourName(0), &none);
        for (int c = 1; c <= Hotbar::MAX_COLOUR; ++c) {
            const HotbarSlot p = HotbarSlot::paint(c);
            option(std::to_string(c), colourName(c), &p);
        }
    } else {   // a|b|c
        for (size_t a = 0; a <= f.type.size();) {
            const size_t b = std::min(f.type.find('|', a), f.type.size());
            if (b > a) option(f.type.substr(a, b - a), f.type.substr(a, b - a), NULL);
            a = b + 1;
        }
    }
    s.pick.setRows(rows);
    if (at >= 0) s.pick.showRow(at);
    Focus::restart(g_st);
}

// Back to the form, on the row the page came from.
void leavePick() {
    State& s = st();
    const int row = s.fieldRow[(size_t)s.picking];
    closePick();
    checkForm();
    CGRect at;
    if (s.page.rowRect(row, &at)) Focus::restart(g_st, &at);
    else Focus::restart(g_st);
}

void choose(const std::string& value) {
    State& s = st();
    s.values[(size_t)s.picking] = value;
    leavePick();
}

// The typed box of a player or block page.
void chooseTyped(int row) {
    std::string v = st().pick.field(row)->text();
    const size_t a = v.find_first_not_of(' '), b = v.find_last_not_of(' ');
    if (a != std::string::npos) choose(v.substr(a, b - a + 1));
}

// --- "are you sure" --------------------------------------------------------------------------

void submit(const std::string& cmd, bool moves);

void sureChosen(int chosen) {
    State& s = st();
    const std::string cmd = s.sure;
    s.sure.clear();
    if (chosen == 0 && s.open && !cmd.empty()) submit(cmd, s.sureMoves);
}

// `values` = the form's, "" for a command without fields. Names the player or zone the command is about.
void askSure(const MpMenuRow& item, const std::string& cmd, const std::vector<std::string>& values) {
    State& s = st();
    std::string body;
    for (size_t i = 0; i < item.fields.size() && i < values.size(); ++i) {
        const eden_net::MpMenuField& f = item.fields[i];
        if (values[i].empty() || (f.type != "player" && f.label.find("Zone") == std::string::npos)) continue;
        body += f.label + ": " + values[i] + ". ";
    }
    body += "Sends: " + cmd;
    s.sure = cmd;
    s.sureMoves = item.moves;
    s.sureBody = body;
    static const char* const kButtons[] = {"Send", "Cancel"};
    GLDialog::show((item.text + "?").c_str(), body.c_str(), kButtons, 2, sureChosen);
    GLDialog::setDanger(0);
}

// `cmd` leaves as if typed: echoed, kept in the history, a PIN masked (ChatFeed's rules).
void submit(const std::string& cmd, bool moves) {
    State& s = st();
    s.said.clear();
    const bool sent = ChatFeed::send(cmd) == ChatFeed::SENT;
    if (!sent) s.said.push_back("Not connected to a server.");
    buildStrip();
    if (!sent) return;
    if (moves) { close(); return; }
    if (ChatFeed::holdsPin(cmd)) {   // what the menu offers depends on it; the server takes the two in order
        if (s.form) closeForm();
        if (s.pinRow >= 0) { s.list.blurFields(); s.list.setText(s.pinRow, ""); }
        ask(true);
    }
}

void sendForm() {
    State& s = st();
    checkForm();
    std::string cmd, why;
    int bad = -1;
    const std::vector<std::string> v = typed();
    if (!eden_net::fillMenuRun(s.item, v, cmd, bad, why)) return;
    s.page.blurFields();
    if (s.item.confirm) askSure(s.item, cmd, v);
    else submit(cmd, s.item.moves);
}

void sendPin() {
    State& s = st();
    std::string pin = s.list.field(s.pinRow)->text();
    pin.erase(std::remove(pin.begin(), pin.end(), ' '), pin.end());
    if (!pin.empty()) submit("/login " + pin, false);
}

RowList& shown() { return st().picking >= 0 ? st().pick : st().form ? st().page : st().list; }

const TextField* focusedField() {
    RowList& l = shown();
    for (int i = 0; i < l.count(); ++i) if (l.field(i) && l.field(i)->focused()) return l.field(i);
    return NULL;
}

void layout() {
    State& s = st();
    if (s.form && s.picking < 0) checkForm();
    if (s.labelsU != osPt(1)) {
        s.labelsU = osPt(1);
        s.back.setLabel("Back");
        s.back.sizeToFit();
        s.send.setLabel("Send");
        s.send.setTone(GLW::Button::TONE_POSITIVE);
        s.send.sizeToFit();
        s.titleW = s.tabsW = -1;
    }
    const RailFrame f = railFrame();
    s.panel = f.panel;
    const CGRect& T = f.titlebar;
    s.back.setRect(f.barButton(T.origin.x));
    titlebarHit(s.back);
    s.send.setRect(f.barButton(T.origin.x + T.size.width - s.send.fitWidth()));
    titlebarHit(s.send);
    s.send.setEnabled(s.form && s.picking < 0 && s.sendOk);
    const float side = std::max(s.back.fitWidth(), s.send.fitWidth()) + osPt(8);
    const float tw = std::max((float)osPt(40), (float)T.size.width - 2.0f * side);
    const std::string title = s.picking >= 0 ? s.item.fields[(size_t)s.picking].label : s.form ? s.item.text : s.have && !s.menu.title.empty() ? s.menu.title : std::string("Server menu");
    if (title != s.shownTitle || tw != s.titleW) {
        s.shownTitle = title;
        s.titleW = tw;
        s.title.setClip(tw);
        s.title.set(title.c_str(), TXT_TITLE, UITextAlignmentCenter);
    }
    s.titleY = f.titleY(s.title);

    // No rail: its column and the scrollbar's are the rows'.
    const float left = f.rail.origin.x, right = f.bar.origin.x + f.bar.size.width;
    CGRect C = CGRectMake(left, f.content.origin.y, right - left - barColumn(18), f.content.size.height);
    const int n = (int)s.menu.tabs.size();
    if (!s.form && n >= 2) {   // as ModMenuScreen's
        if (s.tabsW != C.size.width) {
            s.tabsW = C.size.width;
            std::vector<std::string> text;
            const char* labels[GLW_MAX_TABS];
            for (int i = 0; i < n; ++i) text.push_back(fitted(s.menu.tabs[(size_t)i].title, C.size.width / n - osPt(10)));
            for (int i = 0; i < n; ++i) labels[i] = text[(size_t)i].c_str();
            s.tabs.setTabs(labels, n);
        }
        const float h = tok(TOK_BAR_BTN), lower = std::max((float)osPt(3), (touchFloor() - h) * 0.5f);
        s.tabs.setRect(CGRectMake(C.origin.x, C.origin.y + C.size.height - lower - h, C.size.width, h));
        s.tabs.setSelected(s.tab);
        C.size.height -= lower + h + tokGapBelow(h);
    }

    // A keyboard reaching into the panel takes the bottom of it, the answers first (ServerFormMenu's rule).
    const TextField* focus = focusedField();
    float kb = focus ? eden_text_input_keyboard_top() : 0.0f;
    const CGRect safe = safeRect();
    if (kb < 0.0f) kb = safe.origin.y + safe.size.height * 0.5f;
    const float top = (float)(C.origin.y + C.size.height);
    if (kb > s.panel.origin.y) {
        const float bot = std::min(top - osPt(40), std::max((float)C.origin.y, kb + osPt(6)));
        C = CGRectMake(C.origin.x, bot, C.size.width, top - bot);
    }
    const float barX = C.origin.x + C.size.width, barW = barColumn(18);
    s.replies = CGRectMake(0, 0, 0, 0);
    if (s.strip.count() > 0 && kb <= s.panel.origin.y) {
        const float most = floorf(C.size.height * 0.4f);
        s.strip.layout(CGRectMake(C.origin.x, C.origin.y, C.size.width, most), CGRectMake(barX, C.origin.y, barW, most));   // to measure it
        const float h = std::min(most, s.strip.contentHeight());
        s.replies = CGRectMake(C.origin.x, C.origin.y, C.size.width, h);
        s.strip.layout(s.replies, CGRectMake(barX, C.origin.y, barW, h));
        C.origin.y += h + tok(TOK_GUTTER);
        C.size.height -= h + tok(TOK_GUTTER);
    }
    s.content = C;
    const CGRect bar = CGRectMake(barX, C.origin.y, barW, C.size.height);
    RowList& l = shown();
    l.setKeepVisible(s.panel);
    l.layout(C, bar);
    if (focus != s.kbField || kb != s.kbTop) {   // once a change, so the player can still scroll away
        s.kbField = focus;
        s.kbTop = kb;
        if (focus) { l.showRow(l.indexOf(focus)); l.layout(C, bar); }
    }
}

void selectTab(int t) {
    State& s = st();
    if (t < 0 || t >= (int)s.menu.tabs.size() || t == s.tab) return;
    s.list.blurFields();
    s.tab = t;
    buildList();
    layout();
    Focus::restart(g_st);
}

void drainChanges() {
    State& s = st();
    int k;
    RowList::Event ev;
    while (s.open && shown().takeChange(&k, &ev)) {
        if (s.picking >= 0) {
            if (s.pick.field(k)) { if (ev == RowList::EV_COMMIT || ev == RowList::EV_ACTIVATE) chooseTyped(k); }
            else if (ev == RowList::EV_ACTIVATE && k >= 0 && k < (int)s.pickValue.size()) choose(s.pickValue[(size_t)k]);
            return;
        }
        if (s.form) {   // a picked field opens its page; Return goes to the next field to type in, then sends
            const size_t at = (size_t)(std::find(s.fieldRow.begin(), s.fieldRow.end(), k) - s.fieldRow.begin());
            if (ev == RowList::EV_ACTIVATE && at < s.fieldRow.size() && picked(s.item.fields[at])) { openPick((int)at); return; }
            if (ev != RowList::EV_COMMIT) continue;
            checkForm();
            size_t next = at + 1;
            while (next < s.fieldRow.size() && (!s.page.field(s.fieldRow[next]) || !s.page.row(s.fieldRow[next]).enabled)) ++next;
            if (next < s.fieldRow.size()) s.page.field(s.fieldRow[next])->focus();
            else sendForm();
            continue;
        }
        const int item = k >= 0 && k < (int)s.rowItem.size() ? s.rowItem[(size_t)k] : (int)ROW_NONE;
        if (item == ROW_PIN && (ev == RowList::EV_COMMIT || ev == RowList::EV_ACTIVATE)) { sendPin(); return; }
        if (item < 0 || ev != RowList::EV_ACTIVATE) continue;
        const MpMenuRow r = s.menu.tabs[(size_t)s.tab].rows[(size_t)item];
        if (!r.fields.empty()) openForm(r);
        else if (r.confirm) askSure(r, r.run, std::vector<std::string>());
        else submit(r.run, r.moves);
        return;
    }
}

}  // namespace

bool offered() { return MpWorld::active() && MpWorld::link() && MpWorld::link()->offersMenu(); }
bool isOpen() { return g_st && g_st->open; }

bool asksFor(const std::string& l) {
    const size_t a = l.find_first_not_of(' ');
    return a != std::string::npos && l.compare(a, 5, "/emod") == 0 && l.find_first_not_of(' ', a + 5) == std::string::npos;
}

bool open() {
    World* w = World::getWorld;
    if (!offered() || !w || w->game_mode != GAME_MODE_PLAY || !w->menu) return false;
    if (isOpen()) return true;
    if (w->menu->showsettings || GLDialog::active() || eden_hud_in_menu() || ModMenuScreen::isOpen()) return false;
    if (w->menu->showconsole && w->menu->console) w->menu->console->close();   // one screen owns the input
    State& s = st();
    s.open = true;
    s.said.clear();
    s.touchTabs = -1;
    s.kbField = NULL;
    if (nowMs() - s.askedMs > answerMs) s.askedMs = 0;   // given up on while the screen was closed
    ask(false);
    buildList();
    buildStrip();
    layout();
    Focus::restart(g_st);
    return true;
}

void close() {
    if (!isOpen()) return;
    State& s = *g_st;
    // Our own question goes with us; another dialog that replaced it (the lost connection's) stays.
    if (!s.sure.empty() && GLDialog::active() && GLDialog::bodyText() && s.sureBody == GLDialog::bodyText()) GLDialog::dismiss();
    s.sure.clear();
    closeForm();
    s.list.blurFields();
    if (s.pinRow >= 0) s.list.setText(s.pinRow, "");
    s.list.cancelTouches();
    s.strip.cancelTouches();
    s.back.setPressed(false);
    s.send.setPressed(false);
    s.tabs.setHeld(-1);
    s.open = false;
    if (Input::getInput()) Input::getInput()->clearAll();   // a live touch must not land on the HUD
}

void toggle() { if (isOpen()) close(); else open(); }

void back() {
    if (!isOpen()) return;
    if (!g_st->form) { close(); return; }
    if (g_st->picking >= 0) { leavePick(); return; }
    CGRect at;
    int row = -1;   // the row that opened it
    for (size_t k = 0; k < g_st->rowItem.size(); ++k)
        if (g_st->rowItem[k] >= 0 && g_st->menu.tabs[(size_t)g_st->tab].rows[(size_t)g_st->rowItem[k]].run == g_st->item.run) row = (int)k;
    closeForm();
    layout();
    if (row >= 0 && g_st->list.rowRect(row, &at)) Focus::restart(g_st, &at);
    else Focus::restart(g_st);
}

void reset() {
    close();
    if (!g_st) return;
    State& s = *g_st;
    s.have = s.late = false;
    s.menu = MpMenu();
    s.tab = 0;
    s.askedMs = 0;
    s.said.clear();
}

void setMenu(const MpMenu& m) {
    State& s = st();
    const bool same = s.have && s.menu == m, wasLate = s.late;
    s.askedMs = 0;
    s.late = false;
    if (!same) {   // else leave the rows, the scroll and a half-typed PIN alone
        const std::string was = s.have && s.tab < (int)s.menu.tabs.size() ? s.menu.tabs[(size_t)s.tab].title : std::string();
        s.menu = m;
        s.have = true;
        s.tab = 0;
        for (size_t t = 0; t < m.tabs.size(); ++t) if (m.tabs[t].title == was) s.tab = (int)t;
        s.tabsW = -1;
        if (s.open) buildList();
    }
    if (s.open && (wasLate || !same)) buildStrip();
}

void reply(const std::string& line) {
    if (!isOpen()) return;
    State& s = *g_st;
    if (s.said.size() >= kMaxReplies) return;   // the chat has them all
    s.said.push_back(line);
    buildStrip();
}

std::string notice() {
    if (!g_st) return "";
    if (g_st->late) return g_st->have ? "The server didn't answer, so this menu may be old." : "The server didn't answer. Go back and try again.";
    return g_st->have ? "" : "Asking the server for its menu...";
}

void update(float etime) {
    if (!isOpen()) return;
    if (!offered()) { close(); return; }
    State& s = *g_st;
    if (s.askedMs && nowMs() - s.askedMs > answerMs) {
        s.askedMs = 0;
        s.late = true;
        setNotice();
        buildStrip();
    }
    shown().update(etime);
    s.strip.update(etime);
    layout();
    if (float wheel = eden_ui_take_scroll()) {
        float px = 0, py = 0;   // a controller's highlight scrolls the rows, so its stick is for the answers
        const CGRect& r = s.replies;
        const bool over = r.size.height > 0 && (eden_pad_in_use() || (eden_ui_pointer(&px, &py) && px >= r.origin.x && px < r.origin.x + r.size.width &&
                                                                       py >= r.origin.y && py < r.origin.y + r.size.height));
        if (over) s.strip.scrollBy(-wheel);
        else shown().scrollBy(-wheel);
    }
    itouch* touches = Input::getInput()->getTouches();
    for (int i = 0; i < MAX_TOUCHES && s.open; i++) {
        itouch& t = touches[i];
        RowList& l = shown();
        if (t.inuse == 0 && t.down == M_DOWN) {   // every touch is this screen's while it is open
            t.inuse = usage_id;
            const CGRect& r = s.replies;
            if (s.back.hit(t.mx, t.my)) s.back.setPressed(true);
            else if (s.form && s.picking < 0 && s.send.hit(t.mx, t.my)) s.send.setPressed(true);
            else if (!s.form && s.menu.tabs.size() >= 2 && s.touchTabs < 0 && s.tabs.hit(t.mx, t.my) >= 0) { s.touchTabs = i; s.tabs.setHeld(s.tabs.hit(t.mx, t.my)); }
            else if (r.size.height > 0 && t.my < r.origin.y + r.size.height) s.strip.touchDown(i, t.mx, t.my);
            else l.touchDown(i, t.mx, t.my);
        }
        if (t.inuse != usage_id) continue;
        if (t.down == M_DOWN) {
            if (i == s.touchTabs) s.tabs.setHeld(s.tabs.hit(t.mx, t.my));
            else if (s.strip.owns(i)) s.strip.touchHeld(i, t.mx, t.my);
            else if (l.owns(i)) l.touchHeld(i, t.mx, t.my);
        }
        if (t.down != M_RELEASE) continue;
        const float mx = t.mx, my = t.my;
        t.inuse = 0;
        t.down = M_NONE;
        if (i == s.touchTabs) {
            s.touchTabs = -1;
            s.tabs.setHeld(-1);
            selectTab(s.tabs.hit(mx, my));
            continue;
        }
        if (s.strip.owns(i)) { s.strip.touchUp(i, mx, my); continue; }
        const bool goBack = s.back.pressed() && s.back.hit(mx, my), goSend = s.send.pressed() && s.send.hit(mx, my);
        if (!l.owns(i)) { s.back.setPressed(false); s.send.setPressed(false); }
        if (goBack) { back(); return; }
        if (goSend) { sendForm(); return; }
        if (l.owns(i)) l.touchUp(i, mx, my);
        else l.blurFields();
    }
    drainChanges();
}

void render() {
    if (!isOpen()) return;
    State& s = *g_st;
    layout();
    begin2D();
    const bool sends = s.form && s.picking < 0;
    Focus::screen(g_st, sends ? &s.send : NULL, true);
    if (sends) Focus::hint(Focus::PAD_X, "Send", &s.send);
    fill(CGRectMake(0, 0, SCREEN_WIDTH, SCREEN_HEIGHT), kScrim);
    bevel(s.panel, BEVEL_WINDOW);
    titlebarFace(s.panel);
    s.back.render();
    if (sends) s.send.render();
    s.title.drawCentered(s.panel.origin.x + s.panel.size.width * 0.5f, s.titleY, kText);
    if (!s.form && s.menu.tabs.size() >= 2) s.tabs.render();
    shown().render();
    if (s.picking >= 0) {   // blocks and paint beside their names
        clipTo(s.content);
        const float side = osPt(kPickIcon);
        for (size_t k = 0; k < s.pickHas.size(); ++k) {
            CGRect r;
            if (!s.pickHas[k] || !s.pick.rowRect((int)k, &r)) continue;
            Hud::drawSlotIcon(s.pickIcon[k], CGRectMake(r.origin.x + osPt(kPickIconX), r.origin.y + (r.size.height - side) * 0.5f, side, side));
        }
        Pen::textured(false);
        Pen::color(1.0f, 1.0f, 1.0f, 1.0f);
        Pen::blend(true);
        Pen::blendFunc(R::B_ALPHA);
        clipOff();
    }
    if (s.replies.size.height > 0) s.strip.render();
    end2D();
}

void renderButton(CGRect r, bool pressed) {   // inside the HUD's bracket, as its other art buttons
    Pen::textured(true);
    if (pressed) Pen::color(0.7f, 0.7f, 0.7f, 1.0f);
    else Pen::color(1.0f, 1.0f, 1.0f, 1.0f);
    Resources::getResources->getArtTex(ART_SERVER_MENU)->drawInRect(r);
    Pen::color(1.0f, 1.0f, 1.0f, 1.0f);
}

// --- harness ---------------------------------------------------------------------------------
CGRect controlRect(const char* which) {
    CGRect r = CGRectMake(0, 0, 0, 0);
    if (!isOpen()) return r;
    layout();
    State& s = *g_st;
    if (!std::strcmp(which, "back")) return s.back.rect();
    if (!std::strcmp(which, "send") && s.form) return s.send.rect();
    if (!std::strcmp(which, "panel")) return s.panel;
    if (!std::strcmp(which, "content")) return s.content;
    if (!std::strcmp(which, "replies")) return s.replies;
    if (!std::strcmp(which, "use") && s.picking >= 0 && s.pick.field(0)) { s.pick.showRow(0); layout(); s.pick.buttonRect(0, &r); }
    if (!std::strcmp(which, "pin") && !s.form && s.pinRow >= 0) { s.list.showRow(s.pinRow); layout(); s.list.buttonRect(s.pinRow, &r); }
    return r;
}
CGRect tabRect(int t) {
    if (!isOpen() || g_st->form || t < 0 || t >= (int)g_st->menu.tabs.size() || g_st->menu.tabs.size() < 2) return CGRectMake(0, 0, 0, 0);
    layout();
    return g_st->tabs.tabRect(t);
}
int tab() { return g_st ? g_st->tab : 0; }
bool onForm() { return isOpen() && g_st->form && g_st->picking < 0; }
bool picking() { return isOpen() && g_st->picking >= 0; }
int rowCount() { return isOpen() ? shown().count() : 0; }
std::string rowTitle(int k) { return k >= 0 && k < rowCount() ? shown().row(k).title : std::string(); }
int rowOf(const char* title) {
    for (int k = 0; k < rowCount(); ++k) if (rowTitle(k) == title) return k;
    return -1;
}
bool rowRect(int k, CGRect* r) {
    if (k < 0 || k >= rowCount()) return false;
    layout();
    shown().showRow(k);
    layout();
    return shown().rowRect(k, r);
}
TextField* field(int i) {
    if (!isOpen()) return NULL;
    State& s = *g_st;
    if (s.picking >= 0) return i == 0 ? s.pick.field(0) : NULL;
    if (!s.form) return i == 0 && s.pinRow >= 0 ? s.list.field(s.pinRow) : NULL;
    return i >= 0 && i < (int)s.fieldRow.size() ? s.page.field(s.fieldRow[(size_t)i]) : NULL;
}
bool sendEnabled() { if (!onForm()) return false; checkForm(); return g_st->sendOk; }
std::string shownCommand() { if (!onForm()) return ""; checkForm(); return g_st->command; }
std::string replies() {
    std::string out;
    if (isOpen()) for (const std::string& l : g_st->said) out += l + "\n";
    return out;
}

}  // namespace ServerMenu
