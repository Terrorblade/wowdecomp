#include "HoT/Streaming/BackgroundDownloader.h"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <cwctype>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include "Engine/Source/BlizzardCore/SFile2-Core.h"
#include "Engine/Source/ConsoleBase/ConsoleVar.h"
#include "Engine/Source/FrameScript/FrameScript.h"
#include "Engine/Source/Model2/M2Cache.h"
#include "Engine/Source/Model2/M2Scene.h"
#include "HoT/Core/CVars.h"
#include "HoT/Core/Modules.h"
#include "HoT/DB/Tables.h"
#include "HoT/Game/TestHarness.h"
#include "HoT/Lua/Script.h"
#include "HoT/Net/Handlers.h"
#include "HoT/Net/Opcodes.h"
#include "HoT/Net/Packet.h"
#include "HoT/Platform/Files.h"
#include "HoT/Platform/Process.h"
#include "HoT/Platform/Time.h"
#include "HoT/Runtime/LauncherSettings.h"
#include "HoT/Streaming/ArchiveManifest.h"
#include "HoT/Streaming/ArchivePatcher.h"
#include "HoT/Streaming/ArchiveRegistry.h"
#include "HoT/Streaming/BlobContainer.h"
#include "HoT/Streaming/Channels.h"
#include "HoT/Streaming/HttpClient.h"
#include "HoT/Streaming/InstallFiles.h"
#include "HoT/Streaming/LauncherManifest.h"
#include "HoT/Streaming/LocalDigests.h"
#include "HoT/Streaming/ManifestSignature.h"
#include "HoT/Streaming/MpqFile.h"
#include "HoT/Streaming/MpqScanner.h"
#include "HoT/Streaming/Paths.h"
#include "HoT/Streaming/Sha256.h"
#include "HoT/Streaming/StreamLog.h"
#include "HoT/Streaming/TextConv.h"
#include "HoT/Streaming/WorkerThreads.h"
#include "WoW/Source/Glue/CGlueMgr.h"
#include "WoW/Source/Magic/MagicClient/SpellVisuals.h"
#include "WoW/Source/ObjectMgrClient/ObjectMgrClient.h"
#include "WoW/Source/SoundInterface/SoundInterface2.h"
#include "WoW/Source/Ui/AchievementInfo.h"
#include "WoW/Source/Ui/GameUI.h"
#include "WoW/Source/Ui/SpellBookFrame.h"
#include "WoW/Source/WorldClient/World.h"
#include "WoW/Source/WowSvcs/WowSvcsClient/ClientServices.h"

namespace fs = std::filesystem;

namespace HoT::Streaming {

static std::atomic<bool> s_started{ false };
static std::atomic<bool> s_running{ false };
static std::atomic<bool> s_pollerStarted{ false };
static std::atomic<bool> s_kickPending{ false };
static std::atomic<bool> s_kickAgain{ false };
static std::wstring s_installDir;

// Set as the game closes, so a pass stops before the statics it uses are torn down.
static std::atomic<bool> s_shutdown{ false };
static std::mutex s_runMutex;
static std::condition_variable s_runCv;
static constexpr unsigned long long s_shutdownWaitMs = 3000;

static bool ShuttingDown() {
    return s_shutdown.load();
}

static constexpr uint32_t s_pollIntervalMs = 5 * 60 * 1000;
static constexpr int32_t s_downloadWorkers = 4;

static std::atomic<bool> s_firstPassDone{ false };
static std::atomic<bool> s_active{ false };
static std::atomic<long long> s_doneBytes{ 0 };
static std::atomic<long long> s_totalBytes{ 0 };
static std::atomic<int32_t> s_filesDone{ 0 };
static std::atomic<int32_t> s_filesTotal{ 0 };
static std::atomic<bool> s_restartNeeded{ false };
static std::atomic<bool> s_gameUiRefreshNeeded{ false };
static std::atomic<bool> s_glueUiRefreshNeeded{ false };
static std::mutex s_statusMutex;
static std::string s_currentFile;

static constexpr unsigned long long s_progressJoinMs = 30000;
static std::atomic<unsigned long long> s_lastProgressMs{ 0 };

static std::vector<StreamListener> s_artListeners;
static std::vector<StreamListener> s_batchListeners;

// A move over the running exe means a restart is needed.
static bool MoveInstallFile(const std::wstring& src, const std::wstring& dst, uint32_t flags, bool gate = true) {
    bool replacedRunningExe = false;
    bool ok = InstallFiles::Move(src, dst, flags, replacedRunningExe);

    if (replacedRunningExe && gate) {
        s_restartNeeded = true;
    }

    return ok;
}

static void ResetProgress() {
    s_filesDone = 0;
    s_filesTotal = 0;
    s_doneBytes = 0;
    s_totalBytes = 0;
}

static DownloadThrottle s_throttle([] {
    return static_cast<long long>(LauncherSettings::MaxDownloadBytesPerSecond());
});

struct ByteCounter {
    long long m_size = 0;
    long long m_shown = 0;

    void Report(long long written) {
        long long now = std::min(written, this->m_size);
        s_doneBytes.fetch_add(now - this->m_shown);
        this->m_shown = now;
    }

    void Settle() {
        s_doneBytes.fetch_add(this->m_size - this->m_shown);
        this->m_shown = this->m_size;
    }
};

static void SetCurrentFile(const std::string& label) {
    std::lock_guard<std::mutex> lock(s_statusMutex);
    s_currentFile = label;
}

static constexpr int32_t s_mountPriorityBase = 1000000;
static constexpr uint32_t s_mountFlags = 0xC00;
static std::atomic<int32_t> s_nextMountPriority{ s_mountPriorityBase };

// Main thread only, closed at exit.
static std::vector<SArchive*> s_ownedMounts;

static std::wstring Widen(const std::string& s) {
    return std::wstring(s.begin(), s.end());
}

static bool IsMpq(const std::string& path) {
    size_t dot = path.find_last_of('.');

    if (dot == std::string::npos) {
        return false;
    }

    return Text::LowerAscii(path.substr(dot)) == ".mpq";
}

static bool PathEqual(const std::wstring& a, const std::wstring& b) {
    return a.size() == b.size() && Text::LowerPath(a) == Text::LowerPath(b);
}

static std::wstring StagedPath(const ManifestFile& mf, const std::wstring& local) {
    fs::path lp(local);
    std::wstring name = lp.stem().wstring() + L".new-" + Widen(mf.m_sha256.substr(0, 8)) + lp.extension().wstring();
    return (Paths::StagedDir() / Platform::HostPath(mf.m_path).parent_path() / name).wstring();
}

static std::wstring PartPath(const ManifestFile& mf) {
    return (Paths::DownloadsDir() / Platform::HostPath(mf.m_path)).wstring() + L".part";
}

// The other half of StagedPath, does the name end in the .new-<8 hex> tag it appends.
static bool HasStagedTag(const std::wstring& name) {
    const std::wstring marker = L".new-";

    if (name.size() < marker.size() + 8) {
        return false;
    }

    if (name.compare(name.size() - 8 - marker.size(), marker.size(), marker) != 0) {
        return false;
    }

    for (size_t i = name.size() - 8; i < name.size(); i++) {
        if (!iswxdigit(name[i])) {
            return false;
        }
    }

    return true;
}

static bool StartsWithNoCase(const std::wstring& s, const std::wstring& pre) {
    return s.size() >= pre.size() && Text::LowerPath(s.substr(0, pre.size())) == Text::LowerPath(pre);
}

static bool EndsWithNoCase(const std::wstring& s, const std::wstring& suf) {
    return s.size() >= suf.size() && Text::LowerPath(s.substr(s.size() - suf.size())) == Text::LowerPath(suf);
}

static std::wstring AppendQuery(const std::wstring& url, const std::wstring& key, const std::wstring& value) {
    wchar_t sep = (url.find(L'?') == std::wstring::npos) ? L'?' : L'&';
    return url + sep + key + L"=" + value;
}

static std::string ReadSmallFile(const std::wstring& p) {
    std::ifstream f(fs::path(p), std::ios::binary);

    if (!f) {
        return "";
    }

    std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return s;
}

static void WriteSmallFile(const std::wstring& p, const std::string& s) {
    std::ofstream f(fs::path(p), std::ios::trunc | std::ios::binary);

    if (f) {
        f.write(s.data(), static_cast<std::streamsize>(s.size()));
    }
}

static std::string UrlEncodePath(const std::string& p) {
    static const char* hex = "0123456789ABCDEF";
    std::string o;

    for (unsigned char c : p) {
        if (std::isalnum(c) || c == '/' || c == '-' || c == '_' || c == '.' || c == '~') {
            o += static_cast<char>(c);
        } else {
            o += '%';
            o += hex[c >> 4];
            o += hex[c & 0xF];
        }
    }

    return o;
}

static long long FileSize(const std::wstring& p) {
    std::error_code ec;
    auto s = fs::file_size(p, ec);
    return ec ? -1 : static_cast<long long>(s);
}

static fs::path PendingFile() {
    return Paths::WorkDir() / "hotstream-pending.txt";
}

static void RetireLegacyCacheFiles() {
    static const char* const s_names[] = { "hotstream-pending.txt", "hotstream-swap.hold", "hotstream-swap.cmd", "hotstream-swap-now.cmd", "hotstream.log" };
    const fs::path cache = Paths::LegacyCacheDir();
    std::error_code ec;

    for (const char* name : s_names) {
        fs::remove(cache / name, ec);
    }

    fs::remove_all(cache / "blobs", ec);
}

// MPQs carry a sampled digest so checking them does not read gigabytes, everything else stays on full SHA-256.
static const std::string& ExpectedDigest(const ManifestFile& mf) {
    return mf.m_quick.empty() ? mf.m_sha256 : mf.m_quick;
}

static void RememberPlaced(const std::wstring& path, const ManifestFile& mf, const ManifestArchive* arc) {
    LocalDigests::Remember(path, LocalDigests::Kind::Sha256, mf.m_sha256);
    LocalDigests::Remember(path, LocalDigests::Kind::Quick, mf.m_quick);

    if (arc) {
        LocalDigests::Remember(path, LocalDigests::Kind::ContentId, arc->m_contentId);
    }
}

static bool LocalMatches(const std::wstring& path, const std::string& expected) {
    const LocalDigests::Kind kind = IsQuickDigest(expected) ? LocalDigests::Kind::Quick : LocalDigests::Kind::Sha256;
    std::string got;
    return LocalDigests::Get(path, kind, got) && _stricmp(got.c_str(), expected.c_str()) == 0;
}

static std::wstring ToBackslashes(std::wstring p) {
    for (wchar_t& c : p) {
        if (c == L'/') {
            c = L'\\';
        }
    }

    return p;
}

struct PendingMove {
    std::wstring m_src;
    std::wstring m_dst;
};

static std::mutex s_pendingMutex;
static std::vector<PendingMove> s_pendingMoves;
static std::vector<std::wstring> s_pendingDeletes;

static std::mutex s_plannedMutex;
// Lowered absolute paths this pass will replace.
static std::set<std::wstring> s_plannedUpdates;
static std::atomic<unsigned> s_updateGeneration{ 0 };

static std::wstring LocalPath(const std::string& relPath) {
    return Platform::ResolveHostPath(fs::path(s_installDir) / Platform::HostPath(relPath)).wstring();
}

static std::string s_launcherExe = "HoTLauncher.exe";

static bool IsLauncherExe(const std::string& path) {
    size_t slash = path.find_last_of("/\\");
    std::string name = (slash == std::string::npos) ? path : path.substr(slash + 1);
    return _stricmp(name.c_str(), s_launcherExe.c_str()) == 0;
}

// The launcher entry follows the exe the player actually runs, which settings.json records and may be a renamed copy.
static std::wstring TargetPath(const ManifestFile& mf) {
    if (InstallFiles::IsPackage(mf.m_path, mf.m_platform)) {
        return (Paths::WorkDir() / "platform" / Platform::HostPath(mf.m_path).filename()).wstring();
    }

    if (!IsLauncherExe(mf.m_path)) {
        return LocalPath(mf.m_path);
    }

    std::wstring recorded = Text::WidenUtf8(LauncherSettings::LauncherPath());

    if (recorded.empty()) {
        return LocalPath(mf.m_path);
    }

    std::error_code ec;
    return fs::exists(recorded, ec) ? recorded : LocalPath(mf.m_path);
}

static void WritePendingLocked() {
    std::error_code ec;
    fs::create_directories(PendingFile().parent_path(), ec);
    std::ofstream f(PendingFile(), std::ios::trunc | std::ios::binary);

    if (!f) {
        return;
    }

    bool lossy = false;

    for (const PendingMove& m : s_pendingMoves) {
        f << "M|" << InstallFiles::NarrowPendingPath(ToBackslashes(m.m_src), &lossy) << "|" << InstallFiles::NarrowPendingPath(ToBackslashes(m.m_dst), &lossy) << "\r\n";
    }

    for (const std::wstring& d : s_pendingDeletes) {
        f << "D|" << InstallFiles::NarrowPendingPath(ToBackslashes(d), &lossy) << "\r\n";
    }

    if (lossy) {
        StreamLog("stream: pending path not representable in OEM code page %u, exit swap may fail", InstallFiles::PendingCodePage());
    }
}

static void RecordPending(const std::wstring& newPath, const std::wstring& target, bool needsRestart) {
    {
        std::lock_guard<std::mutex> lock(s_pendingMutex);

        for (auto it = s_pendingMoves.begin(); it != s_pendingMoves.end();) {
            if (!PathEqual(it->m_dst, target)) {
                it++;
                continue;
            }

            if (!PathEqual(it->m_src, newPath)) {
                StreamLog("stream: superseding staged %s", Text::NarrowAcp(it->m_src).c_str());
                s_pendingDeletes.push_back(it->m_src);
            }

            it = s_pendingMoves.erase(it);
        }

        s_pendingMoves.push_back(PendingMove{ newPath, target });
        WritePendingLocked();
    }

    if (needsRestart) {
        s_restartNeeded = true;
    }

    InstallFiles::SpawnCloseSwapHelper(PendingFile());
}

static bool HasPendingMove(const std::wstring& src, const std::wstring& dst) {
    std::lock_guard<std::mutex> lock(s_pendingMutex);

    for (const PendingMove& m : s_pendingMoves) {
        if (PathEqual(m.m_src, src) && PathEqual(m.m_dst, dst)) {
            return true;
        }
    }

    return false;
}

static void CancelPendingMove(const std::wstring& src, const std::wstring& dst) {
    std::lock_guard<std::mutex> lock(s_pendingMutex);
    size_t before = s_pendingMoves.size();

    for (auto it = s_pendingMoves.begin(); it != s_pendingMoves.end();) {
        it = (PathEqual(it->m_src, src) && PathEqual(it->m_dst, dst)) ? s_pendingMoves.erase(it) : it + 1;
    }

    if (s_pendingMoves.size() != before) {
        WritePendingLocked();
    }
}

static void DropStaged(const std::wstring& path) {
    std::error_code ec;

    if (!fs::exists(path, ec)) {
        return;
    }

    bool queued = false;

    {
        std::lock_guard<std::mutex> lock(s_pendingMutex);

        for (auto it = s_pendingMoves.begin(); it != s_pendingMoves.end();) {
            it = PathEqual(it->m_src, path) ? s_pendingMoves.erase(it) : it + 1;
        }

        if (fs::remove(path, ec)) {
            StreamLog("stream: removed stale staged %s", Text::NarrowAcp(path).c_str());
        } else {
            bool known = false;

            for (const std::wstring& d : s_pendingDeletes) {
                known = known || PathEqual(d, path);
            }

            if (!known) {
                s_pendingDeletes.push_back(path);
            }

            queued = true;
        }

        WritePendingLocked();
    }

    if (queued) {
        StreamLog("stream: stale staged %s in use, deleting on exit", Text::NarrowAcp(path).c_str());
        InstallFiles::SpawnCloseSwapHelper(PendingFile());
    }
}

static void SweepStagedSiblings(const ManifestFile& mf, const std::wstring& local, const std::wstring& keep) {
    fs::path lp(local);
    std::wstring prefix = lp.stem().wstring() + L".new-";
    std::wstring ext = lp.extension().wstring();
    const fs::path dirs[] = { fs::path(StagedPath(mf, local)).parent_path(), lp.parent_path() };

    std::error_code ec;
    std::vector<std::wstring> stale;

    for (const fs::path& dir : dirs) {
        for (const fs::directory_entry& e : fs::directory_iterator(dir, ec)) {
            if (!e.is_regular_file(ec)) {
                continue;
            }

            std::wstring name = e.path().filename().wstring();

            if (name.size() <= prefix.size() + ext.size()) {
                continue;
            }

            if (!StartsWithNoCase(name, prefix) || !EndsWithNoCase(name, ext)) {
                continue;
            }

            if (!PathEqual(e.path().wstring(), keep)) {
                stale.push_back(e.path().wstring());
            }
        }
    }

    for (const std::wstring& s : stale) {
        DropStaged(s);
    }
}

static void ApplyPending() {
    std::lock_guard<std::mutex> lock(s_pendingMutex);

    for (auto it = s_pendingMoves.begin(); it != s_pendingMoves.end();) {
        std::error_code ec;

        if (!fs::exists(it->m_src, ec) || MoveInstallFile(it->m_src.c_str(), it->m_dst.c_str(), InstallFiles::MOVE_REPLACE_EXISTING | InstallFiles::MOVE_WRITE_THROUGH | InstallFiles::MOVE_COPY_ALLOWED)) {
            it = s_pendingMoves.erase(it);
        } else {
            it++;
        }
    }

    for (auto it = s_pendingDeletes.begin(); it != s_pendingDeletes.end();) {
        std::error_code ec;

        if (!fs::exists(*it, ec) || fs::remove(*it, ec)) {
            it = s_pendingDeletes.erase(it);
        } else {
            it++;
        }
    }

    WritePendingLocked();
}

void SwapOnClose() {
    {
        std::lock_guard<std::mutex> lock(s_pendingMutex);

        if (s_pendingMoves.empty() && s_pendingDeletes.empty()) {
            return;
        }
    }

    ApplyPending();

    bool remaining;

    {
        std::lock_guard<std::mutex> lock(s_pendingMutex);
        remaining = !s_pendingMoves.empty() || !s_pendingDeletes.empty();
    }

    if (remaining) {
        InstallFiles::SpawnExitSwapHelper(PendingFile());
    }
}

static void StopPass() {
    s_shutdown = true;
    std::unique_lock<std::mutex> lock(s_runMutex);

    if (!s_runCv.wait_for(lock, std::chrono::milliseconds(s_shutdownWaitMs), [] { return !s_running.load(); })) {
        StreamLog("stream: closing while a pass is still running");
    }
}

static void AbandonPatchJob();

void OnCloseGame() {
    WorkerThreads::BeginShutdown();
    StopPass();
    AbandonPatchJob();
    // The scanner reads the channel mount lists, so it has to be finished before they are closed.
    WorkerThreads::WaitAll(1000);
    Channels::OnCloseGame();

    for (SArchive* archive : s_ownedMounts) {
        SFile::CloseArchive(archive);
    }

    s_ownedMounts.clear();
    SwapOnClose();
}

struct MountRequest {
    std::string m_path;
    bool m_diffed = false;
    std::vector<std::string> m_names;
};

struct DevReplace {
    std::wstring m_part;
    std::wstring m_target;
    std::string m_relPath;
    std::string m_sha256;
    std::string m_quick;
    std::string m_contentId;
    bool m_diffed = false;
    std::vector<std::string> m_names;
};

// Everything one pass produced for the main thread, applied only once the whole pass finished downloading.
struct PassBatch {
    std::vector<ArchivePatchJob> m_jobs;
    std::vector<DevReplace> m_devReplaces;
    std::vector<MountRequest> m_mounts;
};

static std::mutex s_batchMutex;
static std::deque<PassBatch> s_batchQueue;
// Guarded by s_batchMutex.
static size_t s_frontJobsDone = 0;
static std::atomic<bool> s_recheckAfterBatch{ false };
// Background thread only, published at the end of a pass.
static PassBatch s_passBatch;
// Path plus hash, so a re-download of a path still remounts.
static std::set<std::wstring> s_mounted;
static std::map<std::wstring, std::wstring> s_loadedCopy;

static void PublishBatch() {
    if (s_passBatch.m_jobs.empty() && s_passBatch.m_devReplaces.empty() && s_passBatch.m_mounts.empty()) {
        return;
    }

    StreamLog("stream: publishing batch, %d in-place job(s), %d dev replace(s), %d mount(s)", static_cast<int32_t>(s_passBatch.m_jobs.size()), static_cast<int32_t>(s_passBatch.m_devReplaces.size()), static_cast<int32_t>(s_passBatch.m_mounts.size()));
    std::lock_guard<std::mutex> lock(s_batchMutex);
    s_batchQueue.push_back(std::move(s_passBatch));
    s_passBatch = PassBatch();
}

// What earlier passes left for the main thread, lowered target paths and the blobs their jobs still read.
struct QueuedWork {
    std::set<std::wstring> m_paths;
    std::set<std::string> m_blobs;
};

bool HasQueuedBatch() {
    std::lock_guard<std::mutex> lock(s_batchMutex);
    return !s_batchQueue.empty();
}

// Only the pass itself publishes batches, so the queue can only shrink while it runs.
static QueuedWork SnapshotQueuedWork() {
    QueuedWork q;
    std::lock_guard<std::mutex> lock(s_batchMutex);

    for (size_t b = 0; b < s_batchQueue.size(); b++) {
        const PassBatch& batch = s_batchQueue[b];

        for (size_t j = (b == 0) ? s_frontJobsDone : 0; j < batch.m_jobs.size(); j++) {
            q.m_paths.insert(Text::LowerPath(batch.m_jobs[j].m_archivePath));

            for (const ArchiveWrite& w : batch.m_jobs[j].m_writes) {
                q.m_blobs.insert(w.m_sha256);
            }
        }

        for (const DevReplace& rep : batch.m_devReplaces) {
            q.m_paths.insert(Text::LowerPath(rep.m_target));
        }
    }

    return q;
}

static std::mutex s_eventMutex;
static std::deque<std::function<void()>> s_eventQueue;

static void EnqueueEvent(std::function<void()> fn) {
    std::lock_guard<std::mutex> lock(s_eventMutex);
    s_eventQueue.push_back(std::move(fn));
}

static void EnqueueMount(const std::wstring& path, const std::string& sha, const std::wstring& local, std::optional<MpqFile::NameMap> loaded) {
    std::string p = Text::NarrowAcp(path);

    if (!s_mounted.insert(Text::LowerPath(path) + L"|" + Widen(sha)).second) {
        StreamLog("stream: already mounted %s", p.c_str());
        return;
    }

    MountRequest req;
    req.m_path = p;
    const std::wstring key = Text::LowerPath(local);
    auto it = s_loadedCopy.find(key);

    if (it != s_loadedCopy.end() && Text::LowerPath(it->second) != Text::LowerPath(path)) {
        loaded = MpqFile::Names(it->second);
    }

    if (loaded) {
        MpqFile::DiffNames(*loaded, MpqFile::Names(path), req.m_names);
        req.m_diffed = true;
        StreamLog("stream: queued mount %s, %d name(s) differ from the loaded copy", p.c_str(), static_cast<int32_t>(req.m_names.size()));
    } else {
        StreamLog("stream: queued mount %s", p.c_str());
    }

    s_loadedCopy[key] = path;
    s_passBatch.m_mounts.push_back(std::move(req));
}

static std::optional<MpqFile::NameMap> NamesBeforeReplace(const std::wstring& local, bool isMpq) {
    if (!isMpq || !InstallFiles::MoveReplacesOpenFiles() || FileSize(local) < 0) {
        return std::nullopt;
    }

    return MpqFile::Names(local);
}

static int32_t RefreshUnitModel(WOWGUID guid, void* param) {
    CGObject_C* unit = ClntObjMgrObjectPtr(guid, static_cast<OBJECT_TYPE>(TYPE_UNIT | TYPE_PLAYER), __FILE__, __LINE__);

    if (unit) {
        unit->UpdateDisplayInfo(1);
    }

    return 1;
}

// A mounted archive only changes what gets parsed from here on, so drop the cached models and rebuild what is in the world.
static void RefreshLoadedModels() {
    CM2Scene* scene = World::s_m2Scene;

    if (scene && scene->m_cache) {
        scene->m_cache->ClearSharedHash();
        scene->m_cache->GarbageCollect(1);
    }

    // Glue screens have no world objects, RefreshGlueModels handles them later.
    if (!ClntObjMgrGetActivePlayerObj()) {
        return;
    }

    ClntObjMgrEnumVisibleObjects(RefreshUnitModel, nullptr);
    StreamLog("stream: rebuilt world models after art mount");
}

// Only Lua knows which character a glue screen shows, so it re-creates it after the batch listeners ran.
static void RefreshGlueModels() {
    if (ClntObjMgrGetActivePlayerObj()) {
        return;
    }

    FrameScript_Execute("if StreamingRefreshGlueModels then StreamingRefreshGlueModels() end", "HoTArtRefresh", nullptr);
    StreamLog("stream: asked the glue UI to rebuild its model after art mount");
}

static bool DownloadWhole(const std::string& baseUrl, const ManifestFile& mf, const std::wstring& local, const std::wstring& part, ByteCounter& counter) {
    std::error_code ec;
    fs::create_directories(fs::path(local).parent_path(), ec);
    std::wstring meta = part + L".meta";
    fs::create_directories(fs::path(part).parent_path(), ec);

    if (FileSize(part) < 0 && PathEqual(part, PartPath(mf))) {
        MoveInstallFile((local + L".part").c_str(), part.c_str(), 0);
        MoveInstallFile((local + L".part.meta").c_str(), meta.c_str(), 0);
    }

    // A leftover .part resumes with a Range request only when the sidecar ties it to this same manifest entry.
    std::string expected = std::to_string(mf.m_size) + ":" + mf.m_sha256;
    long long resume = 0;
    long long ps = FileSize(part);

    if (ps > 0 && ps < mf.m_size && ReadSmallFile(meta) == expected) {
        resume = ps;
    } else if (ps >= 0) {
        fs::remove(part, ec);
    }

    WriteSmallFile(meta, expected);

    std::string url = baseUrl;

    if (!url.empty() && url.back() == '/') {
        url.pop_back();
    }

    url += "/" + UrlEncodePath(mf.m_path) + "?v=" + mf.m_sha256;

    std::string got;
    DownloadOptions opt;
    opt.m_resumeFrom = resume;
    opt.m_sha256Out = &got;
    opt.m_throttle = &s_throttle;
    opt.m_cancel = ShuttingDown;
    opt.m_onBytes = [&counter](long long written) {
        counter.Report(written);
    };

    if (!HttpDownloadFile(Widen(url), part, opt)) {
        StreamLog("stream: download failed %s", mf.m_path.c_str());
        return false;
    }

    if (got.empty()) {
        got = Sha256File(part);
    }

    if (_stricmp(got.c_str(), mf.m_sha256.c_str()) != 0) {
        fs::remove(part, ec);
        fs::remove(meta, ec);
        StreamLog("stream: hash mismatch %s", mf.m_path.c_str());
        return false;
    }

    fs::remove(meta, ec);
    return true;
}

struct MountAfter {
    std::wstring m_path;
    std::string m_sha;
    std::optional<MpqFile::NameMap> m_loaded;
};

static std::string ReadStamp(const fs::path& stamp) {
    std::ifstream f(stamp, std::ios::binary);
    std::string s;
    std::getline(f, s);

    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
        s.pop_back();
    }

    return Text::LowerAscii(s);
}

// A package holds one folder, everything in it but its README lands in the install. A lone .app is the payload itself.
static std::vector<fs::path> PackageEntries(const fs::path& unpack) {
    std::error_code ec;
    std::vector<fs::path> top;

    for (const fs::directory_entry& e : fs::directory_iterator(unpack, ec)) {
        top.push_back(e.path());
    }

    const bool wrapped = top.size() == 1 && fs::is_directory(top[0], ec) && Text::LowerAscii(top[0].extension().string()) != ".app";
    const fs::path root = wrapped ? top[0] : unpack;
    std::vector<fs::path> entries;

    for (const fs::directory_entry& e : fs::directory_iterator(root, ec)) {
        if (Text::LowerAscii(e.path().filename().string()) != "readme.txt") {
            entries.push_back(e.path());
        }
    }

    return entries;
}

// Native builds for this OS ship as a tar.gz. It is unpacked to a temp folder and each entry goes through the swap
// chain, so whatever the running game lives in is swapped once it closes. The .installed stamp is the launcher's own,
// whichever of the two unpacked a build the other leaves it alone.
static void UnpackIfPackage(const ManifestFile& mf, const std::wstring& local, bool gate) {
    if (!InstallFiles::IsPackage(mf.m_path, mf.m_platform)) {
        return;
    }

    std::error_code ec;
    const fs::path archive(local);
    const fs::path stamp = archive.wstring() + L".installed";
    const fs::path unpack = Paths::WorkDir() / "unpack" / archive.filename();
    const fs::path stagedStamp = unpack.wstring() + L".installed";
    const std::string want = Text::LowerAscii(mf.m_sha256);

    const bool stampPending = HasPendingMove(stagedStamp.wstring(), stamp.wstring());

    // What a close swap left behind, the README and the emptied wrapper folder.
    if (ReadStamp(stamp) == want) {
        if (!stampPending) {
            fs::remove_all(unpack, ec);
        }

        return;
    }

    if (stampPending && ReadStamp(stagedStamp) == want) {
        return;
    }

    fs::remove_all(unpack, ec);
    fs::create_directories(unpack, ec);

    if (!InstallFiles::Unpack(local, unpack.wstring())) {
        StreamLog("stream: could not unpack %s", mf.m_path.c_str());
        fs::remove_all(unpack, ec);
        return;
    }

    const std::vector<fs::path> entries = PackageEntries(unpack);

    if (entries.empty()) {
        StreamLog("stream: %s holds nothing to install", mf.m_path.c_str());
        fs::remove_all(unpack, ec);
        return;
    }

    {
        std::ofstream f(stagedStamp, std::ios::binary | std::ios::trunc);
        f << want;
    }

    bool staged = false;

    for (const fs::path& entry : entries) {
        const std::wstring dest = (fs::path(LocalPath(mf.m_path)).parent_path() / entry.filename()).wstring();
        const std::string name = entry.filename().string();

        if (!InstallFiles::HoldsRunningExe(dest) && MoveInstallFile(entry.wstring(), dest, InstallFiles::MOVE_REPLACE_EXISTING | InstallFiles::MOVE_WRITE_THROUGH, gate)) {
            StreamLog("stream: installed %s from %s", name.c_str(), mf.m_path.c_str());
            continue;
        }

        RecordPending(entry.wstring(), dest, gate);
        staged = true;
        StreamLog("stream: staged %s from %s (in use), will swap when the game closes", name.c_str(), mf.m_path.c_str());
    }

    if (staged) {
        RecordPending(stagedStamp.wstring(), stamp.wstring(), false);
        return;
    }

    MoveInstallFile(stagedStamp.wstring(), stamp.wstring(), InstallFiles::MOVE_REPLACE_EXISTING | InstallFiles::MOVE_WRITE_THROUGH);
    fs::remove_all(unpack, ec);
}

static std::optional<MountAfter> PlaceDownloaded(const ManifestFile& mf, const ManifestArchive* arc, const std::wstring& local, const std::wstring& part, bool gate) {
    std::error_code ec;
    bool isMpq = IsMpq(mf.m_path);
    bool existed = fs::exists(local, ec);
    std::optional<MountAfter> mount;

    if (!existed) {
        fs::create_directories(fs::path(local).parent_path(), ec);
        fs::rename(part, local, ec);

        if (ec) {
            fs::copy_file(part, local, fs::copy_options::overwrite_existing, ec);
            fs::remove(part, ec);
        }

        // The SHA-256 already matched, so the expected digests can be recorded without reading the file back.
        RememberPlaced(local, mf, arc);
        UnpackIfPackage(mf, local, gate);

        if (isMpq) {
            mount = MountAfter{ local, mf.m_sha256 };
        }

        return mount;
    }

    std::optional<MpqFile::NameMap> replaced = NamesBeforeReplace(local, isMpq);

    // Swap now when unlocked, else stage a hash named copy, mount it and swap later.
    if (MoveInstallFile(part.c_str(), local.c_str(), InstallFiles::MOVE_REPLACE_EXISTING | InstallFiles::MOVE_WRITE_THROUGH | InstallFiles::MOVE_COPY_ALLOWED, gate)) {
        RememberPlaced(local, mf, arc);
        UnpackIfPackage(mf, local, gate);

        if (isMpq) {
            mount = MountAfter{ local, mf.m_sha256, std::move(replaced) };
        }

        SweepStagedSiblings(mf, local, L"");
        return mount;
    }

    std::wstring np = StagedPath(mf, local);
    fs::create_directories(fs::path(np).parent_path(), ec);

    if (!MoveInstallFile(part.c_str(), np.c_str(), InstallFiles::MOVE_REPLACE_EXISTING)) {
        fs::remove(part, ec);
        StreamLog("stream: could not stage %s", mf.m_path.c_str());
        return mount;
    }

    if (isMpq) {
        mount = MountAfter{ np, mf.m_sha256, MpqFile::Names(local) };
    }

    RecordPending(np, local, gate && !isMpq);
    SweepStagedSiblings(mf, local, np);
    StreamLog("stream: staged %s (in use), will swap on next launch", mf.m_path.c_str());
    return mount;
}

static void SwapOrStage(const std::wstring& np, const std::wstring& local, const ManifestFile& mf, const ManifestArchive* arc, bool gate) {
    const bool isMpq = IsMpq(mf.m_path);
    std::optional<MpqFile::NameMap> replaced = NamesBeforeReplace(local, isMpq);

    if (MoveInstallFile(np.c_str(), local.c_str(), InstallFiles::MOVE_REPLACE_EXISTING | InstallFiles::MOVE_WRITE_THROUGH | InstallFiles::MOVE_COPY_ALLOWED, gate)) {
        RememberPlaced(local, mf, arc);
        UnpackIfPackage(mf, local, gate);

        if (isMpq) {
            EnqueueMount(local, mf.m_sha256, local, std::move(replaced));
        }

        SweepStagedSiblings(mf, local, L"");
    } else {
        if (isMpq) {
            EnqueueMount(np, mf.m_sha256, local, MpqFile::Names(local));
        }

        RecordPending(np, local, gate && !isMpq);
        SweepStagedSiblings(mf, local, np);
    }
}

// HD off parks the file as <name>.disabled like the launcher does, false means skip the file this pass.
static bool ReconcileHdFile(const std::wstring& local, bool hdPatch, bool& restored) {
    const std::wstring disabled = local + L".disabled";
    std::error_code ec;

    if (!hdPatch) {
        if (!fs::exists(local, ec)) {
            return false;
        }

        if (MoveInstallFile(local.c_str(), disabled.c_str(), InstallFiles::MOVE_REPLACE_EXISTING | InstallFiles::MOVE_WRITE_THROUGH)) {
            StreamLog("stream: hd off, disabled %s", Text::NarrowAcp(local).c_str());
        } else if (!HasPendingMove(local, disabled)) {
            // Loaded by the client, park it on exit.
            RecordPending(local, disabled, true);
        }

        return false;
    }

    // Turned back on before the queued rename ran, so keep what is already on disk.
    CancelPendingMove(local, disabled);

    if (fs::exists(local, ec) || !fs::exists(disabled, ec)) {
        return true;
    }

    // When it cannot be brought back the caller falls through and downloads it again.
    if (!MoveInstallFile(disabled.c_str(), local.c_str(), InstallFiles::MOVE_REPLACE_EXISTING | InstallFiles::MOVE_WRITE_THROUGH)) {
        return true;
    }

    StreamLog("stream: hd on, restored %s", Text::NarrowAcp(local).c_str());
    restored = true;
    return true;
}

static void RetireSupersededArchives() {
    static const char* const s_retired[] = { "Data/patch-w.mpq", "Data/patch-x.mpq" };
    std::error_code ec;

    for (const char* rel : s_retired) {
        std::wstring local = LocalPath(rel);

        if (!fs::exists(local, ec)) {
            continue;
        }

        std::wstring disabled = local + L".disabled";

        if (MoveInstallFile(local.c_str(), disabled.c_str(), InstallFiles::MOVE_REPLACE_EXISTING | InstallFiles::MOVE_WRITE_THROUGH)) {
            StreamLog("stream: retired %s, patch-5 replaces it", rel);
        } else if (!HasPendingMove(local, disabled)) {
            RecordPending(local, disabled, false);
            StreamLog("stream: %s is in use, retiring it on exit", rel);
        }
    }
}

static fs::path BlobCacheDir() {
    return Paths::BlobsDir();
}

static std::wstring BlobPath(const std::string& sha) {
    return (BlobCacheDir() / Widen(sha)).wstring();
}

static bool ReadBinaryFile(const std::wstring& path, std::string& out) {
    std::ifstream f(fs::path(path), std::ios::binary | std::ios::ate);

    if (!f) {
        return false;
    }

    std::streamsize size = f.tellg();

    if (size < 0) {
        return false;
    }

    out.resize(static_cast<size_t>(size));
    f.seekg(0, std::ios::beg);
    return size == 0 || static_cast<bool>(f.read(out.data(), size));
}

static bool WriteBinaryFileAtomic(const std::wstring& path, const std::string& data) {
    std::wstring tmp = path + L".tmp";

    {
        std::ofstream f(fs::path(tmp), std::ios::trunc | std::ios::binary);

        if (!f || !f.write(data.data(), static_cast<std::streamsize>(data.size()))) {
            return false;
        }
    }

    return MoveInstallFile(tmp.c_str(), path.c_str(), InstallFiles::MOVE_REPLACE_EXISTING | InstallFiles::MOVE_WRITE_THROUGH) != 0;
}

static void MarkPlaced(const std::wstring& absPath) {
    {
        std::lock_guard<std::mutex> lock(s_plannedMutex);
        s_plannedUpdates.erase(Text::LowerPath(absPath));
    }

    s_updateGeneration++;
}

static const ManifestArchive* ArchiveFor(const Manifest& man, const ManifestFile& mf) {
    for (const ManifestArchive& a : man.m_archives) {
        if (_stricmp(a.m_path.c_str(), mf.m_path.c_str()) == 0 && ArchiveManifest::IsContentId(a.m_contentId)) {
            return &a;
        }
    }

    return nullptr;
}

static std::string JoinUrl(const std::string& baseUrl, const std::string& rel) {
    std::string url = baseUrl;

    if (!url.empty() && url.back() == '/') {
        url.pop_back();
    }

    return url + "/" + rel;
}

static std::mutex s_failureMutex;
// Consecutive in-place failures per archive.
static std::map<std::wstring, int32_t> s_archiveFailures;
static std::map<std::wstring, std::string> s_inPlaceApplied;
static constexpr int32_t s_inPlaceGiveUp = 3;

static int32_t InPlaceFailures(const std::wstring& path) {
    std::lock_guard<std::mutex> lock(s_failureMutex);
    auto it = s_archiveFailures.find(Text::LowerPath(path));
    return it == s_archiveFailures.end() ? 0 : it->second;
}

static void NoteInPlaceResult(const std::wstring& path, bool ok) {
    std::lock_guard<std::mutex> lock(s_failureMutex);

    if (ok) {
        s_archiveFailures.erase(Text::LowerPath(path));
    } else {
        s_archiveFailures[Text::LowerPath(path)]++;
    }
}

static void ExpectInPlace(const std::wstring& path, const std::string& contentId) {
    std::lock_guard<std::mutex> lock(s_failureMutex);
    s_inPlaceApplied[Text::LowerPath(path)] = contentId;
}

static void SettleInPlace(const std::wstring& path, const std::string& localId, const std::string& relPath) {
    std::string expected;

    {
        std::lock_guard<std::mutex> lock(s_failureMutex);
        auto it = s_inPlaceApplied.find(Text::LowerPath(path));

        if (it == s_inPlaceApplied.end()) {
            return;
        }

        expected = std::move(it->second);
        s_inPlaceApplied.erase(it);
    }

    const bool ok = (expected == localId);

    if (!ok) {
        StreamLog("stream: %s was patched in place but reads back as %.12s, not %.12s", relPath.c_str(), localId.c_str(), expected.c_str());
    }

    NoteInPlaceResult(path, ok);
}

static void ForgetInPlace(const std::wstring& path) {
    std::lock_guard<std::mutex> lock(s_failureMutex);
    s_inPlaceApplied.erase(Text::LowerPath(path));
    s_archiveFailures.erase(Text::LowerPath(path));
}

enum class ArchivePlan {
    Current,
    InPlace,
    WholeFile,
    Skip,
};

// The whole file path is only taken for reasons that will not go away on their own.
static constexpr long long s_bloatFloor = 64LL << 20;

static ArchivePlan PlanArchive(const std::string& storeUrl, const ManifestFile& mf, const ManifestArchive& arc, const std::wstring& local, ArchivePatchJob& job) {
    if (!mf.m_quick.empty() && FileSize(local) == mf.m_size && LocalMatches(local, mf.m_quick)) {
        LocalDigests::Remember(local, LocalDigests::Kind::ContentId, arc.m_contentId);
        ForgetInPlace(local);
        return ArchivePlan::Current;
    }

    std::string localId;

    if (!LocalDigests::Get(local, LocalDigests::Kind::ContentId, localId)) {
        StreamLog("stream: %s unreadable, retrying next pass", mf.m_path.c_str());
        return ArchivePlan::Skip;
    }

    SettleInPlace(local, localId, mf.m_path);

    if (localId.empty()) {
        StreamLog("stream: %s has no (hotmanifest), whole-file update", mf.m_path.c_str());
        return ArchivePlan::WholeFile;
    }

    if (localId == arc.m_contentId) {
        return ArchivePlan::Current;
    }

    if (InPlaceFailures(local) >= s_inPlaceGiveUp) {
        StreamLog("stream: %s failed in place %d times, whole-file update", mf.m_path.c_str(), s_inPlaceGiveUp);
        return ArchivePlan::WholeFile;
    }

    std::string localBytes;
    std::string err;
    bool unreadable = false;

    if (!MpqFile::ReadFile(local, ArchiveManifest::s_fileName, localBytes, &err, &unreadable)) {
        if (unreadable) {
            StreamLog("stream: %s unreadable (%s), retrying next pass", mf.m_path.c_str(), err.c_str());
            return ArchivePlan::Skip;
        }

        StreamLog("stream: %s manifest unreadable (%s), whole-file update", mf.m_path.c_str(), err.c_str());
        return ArchivePlan::WholeFile;
    }

    if (ArchiveManifest::ContentIdOf(localBytes) == arc.m_contentId) {
        LocalDigests::Remember(local, LocalDigests::Kind::ContentId, arc.m_contentId);
        return ArchivePlan::Current;
    }

    std::vector<ArchiveEntry> localEntries;

    if (!ArchiveManifest::Parse(localBytes, localEntries, &err)) {
        StreamLog("stream: %s manifest corrupt (%s), whole-file update", mf.m_path.c_str(), err.c_str());
        return ArchivePlan::WholeFile;
    }

    std::string targetBytes;
    std::wstring indexUrl = Widen(JoinUrl(storeUrl, BlobContainer::RelativeIndexPath(arc.m_contentId)));

    if (!HttpGetString(indexUrl, targetBytes)) {
        StreamLog("stream: %s index fetch failed, retrying next pass", mf.m_path.c_str());
        return ArchivePlan::Skip;
    }

    if (ArchiveManifest::ContentIdOf(targetBytes) != arc.m_contentId) {
        StreamLog("stream: %s index does not hash to its contentId, retrying next pass", mf.m_path.c_str());
        return ArchivePlan::Skip;
    }

    std::vector<ArchiveEntry> targetEntries;

    if (!ArchiveManifest::Parse(targetBytes, targetEntries, &err)) {
        StreamLog("stream: %s index corrupt (%s), retrying next pass", mf.m_path.c_str(), err.c_str());
        return ArchivePlan::Skip;
    }

    ArchiveDiff diff = ArchiveManifest::Diff(localEntries, targetEntries);

    if (!diff.m_removed.empty()) {
        StreamLog("stream: %s drops %d file(s), whole-file update", mf.m_path.c_str(), static_cast<int32_t>(diff.m_removed.size()));
        return ArchivePlan::WholeFile;
    }

    long long targetRaw = 0;

    for (const ArchiveEntry& e : targetEntries) {
        targetRaw += e.m_size;
    }

    const long long onDisk = FileSize(local);
    const long long growth = targetRaw > 0 ? static_cast<long long>(static_cast<double>(diff.m_changedBytes) * static_cast<double>(mf.m_size) / static_cast<double>(targetRaw)) : diff.m_changedBytes;
    const long long allowed = mf.m_size + std::max(s_bloatFloor, mf.m_size / 4);

    if (onDisk + growth > allowed) {
        StreamLog("stream: %s would grow to %lld MB against %lld MB published, whole-file update to compact", mf.m_path.c_str(), (onDisk + growth) >> 20, mf.m_size >> 20);
        return ArchivePlan::WholeFile;
    }

    job = ArchivePatchJob();
    job.m_archivePath = local;
    job.m_relPath = mf.m_path;
    job.m_targetManifest = std::move(targetBytes);
    job.m_contentId = arc.m_contentId;

    for (ArchiveEntry& e : diff.m_changed) {
        ArchiveWrite w;
        w.m_name = std::move(e.m_name);
        w.m_size = e.m_size;
        w.m_sha256 = e.m_sha256;
        w.m_blobPath = BlobPath(w.m_sha256);
        job.m_writes.push_back(std::move(w));
    }

    StreamLog("stream: %s -> %.12s in place, %d file(s), %lld bytes", mf.m_path.c_str(), arc.m_contentId.c_str(), static_cast<int32_t>(job.m_writes.size()), diff.m_changedBytes);
    return ArchivePlan::InPlace;
}

// Leaves the verified raw bytes of one file at blobs/<sha>, downloading unless a valid copy is already there.
static bool FetchBlob(const std::string& storeUrl, const ArchiveWrite& w, ByteCounter& counter) {
    if (FileSize(w.m_blobPath) == w.m_size && Sha256File(w.m_blobPath) == w.m_sha256) {
        return true;
    }

    std::error_code ec;
    fs::create_directories(BlobCacheDir(), ec);
    std::wstring part = w.m_blobPath + L".part";
    fs::remove(part, ec);

    DownloadOptions opt;
    opt.m_throttle = &s_throttle;
    opt.m_cancel = ShuttingDown;
    opt.m_onBytes = [&counter](long long written) {
        counter.Report(written);
    };

    std::wstring url = Widen(JoinUrl(storeUrl, BlobContainer::RelativeBlobPath(w.m_sha256)));

    if (!HttpDownloadFile(url, part, opt)) {
        fs::remove(part, ec);
        StreamLog("stream: blob download failed %s (%.12s)", w.m_name.c_str(), w.m_sha256.c_str());
        return false;
    }

    std::string raw;
    std::string err;
    bool ok = false;

    // Frees the packed copy before the raw bytes are hashed and written, so a worker never holds both for long.
    {
        std::string container;
        ok = ReadBinaryFile(part, container) && BlobContainer::Unpack(container, raw, &err);
    }

    fs::remove(part, ec);

    if (!ok) {
        StreamLog("stream: blob unpack failed %s: %s", w.m_name.c_str(), err.c_str());
        return false;
    }

    if (static_cast<long long>(raw.size()) != w.m_size || Sha256Hex(raw.data(), raw.size()) != w.m_sha256) {
        StreamLog("stream: blob hash mismatch %s", w.m_name.c_str());
        return false;
    }

    if (!WriteBinaryFileAtomic(w.m_blobPath, raw)) {
        StreamLog("stream: cannot write blob cache %s", w.m_name.c_str());
        return false;
    }

    return true;
}

// Blobs left behind by a pass that never got applied, whatever the current plan does not want is dead weight.
static void SweepBlobCache(const std::set<std::string>& wanted) {
    std::error_code ec;

    for (const fs::directory_entry& e : fs::directory_iterator(BlobCacheDir(), ec)) {
        if (!e.is_regular_file(ec)) {
            continue;
        }

        std::string name = Text::NarrowAcp(e.path().filename().wstring());

        if (wanted.find(name) == wanted.end()) {
            fs::remove(e.path(), ec);
        }
    }
}

struct RefreshResult {
    bool m_spellDataChanged = false;
    bool m_achievementDataChanged = false;
    bool m_visualKitDataChanged = false;
    bool m_soundDataChanged = false;
    bool m_gameInterfaceFiles = false;
    bool m_glueInterfaceFiles = false;
    bool m_artFiles = false;
};

static bool EqualNoCase(const char* a, const char* b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }

    return true;
}

static bool StartsWith(const std::string& s, const char* prefix) {
    return s.compare(0, std::strlen(prefix), prefix) == 0;
}

static void FlagInterfaceName(const std::string& name, RefreshResult& result) {
    std::string n = Text::LowerAscii(name);
    std::replace(n.begin(), n.end(), '/', '\\');
    static const char s_root[] = "interface\\";

    if (!StartsWith(n, s_root)) {
        return;
    }

    const std::string rest = n.substr(sizeof(s_root) - 1);
    const bool glueOnly = StartsWith(rest, "gluexml\\") || StartsWith(rest, "glues\\");
    const bool glueShared = StartsWith(rest, "sharedxml\\") || rest.find('\\') == std::string::npos;

    if (!glueOnly) {
        result.m_gameInterfaceFiles = true;
    }

    if (glueOnly || glueShared) {
        result.m_glueInterfaceFiles = true;
    }
}

// Flags interface and world art names, and reloads a DBFilesClient table so whichever archive now wins lands in memory.
static void RefreshName(const std::string& name, RefreshResult& result) {
    static const char s_prefix[] = "dbfilesclient\\";
    static const char s_ext[] = ".dbc";
    static const char s_interface[] = "interface";
    static const char* const s_artExts[] = { ".m2", ".mdx", ".skin", ".blp", ".anim" };
    const size_t prefLen = sizeof(s_prefix) - 1;
    const size_t extLen = sizeof(s_ext) - 1;
    const size_t ifaceLen = sizeof(s_interface) - 1;
    const char* p = name.data();
    const size_t len = name.size();

    FlagInterfaceName(name, result);

    // UI art rides on the reload prompt, so only world art counts here.
    if (!result.m_artFiles && !(len >= ifaceLen && EqualNoCase(p, s_interface, ifaceLen))) {
        for (const char* ext : s_artExts) {
            size_t el = std::strlen(ext);

            if (len > el && EqualNoCase(p + len - el, ext, el)) {
                result.m_artFiles = true;
                break;
            }
        }
    }

    if (len <= prefLen + extLen || !EqualNoCase(p, s_prefix, prefLen) || !EqualNoCase(p + len - extLen, s_ext, extLen)) {
        return;
    }

    size_t stemEnd = len - extLen;
    size_t stemStart = stemEnd;

    while (stemStart > 0 && p[stemStart - 1] != '\\' && p[stemStart - 1] != '/') {
        stemStart--;
    }

    const char* stem = p + stemStart;
    size_t stemLen = stemEnd - stemStart;

    if (stemLen >= 5 && EqualNoCase(stem, "spell", 5)) {
        result.m_spellDataChanged = true;
    }

    // Achievement, Achievement_Category and Achievement_Criteria all feed the index.
    if (stemLen >= 11 && EqualNoCase(stem, "achievement", 11)) {
        result.m_achievementDataChanged = true;
    }

    if (stemLen >= 14 && EqualNoCase(stem, "spellvisualkit", 14)) {
        result.m_visualKitDataChanged = true;
    }

    // SoundEntries and SoundEntriesAdvanced both feed the sound kit lookup.
    if (stemLen >= 12 && EqualNoCase(stem, "soundentries", 12)) {
        result.m_soundDataChanged = true;
    }

    if (DB::ReloadTable(name.c_str())) {
        StreamLog("dbc: reloaded %s from streamed mpq", name.c_str());
    } else {
        StreamLog("dbc: %s not reloaded", name.c_str());
    }
}

static bool ReadArchiveFile(SArchive* archive, const char* name, std::string& out) {
    void* data = nullptr;
    uint32_t size = 0;

    if (!SFile::ReadFile(archive, name, &data, &size, 0, 0, nullptr) || !data) {
        return false;
    }

    bool ok = size != 0 && size != 0xFFFFFFFFu;

    if (ok) {
        out.assign(static_cast<const char*>(data), size);
    }

    SFile::Unload(data);
    return ok;
}

static void SplitLines(const std::string& text, std::vector<std::string>& out) {
    const char* p = text.data();
    const char* end = p + text.size();

    while (p < end) {
        const char* nl = p;

        while (nl < end && *nl != '\r' && *nl != '\n') {
            nl++;
        }

        if (nl > p) {
            out.emplace_back(p, nl);
        }

        p = nl;

        while (p < end && (*p == '\r' || *p == '\n')) {
            p++;
        }
    }
}

// Every name a mounted archive holds, from its (hotmanifest) or failing that its (listfile).
static void CollectArchiveNames(SArchive* archive, std::vector<std::string>& out) {
    std::string bytes;

    if (ReadArchiveFile(archive, ArchiveManifest::s_fileName, bytes)) {
        std::vector<ArchiveEntry> entries;

        if (ArchiveManifest::Parse(bytes, entries)) {
            for (ArchiveEntry& e : entries) {
                out.push_back(std::move(e.m_name));
            }

            return;
        }
    }

    if (ReadArchiveFile(archive, "(listfile)", bytes)) {
        SplitLines(bytes, out);
    }
}

struct BatchProgress {
    size_t m_nextJob = 0;
    size_t m_nextReplace = 0;
    size_t m_nextMount = 0;
    std::set<std::string> m_seen;
    std::vector<std::string> m_names;
    bool m_anyApplied = false;
    int32_t m_busyTries = 0;
    unsigned long long m_retryAtMs = 0;
    unsigned long long m_jobStartMs = 0;
    int32_t m_jobFrames = 0;
};

// Main thread only.
static BatchProgress s_batchProgress;
static ArchivePatcher::Session s_patchSession;
// Per frame write budget of an in-place job, one file always goes in even when it alone takes longer.
static constexpr unsigned long long s_patchBudgetMs = 8;

bool IsPatchingArchive() {
    return s_patchSession.IsOpen();
}

// The archive half written stays valid, the next pass sees the old (hotmanifest) and diffs it again.
static void AbandonPatchJob() {
    if (s_patchSession.IsOpen()) {
        StreamLog("stream: game closing with an in-place job open, leaving it for the next launch");
        s_patchSession.Abandon();
    }
}

static bool s_achievementRebuildPending = false;

static void AddRefreshName(BatchProgress& bp, const std::string& name) {
    if (bp.m_seen.insert(Text::LowerAscii(name)).second) {
        bp.m_names.push_back(name);
    }
}

// The one refresh a batch gets, every changed name is re-read through the client's normal lookup.
static void FinishBatch(BatchProgress& bp) {
    if (!bp.m_anyApplied) {
        return;
    }

    SFile::RebuildHash();

    RefreshResult r;

    for (const std::string& name : bp.m_names) {
        RefreshName(name, r);
    }

    if (r.m_spellDataChanged && ClntObjMgrGetActivePlayerObj()) {
        EnqueueEvent([] {
            CGSpellBook::UpdateSpells(0, 0, 0);
        });
    }

    // Streamed achievement rows land in the tables but not in CGAchievementInfo's index.
    if (r.m_achievementDataChanged) {
        s_achievementRebuildPending = true;
    }

    // The kit attachment lookup is built once at startup, before the first channel switch.
    if (r.m_visualKitDataChanged) {
        SpellVisualsInitializeModelAttachLookup();
    }

    // The sound kit lookup is built once at startup too, followed by its sound groups; old entries stay, playing sounds point at them.
    if (r.m_soundDataChanged) {
        SI2::InitSoundKitLookup();
        SI2::CreateSoundGroups();
    }

    if (r.m_gameInterfaceFiles && ClntObjMgrGetActivePlayerObj()) {
        s_gameUiRefreshNeeded = true;
        StreamLog("stream: game UI files changed, a reload is pending");
    }

    if (r.m_glueInterfaceFiles) {
        s_glueUiRefreshNeeded = true;
        StreamLog("stream: glue UI files changed, a glue reload is pending");
    }

    if (r.m_artFiles) {
        // Cached "no HD version" answers taken while the art was still downloading are wrong now.
        for (StreamListener listener : s_artListeners) {
            listener();
        }

        RefreshLoadedModels();
    }

    for (StreamListener listener : s_batchListeners) {
        listener();
    }

    if (r.m_artFiles) {
        RefreshGlueModels();
    }

    StreamLog("stream: batch applied, refreshed %d name(s)", static_cast<int32_t>(bp.m_names.size()));
}

static bool IsDevPath(const std::wstring& path) {
    const std::wstring root = ArchiveRegistry::KeyFor(Channels::DevRoot().wstring()) + L"\\";
    const std::wstring key = ArchiveRegistry::KeyFor(path);
    return key.size() > root.size() && key.compare(0, root.size(), root) == 0;
}

static bool ApplyDevReplace(const DevReplace& rep, BatchProgress& bp) {
    std::string error;
    const std::wstring part = rep.m_part;
    const std::wstring target = rep.m_target;
    ArchiveMount mount;
    std::vector<std::string> names;
    const bool wasMounted = ArchiveRegistry::Find(target, mount);

    if (wasMounted && !rep.m_diffed) {
        CollectArchiveNames(mount.m_archive, names);
    }

    bool ok = ArchiveRegistry::ReopenAround(target, [&part, &target] {
        return MoveInstallFile(part.c_str(), target.c_str(), InstallFiles::MOVE_REPLACE_EXISTING | InstallFiles::MOVE_WRITE_THROUGH | InstallFiles::MOVE_COPY_ALLOWED);
    }, &error);

    StreamLog("stream: dev copy %s replaced %s%s%s", rep.m_relPath.c_str(), ok ? "OK" : "FAILED", error.empty() ? "" : ", ", error.c_str());

    if (!ok) {
        std::error_code ec;
        fs::remove(part, ec);
        return false;
    }

    LocalDigests::Remember(target, LocalDigests::Kind::Sha256, rep.m_sha256);
    LocalDigests::Remember(target, LocalDigests::Kind::Quick, rep.m_quick);

    if (!rep.m_contentId.empty()) {
        LocalDigests::Remember(target, LocalDigests::Kind::ContentId, rep.m_contentId);
    }

    MarkPlaced(target);

    if (ArchiveRegistry::Find(target, mount)) {
        if (wasMounted && rep.m_diffed) {
            names = rep.m_names;
        } else {
            CollectArchiveNames(mount.m_archive, names);
        }

        bp.m_anyApplied = true;
    }

    for (const std::string& n : names) {
        AddRefreshName(bp, n);
    }

    return true;
}

// A dev and a release copy of one archive often share a blob, so it stays until no queued job wants it.
static void ReleaseBlobs(const ArchivePatchJob& done) {
    // A running pass may already have counted on these blobs, its successor's sweep removes them instead.
    if (s_running.load()) {
        return;
    }

    std::set<std::string> wanted;

    {
        std::lock_guard<std::mutex> lock(s_batchMutex);

        for (size_t b = 0; b < s_batchQueue.size(); b++) {
            const PassBatch& batch = s_batchQueue[b];

            for (size_t j = (b == 0) ? s_frontJobsDone : 0; j < batch.m_jobs.size(); j++) {
                if (&batch.m_jobs[j] == &done) {
                    continue;
                }

                for (const ArchiveWrite& w : batch.m_jobs[j].m_writes) {
                    wanted.insert(w.m_sha256);
                }
            }
        }
    }

    for (const ArchiveWrite& w : done.m_writes) {
        if (wanted.find(w.m_sha256) == wanted.end()) {
            Platform::RemoveFile(w.m_blobPath);
        }
    }
}

// One item of the front batch per frame, then a single refresh once it is drained.
static void ProcessBatch() {
    PassBatch* batch = nullptr;

    {
        std::lock_guard<std::mutex> lock(s_batchMutex);

        if (s_batchQueue.empty()) {
            return;
        }

        batch = &s_batchQueue.front();
    }

    BatchProgress& bp = s_batchProgress;

    if (bp.m_nextJob < batch->m_jobs.size()) {
        constexpr int32_t kBusyRetries = 10;
        constexpr unsigned long long kBusyRetryMs = 3000;
        const ArchivePatchJob& job = batch->m_jobs[bp.m_nextJob];
        ArchivePatchResult r;

        if (!s_patchSession.IsOpen()) {
            if (Platform::MonotonicMs() < bp.m_retryAtMs) {
                return;
            }

            bp.m_jobStartMs = Platform::MonotonicMs();
            bp.m_jobFrames = 0;

            if (!s_patchSession.Open(job)) {
                r = s_patchSession.Close();

                if (r.m_busy && ++bp.m_busyTries < kBusyRetries) {
                    StreamLog("stream: in-place %s busy, %s, retry %d/%d in %llu s", job.m_relPath.c_str(), r.m_error.c_str(), bp.m_busyTries, kBusyRetries - 1, kBusyRetryMs / 1000);
                    bp.m_retryAtMs = Platform::MonotonicMs() + kBusyRetryMs;
                    return;
                }
            }
        }

        if (s_patchSession.IsOpen()) {
            bp.m_jobFrames++;

            if (!s_patchSession.Step(s_patchBudgetMs)) {
                return;
            }

            r = s_patchSession.Close();
        }

        bp.m_busyTries = 0;
        bp.m_retryAtMs = 0;
        ++bp.m_nextJob;
        StreamLog("stream: in-place %s %s: %d/%d file(s) written in %llu ms over %d frame(s)%s%s", job.m_relPath.c_str(), r.m_ok ? "OK" : "FAILED", static_cast<int32_t>(r.m_writtenNames.size()), static_cast<int32_t>(job.m_writes.size()), static_cast<unsigned long long>(Platform::MonotonicMs() - bp.m_jobStartMs), bp.m_jobFrames, r.m_error.empty() ? "" : ", ", r.m_error.c_str());

        if (r.m_mounted) {
            for (const std::string& n : r.m_writtenNames) {
                AddRefreshName(bp, n);
            }

            if (!r.m_writtenNames.empty()) {
                bp.m_anyApplied = true;
            }
        }

        if (r.m_ok) {
            ExpectInPlace(job.m_archivePath, job.m_contentId);
            ReleaseBlobs(job);
        } else {
            NoteInPlaceResult(job.m_archivePath, false);
        }

        MarkPlaced(job.m_archivePath);

        if (IsDevPath(job.m_archivePath)) {
            if (!r.m_ok) {
                Channels::NoteDevFailed();
            }

            Channels::NoteDevQueued(-1);
        }

        std::lock_guard<std::mutex> lock(s_batchMutex);
        s_frontJobsDone = bp.m_nextJob;
        return;
    }

    if (bp.m_nextReplace < batch->m_devReplaces.size()) {
        const DevReplace& rep = batch->m_devReplaces[bp.m_nextReplace++];
        if (!ApplyDevReplace(rep, bp)) {
            Channels::NoteDevFailed();
        }

        Channels::NoteDevQueued(-1);
        return;
    }

    if (bp.m_nextMount < batch->m_mounts.size()) {
        const MountRequest& req = batch->m_mounts[bp.m_nextMount++];

        if (Channels::DeferMount(req.m_path)) {
            StreamLog("stream: deferred mount of %s until release data is mounted again", req.m_path.c_str());
            return;
        }

        int32_t priority = s_nextMountPriority.fetch_add(1);
        SArchive* archive = nullptr;
        bool ok = SFile::OpenArchive(req.m_path.c_str(), priority, s_mountFlags, &archive) != 0 && archive;
        StreamLog("stream: mount %s (prio %d) -> %s", ok ? "OK" : "FAILED", priority, req.m_path.c_str());

        if (ok) {
            s_ownedMounts.push_back(archive);
            std::vector<std::string> names;

            if (req.m_diffed) {
                names = req.m_names;
            } else {
                CollectArchiveNames(archive, names);
            }

            for (const std::string& n : names) {
                AddRefreshName(bp, n);
            }

            bp.m_anyApplied = true;
        }

        return;
    }

    FinishBatch(bp);
    Channels::OnBatchFinished();
    bp = BatchProgress();
    std::lock_guard<std::mutex> lock(s_batchMutex);
    s_frontJobsDone = 0;
    s_batchQueue.pop_front();
}

struct ActiveScope {
    ~ActiveScope() {
        s_active = false;
        std::lock_guard<std::mutex> lock(s_statusMutex);
        s_currentFile.clear();
    }
};

struct FirstPassScope {
    ~FirstPassScope() {
        s_firstPassDone = true;
    }
};

struct BatchScope {
    ~BatchScope() {
        PublishBatch();
    }
};

struct PlannedItem {
    const ManifestFile* m_file = nullptr;
    const ManifestArchive* m_arc = nullptr;
    bool m_inPlace = false;
    ArchivePatchJob m_job;
    std::wstring m_local;
    std::wstring m_part;
    std::string m_baseUrl;
    std::string m_storeUrl;
    bool m_dev = false;
    bool m_gate = true;
    size_t m_remaining = 0;
    bool m_failed = false;
};

struct DownloadWork {
    bool m_blob = false;
    size_t m_item = 0;
    ArchiveWrite m_write;
    std::string m_storeUrl;
    std::vector<size_t> m_refs;
    long long m_size = 0;
    std::string m_label;
};

struct WorkPool {
    std::atomic<size_t> m_next{ 0 };
    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::deque<std::pair<size_t, bool>> m_done;
};

struct LayoutScope {
    bool m_wanted = false;
    bool m_fetched = false;
    bool m_incomplete = false;
    std::vector<Channels::LayoutEntry> m_layout;

    ~LayoutScope() {
        if (this->m_fetched) {
            Channels::PublishLayout(std::move(this->m_layout), !this->m_incomplete);
        }
    }
};

static bool FetchManifest(const std::wstring& manifestUrl, const char* channel, Manifest& man) {
    // Busts the CDN cache so the newest manifest is read, the signature covers the body and not the URL.
    std::wstring stamp = std::to_wstring(static_cast<long long>(std::time(nullptr)));
    std::wstring manifestReq = AppendQuery(manifestUrl, L"t", stamp);

    std::string json;

    if (!HttpGetString(manifestReq, json)) {
        StreamLog("stream: %s manifest fetch failed", channel);
        return false;
    }

    // Checked before parsing, so a deploy landing between the two fetches fails closed until the next pass.
    std::wstring sigReq = AppendQuery(manifestUrl + Widen(s_signatureSuffix), L"t", stamp);

    std::string signature;

    if (!HttpGetString(sigReq, signature)) {
        StreamLog("stream: %s manifest signature fetch failed", channel);
        return false;
    }

    if (!VerifyManifestSignature(json, signature)) {
        StreamLog("stream: %s manifest signature REJECTED, ignoring this manifest", channel);
        return false;
    }

    if (!ParseManifest(json, man)) {
        StreamLog("stream: %s manifest parse failed", channel);
        return false;
    }

    if (Text::LowerAscii(man.m_channel) != channel) {
        StreamLog("stream: %s manifest names channel \"%s\", REJECTED", channel, man.m_channel.c_str());
        return false;
    }

    return true;
}

static const ManifestFile* FindManifestFile(const Manifest& man, const std::string& path) {
    for (const ManifestFile& mf : man.m_files) {
        if (_stricmp(mf.m_path.c_str(), path.c_str()) == 0) {
            return &mf;
        }
    }

    return nullptr;
}

// A test client is a side build with its own copy of the data: it keeps the data current and never replaces its own binaries
static bool HarnessSkips(const ManifestFile& mf) {
    if (!TestHarness::Active()) {
        return false;
    }

    return _strnicmp(mf.m_path.c_str(), "Data/", 5) != 0 && _strnicmp(mf.m_path.c_str(), "Data\\", 5) != 0 &&
           _strnicmp(mf.m_path.c_str(), "Interface/", 10) != 0 && _strnicmp(mf.m_path.c_str(), "Interface\\", 10) != 0;
}

static bool TakesFile(const ManifestFile& mf) {
    if (mf.m_legacy && !LauncherSettings::LegacyClient()) {
        return false;
    }

    if (HarnessSkips(mf)) {
        return false;
    }

    return !InstallFiles::IsForeignBinary(mf.m_path) && (mf.m_platform.empty() || mf.m_platform == InstallFiles::ManifestPlatform());
}

static bool SeedDevCopy(const std::wstring& release, const std::wstring& dev, const std::string& relPath) {
    std::error_code ec;

    if (FileSize(release) <= 0) {
        return false;
    }

    fs::create_directories(fs::path(dev).parent_path(), ec);
    std::wstring seed = dev + L".seed";
    fs::copy_file(release, seed, fs::copy_options::overwrite_existing, ec);

    if (ec) {
        StreamLog("stream: cannot seed dev copy of %s: %s", relPath.c_str(), ec.message().c_str());
        fs::remove(seed, ec);
        return false;
    }

    if (!MoveInstallFile(seed.c_str(), dev.c_str(), InstallFiles::MOVE_REPLACE_EXISTING | InstallFiles::MOVE_WRITE_THROUGH)) {
        fs::remove(seed, ec);
        return false;
    }

    StreamLog("stream: seeded dev copy of %s from release", relPath.c_str());
    return true;
}

static void SweepDevCopies(const std::set<std::wstring>& keep) {
    std::error_code ec;
    std::vector<fs::path> stale;

    for (const fs::directory_entry& e : fs::recursive_directory_iterator(Channels::DevRoot(), ec)) {
        if (!e.is_regular_file(ec)) {
            continue;
        }

        const std::wstring key = ArchiveRegistry::KeyFor(e.path().wstring());
        ArchiveMount mount;

        if (keep.find(key) == keep.end() && !ArchiveRegistry::Find(e.path().wstring(), mount)) {
            stale.push_back(e.path());
        }
    }

    for (const fs::path& p : stale) {
        if (fs::remove(p, ec)) {
            StreamLog("stream: removed dev copy %s, release has the same contents", Text::NarrowAcp(p.wstring()).c_str());
        }
    }
}

static bool PlaceDevCopy(PlannedItem& item) {
    const ManifestFile& mf = *item.m_file;
    ArchiveMount mount;

    if (ArchiveRegistry::Find(item.m_local, mount)) {
        DevReplace rep;
        rep.m_part = item.m_part;
        rep.m_target = item.m_local;
        rep.m_relPath = mf.m_path;
        rep.m_sha256 = mf.m_sha256;
        rep.m_quick = mf.m_quick;
        rep.m_contentId = item.m_arc ? item.m_arc->m_contentId : "";
        MpqFile::DiffNames(MpqFile::Names(Text::WidenAcp(mount.m_openName)), MpqFile::Names(item.m_part), rep.m_names);
        rep.m_diffed = true;
        StreamLog("stream: dev copy %s queued, %d name(s) differ from the loaded copy", mf.m_path.c_str(), static_cast<int32_t>(rep.m_names.size()));
        s_passBatch.m_devReplaces.push_back(std::move(rep));
        Channels::NoteDevQueued(1);
        return true;
    }

    std::error_code ec;
    fs::create_directories(fs::path(item.m_local).parent_path(), ec);

    if (!MoveInstallFile(item.m_part.c_str(), item.m_local.c_str(), InstallFiles::MOVE_REPLACE_EXISTING | InstallFiles::MOVE_WRITE_THROUGH | InstallFiles::MOVE_COPY_ALLOWED)) {
        fs::remove(item.m_part, ec);
        StreamLog("stream: could not place dev copy %s", mf.m_path.c_str());
        return false;
    }

    RememberPlaced(item.m_local, mf, item.m_arc);
    return true;
}

static bool FollowerDevCopyCurrent(const std::wstring& dev, const ManifestFile& mf, const ManifestArchive* arc) {
    if (FileSize(dev) < 0) {
        return false;
    }

    if (!arc) {
        return FileSize(dev) == mf.m_size && LocalMatches(dev, ExpectedDigest(mf));
    }

    // Cached by size and write time, so a follower polling every pass does not reread each archive's tables.
    std::string localId;
    return LocalDigests::Get(dev, LocalDigests::Kind::ContentId, localId) && localId == arc->m_contentId;
}

// Another instance holds the patch lock and keeps the dev copies current, so this one only reads them.
static void PublishFollowerLayout() {
    if (!Channels::WantsDev()) {
        return;
    }

    LauncherConfig cfg;
    LoadLauncherConfig(s_installDir, cfg);
    Manifest man;

    if (!FetchManifest(cfg.m_manifestUrl, Channels::s_release, man)) {
        return;
    }

    LayoutScope layoutScope;
    Manifest devMan;
    layoutScope.m_fetched = FetchManifest(Channels::DevManifestUrl(cfg.m_manifestUrl), Channels::s_dev, devMan);

    if (!layoutScope.m_fetched) {
        return;
    }

    const bool hdPatch = LauncherSettings::HdPatch();
    int32_t current = 0;
    int32_t stale = 0;

    for (const ManifestFile& mf : devMan.m_files) {
        if (!IsMpq(mf.m_path) || !TakesFile(mf) || (mf.m_hd && !hdPatch)) {
            continue;
        }

        const ManifestFile* rel = FindManifestFile(man, mf.m_path);
        const ManifestArchive* devArc = ArchiveFor(devMan, mf);
        const ManifestArchive* relArc = rel ? ArchiveFor(man, *rel) : nullptr;
        const bool same = rel && ((devArc && relArc && devArc->m_contentId == relArc->m_contentId) || _stricmp(rel->m_sha256.c_str(), mf.m_sha256.c_str()) == 0);

        Channels::LayoutEntry entry;
        entry.m_relPath = mf.m_path;
        entry.m_inRelease = rel != nullptr;
        entry.m_inDev = true;
        entry.m_differs = !same;
        entry.m_releasePath = TargetPath(rel ? *rel : mf);
        entry.m_devPath = Channels::DevPath(mf.m_path);

        if (!same) {
            if (FollowerDevCopyCurrent(entry.m_devPath, mf, devArc)) {
                current++;
            } else {
                stale++;
                layoutScope.m_incomplete = true;
            }
        }

        layoutScope.m_layout.push_back(entry);
    }

    for (const ManifestFile& rf : man.m_files) {
        if (!IsMpq(rf.m_path) || !TakesFile(rf) || (rf.m_hd && !hdPatch) || FindManifestFile(devMan, rf.m_path)) {
            continue;
        }

        Channels::LayoutEntry entry;
        entry.m_relPath = rf.m_path;
        entry.m_inRelease = true;
        entry.m_differs = true;
        entry.m_releasePath = TargetPath(rf);
        entry.m_devPath = Channels::DevPath(rf.m_path);
        layoutScope.m_layout.push_back(entry);
    }

    StreamLog("stream: read the dev copies another instance keeps, %d current, %d not yet", current, stale);
}

static void Run() {
    // Login stays gated until it is known what needs patching.
    FirstPassScope firstPassScope;

    if (ShuttingDown()) {
        return;
    }

    s_installDir = Paths::GameDir().wstring();

    if (!InstallFiles::AcquirePatchLock(s_installDir)) {
        StreamLog("stream: another instance is patching this install, skipping pass");
        PublishFollowerLayout();
        return;
    }

    StreamLog("stream: pass start");

    LauncherConfig cfg;
    LoadLauncherConfig(s_installDir, cfg);
    std::wstring manifestUrl = cfg.m_manifestUrl;
    std::string baseUrl = cfg.m_patchBaseUrl;
    s_launcherExe = cfg.m_launcherExe;
    const bool hdPatch = LauncherSettings::HdPatch();

    Manifest man;

    if (!FetchManifest(manifestUrl, Channels::s_release, man)) {
        return;
    }

    if (!man.m_baseUrl.empty()) {
        baseUrl = man.m_baseUrl;
    }

    const std::string storeUrl = man.m_storeUrl.empty() ? baseUrl : man.m_storeUrl;
    const std::string binaryChannel = Channels::BinaryChannel();
    const bool binaryGate = !Channels::BinaryChannelChanged();

    LayoutScope layoutScope;
    layoutScope.m_wanted = Channels::WantsDev() || binaryChannel == Channels::s_dev;
    Manifest devMan;
    std::string devBaseUrl;
    std::string devStoreUrl;

    if (layoutScope.m_wanted) {
        layoutScope.m_fetched = FetchManifest(Channels::DevManifestUrl(manifestUrl), Channels::s_dev, devMan);

        if (layoutScope.m_fetched) {
            devBaseUrl = devMan.m_baseUrl.empty() ? JoinUrl(baseUrl, "channels/dev") : devMan.m_baseUrl;
            devStoreUrl = devMan.m_storeUrl.empty() ? devBaseUrl : devMan.m_storeUrl;
        }
    }

    const bool devBinaries = binaryChannel == Channels::s_dev;

    if (devBinaries && !layoutScope.m_fetched) {
        StreamLog("stream: binaries follow dev but the dev manifest is unavailable, leaving binaries alone this pass");
    }

    static std::atomic<bool> s_pendingReset{ false };

    if (!s_pendingReset.exchange(true)) {
        std::error_code ec;
        fs::create_directories(PendingFile().parent_path(), ec);
        std::ofstream(PendingFile(), std::ios::trunc | std::ios::binary);
        RetireLegacyCacheFiles();
    }

    RetireSupersededArchives();

    // Whatever this pass queues for the main thread goes out as one batch when the pass ends, however it ends.
    BatchScope batchScope;

    // A queued dev replace moves its .part and a queued job reads its blobs, so neither may be planned again or swept.
    const QueuedWork queued = SnapshotQueuedWork();
    std::vector<PlannedItem> plan;
    std::set<std::string> wantedBlobs = queued.m_blobs;

    auto planFile = [&](const Manifest& source, const ManifestFile& mf, const std::string& fileBaseUrl, const std::string& fileStoreUrl) {
        if (ShuttingDown()) {
            return;
        }

        std::wstring local = TargetPath(mf);

#ifdef AUTO_UPDATER_IGNORES_EXE
        // A library the client has loaded would only be staged for the next launch, and that pending restart blocks login.
        if (Platform::IsRunningExecutable(local) || InstallFiles::IsLoadedModule(local) || InstallFiles::IsDiscordLibrary(mf.m_path)) {
            StreamLog("stream: AUTO_UPDATER_IGNORES_EXE set, ignoring %s", mf.m_path.c_str());
            return;
        }
#endif

        if (!TakesFile(mf)) {
            return;
        }

        if (queued.m_paths.count(Text::LowerPath(local)) != 0) {
            StreamLog("stream: %s still has queued work, checking it next pass", mf.m_path.c_str());
            s_recheckAfterBatch = true;
            return;
        }

        bool restored = false;

        if (mf.m_hd && !ReconcileHdFile(local, hdPatch, restored)) {
            return;
        }

        std::wstring np = StagedPath(mf, local);

        // An archive that describes itself is judged by its contents and brought up to date file by file where possible.
        const ManifestArchive* arc = IsMpq(mf.m_path) ? ArchiveFor(source, mf) : nullptr;

        if (arc && FileSize(local) >= 0 && FileSize(np) != mf.m_size) {
            PlannedItem item;
            item.m_file = &mf;
            item.m_arc = arc;
            item.m_inPlace = true;
            item.m_local = local;
            item.m_storeUrl = fileStoreUrl;
            ArchivePlan how = PlanArchive(fileStoreUrl, mf, *arc, local, item.m_job);

            if (how == ArchivePlan::Current) {
                // Restored from .disabled, so the client never loaded it at startup.
                if (restored) {
                    EnqueueMount(local, arc->m_contentId, local, std::nullopt);
                }

                SweepStagedSiblings(mf, local, L"");
                return;
            }

            if (how == ArchivePlan::Skip) {
                return;
            }

            if (how == ArchivePlan::InPlace) {
                for (const ArchiveWrite& w : item.m_job.m_writes) {
                    wantedBlobs.insert(w.m_sha256);
                }

                plan.push_back(std::move(item));
                return;
            }
        }

        if (FileSize(local) == mf.m_size && LocalMatches(local, ExpectedDigest(mf))) {
            if (restored && IsMpq(mf.m_path)) {
                EnqueueMount(local, mf.m_sha256, local, std::nullopt);
            }

            UnpackIfPackage(mf, local, binaryGate);

            // Nothing left to swap in.
            SweepStagedSiblings(mf, local, L"");
            return;
        }

        if (FileSize(np) == mf.m_size) {
            SwapOrStage(np, local, mf, arc, binaryGate);
            return;
        }

        PlannedItem item;
        item.m_file = &mf;
        item.m_arc = arc;
        item.m_local = local;
        item.m_part = PartPath(mf);
        item.m_baseUrl = fileBaseUrl;
        item.m_storeUrl = fileStoreUrl;
        item.m_gate = binaryGate;
        plan.push_back(std::move(item));
    };

    for (const ManifestFile& mf : man.m_files) {
        if (devBinaries && !IsMpq(mf.m_path)) {
            continue;
        }

        planFile(man, mf, baseUrl, storeUrl);
    }

    if (devBinaries && layoutScope.m_fetched) {
        for (const ManifestFile& mf : devMan.m_files) {
            if (!IsMpq(mf.m_path)) {
                planFile(devMan, mf, devBaseUrl, devStoreUrl);
            }
        }
    }

    if (layoutScope.m_fetched) {
        std::set<std::wstring> keepDev;

        for (const ManifestFile& mf : devMan.m_files) {
            if (!IsMpq(mf.m_path) || !TakesFile(mf) || (mf.m_hd && !hdPatch)) {
                continue;
            }

            const ManifestFile* rel = FindManifestFile(man, mf.m_path);
            const ManifestArchive* devArc = ArchiveFor(devMan, mf);
            const ManifestArchive* relArc = rel ? ArchiveFor(man, *rel) : nullptr;
            const bool same = rel && ((devArc && relArc && devArc->m_contentId == relArc->m_contentId) || _stricmp(rel->m_sha256.c_str(), mf.m_sha256.c_str()) == 0);

            Channels::LayoutEntry entry;
            entry.m_relPath = mf.m_path;
            entry.m_inRelease = rel != nullptr;
            entry.m_inDev = true;
            entry.m_differs = !same;
            entry.m_releasePath = TargetPath(rel ? *rel : mf);
            entry.m_devPath = Channels::DevPath(mf.m_path);
            layoutScope.m_layout.push_back(entry);

            if (same) {
                continue;
            }

            const std::wstring local = entry.m_devPath;
            keepDev.insert(ArchiveRegistry::KeyFor(local));

            if (ShuttingDown()) {
                layoutScope.m_incomplete = true;
                continue;
            }

            // Not known to be current until the queued work lands and a later pass has looked at it.
            if (queued.m_paths.count(Text::LowerPath(local)) != 0) {
                StreamLog("stream: dev copy of %s still has queued work, checking it next pass", mf.m_path.c_str());
                s_recheckAfterBatch = true;
                layoutScope.m_incomplete = true;
                continue;
            }

            if (FileSize(local) < 0) {
                SeedDevCopy(entry.m_releasePath, local, mf.m_path);
            }

            PlannedItem item;
            item.m_file = &mf;
            item.m_arc = devArc;
            item.m_local = local;
            item.m_part = Channels::DevPartPath(mf.m_path);
            item.m_baseUrl = devBaseUrl;
            item.m_storeUrl = devStoreUrl;
            item.m_dev = true;

            if (devArc && FileSize(local) >= 0) {
                item.m_inPlace = true;
                ArchivePlan how = PlanArchive(devStoreUrl, mf, *devArc, local, item.m_job);

                if (how == ArchivePlan::Current) {
                    continue;
                }

                if (how == ArchivePlan::Skip) {
                    layoutScope.m_incomplete = true;
                    continue;
                }

                if (how == ArchivePlan::InPlace) {
                    for (const ArchiveWrite& w : item.m_job.m_writes) {
                        wantedBlobs.insert(w.m_sha256);
                    }

                    plan.push_back(std::move(item));
                    continue;
                }

                item.m_inPlace = false;
                item.m_job = ArchivePatchJob();
            }

            if (FileSize(local) == mf.m_size && LocalMatches(local, ExpectedDigest(mf))) {
                continue;
            }

            plan.push_back(std::move(item));
        }

        for (const ManifestFile& rf : man.m_files) {
            if (!IsMpq(rf.m_path) || !TakesFile(rf) || (rf.m_hd && !hdPatch) || FindManifestFile(devMan, rf.m_path)) {
                continue;
            }

            Channels::LayoutEntry entry;
            entry.m_relPath = rf.m_path;
            entry.m_inRelease = true;
            entry.m_differs = true;
            entry.m_releasePath = TargetPath(rf);
            entry.m_devPath = Channels::DevPath(rf.m_path);
            layoutScope.m_layout.push_back(entry);
        }

        SweepDevCopies(keepDev);
    }

    LocalDigests::Prune();
    LocalDigests::Save();

    // Cut short by the game closing, the plan is partial, so nothing is swept or downloaded.
    if (ShuttingDown()) {
        return;
    }

    SweepBlobCache(wantedBlobs);

    // Publishes what this pass will replace, plus earlier in-place jobs that have not landed, so the sanity check skips them.
    {
        std::set<std::wstring> planned;

        for (const PlannedItem& item : plan) {
            planned.insert(Text::LowerPath(item.m_local));
        }

        {
            std::lock_guard<std::mutex> lock(s_batchMutex);

            for (size_t b = 0; b < s_batchQueue.size(); b++) {
                const PassBatch& batch = s_batchQueue[b];

                for (size_t j = (b == 0) ? s_frontJobsDone : 0; j < batch.m_jobs.size(); j++) {
                    planned.insert(Text::LowerPath(batch.m_jobs[j].m_archivePath));
                }
            }
        }

        std::lock_guard<std::mutex> lock(s_plannedMutex);

        if (planned != s_plannedUpdates) {
            s_plannedUpdates.swap(planned);
            s_updateGeneration++;
        }
    }

    if (plan.empty()) {
        ResetProgress();
        StreamLog("stream: nothing to download");
        return;
    }

    std::vector<DownloadWork> tasks;
    std::map<std::string, size_t> blobTask;
    std::vector<size_t> wholeItems;

    for (size_t i = 0; i < plan.size(); i++) {
        PlannedItem& item = plan[i];

        if (!item.m_inPlace) {
            wholeItems.push_back(i);
            continue;
        }

        for (const ArchiveWrite& w : item.m_job.m_writes) {
            auto it = blobTask.find(w.m_sha256);

            if (it == blobTask.end()) {
                DownloadWork t;
                t.m_blob = true;
                t.m_write = w;
                t.m_storeUrl = item.m_storeUrl;
                t.m_size = w.m_size;
                t.m_label = item.m_file->m_path + " " + w.m_name;
                it = blobTask.emplace(w.m_sha256, tasks.size()).first;
                tasks.push_back(std::move(t));
            }

            tasks[it->second].m_refs.push_back(i);
            item.m_remaining++;
        }
    }

    std::stable_sort(wholeItems.begin(), wholeItems.end(), [&](size_t a, size_t b) {
        return plan[a].m_file->m_size < plan[b].m_file->m_size;
    });

    for (size_t i : wholeItems) {
        DownloadWork t;
        t.m_item = i;
        t.m_size = plan[i].m_file->m_size;
        t.m_label = plan[i].m_file->m_path;
        tasks.push_back(std::move(t));
    }

    long long total = 0;

    for (const DownloadWork& t : tasks) {
        total += t.m_size;
    }

    unsigned long long nowMs = Platform::MonotonicMs();
    unsigned long long lastMs = s_lastProgressMs.load();

    if (lastMs == 0 || nowMs - lastMs > s_progressJoinMs) {
        ResetProgress();
    }

    s_filesTotal = s_filesTotal.load() + static_cast<int32_t>(plan.size());
    s_totalBytes = s_totalBytes.load() + total;

    StreamLog("stream: downloading %d file(s) as %d request(s), %lld bytes", static_cast<int32_t>(plan.size()), static_cast<int32_t>(tasks.size()), total);
    s_active = true;
    ActiveScope activeScope;

    auto finishItem = [](const ManifestFile& mf) {
        s_filesDone = s_filesDone.load() + 1;
        s_lastProgressMs = Platform::MonotonicMs();
        StreamLog("stream: finished %d/%d %s", s_filesDone.load(), s_filesTotal.load(), mf.m_path.c_str());
    };

    for (PlannedItem& item : plan) {
        if (item.m_inPlace && item.m_remaining == 0) {
            finishItem(*item.m_file);
        }
    }

    WorkPool pool;

    auto execute = [&](const DownloadWork& t) {
        SetCurrentFile(t.m_label);
        ByteCounter counter;
        counter.m_size = t.m_size;
        bool ok = t.m_blob ? FetchBlob(t.m_storeUrl, t.m_write, counter) : DownloadWhole(plan[t.m_item].m_baseUrl, *plan[t.m_item].m_file, plan[t.m_item].m_local, plan[t.m_item].m_part, counter);
        counter.Settle();
        return ok;
    };

    std::vector<std::thread> workers;
    const size_t workerCount = std::min<size_t>(s_downloadWorkers, tasks.size());

    for (size_t w = 0; w < workerCount; w++) {
        workers.emplace_back([&] {
            Platform::SetBackgroundThreadPriority();

            for (;;) {
                size_t t = pool.m_next.fetch_add(1);

                if (t >= tasks.size()) {
                    break;
                }

                bool ok = !ShuttingDown() && execute(tasks[t]);

                {
                    std::lock_guard<std::mutex> lock(pool.m_mutex);
                    pool.m_done.push_back({ t, ok });
                }

                pool.m_cv.notify_one();
            }
        });
    }

    std::vector<std::optional<MountAfter>> mounts(plan.size());

    for (size_t completed = 0; completed < tasks.size(); completed++) {
        std::pair<size_t, bool> r;

        {
            std::unique_lock<std::mutex> lock(pool.m_mutex);
            pool.m_cv.wait(lock, [&] {
                return !pool.m_done.empty();
            });
            r = pool.m_done.front();
            pool.m_done.pop_front();
        }

        const DownloadWork& t = tasks[r.first];

        if (t.m_blob) {
            for (size_t i : t.m_refs) {
                PlannedItem& item = plan[i];
                item.m_failed = item.m_failed || !r.second;

                if (--item.m_remaining == 0) {
                    finishItem(*item.m_file);
                }
            }

            continue;
        }

        PlannedItem& item = plan[t.m_item];

        if (item.m_dev) {
            if (!r.second || !PlaceDevCopy(item)) {
                layoutScope.m_incomplete = true;
            }
        } else if (r.second) {
            mounts[t.m_item] = PlaceDownloaded(*item.m_file, item.m_arc, item.m_local, item.m_part, item.m_gate);
        }

        MarkPlaced(item.m_local);
        finishItem(*item.m_file);
    }

    for (std::thread& w : workers) {
        w.join();
    }

    for (size_t i = 0; i < plan.size(); i++) {
        PlannedItem& item = plan[i];

        if (item.m_inPlace) {
            if (!item.m_failed) {
                s_passBatch.m_jobs.push_back(std::move(item.m_job));

                if (item.m_dev) {
                    Channels::NoteDevQueued(1);
                }
            } else {
                StreamLog("stream: %s in-place download incomplete, retrying next pass", item.m_file->m_path.c_str());
                MarkPlaced(item.m_local);

                if (item.m_dev) {
                    layoutScope.m_incomplete = true;
                }
            }
        } else if (mounts[i]) {
            EnqueueMount(mounts[i]->m_path, mounts[i]->m_sha, item.m_local, std::move(mounts[i]->m_loaded));
        }
    }

    LocalDigests::Save();
    StreamLog("stream: background download pass complete");
}

bool IsUpdatePending(const std::wstring& absPath) {
    const std::wstring key = Text::LowerPath(absPath);

    {
        std::lock_guard<std::mutex> lock(s_plannedMutex);

        if (s_plannedUpdates.find(key) != s_plannedUpdates.end()) {
            return true;
        }
    }

    std::lock_guard<std::mutex> lock(s_pendingMutex);

    for (const PendingMove& m : s_pendingMoves) {
        if (Text::LowerPath(m.m_dst) == key) {
            return true;
        }
    }

    return false;
}

unsigned UpdateGeneration() {
    return s_updateGeneration.load();
}

bool IsStagedName(const std::wstring& fileName) {
    // StagedPath puts the tag before the last extension, or at the end when there is none.
    const std::wstring stem = fs::path(fileName).stem().wstring();
    return HasStagedTag(stem) || HasStagedTag(fileName);
}

void OnArtStreamed(StreamListener listener) {
    s_artListeners.push_back(listener);
}

void OnBatchApplied(StreamListener listener) {
    s_batchListeners.push_back(listener);
}

void Start() {
    if (s_started.exchange(true)) {
        return;
    }

    // Kicked from the next idle, so every module has initialized before the first pass reads its settings.
    s_kickPending = true;
}

void StartPolling() {
    if (s_pollerStarted.exchange(true)) {
        return;
    }

    WorkerThreads::Start([] {
        while (WorkerThreads::SleepFor(s_pollIntervalMs)) {
            StreamLog("stream: periodic update check");
            Trigger();
        }
    });
}

void Trigger() {
    // The downloader is turned off, there is nothing to check against.
    if (!s_started.load() || ShuttingDown()) {
        return;
    }

    bool expected = false;

    if (!s_running.compare_exchange_strong(expected, true)) {
        s_kickAgain = true;
        return;
    }

    std::thread([] {
        Platform::SetBackgroundThreadPriority();

        do {
            s_kickAgain = false;
            Run();
        } while (s_kickAgain.load() && !ShuttingDown());

        {
            std::lock_guard<std::mutex> lock(s_runMutex);
            s_running = false;
        }

        s_runCv.notify_all();

        if (s_kickAgain.exchange(false)) {
            Trigger();
        }
    }).detach();
}

bool IsActive() {
    return s_active.load();
}

bool IsEnabled() {
    return s_started.load();
}

void RefreshArchiveNames(const std::vector<std::string>& names) {
    BatchProgress bp;

    for (const std::string& n : names) {
        AddRefreshName(bp, n);
    }

    bp.m_anyApplied = !names.empty();
    FinishBatch(bp);
}

void CollectMountedNames(SArchive* archive, std::vector<std::string>& out) {
    CollectArchiveNames(archive, out);
}

int32_t NextMountPriority() {
    return s_nextMountPriority.fetch_add(1);
}

void NoteMountsChanged() {
    s_updateGeneration++;
}

bool IsBusy() {
    if (s_active.load()) {
        return true;
    }

    return s_started.load() && !s_firstPassDone.load();
}

bool IsRestartPending() {
    return s_restartNeeded.load();
}

static bool s_glueReloadDeferred = false;

// The login screen stays up until the character list arrives. Reloading in that window loses the
// login but leaves the authenticated world socket open, which hangs the next one.
static bool IsLoginInFlight() {
    ClientConnection* connection = ClientServices::Connection();
    return connection && connection->m_connected && !SStrCmpI(CGlueMgr::m_currentScreen, "login", STORM_MAX_STR);
}

// The screen name outlives entering the world, so it alone does not place us on the screen.
static bool IsOnCharacterSelect() {
    return !CGlueMgr::m_suspended && !ClntObjMgrGetActivePlayerObj() &&
           !SStrCmpI(CGlueMgr::m_currentScreen, "charselect", STORM_MAX_STR);
}

// A reload would throw away the offer, and the CVar is only set once it has been answered.
static bool IsHdOfferOutstanding() {
    CVar* offered = CVar::Lookup("firstRunHdPatchOffered");
    return offered && offered->m_stringValue.m_str && !CVars::Bool(offered->m_stringValue.m_str);
}

void PumpMainThread() {
    if (s_glueReloadDeferred && !IsLoginInFlight() && !(IsOnCharacterSelect() && IsHdOfferOutstanding())) {
        s_glueReloadDeferred = false;
        StreamLog("stream: applying the glue UI reload held back during login");
        CGlueMgr::m_reload = 1;
    }

    if (!ClntObjMgrGetActivePlayerObj()) {
        s_gameUiRefreshNeeded = false;
    }

    if (s_glueUiRefreshNeeded.load() && IsOnCharacterSelect() && !IsHdOfferOutstanding()) {
        s_glueUiRefreshNeeded = false;
        StreamLog("stream: reloading the glue UI on character select for new interface files");
        CGlueMgr::m_reload = 1;
    }

    // The active state change is queued instead of signalled inline.
    static bool s_prevActive = false;
    bool active = s_active.load();

    if (active != s_prevActive) {
        s_prevActive = active;
        const char* eventName = active ? "HOT_STREAMING_STARTED" : "HOT_STREAMING_STOPPED";

        EnqueueEvent([eventName] {
            Lua::SignalEvent(eventName, nullptr);
        });
    }

    ProcessBatch();

    if (s_recheckAfterBatch.load() && !s_running.load() && !HasQueuedBatch()) {
        s_recheckAfterBatch = false;
        StreamLog("stream: queued work landed, checking again");
        Trigger();
    }

    bool rebuild = s_achievementRebuildPending;
    s_achievementRebuildPending = false;

    if (rebuild && ClntObjMgrGetActivePlayerObj()) {
        CGAchievementInfo::ShutdownGame();
        CGAchievementInfo::InitializeGame();
        Net::Packet(Net::CMSG_ACHIEVEMENT_DATA_REQUEST).Send();
        StreamLog("stream: rebuilt achievement index, requested achievement data");
    }

    // Exactly one queued event per update.
    std::function<void()> event;

    {
        std::lock_guard<std::mutex> lock(s_eventMutex);

        if (s_eventQueue.empty()) {
            return;
        }

        event = std::move(s_eventQueue.front());
        s_eventQueue.pop_front();
    }

    event();
}

static int32_t Script_IsStreaming(lua_State* L) {
    lua_pushboolean(L, s_active.load());
    return 1;
}

static int32_t Script_IsStreamingBusy(lua_State* L) {
    lua_pushboolean(L, IsBusy());
    return 1;
}

static int32_t Script_GetStreamingProgress(lua_State* L) {
    std::string current;

    {
        std::lock_guard<std::mutex> lock(s_statusMutex);
        current = s_currentFile;
    }

    lua_pushnumber(L, static_cast<double>(s_filesDone.load()));
    lua_pushnumber(L, static_cast<double>(s_filesTotal.load()));
    lua_pushnumber(L, static_cast<double>(s_doneBytes.load()));
    lua_pushnumber(L, static_cast<double>(s_totalBytes.load()));
    lua_pushstring(L, current.c_str());
    return 5;
}

static int32_t Script_IsStreamingRestartPending(lua_State* L) {
    lua_pushboolean(L, IsRestartPending());
    return 1;
}

static int32_t Script_IsStreamingUIRefreshPending(lua_State* L) {
    lua_pushboolean(L, ClntObjMgrGetActivePlayerObj() ? s_gameUiRefreshNeeded.load() : s_glueUiRefreshNeeded.load());
    return 1;
}

static int32_t Script_StreamingRefreshUI(lua_State* L) {
    if (ClntObjMgrGetActivePlayerObj()) {
        s_gameUiRefreshNeeded = false;
        CGGameUI::m_reloadUIRequested = 1;
        return 0;
    }

    s_glueUiRefreshNeeded = false;

    if (IsLoginInFlight()) {
        s_glueReloadDeferred = true;
    } else {
        CGlueMgr::m_reload = 1;
    }

    return 0;
}

static int32_t Packet_SMSG_BACKGROUND_DOWNLOAD(void* param, NETMESSAGE msgId, uint32_t time, CDataStore* msg) {
    Trigger();
    return 1;
}

static bool StartupDownloaderEnabled() {
    static CVar* s_cvar = nullptr;

    if (!s_cvar) {
        s_cvar = CVar::Lookup("enableStartupDownloader");
    }

    // The DLL default is on, so a missing CVar counts as on.
    if (!s_cvar || !s_cvar->m_stringValue.m_str) {
        return true;
    }

    return CVars::Bool(s_cvar->m_stringValue.m_str);
}

class StreamingModule : public Module {
    public:
    const char* Name() const override {
        return "Streaming";
    }

    void OnInitializeGlobal() override {
        Lua::RegisterFunction("IsStreaming", Script_IsStreaming, Lua::State::Any);
        Lua::RegisterFunction("IsStreamingBusy", Script_IsStreamingBusy, Lua::State::Any);
        Lua::RegisterFunction("GetStreamingProgress", Script_GetStreamingProgress, Lua::State::Any);
        Lua::RegisterFunction("IsStreamingRestartPending", Script_IsStreamingRestartPending, Lua::State::Any);
        Lua::RegisterFunction("IsStreamingUIRefreshPending", Script_IsStreamingUIRefreshPending, Lua::State::Any);
        Lua::RegisterFunction("StreamingRefreshUI", Script_StreamingRefreshUI, Lua::State::Any);

        Net::RegisterWorldHandler(Net::SMSG_BACKGROUND_DOWNLOAD, Packet_SMSG_BACKGROUND_DOWNLOAD);

        MpqScanner::RegisterScripts();
    }

    void OnInitializeClient() override {
        if (StartupDownloaderEnabled()) {
            Start();
        }

        MpqScanner::Start();
    }

    void OnIdle() override {
        if (!s_started.load() && StartupDownloaderEnabled()) {
            Start();
        }

        if (s_kickPending.exchange(false)) {
            Trigger();
            StartPolling();
        }

        PumpMainThread();
        MpqScanner::Pump();
    }
};

Module* GetModule() {
    static StreamingModule module;
    return &module;
}

}
