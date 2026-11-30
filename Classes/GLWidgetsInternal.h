//
//  GLWidgetsInternal.h
//  File-scope state and helpers shared by GLWidgets.cpp and the files split from it (GLWidgetsDebug,
//  GLWidgetsRowList, GLWidgetsTextField, GLWidgetsFocus). Not for use outside those files.
//
#pragma once
#include "GLWidgets.h"

namespace GLW {

// Layout recorder (GLWidgetsDebug.cpp): what every control's render() reports.
extern bool g_dbgRec;
void debugRecord(const char* what, CGRect r);
void debugRecordHit(const char* what, CGRect art, CGRect hit);
void debugRecordText(const char* text, int face, float pt);

static const Color kPlaceholder = { 0.0f, 0.0f, 0.0f, 0.5f };   // --eden-text-placeholder

// Core helpers (GLWidgets.cpp) the split files draw with.
float osK();
float textFloorOs(int face);
Color C(unsigned int hex, float a = 1.0f);
void border(CGRect r, float t, Color c);
bool inRect(CGRect r, float x, float y);
// A hit box: the explicit one if a screen set it, else the drawn rect.
inline bool inBox(CGRect drawn, CGRect hitBox, float x, float y) {
    const CGRect r = (hitBox.size.width > 0.0f && hitBox.size.height > 0.0f) ? hitBox : drawn;
    return x >= r.origin.x && x <= r.origin.x + r.size.width &&
           y >= r.origin.y && y <= r.origin.y + r.size.height;
}

// Focus + hover (GLWidgetsFocus.cpp): what the controls' render() calls.
enum { FI_BUTTON, FI_TAB, FI_TOGGLE, FI_SLIDER, FI_STEPPER, FI_ROW, FI_FIELD };
void focusAdd(const void* obj, int sub, int kind, CGRect r, bool sel = false, float ax = 0.0f, float bx = 0.0f);
void focusRing(const void* obj, int sub, CGRect r, bool inset = false);
void focusScroll(const void* sv, CGRect bar, bool up, bool down);
bool hoverAt(CGRect drawn, CGRect hitBox);
extern const void* s_focusGroup;   // set by a TabRail / IconRail around its tiles: one Tab stop
extern int s_focusSuppress;        // > 0 inside a Stepper: its two buttons are not stops of their own
extern TextField* s_focused;       // the TextField with the caret

}  // namespace GLW
