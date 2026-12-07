#include "HoT/Editor/Collision/CollisionFiles.h"
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include "Engine/Source/Os/OsFile.h"

namespace HoT::Editor::Collision::Files {

static const char* const kSettingsFile = "WTF\\CollisionEditor.txt";
static const char* const kRootKey = "dataPath=";

static std::string s_root;
static bool s_customRoot = false;

static std::string Normalized(std::string root) {
    while (!root.empty() && (root.back() == ' ' || root.back() == '\r' || root.back() == '\n')) {
        root.pop_back();
    }

    if (!root.empty() && root.back() != '/' && root.back() != '\\') {
        root.push_back('/');
    }

    return root;
}

static void UseRoot(const std::string& root) {
    s_root = Normalized(root);
    s_customRoot = !s_root.empty();

    if (!s_customRoot) {
        char directory[1024] = "";
        OsGetCurrentDirectory(sizeof(directory), directory);
        s_root = Normalized(directory);
    }
}

void LoadSettings() {
    UseRoot("");
    FILE* file = OsFileOpenStdio(kSettingsFile, "rb");

    if (!file) {
        return;
    }

    char line[1024];

    while (fgets(line, sizeof(line), file)) {
        if (!strncmp(line, kRootKey, strlen(kRootKey))) {
            UseRoot(line + strlen(kRootKey));
        }
    }

    fclose(file);
}

static void SaveSettings() {
    OsCreateDirectory("WTF", 0);
    FILE* file = OsFileOpenStdio(kSettingsFile, "wb");

    if (!file) {
        return;
    }

    fprintf(file, "%s%s\n", kRootKey, s_customRoot ? s_root.c_str() : "");
    fclose(file);
}

const std::string& Root() {
    return s_root;
}

void SetRoot(const std::string& root) {
    UseRoot(root);
    SaveSettings();
}

bool Read(const std::string& path, std::vector<uint8_t>& out) {
    out.clear();
    FILE* file = OsFileOpenStdio(path.c_str(), "rb");

    if (!file) {
        return false;
    }

    bool ok = fseek(file, 0, SEEK_END) == 0;
    long size = ok ? ftell(file) : -1;
    ok = size >= 0 && fseek(file, 0, SEEK_SET) == 0;

    if (ok && size > 0) {
        out.resize(static_cast<size_t>(size));
        ok = fread(out.data(), 1, out.size(), file) == out.size();
    }

    fclose(file);

    if (!ok) {
        out.clear();
    }

    return ok;
}

bool Exists(const std::string& path) {
    FILE* file = OsFileOpenStdio(path.c_str(), "rb");

    if (!file) {
        return false;
    }

    fclose(file);
    return true;
}

int64_t Size(const std::string& path) {
    FILE* file = OsFileOpenStdio(path.c_str(), "rb");

    if (!file) {
        return -1;
    }

    long size = fseek(file, 0, SEEK_END) == 0 ? ftell(file) : -1;
    fclose(file);
    return size;
}

void Appendf(std::string& out, const char* format, ...) {
    char buffer[1024];
    va_list args;
    va_start(args, format);
    int32_t written = vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);

    if (written > 0) {
        out.append(buffer, std::min<size_t>(static_cast<size_t>(written), sizeof(buffer) - 1));
    }
}

int32_t GridX(float worldX) {
    return static_cast<int32_t>(floorf(32.0f - worldX / kGridSize));
}

int32_t GridY(float worldY) {
    return static_cast<int32_t>(floorf(32.0f - worldY / kGridSize));
}

static std::string Format(const std::string& root, const char* format, uint32_t mapId, int32_t a = 0, int32_t b = 0) {
    char name[64];
    snprintf(name, sizeof(name), format, mapId, a, b);
    return root + name;
}

std::string MmapParams(const std::string& root, uint32_t mapId) {
    return Format(root, "mmaps/%03u.mmap", mapId);
}

std::string MmapTile(const std::string& root, uint32_t mapId, int32_t gx, int32_t gy) {
    return Format(root, "mmaps/%03u%02d%02d.mmtile", mapId, gx, gy);
}

std::string VmapTree(const std::string& root, uint32_t mapId) {
    return Format(root, "vmaps/%03u.vmtree", mapId);
}

std::string VmapTile(const std::string& root, uint32_t mapId, int32_t gx, int32_t gy) {
    return Format(root, "vmaps/%03u_%02d_%02d.vmtile", mapId, gy, gx);
}

std::string VmapModel(const std::string& root, const std::string& name) {
    return root + "vmaps/" + name + ".vmo";
}

std::string MapFile(const std::string& root, uint32_t mapId, int32_t gx, int32_t gy) {
    return Format(root, "maps/%03u%02d%02d.map", mapId, gx, gy);
}

std::string MmapParams(uint32_t mapId) {
    return MmapParams(s_root, mapId);
}

std::string MmapTile(uint32_t mapId, int32_t gx, int32_t gy) {
    return MmapTile(s_root, mapId, gx, gy);
}

std::string VmapTree(uint32_t mapId) {
    return VmapTree(s_root, mapId);
}

std::string VmapTile(uint32_t mapId, int32_t gx, int32_t gy) {
    return VmapTile(s_root, mapId, gx, gy);
}

std::string VmapModel(const std::string& name) {
    return VmapModel(s_root, name);
}

std::string MapFile(uint32_t mapId, int32_t gx, int32_t gy) {
    return MapFile(s_root, mapId, gx, gy);
}

bool Write(const std::string& path, const void* data, size_t size) {
    FILE* file = OsFileOpenStdio(path.c_str(), "wb");

    if (!file) {
        return false;
    }

    bool ok = size == 0 || fwrite(data, 1, size, file) == size;
    ok = fclose(file) == 0 && ok;
    return ok;
}

bool Reader::Bytes(void* out, size_t count) {
    if (count > this->m_size - this->m_offset) {
        this->m_offset = this->m_size;
        return false;
    }

    memcpy(out, this->m_data + this->m_offset, count);
    this->m_offset += count;
    return true;
}

bool Reader::Tag(const char* expected, size_t length) {
    char tag[16];

    if (length > sizeof(tag) || !this->Bytes(tag, length)) {
        return false;
    }

    return memcmp(tag, expected, length) == 0;
}

}
