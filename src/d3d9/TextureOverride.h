#pragma once

#include "../rhi/IRenderBackend.h"
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace sw {

struct LoadedDDSTexture {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t mipLevels = 0;
    RHIFormat format = RHIFormat::Unknown;

    struct MipSlice {
        uint32_t offset = 0;
        uint32_t rowPitch = 0;
        uint32_t byteSize = 0;
    };

    std::vector<MipSlice> mips;
    std::vector<uint8_t> storage;
    std::string resolvedPath;
};

struct TextureOverrideStats {
    bool enabled = false;
    bool dirExists = false;
    std::string resolvedDir;
    uint32_t indexedFiles = 0;
    uint32_t activeOverrides = 0;
    uint32_t totalHits = 0;
    uint32_t totalMisses = 0;
    uint32_t failedLoads = 0;
};

class TextureOverrideManager {
public:
    static TextureOverrideManager& Get();

    void ReloadIndex();
    std::string ResolveOverridePath(const std::string& vfsPath);
    bool TryLoadOverride(const std::string& vfsPath, LoadedDDSTexture& outTex);

    void OnOverrideCreated();
    void OnOverrideDestroyed();
    TextureOverrideStats GetStats();

private:
    TextureOverrideManager() = default;

    void EnsureInitializedLocked();
    void RebuildIndexLocked();
    std::string LookupOverrideFileLocked(const std::string& vfsPath, bool overrideInterface) const;

    mutable std::mutex m_mutex;
    bool m_initialized = false;
    bool m_dirExists = false;
    std::string m_resolvedDir;
    uint32_t m_indexedFiles = 0;

    std::unordered_map<std::string, std::string> m_byRelPath;
    std::unordered_map<std::string, std::string> m_byRelStem;
    std::unordered_map<std::string, std::string> m_uniqueByName;

    std::atomic<uint32_t> m_activeOverrides{0};
    std::atomic<uint32_t> m_totalHits{0};
    std::atomic<uint32_t> m_totalMisses{0};
    std::atomic<uint32_t> m_failedLoads{0};
};

} // namespace sw
