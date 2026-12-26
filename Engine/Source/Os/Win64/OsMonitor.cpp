#include <cstdint>
#include <windows.h>
#include "Engine/Source/Os/Win64/OsMonitor.h"
#include "HoT/Runtime/Display.h"

struct MonitorList {
    HMONITOR monitors[16];
    int32_t count;
};

static BOOL CALLBACK AddMonitor(HMONITOR monitor, HDC dc, LPRECT rect, LPARAM param) {
    MonitorList* list = reinterpret_cast<MonitorList*>(param);

    if (monitor != list->monitors[0] && list->count < static_cast<int32_t>(sizeof(list->monitors) / sizeof(list->monitors[0]))) {
        list->monitors[list->count++] = monitor;
    }

    return TRUE;
}

static void ListMonitors(MonitorList& list) {
    POINT origin = { 0, 0 };
    list.monitors[0] = MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY);
    list.count = 1;

    EnumDisplayMonitors(nullptr, nullptr, AddMonitor, reinterpret_cast<LPARAM>(&list));
}

bool OsGameMonitorRect(RECT* rect, bool workArea) {
    MonitorList list;
    ListMonitors(list);

    int32_t index = HoT::Display::GetWindowMonitor();
    HMONITOR monitor = index < list.count ? list.monitors[index] : list.monitors[0];

    MONITORINFO info;
    info.cbSize = sizeof(info);

    if (!GetMonitorInfoA(monitor, &info)) {
        rect->left = 0;
        rect->top = 0;
        rect->right = GetSystemMetrics(SM_CXSCREEN);
        rect->bottom = GetSystemMetrics(SM_CYSCREEN);
        return false;
    }

    *rect = workArea ? info.rcWork : info.rcMonitor;
    return true;
}

void OsTrackWindowMonitor(HWND hwnd) {
    HMONITOR monitor = hwnd ? MonitorFromWindow(hwnd, MONITOR_DEFAULTTONULL) : nullptr;

    if (!monitor) {
        return;
    }

    MonitorList list;
    ListMonitors(list);

    for (int32_t i = 0; i < list.count; i++) {
        if (list.monitors[i] == monitor) {
            HoT::Display::SetWindowMonitor(i);
            return;
        }
    }
}
