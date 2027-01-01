//
//  ServerMenu.h
//  Emod -- MPR.10a: the menu a server offers (docs/networking.md "The server menu", docs/ui.md "The server menu").
//
//  The server describes tabs, lines and commands as data (port/src/net/MpMenu.h); this screen asks for it with `/emod` and
//  draws it on the shared kit: railFrame(), a TabRail, a RowList. A command without fields is sent on tap, one with
//  fields opens a form page. A player, block, colour or choice is picked from a page of its own, and what the server
//  flags `confirm` is asked about in a GLDialog first. What is sent is an ordinary chat command, so the menu can do
//  nothing the player could not type. Under the rows, the server's answers since the last tap.
//
//  The world runs behind it and it claims every touch and key, as the Console and ModMenuScreen do. Only while the
//  link says the server agreed on `menu` (MpWorld::Link::offersMenu); without that nothing here sends a byte.
//
#ifndef Eden_ServerMenu_h
#define Eden_ServerMenu_h

#include "GLWidgets.h"
#include "port/src/net/MpMenu.h"
#include <string>

namespace ServerMenu {

bool offered();                      // the HUD button and the key are there
bool open();                         // asks the server and shows what it said last time; false = not now
void close();
void toggle();                       // the `serverMenu` key
void back();                         // Back / Escape: a form's list, else closes
bool isOpen();
void reset();                        // a new session: forgets the last server's menu
bool asksFor(const std::string& chatLine);   // a typed `/emod`

// From the link.
void setMenu(const eden_net::MpMenu& m);
void reply(const std::string& line);         // an answer to a command

void update(float etime);            // World::update, the Console's slot
void render();                       // over the HUD
void renderButton(CGRect r, bool pressed);   // Hud::render

// Harness: point space, y up. controlRect: "back", "send", "panel", "content", "replies", "pin" (its Log in button), "use" (a picker's typed box).
CGRect controlRect(const char* which);
CGRect tabRect(int t);
int    tab();
bool   onForm();
bool picking();                               // a field's page of choices is up
int    rowCount();                           // of the page shown
std::string rowTitle(int row);
int    rowOf(const char* title);             // -1 = none
bool   rowRect(int row, CGRect* r);          // scrolled into view first
GLW::TextField* field(int i);                // the form's (NULL: picked); on the list 0 = the PIN's, on a picker 0 = the typed box
bool   sendEnabled();
std::string shownCommand();                  // the form's, as it says it
std::string replies();                       // the strip's lines
std::string notice();                        // what stands in place of a menu, or says it may be old
extern int answerMs;                         // how long the server has (3000)

}  // namespace ServerMenu

#endif
