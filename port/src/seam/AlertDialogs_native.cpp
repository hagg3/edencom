// AlertDialogs_native.cpp — the engine's modal questions (Classes/Alert.h) as GLDialogs: the
// world-type/height prompt, Warp home, Delete world, Delete original, Convert height. They stand in
// for the stock Alert.mm UIAlertViews, which no target builds. (Named seam_link_stubs_native.cpp
// until the dead ShareUtil/SharedList/ShareMenu/VKeyboard stubs went; the web twin
// web-port-final:web/src/seam/seam_link_stubs.mm is history: docs/web-port-archive.md.)

#include "../../../port/src/shim/foundation/eden_base.h"
#include "../../../port/src/shim/foundation/eden_image.h"

#include "../../../Classes/FileManager.h"
#include "../../../Classes/Alert.h"
#include "../../../Classes/World.h"
#include "../../../Classes/Menu.h"
#include "../../../Classes/Hud.h"
#include "../../../Classes/GLDialog.h"

#include <cstdio>

// =============================================================================================
// Alert  (Classes/Alert.mm, excluded) — Stage 2 gives these the engine's GL UI
// =============================================================================================
// Defined in port/src/seam/Menu.cpp, which the native target also compiles: the New World
// screen's pending choices (one-shot "take" semantics, -1 = none).
extern "C" int  eden_menu_take_pending_world_type(void);
extern "C" int  eden_menu_take_pending_world_height(void);
extern "C" void eden_menu_set_pending_world_height(int height);

extern "C" void eden_world_type_choice(int flat) {
    // Same call Alert.mm's PAlert delegate made for buttonIndex 0 ("Flat") / 1 ("Normal"):
    // Menu::a_genFlat(BOOL) sets fm->genflat and does loading++ (3->4), unblocking loadWorld().
    World::getWorld->menu->a_genFlat(flat ? true : false);
}

// --- the world-type + height prompt, as a chained pair of GLDialogs (Phase N Stage 2.5) --------
// Menu::render() parks `loading` at 3 waiting for eden_world_type_choice(); nothing else advances
// it, so BOTH dialogs must always terminate in that call — a dialog that never answers is an
// unrecoverable "loading forever" hang.
static int  s_worldFlat = 0;
static bool s_heightAlreadyChosen = false;

// S.5e (the user, 2026-10-10): New Dawn 256 is the default, so it is button 0, the first cell of the
// grid; Classic 64 (the old default) is second.
static void wt_height_cb(int j) {
    if (!s_heightAlreadyChosen)
        eden_menu_set_pending_world_height(j == 0 ? 256 : 64);  // consumed by probeWorldHeight()
    eden_world_type_choice(s_worldFlat);
}

static void wt_type_cb(int i) {
    s_worldFlat = (i == 0) ? 1 : 0;                 // button 0 = "Flat", 1 = "Normal"
    if (s_heightAlreadyChosen) { wt_height_cb(0); return; }
    static const char* const kHeight[] = { "New Dawn 256", "Classic 64" };
    GLDialog::show("Choose height format",
                   "How tall the world is. Classic matches the shipped game; New Dawn is taller "
                   "and its saves are bigger.", kHeight, 2, wt_height_cb);
}

void showAlertWorldType() {
    int pendingType = eden_menu_take_pending_world_type();

    // Peek the pending height (take() clears it, so put it back for probeWorldHeight()).
    int pendingHeight = eden_menu_take_pending_world_height();
    s_heightAlreadyChosen = (pendingHeight >= 0);
    if (s_heightAlreadyChosen) eden_menu_set_pending_world_height(pendingHeight);

    if (pendingType >= 0) { s_worldFlat = pendingType; wt_type_cb(pendingType ? 0 : 1); return; }

    static const char* const kType[] = { "Flat", "Normal" };
    GLDialog::show("Choose world type",
                   "Normal is the generated landscape. Flat is an empty building slab.",
                   kType, 2, wt_type_cb);
}

// The in-game ESC menu's "home" button (Classes/Hud.cpp). Nothing in the engine waits on the
// answer, so the async GL dialog is a faithful stand-in for the old UIAlertView.
// Cancel is LAST because GLDialog lays buttons out in two columns and spans an odd final one
// across both — which is exactly the mockup's full-width Cancel row (design-system.md,
// "Alert-2Stack"). Reordering these three is therefore a layout change, not just a copy change.
static void home_cb(int i) {
    if      (i == 0) World::getWorld->hud->asetHome();   // "Set Current Location as Home"
    else if (i == 1) World::getWorld->hud->awarpHome();  // "Warp home"
    // i == 2 ("Cancel"): nothing.
}

void showAlertWarpHome() {
    static const char* const kHome[] = { "Set home here", "Warp home", "Cancel" };   // ui-label
    GLDialog::show("Home menu", "Both options save the world file first.", kHome, 3, home_cb);
}

// Stage 5.6: a real confirmation. It was a no-op ("not confirming a delete is the non-destructive
// default"), which made the main menu's Delete do nothing on native at all. The callback is
// Alert.mm's delegate for this alert: button 0 runs Menu::a_deleteConfirm() on the selected
// world, Cancel runs a_deleteCancel(). Nothing waits on the answer (no `loading` is parked).
// The body names the world; "Delete" first and Cancel LAST, the full-width row (see above).
static void delete_cb(int i) {
    Menu* m = World::getWorld ? World::getWorld->menu : NULL;
    if (!m) return;
    if (i == 0 && m->selected_world) m->a_deleteConfirm();
    else m->a_deleteCancel();
}

void showAlertDeleteConfirm(const char *name) {
    static const char* const kDelete[] = { "Delete", "Cancel" };
    static char body[160];
    std::snprintf(body, sizeof(body), "\"%s\" will be deleted from this device. This can't be undone.",
                  name ? name : "This world");
    GLDialog::show("Delete world?", body, kDelete, 2, delete_cb);
    GLDialog::setDanger(0);   // UX.4 (P2)
}

// Stage S / S.5: the question after a `.eden` was converted to an `.emod`. "Delete" removes the
// original (FileManager::resolveOriginal(TRUE)); "Keep" leaves it, where the world list hides it
// because it is paired with the `.emod`. Cancel/Escape is the LAST button, so it keeps (the safe
// answer). Nothing waits on it.
static void delete_original_cb(int i) {
    if (World::getWorld && World::getWorld->fm) World::getWorld->fm->resolveOriginal(i == 0 ? true : false);
}

void showAlertDeleteOriginal(const char *edenName) {
    static const char* const kButtons[] = { "Delete original", "Keep it" };
    static char body[240];
    std::snprintf(body, sizeof(body),
                  "\"%s\" was converted to the smaller .emod format. The original .eden is still on "
                  "this device. Delete it?", edenName ? edenName : "This world");
    GLDialog::show("World converted", body, kButtons, 2, delete_original_cb);
}

// Stage S / S.5e: before a conversion, with Settings' "Upgrade 64z worlds to 256z when converting"
// on. Three buttons, Cancel LAST (the full-width row): World::loadWorld waits on
// FileManager::answerConvertHeight and backs out to the menu on Cancel. A 256z source never asks.
// dismiss() (no callback) would leave it waiting, as it would any loading-screen dialog.
static void convert_height_cb(int i) {
    if (World::getWorld && World::getWorld->fm) World::getWorld->fm->answerConvertHeight(i == 0 ? 1 : (i == 1 ? 0 : -1));
}

void showAlertConvertHeight(const char *edenName, bool known64) {
    static const char* const kButtons[] = { "Upgrade to 256", "Keep 64", "Cancel" };
    static char body[320];
    std::snprintf(body, sizeof(body),
                  known64 ? "\"%s\" is a Classic 64-tall world. Converting it to .emod can also make it New Dawn "
                            "256-tall: the same blocks, with room to build up to y 255. Uses more memory while it is open."
                          : "If \"%s\" is a Classic 64-tall world, converting it to .emod can also make it New Dawn "
                            "256-tall: the same blocks, with room to build up to y 255. Uses more memory while it is open.",
                  edenName ? edenName : "This world");
    GLDialog::show("Convert world", body, kButtons, 3, convert_height_cb);
}

// =============================================================================================
// SUPPORTS_OGL2  (Classes/EAGLView.mm, excluded)
// =============================================================================================
// FALSE for the same reason as on web, and it is a choice rather than caution: the shim presents
// ES 1.1 fixed-function, so from the engine's point of view there is no ES2 path. TRUE would send
// Hud.cpp/Resources.cpp down code the shim does not implement.
bool SUPPORTS_OGL2 = false;
