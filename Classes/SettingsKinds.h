//  SettingsKinds.h: the row kinds, row scopes and option-list parsing that Settings.cpp (the model),
//  SettingsMenu.cpp (the GL screen) and Console.cpp (the cvars) share.
#ifndef SETTINGS_KINDS_H
#define SETTINGS_KINDS_H

#include <string>
#include <vector>

// KIND_KEY is the model's only (a key-binding row); KIND_TEXT and up are never cvars of their own; KIND_CVAR shows a
// console variable owned elsewhere (its `options` names it); KIND_ACTION is reserved for a button row.
enum { KIND_TOGGLE = 0, KIND_RANGE = 1, KIND_ENUM = 2, KIND_KEY = 3, KIND_TEXT = 4, KIND_PAGE = 5, KIND_HEADING = 6, KIND_CVAR = 7, KIND_ACTION = 8 };
// When the GL screen shows a row: SCOPE_WORLD needs a world in play, SCOPE_NO_WORLD stands in for it on the title screen.
enum { SCOPE_ALWAYS = 0, SCOPE_WORLD = 1, SCOPE_NO_WORLD = 2 };

// A KIND_ENUM row's `options`: comma-separated labels ("Auto,Touch,Keyboard+Mouse"); "" or null is no options.
inline std::vector<std::string> optionList(const char* s) {
    std::vector<std::string> r;
    if (!s || !*s) return r;
    std::string cur;
    for (const char* p = s; *p; ++p) {
        if (*p == ',') { r.push_back(cur); cur.clear(); } else cur += *p;
    }
    r.push_back(cur);
    return r;
}

#endif
