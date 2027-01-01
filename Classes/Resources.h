//
//  Resources.h
//  prototype
//
//  Created by Ari Ronen on 10/13/10.
//  Copyright 2010 __MyCompanyName__. All rights reserved.
//
#ifndef Eden_Resources_h
#define Eden_Resources_h



#include "Texture2D.h"
#include "Vector.h"
#include <vector>
#define MAX_SOURCES 10
// OPT.F2: ms of game-texture decode/upload per frame while a world loads (a texture is never split; at least one a frame).
#define GAME_TEX_FRAME_MS 5.0f

class Resources {
public:
    static Resources *getResources;
    
	Texture2D* atlas;
    Texture2D* atlas2;
    Texture2D* csbkg;
    
    std::vector<Texture2D*> textures;
	std::vector<Texture2D*> menutextures;
	float burnSoundTimer,playing;
	int playmusic,playsound;
	int burn_id;
	float landingEffectTimer;
	
    Resources();
    ~Resources();
    CGPoint getBlockTex(int type);
    Texture2D* getTex(int idx);
    Texture2D* getMenuTex(int idx);
    int getSkin(int model_type,int color,int state);
    int playSound(int soundid,float gain=1.0f);
    // AUD.3b: the one distance rule (1 at the source, linear to 0 at `range` blocks from the player) and a one-shot at a point.
    static float distanceGain(Vector pos,float range);
    int playSoundAt(int soundid,Vector pos,float range);
    void playThunder(int variation);   // AT.4: S_THUNDER variation 0 close .. 2 distant (no repeat filter)
    int playLoopedSound(int soundid);
    int startedBurn(float length,Vector pos);
    void endBurnId(int idx);
    void stopSound(int soundId);
    void endBurn();
    CGPoint getBlockTexShort(int type);
    void loadMenuTextures();
    void unloadMenuTextures();
    void loadGameAssets();
    // Q.3 / OPT.F2: the game textures a slice at a time (<= `budgetMs`, at least one texture; <= 0 = all). True once the
    // whole set is up. World::loadWorld steps it each frame while a world loads; loadGameAssets finishes whatever is left.
    bool stepGameTextures(float budgetMs);
    bool gameTexturesReady() const;
    bool stepGameSounds();   // likewise for the few slow-to-decode effects; true once they are cached
    void abandonGameTextures();   // a failed load: free the half-built set
    void unloadGameAssets();
    void update(float etime);
    void playMenuTune();
    void stopMenuTune();
    void musicToggled(bool on);   // the Music setting's side effect (port, 2026-10-05)
    void soundEventBed(int actionid);
    void soundEventBed(int actionid,Vector location);
    void soundEventProximity(int actionid);
    void soundEventProximity(int actionid,Vector location);
    static bool testSharedLayer;   // AUD.3c --audio-mutate=shared-layer: proximity on the bed's layer (stock 2.1's bug)
    // Two more independent point-source proximity ambiences, each its own channel (see
    // docs/resources-and-audio.md) so they never fight the bed/water-lava-proximity layers or each
    // other. Unlike soundEventProximity these aren't part of the AMBIENT_* enum/ambientFiles table --
    // just an on/off + a location, since each is always the same single file.
    void soundEventPortalProximity(bool active,Vector location);
    void soundEventTreasureProximity(bool active,Vector location);
    int getDoorTex(int color);
    Texture2D* getPaintTex(int color);
    Texture2D* getPaintedTex(int type,int color);
    Texture2D* getArtTex(int id);   // ART_* below: port art outside the stock table
    void voSound(int action,int type,Vector location);
    // K.2-4 (data-driven-content plan D10): mod pack tiles in the free atlas slots (atlas.png 66..127,
    // atlas2.png 32..127), 32x32 RGBA each. An atlas whose composition changed is re-uploaded whole
    // (stock pixels + these tiles, mips regenerated); an empty list puts the stock atlases back. The stock
    // pixels are decoded from the bundle the first time a mod tile is needed and kept. Main thread (GL).
    struct AtlasTile { int atlas, index; const uint8_t* rgba; };
    void setModTiles(const std::vector<AtlasTile>& tiles);
    int atlasUploads(int atlas) const { return atlasUploadCount[atlas==2]; }   // --packs-selftest; the horizon's colours
    // The RGBA the live atlas was last built from when it holds mod tiles (empty: the stock upload).
    const std::vector<uint8_t>& atlasModPixels(int atlas) const { return modAtlasPx[atlas==2]; }
    
private:
    std::vector<uint8_t> stockAtlasPx[2];   // K.2-4: decoded atlas.png / atlas2.png (empty until needed)
    std::vector<uint8_t> modAtlasPx[2];     // what the live atlas holds when it is not stock (empty: stock)
    int atlasUploadCount[2] = {0, 0};
    int gameSndNext = 0;                    // AUD.3d: how many of the slow effects are cached
    int gameTexNext = 0;                    // OPT.F2: how many of the game set are loaded (kGameTexCount: all)
    void unloadGameTextures();
    void loadGameTextures();
};

#define NUM_AMBIENT 17
#define AMBIENT_NONE -1
#define AMBIENT_UNDERWATER 0
#define AMBIENT_RIVER 1
#define AMBIENT_LAVA 2
#define AMBIENT_SKYHIGH 3
#define AMBIENT_CAVE 4
#define AMBIENT_OPEN 5
#define AMBIENT_GRASSLANDS 6
#define AMBIENT_BEACH 7
#define AMBIENT_GRASSBADLANDS 8
#define AMBIENT_MARSHBADLANDS 9
#define AMBIENT_RIVERLANDS 10
#define AMBIENT_PYRAMID 11
#define AMBIENT_OASIS 12
#define AMBIENT_NIGHT 13
#define AMBIENT_MOUNTAIN 14
#define AMBIENT_LAVABADLANDS 15
#define AMBIENT_SNOWMOUNTAIN 16



#define NUM_VO_ACTIONS 10

#define VO_WALKING 9
#define VO_STRETCHING 1
#define VO_SCARED 2
#define VO_RELIEVED 3
#define VO_APPROACH 4
#define VO_ONFIRE 5
#define VO_IDLE 6
#define VO_HIT 7
#define VO_EXCITED 8
#define VO_ANGRY 0

#define NUM_SOUNDS 81

enum SOUND_TYPES{
    S_LADDER=0,
    S_VINE=1,
    S_BOUNCE=2,
    S_LAND_SOFT=3,
    S_LAND_HARD=4,
    S_PAINT_BLOCK=5,
    S_LAVA_BURN=6,
    S_ICE_LOOP=7,
    S_EXPLODE=8,
    S_BUILD_WOOD=9,
    S_BUILD_WATER=10,
    S_BUILD_STONE=11,
    S_BUILD_LEAVES=12,
    S_BUILD_LAVA=13,
    S_BUILD_GLASS=14,
    S_BUILD_DIRT=15,
    S_BUILD_GENERIC=16,
    S_BREAK_WOOD=17,
    S_BREAK_WATER=18,
    S_BREAK_STONE=19,
    S_BREAK_LEAVES=20,
    S_BREAK_LAVA=21,
    S_BREAK_DIRT=22,
    S_ATTEMPT_FIRE=23,
    S_SPLASH_BIG=24,
    S_SPLASH_SMALL=25,
    S_FOOTSTEPS_HARD=26,
    S_FOOTSTEPS_SOFT=27,
    S_SWOOSH=28,
    S_FIRE_SUCCEED=29,
   
    S_CREATURE_VANISH=30,
    S_CREATURE_PICKEDUP=31,
    S_FLAMELOOP=32,
    S_CAMERA=33,
    S_BREAK_GLASS=34,
    
    S_HIT=35,
    S_BREAK_GENERIC=36,
    S_DOOR_OPEN=37,
    S_DOOR_CLOSED=38,
    S_FIREWORK_EXPLODE=39,
    S_FIREWORK_FUSE=40,
    S_FIREWORK_LIFTOFF=41,
    S_TREASURE_PICKUP=42,
    S_TREASURE_PLACE=43,
    S_DEATH_BY_LAVA=44,
    S_DEATH_BY_CREATURE=45,
    S_DEATH_BY_TNT=46,
    S_BUILD_METAL=47,
    S_BUILD_LIGHT=48,
    S_CHANGE_LIGHT=49,
    S_ENTER_PORTAL=50,
    S_GOOP_EXPLODE=51,
    S_METAL_DESTROY=52,
    S_MENU_BUTTON_PRESS=53,
    S_MENU_BUTTON_RELEASE=54,
    S_SKY_CHANGE_DARK_TO_LIGHT=55,
    S_SKY_CHANGE_LIGHT_TO_DARK=56,
    S_SKY_PAINTING=57,
    S_WARP_HOME_ACTIVATED=58,
    S_WARP_HOME_LOCATION_SET=59,
    S_WORLD_SAVED=60,
    S_EXIT_WORLD=61,
    // menu_button_press/release_01.mp3 sound noticeably different from variations 02-05 (the web
    // port's settings-panel switch toggles are the only place that's wanted) — pulled out of the
    // S_MENU_BUTTON_PRESS/RELEASE random-variation pool below and given their own single-variation
    // IDs instead, so ordinary button clicks never roll them.
    S_SWITCH_TOGGLE_ON=62,
    S_SWITCH_TOGGLE_OFF=63,
    // Wired up from previously-unused media/sound/game + media/new_sound files (see
    // docs/resources-and-audio.md). S_ICE_LOOP_* are picked by Player::move based on the player's
    // current ice-sliding speed (see the [S_ICE_LOOP_SLOW..FAST] comment in Resources.cpp); S_ICE_TURN
    // fires on the existing 45-degree auto-turn detection at ice wedges/ramps.
    S_ICE_LOOP_SLOW=64,
    S_ICE_LOOP_MEDIUM=65,
    S_ICE_LOOP_FAST=66,
    S_ICE_TURN=67,
    // Touch-only on-screen controls (Joystick.cpp / Hud.cpp's jump button) — no equivalent for
    // keyboard/gamepad input, which never had press/release sounds to begin with.
    S_JOYSTICK_BEGIN=68,
    S_JOYSTICK_RELEASE=69,
    S_JUMP_BUTTON_PRESS=70,
    S_JUMP_BUTTON_RELEASE=71,
    // Played once, randomly, when a new world is successfully created (Hud::handlePickMenu).
    S_MODE_SELECTION=72,
    // H.6/H.9: the player's jump, the four material TNT blasts (picked by the blast's majority
    // material, Terrain::explode) and the respawn fade-in (played after the warp's load, see
    // Terrain::update's pendingRespawnSound).
    S_JUMP=73,
    S_TNT_DIRT=74,
    S_TNT_STONE=75,
    S_TNT_MIX=76,
    S_TNT_MIX_GLASS=77,
    S_RESPAWN=78,
    S_THUNDER=79,   // AT.4: 3 variations, close -> distant (thunder_01..03.mp3)
    S_CHAT=80,      // MPR.3: another player's chat line (chat_blip.mp3, ours)
};
// The menu's pictures, in menuTexFiles' order (Resources.cpp).
enum MENU_TYPES{
	MENU_LOGO,
	MENU_GROUND,
	MENU_SKY,
	MENU_PINWHEEL,
	MENU_TREESLEFT,
	MENU_TREESRIGHT,
	MENU_TEX_COUNT
};

// The game's pictures, in kGameTexFiles' order (Resources.cpp): a new one goes in both.
enum ICON_TYPES{
    ICO_MOOF,
    ICO_MINE,
    ICO_BURN,
    ICO_JUMP,
    ICO_SMOKE,
    ICO_JOYSTICK_BACK,
    ICO_JOYSTICK_FRONT,
    ICO_COLOR_SELECT_BACKGROUND,
    ICO_PAINT,
    ICO_SKY_BOX,
    ICO_BUILD2,
    ICO_BUILD3,
    ICO_MINE_ACTIVE,
    ICO_PAINT_ACTIVE,
    ICO_BUILD2_ACTIVE,
    ICO_BUILD3_ACTIVE,
    ICO_BURN_ACTIVE,
    ICO_JUMP_ACTIVE,
    SKIN_MOOF,
    SKIN_MOOFRAGE,
    SKIN_MOOFBLINK,
    SKIN_BATTY,
    SKIN_BATTYRAGE,
    SKIN_BATTYBLINK,
    SKIN_GREEN,
    SKIN_GREENRAGE,
    SKIN_GREENBLINK,
    SKIN_NERGLE,
    SKIN_NERGLERAGE,
    SKIN_NERGLEBLINK,
    SKIN_STUMPY,
    SKIN_STUMPYRAGE,
    SKIN_STUMPYBLINK,
    ICO_SHADOW,
    ICO_OPEN_MENU,
    ICO_DOOR,
    ICO_SKY_BOX_BW,
    ICO_FLOWER,
    ICO_PORTAL,
    ICO_SPHEREMAP,
    ICO_BUILD2_TOP,
    ICO_BUILD_PLUS,
    ICO_SWIRL,
    ICO_BUILD3_TOP,
    ICO_FLOWER_ICO,
    ICO_GOLDCUBE,
    ICO_PORTAL2,
    ICO_DOOR2,
    SKIN_CHARGER,
    SKIN_CHARGERRAGE,
    SKIN_CHARGERBLINK,
    SKIN_STALKER,
    SKIN_STALKERRAGE,
    SKIN_STALKERBLINK,
    SPRITE_FLAME,
    TEXT_NUMBERS,
    ICOICO_GOLDCUBE_ACTIVE,
    ICOICO_FLOWER_ACTIVE,
    ICOICO_DOOR_ACTIVE,
    ICOICO_PORTAL_ACTIVE,
    ICO_TEX_COUNT
};

// Port art (the Maysunbo set, 2026-10-27; media/ui) and the button art drawn mipmapped. Resources::getArtTex
// loads each on first use and keeps it for the app's life, like GLWidgets' icon atlas.
enum {
    ART_SIGN_ICON,       // the Sign tool's picker cell and HUD block button
    ART_CMD_BLOCK,       // a command block's face (SignRenderer's skin) and its picker cell
    ART_CROUCH,          // the touch Crouch / Fly-down button, idle
    ART_CROUCH_ACTIVE,   // ... held
    ART_CONSOLE,         // the pause menu's Console row
    ART_CHAT,            // the multiplayer chat button
    ART_SKY_SPRITES,     // DN.4: media/sky_sprites.png, 32x16 atlas: stepped sun (left) and moon (right), no mips
    ART_FLAG,            // the building tools' button: report_flag.png
    ART_FLAG_ACTIVE,     // ... in Select mode: with the tools' halo, on a 128 px canvas
    ART_SIZE_WHOLE,      // the small-block size button, on whole blocks: blocktoggle1.png
    ART_SIZE_SMALL,      // ... on 1/2 or 1/4: blocktoggle2.png
    ART_FLY_OFF,         // the fly button, by fly_get_state(): walking
    ART_FLY,             // ... flying
    ART_NOCLIP,          // ... noclip
    ART_SERVER_MENU,     // the server menu's button, beside the chat's
    ART_COUNT
};


#endif