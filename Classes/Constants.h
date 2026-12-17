//
//  Constants.h
//  Eden
//
//  Created by Ari Ronen on 11/3/11.
//  Copyright (c) 2011 __MyCompanyName__. All rights reserved.
//

#ifndef Eden_Constants_h
#define Eden_Constants_h

#define P_FOVY 90.0f

#define P_ZNEAR .012f
#define IPAD_WIDTH 1024
#define IPAD_HEIGHT 768
#define IPHONE_WIDTH 480
#define IPHONE5_WIDTH 568
#define IPHONE_HEIGHT 320
#define GRAVITY 20.0f
// H.12: was `#define THIRD_PERSON 0`. Now the runtime camera view (0 first person, 1 third
// person behind, 2 third person front; declared in Globals.h, defined in Globals.mm), so the stock
// THIRD_PERSON sites in Camera/Player/Graphics come alive instead of a second camera being added.
extern int CAMERA_VIEW;
#define THIRD_PERSON (CAMERA_VIEW!=0)

#define EXPLOSION_RADIUS 5
#define EXPLOSION_SOUND_RANGE 48.0f   // blocks: a TNT or firework burst is heard out to here (Resources::distanceGain)

// STOCK_BLOCK_MAX: the highest stock block id. 127 since Stage D.2a (2026-10-10): ids 112-127 are
// the blocks the 2026 game added to NewFormat256z worlds. The stock id space is FULL -- the next
// block type cannot be appended, and these 16 can never get expansion-TNT ("BT") shadows.
// BLOCK_IDS: rows in every per-type table, one per value of the (unsigned since K.1-1) type byte.
// Until K.1-1 both were the one NUM_BLOCKS (127 = highest id = table size - 1). Use
// STOCK_BLOCK_MAX for "is this a stock id" (the multiplayer wire, worldgen, the console's
// numbers) and BLOCK_IDS for table sizes and loops over every byte value.
#define STOCK_BLOCK_MAX 127
#define BLOCK_IDS 256

#define NUM_CREATURES 7
#define M_MOOF 0
#define M_BATTY 1
#define M_GREEN 2
#define M_NERGLE 3
#define M_STUMPY 4
#define M_CHARGER 5
#define M_STALKER 6
#define CHUNK_SIZE 16
#define CHUNK_SIZE2 (CHUNK_SIZE*CHUNK_SIZE)
#define CHUNK_SIZE3 (CHUNK_SIZE*CHUNK_SIZE*CHUNK_SIZE)
#define NOISE_CONSTANT ((128/CHUNK_SIZE)*CHUNK_SIZE)
#define T_SEALEVEL 2

// ---- resident window: RUNTIME, per world (B.5b-2, 2026-10-12) ----
// T_SIZE/T_RADIUS/CHUNKS_PER_SIDE were the compile-time 288/9/18 (stock wrote T_SIZE as
// ((300/CHUNK_SIZE)*CHUNK_SIZE)). They are now macros over globals set by eden_set_window_radius()
// BEFORE Terrain::allocateMemory(), exactly like the world height below and under its three rules:
// a fixed-size declaration uses the *_MAX forms; set before allocate (World::loadWorld does both);
// and nothing on disk depends on it (WORKING/render-distance-runtime-plan-2026-10-11.md §1.2 --
// GSIZE, the bundled map's side, has been the literal 2880 since B.5g). The window is 2R chunks a
// side, corner-centred (Terrain.h windowOriginChunk), and its outer ring is data-only, so the
// meshed radius is (R-1)*16-8 blocks at worst (eden_meshed_radius_blocks()).
// The default IS the old constant, so anything that never calls the setter behaves as before.
#define T_RADIUS_DEFAULT 9
#define T_RADIUS_MIN 4
#define T_RADIUS_MAX 16
#define CHUNKS_PER_SIDE_MAX (T_RADIUS_MAX*2)
#define T_SIZE_MAX (CHUNKS_PER_SIDE_MAX*CHUNK_SIZE)
#define T_SIZE (g_t_size)
#define T_RADIUS (g_window_radius)
#define CHUNKS_PER_SIDE (g_chunks_per_side)

// ---- world height: RUNTIME, per world (256z "New Dawn" support, 2026-08-06) ----
// T_HEIGHT/T_BLOCKS/CHUNKS_PER_COLUMN/MAX_CREATURES_SAVED were compile-time constants
// (64 / 288*288*64 / 4 / 200) until this build learned to read the 256-block-tall .eden
// variant, which stores 16 chunk-bands per column instead of 4. They now expand to
// globals set once per world entry by eden_set_world_height(), BEFORE
// Terrain::allocateMemory() sizes the per-world arrays. Every use site was already
// symbolic, so this is a mechanical substitution -- the exceptions are fixed-size
// declarations, which must use the *_MAX forms below (see docs/world-and-terrain.md
// "Runtime world height" and WORKING/256z-format-backport-plan-2026-08-05.md).
// A 64z world must keep costing exactly what it cost before: the defaults here ARE the
// old constants, and nothing sets 256 unless a loaded file is 256z (version>=5, or the creature-gap test -- S.3b).
#define T_HEIGHT_DEFAULT 64
#define T_HEIGHT_MAX 256
#define CHUNKS_PER_COLUMN_MAX (T_HEIGHT_MAX/CHUNK_SIZE)

// Stage S: the fork's own world container. Named "Emod", not "Eden", by the identity rule in
// port/src/eden_app_identity.h -- the shipped game lists every `*.eden` and would read an `.emod`
// header as a garbage version and rewrite it in place, so it must never carry that extension.
#define EMOD_WORLD_EXTENSION ".emod"
#define MAX_CREATURES_SAVED_MAX 400

#ifdef __cplusplus
extern "C" {
#endif
extern int g_world_height;        // 64 or 256
extern int g_chunks_per_column;   // g_world_height/CHUNK_SIZE  (4 or 16)
extern int g_xz_stride;           // T_SIZE*g_world_height -- blockarray/lightarray x stride
extern int g_t_blocks;            // T_SIZE*T_SIZE*g_world_height
extern int g_column_bytes;        // on-disk column record: 32768 or 131072
extern int g_max_creatures_saved; // creature slots in the save file, DERIVED from the file
void eden_set_world_height(int height);
void eden_set_creature_slots(int slots);
extern int g_window_radius;       // T_RADIUS: 9 by default, T_RADIUS_MIN..T_RADIUS_MAX
extern int g_chunks_per_side;     // CHUNKS_PER_SIDE = 2*g_window_radius
extern int g_t_size;              // T_SIZE = g_chunks_per_side*CHUNK_SIZE (288 by default)
void eden_set_window_radius(int radius);
int eden_meshed_radius_blocks(void);   // (T_RADIUS-1)*CHUNK_SIZE-CHUNK_SIZE/2: 120 at R9

// ---- save strategy: the size at which the whole-file copy stops (256z Stage 3, B5) ----
// Every save used to run on a scratch whole-file COPY of the world (copyItemAtPath: -> .savetmp),
// committed with one rename. Measured against a real 279 MB 256z specimen with NOTHING edited
// (web-port-final:web/tools/headless-save-io-probe.js): 558 MB read + 558 MB written per save -- 2x the file
// each way -- against ~155 KB of actually-changed bytes, plus a transient allocation of the
// ENTIRE file (the read buffer), which on a 32-bit wasm heap cannot succeed at all for the
// multi-GB worlds the 256z format allows. A file at or above this many bytes is saved IN PLACE
// with a small rollback journal instead (FileManager::saveWorld); below it, nothing changes.
// A runtime global rather than a bare #define at the use site so a test can force either path
// on a small world -- see web-port-final:web/tools/headless-save-inplace-test.js.
#define EDEN_SAVE_INPLACE_THRESHOLD_DEFAULT (16ull*1024*1024)
extern unsigned long long g_save_inplace_threshold;
void eden_set_save_inplace_threshold(unsigned long long bytes);

// ---- save strategy: does the rollback journal cover the dirty columns too? (C3) ----
// B5 shipped with a known hole: above the threshold the journal covered only the region an
// APPEND can destroy (the creature block, the directory, everything past them), so a crash
// between journal and commit could leave one dirty column half-old/half-new. C3 (2026-09-02)
// closes it -- saveWorld now also journals the ORIGINAL bytes of every column it is about to
// overwrite at its existing offset, which costs one extra read + write of exactly the columns
// the save was writing anyway. Default TRUE; a probe sets it FALSE to A/B that cost, and it is
// the one-flag rollback if a world ever turns out to dirty enough columns for it to hurt.
extern int g_save_journal_columns;
#ifdef __cplusplus
}
#endif

#define T_HEIGHT (g_world_height)
#define T_BLOCKS (g_t_blocks)
#define CHUNKS_PER_COLUMN (g_chunks_per_column)
#define MAX_CREATURES_SAVED (g_max_creatures_saved)
#define BLOCK_SIZE 1.0f

#define LIGHT_RADIUS 5.0f

enum BLOCK_TYPES{
	TYPE_NONE=0,
	TYPE_BEDROCK=1,
	TYPE_STONE=2,
	TYPE_DIRT=3,
	TYPE_SAND=4,
	TYPE_LEAVES=5,
	TYPE_TREE=6,
	TYPE_WOOD=7,
	TYPE_GRASS=8,
	TYPE_TNT=9,	
	TYPE_DARK_STONE=10,
	TYPE_GRASS2=11,
	TYPE_GRASS3=12,
	TYPE_BRICK=13,
	TYPE_COBBLESTONE=14,
	TYPE_ICE=15,
	TYPE_CRYSTAL=16,	
	TYPE_TRAMPOLINE=17,
    TYPE_LADDER=18,
    TYPE_CLOUD=19,  
    TYPE_WATER=20,
    TYPE_WEAVE=21,	
    TYPE_VINE=22,    
    TYPE_LAVA=23,
    TYPE_STONE_RAMP1=24,
    TYPE_STONE_RAMP2=25,
    TYPE_STONE_RAMP3=26,
    TYPE_STONE_RAMP4=27,
    TYPE_WOOD_RAMP1=28,
    TYPE_WOOD_RAMP2=29,
    TYPE_WOOD_RAMP3=30,
    TYPE_WOOD_RAMP4=31,
    TYPE_SHINGLE_RAMP1=32,
    TYPE_SHINGLE_RAMP2=33,
    TYPE_SHINGLE_RAMP3=34,
    TYPE_SHINGLE_RAMP4=35,
    TYPE_ICE_RAMP1=36,
    TYPE_ICE_RAMP2=37,
    TYPE_ICE_RAMP3=38,
    TYPE_ICE_RAMP4=39,   
    TYPE_STONE_SIDE1=40,
    TYPE_STONE_SIDE2=41,
    TYPE_STONE_SIDE3=42,
    TYPE_STONE_SIDE4=43,
    TYPE_WOOD_SIDE1=44,
    TYPE_WOOD_SIDE2=45,
    TYPE_WOOD_SIDE3=46,
    TYPE_WOOD_SIDE4=47,
    TYPE_SHINGLE_SIDE1=48,
    TYPE_SHINGLE_SIDE2=49,
    TYPE_SHINGLE_SIDE3=50,
    TYPE_SHINGLE_SIDE4=51, 
    TYPE_ICE_SIDE1=52,
    TYPE_ICE_SIDE2=53,
    TYPE_ICE_SIDE3=54,
    TYPE_ICE_SIDE4=55,
    TYPE_SHINGLE=56,
    TYPE_GRADIENT=57,
    TYPE_GLASS=58,  
    TYPE_WATER3=59,   
    TYPE_WATER2=60,    
    TYPE_WATER1=61,
    TYPE_LAVA3=62,
    TYPE_LAVA2=63,
    TYPE_LAVA1=64,   
    TYPE_FIREWORK=65,  
    TYPE_DOOR1=66,
    TYPE_DOOR2=67,
    TYPE_DOOR3=68,
    TYPE_DOOR4=69,
    TYPE_DOOR_TOP=70,
    TYPE_GOLDEN_CUBE=71,
    TYPE_LIGHTBOX=72,
    TYPE_FLOWER=73,
    TYPE_STEEL=74,
    TYPE_PORTAL1=75,
    TYPE_PORTAL2=76,
    TYPE_PORTAL3=77,
    TYPE_PORTAL4=78,
    TYPE_PORTAL_TOP=79,
    
   
   // TYPE_EMPTY_SPACE=80,
   TYPE_CUSTOM=80,
     TYPE_BLOCK_TNT=81,
    TYPE_BTGRASS=82,
    TYPE_BTDARKSTONE=83,
    TYPE_BTSTONE=84,
    TYPE_BTDIRT=85,
    TYPE_BTSAND=86,
    TYPE_BTTNT=87,
    TYPE_BTWOOD=88,
    TYPE_BTSHINGLE=89,
    TYPE_BTGLASS=90,
    TYPE_BTGRADIENT=91,
    TYPE_BTTREE=92,
    TYPE_BTLEAVES=93,
    TYPE_BTBRICK=94,
    TYPE_BTCOBBLESTONE=95,
    TYPE_BTVINES=96,
    TYPE_BTLADDER=97,
    TYPE_BTICE=98,
    TYPE_BTCRYSTAL=99,
    TYPE_BTTRAMPOLINE=100,
    TYPE_BTCLOUD=101,
    TYPE_BTSTONESIDE=102,
    TYPE_BTWOODSIDE=103,
    TYPE_BTICESIDE=104,
    TYPE_BTSHINGLESIDE=105,
    TYPE_BTFENCE=106,
    TYPE_BTWATER=107,
    TYPE_BTLAVA=108,
    TYPE_BTFIREWORK=109,
    TYPE_BTLIGHTBOX=110,
    TYPE_BTSTEEL=111,
    // 112-127: the 2026 game's NewFormat256z blocks (Stage D.2a). Names are VuencEdit's
    // (in-game reports); no stock art exists, so they draw as flat-colour placeholders.
    TYPE_ORE_SAND=112,
    TYPE_SPACE_STONE=113,
    TYPE_CARPET=114,
    TYPE_SNAKESKIN=115,
    TYPE_OBSIDIAN=116,
    TYPE_CHEESE=117,
    TYPE_SPACE_DIRT=118,
    TYPE_SPACE_GRASS=119,
    TYPE_MOSS=120,
    TYPE_DARK_MATTER=121,
    TYPE_SPACE_SAND=122,
    TYPE_SNOW=123,
    TYPE_MOONROCK=124,
    TYPE_BASALT=125,
    TYPE_DARK_TILE=126,
    TYPE_ALGAE=127,
    
};
#define IS_FLAMMABLE       0b00000000000000000001
#define IS_NOTSOLID        0b00000000000000000010
#define IS_RAMP            0b00000000000000000100
#define IS_SIDE            0b00000000000000001000
#define IS_RAMPORSIDE      0b00000000000000010000
#define IS_ATLAS2          0b00000000000000100000
#define IS_LIQUID          0b00000000000001000000
#define IS_WATER           0b00000000000010000000
#define IS_LAVA            0b00000000000100000000
#define IS_COLOREDSPECIAL  0b00000000001000000000
#define IS_GRASS           0b00000000010000000000
#define IS_ICE             0b00000000100000000000
#define IS_OBJECT          0b00000001000000000000
#define IS_DOOR            0b00000010000000000000
#define IS_PORTAL          0b00000100000000000000
#define IS_HARD            0b00001000000000000000
#define IS_BLOCKTNT        0b00010000000000000000
// K.1-3: the "missing" placeholder (BlockRegistry): a palette byte with no loaded definition, or a byte
// >= 128 with no palette entry. Runtime only (blockinfo never reaches a file); the mesher draws it unpainted.
#define IS_MISSING         0b00100000000000000000
// K.2-2: behaviour traits a mod block can carry (WORKING/data-driven-content-plan-2026-11-01.md §3.3),
// read through Classes/BlockTraits.h; each replaced a `type==TYPE_X` list at its sites.
#define IS_CLIMB           (1<<18)   // ladder, vine: Player::vertc climbs it
#define IS_BOUNCY          (1<<19)   // trampoline: a landing doubles the rebound
#define IS_SLIPPERY        (1<<20)   // ice and its ramps/sides: standing on it sets onIce (IS_ICE keeps "melts")
#define IS_BLASTPROOF      (1<<21)   // bedrock, steel: Terrain::explode leaves it
#define IS_UNBREAKABLE     (1<<22)   // bedrock, golden cube: mining and destroyBlock refuse it
#define IS_NOSHADOW        (1<<23)   // cloud, glass, weave: no baked-shadow caster (shadow_buildCasterTable)
#define IS_USABLE          (1<<24)   // K.6-1b, mod blocks only: a build-mode tap fires `use` (how="tap") and builds nothing


// Tiles per atlas strip (atlas.png and atlas2.png are both 32 x 32*ATLAS_TILES). Stock was 32, baked in
// as glScalef(1,1/32,1) and type/32 -- every atlas-UV consumer now reads this instead (D.2t).
#define ATLAS_TILES 128
// A greyscale 112-127 face, and its unpainted colour twin.
#define IS_NEWBLOCK_TEX(bf) ((bf)>=TEX_NEWBLOCK&&(bf)<TEX_NEWBLOCK+16)
#define NEWBLOCK_COLOR_TEX(bf) ((bf)-TEX_NEWBLOCK+TEX_NEWBLOCK_COLOR)

enum BLOCK_TEXTURES{
	TEX_GRASS_TOP=0,
    TEX_GRASS_SIDE_COLOR=1,
    TEX_GRASS_SIDE=2,
    TEX_DIRT=3,
    TEX_SAND=4,
    TEX_STONE=5,
	TEX_BEDROCK=6,	
    TEX_TREE_SIDE=7,
	TEX_TREE_VERT=8,	
	TEX_WOOD=9,			
	TEX_TNT_SIDE_COLOR=10,
    TEX_TNT_SIDE=11,
	TEX_TNT_TOP_COLOR=12,
    TEX_TNT_TOP=13,
	TEX_GRASS_TOP2=14,
	TEX_DARK_STONE=15,
	TEX_LEAVES=16,	
	TEX_STEEL=17,
	TEX_BLOCKTNT=18,
	TEX_BRICK_COLOR=19,
    TEX_BRICK=20,
	TEX_COBBLESTONE=21,	
	TEX_CRYSTAL=22,
	TEX_LIGHTBOX=23,
    TEX_LADDER=24,
    TEX_CLOUD=25,   
    TEX_VINE=26,
    TEX_SHINGLE=27,
    TEX_GRADIENT=28,
    TEX_ICE=29,
    // D.2t: the atlas grew to 64 tiles (ATLAS_TILES). 32-47 are blocks 112-127 drawn unpainted (the art
    // carries its colour, drawn white); 48-63 the same 16 in greyscale, which blockTypeFaces names and the
    // paint multiplies onto. Art: the 2026 game's atlas (port/tools/atlas-d2t.py).
    TEX_NEWBLOCK_COLOR=32,
    TEX_NEWBLOCK=48,
    // H.14: the atlas grew again, to 128 tiles. 64 is the 1.x flower patch (grass3o.png, full colour, so
    // it is never tinted: paint stays white). Block 12 (TYPE_GRASS3) draws it on top, grass sides.
    TEX_GRASS_FLOWER=64,
    // K.1-3: the "missing" block (a magenta/black checker, port/tools/atlas-k13.py): every face of a type
    // byte >= 128 whose palette entry has no loaded definition (BlockRegistry, D4/D12). atlas.png only.
    TEX_MISSING=65,
    
    
    TEX_GLASS=0,	
    TEX_WEAVE=8,
    TEX_WATER=16,
    TEX_LAVA=24,
    TEX_TRAMPOLINE=30,
    TEX_FIREWORK=31,
    
};

#endif
