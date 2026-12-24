// ActiveInput.h - which input the player is using right now (Input_native.cpp).
//
// Set by the last real press, or a stick pushed out of its deadzone. Separate from the display profile
// (eden_effective_input_is_touch(), DisplayProfile.h), which decides sizes and stays put: a phone with a
// controller keeps phone sizes. Rules: port/docs/player-input-camera.md "Input in use".
#pragma once

// What the pad in use vibrates for; eden_pad_rumble() has each one's strength and length.
enum EdenRumble { EDEN_RUMBLE_BREAK = 0, EDEN_RUMBLE_DAMAGE, EDEN_RUMBLE_EXPLOSION };
enum EdenActiveInput { EDEN_INPUT_KEYS = 0, EDEN_INPUT_TOUCH, EDEN_INPUT_PAD };   // KEYS = keyboard and mouse

extern "C" {
int  eden_active_input(void);          // an EdenActiveInput; before any input, what the profile suggests
int  eden_pad_in_use(void);            // eden_active_input() == EDEN_INPUT_PAD
int  eden_touch_controls_shown(void);  // the profile has on-screen controls and no pad is in use
int  eden_pad_kind(int code);           // whose pictures button `code` gets: a PadKind (Classes/PadGlyphs.h)
int  eden_pad_stick_moving(void);      // the pad's left stick is pushed
void eden_pad_rumble(int what, float amount);   // an EdenRumble, 0..1 of its full strength. Main thread only
void eden_pad_rumble_pause(int on);    // the app stopped running frames: stop, and start nothing until it is back
int  eden_screen_keyboard(void);       // the system raises a keyboard for a text field; 0 = typing needs a real one
void eden_debug_set_screen_keyboard(int on);   // harness: 0/1 force the answer, -1 the real one
void eden_debug_set_active_input(int input);   // harness: as if that input was used last; -1 = none yet
}
