#ifndef HOT_GAME_TESTHARNESS_H
#define HOT_GAME_TESTHARNESS_H

namespace HoT {
class Module;
}
class CGCamera;

// Automated testing: when the client starts with HOT_HARNESS_DIR set, it runs Lua dropped in that folder and writes
// the results back, with functions that report units, game objects and world geometry. Off for everyone else.
namespace HoT::TestHarness {

Module* GetModule();

// Holds the camera where a test put it (HarnessCamera), after the game has placed it for the frame
void OnCameraUpdated(CGCamera* camera);

// True when the client was started for automated testing
bool Active();

// Windows only. Shows a test client's window under the one in use without taking focus; false when not testing
bool ShowInBackground(void* window);

// Windows only. True while a test client is not the window in use, so it must not move the mouse pointer
bool LeavesCursor();

// Windows only. Writes a message box's text to error.txt in the harness folder instead of showing it; false when not testing
bool LogDialog(const char* title, const char* message);

}

#endif
