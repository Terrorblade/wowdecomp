#include "HoT/Game/TestHarness.h"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <windows.h>

namespace HoT::TestHarness {

bool ShowInBackground(void* window) {
    if (!Active()) {
        return false;
    }

    HWND hwnd = static_cast<HWND>(window);
    HWND front = GetForegroundWindow();
    // Placed behind an always-on-top window, ours would become always-on-top too
    if (!front || (GetWindowLongA(front, GWL_EXSTYLE) & WS_EX_TOPMOST)) {
        front = HWND_TOP;
    }

    // ShowWindow, not SWP_SHOWWINDOW: the game draws nothing until the WM_SIZE it sends
    const UINT order = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE;
    SetWindowPos(hwnd, front, 0, 0, 0, 0, order);
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    SetWindowPos(hwnd, front, 0, 0, 0, 0, order);

    // The input code assumes it starts focused, and would then change the mouse speed and read the gamepad
    SendMessageA(hwnd, WM_ACTIVATE, WA_INACTIVE, 0);
    return true;
}

bool LeavesCursor() {
    if (!Active()) {
        return false;
    }

    DWORD process = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &process);
    return process != GetCurrentProcessId();
}

bool LogDialog(const char* title, const char* message) {
    if (!Active()) {
        return false;
    }

    std::ofstream out(std::filesystem::path(getenv("HOT_HARNESS_DIR")) / "error.txt", std::ios::app);
    out << (title ? title : "") << ": " << (message ? message : "") << "\n";
    return true;
}

}
