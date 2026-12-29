#ifndef HOT_STREAMING_INSTALLFILES_H
#define HOT_STREAMING_INSTALLFILES_H

#include <cstdint>
#include <filesystem>
#include <string>

// The per OS parts of how the background downloader places files in the install.
namespace HoT::Streaming::InstallFiles {

// The MoveFileExW flags of the same names.
enum : uint32_t {
    MOVE_REPLACE_EXISTING = 0x1,
    MOVE_COPY_ALLOWED = 0x2,
    MOVE_WRITE_THROUGH = 0x8,
};

// MoveFileExW semantics, replacedRunningExe is set when the running binary was renamed over. Outside Windows a
// folder replaces a folder of the same name, which is how an unpacked app bundle is swapped in.
bool Move(const std::wstring& src, const std::wstring& dst, uint32_t flags, bool& replacedRunningExe);

// The running binary, or a folder holding it such as the app bundle.
bool HoldsRunningExe(const std::wstring& path);

// A library the running client has loaded, which Windows will not let anything replace until it exits.
bool IsLoadedModule(const std::wstring& path);

bool MoveReplacesOpenFiles();

// Paths in the pending file are written in the code page the swap helper reads.
std::string NarrowPendingPath(const std::wstring& path, bool* lossy);
uint32_t PendingCodePage();

// One patcher per install across processes, held for the process lifetime.
bool AcquirePatchLock(const std::wstring& installDir);

// Helpers that apply the pending file once the client has closed, where something it holds open blocks a move.
void SpawnCloseSwapHelper(const std::filesystem::path& pendingFile);
void SpawnExitSwapHelper(const std::filesystem::path& pendingFile);

bool IsDiscordLibrary(const std::string& path);

// Manifest binaries built for another OS, which are never downloaded here.
bool IsForeignBinary(const std::string& path);

// The manifest platform tag of this OS, files tagged for any other OS are skipped.
const char* ManifestPlatform();

// A native build shipped as a tar.gz for this OS, which has to be unpacked into the install to be of use.
bool IsPackage(const std::string& path, const std::string& platform);
bool Unpack(const std::wstring& tarball, const std::wstring& into);

}

#endif
