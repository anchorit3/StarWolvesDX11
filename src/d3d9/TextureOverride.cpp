#include "TextureOverride.h"
#include "../config/Config.h"
#include "../config/Logger.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <system_error>

namespace sw {

namespace {

namespace fs = std::filesystem;

#pragma pack(push, 1)
struct DDSPixelFormat {
    uint32_t dwSize;
    uint32_t dwFlags;
    uint32_t dwFourCC;
    uint32_t dwRGBBitCount;
    uint32_t dwRBitMask;
    uint32_t dwGBitMask;
    uint32_t dwBBitMask;
    uint32_t dwABitMask;
};

struct DDSHeader {
    uint32_t       dwSize;
    uint32_t       dwFlags;
    uint32_t       dwHeight;
    uint32_t       dwWidth;
    uint32_t       dwPitchOrLinearSize;
    uint32_t       dwDepth;
    uint32_t       dwMipMapCount;
    uint32_t       dwReserved1[11];
    DDSPixelFormat ddspf;
    uint32_t       dwCaps;
    uint32_t       dwCaps2;
    uint32_t       dwCaps3;
    uint32_t       dwCaps4;
    uint32_t       dwReserved2;
};

struct DDSHeaderDXT10 {
    uint32_t dxgiFormat;
    uint32_t resourceDimension;
    uint32_t miscFlag;
    uint32_t arraySize;
    uint32_t miscFlags2;
};
#pragma pack(pop)

constexpr uint32_t MakeFourCC(char a, char b, char c, char d) {
    return static_cast<uint32_t>(static_cast<uint8_t>(a)) |
           (static_cast<uint32_t>(static_cast<uint8_t>(b)) << 8) |
           (static_cast<uint32_t>(static_cast<uint8_t>(c)) << 16) |
           (static_cast<uint32_t>(static_cast<uint8_t>(d)) << 24);
}

constexpr uint32_t kDDSMagic      = MakeFourCC('D', 'D', 'S', ' ');
constexpr uint32_t kFourCC_DXT1   = MakeFourCC('D', 'X', 'T', '1');
constexpr uint32_t kFourCC_DXT2   = MakeFourCC('D', 'X', 'T', '2');
constexpr uint32_t kFourCC_DXT3   = MakeFourCC('D', 'X', 'T', '3');
constexpr uint32_t kFourCC_DXT4   = MakeFourCC('D', 'X', 'T', '4');
constexpr uint32_t kFourCC_DXT5   = MakeFourCC('D', 'X', 'T', '5');
constexpr uint32_t kFourCC_DX10   = MakeFourCC('D', 'X', '1', '0');

constexpr uint32_t kDDPF_FOURCC   = 0x00000004u;
constexpr uint32_t kDDPF_RGB      = 0x00000040u;

constexpr uint32_t kDXGI_FORMAT_R8G8B8A8_UNORM      = 28u;
constexpr uint32_t kDXGI_FORMAT_R8G8B8A8_UNORM_SRGB = 29u;
constexpr uint32_t kDXGI_FORMAT_BC1_UNORM           = 71u;
constexpr uint32_t kDXGI_FORMAT_BC1_UNORM_SRGB      = 72u;
constexpr uint32_t kDXGI_FORMAT_BC2_UNORM           = 74u;
constexpr uint32_t kDXGI_FORMAT_BC2_UNORM_SRGB      = 75u;
constexpr uint32_t kDXGI_FORMAT_BC3_UNORM           = 77u;
constexpr uint32_t kDXGI_FORMAT_BC3_UNORM_SRGB      = 78u;
constexpr uint32_t kDXGI_FORMAT_B8G8R8A8_UNORM      = 87u;
constexpr uint32_t kDXGI_FORMAT_B8G8R8X8_UNORM      = 88u;
constexpr uint32_t kDXGI_FORMAT_B8G8R8A8_UNORM_SRGB = 91u;
constexpr uint32_t kDXGI_FORMAT_BC7_UNORM           = 98u;
constexpr uint32_t kDXGI_FORMAT_BC7_UNORM_SRGB      = 99u;
constexpr uint32_t kD3D10_RESOURCE_DIMENSION_TEX2D  = 3u;

std::string ToLowerSlash(std::string s) {
    for (char& c : s) {
        if (c == '\\') {
            c = '/';
        } else {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
    }
    return s;
}

std::string StripExtension(const std::string& p) {
    const size_t slash = p.find_last_of('/');
    const size_t dot = p.find_last_of('.');
    if (dot != std::string::npos && (slash == std::string::npos || dot > slash)) {
        return p.substr(0, dot);
    }
    return p;
}

std::string BaseNameOnly(const std::string& p) {
    const size_t slash = p.find_last_of('/');
    return (slash != std::string::npos) ? p.substr(slash + 1) : p;
}

bool StartsWith(const std::string& s, const char* prefix) {
    const size_t n = std::strlen(prefix);
    return s.size() >= n && s.compare(0, n, prefix) == 0;
}

std::string NormalizeVfsPath(const std::string& raw) {
    std::string s = ToLowerSlash(raw);
    while (StartsWith(s, "./")) {
        s.erase(0, 2);
    }
    while (!s.empty() && s.front() == '/') {
        s.erase(0, 1);
    }
    if (s.empty()) return s;

    const size_t texMarker = s.rfind("/texture/");
    if (texMarker != std::string::npos) {
        s = s.substr(texMarker + 9);
    } else if (StartsWith(s, "data/texture/")) {
        s = s.substr(13);
    } else if (StartsWith(s, "texture/")) {
        s = s.substr(8);
    }

    while (!s.empty() && s.front() == '/') {
        s.erase(0, 1);
    }
    return s;
}

bool IsInterfaceTexturePath(const std::string& normPath) {
    return StartsWith(normPath, "interface/") ||
           StartsWith(normPath, "gui/") ||
           StartsWith(normPath, "fonts/");
}

void SwizzleRGBAtoBGRA(uint8_t* pixels, uint32_t numBytes) {
    for (uint32_t i = 0; i + 3 < numBytes; i += 4) {
        std::swap(pixels[i + 0], pixels[i + 2]);
    }
}

bool ParseDDSFromFile(const std::string& filePath, LoadedDDSTexture& outTex) {
    std::ifstream ifs(filePath, std::ios::binary | std::ios::ate);
    if (!ifs.is_open()) {
        return false;
    }

    const std::streamoff fileSizeOff = ifs.tellg();
    if (fileSizeOff <= static_cast<std::streamoff>(4 + sizeof(DDSHeader))) {
        return false;
    }
    const size_t fileSize = static_cast<size_t>(fileSizeOff);

    outTex.storage.resize(fileSize);
    ifs.seekg(0, std::ios::beg);
    if (!ifs.read(reinterpret_cast<char*>(outTex.storage.data()), static_cast<std::streamsize>(fileSize))) {
        outTex.storage.clear();
        return false;
    }

    uint32_t magic = 0;
    std::memcpy(&magic, outTex.storage.data(), 4);
    if (magic != kDDSMagic) {
        return false;
    }

    DDSHeader hdr{};
    std::memcpy(&hdr, outTex.storage.data() + 4, sizeof(hdr));
    if (hdr.dwSize != 124u || hdr.ddspf.dwSize != 32u) {
        return false;
    }

    const uint32_t width = hdr.dwWidth;
    const uint32_t height = hdr.dwHeight;
    if (width == 0 || height == 0 || width > 16384u || height > 16384u) {
        return false;
    }

    size_t dataOffset = 4u + sizeof(DDSHeader);
    RHIFormat rhiFmt = RHIFormat::Unknown;
    uint32_t blockBytes = 0;
    bool needsRGBASwizzle = false;

    if ((hdr.ddspf.dwFlags & kDDPF_FOURCC) != 0) {
        if (hdr.ddspf.dwFourCC == kFourCC_DX10) {
            if (fileSize < dataOffset + sizeof(DDSHeaderDXT10)) {
                return false;
            }
            DDSHeaderDXT10 dx10{};
            std::memcpy(&dx10, outTex.storage.data() + dataOffset, sizeof(dx10));
            dataOffset += sizeof(dx10);

            if (dx10.resourceDimension != kD3D10_RESOURCE_DIMENSION_TEX2D) {
                return false;
            }

            switch (dx10.dxgiFormat) {
            case kDXGI_FORMAT_BC1_UNORM:
            case kDXGI_FORMAT_BC1_UNORM_SRGB:
                rhiFmt = RHIFormat::BC1_UNorm;
                blockBytes = 8u;
                break;
            case kDXGI_FORMAT_BC2_UNORM:
            case kDXGI_FORMAT_BC2_UNORM_SRGB:
                rhiFmt = RHIFormat::BC2_UNorm;
                blockBytes = 16u;
                break;
            case kDXGI_FORMAT_BC3_UNORM:
            case kDXGI_FORMAT_BC3_UNORM_SRGB:
                rhiFmt = RHIFormat::BC3_UNorm;
                blockBytes = 16u;
                break;
            case kDXGI_FORMAT_BC7_UNORM:
            case kDXGI_FORMAT_BC7_UNORM_SRGB:
                rhiFmt = RHIFormat::BC7_UNorm;
                blockBytes = 16u;
                break;
            case kDXGI_FORMAT_B8G8R8A8_UNORM:
            case kDXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
            case kDXGI_FORMAT_B8G8R8X8_UNORM:
                rhiFmt = RHIFormat::B8G8R8A8_UNorm;
                break;
            case kDXGI_FORMAT_R8G8B8A8_UNORM:
            case kDXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
                rhiFmt = RHIFormat::B8G8R8A8_UNorm;
                needsRGBASwizzle = true;
                break;
            default:
                return false;
            }
        } else if (hdr.ddspf.dwFourCC == kFourCC_DXT1) {
            rhiFmt = RHIFormat::BC1_UNorm;
            blockBytes = 8u;
        } else if (hdr.ddspf.dwFourCC == kFourCC_DXT2 || hdr.ddspf.dwFourCC == kFourCC_DXT3) {
            rhiFmt = RHIFormat::BC2_UNorm;
            blockBytes = 16u;
        } else if (hdr.ddspf.dwFourCC == kFourCC_DXT4 || hdr.ddspf.dwFourCC == kFourCC_DXT5) {
            rhiFmt = RHIFormat::BC3_UNorm;
            blockBytes = 16u;
        } else {
            return false;
        }
    } else if ((hdr.ddspf.dwFlags & kDDPF_RGB) != 0 && hdr.ddspf.dwRGBBitCount == 32u) {
        if (hdr.ddspf.dwRBitMask == 0x00FF0000u &&
            hdr.ddspf.dwGBitMask == 0x0000FF00u &&
            hdr.ddspf.dwBBitMask == 0x000000FFu) {
            rhiFmt = RHIFormat::B8G8R8A8_UNorm;
        } else if (hdr.ddspf.dwRBitMask == 0x000000FFu &&
                   hdr.ddspf.dwGBitMask == 0x0000FF00u &&
                   hdr.ddspf.dwBBitMask == 0x00FF0000u) {
            rhiFmt = RHIFormat::B8G8R8A8_UNorm;
            needsRGBASwizzle = true;
        } else {
            return false;
        }
    } else {
        return false;
    }

    if (blockBytes > 0 && ((width % 4u) != 0 || (height % 4u) != 0)) {
        return false;
    }

    const uint32_t declaredMips = std::max(1u, hdr.dwMipMapCount);
    outTex.mips.clear();
    outTex.mips.reserve(declaredMips);

    uint32_t mw = width;
    uint32_t mh = height;
    size_t cursor = dataOffset;

    for (uint32_t m = 0; m < declaredMips; ++m) {
        uint32_t rowPitch = 0;
        uint32_t byteSize = 0;
        if (blockBytes > 0) {
            const uint32_t bw = std::max(1u, (mw + 3u) / 4u);
            const uint32_t bh = std::max(1u, (mh + 3u) / 4u);
            rowPitch = bw * blockBytes;
            byteSize = rowPitch * bh;
        } else {
            rowPitch = mw * 4u;
            byteSize = rowPitch * mh;
        }

        if (cursor + byteSize > fileSize) {
            break;
        }

        if (needsRGBASwizzle) {
            SwizzleRGBAtoBGRA(outTex.storage.data() + cursor, byteSize);
        }

        LoadedDDSTexture::MipSlice slice{};
        slice.offset = static_cast<uint32_t>(cursor);
        slice.rowPitch = rowPitch;
        slice.byteSize = byteSize;
        outTex.mips.push_back(slice);

        cursor += byteSize;
        mw = std::max(1u, mw >> 1);
        mh = std::max(1u, mh >> 1);
    }

    if (outTex.mips.empty()) {
        return false;
    }

    outTex.width = width;
    outTex.height = height;
    outTex.mipLevels = static_cast<uint32_t>(outTex.mips.size());
    outTex.format = rhiFmt;
    outTex.resolvedPath = filePath;
    return true;
}

} // namespace

TextureOverrideManager& TextureOverrideManager::Get() {
    static TextureOverrideManager instance;
    return instance;
}

void TextureOverrideManager::EnsureInitializedLocked() {
    if (!m_initialized && Config::Get().enableTextureOverrides) {
        RebuildIndexLocked();
    }
}

void TextureOverrideManager::ReloadIndex() {
    std::lock_guard<std::mutex> lock(m_mutex);
    RebuildIndexLocked();
}

void TextureOverrideManager::RebuildIndexLocked() {
    m_initialized = true;
    m_dirExists = false;
    m_indexedFiles = 0;
    m_byRelPath.clear();
    m_byRelStem.clear();
    m_uniqueByName.clear();

    const auto& cfg = Config::Get();
    m_resolvedDir = cfg.ResolvePath(cfg.textureOverrideDir);
    if (m_resolvedDir.empty()) {
        return;
    }

    std::error_code ec;
    const fs::path rootPath(m_resolvedDir);
    if (!fs::exists(rootPath, ec) || !fs::is_directory(rootPath, ec)) {
        SW_LOG_INFO("TextureOverride: folder '%s' not present (overrides inactive)", m_resolvedDir.c_str());
        return;
    }

    m_dirExists = true;
    fs::recursive_directory_iterator it(rootPath, fs::directory_options::skip_permission_denied, ec);
    fs::recursive_directory_iterator end;

    for (; it != end; it.increment(ec)) {
        if (ec) {
            ec.clear();
            continue;
        }
        if (!it->is_regular_file(ec)) {
            continue;
        }

        const fs::path& full = it->path();
        std::string ext = ToLowerSlash(full.extension().string());
        if (ext != ".dds") {
            continue;
        }

        std::error_code relEc;
        fs::path relPath = fs::relative(full, rootPath, relEc);
        if (relEc) {
            continue;
        }

        const std::string fullStr = full.string();
        const std::string relLower = ToLowerSlash(relPath.generic_string());
        const std::string stemLower = StripExtension(relLower);
        const std::string baseLower = BaseNameOnly(relLower);

        m_byRelPath.emplace(relLower, fullStr);
        m_byRelStem.emplace(stemLower, fullStr);

        auto [uIt, inserted] = m_uniqueByName.emplace(baseLower, fullStr);
        if (!inserted) {
            // Ambiguous basename across subdirectories — do not allow basename-only fallback
            uIt->second.clear();
        }
        ++m_indexedFiles;
    }

    SW_LOG_INFO("TextureOverride: indexed %u .dds files from '%s' (unique basenames=%zu)",
                m_indexedFiles, m_resolvedDir.c_str(), m_uniqueByName.size());
}

std::string TextureOverrideManager::LookupOverrideFileLocked(const std::string& vfsPath, bool overrideInterface) const {
    if (!m_dirExists || m_indexedFiles == 0 || vfsPath.empty()) {
        return {};
    }

    const std::string norm = NormalizeVfsPath(vfsPath);
    if (norm.empty()) {
        return {};
    }

    if (!overrideInterface && IsInterfaceTexturePath(norm)) {
        return {};
    }

    if (auto it = m_byRelPath.find(norm); it != m_byRelPath.end()) {
        return it->second;
    }

    const std::string stem = StripExtension(norm);
    if (auto it = m_byRelStem.find(stem); it != m_byRelStem.end()) {
        return it->second;
    }

    if (norm.find('/') == std::string::npos) {
        if (auto it = m_uniqueByName.find(norm); it != m_uniqueByName.end() && !it->second.empty()) {
            return it->second;
        }
    }

    return {};
}

std::string TextureOverrideManager::ResolveOverridePath(const std::string& vfsPath) {
    const auto& cfg = Config::Get();
    if (!cfg.enableTextureOverrides || vfsPath.empty()) {
        return {};
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    EnsureInitializedLocked();
    return LookupOverrideFileLocked(vfsPath, cfg.overrideInterfaceTextures);
}

bool TextureOverrideManager::TryLoadOverride(const std::string& vfsPath, LoadedDDSTexture& outTex) {
    const auto& cfg = Config::Get();
    if (!cfg.enableTextureOverrides || vfsPath.empty()) {
        return false;
    }

    std::string matchedFile;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        EnsureInitializedLocked();
        matchedFile = LookupOverrideFileLocked(vfsPath, cfg.overrideInterfaceTextures);
    }

    if (matchedFile.empty()) {
        m_totalMisses.fetch_add(1, std::memory_order_relaxed);
        return false;
    }

    if (!ParseDDSFromFile(matchedFile, outTex)) {
        m_failedLoads.fetch_add(1, std::memory_order_relaxed);
        SW_LOG_ERROR("TextureOverride: failed to parse DDS '%s' for '%s' (falling back to original)",
                     matchedFile.c_str(), vfsPath.c_str());
        return false;
    }

    const uint32_t hitNum = m_totalHits.fetch_add(1, std::memory_order_relaxed) + 1;
    if (hitNum <= 12u) {
        SW_LOG_INFO("TextureOverride #%u: '%s' -> '%s' (%ux%u, mips=%u)",
                    hitNum, vfsPath.c_str(), matchedFile.c_str(),
                    outTex.width, outTex.height, outTex.mipLevels);
    } else {
        SW_LOG_DEBUG("TextureOverride #%u: '%s' -> '%s' (%ux%u, mips=%u)",
                     hitNum, vfsPath.c_str(), matchedFile.c_str(),
                     outTex.width, outTex.height, outTex.mipLevels);
    }
    return true;
}

void TextureOverrideManager::OnOverrideCreated() {
    m_activeOverrides.fetch_add(1, std::memory_order_relaxed);
}

void TextureOverrideManager::OnOverrideDestroyed() {
    uint32_t cur = m_activeOverrides.load(std::memory_order_relaxed);
    while (cur > 0 && !m_activeOverrides.compare_exchange_weak(cur, cur - 1, std::memory_order_relaxed)) {
    }
}

TextureOverrideStats TextureOverrideManager::GetStats() {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto& cfg = Config::Get();
    if (cfg.enableTextureOverrides) {
        EnsureInitializedLocked();
    } else if (m_resolvedDir.empty()) {
        m_resolvedDir = cfg.ResolvePath(cfg.textureOverrideDir);
    }

    TextureOverrideStats st{};
    st.enabled         = cfg.enableTextureOverrides;
    st.dirExists       = m_dirExists;
    st.resolvedDir     = m_resolvedDir;
    st.indexedFiles    = m_indexedFiles;
    st.activeOverrides = m_activeOverrides.load(std::memory_order_relaxed);
    st.totalHits       = m_totalHits.load(std::memory_order_relaxed);
    st.totalMisses     = m_totalMisses.load(std::memory_order_relaxed);
    st.failedLoads     = m_failedLoads.load(std::memory_order_relaxed);
    return st;
}

} // namespace sw
