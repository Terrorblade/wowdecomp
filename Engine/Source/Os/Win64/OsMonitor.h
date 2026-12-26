#ifndef ENGINE_SOURCE_OS_WIN64_OSMONITOR_H
#define ENGINE_SOURCE_OS_WIN64_OSMONITOR_H

#include <windows.h>

bool OsGameMonitorRect(RECT* rect, bool workArea);
void OsTrackWindowMonitor(HWND hwnd);

#endif
