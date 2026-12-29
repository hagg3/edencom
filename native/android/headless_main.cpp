// headless_main.cpp: runs libmain.so from a shell (`adb shell`), so the --headless modes need no APK.
// The code under test is the library the APK ships. There is no Java VM here: pass --docs= and --bundle=,
// and don't open a window.
extern "C" int SDL_main(int argc, char* argv[]);

int main(int argc, char* argv[]) { return SDL_main(argc, argv); }
