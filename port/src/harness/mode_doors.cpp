// --door-selftest (docs/world-and-terrain.md "Doors"). Headless, a world in --docs. *Use* itself, by key, controller and
// touch button, is --gamepad-selftest's (use_checks).
//
//   1. the player: in all four directions and from both sides a shut door stops a walk and does not open; open, it lets it by.
//   2. the state: kept over a remesh and a stream-out, dropped with the door (mined, or half overwritten), not saved.
//   3. shutting: refused while the player is in the panel or a creature in the doorway.
//   4. a player inside a shut panel gets out sideways; no autojump onto a door; standing up under one.
//   5. a creature passes an open door and not a shut one.
//   6. in a multiplayer session a door goes by the player's distance and never blocks.
#include "harness.h"
#include "../../../Classes/FileManager.h"
#include "../../../Classes/Globals.h"
#include "../../../Classes/Hud.h"
#include "../../../Classes/Model.h"
#include "../../../Classes/Player.h"
#include "../../../Classes/Terrain.h"
#include "../../../Classes/TerrainChunk.h"
#include <cmath>

extern "C" void eden_set_move_input(float forward, float strafe, float speedMul);   // Input.cpp

using namespace harness;

namespace harness {
namespace g_doors {

int run_door_selftest() {
    g_selftestTag = "eden-door";
    const char* name = g_opt.world.empty() ? "door-selftest" : g_opt.world.c_str();
    if (!open_world(name, g_opt.height)) return 1;
    g_app->setFixedEtime(1.0f / 60.0f);
    const float C = 4096.0f * CHUNK_SIZE;   // the map's centre
    const int H = g_world_height, X = (int)C + 6, Z = (int)C + 6, Y = H - 12;
    Terrain* t = World::getWorld->terrain;
    Player* pl = World::getWorld->player;
    char d[320];

    const auto put = [&](int x, int z, int y, int type) { if (t->getLand(x, z, y) != type) t->updateChunks(x, z, y, type); };
    const auto door = [&](int dir) {   // the one door, shut, facing `dir`
        put(X, Z, Y + 1, TYPE_NONE);
        put(X, Z, Y, TYPE_NONE);
        put(X, Z, Y + 1, TYPE_DOOR_TOP);
        put(X, Z, Y, TYPE_DOOR1 + dir);
    };
    const auto site = [&] {
        eden_console_teleport(X + 0.5f, Y + 1.0f, Z + 4.5f);
        tick(200);
        for (int x = X - 6; x <= X + 6; ++x)
            for (int z = Z - 6; z <= Z + 6; ++z) {
                put(x, z, Y - 1, TYPE_STONE);
                for (int y = Y; y <= Y + 4; ++y)
                    if (x != X || z != Z || y > Y + 1) put(x, z, y, TYPE_NONE);
            }
    };
    const auto stand = [&](float x, float z, float feet) {
        pl->pos = MakeVector(x, feet + pl->boxheight / 2, z);
        pl->lpos = pl->pos;
        pl->vel = MakeVector(0, 0, 0);
    };
    const auto drawn = [&]() -> const StaticObject* {   // the door as the renderer has it
        const TerrainChunk* c = t->chunkTable[threeToOne(X / CHUNK_SIZE, (Y + 1) / CHUNK_SIZE, Z / CHUNK_SIZE)];
        for (int i = 0; c && i < c->num_objects; ++i)
            if (c->objects[i].type == TYPE_DOOR_TOP && (int)c->objects[i].pos.x == X && (int)c->objects[i].pos.z == Z) return &c->objects[i];
        return nullptr;
    };
    // Walks at the door from 2 blocks off, across its panel; how far past the panel's plane the player's middle ends.
    const auto walk = [&](int dir, int side) {
        static const float plane[4] = {0, 1, 1, 0};   // where on its axis the panel is (z, x, z, x)
        const bool alongX = dir & 1;
        const float at = (alongX ? X : Z) + plane[dir];
        const float from = at + side * 2.0f;
        if (alongX) stand(from, Z + 0.5f, Y + 0.05f); else stand(X + 0.5f, from, Y + 0.05f);
        tick(5);
        for (int i = 0; i < 60; ++i) {
            (alongX ? pl->vel.x : pl->vel.z) = -side * 4.0f;
            tick(1);
        }
        return -side * ((alongX ? pl->pos.x : pl->pos.z) - at);
    };

    site();
    // --- 1 ---
    for (int dir = 0; dir < 4; ++dir)
        for (int side = -1; side <= 1; side += 2) {
            door(dir);
            const float shut = walk(dir, side);
            const bool stayed = !t->doorIsOpen(X, Z, Y) && !t->doorIsOpen(X, Z, Y + 1) && drawn() && drawn()->ani == 1;
            stand(X + 3.5f, Z + 3.5f, Y + 0.05f);
            const bool did = t->toggleDoor(X, Z, Y + 1) && t->doorIsOpen(X, Z, Y);
            const float open = walk(dir, side);
            std::snprintf(d, sizeof d, "dir %d side %+d: shut, ended at %.2f (still shut %d); open (%d), at %.2f", dir, side, shut, stayed, did, open);
            check(shut < -0.3f && shut > -0.6f && stayed && did && open > 1.0f, "a shut door stops a walk and stays shut; an open one lets it by", d);
        }

    // --- 2 ---
    stand(X + 3.5f, Z + 3.5f, Y + 0.05f);
    door(0);
    t->toggleDoor(X, Z, Y);
    tick(60);
    const bool swung = drawn() && drawn()->ani == -1 && drawn()->rot == 0;
    put(X + 1, Z, Y + 1, TYPE_STONE);
    tick(4);
    const bool kept = drawn() && drawn()->ani == -1 && drawn()->rot == 0;
    put(X + 1, Z, Y + 1, TYPE_NONE);
    std::snprintf(d, sizeof d, "swung open %d, after a remesh %d", swung, kept);
    check(swung && kept, "a remesh leaves an open door open", d);

    const float far = (float)(CHUNK_SIZE * CHUNKS_PER_SIDE * 2);
    eden_console_teleport(X + far, Y + 1.0f, Z + 0.5f);
    tick(200);
    const bool out = !isColumnResident(X, Z);
    eden_console_teleport(X + 3.5f, Y + 1.0f, Z + 3.5f);
    tick(200);
    std::snprintf(d, sizeof d, "streamed out %d, back: type %d, open %d, drawn %d", out, t->getLand(X, Z, Y), t->doorIsOpen(X, Z, Y), drawn() ? drawn()->ani : 0);
    check(out && t->getLand(X, Z, Y) == TYPE_DOOR1 && t->doorIsOpen(X, Z, Y) && drawn() && drawn()->ani == -1, "an open door is still open after streaming out and back", d);

    t->destroyBlock(X, Z, Y + 1);
    const bool gone = t->getLand(X, Z, Y) == TYPE_NONE;
    door(0);
    const bool shutNew = !t->doorIsOpen(X, Z, Y);
    t->toggleDoor(X, Z, Y);
    t->setCellState(X, Z, Y, TYPE_STONE, 0);
    door(0);
    std::snprintf(d, sizeof d, "mined %d, new one shut %d, after half was overwritten shut %d", gone, shutNew, !t->doorIsOpen(X, Z, Y));
    check(gone && shutNew && !t->doorIsOpen(X, Z, Y), "a new door where an open one was is shut", d);

    // --- 3 ---
    stand(X + 3.5f, Z + 3.5f, Y + 0.05f);
    t->toggleDoor(X, Z, Y);
    stand(X + 0.5f, Z + 0.1f, Y + 0.05f);
    const bool inPanel = !t->toggleDoor(X, Z, Y) && t->doorIsOpen(X, Z, Y);
    stand(X + 0.5f, Z + 0.6f, Y + 0.05f);
    const bool clear = t->toggleDoor(X, Z, Y) && !t->doorIsOpen(X, Z, Y);
    std::snprintf(d, sizeof d, "refused in the panel %d, shuts beside it %d", inPanel, clear);
    check(inPanel && clear, "a door does not shut on the player, and does when they stand clear of its panel", d);

    // --- 4 ---
    bool sideways = true;
    std::string where;
    for (int fly = 0; fly <= 2; fly += 2) {   // spawned in it; left noclip in it
        fly_set_state(fly);
        stand(X + 0.5f, Z + 0.1f, Y + 0.05f);
        const bool in = pl->boxBlocked();
        fly_set_state(0);
        pl->unstick();
        tick(10);
        const float feet = pl->pos.y - pl->boxheight / 2;
        sideways = sideways && in && !pl->boxBlocked() && feet < Y + 0.2f;
        std::snprintf(d, sizeof d, " in %d, feet %+.2f, z %+.2f;", in, feet - Y, pl->pos.z - Z);
        where += d;
    }
    check(sideways, "a player in a shut door's panel gets out sideways", where.c_str());

    const auto hop = [&](int type) {   // one block up, walking at a one-block step of `type`; the highest the feet got
        for (int x = X - 5; x < X; ++x) put(x, Z, Y, TYPE_STONE);
        if (type) put(X, Z, Y + 1, type);
        stand(X - 3.0f, Z + 0.5f, Y + 1.05f);
        pl->yaw = 0;
        float top = 0;
        for (int i = 0; i < 90; ++i) {
            eden_set_move_input(1.0f, 0.0f, 1.0f);
            tick(1);
            top = std::fmax(top, pl->pos.y - pl->boxheight / 2 - (Y + 1));
        }
        eden_set_move_input(0, 0, 1.0f);
        tick(2);
        for (int x = X - 5; x < X; ++x) put(x, Z, Y, TYPE_NONE);
        return top;
    };
    door(3);
    const float atDoor = hop(0);
    put(X, Z, Y + 1, TYPE_NONE);
    put(X, Z, Y, TYPE_STONE);
    const float atStone = hop(TYPE_STONE);
    std::snprintf(d, sizeof d, "at a door %.2f, at stone %.2f", atDoor, atStone);
    check(atDoor < 0.2f && atStone > 0.8f, "autojump climbs a block and not a door's top", d);

    door(0);
    const auto rise = [&](float z) { stand(X + 0.5f, z, Y + 0.05f - pl->boxheight); return pl->canFit(pl->boxheight + 0.5f); };
    const bool under = rise(Z + 0.1f), beside = rise(Z + 0.6f);
    stand(X + 3.5f, Z + 3.5f, Y + 0.05f);
    t->toggleDoor(X, Z, Y);
    const bool underOpen = rise(Z + 0.1f);
    std::snprintf(d, sizeof d, "fits under the panel %d, beside it %d, under an open door %d", under, beside, underOpen);
    check(!under && beside && underOpen, "standing up under a door: only a shut panel is in the way", d);

    // --- 5 ---
    {
        const bool creatures = CREATURES_ON;
        CREATURES_ON = true;
        const auto run = [&](bool open, float* ended) {
            door(0);
            stand(X + 5.0f, Z + 5.0f, Y + 0.05f);
            if (open) t->toggleDoor(X, Z, Y);
            for (int s = -1; s <= 1; s += 2)   // a doorway, so it cannot slip round
                for (int x = 1; x <= 3; ++x)
                    for (int y = 0; y < 3; ++y) put(X + s * x, Z, Y + y, TYPE_STONE);
            put(X, Z, Y + 2, TYPE_STONE);
            int slot = -1;
            if (!SpawnCreatureAt(0, MakeVector(X + 0.5f, Y + 0.6f, Z + 2.5f))) return false;
            CreatureSpawns(&slot);
            tick(2);
            bool refused = false;
            Vector p = MakeVector(0, 0, 0);
            for (int i = 0; i < 240; ++i) {
                CreatureSetVel(slot, MakeVector(0, 0, -3.0f));
                tick(1);
                if (!CreatureRead(slot, nullptr, &p)) return false;
                if (open && !refused && std::fabs(p.z - (Z + 0.5f)) < 0.2f) refused = !t->toggleDoor(X, Z, Y);
                if (p.z < Z - 1.0f) break;
            }
            *ended = p.z - Z;
            RemoveCreature(slot);
            return !open || refused;
        };
        float shut = 0, open = 0;
        const bool a = run(false, &shut);
        bool b = false;
        // Its box turns with a random spawn angle, which jams it in a gap this narrow about 1 time in 100, door or no door.
        for (int tries = 0; tries < 3 && !(b && open < -0.9f); ++tries) b = run(true, &open);
        CREATURES_ON = creatures;
        std::snprintf(d, sizeof d, "shut: %d, ended at %+.2f; open: refused to shut on it %d, ended at %+.2f", a, shut, b, open);
        check(a && shut > 1.0f && b && open < -0.9f, "a creature passes an open door, not a shut one, and it does not shut on one", d);
        site();
    }

    // --- 6 --- no frame in between: nothing else may see the state
    door(0);
    stand(X + 0.5f, Z + 1.5f, Y + 0.05f);
    World::getWorld->fm->sessionWorld = true;
    const bool near = t->doorIsOpen(X, Z, Y);
    stand(X + 0.5f, Z + 0.1f, Y + 0.05f);
    const bool blocks = pl->boxBlocked();
    stand(X + 0.5f, Z + 3.5f, Y + 0.05f);
    Terrain::DoorPanel panel;
    const bool farOpen = t->doorIsOpen(X, Z, Y), farBlocks = t->doorBlocks(X, Z, Y, &panel);
    World::getWorld->fm->sessionWorld = false;
    std::snprintf(d, sizeof d, "1 block off: open %d; in it: blocked %d; 3 off: open %d, blocks %d", near, blocks, farOpen, farBlocks);
    check(near && !blocks && !farOpen && !farBlocks, "in a session a door opens by distance and never blocks", d);

    // --- 2, the reload ---
    stand(X + 3.5f, Z + 3.5f, Y + 0.05f);
    t->toggleDoor(X, Z, Y);
    const bool was = t->doorIsOpen(X, Z, Y);
    if (!quit_to_menu() || !open_world(name, g_opt.height)) return 1;
    t = World::getWorld->terrain;
    eden_console_teleport(X + 3.5f, Y + 1.0f, Z + 3.5f);
    tick(200);
    std::snprintf(d, sizeof d, "open %d; reloaded: type %d, open %d", was, t->getLand(X, Z, Y), t->doorIsOpen(X, Z, Y));
    check(was && t->getLand(X, Z, Y) == TYPE_DOOR1 && !t->doorIsOpen(X, Z, Y), "a reloaded world's doors are shut", d);

    g_app->setFixedEtime(0.0f);
    std::printf("[eden-door] %s (%d failure(s))\n", g_selftestFailures ? "FAILURES" : "ALL PASS", g_selftestFailures);
    return g_selftestFailures ? 1 : 0;
}

}  // namespace g_doors
}  // namespace harness
