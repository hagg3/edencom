// Settings.cpp — the port's settings model (pass 28).
//
// WHAT THIS REPLACES
// `Classes/SettingsMenu.cpp` draws a fixed 5-row GL panel of ON/OFF images with hard-coded pixel
// rects (`rect_on[j].origin.x = 300+115` and friends), reachable only from the main menu's Options
// button. It is not extensible — every row is a hand-placed texture and a hard-coded `if` in both
// update() and render() — and there is nowhere to put a slider at all.
//
// Every setting, the stock five (Health, Auto-jump, Creatures, Sound effects, Music) included, is one
// row of kSettings[] (what it looks like) plus one entry of kBindings[] (what its value does: a float
// it is copied to, an apply hook, or both). QA.19 replaced the 80-branch strcmp chain and the stock
// rows' second store (SettingsMenu::properties[]/save(), whose load() stomped port rows) with that
// table; a value row without a binding fails eden_settings_check_bindings (--console-selftest).
//
// PERSISTENCE is eden_prefs for everything: a row's value in
// thousandths under its key, except the stock five, which keep stock 2.1's names and 0/1 ints
// ("Health", "Autojump", "Creatures", "Sound effects", "Music": SettingBinding::stock) so existing
// prefs files read back. SettingsMenu::load() still reads those five once at construction, through
// eden_settings_boot_stock(), so the title tune obeys Music before this model loads.
#include "ChatFeed.h"
#include "../shim/foundation/eden_base.h"
#include "../shim/foundation/eden_image.h"
#include "../shim/foundation/eden_prefs.h"
#include "../../../Classes/SettingsKinds.h"
#include "eden_settings.h"   // QA.19: the accessors below, declared once
#include "../../../Classes/World.h"
#include "../../../Classes/Menu.h"
#include "../../../Classes/SettingsMenu.h"
#include "../../../Classes/Resources.h"
#include "../../../Classes/BuildTools.h"
#include "../../../Classes/Player.h"        // QA.19: health/autojump/invert_look targets
#include "../../../Classes/MpWorld.h"       // QA.19: creatures (MpWorld::gateCreatures)
#include "../../../Classes/Globals.h"       // CREATURES_ON
#include "../../../Classes/Input.h"
#include "../../../Classes/SimpleAudioEngine.h"
#include "../../../Classes/Shadow.h"          // H.2: the shadows row
#include <algorithm>
#include <string>
#include <cstdlib>   // getenv (S.5e: EDEN_UPGRADE_256Z)
#include "DisplayProfile.h"
#include "ActiveInput.h"
#include "../shim/foundation/platform_shims.h"   // (Phase N Stage 1)
#include "../../../Classes/Renderer.h"           // G.5b-4: Original lighting
#include <cstdio>
#include <cstring>
#include <cmath>
#include "../../../Classes/SkyCycle.h"    // DN.2: day_night_cycle / day_length
#include "../../../Classes/Weather.h"     // SX.6: snowline / mistheight
#include "../../../Classes/Horizon.h"    // RD.7f: horizon::g_mode
#include "../../../Classes/GLDialog.h"    // RD.8: the reopen popup
#include "../../../Classes/TouchLook.h"   // Stage L: TOUCH_LOOK_* globals the touch_look_* rows write

// ---------------------------------------------------------------------------------------------
// The schema. Order here IS the display order; `group` drives the section headings in the panel.
// `kind`: 0 = toggle (0/1), 1 = range, 2 = enum (a small label list, value is the 0-based index
// into `options`). What a row's value does is its kBindings[] entry (QA.19), further down.
// ---------------------------------------------------------------------------------------------
// KIND_KEY (3) is NOT used by any kSettings[] row — it is the row-kind constant the GL keybinds
// screen dispatches on, and it lives here so the kind space stays one enumeration. See the
// KEYBINDS section near the bottom of this file for why a keybind is a parallel table.
// MP.8: KIND_TEXT (4) is a string row (Experiments > Matchmakers): its value lives in g_text[], not
// g_value[], persists as a string, and has no float meaning (min/max/step/def are unused).
// SX.1 (WORKING/settings-ux-audit-2026-11-06.md §4.1): KIND_PAGE (5) is an "Open" row that opens the
// sub-page named in its `options` (SettingsMenu's kPages[]); KIND_HEADING (6) is a label-only section
// heading. Neither has a value: never persisted, never a cvar (the console skips kind >= KIND_TEXT). KIND_ACTION (8, reserved: no row uses it since the tutorial shelved) is a button row: the same.
// SX.6 (audit §4.2): KIND_CVAR (7) is a row that SHOWS a console variable owned elsewhere (`options` = its
// name, e.g. "world.time"): the GL screen draws it as the cvar's own kind with the cvar's range, and reads and
// writes through the cvar's get/set. No value here: never persisted (the owner saves it: world ones in the
// .emod at the next commit), never re-bridged as a cvar. A value that persists in eden_prefs is an ordinary
// row instead, and its cvar is derived from it (eden_settings_cvar): one table either way.
// SX.6: when the GL screen shows a row. SCOPE_WORLD rows need a world in play (in a multiplayer session they
// stay, badged "temporary": U3); SCOPE_NO_WORLD rows stand in for them on the title screen's Settings.

struct Setting {
    const char* key;      // persistence key
    const char* label;
    const char* group;
    int   kind;
    float min, max, step;
    float def;
    const char* hint;     // one line of explanation, shown under the control
    const char* options;  // KIND_ENUM: comma-separated labels, e.g. "Auto,Touch,Keyboard+Mouse". KIND_PAGE: the page id it opens
    const char* parent;   // key of a KIND_TOGGLE row this one depends on (muted while that is off), or NULL.
                          // TRAILING on purpose: positional init leaves it NULL for every row that omits it.
    // SX.1: DISPLAY placement only, decoupled from `group`. `group` names the console variable
    // (lower(group) + "." + key) and must never change for a shipped row; `page` says where the row is
    // drawn: a sub-page id from SettingsMenu's kPages[] or another tab's group. NULL = the group's tab.
    // Trailing, like `parent`, so rows that omit it are untouched.
    const char* page;
    int scope;            // SX.6: SCOPE_*; trailing, 0 = always shown
};

static Setting kSettings[] = {   // mutable only for kMobileRows[] (N.6-2b), applied once before main()
  // key                 label                group        kind         min  max  step  def   hint                                                                options
  { "health",            "Health",            "Gameplay",  KIND_TOGGLE, 0,   1,   1,   1,  NULL,                     NULL },
  { "autojump",          "Auto-jump",         "Gameplay",  KIND_TOGGLE, 0,   1,   1,   1,  NULL,                            NULL },
  { "creatures",         "Creatures",         "Gameplay",  KIND_TOGGLE, 0,   1,   1,   1,  NULL,                       NULL },
  { "crouch",            "Crouch mode",       "Experiments", KIND_TOGGLE, 0,   1,   1,   0,  NULL, NULL, NULL, "Gameplay" },
  { "hotbar",            "Hotbar",            "Gameplay",  KIND_TOGGLE, 0,   1,   1,   1,  NULL, NULL },
  // Fly mode lives in Gameplay (was Experiments). The four sliders default to the original feel
  // (accel 10x walk, drag .995/frame, rise/fall JUMP_SPEED*3, no speed cap); see FLY_* in Classes/Player.cpp.
  { "fly",               "Allow fly",         "Gameplay",  KIND_TOGGLE, 0,   1,   1,   0,  NULL,                   NULL },
  { "fly_accel",         "Fly acceleration",  "Gameplay",  KIND_RANGE,  .05f,   1, .05f,   1,  NULL, NULL, "fly" },
  { "fly_max_speed",     "Fly top speed",     "Gameplay",  KIND_RANGE,  0, 100,   1,   0,  "0 is unlimited.", NULL, "fly" },
  { "fly_braking",       "Fly braking",       "Gameplay",  KIND_RANGE,  0,   1, .05f,   0,  NULL, NULL, "fly" },
  { "fly_vertical",      "Fly rise/fall speed", "Gameplay", KIND_RANGE, .05f,   1, .05f,   1,  NULL, NULL, "fly" },
  { "noclip_speed",      "Noclip speed",      "Gameplay",  KIND_RANGE,  10, 100,   5,  60,  NULL, NULL, "fly" },
  { "heading_world_all", "All worlds", "World", KIND_HEADING, 0, 0, 0, 0, NULL, NULL },
  { "day_night_cycle",   "Day/night cycle",   "Gameplay", KIND_TOGGLE, 0,   1,   1,   0,  NULL, NULL, NULL, "World" },
  { "day_length",        "Day length",        "Gameplay", KIND_ENUM,   0,   3,   1,   1,  NULL, "10 min,20 min,40 min,60 min", "day_night_cycle", "World" },
  // AT.1a (WORKING/atmosphere-plan-2026-11-05.md A6): random rain/snow/storms/mist. Works with the cycle off.
  // Classes/Weather (AT.1b) reads eden_weather_enabled(); off = nothing runs, nothing is saved.
  { "weather",           "Weather",           "Gameplay", KIND_TOGGLE, 0,   1,   1,   0,  "Rain, snow, storms and mist come and go.", NULL, NULL, "World" },
  // SX.9: how often (clear spells' length) and how often storms follow rain; Normal = the plan's shares.
  { "frequency",         "Weather frequency", "Weather", KIND_ENUM, 0,   2,   1,   1,  "Normal is about 4 days in 10.", "Rare,Normal,Often", "weather", "World" },
  { "storms",            "Storms",            "Weather", KIND_ENUM, 0,   3,   1,   2,  NULL, "Off,Rare,Normal,Often", "weather", "World" },
  { "weather_tuning_open", "Weather tuning",  "World", KIND_PAGE, 0,   0,   0,   0,  NULL, "weathertune", "weather" },
  // SX.6: the open world's own clock and weather (audit §4.3), through their cvars. Saved with the world at its
  // next save (records SKY_CLOCK, WEATHER); in a multiplayer session they only change this device's view (U3).
  { "heading_world_this", "This world", "World", KIND_HEADING, 0, 0, 0, 0, "Saved with this world.", NULL, NULL, NULL, SCOPE_WORLD },
  { "heading_world_none", "This world", "World", KIND_HEADING, 0, 0, 0, 0, "Open a world to change its time and weather.", NULL, NULL, NULL, SCOPE_NO_WORLD },
  { "world_time",        "Time of day",       "World", KIND_CVAR, 0,   0,   0,   0,  NULL, "world.time", NULL, NULL, SCOPE_WORLD },
  { "world_locktime",    "Lock time of day",  "World", KIND_CVAR, 0,   0,   0,   0,  NULL, "world.locktime", "day_night_cycle", NULL, SCOPE_WORLD },
  { "weather_now",       "Weather now",       "World", KIND_CVAR, 0,   0,   0,   0,  NULL, "weather.now", "weather", NULL, SCOPE_WORLD },
  { "weather_lock",      "Lock weather",      "World", KIND_CVAR, 0,   0,   0,   0,  NULL, "weather.lock", "weather", NULL, SCOPE_WORLD },
  // SX.6: World > Weather tuning. Group "Weather" makes them the weather.snowline / weather.mistheight cvars
  // (they were hand-made cvars holding session values; now persisted like any setting, for all worlds).
  { "snowline",          "Snowline",          "Weather", KIND_RANGE, 0,   1, .05f, .75f, NULL, NULL, NULL, "weathertune" },
  { "mistheight",        "Mist height",       "Weather", KIND_RANGE, 0,   1, .05f, .40f, NULL, NULL, NULL, "weathertune" },

  // SX.3: two clean trees. Ambience beds follow the Music toggle (Resources::soundEventBed), so they are Music children (U7).
  { "master_volume",     "Master volume",     "Audio",     KIND_RANGE,  0,   1, .05f,  1,  NULL,                  NULL },
  { "mute_in_background", "Mute in background", "Audio",   KIND_TOGGLE, 0,   1,   1,   0,  NULL,            NULL },
  { "music",             "Music",             "Audio",     KIND_TOGGLE, 0,   1,   1,   1,  NULL,                                                               NULL },
  { "music_volume",      "Music volume",      "Audio",     KIND_RANGE,  0,   1, .05f,  1,  NULL,                                                               NULL, "music" },
  { "ambience_volume",   "Ambience volume",   "Audio",     KIND_RANGE,  0,   1, .05f,  1,  NULL,                                                               NULL, "music" },
  { "night_ambience", "Night ambience", "Audio", KIND_TOGGLE, 0,   1,   1,   0,  NULL, NULL, "music", "Experiments" },
  { "sound",             "Sound effects",     "Audio",     KIND_TOGGLE, 0,   1,   1,   1,  NULL,                                                               NULL },
  { "effects_volume",    "Effects volume",    "Audio",     KIND_RANGE,  0,   1, .05f,  1,  NULL,                                                               NULL, "sound" },
  { "creature_walk_voices", "Creature walking sounds", "Audio", KIND_TOGGLE, 0,   1,   1,   0,  NULL, NULL, "sound", "Experiments" },
  { "chat_sound",        "Chat sound",        "Audio",     KIND_TOGGLE, 0,   1,   1,   1,  "When another player says something.", NULL, "sound" },
  { "touch_controls_sound", "Touch controls sound", "Audio", KIND_TOGGLE, 0,   1,   1,   0,  NULL, NULL },

  // input_mode: 0=Auto (first-input detection), 1=Touch,
  // 2=Keyboard+Mouse. Auto is the default so nothing changes for players who never open Settings.
  { "input_mode",        "Input mode",        "Controls",  KIND_ENUM,   0,   2,   1,   0,  NULL, "Auto,Touch,Keyboard+Mouse" },
  { "hold_to_act",       "Hold to mine/build", "Controls",  KIND_TOGGLE, 0,   1,   1,   1,  NULL, NULL },
  { "mouse_sensitivity", "Mouse sensitivity", "Controls",  KIND_RANGE,  .25f,  3, .05f,  1,  NULL,                         NULL },
  { "mouse_sensitivity_y", "Mouse sensitivity (Y)", "Controls", KIND_RANGE, .25f,  3, .05f,  1,  NULL,  NULL },
  { "invert_look",       "Invert look",       "Controls",  KIND_TOGGLE, 0,   1,   1,   0,  NULL,                                                               NULL },
  { "key_hints",         "Key hints in play", "Controls",  KIND_TOGGLE, 0,   1,   1,   1,  "Names the key when there is something to use.", NULL },
  // Stage L: touch drag-camera rows (Classes/TouchLook.h). Shown only with touch input; the mouse rows are
  // hidden then (eden_settings_native_hidden). Smoothing 0 = raw exactly. Glide is a half-life in seconds, 0 = off (default).
  { "touch_look_speed",  "Touch look speed (X)",  "Controls",  KIND_RANGE,  .25f,  3, .05f,  1,  NULL, NULL },
  { "touch_look_speed_y", "Touch look speed (Y)", "Controls", KIND_RANGE, .25f,  3, .05f,  1,  NULL, NULL },
  { "touch_look_smoothing", "Touch look smoothing", "Controls", KIND_RANGE, 0,   1, .05f, .2f, NULL, NULL },
  { "touch_look_glide", "Touch look glide", "Controls", KIND_RANGE, 0, .6f, .05f,  0,  NULL, NULL },
  // Controls > Controller. Read by Input_native.cpp's gamepad_tick(); the page's button list is kPadbinds[] below.
  { "controller_open",   "Controller",        "Controls",  KIND_PAGE,   0,   0,   0,   0,  "Look, sticks, triggers and buttons.", "controller" },
  { "gamepad",           "Use controller",    "Controls",  KIND_TOGGLE, 0,   1,   1,   1,  NULL, NULL, NULL, "controller" },
  { "gamepad_look_sensitivity",   "Look speed (X)", "Controls", KIND_RANGE, .25f, 3, .05f, 1, NULL, NULL, "gamepad", "controller" },
  { "gamepad_look_sensitivity_y", "Look speed (Y)", "Controls", KIND_RANGE, .25f, 3, .05f, 1, NULL, NULL, "gamepad", "controller" },
  { "gamepad_invert_look", "Invert look",     "Controls",  KIND_TOGGLE, 0,   1,   1,   0,  "Up and down only.", NULL, "gamepad", "controller" },
  { "gamepad_deadzone",  "Left stick deadzone", "Controls", KIND_RANGE, .05f, .5f, .05f, .15f, "Raise it if you walk without touching the stick.", NULL, "gamepad", "controller" },
  { "gamepad_deadzone_right", "Right stick deadzone", "Controls", KIND_RANGE, .05f, .5f, .05f, .15f, "Raise it if the camera drifts.", NULL, "gamepad", "controller" },
  { "gamepad_trigger_point", "Trigger point", "Controls",  KIND_RANGE,  .1f, .9f, .05f, .5f, "How far a trigger is pulled before it acts.", NULL, "gamepad", "controller" },
  { "gamepad_toggle_crouch", "Toggle crouch", "Controls",  KIND_TOGGLE, 0,   1,   1,   0,  "Press once to crouch, again to stand.", NULL, "gamepad", "controller" },
  { "gamepad_vibration", "Vibration",         "Controls",  KIND_ENUM,   0,   2,   1,   2,  "Breaking blocks, getting hurt and explosions.", "Off,Low,High", "gamepad", "controller" },
  { "gamepad_aim_slowdown", "Aim slowdown",   "Controls",  KIND_TOGGLE, 0,   1,   1,   1,  "Turning slows a little as the crosshair reaches a new block.", NULL, "gamepad", "controller" },
  { "gamepad_pictures",  "Button pictures",   "Controls",  KIND_ENUM,   0,   3,   1,   0,  "Auto picks them from the controller.", "Auto,Xbox,PlayStation,Switch", "gamepad", "controller" },
  { "gamepad_hints",     "Button hints in play", "Controls", KIND_TOGGLE, 0,  1,   1,   1,  "Shown while you play with a controller.", NULL, "gamepad", "controller" },
  { "gamepad_card",      "Controls card",     "Controls",  KIND_ACTION, 0,   0,   0,   0,  "What each button does.", NULL, NULL, "controller" },

  { "heading_video_quality", "Quality", "Video", KIND_HEADING, 0, 0, 0, 0, NULL, NULL },
  // B.8: a shortcut over render_radius + render_scale + atmosphere (see kPresets[]). Stored like any row, but
  // moving a knob by hand drops it to Custom. Default reproduces the pre-B.8 look exactly.
  { "graphics_preset",   "Graphics preset",   "Video",     KIND_ENUM,   0,   3,   1,   2,  "Sets render distance, scale and atmosphere.", "Custom,Low,Default,High" },
  // SIM.T3: the B.5a "view_distance" row (draw cull, Auto/4-9) merged into this one; its stored value is read
  // once by eden_settings_init (view_distance_merged) and never written. The far plane follows this row live
  // (Graphics::viewDistanceZFAR), so a lower value culls at once inside a world.
  // B.5b-2: the resident window's radius in chunks (kRenderRadius[] below), read once per world
  // entry by eden_window_radius_for_world() -- the arrays are sized from it, so it cannot change
  // under an open world. 9 is stock. iOS offers 12 at most, opt-in (P.4 decision 5; RD.5: 16 on the >= 6 GB class): T.B16 measured
  // the iPad Air 2 at R12 160 MiB (64z) and 240 MiB (Quarry-dense 256z), under the 300 MB bar.
  // X.17: 4-8 added below 9 (T_RADIUS_MIN is 4; the runtime window ran ASan clean at R4). The stored value is an
  // INDEX, so prepending options needed a new key: "render_radius" replaced "render_distance" (9,10,12,16 = old
  // indexes 0-3 = new 5-8), migrated once in eden_settings_init.
  // N.6-2b: this is the desktop list; a mobile device class drops the 16 (kMobileRows[] below).
  { "render_radius",     "Render distance",   "Video",     KIND_ENUM,   0,   8,   1,   7,  NULL, "4,5,6,7,8,9,10,12,16" },
  // The share of the drawable the 3D pass renders at (eden_scene_pass_begin); the 568x320 POINT space is unaffected.
  // Mobile offers no 125% (N.4.11b, kMobileRows[] below): on an iPad Air 2 it took the footprint 372 -> 601 MB, kept
  // 564 MB after going back to 100%, and bought nothing (the device is not fill-bound). max 2 makes
  // eden_settings_set() clamp to 100%; eden_get_render_scale_pct() reads a stored 3 as 100%.
  // Hidden and read as 100% from N.4.12 until FT.16 (2026-10-28) replaced the blit with a quad.
  // The default is per device: 75% on Air 2-class hardware (eden_device_air2_class), 100% elsewhere.
  { "render_scale",      "Render scale",      "Video",     KIND_ENUM,   0,   3,   1,   2,  NULL, "50%,75%,100%,125%" },
  // H.2: baked top-face shadows (Classes/Shadow.h). CPU meshing only (< 1 % computed), so not in the
  // presets. Default Off until the user's T look picks the shipped one (ROADMAP Stage H).
  { "shadows",           "Shadows",           "Video",     KIND_ENUM,   0,   2,   1,   1,  NULL, "Off,Classic,Smooth" },
  // Lamp light in shadows: off = a shaded top face by day ignores coloured lamp light (shadows are plain grey).
  { "shadow_lamp_tint",   "Tinted lamp shadows", "Video",    KIND_TOGGLE, 0,   1,   1,   0,  "Lamp light colours shadows, even by day.", NULL },
  // AT.1a: the Atmosphere tier (A7). Default High; eden_apply_profile_defaults seeds Off on Air 2-class iOS.
  // A tier change writes the Atmo-group element rows below (P10); a preset knob (kPresets[].atmosphere).
  { "atmosphere",        "Atmosphere",        "Video",     KIND_ENUM,   0,   3,   1,   2,  "Clouds, precipitation and ambient particles.", "Off,Low,High,Custom" },
  { "atmosphere_details_open", "Atmosphere details", "Video", KIND_PAGE, 0,   0,   0,   0,  "Edits show as custom.", "atmosphere" },
  // Row #14: an opt-in frame-rate ceiling, mainly for thermal/battery on touch devices. Uncapped is the
  // default on desktop; eden_apply_input_profile() below sets 60 the first time a touch profile is detected
  // AND the player has never explicitly touched this row.
  // P.14 (decision P.4-4): no 45 on mobile (kMobileRows[] below) -- at vsync 1 on a 60 Hz panel it alternates 16.7 / 33.3 ms
  // frames. The mobile list is 3 long, so the stored index differs from this 4-entry one:
  // eden_get_fps_cap() maps it, the profile seeder remaps, and eden_settings_init migrates once.
  { "fps_cap",           "Frame rate cap",    "Video",     KIND_ENUM,   0,   3,   1,   0,  NULL, "Uncapped,30,45,60" },
  // G.5b-4 (renderer plan §7): ES 1.1 per-vertex lighting as 2.1 drew it. Off = the port's unlit look
  // before G.5b-4. Read by the GL backend's drawLit (R8); creatures are lit either way. Not in the presets.
  { "original_lighting", "Original lighting", "Video",     KIND_TOGGLE, 0,   1,   1,   1,  NULL, NULL, NULL, "Experiments" },
  { "heading_video_view", "View", "Video", KIND_HEADING, 0, 0, 0, 0, NULL, NULL },
  { "fov",               "Field of view",     "Video",     KIND_RANGE,  60, 110,   1,  80,  "80 is the original.",                    NULL },
  { "crosshair",         "Crosshair",         "Interface", KIND_TOGGLE, 0,   1,   1,   1,  NULL,             NULL },
  { "nameplates",        "Player names",      "Interface", KIND_ENUM,   0,   2,   1,   2,  "Over other players. Nearby is within 64 blocks.", "Off,Nearby,Any distance" },
  { "block_preview",     "Block preview",     "Interface", KIND_TOGGLE, 0,   1,   1,   0,  NULL, NULL, NULL, "Experiments" },
  { "ui_scale",          "UI scale",          "Video",     KIND_ENUM,   0,   5,   1,   0,  NULL, "Auto,100%,125%,150%,175%,200%" },
  { "heading_video_comfort", "Comfort", "Video", KIND_HEADING, 0, 0, 0, 0, NULL, NULL },
  { "reduce_flashing",   "Reduce flashing",   "Video",     KIND_TOGGLE, 0,   1,   1,   0,  NULL, NULL, NULL, "Experiments" },

  // AT.1a P10: one switch per element, set by the tier above (kAtmoTier[]). Group Atmo = the atmo.* cvars; hidden from the panel.
  { "precip",            "Rain and snow",       "Atmo",       KIND_TOGGLE, 0,   1,   1,   1,  NULL, NULL, NULL, "atmosphere" },
  { "splash",            "Rain splashes",       "Atmo",       KIND_TOGGLE, 0,   1,   1,   1,  NULL, NULL, NULL, "atmosphere" },
  { "clouds",            "Clouds",              "Atmo",       KIND_TOGGLE, 0,   1,   1,   1,  NULL, NULL, NULL, "atmosphere" },
  { "height_fog",        "Height fog",          "Atmo",       KIND_TOGGLE, 0,   1,   1,   1,  NULL, NULL, NULL, "atmosphere" },
  { "ambient",           "Ambient particles",   "Atmo",       KIND_TOGGLE, 0,   1,   1,   1,  NULL, NULL, NULL, "atmosphere" },
  { "water_tint",        "Water tint",          "Atmo",       KIND_TOGGLE, 0,   1,   1,   1,  NULL, NULL, NULL, "atmosphere" },
  { "halos",             "Lamp halos",          "Atmo",       KIND_TOGGLE, 0,   1,   1,   1,  NULL, NULL, NULL, "atmosphere" },
  // Audit rows D1 + D4 — the two knobs on the (now derived) engine POINT space. Both default to
  // Auto, which defers to the active device profile (src/seam/DisplayProfile.cpp's kProfiles[]):
  // desktop gets 125% + Adaptive, touch gets 200% + Classic, i.e. exactly the 568x320 layout this
  // port shipped with. Leaving them on Auto is not the same as picking the profile's value by hand
  // — Auto re-resolves if the input mode changes, an explicit choice does not.
  // UX.5 (I8): desktop only (hidden on iOS, eden_settings_native_hidden). F11 is the keybind.
  { "fullscreen",        "Fullscreen",        "Video",     KIND_TOGGLE, 0,   1,   1,   0,  "Fill the screen. F11 toggles it.", NULL },
  { "display_layout",    "Layout aspect",     "Video",     KIND_ENUM,   0,   2,   1,   0,  NULL, "Auto,Classic 16:9,Adaptive" },

  // Experiments: opt-in rows (all off by default but Force sharp UI).
  { "camera_view",       "Camera view",       "Video", KIND_ENUM,   0,   2,   1,   0,  NULL, "First person,Third person,Third person (front)", NULL, "Experiments" },
  // PW.4b: Force sharp UI = a Retina (HIGH_PIXEL_DENSITY) drawable, on by default on every device. Off opens the window
  // point-sized (1x), which saved 0.4-0.8 W on the Air 2 (PW.4 G2); read at window creation, so a change applies on
  // relaunch. Console name stays video.sharp_ui; drawn on the Experiments tab.
  { "sharp_ui",          "Force sharp UI",    "Video",     KIND_TOGGLE, 0,   1,   1,   1,  NULL, NULL, NULL, "Experiments" },
  // RD.7f: low-detail land past the window, to 512 (Near) or 1024 (Far) blocks (Classes/Horizon). Read live, unlike
  // the radius; no effect in a multiplayer session. Off by default on every device and left alone by the presets.
  // --horizon= overrides it for one run.
  { "horizon",           "Horizon",           "Video",     KIND_ENUM,   0,   2,   1,   0,  "Low-detail land past the render distance.", "Off,Near,Far", NULL, "Experiments" },
  // MB.4: the small-blocks size control (Hud::rsize, key X) exists only while this is on (default off).
  { "small_blocks",      "Small blocks",      "Experiments", KIND_TOGGLE, 0,   1,   1,   0,  "Half and quarter blocks (the size button on the left, key X). Off hides the size control; existing small blocks stay.", NULL },
  { "build_tools",       "Building tools",    "Experiments", KIND_TOGGLE, 0,   1,   1,   0,  "Copy, move or clear a box of blocks, with undo: the flag under the gear, or key G. Also a map to teleport with: the pause menu, or key M. Not in multiplayer.", NULL },
  { "developer_tools",   "Developer tools",   "Experiments", KIND_TOGGLE, 0,   1,   1,   0,  "Developer console and debug menu", NULL },
  // DN.2 (WORKING/day-night-cycle-plan-2026-10-31.md U1): the clock runs and is saved per world, but
    // MP.8: comma-separated matchmaker addresses (host[:port], default 27020); empty = no Matchmakers tab.
  { "online_sources_open", "Online sources", "Experiments", KIND_PAGE, 0,   0,   0,   0,  "Matchmakers and the mod catalogue.", "online" },
  { "mp_matchmakers",    "Matchmakers",       "Experiments", KIND_TEXT,   0,   0,   0,   0,  NULL, NULL, NULL, "online" },
  // K.3-5/6 (WORKING/mod-manager-plan-2026-11-01.md): "Mods" opens the manager (main menu only; the row's
  // text is unused). The catalogue URL is the Get Mods tab's source (M7); empty = the tab is hidden.
  { "mods_catalogue_url","Get Mods catalogue", "Experiments", KIND_TEXT,  0,   0,   0,   0,  NULL, NULL, NULL, "online" },

  // B.5b-1b (2026-10-12): the periodic save that replaced the walk reload's. Off leaves saving to
  // the ring's evict-saves (a modified column leaving the window -- never optional, or the edit is
  // lost), warp, exit, the Save button and app background. Read as g_autosave_seconds (FileManager.h).
  { "heading_world_saves", "Saves", "World", KIND_HEADING, 0, 0, 0, 0, NULL, NULL },
  { "autosave",          "Autosave",          "Saves",       KIND_ENUM,   0,   3,   1,   3,  NULL, "Off,1 min,2 min,5 min", NULL, "World" },
  // Stage S / S.5e (the user, 2026-10-10): every `.emod` is 256z by default. Read through
  // eden_get_upgrade_256z() by FileManager's convert-on-play, and Get Worlds; the convert prompt's "Keep 64z" overrides it for one world.
  { "upgrade_256z",      "Convert to 256 high", "Saves", KIND_TOGGLE, 0, 1, 1, 1, NULL, NULL, NULL, "World" },
  // LM.3: a world with no lamp-light choice yet gets New Dawn when it was imported at 256z (Get Worlds, .eden), else Legacy.
  // Read through eden_get_auto_lamp_light() by FileManager::finishLoadOnMain.
  { "auto_lamp_light",   "Auto-detect lamp light", "Saves", KIND_TOGGLE, 0, 1, 1, 1, NULL, NULL, NULL, "World" },
  // Multiplayer sessions have no world record to store a choice in, so one setting covers every server.
  { "server_lamp_light", "Server lamp light", "Saves", KIND_ENUM, 0, 1, 1, 1, NULL, "Legacy,New Dawn", NULL, "World" },
};
static const int kSettingCount = (int)(sizeof(kSettings) / sizeof(kSettings[0]));

// N.6-2b: the rows whose option list or default is per device class. kSettings[] holds the desktop lists; a mobile class
// (eden_device_class() != EDEN_DEVICE_DESKTOP) swaps in these once, at static-init time, before any reader runs. The
// stored value is an INDEX, so these lists are a wire format: change them only with a migration (see fps_cap_v2).
struct MobileRow { const char* key; float max; const char* options; float def; };
static const MobileRow kMobileRows[] = {
    { "render_radius", 7, "4,5,6,7,8,9,10,12", 5 },       // no 16 (P.4 decision 5); default stays radius 9
    { "render_scale",  2, "50%,75%,100%", 2 },            // no 125% (N.4.11b)
    { "fps_cap",       2, "Uncapped,30,60", 0 },          // no 45 (P.14)
};
static bool eden_apply_device_rows(void) {
    if (eden_device_class() == EDEN_DEVICE_DESKTOP) return false;
    for (const MobileRow& m : kMobileRows)
        for (int i = 0; i < kSettingCount; i++)
            if (!std::strcmp(kSettings[i].key, m.key)) {
                if (eden_device_class() != EDEN_DEVICE_MOBILE_HIGH || std::strcmp(m.key, "render_radius")) {
                    kSettings[i].max = m.max; kSettings[i].options = m.options;   // MOBILE_HIGH keeps the desktop list (16)
                }
                kSettings[i].def = m.def;
            }
    return true;
}
[[maybe_unused]] static const bool kMobileLists = eden_apply_device_rows();

static float g_value[kSettingCount];
static std::string g_text[kSettingCount];   // KIND_TEXT rows only

// K.3-8: the shipped values of two KIND_TEXT rows (everything else starts empty). A player who clears one
// stores "" and keeps it off; Reset puts the default back.
static const char* textDefault(const char* key) {
    if (!std::strcmp(key, "mods_catalogue_url")) return "https://hagg3.github.io/emod-packs/index.json";
    if (!std::strcmp(key, "mp_matchmakers")) return "45.79.193.87";
    return "";
}
static bool  g_loaded = false;
// Row #14: did eden_prefs actually have a value for this (port-owned) row at load time? Used
// by eden_apply_input_profile() to tell "the player explicitly chose this" apart from "still
// sitting at the compiled default" — profile-driven defaults must only ever touch the latter,
// mirroring input_mode's own Auto/explicit arbitration (this file's header comment on Phase 2).
static bool  g_hadStored[kSettingCount];

static int eden_setting_index(const char* key) {
    for (int i = 0; i < kSettingCount; ++i)
        if (std::strcmp(kSettings[i].key, key) == 0) return i;
    return -1;
}

extern "C" int eden_settings_index_of(const char* key) { return eden_setting_index(key); }   // UX.5: WindowState_native.cpp

// Port-owned values the rest of the port reads.
float eden_look_sensitivity = 1.0f;   // read by eden_apply_look_delta
float eden_fov_degrees      = 80.0f;  // read by Graphics::prepareScene
float eden_render_distance  = 7.0f;   // B.5b-2: enum index into kRenderRadius[], read by eden_window_radius_for_world
// PC controls audit Phase 3/4/6 — plain mutable globals in the same style, read by the input layer.
float eden_mouse_sensitivity_y = 1.0f;   // read by eden_apply_look_delta (Y axis)
float eden_hold_to_act      = 1.0f;      // read through eden_get_hold_to_act()
float eden_hotbar_shown     = 1.0f;      // UX.8-4: Settings > Gameplay > Hotbar (the strip; the keys work either way)
float eden_crosshair        = 1.0f;      // read through eden_get_crosshair()
// Audit item #6. Stored as the ENUM INDEX (same as every other KIND_ENUM row); the getters below
// translate to percent / fps, so the index<->value table lives in one place.
float eden_render_scale     = 2.0f;      // index into {50%,75%,100%,125%}
float eden_fps_cap          = 0.0f;      // index into {Uncapped,30,45,60} ({Uncapped,30,60} on iOS, P.14); row #14
// Audit D1/D4. Both are enum indexes whose 0 is "Auto"; read (not written) by
// src/seam/DisplayProfile.cpp, which resolves Auto against the active profile every time it
// recomputes the point space. Never seeded by eden_apply_profile_defaults — see that function.
float eden_ui_scale         = 0.0f;      // index into {Auto,100%,125%,150%,175%,200%}
extern "C" void eden_window_set_fullscreen(int on);   // port/src/seam/WindowState_native.cpp (UX.5)
extern "C" int  eden_host_can_quit(void);
float eden_display_layout   = 0.0f;      // index into {Auto,Classic 16:9,Adaptive}
// Controls > Controller, read live by Input_native.cpp.
float eden_gamepad_enabled  = 1.0f;
float eden_gamepad_look_sensitivity = 1.0f;
float eden_gamepad_look_sensitivity_y = 1.0f;
float eden_gamepad_invert_look = 0.0f;
float eden_gamepad_deadzone = 0.15f;         // left stick
float eden_gamepad_deadzone_right = 0.15f;
float eden_gamepad_trigger_point = 0.5f;
float eden_gamepad_toggle_crouch = 0.0f;
float eden_gamepad_vibration = 2.0f;         // 0 = off, 1 = low, 2 = high
float eden_gamepad_aim_slowdown = 1.0f;
float eden_gamepad_pictures = 0.0f;          // 0 = from the pad, else a PadKind + 1
extern float eden_nameplates;                // Classes/MpPeers.cpp
float eden_gamepad_hints = 1.0f;             // read by Classes/Hud.cpp
float eden_key_hints = 1.0f;                 // likewise
// S.5e: read once per conversion through eden_get_upgrade_256z(). Default ON (the user's decision).
float eden_upgrade_256z     = 1.0f;
float eden_auto_lamp_light  = 1.0f;   // LM.3
float eden_server_lamp_light = 1.0f;  // 0 Legacy, 1 New Dawn

// ---------------------------------------------------------------------------------------------
// Phase 2 — input mode: Auto(0) / Touch(1) / Keyboard+Mouse(2). "Auto" defers to what the input layer
// has detected (eden_set_detected_touch()); this file only arbitrates it against the user's explicit
// override (`input_mode` != Auto).
// ---------------------------------------------------------------------------------------------
void eden_audio_set_master(float v);
void eden_audio_set_bg_muted(int m);
static bool g_muteInBackground = false;
void eden_settings_focus_changed(int focused) {
    eden_audio_set_bg_muted((g_muteInBackground && !focused) ? 1 : 0);
}
static int  g_inputMode = 0;         // mirrors g_value[idx of "input_mode"], kept as an int too
static bool g_detectedTouch = false;

static void eden_apply_input_profile(void);

extern "C" {
int eden_effective_input_is_touch(void) {
    if (g_inputMode == 1) return 1;
    if (g_inputMode == 2) return 0;
    return g_detectedTouch ? 1 : 0;
}

// For the touch selftest (X.19): force the effective input to Touch for this run only. Selftests read
// the REAL prefs file, so a Mac whose Input mode is "Keyboard+Mouse" overrode eden_set_detected_touch
// and the stick checks ran on a desktop profile. Deliberately NOT eden_settings_set(): that persists.
void eden_test_force_touch_input(void) {
    const int i = eden_setting_index("input_mode");
    if (i >= 0) g_value[i] = 1.0f;
    g_inputMode = 1;
    eden_apply_input_profile();
}

void eden_set_detected_touch(int isTouch) {
    g_detectedTouch = (isTouch != 0);
    eden_apply_input_profile();
}


} // extern "C"

// Row #14 (perf-audit §4c.3), generalised into audit row D4's first-class PROFILE concept: "one
// build, two profiles" — profile-driven DEFAULTS, never profile-driven code paths. The two profiles
// and every field they carry live in src/seam/DisplayProfile.cpp's kProfiles[]; this function is
// the half that pushes those fields into `kSettings[]` rows.
//
// Runs once per session, the first time BOTH the settings model is loaded (so g_hadStored[] is
// meaningful) AND the input profile is actually resolved (Auto's g_detectedTouch has a real value,
// or the player forced one). Only ever adjusts a row the player has never explicitly touched
// (checked via g_hadStored — the same "explicit choice wins" rule input_mode itself already
// followed).
//
// WHY ui_scale AND display_layout ARE NOT IN THIS LIST even though the profile carries them: they
// default to "Auto", which resolves against the profile on every read. Seeding them here would
// convert a live default into a frozen explicit choice the first time the game booted, so an
// Auto-mode player who later plugged in a keyboard would keep the phone layout forever. The rows
// below have no Auto option, so a written default is the only mechanism available to them.
// (crosshair/block_preview already default to sane values for both profiles — see their schema rows
// and Section 4b — so there is nothing to override for them.)
extern "C" void eden_settings_set(int i, float v);   // defined further down in this file

// N.6-2b: the device class and the Air 2-class hardware list (FT.16) live in DisplayProfile.cpp (eden_device_class,
// eden_device_air2_class). "Mobile" below = every class but desktop: the shorter option lists, the 30/60 frame caps.
static inline bool eden_is_mobile(void) { return eden_device_class() != EDEN_DEVICE_DESKTOP; }
// PW.4b: does this launch open a Retina drawable? Read straight from the prefs file (the window exists before the
// settings model loads). A stored choice wins; otherwise every device opens sharp (the row's default).
extern "C" int eden_sharp_ui_wanted(void) {
    if (eden_prefs_type("sharp_ui") == 1) return eden_prefs_get_int("sharp_ui", 1000) != 0;
    return 1;
}
// The device's render_scale default, as an option index (0 = 50%, 1 = 75%, 2 = 100%).
static int eden_device_render_scale_default(int profileIndex) {
    // PW.4b: under a 1x drawable the 3D pass is already point-sized, so scaling it again only blurs: seed 100%.
    if (!eden_sharp_ui_wanted()) return 2;
    if (eden_device_air2_class()) return 1;
    return profileIndex;
}
static bool g_presetApplying = false;

// AT.1a (WORKING/atmosphere-plan-2026-11-05.md A7, P10, P11): the Atmosphere tier and its element switches.
// Air 2-class iOS defaults to Off, everything else to High. A tier change writes the seven Atmo-group rows from
// kAtmoTier[] (Low: precip, clouds, ambient, water tint; High: all); an element row changed by hand stays
// until the next tier change. --atmo= overrides the tier for one run (not stored), and the pinned harness
// modes force Off unless it is given.
// (the AT_* enum is in Classes/Weather.h: the engine reads elements by name)
static const char* const kAtmoKey[AT_COUNT] = { "precip", "splash", "clouds", "height_fog",
                                                "ambient", "water_tint", "halos" };
static const unsigned char kAtmoTier[3][AT_COUNT] = {
    {0, 0, 0, 0, 0, 0, 0},   // Off
    {1, 0, 1, 0, 1, 1, 0},   // Low
    {1, 1, 1, 1, 1, 1, 1},   // High
};
static void eden_atmo_sync(void);
static int g_atmoOverride = -1;      // --atmo=: -1 none, else the tier
static int g_weatherOverride = -1;   // --weather=: -1 none, 0 off, 1 clear, 2 overcast, 3 rain, 4 snow, 5 storm
static int eden_atmo_device_default(void) {
    if (eden_device_air2_class()) return 0;
    return 2;
}
static bool g_profileDefaultsApplied = false;
static bool g_seeding = false;   // the write is a default, not the player's choice
// PAD.3: the crosshair and the hotbar are off by default on the touch profile, but a pad player needs both.
// The seed above is stored like a choice, so a player's own Off is remembered apart, and only that one holds
// while a pad is in use. (On the desktop profile both default to on: a stored Off is always a choice.)
static const char* const kPadShownKeys[2] = { "crosshair", "hotbar" };
static const char* const kPadShownOffPrefs[2] = { "crosshair_off_chosen", "hotbar_off_chosen" };
static bool g_padShownOff[2];
static int pad_shown_row(int i) {
    static int idx[2] = { -1, -1 };
    for (int k = 0; k < 2; ++k) {
        if (idx[k] < 0) idx[k] = eden_setting_index(kPadShownKeys[k]);
        if (i == idx[k]) return k;
    }
    return -1;
}
// The row's value as the game uses it now: the stored one, except for those two.
static float eden_value_in_use(int i) {
    if (g_value[i] != 0.0f || !eden_pad_in_use() || !eden_profile_touch_chrome()) return g_value[i];
    const int k = pad_shown_row(i);
    return k >= 0 && !g_padShownOff[k] ? 1.0f : g_value[i];
}
// A row's default on this device, for the first run and for every reset. kSettings[].def is the answer except for
// the rows the device class or the active input profile decides.
static float eden_device_default(int i) {
    const char* key = kSettings[i].key;
    const EdenProfile* p = eden_profile_active();
    if (!std::strcmp(key, "fps_cap")) {
        if (eden_device_air2_class()) return 1;   // FT.15d: 30 fps (-0.9 W, FT.15c); index 1 in {Uncapped,30,60}
        int fps = p->fps_cap;
        if (eden_is_mobile() && fps >= 2) fps -= 1;   // profile indices are into {Uncapped,30,45,60}; mobile dropped 45 (P.14)
        return (float)fps;
    }
    if (!std::strcmp(key, "render_scale"))
        return (float)eden_device_render_scale_default(p->render_scale);
    if (!std::strcmp(key, "atmosphere")) return (float)eden_atmo_device_default();   // AT.1a A7
    for (int e = 0; e < AT_COUNT; ++e)
        if (!std::strcmp(key, kAtmoKey[e])) return (float)kAtmoTier[eden_atmo_device_default()][e];
    // FT.13 / UX.8-4: the crosshair and the hotbar strip are on with keyboard + mouse, off on touch.
    if (!std::strcmp(key, "crosshair") || !std::strcmp(key, "hotbar")) return eden_profile_touch_chrome() ? 0.0f : 1.0f;
    return kSettings[i].def;
}
static void eden_seed_profile_default(const char* key) {
    int i = eden_setting_index(key);
    if (i < 0 || g_hadStored[i]) return;
    g_seeding = true;
    eden_settings_set(i, eden_device_default(i));
    g_seeding = false;
}
static void eden_apply_profile_defaults(void) {
    if (g_profileDefaultsApplied || !g_loaded) return;
    g_profileDefaultsApplied = true;
    eden_seed_profile_default("fps_cap");
    eden_seed_profile_default("render_scale");
    if (eden_atmo_device_default() != 2) {   // High is the row default; not a preset change
        g_presetApplying = true;
        eden_seed_profile_default("atmosphere");
        g_presetApplying = false;
    }
    eden_seed_profile_default("crosshair");
    eden_seed_profile_default("hotbar");
}

static void eden_apply_input_profile(void) {
    // The point space depends on the profile (ui_scale/display_layout resolve through it), so a
    // profile change is a metrics change. Safe before the World exists — DisplayProfile.cpp
    // only re-lays-out what already exists.
    eden_display_refresh();
    if (!World::getWorld || !World::getWorld->hud) return;
    // Control chrome (the on-screen joystick + jump/crouch buttons) is a profile field, not a
    // separate detection. `use_joystick` is the engine's own name for it.
    World::getWorld->hud->use_joystick = eden_profile_touch_chrome() ? true : false;
    eden_apply_profile_defaults();
}

extern "C" void eden_keybind_reset_all(void);   // Stage 5.2, defined further down
extern "C" void eden_set_block_preview(int on);
extern "C" void eden_set_fly_allowed(int on);
extern float FLY_ACCEL_MULT, FLY_MAX_SPEED, FLY_BRAKING, FLY_VERTICAL_MULT, NOCLIP_SPEED;
extern "C" void eden_set_crouch_enabled(int on);
extern bool CREATURE_WALK_VOICES;
extern "C" void eden_set_camera_view(int view);

static SettingsMenu* eden_engine_settings(void) {
    if (!World::getWorld || !World::getWorld->menu) return NULL;
    return World::getWorld->menu->settings;
}


// B.8 presets: enum indexes of render_scale (0 = 50%,
// 1 = 75%, 2 = 100%). Index 0 (Custom) has no row. On iOS (FT.16) Low is 50% and Default is the
// device's default (eden_preset_render_scale), so an Air 2 at its seeded 50% still reads Default.
// B.5b-2 adds render_distance (an index into kRenderRadius[]): High is radius 16 on desktop native,
// and 10 on iOS (P.4 decision 6, after T.B16 measured R10 on the Air 2; R12 is opt-in only there).
// SIM.T3: view_distance is gone; Low was a 4-chunk cull at radius 9 and is now radius 5 (index 1), whose
// meshed edge (56 blocks) is the old cull's 64 less half a chunk, with a smaller window as well.
// AT.1a: atmosphere -1 = the device default.
struct GfxPreset { int render_scale, render_distance, atmosphere; };
static const GfxPreset kPresetsDesktop[] = { {0, 5, 0}, {1, 1, 0}, {2, 7, -1}, {2, 8, 2} };   // Custom, Low, Default (radius 12), High
static const GfxPreset kPresetsMobile[]  = { {0, 5, 0}, {0, 1, 0}, {2, 5, -1}, {2, 6, 2} };   // N.6-2b: picked by device class
static const GfxPreset kPresetsMobileHigh[] = { {0, 5, 0}, {0, 1, 0}, {2, 5, -1}, {2, 8, 2} };   // RD.5: >= 6 GB, High = radius 16
static const int kPresetCount = 4;
static const GfxPreset* const kPresets =
    eden_device_class() == EDEN_DEVICE_MOBILE_HIGH ? kPresetsMobileHigh : eden_is_mobile() ? kPresetsMobile : kPresetsDesktop;
static const int kRenderRadius[] = { 4, 5, 6, 7, 8, 9, 10, 12, 16 };
static int eden_preset_render_scale(int p) {
    return p == 2 ? eden_device_render_scale_default(kPresets[2].render_scale) : kPresets[p].render_scale;
}
static int eden_preset_atmosphere(int p) {
    return kPresets[p].atmosphere < 0 ? eden_atmo_device_default() : kPresets[p].atmosphere;
}
static int g_horizonOverride = -1;   // --horizon=: -1 none, else the mode
static void eden_preset_sync(void);
static void eden_persist_setting(int i);
extern "C" void eden_settings_set(int i, float v);

// ---------------------------------------------------------------------------------------------
// QA.19: what each row's value does, as data. One entry per value row (toggle, range, enum), keyed by
// the row's key and resolved to an index once (eden_settings_resolve_bindings); a row with no entry,
// an entry naming no row, or an entry with neither `bind` nor `apply` fails the check that
// --console-selftest runs (eden_settings_check_bindings). `bind` receives the value first, then
// `apply(i, v, commit)` runs: commit = a deliberate change (eden_settings_set), false = the load-time
// pass (init), which must not re-run one-shot actions (a preset writing its knobs). `stock` = the
// stock 2.1 prefs name a row persists under (a 0/1 int), so old prefs read back.
// ---------------------------------------------------------------------------------------------
typedef void (*SettingApply)(int i, float v, bool commit);
struct SettingBinding {
    const char*  key;
    float*       bind;
    SettingApply apply;
    const char*  stock;
};
static bool on(float v) { return v != 0.0f; }
static void apply_none(int, float, bool) {}   // read where used (eden_weather_enabled, eden_reduce_flashing, ...)
static void apply_preset_knob(int, float, bool) { eden_preset_sync(); }
static void apply_atmo_element(int, float, bool commit) { if (commit) eden_atmo_sync(); }
static Player* settings_player(void) { return World::getWorld ? World::getWorld->player : nullptr; }
extern bool DEV_TOOLS_ALLOWED;   // Classes/DebugMenu.cpp
extern bool SMALL_BLOCKS_ENABLED;   // Classes/Hud.cpp
extern bool touchControlsSoundEnabled;
extern bool nightAmbienceEnabled;
static const SettingBinding kBindings[] = {
  // The stock five (2.1's SettingsMenu rows), under their stock prefs names.
  { "health",    nullptr, [](int, float v, bool) { if (Player* p = settings_player()) p->health_option = on(v); }, "Health" },
  { "autojump",  nullptr, [](int, float v, bool) { if (Player* p = settings_player()) p->autojump_option = on(v); }, "Autojump" },
  { "creatures", nullptr, [](int, float v, bool) { CREATURES_ON = MpWorld::gateCreatures(on(v)); }, "Creatures" },   // MP.3a: never in a session
  { "sound",     nullptr, [](int, float v, bool) { if (Resources::getResources) Resources::getResources->playsound = on(v); }, "Sound effects" },
  // Music also has to start or stop now (stock did it inline in its touch handler); musicToggled() picks the
  // title tune or an in-game song by mode.
  { "music",     nullptr, [](int, float v, bool commit) {
        if (!Resources::getResources) return;
        Resources::getResources->playmusic = on(v);
        if (commit) Resources::getResources->musicToggled(on(v));
    }, "Music" },

  { "crouch",          nullptr, [](int, float v, bool) { eden_set_crouch_enabled(on(v)); } },
  { "hotbar",          &eden_hotbar_shown },
  { "fly",             nullptr, [](int, float v, bool) { eden_set_fly_allowed(on(v)); } },
  { "fly_accel",       &FLY_ACCEL_MULT },
  { "fly_max_speed",   &FLY_MAX_SPEED },
  { "fly_braking",     &FLY_BRAKING },
  { "fly_vertical",    &FLY_VERTICAL_MULT },
  { "noclip_speed",    &NOCLIP_SPEED },   // SX.4
  { "day_night_cycle", nullptr, [](int, float v, bool) { SkyCycle::setEnabled(on(v)); } },
  { "day_length",      nullptr, [](int, float v, bool) {
        static const int kMinutes[] = {10, 20, 40, 60};
        const int d = (int)lroundf(v);
        SkyCycle::setDayLengthMinutes(d >= 0 && d < 4 ? kMinutes[d] : 20);
    } },
  { "weather",         nullptr, apply_none },   // eden_weather_enabled()
  { "frequency",       nullptr, [](int, float v, bool) { Weather::setFrequency((int)lroundf(v)); } },   // SX.9
  { "storms",          nullptr, [](int, float v, bool) { Weather::setStorms((int)lroundf(v)); } },
  { "snowline",        nullptr, [](int, float v, bool) { Weather::setSnowline(v); } },     // SX.6 (was session-only)
  { "mistheight",      nullptr, [](int, float v, bool) { Weather::setMistHeight(v); } },

  { "master_volume",   nullptr, [](int, float v, bool) { eden_audio_set_master(v); } },
  { "mute_in_background", nullptr, [](int, float v, bool) {
        g_muteInBackground = on(v);
        if (!g_muteInBackground) eden_audio_set_bg_muted(0);
    } },
  { "music_volume",    nullptr, [](int, float v, bool) {
        if (CocosDenshion::SimpleAudioEngine::sharedEngine()) CocosDenshion::SimpleAudioEngine::sharedEngine()->setBackgroundMusicVolume(v);
    } },
  { "ambience_volume", nullptr, [](int, float v, bool) {
        if (CocosDenshion::SimpleAudioEngine::sharedEngine()) CocosDenshion::SimpleAudioEngine::sharedEngine()->setAmbienceVolume(v);
    } },
  { "night_ambience",  nullptr, [](int, float v, bool) { nightAmbienceEnabled = on(v); } },
  { "effects_volume",  nullptr, [](int, float v, bool) {
        if (CocosDenshion::SimpleAudioEngine::sharedEngine()) CocosDenshion::SimpleAudioEngine::sharedEngine()->setEffectsVolume(v);
    } },
  { "creature_walk_voices", nullptr, [](int, float v, bool) { CREATURE_WALK_VOICES = on(v); } },
  { "touch_controls_sound", nullptr, [](int, float v, bool) { touchControlsSoundEnabled = on(v); } },

  { "input_mode",      nullptr, [](int, float v, bool) { g_inputMode = (int)lroundf(v); eden_apply_input_profile(); } },
  { "hold_to_act",     &eden_hold_to_act },
  { "mouse_sensitivity", &eden_look_sensitivity },
  { "mouse_sensitivity_y", &eden_mouse_sensitivity_y },
  { "invert_look",     nullptr, [](int, float v, bool) { if (Player* p = settings_player()) p->invertcam = on(v); } },
  { "touch_look_speed",     &TOUCH_LOOK_SENS_X },
  { "touch_look_speed_y",   &TOUCH_LOOK_SENS_Y },
  { "touch_look_smoothing", &TOUCH_LOOK_SMOOTH },
  { "touch_look_glide", nullptr, [](int, float v, bool) { TOUCH_LOOK_GLIDE = v > 0.0f ? v : 0.0f; } },
  { "gamepad",         &eden_gamepad_enabled },
  { "gamepad_look_sensitivity", &eden_gamepad_look_sensitivity },
  { "gamepad_look_sensitivity_y", &eden_gamepad_look_sensitivity_y },
  { "gamepad_invert_look", &eden_gamepad_invert_look },
  { "gamepad_deadzone", &eden_gamepad_deadzone },
  { "gamepad_deadzone_right", &eden_gamepad_deadzone_right },
  { "gamepad_trigger_point", &eden_gamepad_trigger_point },
  { "gamepad_toggle_crouch", &eden_gamepad_toggle_crouch },
  { "gamepad_vibration", &eden_gamepad_vibration },
  { "gamepad_aim_slowdown", &eden_gamepad_aim_slowdown },
  { "gamepad_pictures", &eden_gamepad_pictures },
  { "gamepad_hints",   &eden_gamepad_hints },
  { "nameplates",      &eden_nameplates },
  { "chat_sound",      nullptr, [](int, float v, bool) { ChatFeed::soundOn = on(v); } },
  { "key_hints",       &eden_key_hints },

  { "graphics_preset", nullptr, [](int, float v, bool commit) {
        // Only a deliberate change applies the knobs; the load-time pass must not overwrite stored knobs
        // with the preset's.
        const int p = (int)lroundf(v);
        if (!commit || p < 1 || p >= kPresetCount) return;
        g_presetApplying = true;
        eden_settings_set(eden_setting_index("render_radius"), (float)kPresets[p].render_distance);
        eden_settings_set(eden_setting_index("render_scale"), (float)eden_preset_render_scale(p));
        eden_settings_set(eden_setting_index("atmosphere"), (float)eden_preset_atmosphere(p));
        g_presetApplying = false;
    } },
  { "render_radius",   &eden_render_distance, [](int, float, bool) {
        // The window is read at the next world entry, never resized under an open one; the far plane follows now.
        if (World::getWorld) Graphics::setZFAR(0);
        eden_preset_sync();
    } },
  { "horizon",         nullptr, [](int, float v, bool) {
        horizon::g_mode = (horizon::Mode)(g_horizonOverride >= 0 ? g_horizonOverride : (int)lroundf(v));
    } },
  { "render_scale",    &eden_render_scale, apply_preset_knob },
  { "shadows",         nullptr, [](int, float v, bool) { shadow_setSetting((int)lroundf(v)); } },   // re-meshes if the mode changed
  { "shadow_lamp_tint", nullptr, [](int, float v, bool) { shadow_setLampTint(v >= 0.5f); } },     // re-meshes if it changed
  { "atmosphere",      nullptr, [](int, float v, bool commit) {
        // A deliberate change writes the element rows (the load-time pass must not overwrite hand-set ones).
        const int t = (int)lroundf(v);
        if (commit && t >= 0 && t <= 2) {
            for (int e = 0; e < AT_COUNT; ++e) {
                const int ei = eden_setting_index(kAtmoKey[e]);
                if (ei < 0) continue;
                g_value[ei] = (float)kAtmoTier[t][e];
                g_hadStored[ei] = true;
                eden_persist_setting(ei);
            }
        }
        eden_preset_sync();
    } },
  { "fps_cap",         &eden_fps_cap },
  { "original_lighting", nullptr, [](int, float v, bool) { R::setOriginalLighting(on(v)); } },
  { "fov",             &eden_fov_degrees },
  { "crosshair",       &eden_crosshair },
  { "block_preview",   nullptr, [](int, float v, bool) { eden_set_block_preview(on(v)); } },
  { "ui_scale",        &eden_ui_scale, [](int, float, bool) { eden_display_refresh(); } },   // re-derives the point space, re-lays-out
  { "reduce_flashing", nullptr, apply_none },   // eden_reduce_flashing()
  { "sharp_ui", nullptr, apply_none },   // PW.4b: read at window creation by eden_sharp_ui_wanted()
  { "precip",          nullptr, apply_atmo_element },
  { "splash",          nullptr, apply_atmo_element },
  { "clouds",          nullptr, apply_atmo_element },
  { "height_fog",      nullptr, apply_atmo_element },
  { "ambient",         nullptr, apply_atmo_element },
  { "water_tint",      nullptr, apply_atmo_element },
  { "halos",           nullptr, apply_atmo_element },
  { "fullscreen",      nullptr, [](int, float v, bool) { eden_window_set_fullscreen(on(v)); } },   // UX.5: held until the window exists
  { "display_layout",  &eden_display_layout, [](int, float, bool) { eden_display_refresh(); } },

  { "camera_view",     nullptr, [](int, float v, bool) { eden_set_camera_view((int)lroundf(v)); } },
  { "small_blocks",    nullptr, [](int, float v, bool) { SMALL_BLOCKS_ENABLED = on(v); } },
  { "build_tools",     nullptr, [](int, float v, bool) { BuildTools::setEnabled(on(v)); } },
  { "developer_tools", nullptr, [](int, float v, bool) { DEV_TOOLS_ALLOWED = on(v); } },   // SIM.6: one row drives the console button and the Debug menu

  { "autosave",        nullptr, [](int, float v, bool) {
        static const float kPeriod[] = {0, 60, 120, 300};
        const int a = (int)lroundf(v);
        g_autosave_seconds = (a >= 0 && a < 4) ? kPeriod[a] : 60;
    } },
  { "upgrade_256z",    &eden_upgrade_256z },
  { "auto_lamp_light", &eden_auto_lamp_light },
  { "server_lamp_light", &eden_server_lamp_light },
};
static const int kBindingCount = (int)(sizeof(kBindings) / sizeof(kBindings[0]));
static const SettingBinding* g_binding[kSettingCount];   // by row; filled by eden_settings_resolve_bindings
static bool g_bindingsResolved = false;
static bool settings_row_has_value(int i) { return kSettings[i].kind <= KIND_ENUM; }   // toggle, range, enum

// Fills g_binding[] and reports every mismatch into `why` (may be null). Returns the number of problems.
// `skip` (tests only: --console-mutate=unbound) leaves that key's entry out, as if it had none.
static int eden_settings_resolve_bindings(std::string* why, const char* skip = nullptr) {
    int bad = 0;
    for (int i = 0; i < kSettingCount; ++i) g_binding[i] = nullptr;
    for (int b = 0; b < kBindingCount; ++b) {
        const SettingBinding& e = kBindings[b];
        if (skip && !std::strcmp(e.key, skip)) continue;
        const int i = eden_setting_index(e.key);
        const char* fault = i < 0 ? "names no row" : !settings_row_has_value(i) ? "is on a row without a value"
                          : g_binding[i] ? "is bound twice" : (!e.bind && !e.apply) ? "has neither bind nor apply" : nullptr;
        if (fault) { ++bad; if (why) *why += std::string(e.key) + " " + fault + "; "; continue; }
        g_binding[i] = &e;
    }
    for (int i = 0; i < kSettingCount; ++i)
        if (settings_row_has_value(i) && !g_binding[i]) { ++bad; if (why) *why += std::string(kSettings[i].key) + " has no binding; "; }
    g_bindingsResolved = true;
    return bad;
}

static void eden_apply_setting(int i, bool commit) {
    if (i < 0 || i >= kSettingCount) return;
    if (!g_bindingsResolved) eden_settings_resolve_bindings(nullptr);
    const SettingBinding* b = g_binding[i];
    if (!b) return;
    const float v = g_value[i];
    if (b->bind) *b->bind = v;
    if (b->apply) b->apply(i, v, commit);
}

// The load-time pass: every row, no one-shot actions.
static void eden_apply_all_settings(void) {
    for (int i = 0; i < kSettingCount; ++i) eden_apply_setting(i, false);
}

// The stock prefs name a row persists under, or null (QA.19).
static const char* settings_stock_name(int i) {
    if (!g_bindingsResolved) eden_settings_resolve_bindings(nullptr);
    return g_binding[i] ? g_binding[i]->stock : nullptr;
}

// Every row persists here, in eden_prefs.
static void eden_persist_setting(int i) {
    if (kSettings[i].kind >= KIND_PAGE) return;   // SX.1: pages and headings hold no value
    const char* key = kSettings[i].key;
    if (const char* stock = settings_stock_name(i)) {   // a stock 2.1 row: its own name, a 0/1 int
        eden_prefs_set_int(stock, g_value[i] != 0.0f ? 1 : 0);
        return;
    }
    if (kSettings[i].kind == KIND_TEXT) {
        eden_prefs_set_str(key, g_text[i].c_str());
        return;
    }
    // Stored as an int in thousandths so one int type covers toggles and ranges alike.
    eden_prefs_set_int(key, (int)lroundf(g_value[i] * 1000.0f));
}

// A knob moved by hand (or by a profile seed): if it no longer matches the chosen preset, the
// preset becomes Custom. Not called while a preset is applying its own knobs.
// SX.5: the tier follows the element rows. Hand edits that match no tier read Custom (3); a Custom whose
// rows match a tier again snaps back to it.
static void eden_atmo_sync(void) {
    if (g_presetApplying) return;
    const int ai = eden_setting_index("atmosphere");
    if (ai < 0) return;
    int ei[AT_COUNT];
    for (int e = 0; e < AT_COUNT; ++e) { ei[e] = eden_setting_index(kAtmoKey[e]); if (ei[e] < 0) return; }
    int match = 3;
    for (int t = 0; t < 3 && match == 3; ++t) {
        bool m = true;
        for (int e = 0; e < AT_COUNT; ++e) m = m && ((g_value[ei[e]] != 0.0f) == (kAtmoTier[t][e] != 0));
        if (m) match = t;
    }
    const int cur = (int)lroundf(g_value[ai]);
    if (match == cur || (match == 3 && cur == 3)) return;
    if (cur != 3 && match != 3) return;   // tier row is authoritative until the elements differ
    if (cur == 3 || match == 3) {
        g_value[ai] = (float)match; g_hadStored[ai] = true; eden_persist_setting(ai);
        eden_preset_sync();
    }
}

static void eden_preset_sync(void) {
    if (g_presetApplying) return;
    int pi = eden_setting_index("graphics_preset"),
        ri = eden_setting_index("render_scale"), di = eden_setting_index("render_radius");
    if (pi < 0 || ri < 0 || di < 0) return;
    int p = (int)lroundf(g_value[pi]);
    if (p < 1 || p >= kPresetCount) return;
    bool match = (int)lroundf(g_value[di]) == kPresets[p].render_distance;
    match = match && (int)lroundf(g_value[ri]) == eden_preset_render_scale(p);
    // AT.1a: a player who never touched the tier keeps the preset they had (the row's default is not a choice)
    const int ai = eden_setting_index("atmosphere");
    if (ai >= 0 && g_hadStored[ai]) match = match && (int)lroundf(g_value[ai]) == eden_preset_atmosphere(p);
    if (!match) { g_value[pi] = 0.0f; g_hadStored[pi] = true; eden_persist_setting(pi); }
}

// ---- eden_settings_init's steps: the stored rows, then the one-time migrations of older prefs files, in order.

// Sets a row and stores it, as if the player had chosen it.
static void eden_store_row(int i, float v) {
    g_value[i] = v;
    g_hadStored[i] = true;
    eden_persist_setting(i);
}

static void settings_load_row(int i) {
    g_value[i] = kSettings[i].def;
    const char* key = kSettings[i].key;
    if (kSettings[i].kind >= KIND_PAGE) return;   // SX.1: no value
    if (const char* stock = settings_stock_name(i)) {   // stock 2.1 name and 0/1 int
        g_hadStored[i] = (eden_prefs_type(stock) == 1);
        if (g_hadStored[i]) g_value[i] = (float)(eden_prefs_get_int(stock, 0) != 0);
        return;
    }
    if (kSettings[i].kind == KIND_TEXT) {
        const char* t = eden_prefs_get_str(key);
        g_hadStored[i] = (t != nullptr);
        g_text[i] = t ? t : textDefault(key);
        return;
    }
    g_hadStored[i] = (eden_prefs_type(key) == 1);
    if (!g_hadStored[i]) return;
    g_value[i] = eden_prefs_get_int(key, 0) / 1000.0f;
    // P.14: mobile's fps_cap lost its 45 entry, so an old file's index > 1 shifts down once (45 -> 30,
    // 60 -> 60). Before the clamp, which would turn the old 60 (index 3) into the new one first.
    // eden_settings_init writes the marker, fps_cap_v2.
    if (eden_is_mobile() && !std::strcmp(key, "fps_cap") && !eden_prefs_has("fps_cap_v2") && lroundf(g_value[i]) >= 2)
        eden_store_row(i, (float)(lroundf(g_value[i]) - 1));
    // C-17: a hand-edited / copied prefs file can hold an out-of-range value; clamp like eden_settings_set
    if (g_value[i] < kSettings[i].min) g_value[i] = kSettings[i].min;
    if (g_value[i] > kSettings[i].max) g_value[i] = kSettings[i].max;
}

// "touch_joystick" was a toggle of its own before input_mode existed. On, with no input_mode stored, it counts
// as an explicit Touch choice rather than Auto-detect.
static void migrate_touch_joystick(void) {
    const int i = eden_setting_index("input_mode");
    if (i >= 0 && !eden_prefs_has("input_mode") && eden_prefs_get_int("touch_joystick", 0) > 0) g_value[i] = 1.0f;
}

// SIM.6: "dev_console" + "debug_menu" merged into "developer_tools": on if either old key was stored on, once.
// The old keys stay in the file untouched and are never written again.
static void migrate_developer_tools(void) {
    const int i = eden_setting_index("developer_tools");
    if (i < 0 || g_hadStored[i]) return;
    for (const char* old : { "dev_console", "debug_menu" })
        if (eden_prefs_type(old) == 1 && eden_prefs_get_int(old, 0) != 0) { eden_store_row(i, 1.0f); return; }
}

// X.17: "render_distance" (9,10,12,16) became "render_radius" (4..16); old index i is new i+5
static void migrate_render_distance(void) {
    const int i = eden_setting_index("render_radius");
    if (i < 0 || g_hadStored[i] || eden_prefs_type("render_distance") != 1) return;
    const int v = eden_prefs_get_int("render_distance", 0) / 1000 + 5;
    eden_store_row(i, (float)std::min(v, (int)kSettings[i].max));
}

// SIM.T3: View distance (Auto,4..9 chunks: index i = i+3 chunks) merged into Render distance. A stored
// 4..7 meant "draw less"; the radius whose meshed edge matches it is chunks+1 (5..8), so the window drops
// to that when it is larger. Auto, 8 and 9 already equalled the R9 cull: nothing to do. Read once
// (marker view_distance_merged), so raising the radius afterwards sticks; the old key is never written.
static void migrate_view_distance(void) {
    const int i = eden_setting_index("render_radius");
    if (i < 0 || eden_prefs_has("view_distance_merged")) return;
    const int vi = eden_prefs_type("view_distance") == 1 ? eden_prefs_get_int("view_distance", 0) / 1000 : 0;
    if (vi >= 1 && vi <= 4) {
        const int want = (vi + 3 + 1) - kRenderRadius[0];   // chunks+1 as an index into kRenderRadius[]
        if ((int)lroundf(g_value[i]) > want) eden_store_row(i, (float)want);
    }
    eden_prefs_set_int("view_distance_merged", 1000);
}

// UI scale gained 175% before 200%, so a stored 200% moves up one, once
static void migrate_ui_scale(void) {
    const int i = eden_setting_index("ui_scale");
    if (i < 0 || eden_prefs_has("ui_scale_v2")) return;
    if (g_hadStored[i] && (int)lroundf(g_value[i]) == 4) eden_store_row(i, 5.0f);
    eden_prefs_set_int("ui_scale_v2", 1000);
}

// The controller got rows of its own: once, start each from the row it shared
static void migrate_gamepad_rows(void) {
    if (eden_prefs_has("gamepad_split_v1")) return;
    static const char* const kSplit[][2] = { { "gamepad_look_sensitivity_y", "gamepad_look_sensitivity" },
        { "gamepad_deadzone_right", "gamepad_deadzone" }, { "gamepad_invert_look", "invert_look" } };
    for (const auto& k : kSplit) {
        const int to = eden_setting_index(k[0]), from = eden_setting_index(k[1]);
        if (!g_hadStored[to] && g_hadStored[from]) eden_store_row(to, g_value[from]);
    }
    eden_prefs_set_int("gamepad_split_v1", 1000);
}

// B.8: a preset nobody chose is whatever the knobs add up to (Default, unless a seed moved them)
static void settings_infer_preset(void) {
    const int pi = eden_setting_index("graphics_preset");
    if (pi < 0 || g_hadStored[pi]) return;
    const int ri = eden_setting_index("render_scale"), di = eden_setting_index("render_radius"),
              ai = eden_setting_index("atmosphere");
    // A knob nobody stored is about to be seeded with the device's default: judge it by that.
    auto knob = [](int k) { return (int)lroundf(g_hadStored[k] ? g_value[k] : eden_device_default(k)); };
    bool isDefault = knob(di) == kPresets[2].render_distance && knob(ri) == eden_preset_render_scale(2);
    if (ai >= 0 && g_hadStored[ai]) isDefault = isDefault && (int)lroundf(g_value[ai]) == eden_preset_atmosphere(2);
    g_value[pi] = isDefault ? 2.0f : 0.0f;
}

extern "C" {

// The stock five's values, straight from eden_prefs, applied without the rest of the model: called by
// SettingsMenu::load() at construction, before the title tune starts and frames before eden_settings_init
// can run (it needs World::getWorld->menu->settings). Stock 2.1 read and applied them there too.
void eden_settings_boot_stock(void) {
    for (int i = 0; i < kSettingCount; ++i) {
        const char* stock = settings_stock_name(i);
        if (!stock) continue;
        g_value[i] = (float)(eden_prefs_get_int(stock, kSettings[i].def != 0.0f ? 1 : 0) != 0);
        eden_apply_setting(i, false);
    }
}

// Called once the world exists. Seeds every row from eden_prefs, then applies them all.
void eden_settings_init(void) {
    if (g_loaded) return;
    if (!eden_engine_settings()) return;   // too early; caller retries next frame
    g_loaded = true;
    {   // QA.19: a row without a binding does nothing; say so (--console-selftest fails on it)
        std::string why;
        if (eden_settings_resolve_bindings(&why))
            std::fprintf(stderr, "[eden-settings] BINDINGS: %s\n", why.c_str());
    }
    for (int i = 0; i < kSettingCount; ++i) settings_load_row(i);
    for (int k = 0; k < 2; ++k) g_padShownOff[k] = eden_prefs_get_int(kPadShownOffPrefs[k], 0) != 0;
    migrate_touch_joystick();
    migrate_developer_tools();
    migrate_render_distance();
    migrate_view_distance();   // after render_distance: it lowers the radius that one may have set
    if (eden_is_mobile() && !eden_prefs_has("fps_cap_v2")) eden_prefs_set_int("fps_cap_v2", 1000);   // shifted in settings_load_row
    migrate_ui_scale();
    migrate_gamepad_rows();
    settings_infer_preset();
    eden_apply_all_settings();
}

// Has eden_settings_init() run yet? It needs the World to exist, so it happens some frames after boot.
int eden_settings_loaded(void) { return g_loaded ? 1 : 0; }

// QA.19 (--console-selftest): every value row has a binding and every binding names one. Returns the number of
// problems and lists them in `why`. `skip` drops one key's entry first (the mutation leg); the table is
// resolved again without it afterwards, so a running model is unchanged.
int eden_settings_check_bindings(const char* skip, char* why, int whyLen) {
    std::string w;
    const int bad = eden_settings_resolve_bindings(&w, skip && *skip ? skip : nullptr);
    eden_settings_resolve_bindings(nullptr);
    if (why && whyLen > 0) std::snprintf(why, (size_t)whyLen, "%s", w.c_str());
    return bad;
}

// QA.19 (--settings-selftest): load the model again from whatever eden_prefs now holds (the test points it at
// a fixture file first with eden_prefs_reset_for_test), profile defaults included, as a fresh boot would.
void eden_settings_test_reinit(void) {
    g_loaded = false;
    g_profileDefaultsApplied = false;
    for (int i = 0; i < kSettingCount; ++i) g_hadStored[i] = false;
    eden_settings_init();
}

// The rows as one JSON string, for --settings-capture.
const char* eden_settings_schema(void) {
    // Sized with headroom: a truncated buffer is invalid JSON, reported below.
    static char buf[32768];
    int n = 0;
    n += snprintf(buf + n, sizeof(buf) - n, "[");
    for (int i = 0; i < kSettingCount && n < (int)sizeof(buf) - 1; ++i) {
        const Setting& s = kSettings[i];
        n += snprintf(buf + n, sizeof(buf) - n,
            "%s{\"i\":%d,\"key\":\"%s\",\"label\":\"%s\",\"group\":\"%s\",\"kind\":%d,"
            "\"min\":%g,\"max\":%g,\"step\":%g,\"hint\":%s%s%s,\"options\":%s%s%s,\"parent\":%s%s%s}",
            i ? "," : "", i, s.key, s.label, s.group, s.kind, s.min, s.max, s.step,
            s.hint ? "\"" : "", s.hint ? s.hint : "null", s.hint ? "\"" : "",
            s.options ? "\"" : "", s.options ? s.options : "null", s.options ? "\"" : "",
            s.parent ? "\"" : "", s.parent ? s.parent : "null", s.parent ? "\"" : "");
    }
    // snprintf's return is what WOULD have been written, so `n` running past the buffer is truncation.
    const bool truncated = (n >= (int)sizeof(buf) - 2);
    snprintf(buf + n, sizeof(buf) - n, "]");
    if (truncated) {
        std::fprintf(stderr, "[eden-settings] SCHEMA JSON TRUNCATED at %d bytes — grow buf[] in "
                             "eden_settings_schema().\n", n);
    }
    return buf;
}

float eden_settings_get(int i) {
    if (i < 0 || i >= kSettingCount) return 0.0f;
    return eden_value_in_use(i);
}

// AT.1a: what the renderer and Classes/Weather read. A tier of Off gates every element (Off = absent, G1).
int eden_atmo_tier(void) {
    if (g_atmoOverride >= 0) return g_atmoOverride;
    const int ai = eden_setting_index("atmosphere");
    const int t = ai < 0 ? 0 : (int)lroundf(g_value[ai]);
    return t > 2 ? 2 : t;   // SX.5: Custom (3) gates like High; the element rows decide what is drawn
}
int eden_atmo_element(int e) {
    if (e < 0 || e >= AT_COUNT) return 0;
    const int t = eden_atmo_tier();
    if (t <= 0) return 0;
    if (g_atmoOverride >= 0) return kAtmoTier[t > 2 ? 2 : t][e];
    static int idx[AT_COUNT];
    static bool have = false;
    if (!have) { for (int k = 0; k < AT_COUNT; ++k) idx[k] = eden_setting_index(kAtmoKey[k]); have = true; }
    return idx[e] >= 0 && g_value[idx[e]] != 0.0f ? 1 : 0;
}
void eden_atmo_set_override(int tier) { g_atmoOverride = tier < 0 ? -1 : tier > 2 ? 2 : tier; }
int eden_atmo_override(void) { return g_atmoOverride; }
void eden_horizon_set_override(int mode) {
    g_horizonOverride = mode < 0 ? -1 : mode > 2 ? 2 : mode;
    if (g_horizonOverride >= 0) horizon::g_mode = (horizon::Mode)g_horizonOverride;
}
int eden_horizon_override(void) { return g_horizonOverride; }
void eden_weather_set_override(int kind) { g_weatherOverride = kind < 0 ? -1 : kind > 5 ? 5 : kind; }
int eden_weather_override(void) { return g_weatherOverride; }
int eden_weather_enabled(void) {
    if (g_weatherOverride >= 0) return g_weatherOverride > 0 ? 1 : 0;
    const int wi = eden_setting_index("weather");
    return wi >= 0 && g_value[wi] != 0.0f ? 1 : 0;
}
int eden_reduce_flashing(void) {
    const int ri = eden_setting_index("reduce_flashing");
    return ri >= 0 && g_value[ri] != 0.0f ? 1 : 0;
}

void eden_settings_set(int i, float v) {
    if (i < 0 || i >= kSettingCount) return;
    const Setting& s = kSettings[i];
    if (s.kind == KIND_TEXT || s.kind >= KIND_PAGE) return;   // strings go through eden_settings_set_text; pages/headings hold nothing
    if (v < s.min) v = s.min;
    if (v > s.max) v = s.max;
    g_value[i] = v;
    g_hadStored[i] = true;   // an explicit change now counts the same as a persisted one (row #14)
    eden_apply_setting(i, true);
    eden_persist_setting(i);
    const int k = v == 0.0f && !g_seeding ? pad_shown_row(i) : -1;
    if (k >= 0) {
        g_padShownOff[k] = true;
        eden_prefs_set_int(kPadShownOffPrefs[k], 1);
    }
}

// MP.8: a KIND_TEXT row's string. The setter stores whatever it is given (the caller validates:
// SettingsMenu's Matchmakers prompt) and persists it under the row's key.
// K.3-6: the Get Mods catalogue address ("" = unset).
const char* eden_mods_catalogue_url(void) {
    for (int i = 0; i < kSettingCount; i++)
        if (!std::strcmp(kSettings[i].key, "mods_catalogue_url")) return g_text[i].c_str();
    return "";
}

// One value row back to its default on this device. Not a choice: the crosshair and hotbar "off chosen" marks clear.
void eden_settings_reset_row(int i) {
    if (i < 0 || i >= kSettingCount) return;
    g_seeding = true;
    eden_settings_set(i, eden_device_default(i));
    g_seeding = false;
    const int k = pad_shown_row(i);
    if (k >= 0) {
        g_padShownOff[k] = false;
        eden_prefs_set_int(kPadShownOffPrefs[k], 0);
    }
}

// A sub-page's Defaults: its own rows only.
static void settings_reset_page(const char* page) {
    for (int i = 0; i < kSettingCount; ++i)
        if (kSettings[i].page && !std::strcmp(kSettings[i].page, page) && kSettings[i].kind < KIND_TEXT)
            eden_settings_reset_row(i);
}
void eden_weather_tuning_reset(void) { settings_reset_page("weathertune"); }   // SX.6
void eden_controller_reset(void) { settings_reset_page("controller"); eden_padbind_reset_all(); }

const char* eden_settings_text(int i) {
    if (i < 0 || i >= kSettingCount || kSettings[i].kind != KIND_TEXT) return "";
    return g_text[i].c_str();
}

void eden_settings_set_text(int i, const char* text) {
    if (i < 0 || i >= kSettingCount || kSettings[i].kind != KIND_TEXT) return;
    g_text[i] = text ? text : "";
    g_hadStored[i] = true;
    eden_persist_setting(i);
}

// Every row, keybind and controller button back to its default on this device.
void eden_settings_reset_all(void) {
    // First the two rows other defaults depend on: the input profile, and the Retina drawable (render scale).
    eden_settings_reset_row(eden_setting_index("input_mode"));
    eden_settings_reset_row(eden_setting_index("sharp_ui"));
    for (int i = 0; i < kSettingCount; ++i) {
        if (kSettings[i].kind == KIND_TEXT) { g_text[i] = textDefault(kSettings[i].key); eden_persist_setting(i); continue; }
        if (kSettings[i].kind >= KIND_PAGE) continue;
        eden_settings_reset_row(i);
    }
    eden_keybind_reset_all();
    eden_padbind_reset_all();
}

// For the port's own keyboard shortcuts (B, F): keeps the key and the Settings screen in sync.
float eden_settings_toggle(int i) {
    if (i < 0 || i >= kSettingCount) return 0.0f;
    eden_settings_set(i, eden_value_in_use(i) != 0.0f ? 0.0f : 1.0f);
    return g_value[i];
}

// H.12: the cameraView key (F5). Cycles through the setting, not around it, so the live mode, the
// Settings row and the persisted value can never disagree (fly mode's key writes the global only).
void eden_cycle_camera_view(void) {
    const int i = eden_setting_index("camera_view");
    if (i < 0) return;
    eden_settings_set(i, (float)(((int)lroundf(g_value[i]) + 1) % 3));
}

// Is the ENGINE currently in its settings state? `Menu::showsettings` is the main menu's Options
// button (Classes/Menu.cpp).
int eden_settings_menu_open(void) {
    if (!World::getWorld || !World::getWorld->menu) return 0;
    return World::getWorld->menu->showsettings ? 1 : 0;
}

extern "C" int eden_window_radius_for_world(void);   // below
void eden_settings_menu_close(void) {
    if (!World::getWorld || !World::getWorld->menu) return;
    World::getWorld->menu->showsettings = false;
    // Menu::update returned early for every frame the screen was up, so any touch that was live
    // when it opened is still sitting in the slot table with a stale `inuse`. Clear the lot rather
    // than let the main menu act on a press that belonged to the screen.
    Input::getInput()->clearAll();
    // RD.8: the window is sized at world entry, so a higher Render distance picked here does nothing yet. Say so,
    // once, on the way out. A lower one culls at once; a session is capped at 9 (World::loadWorld).
    World* w = World::getWorld;
    if (w->game_mode == GAME_MODE_PLAY && !MpWorld::active() && eden_window_radius_for_world() > T_RADIUS) {
        static const char* const kOk[] = {"OK"};
        GLDialog::show("Render distance", "Reopen this world to see the new render distance.", kOk, 1, nullptr);
    }
}

// U.3: the "menu" key (Escape) while the engine's settings screen is up. 1 = consumed: the screen
// closed (as its Back does; since U.4 Keys is a tab, not a child screen). 0 = settings is not showing, and the key
// keeps its usual meaning. Native only calls it (Input_native.cpp) — the key used to reach the screen
// as a synthetic tap on the HUD's menu button, which the screen claimed as its own touch and dropped.
int eden_settings_menu_back(void) {
    if (!eden_settings_menu_open()) return 0;
    SettingsMenu* sm = eden_engine_settings();
    if (sm) sm->back();
    else eden_settings_menu_close();
    return 1;
}

// Opens the engine's settings state from the port side (the harness modes).
void eden_settings_menu_open_now(void) {
    if (!World::getWorld || !World::getWorld->menu) return;
    World::getWorld->menu->showsettings = true;
}

// Plain getters for port-owned values read every frame.
int eden_get_hold_to_act(void) { return eden_hold_to_act != 0.0f; }
int eden_get_crosshair(void)    { static const int i = eden_setting_index("crosshair"); return eden_value_in_use(i) != 0.0f; }
int eden_get_hotbar_shown(void) { static const int i = eden_setting_index("hotbar");    return eden_value_in_use(i) != 0.0f; }
// S.5e: "Convert to 256 high". EDEN_UPGRADE_256Z=0|1 wins over the setting:
// a harness pins the height so a gate does not depend on whatever the save directory's settings say
// (port/src/harness/ sets it to 0 for every scripted mode unless --upgrade-256z is given).
int eden_get_upgrade_256z(void) {
    const char* e = getenv("EDEN_UPGRADE_256Z");
    if (e && e[0]) return e[0] != '0';
    return eden_upgrade_256z != 0.0f;
}
// LM.3: "Auto-detect lamp light". EDEN_AUTO_LAMP_LIGHT=0|1 wins over the setting (a harness pins it to 0 so a
// converted fixture's light hash never depends on the save directory's settings).
int eden_get_auto_lamp_light(void) {
    const char* e = getenv("EDEN_AUTO_LAMP_LIGHT");
    if (e && e[0]) return e[0] != '0';
    return eden_auto_lamp_light != 0.0f;
}
// "Server lamp light": the profile a multiplayer session opens in (0 Legacy, 1 New Dawn). EDEN_SERVER_LAMP_LIGHT=0|1 wins.
int eden_get_server_lamp_light(void) {
    const char* e = getenv("EDEN_SERVER_LAMP_LIGHT");
    if (e && e[0]) return e[0] != '0';
    return eden_server_lamp_light != 0.0f;
}
// B.5b-2: the window radius World::loadWorld hands eden_set_window_radius(), before Terrain::allocateMemory(). EDEN_WINDOW_RADIUS=N wins, the way EDEN_UPGRADE_256Z
// does (every native scripted mode pins it to 9 unless --radius= is given, so a gate's checksums do
// not depend on a stored setting). Then the setting.
int eden_window_radius_for_world(void) {
    const char* e = getenv("EDEN_WINDOW_RADIUS");
    if (e && e[0]) return atoi(e);
    int i = (int)lroundf(eden_render_distance);
    const int n = (int)(sizeof(kRenderRadius) / sizeof(kRenderRadius[0]));
    return (i >= 0 && i < n) ? kRenderRadius[i] : T_RADIUS_DEFAULT;
}

// Audit item #6. Out-of-range indexes fall back to the neutral entry, not to a clamp: a stale persisted index
// from a future build should look like "default", not like "50%".
int eden_get_render_scale_pct(void) {
    static const int kPct[] = {50, 75, 100, 125};
    int i = (int)lroundf(eden_render_scale);
    // N.4.12 read every value as 100% here (the HUD drew over a frozen menu at 50%); FT.16's quad
    // composite brought the setting back. Mobile has no 125%: a stored 3 still reads as 100%.
    if (i == 3 && eden_is_mobile()) return 100;
    if (i < 0 || i >= (int)(sizeof(kPct) / sizeof(kPct[0]))) return 100;
    return kPct[i];
}
// Row #14. Read every frame — plain int, not a bool getter, since
// 0 means "uncapped" and any other value IS the target fps, no separate on/off flag needed.
int eden_get_fps_cap(void) {
    static const int kFpsDesktop[] = {0, 30, 45, 60};
    static const int kFpsMobile[]  = {0, 30, 60};   // N.6-2b: no 45 on mobile (P.14)
    const bool mobile = eden_is_mobile();
    const int* kFps = mobile ? kFpsMobile : kFpsDesktop;
    int i = (int)lroundf(eden_fps_cap);
    if (i < 0 || i >= (mobile ? 3 : 4)) return 0;
    return kFps[i];
}

// ---------------------------------------------------------------------------------------------
// Table accessors for the engine's GL settings screen (Classes/SettingsMenu.cpp), which draws a row per
// kSettings[] entry. Values go through eden_settings_get/set/toggle; these are metadata only.

int eden_settings_count(void) { return kSettingCount; }

static const Setting* eden_row(int i) {
    return (i >= 0 && i < kSettingCount) ? &kSettings[i] : NULL;
}

const char* eden_settings_label(int i) { const Setting* s = eden_row(i); return s ? s->label : ""; }
const char* eden_settings_group(int i) { const Setting* s = eden_row(i); return s ? s->group : ""; }
// SX.1: where the GL screen draws the row ("" = its group's tab); KIND_PAGE's target is eden_settings_page_target.
const char* eden_settings_page(int i)  { const Setting* s = eden_row(i); return (s && s->page) ? s->page : ""; }
const char* eden_settings_page_target(int i) {
    const Setting* s = eden_row(i);
    return (s && s->kind == KIND_PAGE && s->options) ? s->options : "";
}
const char* eden_settings_hint(int i)  { const Setting* s = eden_row(i); return (s && s->hint) ? s->hint : ""; }
// Index of the toggle row `i` depends on (muted while it is off), or -1. A parent that is missing or
// not a KIND_TOGGLE is a table bug (muting under a range/enum has no meaning): reported, then ignored.
int eden_settings_parent(int i) {
    const Setting* s = eden_row(i);
    if (!s || !s->parent) return -1;
    const int p = eden_setting_index(s->parent);
    if (p < 0 || kSettings[p].kind != KIND_TOGGLE) {
        std::fprintf(stderr, "[eden-settings] row '%s': parent '%s' is not a toggle row\n", s->key, s->parent);
        return -1;
    }
    return p;
}
const char* eden_settings_key(int i)   { const Setting* s = eden_row(i); return s ? s->key   : ""; }
// SX.6: the console variable a row is (a value row: lower(group) + "." + key) or shows (KIND_CVAR: its `options`). "" for text, page and heading rows.
// Console.cpp's bridge and --console-selftest gate 3 both name cvars through this, so the rule is one place.
const char* eden_settings_cvar(int i) {
    const Setting* s = eden_row(i);
    if (!s) return "";
    if (s->kind == KIND_CVAR) return s->options ? s->options : "";
    if (s->kind >= KIND_TEXT) return "";
    static std::string name;
    name.clear();
    for (const char* g = s->group; *g; ++g) name += (char)((*g >= 'A' && *g <= 'Z') ? *g - 'A' + 'a' : *g);
    name += ".";
    name += s->key;
    return name.c_str();
}
int eden_settings_scope(int i) { const Setting* s = eden_row(i); return s ? s->scope : SCOPE_ALWAYS; }
int   eden_settings_kind(int i) { const Setting* s = eden_row(i); return s ? s->kind : KIND_TOGGLE; }
float eden_settings_min(int i)  { const Setting* s = eden_row(i); return s ? s->min  : 0.0f; }
float eden_settings_max(int i)  { const Setting* s = eden_row(i); return s ? s->max  : 1.0f; }
float eden_settings_step(int i) { const Setting* s = eden_row(i); return s ? s->step : 1.0f; }
float eden_settings_def(int i)  { const Setting* s = eden_row(i); return s ? s->def  : 0.0f; }

// KIND_ENUM: `options` is a comma-separated label list. Count them, and copy label #j into a
// static scratch buffer (same no-malloc convention as eden_settings_schema()).
int eden_settings_enum_count(int i) {
    const Setting* s = eden_row(i);
    return s ? (int)optionList(s->options).size() : 0;
}

const char* eden_settings_enum_label(int i, int j) {
    static std::string buf;
    const Setting* s = eden_row(i);
    const std::vector<std::string> o = optionList(s ? s->options : nullptr);
    buf = (j >= 0 && j < (int)o.size()) ? o[j] : "";
    return buf.c_str();
}

// C.2 (the console): WHEN a row's value takes effect. 0 = at once (every row but two), 1 = the next
// world open ("read at the next world entry"), 2 = the next 64z -> 256z conversion. By key, not a
// table field.
int eden_settings_apply(int i) {
    const Setting* s = eden_row(i);
    if (!s) return 0;
    if (std::strcmp(s->key, "render_radius") == 0) return 1;
    if (std::strcmp(s->key, "upgrade_256z") == 0) return 2;
    if (std::strcmp(s->key, "auto_lamp_light") == 0) return 1;   // LM.3: read at the next world open
    if (std::strcmp(s->key, "server_lamp_light") == 0) return 1;   // read at the next join
    return 0;
}

// Rows whose effect is not wired on native yet — the GL screen skips these rather than show a
// control that does nothing (layout is a point-space knob).
// render_scale is shown since N.4.11: native renders the 3D pass at it (gl_context_native.cpp's
// eden_scene_pass_begin).
int eden_settings_native_hidden(int i) {
    const Setting* s = eden_row(i);
    if (!s) return 1;
    static const char* const kHidden[] = {
        "display_layout",
    };
    for (const char* h : kHidden) if (std::strcmp(s->key, h) == 0) return 1;
    if (std::strcmp(s->key, "fullscreen") == 0) return eden_host_can_quit() ? 0 : 1;   // UX.5: no window manager on iOS
    // Stage L: look rows follow the effective input device.
    const bool touch = eden_effective_input_is_touch() != 0;
    if (std::strcmp(s->key, "touch_controls_sound") == 0) return touch ? 0 : 1;   // SX.3
    if (std::strncmp(s->key, "touch_look_", 11) == 0) return touch ? 0 : 1;
    if (std::strncmp(s->key, "mouse_sensitivity", 17) == 0) return touch ? 1 : 0;
    if (std::strcmp(s->key, "key_hints") == 0) return touch ? 1 : 0;
    return 0;
}


// =============================================================================================
// KEYBINDS — the C-side model (Phase N Stage 5.2)
// =============================================================================================
// A binding is the key's USB HID usage ID (SDL3's `SDL_Scancode` values are those IDs): an int below 512,
// which a float holds exactly and an int pref persists. kKeyNames[] below is the one table of names.
//
// WHY THESE ARE NOT `kSettings[]` ROWS. A keybind carries fields a float row has no place for (the action
// id and a fixed secondary binding), and `Setting.min/max/step/def` would all be dead weight. So keybinds
// get a parallel table with the same persistence and API shape, and `eden_settings_reset_all()` resets
// both. KIND_KEY exists as a kind constant for the GL screen's row dispatch (Classes/KeybindsMenu), not as
// a member of kSettings[].
//
// CONFLICTS ARE ALLOWED, deliberately: `flyDown` and `crouch` ship bound to the same Ctrl on
// purpose (see the defaults below), so a "clear the other binding" rule would fight the shipped
// configuration on the first rebind. Duplicates are legal and every bound action fires.
// ---------------------------------------------------------------------------------------------

// The shared key table. `code` is the USB HID usage ID / SDL3 scancode; `name` is the
// `event.code`-style spelling of the same key; `label` is what a UI shows. Ordered by code so the
// binary-search-free linear scans below stay predictable, and so a missing row is visible.
#define EDEN_KEY_TABLE(X) \
    X(4,"KeyA","A") X(5,"KeyB","B") X(6,"KeyC","C") X(7,"KeyD","D") X(8,"KeyE","E") \
    X(9,"KeyF","F") X(10,"KeyG","G") X(11,"KeyH","H") X(12,"KeyI","I") X(13,"KeyJ","J") \
    X(14,"KeyK","K") X(15,"KeyL","L") X(16,"KeyM","M") X(17,"KeyN","N") X(18,"KeyO","O") \
    X(19,"KeyP","P") X(20,"KeyQ","Q") X(21,"KeyR","R") X(22,"KeyS","S") X(23,"KeyT","T") \
    X(24,"KeyU","U") X(25,"KeyV","V") X(26,"KeyW","W") X(27,"KeyX","X") X(28,"KeyY","Y") \
    X(29,"KeyZ","Z") \
    X(30,"Digit1","1") X(31,"Digit2","2") X(32,"Digit3","3") X(33,"Digit4","4") \
    X(34,"Digit5","5") X(35,"Digit6","6") X(36,"Digit7","7") X(37,"Digit8","8") \
    X(38,"Digit9","9") X(39,"Digit0","0") \
    X(40,"Enter","Enter") X(41,"Escape","Esc") X(42,"Backspace","Backspace") X(43,"Tab","Tab") \
    X(44,"Space","Space") X(45,"Minus","-") X(46,"Equal","=") X(47,"BracketLeft","[") \
    X(48,"BracketRight","]") X(49,"Backslash","\\") X(51,"Semicolon",";") \
    X(52,"Quote","'") X(53,"Backquote","`") X(54,"Comma",",") X(55,"Period",".") \
    X(56,"Slash","/") X(57,"CapsLock","Caps") \
    X(58,"F1","F1") X(59,"F2","F2") X(60,"F3","F3") X(61,"F4","F4") X(62,"F5","F5") \
    X(63,"F6","F6") X(64,"F7","F7") X(65,"F8","F8") X(66,"F9","F9") X(67,"F10","F10") \
    X(68,"F11","F11") X(69,"F12","F12") \
    X(73,"Insert","Ins") X(74,"Home","Home") X(75,"PageUp","PgUp") X(76,"Delete","Del") \
    X(77,"End","End") X(78,"PageDown","PgDn") \
    X(79,"ArrowRight","Right") X(80,"ArrowLeft","Left") X(81,"ArrowDown","Down") \
    X(82,"ArrowUp","Up") \
    X(83,"NumLock","NumLock") X(84,"NumpadDivide","Num /") X(85,"NumpadMultiply","Num *") \
    X(86,"NumpadSubtract","Num -") X(87,"NumpadAdd","Num +") X(88,"NumpadEnter","Num Enter") \
    X(89,"Numpad1","Num 1") X(90,"Numpad2","Num 2") X(91,"Numpad3","Num 3") \
    X(92,"Numpad4","Num 4") X(93,"Numpad5","Num 5") X(94,"Numpad6","Num 6") \
    X(95,"Numpad7","Num 7") X(96,"Numpad8","Num 8") X(97,"Numpad9","Num 9") \
    X(98,"Numpad0","Num 0") X(99,"NumpadDecimal","Num .") \
    /* The modifier labels carry NO SPACE ("LShift", not "L Shift") on purpose: the GL keybinds
       screen word-wraps a label at its box width, and "also R Shift" is the one string in this
       table wide enough to wrap and clip itself into illegibility. */ \
    X(224,"ControlLeft","LCtrl") X(225,"ShiftLeft","LShift") X(226,"AltLeft","LAlt") \
    X(227,"MetaLeft","LMeta") X(228,"ControlRight","RCtrl") X(229,"ShiftRight","RShift") \
    X(230,"AltRight","RAlt") X(231,"MetaRight","RMeta")

struct KeyName { int code; const char* name; const char* label; };
static const KeyName kKeyNames[] = {
#define EDEN_KEY_ROW(c, n, l) { c, n, l },
    EDEN_KEY_TABLE(EDEN_KEY_ROW)
#undef EDEN_KEY_ROW
};
static const int kKeyNameCount = (int)(sizeof(kKeyNames) / sizeof(kKeyNames[0]));

// Internal name lookup. Returns NULL for a code this build has no row for, which is the
// "is this a key we can name?" test both the loader and the setter below use — a binding nobody
// can display is a binding nobody can undo from the UI.
static const char* eden_keybind_code_name_internal(int code) {
    for (int i = 0; i < kKeyNameCount; ++i)
        if (kKeyNames[i].code == code) return kKeyNames[i].name;
    return NULL;
}

// Scancode constants used by the defaults below, spelled out rather than #defined one by one.
// These are the same numbers SDL's headers give; native asserts the identity in its selftest so a
// future SDL that renumbered scancodes would fail loudly instead of rebinding everyone's keyboard.
enum {
    KC_A = 4, KC_C = 6, KC_D = 7, KC_E = 8, KC_F = 9, KC_G = 10, KC_H = 11, KC_L = 15, KC_M = 16, KC_N = 17, KC_O = 18, KC_P = 19, KC_Q = 20, KC_R = 21,
    KC_S = 22, KC_T = 23, KC_V = 25, KC_W = 26, KC_X = 27, KC_Y = 28, KC_Z = 29, KC_B = 5,
    KC_1 = 30, KC_2 = 31, KC_3 = 32, KC_4 = 33, KC_5 = 34,
    KC_6 = 35, KC_7 = 36, KC_8 = 37, KC_9 = 38,
    KC_ENTER = 40, KC_ESCAPE = 41, KC_SPACE = 44, KC_LBRACKET = 47, KC_RBRACKET = 48, KC_GRAVE = 53, KC_SLASH = 56, KC_F1 = 58, KC_F2 = 59, KC_F5 = 62, KC_F11 = 68,
    KC_RIGHT = 79, KC_LEFT = 80, KC_DOWN = 81, KC_UP = 82,
    KC_LCTRL = 224, KC_LSHIFT = 225, KC_LALT = 226,
    KC_RCTRL = 228, KC_RSHIFT = 229, KC_RALT = 230,
};

struct Keybind {
    const char* action;   // stable id; also the persistence key suffix
    const char* label;
    const char* group;
    int   def;            // default primary code
    int   sec;            // FIXED secondary binding (not user-rebindable), 0 = none
};

// Two deliberate oddities in the defaults: Space is jump-on-foot and ascend-while-flying (one action,
// because eden_set_jump ignores it while flying), and Ctrl is flyDown AND crouch on the same physical key
// (crouch shrinks the collision box regardless of fly state, so they never fight). F is the fire tool and
// V is fly-toggle, which is the swap a live playtest asked for.
static const Keybind kKeybinds[] = {
  // action        label                    group        def         sec
  { "moveForward", "Move forward",          "Movement",  KC_W,       KC_UP },
  { "moveBack",    "Move back",             "Movement",  KC_S,       KC_DOWN },
  { "moveLeft",    "Strafe left",           "Movement",  KC_A,       KC_LEFT },
  { "moveRight",   "Strafe right",          "Movement",  KC_D,       KC_RIGHT },
  { "sprint",      "Sprint",                "Movement",  KC_LSHIFT,  KC_RSHIFT },
  { "walk",        "Walk (slow)",           "Movement",  KC_LALT,    KC_RALT },
  { "jump",        "Jump / fly up",         "Movement",  KC_SPACE,   0 },
  { "flyDown",     "Fly down",              "Movement",  KC_LCTRL,   KC_RCTRL },
  { "crouch",      "Crouch",                "Movement",  KC_LCTRL,   KC_RCTRL },

  { "use",         "Use",                   "Actions",   KC_E,       0 },
  { "fireTool",    "Fire tool",             "Actions",   KC_F,       0 },
  { "flyToggle",   "Cycle fly mode",        "Actions",   KC_V,       0 },
  { "blockPicker", "Block picker",          "Actions",   KC_Q,       0 },
  { "colorPicker", "Colour picker",         "Actions",   KC_C,       0 },

  { "menu",        "Menu / pause",          "Interface", KC_ESCAPE,  0 },
  { "console",     "Console",               "Interface", KC_GRAVE,   0 },
  // MP.7: both act only in a multiplayer session (Menu.cpp eden_chat_open).
  { "chat",        "Chat",                  "Interface", KC_T,       0 },
  { "chatCommand", "Chat command",          "Interface", KC_SLASH,   0 },
  { "serverMenu",  "Server menu",           "Interface", KC_O,       0 },   // only on a server that offers one
  { "buildSize",   "Cycle block size",      "Actions",   KC_X,       0 },   // MB.4: hidden while Experiments > Small blocks is off
  { "blockPreview","Toggle block preview",  "Interface", KC_B,       0 },
  { "hideHud",     "Hide HUD",              "Interface", KC_F1,      0 },
  { "screenshot",  "Screenshot",            "Interface", KC_F2,      0 },
  { "cameraView",  "Camera view",           "Interface", KC_F5,      0 },
  { "fullscreen",  "Fullscreen",            "Interface", KC_F11,     0 },   // UX.5

  { "hotbar1", "Hotbar 1", "Hotbar", KC_1, 0 },
  { "hotbar2", "Hotbar 2", "Hotbar", KC_2, 0 },
  { "hotbar3", "Hotbar 3", "Hotbar", KC_3, 0 },
  { "hotbar4", "Hotbar 4", "Hotbar", KC_4, 0 },
  { "hotbar5", "Hotbar 5", "Hotbar", KC_5, 0 },
  { "hotbar6", "Hotbar 6", "Hotbar", KC_6, 0 },
  { "hotbar7", "Hotbar 7", "Hotbar", KC_7, 0 },
  { "hotbar8", "Hotbar 8", "Hotbar", KC_8, 0 },
  { "hotbar9", "Hotbar 9", "Hotbar", KC_9, 0 },

  // Experiments > Building tools. All but the first and the map act only in Select mode, where the number keys press the toolbar.
  { "buildTools", "Building tools", "Building tools", KC_G,        0 },
  { "toolsUndo",  "Undo",           "Building tools", KC_Z,        0 },
  { "toolsRedo",  "Redo",           "Building tools", KC_Y,        0 },
  { "toolsOut",   "Side out",       "Building tools", KC_RBRACKET, 0 },
  { "toolsIn",    "Side in",        "Building tools", KC_LBRACKET, 0 },
  { "toolsMove",  "Move box",       "Building tools", KC_N,        0 },
  { "toolsPolygon", "Polygon",      "Building tools", KC_P,        0 },
  { "toolsTurn",  "Rotate copy",    "Building tools", KC_R,        0 },
  { "toolsFlip",  "Flip copy",      "Building tools", KC_H,        0 },
  { "toolsPlace", "Lock, then place", "Building tools", KC_ENTER,  0 },
  { "map",        "Map",            "Building tools", KC_M,        0 },
};
static const int kKeybindCount = (int)(sizeof(kKeybinds) / sizeof(kKeybinds[0]));

static int  g_keyCode[kKeybindCount];
static bool g_keybindsLoaded = false;

static const Keybind* eden_keybind_row(int i) {
    return (i >= 0 && i < kKeybindCount) ? &kKeybinds[i] : NULL;
}

// `keybind.moveForward` — namespaced so it cannot collide with a settings key, present or future.
static const char* eden_keybind_prefs_key(int i) {
    static char buf[64];
    snprintf(buf, sizeof(buf), "keybind.%s", kKeybinds[i].action);
    return buf;
}

static void eden_keybinds_load(void) {
    if (g_keybindsLoaded) return;
    g_keybindsLoaded = true;
    for (int i = 0; i < kKeybindCount; ++i) {
        g_keyCode[i] = kKeybinds[i].def;
        const char* key = eden_keybind_prefs_key(i);
        if (eden_prefs_type(key) != 1) continue;
        int v = eden_prefs_get_int(key, 0);
        // A code this build has no NAME for is a code this build cannot show, unbind or explain.
        // Fall back to the default rather than persist a number nobody can read — the same
        // "a stale index should look like default, not like a clamp" rule the video rows follow.
        if (v == 0 || eden_keybind_code_name_internal(v)) g_keyCode[i] = v;
    }
    if (!eden_prefs_has("use_key_v1")) {   // E became Use and the block picker moved to Q: once, free both keys
        for (int i = 0; i < kKeybindCount; ++i) {
            const char* key = eden_keybind_prefs_key(i);
            if (eden_prefs_type(key) != 1) continue;
            if (g_keyCode[i] != KC_Q && g_keyCode[i] != KC_E && std::strcmp(kKeybinds[i].action, "blockPicker")) continue;
            g_keyCode[i] = kKeybinds[i].def;
            eden_prefs_set_int(key, g_keyCode[i]);
        }
        eden_prefs_set_int("use_key_v1", 1000);
    }
}

void eden_keybinds_reload_for_test(void) { g_keybindsLoaded = false; eden_keybinds_load(); }

// ---------------------------------------------------------------------------------------------
// Public API.
// ---------------------------------------------------------------------------------------------

int eden_keybind_count(void) { return kKeybindCount; }

const char* eden_keybind_action(int i) { const Keybind* k = eden_keybind_row(i); return k ? k->action : ""; }
const char* eden_keybind_label(int i)  { const Keybind* k = eden_keybind_row(i); return k ? k->label  : ""; }
const char* eden_keybind_group(int i)  { const Keybind* k = eden_keybind_row(i); return k ? k->group  : ""; }
int eden_keybind_default(int i)   { const Keybind* k = eden_keybind_row(i); return k ? k->def : 0; }
int eden_keybind_secondary(int i) { const Keybind* k = eden_keybind_row(i); return k ? k->sec : 0; }
const char* eden_keybind_code_name(int code) {
    const char* n = eden_keybind_code_name_internal(code);
    return n ? n : "";
}

const char* eden_keybind_code_label(int code) {
    for (int i = 0; i < kKeyNameCount; ++i)
        if (kKeyNames[i].code == code) return kKeyNames[i].label;
    return "";
}

int eden_keybind_get(int i) {
    eden_keybinds_load();
    return (i >= 0 && i < kKeybindCount) ? g_keyCode[i] : 0;
}

void eden_keybind_set(int i, int code) {
    if (i < 0 || i >= kKeybindCount) return;
    if (code != 0 && !eden_keybind_code_name_internal(code)) return;   // unknown key: refuse
    eden_keybinds_load();
    g_keyCode[i] = code;
    eden_prefs_set_int(eden_keybind_prefs_key(i), code);
}

void eden_keybind_reset_all(void) {
    eden_keybinds_load();
    for (int i = 0; i < kKeybindCount; ++i) eden_keybind_set(i, kKeybinds[i].def);
}

int eden_keybind_action_after(int prev, int code);


// Iterator form: pass the previous result (or -1 to start), get the next action bound to `code`,
// or -1 when there are no more. Exists because "one key, two actions" is shipped configuration
// and not an edge case, and because a rebind can create more of them at any time.
int eden_keybind_action_after(int prev, int code) {
    if (code == 0) return -1;
    eden_keybinds_load();
    for (int i = (prev < 0 ? 0 : prev + 1); i < kKeybindCount; ++i)
        if (g_keyCode[i] == code || (kKeybinds[i].sec != 0 && kKeybinds[i].sec == code)) return i;
    return -1;
}

int eden_keybind_index(const char* action) {
    for (int i = 0; i < kKeybindCount; ++i)
        if (std::strcmp(kKeybinds[i].action, action) == 0) return i;
    return -1;
}

// ---------------------------------------------------------------------------------------------
// Rebind CAPTURE. Arming lives here, not in a screen, because the key that closes a capture
// arrives on a path no GL screen can see: the engine's Input has touches and nothing else, so the scancode
// comes in through Input_native.cpp's SDL handler and has to reach whatever screen asked for it. One armed
// slot in the model is the only place both halves can agree on.
// ---------------------------------------------------------------------------------------------
static int g_captureRow = -1;

void eden_keybind_capture_begin(int i) {
    g_captureRow = (i >= 0 && i < kKeybindCount) ? i : -1;
}
void eden_keybind_capture_cancel(void) { g_captureRow = -1; }
int  eden_keybind_capture_active(void) { return g_captureRow; }

// The platform input layer hands EVERY key here first while a capture is armed. Returns nonzero
// if the key was consumed (so the caller must not also dispatch it as gameplay input).
//
// Escape CANCELS rather than binds, and that costs Escape the ability to be rebound onto from
// this screen — a deliberate trade, because Escape is the only key guaranteed to exist on every
// keyboard and a capture with no way out strands the player in a modal with no menu key.
int eden_keybind_capture_feed(int code) {
    if (g_captureRow < 0) return 0;
    const int row = g_captureRow;
    g_captureRow = -1;
    if (code == 41 /* Escape */) return 1;          // cancel, binding unchanged
    if (!eden_keybind_code_name_internal(code)) return 1;   // unknown key: swallow, change nothing
    eden_keybind_set(row, code);
    return 1;
}

// ---------------------------------------------------------------------------------------------
// CONTROLLER BUTTONS: the same model for a pad, stored as `padbind.<action>`. An action both devices have keeps
// one name. A code is an SDL_GamepadButton value or EDEN_PAD_LT / EDEN_PAD_RT (Input_native.cpp asserts the
// numbers); EDEN_PAD_NONE is unbound, since 0 is A. As with keys, one button may drive several actions.
// Start is fixed: it always opens the pause menu, so no rebind can lock a player out.
// ---------------------------------------------------------------------------------------------
enum { PB_A = 0, PB_B, PB_X, PB_Y, PB_BACK, PB_START = 6, PB_L3, PB_R3, PB_LB, PB_RB, PB_UP, PB_DOWN, PB_LEFT, PB_RIGHT };
static const struct { int code; const char* label; } kPadCodes[] = {
    {PB_A, "A"}, {PB_B, "B"}, {PB_X, "X"}, {PB_Y, "Y"}, {PB_BACK, "Back"}, {PB_START, "Start"}, {PB_L3, "L3"}, {PB_R3, "R3"},
    {PB_LB, "LB"}, {PB_RB, "RB"}, {PB_UP, "D-pad up"}, {PB_DOWN, "D-pad down"}, {PB_LEFT, "D-pad left"}, {PB_RIGHT, "D-pad right"},
    {15, "Share"}, {16, "Paddle 1"}, {17, "Paddle 3"}, {18, "Paddle 2"}, {19, "Paddle 4"}, {20, "Touchpad"},
    {EDEN_PAD_LT, "LT"}, {EDEN_PAD_RT, "RT"},
};
struct Padbind { const char* action; const char* label; const char* group; int def; };
static const Padbind kPadbinds[] = {
  { "jump",         "Jump / fly up",        "Movement",  PB_A },
  { "crouch",       "Crouch",               "Movement",  PB_B },
  { "flyDown",      "Fly down",             "Movement",  PB_B },
  { "sprint",       "Sprint",               "Movement",  PB_L3 },
  { "flyToggle",    "Cycle fly mode",       "Movement",  EDEN_PAD_NONE },

  { "mine",         "Mine",                 "Actions",   EDEN_PAD_RT },
  { "build",        "Build, paint or burn", "Actions",   EDEN_PAD_LT },
  { "use",          "Use",                  "Actions",   PB_X },
  { "pickBlock",    "Pick block",           "Actions",   PB_R3 },
  { "toolMenu",     "Blocks or colours",    "Actions",   PB_Y },
  { "toolWheel",    "Tool wheel",           "Actions",   PB_DOWN },
  { "blockPicker",  "Block picker",         "Actions",   EDEN_PAD_NONE },
  { "colorPicker",  "Colour picker",        "Actions",   EDEN_PAD_NONE },
  { "fireTool",     "Fire tool",            "Actions",   PB_LEFT },
  { "buildSize",    "Cycle block size",     "Actions",   EDEN_PAD_NONE },
  { "buildTools",   "Building tools",       "Actions",   EDEN_PAD_NONE },
  { "map",          "Map",                  "Actions",   EDEN_PAD_NONE },

  { "menu",         "Menu / pause",         "Interface", PB_BACK },
  { "cameraView",   "Camera view",          "Interface", PB_UP },
  { "chat",         "Chat",                 "Interface", PB_RIGHT },
  { "serverMenu",   "Server menu",          "Interface", EDEN_PAD_NONE },
  { "console",      "Console",              "Interface", EDEN_PAD_NONE },
  { "hideHud",      "Hide HUD",             "Interface", EDEN_PAD_NONE },
  { "screenshot",   "Screenshot",           "Interface", EDEN_PAD_NONE },
  { "blockPreview", "Toggle block preview", "Interface", EDEN_PAD_NONE },

  { "hotbarPrev",   "Hotbar left",          "Hotbar",    PB_LB },
  { "hotbarNext",   "Hotbar right",         "Hotbar",    PB_RB },
  // in this order: Input_native.cpp counts on from hotbar1
  { "hotbar1", "Hotbar 1", "Hotbar", EDEN_PAD_NONE }, { "hotbar2", "Hotbar 2", "Hotbar", EDEN_PAD_NONE },
  { "hotbar3", "Hotbar 3", "Hotbar", EDEN_PAD_NONE }, { "hotbar4", "Hotbar 4", "Hotbar", EDEN_PAD_NONE },
  { "hotbar5", "Hotbar 5", "Hotbar", EDEN_PAD_NONE }, { "hotbar6", "Hotbar 6", "Hotbar", EDEN_PAD_NONE },
  { "hotbar7", "Hotbar 7", "Hotbar", EDEN_PAD_NONE }, { "hotbar8", "Hotbar 8", "Hotbar", EDEN_PAD_NONE },
  { "hotbar9", "Hotbar 9", "Hotbar", EDEN_PAD_NONE },
};
static const int kPadbindCount = (int)(sizeof(kPadbinds) / sizeof(kPadbinds[0]));
static int g_padCode[kPadbindCount];

static const Padbind* padbind_row(int i) { return i >= 0 && i < kPadbindCount ? &kPadbinds[i] : NULL; }
static bool padbind_bindable(int code) {
    return code == EDEN_PAD_NONE || (code != PB_START && *eden_padbind_code_label(code));
}
static void padbinds_load(void) {
    static bool loaded = false;
    if (loaded) return;
    loaded = true;
    for (int i = 0; i < kPadbindCount; ++i) {
        const std::string key = std::string("padbind.") + kPadbinds[i].action;
        const int v = eden_prefs_type(key.c_str()) == 1 ? eden_prefs_get_int(key.c_str(), 0) : kPadbinds[i].def;
        g_padCode[i] = padbind_bindable(v) ? v : kPadbinds[i].def;
    }
}

int         eden_padbind_count(void)   { return kPadbindCount; }
const char* eden_padbind_action(int i) { const Padbind* p = padbind_row(i); return p ? p->action : ""; }
const char* eden_padbind_label(int i)  { const Padbind* p = padbind_row(i); return p ? p->label  : ""; }
const char* eden_padbind_group(int i)  { const Padbind* p = padbind_row(i); return p ? p->group  : ""; }
int         eden_padbind_default(int i) { const Padbind* p = padbind_row(i); return p ? p->def : EDEN_PAD_NONE; }
int eden_padbind_fixed(int i) {
    const Padbind* p = padbind_row(i);
    if (p && !std::strcmp(p->action, "menu")) return PB_START;
    return EDEN_PAD_NONE;
}
int eden_padbind_index(const char* action) {
    for (int i = 0; i < kPadbindCount; ++i) if (!std::strcmp(kPadbinds[i].action, action)) return i;
    return -1;
}
const char* eden_padbind_code_label(int code) {
    for (const auto& c : kPadCodes) if (c.code == code) return c.label;
    return "";
}
int eden_padbind_get(int i) {
    padbinds_load();
    return padbind_row(i) ? g_padCode[i] : EDEN_PAD_NONE;
}
void eden_padbind_set(int i, int code) {
    if (!padbind_row(i) || !padbind_bindable(code)) return;
    padbinds_load();
    g_padCode[i] = code;
    eden_prefs_set_int((std::string("padbind.") + kPadbinds[i].action).c_str(), code);
}
void eden_padbind_reset_all(void) {
    for (int i = 0; i < kPadbindCount; ++i) eden_padbind_set(i, kPadbinds[i].def);
}

// Capture, as for keys, with two differences: it gives up by itself (the pad may be gone), and the button the
// action already has clears it, the only way to free one from the screen.
static int    g_padCaptureRow = -1;
static double g_padCaptureEndMs = 0.0;
static const double kPadCaptureMs = 5000.0;
void eden_padbind_capture_begin(int i) {
    g_padCaptureRow = padbind_row(i) ? i : -1;
    g_padCaptureEndMs = eden_platform_now_ms() + kPadCaptureMs;
}
void eden_padbind_capture_cancel(void) { g_padCaptureRow = -1; }
int  eden_padbind_capture_active(void) {
    if (g_padCaptureRow >= 0 && eden_platform_now_ms() >= g_padCaptureEndMs) g_padCaptureRow = -1;
    return g_padCaptureRow;
}
void eden_padbind_capture_feed(int code) {
    const int row = eden_padbind_capture_active();
    if (row < 0) return;
    if (code != PB_START && !padbind_bindable(code)) return;   // a button with no name: keep waiting
    g_padCaptureRow = -1;
    if (code != PB_START) eden_padbind_set(row, code == eden_padbind_get(row) ? EDEN_PAD_NONE : code);
}

}  // extern "C"

