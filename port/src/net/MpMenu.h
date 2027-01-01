// MpMenu.h: the menu a server describes as data (docs/networking.md "The server menu"): the reader that turns its lines into plain
// data, on the network thread, and the forms its commands may have. A server means harm until shown otherwise: a menu
// over a cap is dropped whole, and an item can only ever be a `/` command.
#pragma once
#include <algorithm>
#include <cstddef>
#include <string>
#include <vector>

#include "WireText.h"

namespace eden_net {

constexpr size_t kMenuMaxTabs = 8, kMenuMaxTabRows = 48, kMenuMaxRows = 160;
constexpr size_t kMenuMaxLabel = 40, kMenuMaxText = 200, kMenuMaxRun = 256;   // bytes; a chat line is cut at 256 too
constexpr size_t kMenuMaxLine = 1024, kMenuMaxBytes = 32 * 1024;              // with the line ends

struct MpMenuField {
    std::string label, type;            // player, block, color, number, word, text, pin, or a|b|c; any other is a text field
    bool optional = false;
    bool operator==(const MpMenuField&) const = default;
    bool choice() const { return type.find('|') != std::string::npos; }
};

struct MpMenuRow {
    std::string text;                   // a line to read, or an item's label
    std::string hint, run;              // run: "" = a line to read
    bool moves = false, confirm = false;
    std::vector<std::string> words;     // run's words after the command itself; "" where the next field goes
    std::vector<MpMenuField> fields;
    bool operator==(const MpMenuRow&) const = default;
    std::string verb() const { return run.substr(0, run.find(' ')); }
    // Free text, spaces and all: only ever the last field.
    bool prose(size_t i) const {
        const std::string& t = fields[i].type;
        if (t == "text") return true;
        return i + 1 == fields.size() && words.back().empty() && !fields[i].choice() && t != "player" && t != "block" && t != "color" &&
               t != "number" && t != "word" && t != "pin";
    }
};

struct MpMenuTab {
    std::string title;
    std::vector<MpMenuRow> rows;
    bool operator==(const MpMenuTab&) const = default;
};

struct MpMenu {
    enum Login { None, Needed, Done };
    std::string title;
    int level = 0;
    Login login = None;
    bool frozen = false;
    std::vector<MpMenuTab> tabs;
    bool operator==(const MpMenu&) const = default;
    size_t bytes() const {              // what it holds, for the queue's cap
        size_t n = sizeof *this + title.size();
        for (const MpMenuTab& t : tabs) {
            n += sizeof t + t.title.size();
            for (const MpMenuRow& r : t.rows) {
                n += sizeof r + r.text.size() + r.hint.size() + 2 * r.run.size() + r.words.size() * sizeof(std::string);
                n += r.fields.size() * sizeof(MpMenuField);
            }
        }
        return n;
    }
};

// `/warn {Player:player} {Warning:text}` into words and fields. FALSE: not a command that can be filled in and sent.
inline bool parseMenuRun(const std::string& run, MpMenuRow& r) {
    if (run.size() < 2 || run[0] != '/' || run.size() > kMenuMaxRun) return false;
    r.run = run;
    r.words.clear();
    r.fields.clear();
    bool verb = false;
    for (size_t i = 0; i < run.size();) {
        if (run[i] == ' ') { ++i; continue; }
        const bool opt = !r.fields.empty() && r.fields.back().optional;
        if (!r.fields.empty() && r.fields.back().type == "text") return false;
        if (run[i] == '{') {
            const size_t end = run.find('}', i);
            if (!verb || end == std::string::npos || (end + 1 < run.size() && run[end + 1] != ' ')) return false;
            const std::string in = run.substr(i + 1, end - i - 1);
            const size_t colon = in.rfind(':');
            if (colon == std::string::npos || colon == 0 || in.find('{') != std::string::npos) return false;
            MpMenuField f;
            f.label = in.substr(0, colon);
            f.type = in.substr(colon + 1);
            if (!f.type.empty() && f.type.back() == '?') { f.optional = true; f.type.pop_back(); }
            if (f.type.empty() || (opt && !f.optional)) return false;
            r.fields.push_back(f);
            r.words.push_back("");
            i = end + 1;
        } else {
            const size_t end = std::min(run.find(' ', i), run.size());
            const std::string w = run.substr(i, end - i);
            if (opt || w.find_first_of("{}") != std::string::npos) return false;
            if (verb) r.words.push_back(w);
            verb = true;
            i = end;
        }
    }
    return true;
}

// The command a form makes of what was typed, one value per field. FALSE: it can't be sent yet; `bad` is the field to
// blame (-1 = the whole line) and `why` a sentence for it, "" when something is only still empty.
// `mask`: a PIN as stars, for showing.
inline bool fillMenuRun(const MpMenuRow& r, const std::vector<std::string>& typed, std::string& cmd, int& bad, std::string& why, bool mask = false) {
    cmd = r.verb();
    bad = -1;
    why.clear();
    bool ok = true;
    std::string gap;                    // the first optional field left empty: the command ends there
    auto blame = [&](size_t i, const std::string& s) { if (ok || (why.empty() && !s.empty())) { bad = (int)i; why = s; } ok = false; };
    size_t i = 0;
    for (const std::string& w : r.words) {
        if (!w.empty()) { cmd += " " + w; continue; }
        const MpMenuField& f = r.fields[i];
        std::string v = i < typed.size() ? typed[i] : std::string();
        const size_t a = v.find_first_not_of(" \t"), b = v.find_last_not_of(" \t");
        v = a == std::string::npos ? std::string() : v.substr(a, b - a + 1);
        const size_t at = i++;
        if (v.empty()) {
            if (!f.optional) { cmd += " <" + f.label + ">"; blame(at, ""); }
            else if (gap.empty()) gap = f.label;
            continue;
        }
        if (!r.prose(at)) {
            if (!gap.empty()) { blame(at, "Fill in " + gap + " first."); continue; }
            if (f.choice()) {
                if (v.find('|') != std::string::npos || ("|" + f.type + "|").find("|" + v + "|") == std::string::npos) blame(at, "Not one of the choices.");
            } else if (v.find_first_of(" \t") != std::string::npos) blame(at, "No spaces here.");
            else if (f.type == "number") {
                const size_t d = v[0] == '~' ? 1 : 0, n = d + (d < v.size() && v[d] == '-' ? 1 : 0);
                const bool digits = v.find_first_not_of("0123456789.", n) == std::string::npos && v.find('.') == v.rfind('.') &&
                                    v.find_first_of("0123456789", n) != std::string::npos;
                if (!digits && v != "~") blame(at, "A number goes here.");
            }
        }
        cmd += " " + (mask && f.type == "pin" ? std::string("****") : v);
    }
    if (cmd.size() > kMenuMaxRun) { ok = false; bad = -1; why = "Too long: " + std::to_string(cmd.size()) + " of " + std::to_string(kMenuMaxRun) + " characters."; }
    return ok;
}

// The lines between `EMOD:menu:begin` and `end`. One menu at a time: a new begin, or a cap passed, drops the unfinished one.
class MpMenuReader {
public:
    void reset() { open_ = false; m_ = MpMenu(); }
    // One `EMOD:menu:…` line. TRUE: it finished a menu, now in `out`.
    bool line(const std::string& l, MpMenu& out) {
        const size_t from = sizeof("EMOD:menu:") - 1;
        std::vector<std::string> f;     // the kind, then key=value
        for (size_t a = from; a <= l.size();) {
            const size_t b = std::min(l.find('\t', a), l.size());
            f.push_back(l.substr(a, b - a));
            a = b + 1;
        }
        if (f.empty()) return false;
        if (f[0] == "begin") { reset(); open_ = true; bytes_ = rows_ = 0; }
        if (!open_) return false;
        bytes_ += l.size() + 1;
        if (l.size() > kMenuMaxLine || bytes_ > kMenuMaxBytes) { reset(); return false; }
        bool fits = true;
        auto get = [&](const char* key, size_t cap) {
            const std::string k = std::string(key) + "=";
            for (size_t i = 1; i < f.size(); ++i) {
                if (f[i].compare(0, k.size(), k) != 0) continue;
                if (f[i].size() - k.size() > cap) fits = false;
                return cleanText(f[i].substr(k.size()), cap);
            }
            return std::string();
        };
        if (f[0] == "begin") {
            m_.title = get("title", kMenuMaxLabel);
            const std::string lv = get("level", 8), lo = get("login", 16);
            if (lv.size() == 1 && lv[0] >= '0' && lv[0] <= '9') m_.level = lv[0] - '0';
            m_.login = lo == "needed" ? MpMenu::Needed : lo == "done" ? MpMenu::Done : MpMenu::None;
            m_.frozen = get("frozen", 8) == "1";
        } else if (f[0] == "tab") {
            m_.tabs.emplace_back();
            m_.tabs.back().title = get("title", kMenuMaxLabel);
            inTab_ = 0;
            fits = fits && m_.tabs.size() <= kMenuMaxTabs;
        } else if (f[0] == "text" || f[0] == "item") {
            if (m_.tabs.empty()) return false;
            MpMenuRow r;
            bool good = true;
            if (f[0] == "text") r.text = get("text", kMenuMaxText);
            else {
                r.text = get("label", kMenuMaxLabel);
                r.hint = get("hint", kMenuMaxText);
                good = parseMenuRun(get("run", kMenuMaxRun), r);
                const std::string fl = "," + get("flags", kMenuMaxText) + ",";
                r.moves = fl.find(",moves,") != std::string::npos;
                r.confirm = fl.find(",confirm,") != std::string::npos;
            }
            fits = fits && ++rows_ <= kMenuMaxRows && ++inTab_ <= kMenuMaxTabRows;
            if (good && fits && !r.text.empty()) m_.tabs.back().rows.push_back(std::move(r));
        } else if (f[0] == "end") {
            out = std::move(m_);
            reset();
            return true;
        }
        if (!fits) reset();
        return false;
    }

private:
    bool open_ = false;
    size_t bytes_ = 0, rows_ = 0, inTab_ = 0;
    MpMenu m_;
};

}  // namespace eden_net
