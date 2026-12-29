#include <windows.h>
#include <dbghelp.h>
#include <crtdbg.h>
#include <intrin.h>
#include <cstdlib>
#include <csignal>
#include <cstdio>
#include <cstring>
#include "Engine/Source/Storm/Source/EmbeddedSymbols.h"

static char s_logPath[MAX_PATH];
static HANDLE s_console = INVALID_HANDLE_VALUE;
static HANDLE s_logFile = INVALID_HANDLE_VALUE;

void CrashLogLine(const char* text) {
    fputs(text, stderr);
    fflush(stderr);

    if (s_console != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(s_console, text, static_cast<DWORD>(strlen(text)), &written, nullptr);
    }

    if (s_logFile != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(s_logFile, text, static_cast<DWORD>(strlen(text)), &written, nullptr);
    }
}

static void ModuleOffset(void* address, char* out, size_t size) {
    HMODULE module = nullptr;
    char path[MAX_PATH] = "?";

    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCSTR>(address), &module) && module) {
        GetModuleFileNameA(module, path, sizeof(path));
        const char* name = strrchr(path, '\\');
        _snprintf_s(out, size, _TRUNCATE, "%s+0x%llX", name ? name + 1 : path, static_cast<unsigned long long>(reinterpret_cast<char*>(address) - reinterpret_cast<char*>(module)));
    } else {
        _snprintf_s(out, size, _TRUNCATE, "%p", address);
    }
}

void CrashLogStack(CONTEXT* context) {
#if defined(_M_X64)
    static HANDLE process = nullptr;

    // A duplicated process handle is its own DbgHelp session, so Storm's crash report can still initialize its own.
    if (!process && DuplicateHandle(GetCurrentProcess(), GetCurrentProcess(), GetCurrentProcess(), &process, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
        SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);
        SymInitialize(process, nullptr, TRUE);
    }

    CONTEXT frame = *context;

    for (int depth = 0; depth < 24 && frame.Rip; depth++) {
        char where[MAX_PATH + 32];
        ModuleOffset(reinterpret_cast<void*>(frame.Rip), where, sizeof(where));

        char buffer[sizeof(SYMBOL_INFO) + 256] = {};
        SYMBOL_INFO* symbol = reinterpret_cast<SYMBOL_INFO*>(buffer);
        symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
        symbol->MaxNameLen = 255;
        DWORD64 displacement = 0;

        IMAGEHLP_LINE64 source = {};
        source.SizeOfStruct = sizeof(source);
        DWORD lineDisplacement = 0;

        char line[1024];
        bool found = SymFromAddr(process, frame.Rip, &displacement, symbol);
        IMAGEHLP_MODULE64 module = {};
        module.SizeOfStruct = sizeof(module);
        uint32_t embeddedDisplacement = 0;

        if (!(SymGetModuleInfo64(process, frame.Rip, &module) && module.SymType == SymPdb) && EmbeddedSymbolLookup(frame.Rip, symbol->Name, 256, &embeddedDisplacement)) {
            _snprintf_s(line, sizeof(line), _TRUNCATE, "  #%02d %s %s+0x%X\n", depth, where, symbol->Name, embeddedDisplacement);
        } else if (found) {
            if (SymGetLineFromAddr64(process, frame.Rip, &lineDisplacement, &source)) {
                _snprintf_s(line, sizeof(line), _TRUNCATE, "  #%02d %s %s+0x%llX (%s:%lu)\n", depth, where, symbol->Name, static_cast<unsigned long long>(displacement), source.FileName, source.LineNumber);
            } else {
                _snprintf_s(line, sizeof(line), _TRUNCATE, "  #%02d %s %s+0x%llX\n", depth, where, symbol->Name, static_cast<unsigned long long>(displacement));
            }
        } else {
            _snprintf_s(line, sizeof(line), _TRUNCATE, "  #%02d %s\n", depth, where);
        }

        CrashLogLine(line);

        DWORD64 imageBase = 0;
        PRUNTIME_FUNCTION function = RtlLookupFunctionEntry(frame.Rip, &imageBase, nullptr);

        if (!function) {
            frame.Rip = *reinterpret_cast<DWORD64*>(frame.Rsp);
            frame.Rsp += 8;
            continue;
        }

        void* handlerData = nullptr;
        DWORD64 establisher = 0;
        RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, frame.Rip, function, &frame, &handlerData, &establisher, nullptr);
    }
#endif
}

static const DWORD HEAP_CORRUPTION_CODE = 0xC0000374;
static const DWORD ABORT_CODE = 0x40000015;

// abort, std::terminate and pure virtual calls end the process without an exception, so hand them to the crash reporter as one.
static void AbortHandler(int signal) {
    EXCEPTION_RECORD record = {};
    record.ExceptionCode = ABORT_CODE;
    record.ExceptionFlags = EXCEPTION_NONCONTINUABLE;
    record.ExceptionAddress = _ReturnAddress();

    CONTEXT context;
    RtlCaptureContext(&context);

    CrashLogLine("CRASH abort or an uncaught C++ exception\n");
    CrashLogStack(&context);

    EXCEPTION_POINTERS pointers = { &record, &context };
    UnhandledExceptionFilter(&pointers);
}

// For crashes that never reach Storm's report. Runs on the crashing thread, which can hold the heap lock another thread would wait on forever.
static void WriteDirectDump(EXCEPTION_POINTERS* info, const char* name) {
    char path[MAX_PATH];
    GetModuleFileNameA(nullptr, path, sizeof(path));
    char* slash = strrchr(path, '\\');

    if (!slash) {
        return;
    }

    size_t room = sizeof(path) - (slash + 1 - path);
    strcpy_s(slash + 1, room, "Errors");
    CreateDirectoryA(path, nullptr);

    SYSTEMTIME time;
    GetLocalTime(&time);
    _snprintf_s(slash + 1, room, _TRUNCATE, "Errors\\%04d-%02d-%02d %02d.%02d.%02d %s Crash.dmp", time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond, name);
    HANDLE file = CreateFileA(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);

    if (file == INVALID_HANDLE_VALUE) {
        return;
    }

    MINIDUMP_EXCEPTION_INFORMATION exception = { GetCurrentThreadId(), info, FALSE };
    MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file, MiniDumpNormal, &exception, nullptr, nullptr);
    CloseHandle(file);
}

// The CRT ends the process with a fast-fail on a bad argument, which nothing can catch. Report it like an abort instead.
static void InvalidParameterHandler(const wchar_t*, const wchar_t*, const wchar_t*, unsigned int, uintptr_t) {
    CrashLogLine("CRASH invalid parameter passed to a CRT function\n");
    AbortHandler(SIGABRT);
}

static LONG CALLBACK FirstChanceHandler(EXCEPTION_POINTERS* info) {
    DWORD code = info->ExceptionRecord->ExceptionCode;

    // Windows ends the process on heap corruption without calling the unhandled exception filter.
    if (code == HEAP_CORRUPTION_CODE) {
        CrashLogLine("CRASH heap corruption\n");
        CrashLogStack(info->ContextRecord);
        WriteDirectDump(info, "Heap");
        return EXCEPTION_CONTINUE_SEARCH;
    }

    if (code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_ILLEGAL_INSTRUCTION || code == EXCEPTION_INT_DIVIDE_BY_ZERO || code == EXCEPTION_STACK_OVERFLOW || code == EXCEPTION_PRIV_INSTRUCTION) {
        char where[MAX_PATH + 32];
        ModuleOffset(info->ExceptionRecord->ExceptionAddress, where, sizeof(where));

        char line[1024];

        if (code == EXCEPTION_ACCESS_VIOLATION && info->ExceptionRecord->NumberParameters >= 2) {
            _snprintf_s(line, sizeof(line), _TRUNCATE, "CRASH 0x%08lX at %s (%s 0x%llX)\n", code, where, info->ExceptionRecord->ExceptionInformation[0] == 8 ? "execute" : info->ExceptionRecord->ExceptionInformation[0] ? "write" : "read", static_cast<unsigned long long>(info->ExceptionRecord->ExceptionInformation[1]));
        } else {
            _snprintf_s(line, sizeof(line), _TRUNCATE, "CRASH 0x%08lX at %s\n", code, where);
        }

        CrashLogLine(line);
        CrashLogStack(info->ContextRecord);

        // Storm's report needs more stack than an overflow leaves.
        if (code == EXCEPTION_STACK_OVERFLOW) {
            WriteDirectDump(info, "Stack Overflow");
        }
    }

    return EXCEPTION_CONTINUE_SEARCH;
}

static int CrtReportHook(int type, char* message, int* returnValue) {
    char line[4096];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "CRTREPORT %s: %s%s", type == _CRT_ASSERT ? "assert" : type == _CRT_ERROR ? "error" : "warning", message ? message : "", message && strchr(message, '\n') ? "" : "\n");
    CrashLogLine(line);

    if (type != _CRT_WARN) {
        CONTEXT context;
        RtlCaptureContext(&context);
        CrashLogStack(&context);
        ExitProcess(0x5718);
    }

    *returnValue = 0;
    return TRUE;
}

// The next launch would otherwise wipe the log of the crash before anyone reads it.
static void KeepPreviousLog() {
    WIN32_FILE_ATTRIBUTE_DATA data;

    if (!GetFileAttributesExA(s_logPath, GetFileExInfoStandard, &data)) {
        return;
    }

    if (!data.nFileSizeLow && !data.nFileSizeHigh) {
        DeleteFileA(s_logPath);
        return;
    }

    char previous[MAX_PATH];
    strcpy_s(previous, s_logPath);
    char* dot = strrchr(previous, '.');

    if (dot) {
        strcpy_s(dot, sizeof(previous) - (dot - previous), ".prev.log");
    }

    MoveFileExA(s_logPath, previous, MOVEFILE_REPLACE_EXISTING);
}

static struct CrashLogInit {
    CrashLogInit() {
        GetModuleFileNameA(nullptr, s_logPath, sizeof(s_logPath));
        char* slash = strrchr(s_logPath, '\\');

        if (slash) {
            strcpy_s(slash + 1, sizeof(s_logPath) - (slash + 1 - s_logPath), "WowClient_crash.log");
        }

        KeepPreviousLog();
        s_logFile = CreateFileA(s_logPath, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);

#if defined(WOWCLIENT_CONSOLE)
        if (AllocConsole()) {
            SetConsoleTitleA("WowClient");
            s_console = CreateFileA("CONOUT$", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        }
#endif

        AddVectoredExceptionHandler(1, FirstChanceHandler);
        _CrtSetReportHook(CrtReportHook);
        _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
        signal(SIGABRT, AbortHandler);
        _set_invalid_parameter_handler(InvalidParameterHandler);
        SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    }
} s_crashLogInit;
