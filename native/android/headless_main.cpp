// headless_main.cpp: runs libmain.so from a shell (`adb shell`), so the --headless modes need no APK.
// The code under test is the library the APK ships. There is no Java VM here: pass --docs= and --bundle=,
// and don't open a window.
#define SDL_MAIN_HANDLED   // this main() stays main()
#include <SDL3/SDL_main.h>

int main(int argc, char* argv[]) {
    SDL_SetMainReady();   // SDL's Java side does this in an app; without it SDL_InitSubSystem refuses
    return SDL_main(argc, argv);
}
