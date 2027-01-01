// probes.cpp (was seam/DebugState.cpp) — the probe surface the harness checks read: `eden_debug_*` accessors for Menu/HUD rects and flags,
// the pick viewport, the model and recolor probes and the sign pass. Plain C functions returning static buffers
// (one string, single-frame use, no ownership). Nothing ships to a player; the harness modes call them.
#include "../../../Classes/ServerMenu.h"
#include <vector>
#include "../shim/foundation/eden_base.h"
#include "../shim/foundation/eden_image.h"
#include "../../../Classes/Renderer.h"         // R::pickViewport, for the D1 pick-viewport probe (G.5b-3)
#include "../../../Classes/World.h"
#include "../../../Classes/Globals.h"
#include "../../../Classes/Input.h"
#include "../../../Classes/SkyCycle.h"
#include "../../../Classes/Constants.h"       // NUM_CREATURES, for the pass-27 model probe
#include "../../../Classes/CreatureModel.h"    // CreatureModel, ditto (LG.7)
#include "../../../Classes/Resources.h"       // audit row 11 (A5) recolor probe
#include "../../../Classes/SignRenderer.h"    // D.3b sign-pass probe
#include "../seam/DisplayProfile.h"               // audit D1/D4 display-profile probe
#include "../../../Classes/GLWidgets.h"       // I.2: GLW::safeRect / railFrame
#include "../shim/foundation/platform_shims.h"   // (Phase N Stage 1)
#include <cstdio>

// Globals.cpp-only (not declared in Globals.h — Pass 16 already ran into this for the same reason).
extern bool IS_WIDESCREEN;
// Classes/Joystick.cpp's on-screen pad, in point space (bottom-left origin, like every other rect
// reported here). Phase N Stage 4.3's second device pass: --touch-selftest could tap a HUD BUTTON
// but had no way to hold the STICK, and "the joystick is broken" was one of the four bugs it
// missed. Reported rather than hard-coded for the same reason `rmenu` is — a test that guesses a
// coordinate can pass by hitting the wrong thing.
extern CGRect padbounds;
// Declared in Globals.h, but with C++ linkage — so it has to be re-declared HERE, outside the
// `extern "C"` block below, not inside the one function that reads it.
extern float P_ASPECT_RATIO;
// Classes/TerrainOps.cpp, C++ linkage like the above (eden_debug_light_state, Stage R / R.3).
Vector8 lightAtToroidal(int tx, int tz, int y);
bool lightingSweepPending();
unsigned long long lightStoreBytes();
void updateLightingBegin();
#include "../../../Lighting.h"                 // R.3's brick store (the root one, not Classes/)
#include "../../../Classes/Shadow.h"           // H.2's shadow tops

extern "C" {

// Pass 23 addition: player/hud state for headlessly verifying the new desktop keyboard/mouse
// controls (port/src/seam/Input.cpp) — same "TEMPORARY, delete with this file" status as the
// rest of this probe.
const char* eden_debug_player_state(void) {
    static char buf[512];
    if (!World::getWorld || !World::getWorld->player || !World::getWorld->hud) {
        snprintf(buf, sizeof(buf), "{\"error\":\"no World/Player/Hud yet\"}");
        return buf;
    }
    Player* p = World::getWorld->player;
    Hud* h = World::getWorld->hud;
    snprintf(buf, sizeof(buf),
        "{"
        "\"pos\":[%.3f,%.3f,%.3f],\"yaw\":%.3f,\"pitch\":%.3f,"
        "\"walk_force\":[%.3f,%.3f,%.3f],\"max_walk_speed\":%.3f,"
        "\"hud_mode\":%d,\"blocktype\":%d"
        "}",
        p->pos.x, p->pos.y, p->pos.z, p->yaw, p->pitch,
        p->walk_force.x, p->walk_force.y, p->walk_force.z, p->max_walk_speed,
        h->mode, h->blocktype);
    return buf;
}

// Pass 27 addition: did the creature PODs actually load, and is anything alive to draw?
// `models[]` and `model_render_count` are plain globals in Classes/Model.cpp (not file-static), so
// they can be read from here. nNumMesh > 0 means ReadFromFile() succeeded for that creature (LoadModels()
// had a GL_OES_matrix_palette gate until G.5b-5). --scene-shot logs it. Same "TEMPORARY, delete with this file" status.
const char* eden_debug_model_state(void) {
    static char buf[512];
    extern CreatureModel models[];
    extern int model_render_count;
    int n = 0;
    n += snprintf(buf + n, sizeof(buf) - n, "{\"nNumMesh\":[");
    for (int i = 0; i < NUM_CREATURES; ++i)
        n += snprintf(buf + n, sizeof(buf) - n, "%s%u", i ? "," : "", models[i].nNumMesh);
    n += snprintf(buf + n, sizeof(buf) - n, "],\"nNumFrame\":[");
    for (int i = 0; i < NUM_CREATURES; ++i)
        n += snprintf(buf + n, sizeof(buf) - n, "%s%u", i ? "," : "", models[i].nNumFrame);
    snprintf(buf + n, sizeof(buf) - n, "],\"render_count\":%d}", model_render_count);
    return buf;
}


// Audit D1/D4 addition: the derived point space + the HUD rects that actually move with it. This
// is what tools/headless-display-profile-test.js asserts against — the whole point of unpinning
// SCREEN_WIDTH/SCREEN_HEIGHT is that they now have more than one correct value, so "did the layout
// follow?" stopped being answerable by reading a constant out of the source. rjumphit/rmenu are the
// two extremes (right-edge-anchored and top-left-anchored), blockBounds[0] is the block picker's
// first cell (the one whose margin has the hand-tuned widescreen nudge in it), and rmine is on the
// right-hand mode column that HUDR_X drives.
const char* eden_debug_display_state(void) {
    static char buf[1280];
    const char* profile = eden_profile_name();
    if (!World::getWorld || !World::getWorld->hud) {
        snprintf(buf, sizeof(buf),
                 "{\"profile\":\"%s\",\"SCREEN_WIDTH\":%.1f,\"SCREEN_HEIGHT\":%.1f,"
                 "\"P_ASPECT_RATIO\":%.4f,\"IS_WIDESCREEN\":%d,\"hud\":false}",
                 profile, SCREEN_WIDTH, SCREEN_HEIGHT, P_ASPECT_RATIO, (int)IS_WIDESCREEN);
        return buf;
    }
    Hud* h = World::getWorld->hud;
    Input* in = Input::getInput();
    // What Util.cpp's findWorldCoords will unproject a tap against. The contract the shim's
    // kPickViewport exists to hold is exactly `viewport == point space x SCALE_*`; reporting it
    // here is what lets the headless test assert that instead of trusting it.
    int vp[4] = {0, 0, 0, 0};
    R::pickViewport(vp);   // G.5b-3 (was GL_VIEWPORT through the shim: the same kPickViewport)
    snprintf(buf, sizeof(buf),
        "{\"profile\":\"%s\",\"SCREEN_WIDTH\":%.1f,\"SCREEN_HEIGHT\":%.1f,"
        "\"P_ASPECT_RATIO\":%.4f,\"IS_WIDESCREEN\":%d,\"hud\":true,"
        "\"point_w\":%d,\"point_h\":%d,\"aspect_x1000\":%d,\"touch_chrome\":%d,"
        "\"pick_viewport\":[%d,%d],"
        "\"scr\":[%d,%d],\"use_joystick\":%d,"
        "\"rjoystick\":[%.1f,%.1f,%.1f,%.1f],"
        "\"rmine\":[%.1f,%.1f,%.1f,%.1f],"
        "\"rjumphit\":[%.1f,%.1f,%.1f,%.1f],"
        "\"rmenu\":[%.1f,%.1f,%.1f,%.1f],"
        "\"rmenuframe\":[%.1f,%.1f,%.1f,%.1f],"
        "\"rpaintframe\":[%.1f,%.1f,%.1f,%.1f],"
        "\"rburn\":[%.1f,%.1f,%.1f,%.1f],"
        "\"rpaint\":[%.1f,%.1f,%.1f,%.1f],"
        "\"block0\":[%.1f,%.1f,%.1f,%.1f],"
        "\"color0\":[%.1f,%.1f,%.1f,%.1f]}",
        profile, SCREEN_WIDTH, SCREEN_HEIGHT, P_ASPECT_RATIO, (int)IS_WIDESCREEN,
        eden_display_point_width(), eden_display_point_height(), eden_display_aspect_x1000(),
        eden_profile_touch_chrome(),
        (int)vp[2], (int)vp[3],
        in->scr_width, in->scr_height, h->use_joystick,
        padbounds.origin.x, padbounds.origin.y, padbounds.size.width, padbounds.size.height,
        h->rmine.origin.x, h->rmine.origin.y, h->rmine.size.width, h->rmine.size.height,
        h->rjumphit.origin.x, h->rjumphit.origin.y, h->rjumphit.size.width, h->rjumphit.size.height,
        h->rmenu.origin.x, h->rmenu.origin.y, h->rmenu.size.width, h->rmenu.size.height,
        h->rmenuframe.origin.x, h->rmenuframe.origin.y,
        h->rmenuframe.size.width, h->rmenuframe.size.height,
        h->rpaintframe.origin.x, h->rpaintframe.origin.y,
        h->rpaintframe.size.width, h->rpaintframe.size.height,
        h->rburn.origin.x, h->rburn.origin.y, h->rburn.size.width, h->rburn.size.height,
        h->rpaint.origin.x, h->rpaint.origin.y, h->rpaint.size.width, h->rpaint.size.height,
        h->blockBounds[0].origin.x, h->blockBounds[0].origin.y,
        h->blockBounds[0].size.width, h->blockBounds[0].size.height,
        h->colorBounds[0].origin.x, h->colorBounds[0].origin.y,
        h->colorBounds[0].size.width, h->colorBounds[0].size.height);
    return buf;
}

// I.2 — --touch-selftest's safe-area gate. Counts the in-world HUD rects (every edge-anchored
// button and hit box, the stick pad, the status line, both picker grids and their page strip) and
// the shared rail-screen panel that lie outside GLW::safeRect(), naming the first few in `buf`.
// The pause menu's column is NOT here: whether it fits at all is I.4's gate. The rect to check
// against is the caller's, so a layout made with the insets ignored can be checked against them.
int eden_debug_safe_area_violations(float sx, float sy, float sw, float sh, char* buf, int cap) {
    if (buf && cap > 0) buf[0] = 0;
    if (!World::getWorld || !World::getWorld->hud) return -1;
    Hud* h = World::getWorld->hud;
    const CGRect sr = CGRectMake(sx, sy, sw, sh);
    int bad = 0, n = 0;
    auto chk = [&](const char* name, CGRect r) {
        const float e = 0.01f;
        if (r.origin.x >= sr.origin.x - e && r.origin.y >= sr.origin.y - e &&
            r.origin.x + r.size.width <= sr.origin.x + sr.size.width + e &&
            r.origin.y + r.size.height <= sr.origin.y + sr.size.height + e) return;
        if (bad++ < 6 && buf && n < cap)
            n += snprintf(buf + n, cap - n, "%s%s[%.0f,%.0f,%.0f,%.0f]", bad > 1 ? " " : "", name,
                          r.origin.x, r.origin.y, r.size.width, r.size.height);
    };
    auto chkb = [&](const char* name, Button b) { chk(name, RectFromButton(b)); };
    chkb("rmine", h->rmine); chkb("rburn", h->rburn); chkb("rbuild", h->rbuild); chkb("rpaint", h->rpaint);
    chkb("rjumphit", h->rjumphit); chkb("rjumprender", h->rjumprender);
    chkb("rcrouchhit", h->rcrouchhit); chkb("rcrouchrender", h->rcrouchrender);
    chkb("rmenu", h->rmenu); chkb("rtools", h->rtools); chkb("rsize", h->rsize); chk("stick", padbounds); chk("status", h->sb->pos);
    for (int i = 0; i < NUM_DISPLAY_BLOCKS; i++) chk("block", h->blockBounds[i]);
    for (int i = 0; i < NUM_COLORS; i++) chk("color", h->colorBounds[i]);
    for (int i = 0; i < 11; i++) { Button b = h->hotbarButton(i); if (b.size.width > 0) chkb("hotbar", b); }   // UX.8-5
    chk("pickerPrev", h->pickerPrev); chk("pickerNext", h->pickerNext);
    chk("paintframe", h->rpaintframe);
    chk("railFrame", GLW::railFrame().panel);
    return bad;
}

// UX.8-5: the hotbar's hit rects (0-8 cells, 9/10 chevrons; point space, y up). 0 = absent.
int eden_debug_hotbar_rect(int idx, float* x, float* y, float* w, float* hh) {
    if (!World::getWorld || !World::getWorld->hud) return 0;
    Button b = World::getWorld->hud->hotbarButton(idx);
    if (b.size.width <= 0) return 0;
    *x = b.origin.x; *y = b.origin.y; *w = b.size.width; *hh = b.size.height;
    return 1;
}

// UX.8-5: the hotbar's hit rects must not overlap each other or any other HUD hit rect (each button's own
// rect widened by the 4 pt slop inbox3 adds, which is what a claim tests). Returns the number of pairs.
int eden_debug_hotbar_overlaps(char* buf, int cap) {
    if (buf && cap > 0) buf[0] = 0;
    if (!World::getWorld || !World::getWorld->hud) return -1;
    Hud* h = World::getWorld->hud;
    struct R { const char* n; CGRect r; };
    std::vector<R> hb, other;
    for (int i = 0; i < 11; i++) {
        Button b = h->hotbarButton(i);
        if (b.size.width > 0) hb.push_back({"hotbar", RectFromButton(b)});
    }
    auto add = [&](const char* n, Button b) {
        CGRect r = RectFromButton(b);
        r.origin.x -= 4; r.origin.y -= 4; r.size.width += 8; r.size.height += 8;
        other.push_back({n, r});
    };
    add("rmenu", h->rmenu); add("rbuild", h->rbuild); add("rpaint", h->rpaint); add("rmine", h->rmine);
    add("rburn", h->rburn); add("rjumphit", h->rjumphit); add("rcrouchhit", h->rcrouchhit);
    add("rflyhit", h->rflyhit); add("rcons", h->rcons); add("rchat", h->rchat);
    if (ServerMenu::offered()) add("rservermenu", h->rservermenu);   // the hotbar makes room only then
    add("rtools", h->rtools); add("rsize", h->rsize);
    auto hit = [](CGRect a, CGRect b) {
        const float e = 0.01f;   // abutting rects share an edge: float rounding is not an overlap
        return a.origin.x < b.origin.x + b.size.width - e && b.origin.x < a.origin.x + a.size.width - e &&
               a.origin.y < b.origin.y + b.size.height - e && b.origin.y < a.origin.y + a.size.height - e;
    };
    int bad = 0, n = 0;
    auto note = [&](const char* a, const char* b) {
        if (bad++ < 4 && buf && n < cap) n += snprintf(buf + n, cap - n, "%s%s/%s", bad > 1 ? " " : "", a, b);
    };
    for (size_t i = 0; i < hb.size(); i++) {
        for (size_t j = i + 1; j < hb.size(); j++) if (hit(hb[i].r, hb[j].r)) note("hotbar", "hotbar");
        for (size_t j = 0; j < other.size(); j++) if (other[j].r.size.width > 8 && hit(hb[i].r, other[j].r)) note("hotbar", other[j].n);
    }
    return bad;
}

const char* eden_debug_menu_state(void) {
    static char buf[3072];
    if (!World::getWorld || !World::getWorld->menu) {
        snprintf(buf, sizeof(buf), "{\"error\":\"no World/Menu yet\"}");
        return buf;
    }
    Menu* m = World::getWorld->menu;
    int worldCount = 0;
    for (WorldNode* n = m->world_list; n != NULL; n = n->next) worldCount++;
    const char* selName = m->selected_world ? m->selected_world->display_name.c_str() : "";

    itouch* touches = Input::getInput()->getTouches();
    char touchBuf[1280];
    int tn = 0;
    tn += snprintf(touchBuf + tn, sizeof(touchBuf) - tn, "[");
    for (int i = 0; i < MAX_TOUCHES; i++) {
        tn += snprintf(touchBuf + tn, sizeof(touchBuf) - tn,
            "%s{\"mx\":%d,\"my\":%d,\"inuse\":%d,\"down\":%d,\"moved\":%d,"
            // pass 27: previewtype/preview/etime are what Player::render gates the translucent
            // ghost block on — the only way to see the block-preview toggle working headlessly.
            "\"previewtype\":%d,\"preview\":[%d,%d,%d],\"etime\":%.3f}",
            i ? "," : "", touches[i].mx, touches[i].my, touches[i].inuse,
            touches[i].down, touches[i].moved, touches[i].previewtype,
            touches[i].preview.x, touches[i].preview.y, touches[i].preview.z,
            touches[i].etime);
    }
    snprintf(touchBuf + tn, sizeof(touchBuf) - tn, "]");

    snprintf(buf, sizeof(buf),
        "{"
        "\"SCREEN_WIDTH\":%.3f,\"SCREEN_HEIGHT\":%.3f,"
        "\"SCALE_WIDTH\":%.3f,\"SCALE_HEIGHT\":%.3f,"
        "\"IS_IPAD\":%d,\"IS_RETINA\":%d,\"IS_WIDESCREEN\":%d,\"SUPPORTS_RETINA\":%d,"
        "\"showsettings\":%d,\"loading\":%d,"
        "\"selected_world_ptr\":\"%p\",\"selected_world_name\":\"%s\","
        "\"world_count\":%d,"
        "\"selected_world_rect\":[%.2f,%.2f,%.2f,%.2f],"
        "\"doneLoading\":%d,\"game_mode\":%d,"
        "\"touches\":%s"
        "}",
        SCREEN_WIDTH, SCREEN_HEIGHT,
        SCALE_WIDTH, SCALE_HEIGHT,
        (int)IS_IPAD, (int)IS_RETINA, (int)IS_WIDESCREEN, (int)SUPPORTS_RETINA,
        (int)m->showsettings, m->loading,
        (void*)m->selected_world, selName,
        worldCount,
        m->selected_world ? m->selected_world->rect.origin.x : -1,
        m->selected_world ? m->selected_world->rect.origin.y : -1,
        m->selected_world ? m->selected_world->rect.size.width : -1,
        m->selected_world ? m->selected_world->rect.size.height : -1,
        World::getWorld->doneLoading.load(), World::getWorld->game_mode,
        touchBuf);
    return buf;
}


// Audit row 11 (A5) regression probe. The recolor pipeline is entirely invisible from the outside
// — its failure mode is a Texture2D whose GL `name` stayed 0, which draws as nothing and reports
// no error — so there is no way to assert it from a headless harness without asking the engine
// directly. Reports, for one paint colour, whether each input image survived load and whether the
// recolored texture actually got a GL name. `stored_*` being 0 means initFromPath's storeImage
// block didn't fire (asset missing, or the positional classification drifted); `paint_tex` being 0
// with both inputs present means ManipulateImagePixelData returned null.
//
// Colour 0 is deliberately rejected: Resources::getPaintTex short-circuits it to the plain
// ICO_PAINT atlas texture and never reaches the recolor at all, so probing it would pass whether
// or not the pipeline works. tools/headless-recolor-test.js drives this.
extern "C" const char *eden_debug_recolor_state(int color) {
    static char buf[512];
    extern EdenImage *storedPaint;
    extern EdenImage *storedPaintMask;
    extern EdenImage *storedDoor;
    extern EdenImage *storedDoorMask;
    if (!Resources::getResources || color <= 0) {
        snprintf(buf, sizeof(buf), "{\"error\":\"no Resources, or color<=0 (see comment)\"}");
        return buf;
    }
    const EdenImage *paintCG = storedPaint;     // G.2b-1: the EdenImage itself (was [UIImage CGImage])
    const EdenImage *maskCG = storedPaintMask;
    Texture2D *paintTex = Resources::getResources->getPaintTex(color);
    int doorTex = Resources::getResources->getDoorTex(color);

    // The creature half of the same pipeline: two 5x2 tables filled by file name (kRecolourSources).
    extern EdenImage *storedSkins[5][2];
    extern EdenImage *storedMasks[5][2];
    int skinsFilled = 0, masksFilled = 0;
    for (int m = 0; m < 5; m++) {
        for (int s = 0; s < 2; s++) {
            if (storedSkins[m][s] != nullptr) skinsFilled++;
            if (storedMasks[m][s] != nullptr) masksFilled++;
        }
    }

    snprintf(buf, sizeof(buf),
             "{\"color\":%d,\"stored_paint\":%d,\"stored_paint_mask\":%d,"
             "\"stored_door\":%d,\"stored_door_mask\":%d,"
             "\"paint_w\":%d,\"paint_h\":%d,\"mask_w\":%d,\"mask_h\":%d,"
             "\"paint_tex\":%u,\"door_tex\":%d,"
             "\"skins_filled\":%d,\"masks_filled\":%d}",
             color, storedPaint != nullptr, storedPaintMask != nullptr,
             storedDoor != nullptr, storedDoorMask != nullptr,
             paintCG ? paintCG->width : -1, paintCG ? paintCG->height : -1,
             maskCG ? maskCG->width : -1, maskCG ? maskCG->height : -1,
             paintTex ? (unsigned)paintTex->name : 0u, doorTex,
             skinsFilled, masksFilled);
    return buf;
}

// 256z ("New Dawn") runtime-height probe (Stage 2). The world height is a per-world runtime value
// now (Classes/Constants.h), and every downstream size derives from it -- so the one thing a test
// must be able to ask is "which height did this world actually open at, and did the derived
// per-file quantities follow?". creature_slots in particular is derived from the FILE, not the
// version (the sibling world editor writes v5 saves with no creature block at all), so it is the
// number most worth asserting. tools/headless-256z-test.js drives this.
extern "C" const char *eden_debug_world_format(void) {
    static char buf[256];
    snprintf(buf, sizeof(buf),
             "{\"height\":%d,\"bands\":%d,\"column_bytes\":%d,\"creature_slots\":%d,"
             "\"t_blocks\":%d,\"xz_stride\":%d,\"container\":\"%s\"}",
             g_world_height, g_chunks_per_column, g_column_bytes, g_max_creatures_saved,
             g_t_blocks, g_xz_stride,
             // Stage S / S.4: which container the open world is in (an `.emod` keeps its store open).
             (World::getWorld && World::getWorld->fm && World::getWorld->fm->emodOpen()) ? "emod" : "eden");
    return buf;
}

// B3 Stage 2 (off-thread meshing): whole-window geometry integrity + a comparable fingerprint.
// The plan doc's R1 asks for a whole-window integrity scan as the tool for chasing a count/fill
// heap overrun; this is that scan, and it doubles as the equivalence check the change actually
// needs. Vertex COUNTS depend only on block types and face visibility -- not on lighting, which is
// baked into vertex colours and is sliced across frames -- so after the same teleports over the
// same deterministic default world, `rt_vertices` must come out byte-identical whether the meshing
// ran inline or on a worker. A worker mesher that dropped, duplicated or truncated a chunk shows up
// here as a different total; `unpublished` catches the other failure mode, a chunk left holding a
// built-but-never-uploaded mesh (needsVBO still set), which is what "the chunk went invisible"
// looks like from the inside. Diagnostics-only, like everything else in this file.
// DN.5: the resident chunks holding geometry, split by the night bit their colours were baked with
// (TerrainChunk::bakedNight). After a night flip has settled, one of the two is 0.
extern "C" void eden_debug_baked_night(int *day, int *night) {
    *day = *night = 0;
    extern TerrainChunk** chunkTablec;
    if (!chunkTablec) return;
    const int n = CHUNKS_PER_SIDE * CHUNKS_PER_SIDE * CHUNKS_PER_COLUMN;
    for (int i = 0; i < n; i++) {
        TerrainChunk* c = chunkTablec[i];
        if (!c || !(c->n_vertices || c->n_vertices2)) continue;
        if (c->bakedNight) (*night)++; else (*day)++;
    }
}

extern "C" const char *eden_debug_terrain_geometry(void) {
    static char buf[448];
    long long verts = 0, verts2 = 0, objects = 0;
    int meshed = 0, unpublished = 0, total = 0, staleVb = 0, staleVb2 = 0;
    long long capBytes = 0, staleBytes = 0;   // OPT.2: vertex-buffer capacity, and what empty chunks still hold
    extern TerrainChunk** chunkTablec;
    if (chunkTablec) {
        const int n = CHUNKS_PER_SIDE * CHUNKS_PER_SIDE * CHUNKS_PER_COLUMN;
        for (int i = 0; i < n; i++) {
            TerrainChunk* c = chunkTablec[i];
            if (!c) continue;
            total++;
            capBytes += (long long)c->vbCapacity + c->vb2Capacity;
            if (c->vertexBuffer && !c->n_vertices) { staleVb++; staleBytes += c->vbCapacity; }
            if (c->vertexBuffer2 && !c->n_vertices2) { staleVb2++; staleBytes += c->vb2Capacity; }
            verts   += c->n_vertices;
            verts2  += c->n_vertices2;
            objects += c->num_objects;
            if (c->n_vertices || c->n_vertices2) meshed++;
            if (c->needsVBO) unpublished++;
        }
    }
    // B.5b-1a: streaming counters since launch (TerrainOps.cpp) -- columns the ring landed, bulk reloads.
    extern int g_ring_columns_landed, g_bulk_reloads;
    snprintf(buf, sizeof(buf),
             "{\"chunks\":%d,\"meshed\":%d,\"rt_vertices\":%lld,\"rt_vertices2\":%lld,"
             "\"rt_objects\":%lld,\"unpublished\":%d,"
             "\"ring_cols\":%d,\"bulk_reloads\":%d,"
             "\"vb_cap_mb\":%.2f,\"stale_vb\":%d,\"stale_vb2\":%d,\"stale_mb\":%.2f}",
             total, meshed, verts, verts2, objects, unpublished,
             g_ring_columns_landed, g_bulk_reloads, capBytes / 1048576.0, staleVb, staleVb2,
             staleBytes / 1048576.0);
    return buf;
}

// OPT.1: the resident world's allocations by structure, from the live tables (bytes, malloc requests: the
// allocator's rounding is the reconciliation gap, not counted here). `--perf-probe` prints it as "ledger".
// Everything the window sizes is here; GL bytes are the renderer's own tally and the .emod store's index is
// measured by difference (perf-audit-2026-12-04/01-world-ram.md), so neither is in this sum.
extern "C" const char *eden_debug_world_ram(void) {
    static char buf[768];
    extern TerrainChunk** chunkTablec;
    extern block8* blockarray;
    unsigned long long chunks = 0, planes = 0, hosts = 0, cpuVerts = 0, objs = 0;
    int n_chunks = 0, nHostChunks = 0, nCpuMesh = 0, nEmpty = 0, nNoPaint = 0, nPlanes = 0;
    if (chunkTablec) {
        const int n = CHUNKS_PER_SIDE * CHUNKS_PER_SIDE * CHUNKS_PER_COLUMN;
        for (int i = 0; i < n; i++) {
            TerrainChunk* c = chunkTablec[i];
            if (!c) continue;
            n_chunks++;
            chunks += sizeof(TerrainChunk);
            if (c->ownsPlanes()) { nPlanes++; planes += 2 * CHUNK_SIZE3; }   // OPT.F4: lazy chunks own none
            if (c->typesEmpty) nEmpty++;
            if (tc_typesAllZero(c->pcolors)) nNoPaint++;
            if (c->hosts.capacity()) { nHostChunks++; hosts += c->hosts.capacity() * sizeof(SmallHost); }
            if (c->verticesbg)  { nCpuMesh++; cpuVerts += (unsigned long long)c->n_vertices  * sizeof(vertexStructSmall); }
            if (c->verticesbg2) { cpuVerts += (unsigned long long)c->n_vertices2 * sizeof(vertexStructSmall); }
            objs += (unsigned long long)c->num_objects * sizeof(StaticObject);
        }
    }
    const unsigned long long slots = (unsigned long long)CHUNKS_PER_SIDE * CHUNKS_PER_SIDE * CHUNKS_PER_COLUMN;
    const unsigned long long cols = (unsigned long long)CHUNKS_PER_SIDE * CHUNKS_PER_SIDE;
    const unsigned long long table = chunkTablec ? slots * sizeof(TerrainChunk*) + slots + cols : 0;
    const unsigned long long barr = blockarray ? (unsigned long long)(T_SIZE + 1) * (T_SIZE + 1) * (T_HEIGHT + 1) * sizeof(block8) : 0;
    snprintf(buf, sizeof(buf),
             "{\"chunks\":%d,\"sizeof_chunk\":%zu,\"chunk_objs\":%llu,\"chunk_planes\":%llu,\"plane_chunks\":%d,"
             "\"chunk_table\":%llu,\"blockarray\":%llu,"
             "\"hosts\":%llu,\"host_chunks\":%d,\"cpu_mesh\":%llu,\"cpu_mesh_chunks\":%d,\"static_objects\":%llu,"
             "\"light_store\":%llu,\"light_bricks\":%d,\"empty_chunks\":%d,\"unpainted_chunks\":%d}",
             n_chunks, sizeof(TerrainChunk), chunks, planes, nPlanes, table, barr, hosts, nHostChunks, cpuVerts, nCpuMesh,
             objs, lightStoreBytes(), light_storeBricks(), nEmpty, nNoPaint);
    return buf;
}

// Phase N Stage 1 (WORKING/native-migration-plan-2026-09-04.md), criterion 2: a CONTENT
// fingerprint of the meshed window, not just the counts eden_debug_terrain_geometry() reports.
// Counts prove no chunk was dropped or duplicated; they say nothing about whether the vertices are
// in the right places. This is what makes "byte-identical geometry between the web build and the
// native build" a checkable claim rather than an assertion — and, per the plan's rule 4, it exists
// on BOTH targets, which also strengthens tools/safari-threaded-mesher-check.js (it compares
// counts today).
//
// WHY THE PER-VERTEX WORK IS IN THE ENGINE AND ONLY THE FOLD IS HERE. The obvious implementation —
// walk chunkTablec and hash each chunk's verticesbg/verticesbg2 — reports zero vertices, and that
// is not a bug in the walk: TerrainChunk::prepareVBO() uploads those arrays to the chunk's VBO and
// then free()s them, so in a settled world the only copy of the vertex data is inside a GL buffer,
// which a headless run has no context to read back. The hash therefore has to be taken at publish
// time; Classes/TerrainChunk.cpp does it there, into two durable per-chunk fields, and this export
// folds those in chunkTablec index order (a fixed toroidal layout, so the traversal is
// deterministic across platforms for a given player position).
//
// TWO CHECKSUMS, DELIBERATELY, because they fail for different reasons:
//   `geom`  — position + texcoord only. Pure functions of block types and face visibility, so they
//             must match EXACTLY between any two runs over the same world at the same origin, on
//             any platform. This is the number the cross-target comparison turns on.
//   `full`  — the above plus the baked vertex colours, which carry lighting. Lighting is propagated
//             incrementally and sliced across frames, so two runs agree here only after the window
//             has settled for the same number of frames. A `geom` match with a `full` mismatch
//             means "same geometry, lighting still converging" — information, not noise.
//
// `hashed` reports how many chunks actually carry a fingerprint. It is 0 unless
// eden_debug_set_mesh_checksum(1) was called BEFORE the world was meshed — the per-vertex pass is
// opt-in so it stays off prepareVBO()'s hot path — and a probe that forgets would otherwise read
// a confident, meaningless "the two targets agree".
extern "C" void eden_debug_set_mesh_checksum(int on) {
    extern bool g_mesh_checksum_enabled;   // Classes/TerrainChunk.cpp
    g_mesh_checksum_enabled = (on != 0);
}

extern "C" const char *eden_debug_mesh_checksum(void) {
    static char buf[256];
    extern TerrainChunk** chunkTablec;

    const unsigned long long kFnvOffset = 1469598103934665603ULL;
    const unsigned long long kFnvPrime  = 1099511628211ULL;
    unsigned long long hGeom = kFnvOffset, hFull = kFnvOffset;
    long long verts = 0;
    int chunks = 0, hashed = 0;

    auto mix = [&](unsigned long long& h, unsigned long long v) {
        const unsigned char* b = (const unsigned char*)&v;
        for (size_t i = 0; i < sizeof(v); ++i) { h ^= b[i]; h *= kFnvPrime; }
    };

    if (chunkTablec) {
        const int n = CHUNKS_PER_SIDE * CHUNKS_PER_SIDE * CHUNKS_PER_COLUMN;
        for (int i = 0; i < n; i++) {
            TerrainChunk* c = chunkTablec[i];
            if (!c) continue;
            chunks++;
            verts += c->n_vertices + c->n_vertices2;
            if (c->geomHash) hashed++;
            mix(hGeom, c->geomHash);
            mix(hFull, c->fullHash);
        }
    }
    snprintf(buf, sizeof(buf),
             "{\"chunks\":%d,\"hashed\":%d,\"vertices\":%lld,"
             "\"geom\":\"%016llx\",\"full\":\"%016llx\"}",
             chunks, hashed, verts, hGeom, hFull);
    return buf;
}

// Stage R / R.2 (WORKING/ROADMAP.md): the gate for the empty-chunk shortcut. The mesh checksum
// above covers what a rebuild PUBLISHES; this covers the state it leaves on the chunk that the
// checksum cannot see -- has_light, the object counts, needsVBO, clearOldVerticesOnly -- which is
// exactly what a skipped scan has to reproduce. `state` is an FNV-1a over those fields in
// chunkTablec order, so it compares before/after R.2 the way `geom` does.
//
// It also audits the per-chunk `typesEmpty` bit against the voxels (`stale` = the bit says empty
// and the chunk is not: a correctness bug, it would drop geometry; `missed` = the chunk is empty
// and the bit says not: a scheduling miss, harmless). `selfcheck` reports how many shortcut-
// eligible rebuilds eden_debug_set_empty_selfcheck(1) ran the full scan for instead, and how many
// of them found a block (`selfcheck_stale`, must be 0).
extern "C" const char *eden_debug_chunk_state(void) {
    static char buf[384];
    extern TerrainChunk** chunkTablec;
    extern int g_empty_selfcheck_runs, g_empty_selfcheck_stale;

    const unsigned long long kFnvOffset = 1469598103934665603ULL;
    const unsigned long long kFnvPrime  = 1099511628211ULL;
    unsigned long long h = kFnvOffset;
    auto mix = [&](unsigned long long v) {
        const unsigned char* b = (const unsigned char*)&v;
        for (size_t i = 0; i < sizeof(v); ++i) { h ^= b[i]; h *= kFnvPrime; }
    };
    int chunks = 0, bit = 0, empty = 0, stale = 0, missed = 0, lit = 0, cleared = 0, planes = 0;
    if (chunkTablec) {
        const int n = CHUNKS_PER_SIDE * CHUNKS_PER_SIDE * CHUNKS_PER_COLUMN;
        for (int i = 0; i < n; i++) {
            TerrainChunk* c = chunkTablec[i];
            if (!c) continue;
            chunks++;
            mix((unsigned long long)(c->has_light ? 1 : 0) |
                ((unsigned long long)(c->needsVBO ? 1 : 0) << 1) |
                ((unsigned long long)(c->clearOldVerticesOnly ? 1 : 0) << 2) |
                ((unsigned long long)(unsigned)c->num_objects << 8) |
                ((unsigned long long)(unsigned)c->num_objects << 32));
            if (c->has_light) lit++;
            if (c->clearOldVerticesOnly) cleared++;
            const bool isEmpty = tc_typesAllZero(c->pblocks);
            if (isEmpty) empty++;
            if (c->typesEmpty) bit++;
            if (c->typesEmpty && !isEmpty) stale++;
            if (!c->typesEmpty && isEmpty) missed++;
            if (c->ownsPlanes()) planes++;
        }
    }
    // OPT.F4: `planes` = chunks owning voxel storage; `air_dirty` = the shared air plane every lazy chunk reads
    // holds a non-zero byte (a writer that skipped the allocate: every lazy chunk now shows it; must be 0).
    const int airDirty = !(tc_typesAllZero(g_airPlane) && tc_typesAllZero(g_airPlane + CHUNK_SIZE3));
    snprintf(buf, sizeof(buf),
             "{\"chunks\":%d,\"state\":\"%016llx\",\"has_light\":%d,\"clear_only\":%d,"
             "\"empty\":%d,\"bit\":%d,\"stale\":%d,\"missed\":%d,"
             "\"selfcheck\":%d,\"selfcheck_stale\":%d,\"planes\":%d,\"air_dirty\":%d}",
             chunks, h, lit, cleared, empty, bit, stale, missed,
             g_empty_selfcheck_runs, g_empty_selfcheck_stale, planes, airDirty);
    return buf;
}

// One chunk's view of the same thing, by world block coordinate in Terrain's (x,z,y) order:
// -1 = no chunk there, else bit 0 = the voxels really are all air, bit 1 = typesEmpty says so,
// and the chunk's published vertex count above that (value >> 2). --empty-bit-selftest.
extern "C" long long eden_debug_chunk_empty(int x, int z, int y) {
    extern TerrainChunk** chunkTablec;
    if (!chunkTablec || y < 0 || y >= T_HEIGHT) return -1;
    TerrainChunk* c = chunkTablec[threeToOne(x / CHUNK_SIZE, y / CHUNK_SIZE, z / CHUNK_SIZE)];
    if (!c || c->pbounds[0] != x / CHUNK_SIZE * CHUNK_SIZE ||
        c->pbounds[2] != z / CHUNK_SIZE * CHUNK_SIZE) return -1;
    return (tc_typesAllZero(c->pblocks) ? 1 : 0) | (c->typesEmpty ? 2 : 0) |
           ((long long)(c->n_vertices + c->n_vertices2) << 2);
}

// OPT.F4: does the chunk holding world block (x,z,y) own voxel storage? -1 = no chunk there, 0 = lazy (reads the
// shared air plane), 1 = owns its planes. --empty-bit-selftest.
extern "C" int eden_debug_chunk_owns_planes(int x, int z, int y) {
    extern TerrainChunk** chunkTablec;
    if (!chunkTablec || y < 0 || y >= T_HEIGHT) return -1;
    TerrainChunk* c = chunkTablec[threeToOne(x / CHUNK_SIZE, y / CHUNK_SIZE, z / CHUNK_SIZE)];
    if (!c || c->pbounds[0] != x / CHUNK_SIZE * CHUNK_SIZE ||
        c->pbounds[2] != z / CHUNK_SIZE * CHUNK_SIZE) return -1;
    return c->ownsPlanes() ? 1 : 0;
}

// Stage R / R.3 (WORKING/ROADMAP.md): the gate for the light store. R.1 found the mesh checksum
// does not move when a lightbox is lost (calcLight only feeds vertex colours at night), so the
// light itself has to be hashed. `hash` is an FNV-1a over (toroidal index, x, y, z) of every voxel
// with non-zero light, walked in the dense array's order through lightAtToroidal(), so it answers
// the same for the dense array and for a sparse store holding the same values. `bytes` is what the
// store holds now (bricks in use + pooled + the two tables), `bricks` the lit slots; `pending` =
// the post-reload sweep has not finished, so the hash is not final. `mismatch` (only with
// eden_debug_set_light_selfcheck(1) before the world loaded) counts voxels where the bricks and the
// stock dense array, written by the stock code alongside them, disagree: must be 0.
extern "C" const char *eden_debug_light_state(void) {
    static char buf[384];
    const unsigned long long kFnvOffset = 1469598103934665603ULL;
    const unsigned long long kFnvPrime  = 1099511628211ULL;
    unsigned long long h = kFnvOffset;
    auto mix = [&](unsigned long long v) {
        const unsigned char* b = (const unsigned char*)&v;
        for (size_t i = 0; i < sizeof(v); ++i) { h ^= b[i]; h *= kFnvPrime; }
    };
    long long lit = 0, sum = 0;
    for (int tx = 0; tx < T_SIZE; tx++)
        for (int tz = 0; tz < T_SIZE; tz++)
            for (int y = 0; y < T_HEIGHT; y++) {
                Vector8 v = lightAtToroidal(tx, tz, y);
                if (!v.x && !v.y && !v.z) continue;
                lit++;
                sum += v.x + v.y + v.z;
                mix((unsigned long long)((tx * T_SIZE + tz) * T_HEIGHT + y));
                mix((unsigned long long)v.x | ((unsigned long long)v.y << 8) |
                    ((unsigned long long)v.z << 16));
            }
    int n = snprintf(buf, sizeof(buf),
             "{\"hash\":\"%016llx\",\"lit\":%lld,\"sum\":%lld,\"bytes\":%llu,\"bricks\":%d,"
             "\"pending\":%d,\"rebuilds\":%d,\"rebuild_ms\":%.2f,\"rebuild_max_ms\":%.3f,"
             "\"cols_scanned\":%d,\"cols_skipped\":%d",
             h, lit, sum, lightStoreBytes(), light_storeBricks(), lightingSweepPending() ? 1 : 0,
             g_light_rebuilds, g_light_rebuild_ms, g_light_rebuild_max_ms,
             g_light_cols_scanned, g_light_cols_skipped);
    const long long bad = light_selfcheckMismatches();
    if (bad >= 0) n += snprintf(buf + n, sizeof(buf) - n, ",\"mismatch\":%lld", bad);
    snprintf(buf + n, sizeof(buf) - n, "}");
    return buf;
}

// The topmost caster (0 = none) of one toroidal block column (tx,tz), scanned from blockarray on
// demand, as the shadow-top diagnostics below and --shadow-selftest read it.
static int shadow_scanSlot(int tx, int tz) {
    extern block8* blockarray;
    const block8* strip = blockarray + tx * g_xz_stride + tz * g_world_height;
    for (int y = T_HEIGHT - 1; y >= 0; y--)
        if (g_shadow_caster[(unsigned char)strip[y]]) return y;
    return 0;
}
extern "C" int eden_debug_shadow_top(int x, int z) {
    extern block8* blockarray;
    extern int g_offcx, g_offcz;
    return blockarray ? shadow_scanSlot((x + g_offcx) % T_SIZE, (z + g_offcz) % T_SIZE) : -1;
}

// H.2 (Classes/Shadow.h): `hash` = FNV-1a over the on-demand column tops of the resident window in
// slot order; `columns` = block columns hashed; `mode` = the mode the mesher uses, `dirtied` =
// chunks the edit hook has marked since launch.
extern "C" const char *eden_debug_shadow_state(void) {
    static char buf[256];
    extern block8* blockarray;
    const unsigned long long kFnvOffset = 1469598103934665603ULL;
    const unsigned long long kFnvPrime  = 1099511628211ULL;
    unsigned long long h = kFnvOffset;
    long long cols = 0;
    if (blockarray) {
        for (int tx = 0; tx < T_SIZE; tx++)
            for (int tz = 0; tz < T_SIZE; tz++) {
                h ^= (unsigned char)shadow_scanSlot(tx, tz);
                h *= kFnvPrime;
                cols++;
            }
    }
    snprintf(buf, sizeof(buf), "{\"hash\":\"%016llx\",\"columns\":%lld,\"mode\":%d,\"dirtied\":%d}",
             h, cols, g_shadow_mode, g_shadow_dirtied);
    return buf;
}

// H.2: the shade the mesher would give the top face of the block at world (x,z,y), from the same
// inline functions rebuild2() calls: the Classic shade, the 4 Smooth corner shades ([vx*2+vz]) and
// the resulting Classic light_top at the current sky. Reads the live table (main thread).
extern "C" const char *eden_debug_top_shade(int x, int z, int y) {
    static char buf[256];
    extern block8* blockarray;
    if (!blockarray || !World::getWorld || !World::getWorld->terrain) return "{}";
    const int x0 = x - ((x % CHUNK_SIZE) + CHUNK_SIZE) % CHUNK_SIZE, z0 = z - ((z % CHUNK_SIZE) + CHUNK_SIZE) % CHUNK_SIZE;
    const int y0 = y - ((y % CHUNK_SIZE) + CHUNK_SIZE) % CHUNK_SIZE;
    unsigned char tops[SHADOW_GATHER_BYTES];
    shadow_gather(x0, z0, y0, tops);
    const int lx = x - x0, lz = z - z0, ly = y - y0;
    const int classic = shadow_classic(tops, lx, lz, ly);
    int corner[4];
    for (int k = 0; k < 4; k++) corner[k] = shadow_corner(tops, lx, lz, ly, k >> 1, k & 1);
    extern Vector colorTable[256];
    float skylight = 1.0f, light[3] = {1.0f, 1.0f, 1.0f}, lt[3];
    if (sky_isNight()) skylight = .35f;
    if (skylight != 1.0f)
        for (int c = 0; c < 3; c++) light[c] = calcLight(x, z, y, skylight, c);
    shadow_lightTop(x, z, y, skylight, classic, light, lt);
    snprintf(buf, sizeof(buf),
             "{\"classic\":%d,\"corners\":[%d,%d,%d,%d],\"light\":[%.4f,%.4f,%.4f],"
             "\"light_top\":[%.4f,%.4f,%.4f],\"gap\":%d}",
             classic, corner[0], corner[1], corner[2], corner[3], light[0], light[1], light[2],
             lt[0], lt[1], lt[2], (int)tops[((lx + 1) * SHADOW_GATHER + lz + 1) * CHUNK_SIZE + ly]);
    return buf;
}

// H.2: one chunk's published mesh fingerprints (geomHash/fullHash), by world block coordinate.
// "{}" if the slot does not hold that chunk. Needs eden_debug_set_mesh_checksum(1), like the fold.
extern "C" const char *eden_debug_chunk_mesh_hash(int x, int z, int y) {
    static char buf[128];
    extern TerrainChunk** chunkTablec;
    if (!chunkTablec || y < 0 || y >= T_HEIGHT) return "{}";
    TerrainChunk* c = chunkTablec[threeToOne(x / CHUNK_SIZE, y / CHUNK_SIZE, z / CHUNK_SIZE)];
    if (!c || c->pbounds[0] != x / CHUNK_SIZE * CHUNK_SIZE || c->pbounds[1] != y / CHUNK_SIZE * CHUNK_SIZE ||
        c->pbounds[2] != z / CHUNK_SIZE * CHUNK_SIZE) return "{}";
    snprintf(buf, sizeof(buf), "{\"geom\":\"%016llx\",\"full\":\"%016llx\",\"vertices\":%d}",
             c->geomHash, c->fullHash, c->n_vertices + c->n_vertices2);
    return buf;
}

// R.3's edit driver for --light-selftest: the light-changing edits through the engine's OWN entry
// points, not a re-implementation of them. op 0 = place a lightbox of paint `color` (buildBlock,
// with the HUD set the way a player would have it), 1 = break it (destroyBlock), 2 = repaint it
// (paintBlock), 3 = start a fresh light sweep (updateLightingBegin -- what every reload and warp
// does). Returns 0 if there is no world.
extern "C" int eden_debug_light_edit(int op, int x, int z, int y, int color) {
    if (!World::getWorld || !World::getWorld->terrain || !World::getWorld->hud) return 0;
    Terrain* t = World::getWorld->terrain;
    Hud* h = World::getWorld->hud;
    switch (op) {
    case 0: {
        const int bt = h->blocktype, bc = h->block_paintcolor;
        h->blocktype = TYPE_LIGHTBOX;
        h->block_paintcolor = color;
        t->buildBlock(x, z, y);
        h->blocktype = bt;
        h->block_paintcolor = bc;
        break;
    }
    case 1: t->destroyBlock(x, z, y); break;
    case 2: t->paintBlock(x, z, y, color); break;
    case 3: updateLightingBegin(); break;
    default: return 0;
    }
    return 1;
}

// D.2a's driver for --newblocks-selftest: build `type` (unpainted) at (x,z,y) through the engine's
// own build entry point, with the HUD set the way a player who picked that block would have it.
// Returns 0 if there is no world.
extern "C" int eden_debug_build_block(int x, int z, int y, int type) {
    if (!World::getWorld || !World::getWorld->terrain || !World::getWorld->hud) return 0;
    Hud* h = World::getWorld->hud;
    const int bt = h->blocktype, bc = h->block_paintcolor;
    h->blocktype = type;
    h->block_paintcolor = 0;
    World::getWorld->terrain->buildBlock(x, z, y);
    h->blocktype = bt;
    h->block_paintcolor = bc;
    return 1;
}

// Stage D / D.3a: the open world's trailer model (Classes/WorldTrailer.h), for --trailer-selftest,
// which includes that header and drives the model directly. NULL with no world.
extern "C" void* eden_debug_world_trailer(void) {
    if (!World::getWorld || !World::getWorld->fm) return NULL;
    return World::getWorld->fm->trailer();
}


// The open world's file, as a full path ("" with no world): --trailer-selftest reads it back from disk.
extern "C" const char* eden_debug_world_file(void) {
    static char buf[1024];
    buf[0] = 0;
    if (!World::getWorld || !World::getWorld->fm || !World::getWorld->terrain || World::getWorld->terrain->world_name.empty()) return buf;
    snprintf(buf, sizeof(buf), "%s/%s", World::getWorld->fm->documents.c_str(),
             World::getWorld->terrain->world_name.c_str());
    return buf;
}

// How many resident chunks carry `modified` -- what the next save will write as columns. 0 is the
// "zero dirty columns" precondition of D.3a's gate 3 (the trailer alone must force the write).
extern "C" int eden_debug_modified_chunks(void) {
    extern TerrainChunk** chunkTablec;
    if (!chunkTablec) return -1;
    int n = 0;
    const int total = CHUNKS_PER_SIDE * CHUNKS_PER_SIDE * CHUNKS_PER_COLUMN;
    for (int i = 0; i < total; i++) if (chunkTablec[i] && chunkTablec[i]->modified) n++;
    return n;
}

// D.3a: FileManager::reportTrailerRefusal(result), then the HUD status bar's live text ("" if none).
extern "C" const char* eden_debug_trailer_refusal_toast(int result) {
    static char buf[256];
    buf[0] = 0;
    if (!World::getWorld || !World::getWorld->fm || !World::getWorld->hud || !World::getWorld->hud->sb) return buf;
    World::getWorld->fm->reportTrailerRefusal(result);
    const std::string* t = World::getWorld->hud->sb->current();
    if (t) snprintf(buf, sizeof(buf), "%s", t->c_str());
    return buf;
}

// Must be called before the world's memory is allocated (World::loadWorld): it decides whether
// light_storeAllocate() also allocates the dense reference array.
extern "C" void eden_debug_set_light_selfcheck(int on) {
    g_light_selfcheck = (on != 0);
}

extern "C" void eden_debug_set_empty_selfcheck(int on) {
    extern bool g_empty_selfcheck;   // Classes/TerrainChunk.cpp
    g_empty_selfcheck = (on != 0);
}





} // extern "C"
