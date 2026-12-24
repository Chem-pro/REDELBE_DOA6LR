#pragma once
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "z_inflate.hpp"

namespace fs = std::filesystem;

namespace r30ext {

inline uint16_t ReadU16(const uint8_t* p) {
    uint16_t v = 0; std::memcpy(&v, p, 2); return v;
}
inline uint32_t ReadU32(const uint8_t* p) {
    uint32_t v = 0; std::memcpy(&v, p, 4); return v;
}
inline uint64_t ReadU64(const uint8_t* p) {
    uint64_t v = 0; std::memcpy(&v, p, 8); return v;
}
inline void WriteU32(uint8_t* p, uint32_t v) { std::memcpy(p, &v, 4); }
inline void WriteU64(uint8_t* p, uint64_t v) { std::memcpy(p, &v, 8); }

inline std::string ToLowerAscii(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

inline std::string ToUpperAscii(std::string s) {
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

inline std::string WideToUtf8(std::wstring_view ws) {
    if (ws.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), out.data(), n, nullptr, nullptr);
    return out;
}

inline std::wstring Utf8ToWide(std::string_view s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

inline std::string PathToUtf8(const fs::path& p) {
    return WideToUtf8(p.wstring());
}

inline bool ReadFileBytes(const fs::path& p, std::vector<uint8_t>& out) {
    out.clear();
    HANDLE h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart < 0 || sz.QuadPart > 0x40000000LL) {
        CloseHandle(h);
        return false;
    }
    out.resize(static_cast<size_t>(sz.QuadPart));
    size_t off = 0;
    while (off < out.size()) {
        DWORD chunk = static_cast<DWORD>(std::min<size_t>(out.size() - off, 0x4000000u));
        DWORD rd = 0;
        if (!ReadFile(h, out.data() + off, chunk, &rd, nullptr) || rd == 0) {
            CloseHandle(h);
            out.clear();
            return false;
        }
        off += rd;
    }
    CloseHandle(h);
    return true;
}

inline bool WriteFileBytes(const fs::path& p, const uint8_t* data, size_t size) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    size_t off = 0;
    while (off < size) {
        DWORD chunk = static_cast<DWORD>(std::min<size_t>(size - off, 0x4000000u));
        DWORD wr = 0;
        if (!WriteFile(h, data + off, chunk, &wr, nullptr) || wr != chunk) {
            CloseHandle(h);
            return false;
        }
        off += wr;
    }
    CloseHandle(h);
    return true;
}

inline uint32_t KatanaHashBytes(const uint8_t* data, size_t len) {
    if (!data || len == 0) return 0;
    constexpr int32_t Key = 0x1F;
    int32_t iv = static_cast<int8_t>(data[0]) * Key;
    int32_t key = Key;
    for (size_t i = 1; i < len; i++) {
        int32_t state = key;
        key = static_cast<int32_t>(static_cast<uint32_t>(key) * static_cast<uint32_t>(Key));
        iv = static_cast<int32_t>(
            static_cast<uint32_t>(iv) +
            static_cast<uint32_t>(Key) * static_cast<uint32_t>(state) * static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(data[i])))
        );
    }
    return static_cast<uint32_t>(iv);
}

inline uint32_t KatanaHashRaw(std::string_view text) {
    if (text.empty()) return 0;
    return KatanaHashBytes(reinterpret_cast<const uint8_t*>(text.data()), text.size());
}

inline std::string MakeKatanaRString(std::string_view extNoDot, std::string_view stem) {
    std::string out = "R_";
    out += ToUpperAscii(std::string(extNoDot));
    out += "\xEF\xBC\xBB"; // fullwidth '['
    out += stem;
    out += "\xEF\xBC\xBD"; // fullwidth ']'
    return out;
}

inline bool TryParseHexKtid(std::string_view stem, uint32_t& out) {
    if (stem.empty()) return false;
    if (stem.size() >= 2 && stem[0] == '0' && (stem[1] == 'x' || stem[1] == 'X')) {
        stem.remove_prefix(2);
        if (stem.empty() || stem.size() > 8) return false;
    } else if (stem.size() != 8) {
        return false;
    }
    uint32_t val = 0;
    for (char c : stem) {
        val <<= 4;
        if (c >= '0' && c <= '9') val |= static_cast<uint32_t>(c - '0');
        else if (c >= 'a' && c <= 'f') val |= static_cast<uint32_t>(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') val |= static_cast<uint32_t>(c - 'A' + 10);
        else return false;
    }
    out = val;
    return true;
}

struct AssetTypeMeta {
    const char* ext;       // lowercase no dot
    uint32_t    typeKtid;
    const char* typeInfo;
    bool        isRawHashed;
};

inline const AssetTypeMeta* FindAssetTypeMeta(std::string_view extNoDot) {
    static const AssetTypeMeta kTable[] = {
        { "g1t",             0xAFBEC60Cu, "TypeInfo::Resource::KTGL::TexContext",                    false },
        { "ktid",            0x8E39AA37u, "TypeInfo::Resource::KTGL::TextureBindTableBinaryFile",    false },
        { "kts",             0xED410290u, "TypeInfo::Resource::KTGL::TexStageTableBinaryFile",       false },
        { "g1m",             0x563BDEF1u, "TypeInfo::Resource::KTGL::ModelData",                     false },
        { "mtl",             0xB340861Au, "TypeInfo::Resource::KTGL::MaterialBindTableBinaryFile",   false },
        { "grp",             0x56EFE45Cu, "TypeInfo::Resource::KTGL::PartsModelGroupBindTableBinaryFile", false },
        { "oid",             0x1AB40AE8u, "TypeInfo::Resource::KTGL::ObjectIDBinaryFile",            false },
        { "oidex",           0xE6A3C3BBu, "TypeInfo::Resource::KTGL::ObjectIDExBinaryFile",          false },
        { "rigbin",          0x27BC54B7u, "TypeInfo::Resource::KTGL::RigidBinaryFile",               false },
        { "swg",             0x5C3E543Cu, "TypeInfo::Resource::KTGL::SwingFile",                     false },
        { "g1co",            0x54738C76u, "TypeInfo::Resource::KTGL::CollisionData",                 false },
        { "g1a",             0x6FA91671u, "TypeInfo::Resource::KTGL::AnimationData",                 false },
        { "g1n",             0x786DCD84u, "TypeInfo::Resource::KTGL::NodeTreeData",                  false },
        { "g1h",             0x7461C7CAu, "TypeInfo::Resource::KTGL::ShapeData",                     false },
        { "sid",             0x133D2C3Bu, "TypeInfo::Resource::System::SoundIDFile",                 false },
        { "oidsq",           0x753AA042u, "TypeInfo::Resource::KTGL::OIDSQTBindTableBinaryFile",     false },
        { "oboro",           0x8D735C52u, "TypeInfo::Resource::KTGL::OBOROStaticResourceBinaryFile", false },
        { "ktf2",            0x5B2970FCu, "TypeInfo::Resource::System::KTF2File",                    false },
        { "mit",             0x6DBD6EA6u, "TypeInfo::Resource::System::CSVFile",                     false },
        { "csv",             0x6DBD6EA6u, "TypeInfo::Resource::System::CSVFile",                     false },
        { "kidsobjdb",       0x20A6A0BBu, "TypeInfo::Resource::System::ObjectDatabaseFile",          true  },
        { "kidsscndb",       0x20A6A0BBu, "TypeInfo::Resource::System::ObjectDatabaseFile",          true  },
        { "kidssingletondb", 0x20A6A0BBu, "TypeInfo::Resource::System::ObjectDatabaseFile",          true  },
        { "mud",             0x20A6A0BBu, "TypeInfo::Resource::System::ObjectDatabaseFile",          true  },
        { "name",            0xBF6B52C7u, "TypeInfo::Resource::System::NameDatabaseFile",            true  },
        { "ndb",             0xBF6B52C7u, "TypeInfo::Resource::System::NameDatabaseFile",            true  },
        { "kidsrender",      0xB1630F51u, "TypeInfo::Resource::System::RenderGraphFile",             true  },
        { "kidstask",        0x1FDCAA40u, "TypeInfo::Resource::System::TaskGraphFile",               true  },
    };
    std::string lc = ToLowerAscii(std::string(extNoDot));
    for (const auto& m : kTable) {
        if (lc == m.ext) return &m;
    }
    return nullptr;
}

inline std::string NormalizeRawDbLeaf(std::string_view leaf) {
    std::string lc = ToLowerAscii(std::string(leaf));
    auto endsWith = [&](std::string_view suf) {
        return lc.size() >= suf.size() && lc.compare(lc.size() - suf.size(), suf.size(), suf) == 0;
    };
    if (endsWith(".kidsscndb.kidsobjdb")) return std::string(leaf.substr(0, leaf.size() - 10));
    if (endsWith(".kidssingletondb.kidsobjdb")) return std::string(leaf.substr(0, leaf.size() - 10));
    if (endsWith(".mud.ndb.name")) return std::string(leaf.substr(0, leaf.size() - 5));
    if (endsWith(".mud.kidsobjdb")) return std::string(leaf.substr(0, leaf.size() - 10));
    return std::string(leaf);
}

inline bool TryLookupKnownEngineFile(std::string_view leaf, uint32_t& outFk, std::string& outExt) {
    struct Known { const char* name; uint32_t fk; const char* ext; };
    static const Known kKnown[] = {
        { "CE1CommonResource.motor.kidsobjdb",                 0x2082AD97u, "kidsobjdb" },
        { "CE1CommonResource.motor.kidssingletondb",           0x285CB0C3u, "kidssingletondb" },
        { "CE1CommonResource.motor.kidssingletondb.kidsobjdb", 0x285CB0C3u, "kidsobjdb" },
        { "CharacterEditor.kidssingletondb",                   0xB290631Cu, "kidssingletondb" },
        { "CharacterEditor.kidssingletondb.kidsobjdb",         0xB290631Cu, "kidsobjdb" },
        { "CharacterEditor.kidsscndb",                         0x19693329u, "kidsscndb" },
        { "CharacterEditor.kidsscndb.kidsobjdb",               0x19693329u, "kidsobjdb" },
        { "CharacterEditor.rtrig.kidssingletondb",             0x50CF853Cu, "kidssingletondb" },
        { "CharacterEditor.rtrig.kidssingletondb.kidsobjdb",   0x50CF853Cu, "kidsobjdb" },
        { "MaterialEditor.kidssingletondb",                    0xD956E4A2u, "kidssingletondb" },
        { "MaterialEditor.kidssingletondb.kidsobjdb",          0xD956E4A2u, "kidsobjdb" },
        { "ProjectCommonResource.motor.kidsscndb",             0x6D011726u, "kidsscndb" },
        { "ProjectCommonResource.motor.kidsscndb.kidsobjdb",   0x6D011726u, "kidsobjdb" },
        { "SLECommonResource.motor.kidsobjdb",                 0x208BE13Au, "kidsobjdb" },
        { "EventMaker3TimelineProject",                        0x0564770Fu, "kidsobjdb" },
        { "EventMaker3TimelineProject.kidsobjdb",              0x0564770Fu, "kidsobjdb" },
        { "EventMaker3ScriptProject",                          0x08D6A6C5u, "kidsobjdb" },
        { "EventMaker3ScriptProject.kidsobjdb",                0x08D6A6C5u, "kidsobjdb" },
        { "Character.sid",                                     0x5F150754u, "sid" },
    };
    std::string lc = ToLowerAscii(std::string(leaf));
    for (const auto& k : kKnown) {
        if (lc == ToLowerAscii(k.name)) {
            outFk = k.fk;
            outExt = k.ext;
            return true;
        }
    }
    return false;
}

struct ResolvedAsset {
    uint32_t    fileKtid = 0;
    uint32_t    typeKtid = 0;
    std::string ext;      // lowercase no dot
    std::string stem;
    bool        isNamed = false;
    bool        isRawHashed = false;
};

inline bool TryResolveAssetFile(std::string_view leafName, ResolvedAsset& res) {
    res = {};
    if (leafName.empty()) return false;

    uint32_t kfk = 0;
    std::string kext;
    if (TryLookupKnownEngineFile(leafName, kfk, kext)) {
        const auto* meta = FindAssetTypeMeta(kext);
        if (!meta) return false;
        res.fileKtid = kfk;
        res.typeKtid = meta->typeKtid;
        res.ext = kext;
        res.stem = std::string(leafName);
        res.isNamed = true;
        res.isRawHashed = true;
        return true;
    }

    std::string norm = NormalizeRawDbLeaf(leafName);
    size_t dot = norm.rfind('.');
    if (dot == std::string::npos || dot == 0 || dot + 1 >= norm.size()) return false;
    std::string ext = ToLowerAscii(norm.substr(dot + 1));
    const auto* meta = FindAssetTypeMeta(ext);
    if (!meta) return false;

    std::string stem = norm.substr(0, dot);
    res.ext = ext;
    res.stem = stem;
    res.typeKtid = meta->typeKtid;
    res.isRawHashed = meta->isRawHashed;

    if (TryParseHexKtid(stem, res.fileKtid)) {
        res.isNamed = false;
        return true;
    }
    size_t firstDot = leafName.find('.');
    if (firstDot != std::string_view::npos && firstDot > 0 && TryParseHexKtid(leafName.substr(0, firstDot), res.fileKtid)) {
        res.isNamed = false;
        return true;
    }

    if (meta->isRawHashed) {
        res.fileKtid = KatanaHashRaw(norm);
    } else {
        res.fileKtid = KatanaHashRaw(MakeKatanaRString(ext, stem));
    }
    res.isNamed = true;
    return res.fileKtid != 0;
}

// ---------- RDB (.rdb) Document ----------
struct RdbIndexEntry {
    char     version[4]{ '0','0','0','0' };
    uint32_t entryType = 0;
    uint32_t fileId = 0;
    uint32_t typeId = 0;
    uint32_t flags = 0;
    uint64_t fileSize = 0;
    std::vector<uint8_t> paramBytes; // between offset 0x30 and (entry_size - c_size)
    std::string locTail;             // ASCII tail when legacy DOA6 internal (does not include trailing NUL)
    std::vector<uint8_t> exBytes;    // Raw 0x0D-byte RDBEntryEx tail when DOA6LR fdata/rdx mode
};

class RdbDocument {
public:
    uint32_t headerSize = 0x20;
    uint32_t platform = 10;
    uint32_t nameDbFile = 0;
    char     rootPath[8]{ 'd','a','t','a','/','\0','\0','\0' };
    std::vector<RdbIndexEntry> entries;
    std::unordered_map<uint32_t, size_t> byFileId;
    bool dirty = false;
    bool isRdxMode = false;
    fs::path fdataDir;
    std::unordered_map<uint16_t, uint32_t> rdxMap;

    bool LoadRdx(const fs::path& rdxPath, const fs::path& baseFdataDir) {
        std::vector<uint8_t> raw;
        if (!ReadFileBytes(rdxPath, raw) || raw.size() < 8) return false;
        rdxMap.clear();
        for (size_t i = 0; i + 8 <= raw.size(); i += 8) {
            uint16_t fid = ReadU16(raw.data() + i);
            uint32_t h   = ReadU32(raw.data() + i + 4);
            rdxMap[fid] = h;
        }
        fdataDir = baseFdataDir;
        isRdxMode = true;
        return true;
    }

    bool Parse(const std::vector<uint8_t>& buf) {
        entries.clear();
        byFileId.clear();
        dirty = false;
        if (buf.size() < 0x20 || std::memcmp(buf.data(), "_DRK", 4) != 0) return false;
        headerSize = ReadU32(buf.data() + 0x08);
        platform   = ReadU32(buf.data() + 0x0C);
        uint32_t count = ReadU32(buf.data() + 0x10);
        nameDbFile = ReadU32(buf.data() + 0x14);
        std::memcpy(rootPath, buf.data() + 0x18, 8);
        if (headerSize < 0x20 || headerSize > buf.size()) return false;

        entries.reserve(count + 256);
        byFileId.reserve(count + 256);

        size_t p = headerSize;
        for (uint32_t i = 0; i < count && p + 0x30 <= buf.size(); i++) {
            p = (p + 3u) & ~size_t(3);
            if (p + 0x30 > buf.size() || std::memcmp(buf.data() + p, "IDRK", 4) != 0) return false;
            uint64_t entrySize = ReadU64(buf.data() + p + 0x08);
            uint64_t strSize   = ReadU64(buf.data() + p + 0x10);
            uint64_t fileSize  = ReadU64(buf.data() + p + 0x18);
            if (entrySize < 0x30 || strSize > entrySize - 0x30 || p + entrySize > buf.size()) return false;

            RdbIndexEntry e;
            std::memcpy(e.version, buf.data() + p + 4, 4);
            e.fileSize  = fileSize;
            e.entryType = ReadU32(buf.data() + p + 0x20);
            e.fileId    = ReadU32(buf.data() + p + 0x24);
            e.typeId    = ReadU32(buf.data() + p + 0x28);
            e.flags     = ReadU32(buf.data() + p + 0x2C);

            size_t prefixLen = static_cast<size_t>(entrySize - strSize);
            if (prefixLen > 0x30) {
                e.paramBytes.assign(buf.data() + p + 0x30, buf.data() + p + prefixLen);
            }
            if (strSize > 0) {
                if (isRdxMode || strSize == 0x0Du || strSize == 0x11u) {
                    e.exBytes.assign(buf.data() + p + prefixLen, buf.data() + p + prefixLen + static_cast<size_t>(strSize));
                    if (strSize == 0x0Du && !isRdxMode) isRdxMode = true;
                } else {
                    const char* tailPtr = reinterpret_cast<const char*>(buf.data() + p + prefixLen);
                    size_t len = 0;
                    while (len < strSize && tailPtr[len] != '\0') len++;
                    e.locTail.assign(tailPtr, len);
                }
            }
            byFileId[e.fileId] = entries.size();
            entries.push_back(std::move(e));
            p = (p + static_cast<size_t>(entrySize) + 3u) & ~size_t(3);
        }
        return entries.size() == count;
    }

    const RdbIndexEntry* FindTemplateForType(uint32_t typeId) const {
        for (const auto& e : entries) {
            if (e.typeId == typeId) return &e;
        }
        return nullptr;
    }

    static std::vector<uint8_t> DefaultParamsForType(uint32_t typeId, uint32_t& outEntryType) {
        // Verified directly against DOA6 vanilla MaterialEditor.rdb / CharacterEditor.rdb / KIDSSystemResource.rdb
        if (typeId == 0xAFBEC60Cu) { // .g1t
            static const uint8_t kG1tParam[0x28] = {
                0x00,0x00,0x00,0x00, 0x02,0x00,0x00,0x00, 0x05,0x00,0x00,0x00, 0x01,0x00,0x00,0x00,
                0x64,0x6C,0x9D,0xD6, 0x05,0x00,0x00,0x00, 0x01,0x00,0x00,0x00, 0x60,0x92,0xDA,0x0F,
                0x00,0x00,0x00,0x00, 0x00,0x00,0x10,0x00
            };
            outEntryType = 8;
            return std::vector<uint8_t>(kG1tParam, kG1tParam + sizeof(kG1tParam));
        }
        if (typeId == 0x563BDEF1u) { // .g1m
            static const uint8_t kG1mParam[0x38] = {
                0x00,0x00,0x00,0x00, 0x03,0x00,0x00,0x00, 0x05,0x00,0x00,0x00, 0x01,0x00,0x00,0x00,
                0xAF,0xD5,0xD2,0xD2, 0x05,0x00,0x00,0x00, 0x01,0x00,0x00,0x00, 0x79,0xDF,0xF0,0xBA,
                0x04,0x00,0x00,0x00, 0x01,0x00,0x00,0x00, 0x59,0x06,0xC0,0xD3, 0x18,0xB7,0x14,0xF2,
                0x00,0x00,0x00,0x00, 0xFF,0xFF,0xFF,0xFF
            };
            outEntryType = 12;
            return std::vector<uint8_t>(kG1mParam, kG1mParam + sizeof(kG1mParam));
        }
        if (typeId == 0x20A6A0BBu) { // .kidsobjdb / .kidssingletondb / .kidsscndb
            static const uint8_t kDokParam[0x15] = {
                0x00,0x00,0x00,0x00, 0x01,0x00,0x00,0x00, 0x01,0x00,0x00,0x00, 0x01,0x00,0x00,0x00,
                0xCC,0x2A,0xD9,0x05, 0x02
            };
            outEntryType = 1;
            return std::vector<uint8_t>(kDokParam, kDokParam + sizeof(kDokParam));
        }
        outEntryType = 0;
        return std::vector<uint8_t>(8, 0);
    }

    static void SetRdxExternalTail(RdbIndexEntry& e, uint64_t rawFileSize) {
        e.flags = 0x00020000u; // DOA6LR external uncompressed .file (ex_flags=0x0C01), preserving entryType & paramBytes!
        e.fileSize = rawFileSize;
        e.locTail.clear();
        e.exBytes.assign(0x0Du, 0);
        uint16_t ef = 0x0C01u;
        uint32_t fullSz = static_cast<uint32_t>(rawFileSize + 0x30u + e.paramBytes.size());
        std::memcpy(e.exBytes.data() + 0, &ef, 2);
        std::memcpy(e.exBytes.data() + 6, &fullSz, 4);
    }

    // Registers or switches an entry to external (data\0x<fk>.file, uncompressed).
    // Returns true if added as a brand new entry (not in vanilla RDB).
    bool UpsertExternal(uint32_t fileId, uint32_t typeId, uint64_t rawFileSize) {
        auto it = byFileId.find(fileId);
        if (it != byFileId.end()) {
            auto& e = entries[it->second];
            if (isRdxMode) SetRdxExternalTail(e, rawFileSize);
            else {
                e.flags = 0x00010000u; // RDB_FLAG_EXTERNAL (uncompressed)
                e.fileSize = rawFileSize;
                e.locTail.clear();
            }
            dirty = true;
            return false;
        }
        RdbIndexEntry ne;
        ne.fileId = fileId;
        ne.typeId = typeId;
        if (const auto* tpl = FindTemplateForType(typeId)) {
            ne.entryType = tpl->entryType;
            ne.paramBytes = tpl->paramBytes;
        } else {
            ne.paramBytes = DefaultParamsForType(typeId, ne.entryType);
        }
        if (isRdxMode) {
            SetRdxExternalTail(ne, rawFileSize);
        } else {
            ne.flags = 0x00010000u; // RDB_FLAG_EXTERNAL (uncompressed)
            ne.fileSize = rawFileSize;
        }
        byFileId[fileId] = entries.size();
        entries.push_back(std::move(ne));
        dirty = true;
        return true;
    }

    bool UpsertExternalWithTemplate(uint32_t fileId, uint32_t typeId, uint64_t rawFileSize,
                                    uint32_t entryType, const std::vector<uint8_t>& paramBytes) {
        auto it = byFileId.find(fileId);
        if (it != byFileId.end()) {
            auto& e = entries[it->second];
            e.typeId = typeId;
            e.entryType = entryType;
            e.paramBytes = paramBytes;
            if (isRdxMode) {
                SetRdxExternalTail(e, rawFileSize);
            } else {
                e.flags = 0x00010000u;
                e.fileSize = rawFileSize;
                e.locTail.clear();
            }
            dirty = true;
            return false;
        }
        RdbIndexEntry ne;
        ne.fileId = fileId;
        ne.typeId = typeId;
        ne.entryType = entryType;
        ne.paramBytes = paramBytes;
        if (isRdxMode) {
            SetRdxExternalTail(ne, rawFileSize);
        } else {
            ne.flags = 0x00010000u;
            ne.fileSize = rawFileSize;
        }
        byFileId[fileId] = entries.size();
        entries.push_back(std::move(ne));
        dirty = true;
        return true;
    }

    uint32_t AllocPrivateFileId(std::string_view seed) const {
        for (uint32_t n = 0; n < 10000; n++) {
            std::string s(seed);
            if (n > 0) {
                s += '#';
                s += std::to_string(n);
            }
            uint32_t id = KatanaHashRaw(s);
            if (id != 0 && id != 0xFFFFFFFFu && byFileId.find(id) == byFileId.end()) {
                return id;
            }
        }
        uint32_t seq = 0x7E000001u;
        while (seq == 0 || seq == 0xFFFFFFFFu || byFileId.find(seq) != byFileId.end()) seq++;
        return seq;
    }

    bool MarkEntryExternal(uint32_t fileId, uint64_t rawFileSize) {
        auto it = byFileId.find(fileId);
        if (it == byFileId.end()) return false;
        auto& e = entries[it->second];
        if (isRdxMode) SetRdxExternalTail(e, rawFileSize);
        else {
            e.flags = 0x00010000u;
            e.fileSize = rawFileSize;
            e.locTail.clear();
        }
        dirty = true;
        return true;
    }

    bool ExtractPayload(const fs::path& gameDir, std::string_view rdbFileName, uint32_t fileId,
                        std::vector<uint8_t>& outRaw, std::vector<uint8_t>* outIdrkPrefix = nullptr) const {
        outRaw.clear();
        auto it = byFileId.find(fileId);
        if (it == byFileId.end()) return false;
        const auto& e = entries[it->second];

        std::vector<uint8_t> blk;
        if (isRdxMode) {
            if (e.exBytes.size() < 0x0Du) return false;
            uint16_t extFlags = ReadU16(e.exBytes.data());
            if (extFlags == 0x0C01u) {
                char buf[32];
                std::snprintf(buf, sizeof(buf), "0x%08x.file", fileId);
                if (!ReadFileBytes(fdataDir / "data" / buf, blk)) return false;
            } else if (extFlags == 0x0401u) {
                uint32_t off = ReadU32(e.exBytes.data() + 2);
                uint32_t fullSz = ReadU32(e.exBytes.data() + 6);
                uint16_t fdataId = ReadU16(e.exBytes.data() + 10);
                auto rit = rdxMap.find(fdataId);
                if (rit == rdxMap.end() || fullSz < 0x30u) return false;
                char fname[32];
                std::snprintf(fname, sizeof(fname), "0x%08x.fdata", rit->second);
                HANDLE h = CreateFileW((fdataDir / fname).c_str(), GENERIC_READ,
                                       FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (h == INVALID_HANDLE_VALUE) return false;
                LARGE_INTEGER li{}; li.QuadPart = static_cast<LONGLONG>(off);
                if (!SetFilePointerEx(h, li, nullptr, FILE_BEGIN)) { CloseHandle(h); return false; }
                blk.resize(fullSz);
                DWORD rd = 0;
                BOOL ok = ReadFile(h, blk.data(), fullSz, &rd, nullptr);
                CloseHandle(h);
                if (!ok || rd != fullSz) return false;
            } else {
                return false; // 0x1401 unshipped dev asset
            }
        } else if (e.flags & 0x00010000u || e.locTail.empty()) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "0x%08x.file", fileId);
            if (!ReadFileBytes(gameDir / "data" / buf, blk)) return false;
        } else {
            // Parse locTail: <off_hex>@<size_hex>[#<bin_hex>][&<sub_hex>]
            // Binary index digits are hex-parsed and decimal-formatted (.bin<idx1>[_<idx2>]).
            size_t at = e.locTail.find('@');
            if (at == std::string::npos) return false;
            uint64_t off = std::strtoull(e.locTail.substr(0, at).c_str(), nullptr, 16);
            size_t hashPos = e.locTail.find('#', at + 1);
            size_t ampPos  = e.locTail.find('&', at + 1);
            size_t szEnd   = std::min(hashPos, ampPos);
            uint64_t blkSz = std::strtoull(e.locTail.substr(at + 1, szEnd - (at + 1)).c_str(), nullptr, 16);

            std::string binName(rdbFileName);
            binName += ".bin";
            if (hashPos != std::string::npos) {
                size_t bEnd = e.locTail.find('&', hashPos + 1);
                uint32_t bIdx = static_cast<uint32_t>(std::strtoul(e.locTail.substr(hashPos + 1, bEnd - (hashPos + 1)).c_str(), nullptr, 16));
                binName += std::to_string(bIdx);
            }
            if (ampPos != std::string::npos) {
                uint32_t sIdx = static_cast<uint32_t>(std::strtoul(e.locTail.substr(ampPos + 1).c_str(), nullptr, 16));
                binName.push_back('_');
                binName += std::to_string(sIdx);
            }

            HANDLE h = CreateFileW((gameDir / Utf8ToWide(binName)).c_str(), GENERIC_READ,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h == INVALID_HANDLE_VALUE) return false;
            LARGE_INTEGER li{};
            li.QuadPart = static_cast<LONGLONG>(off);
            if (!SetFilePointerEx(h, li, nullptr, FILE_BEGIN)) { CloseHandle(h); return false; }
            blk.resize(static_cast<size_t>(blkSz));
            DWORD rd = 0;
            BOOL ok = ReadFile(h, blk.data(), static_cast<DWORD>(blkSz), &rd, nullptr);
            CloseHandle(h);
            if (!ok || rd != blkSz) return false;
        }

        if (blk.size() < 0x30 || std::memcmp(blk.data(), "IDRK", 4) != 0) return false;
        uint64_t total  = ReadU64(blk.data() + 0x08);
        uint64_t comp   = ReadU64(blk.data() + 0x10);
        uint64_t uncomp = ReadU64(blk.data() + 0x18);
        if (total > blk.size() || comp > total || total < 0x30) return false;
        size_t hdrLen = static_cast<size_t>(total - comp);
        if (outIdrkPrefix) {
            outIdrkPrefix->assign(blk.data(), blk.data() + hdrLen);
        }
        const uint8_t* pay = blk.data() + hdrLen;
        if (comp == uncomp) {
            outRaw.assign(pay, pay + static_cast<size_t>(comp));
            return true;
        }
        return DecompressKatanaPayload(pay, static_cast<size_t>(comp), static_cast<size_t>(uncomp), outRaw);
    }

    std::vector<uint8_t> Serialize() const {
        // DOA6 puts nameDbFile last; DOA6LR (isRdxMode) keeps ALL entries strictly sorted ascending by fileId!
        std::vector<size_t> order;
        order.reserve(entries.size());
        size_t nameIdx = SIZE_MAX;
        for (size_t i = 0; i < entries.size(); i++) {
            if (!isRdxMode && entries[i].fileId == nameDbFile && nameDbFile != 0 && entries[i].typeId == 0xBF6B52C7u) {
                nameIdx = i;
            } else {
                order.push_back(i);
            }
        }
        std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
            return entries[a].fileId < entries[b].fileId;
        });
        if (!isRdxMode && nameIdx != SIZE_MAX) order.push_back(nameIdx);

        std::vector<uint8_t> out(headerSize, 0);
        std::memcpy(out.data(), "_DRK0000", 8);
        WriteU32(out.data() + 0x08, headerSize);
        WriteU32(out.data() + 0x0C, platform);
        WriteU32(out.data() + 0x10, static_cast<uint32_t>(order.size()));
        WriteU32(out.data() + 0x14, nameDbFile);
        std::memcpy(out.data() + 0x18, rootPath, 8);

        for (size_t idx : order) {
            const auto& e = entries[idx];
            size_t tailBytes = 0;
            if (isRdxMode) tailBytes = e.exBytes.size();
            else if (!e.locTail.empty() && !(e.flags & 0x00010000u)) tailBytes = e.locTail.size() + 1;
            size_t prefixLen = 0x30 + e.paramBytes.size();
            size_t entrySize = prefixLen + tailBytes;
            size_t aligned   = (entrySize + 3u) & ~size_t(3);

            size_t base = out.size();
            out.resize(base + aligned, 0);
            uint8_t* dst = out.data() + base;
            std::memcpy(dst, "IDRK", 4);
            std::memcpy(dst + 4, e.version, 4);
            WriteU64(dst + 0x08, static_cast<uint64_t>(entrySize));
            WriteU64(dst + 0x10, static_cast<uint64_t>(tailBytes));
            WriteU64(dst + 0x18, e.fileSize);
            WriteU32(dst + 0x20, e.entryType);
            WriteU32(dst + 0x24, e.fileId);
            WriteU32(dst + 0x28, e.typeId);
            WriteU32(dst + 0x2C, e.flags);
            if (!e.paramBytes.empty())
                std::memcpy(dst + 0x30, e.paramBytes.data(), e.paramBytes.size());
            if (tailBytes > 0) {
                if (isRdxMode) std::memcpy(dst + prefixLen, e.exBytes.data(), tailBytes);
                else std::memcpy(dst + prefixLen, e.locTail.data(), e.locTail.size());
            }
        }
        return out;
    }
};

inline bool g_doa6lrMode = false;

// Build an uncompressed external IDRK0000 block suitable for data\0x<fk>.file
inline std::vector<uint8_t> BuildUncompressedIdrkFile(
    const uint8_t* raw, size_t rawSize,
    uint32_t fileId, uint32_t typeId, uint32_t entryType,
    const std::vector<uint8_t>& paramBytes) {
    if (false && g_doa6lrMode) {
        constexpr size_t hdrLen = 0x38u;
        std::vector<uint8_t> out(hdrLen + rawSize, 0);
        std::memcpy(out.data(), "IDRK0000", 8);
        WriteU64(out.data() + 0x08, static_cast<uint64_t>(hdrLen + rawSize));
        WriteU64(out.data() + 0x10, static_cast<uint64_t>(rawSize));
        WriteU64(out.data() + 0x18, static_cast<uint64_t>(rawSize));
        WriteU32(out.data() + 0x20, 0u); // DOA6LR external .file uses type=0, flags=0, 8 zero bytes at +0x30
        WriteU32(out.data() + 0x24, fileId);
        WriteU32(out.data() + 0x28, typeId);
        WriteU32(out.data() + 0x2C, 0u);
        if (rawSize > 0)
            std::memcpy(out.data() + hdrLen, raw, rawSize);
        return out;
    }
    size_t hdrLen = 0x30 + paramBytes.size();
    std::vector<uint8_t> out(hdrLen + rawSize, 0);
    std::memcpy(out.data(), "IDRK0000", 8);
    WriteU64(out.data() + 0x08, static_cast<uint64_t>(hdrLen + rawSize));
    WriteU64(out.data() + 0x10, static_cast<uint64_t>(rawSize));
    WriteU64(out.data() + 0x18, static_cast<uint64_t>(rawSize));
    WriteU32(out.data() + 0x20, entryType);
    WriteU32(out.data() + 0x24, fileId);
    WriteU32(out.data() + 0x28, typeId);
    WriteU32(out.data() + 0x2C, 0u); // uncompressed
    if (!paramBytes.empty())
        std::memcpy(out.data() + 0x30, paramBytes.data(), paramBytes.size());
    if (rawSize > 0)
        std::memcpy(out.data() + hdrLen, raw, rawSize);
    return out;
}

// ---------- RNK (.rdb.name) Document ----------
struct RnkEntry {
    uint32_t fileId = 0;
    std::vector<std::string> strings;
    std::vector<uint8_t> rawAlignedBytes;
};

class RnkDocument {
public:
    uint8_t header[0x18]{};
    std::vector<uint8_t> originalBody; // raw bytes from 0x18..end preserved untouched!
    uint32_t count = 0;
    std::unordered_set<uint32_t> existingIds;
    std::vector<std::vector<uint8_t>> addedAlignedRecords;

    bool Parse(const std::vector<uint8_t>& buf) {
        existingIds.clear();
        addedAlignedRecords.clear();
        originalBody.clear();
        if (buf.size() < 0x18 || std::memcmp(buf.data(), "_RNK0000", 8) != 0) return false;
        std::memcpy(header, buf.data(), 0x18);
        count = ReadU32(buf.data() + 0x10);
        originalBody.assign(buf.begin() + 0x18, buf.end());

        size_t pos = 0x18;
        while (pos + 0x14 <= buf.size()) {
            if (std::memcmp(buf.data() + pos, "IRNK0000", 8) != 0) {
                pos += 4;
                continue;
            }
            uint32_t sz = ReadU32(buf.data() + pos + 0x08);
            uint32_t fk = ReadU32(buf.data() + pos + 0x0C);
            if (sz < 0x14 || pos + sz > buf.size()) break;
            existingIds.insert(fk);
            pos = (pos + sz + 3u) & ~size_t(3);
        }
        return true;
    }

    bool AddAssetIfMissing(const ResolvedAsset& a) {
        if (!a.isNamed || a.fileKtid == 0) return false;
        if (existingIds.count(a.fileKtid)) return false;

        const auto* meta = FindAssetTypeMeta(a.ext);
        if (!meta) return false;

        std::string s0 = a.isRawHashed ? a.stem : MakeKatanaRString(a.ext, a.stem);
        std::vector<std::string> strs;
        strs.push_back(s0);
        strs.push_back(meta->typeInfo);
        if (a.typeKtid == 0xAFBEC60Cu) { // .g1t
            strs.push_back("ZeroLevel");
            strs.push_back("CeilPower");
        } else if (a.typeKtid == 0x20A6A0BBu) { // .kidsobjdb / singleton
            strs.push_back("Flag");
        }

        uint32_t nstr = static_cast<uint32_t>(strs.size());
        uint32_t strStart = 0x14u + nstr * 4u;
        uint32_t cur = strStart;
        std::vector<uint32_t> offs(nstr);
        for (uint32_t i = 0; i < nstr; i++) {
            offs[i] = cur;
            cur += static_cast<uint32_t>(strs[i].size() + 1);
        }
        uint32_t recSize = cur;
        uint32_t aligned = (recSize + 3u) & ~3u;

        std::vector<uint8_t> rec(aligned, 0);
        std::memcpy(rec.data(), "IRNK0000", 8);
        WriteU32(rec.data() + 0x08, recSize);
        WriteU32(rec.data() + 0x0C, a.fileKtid);
        WriteU32(rec.data() + 0x10, nstr);
        for (uint32_t i = 0; i < nstr; i++) {
            WriteU32(rec.data() + 0x14 + i * 4, offs[i]);
            std::memcpy(rec.data() + offs[i], strs[i].data(), strs[i].size());
        }

        existingIds.insert(a.fileKtid);
        addedAlignedRecords.push_back(std::move(rec));
        count++;
        return true;
    }

    std::vector<uint8_t> Serialize() const {
        size_t bodyPad = (originalBody.size() + 3u) & ~size_t(3);
        size_t totalAdd = 0;
        for (const auto& r : addedAlignedRecords) totalAdd += r.size();

        std::vector<uint8_t> out(0x18 + bodyPad + totalAdd, 0);
        std::memcpy(out.data(), header, 0x18);
        WriteU32(out.data() + 0x10, count);
        WriteU32(out.data() + 0x14, static_cast<uint32_t>(out.size()));
        if (!originalBody.empty())
            std::memcpy(out.data() + 0x18, originalBody.data(), originalBody.size());
        size_t pos = 0x18 + bodyPad;
        for (const auto& r : addedAlignedRecords) {
            std::memcpy(out.data() + pos, r.data(), r.size());
            pos += r.size();
        }
        return out;
    }
};

// ---------- _DOK0000 (KidsSingletonDb / KidsObjDb) Document ----------
struct IdokProp {
    uint32_t type = 0;
    uint32_t count = 0;
    uint32_t nameHash = 0;
    std::vector<uint8_t> rawValue;
};

struct IdokRecord {
    bool isIdok = true;
    uint32_t oid = 0;
    uint32_t type = 0;
    std::vector<uint8_t> rawBytes;
    bool parsed = false;
    bool dirty = false;
    std::vector<IdokProp> props;

    static int PropUnitSize(uint32_t propType) {
        static const int kUnit[14] = { 1, 1, 2, 2, 4, 4, 0, 0, 4, 0, 16, 0, 8, 12 };
        return propType < 14 ? kUnit[propType] : 0;
    }

    bool EnsureParsed() {
        if (parsed) return true;
        if (!isIdok || rawBytes.size() < 0x18) return false;
        uint32_t pc = ReadU32(rawBytes.data() + 0x14);
        size_t metaOff = 0x18;
        size_t valOff = metaOff + static_cast<size_t>(pc) * 12u;
        if (valOff > rawBytes.size()) return false;

        props.clear();
        props.reserve(pc);
        for (uint32_t i = 0; i < pc; i++) {
            IdokProp p;
            p.type     = ReadU32(rawBytes.data() + metaOff + i * 12 + 0);
            p.count    = ReadU32(rawBytes.data() + metaOff + i * 12 + 4);
            p.nameHash = ReadU32(rawBytes.data() + metaOff + i * 12 + 8);
            int unit = PropUnitSize(p.type);
            if (unit == 0 && p.count > 0) return false;
            size_t len = static_cast<size_t>(unit) * p.count;
            if (valOff + len > rawBytes.size()) return false;
            if (len > 0) p.rawValue.assign(rawBytes.data() + valOff, rawBytes.data() + valOff + len);
            valOff += len;
            props.push_back(std::move(p));
        }
        parsed = true;
        return true;
    }

    const IdokProp* FindProp(uint32_t nameHash) {
        if (!EnsureParsed()) return nullptr;
        for (const auto& p : props) {
            if (p.nameHash == nameHash) return &p;
        }
        return nullptr;
    }

    uint32_t ReadU32Prop(uint32_t nameHash, uint32_t def = 0) {
        const auto* p = FindProp(nameHash);
        if (!p || p->rawValue.size() < 4) return def;
        return ReadU32(p->rawValue.data());
    }

    std::vector<uint32_t> ReadU32ArrayProp(uint32_t nameHash) {
        std::vector<uint32_t> res;
        const auto* p = FindProp(nameHash);
        if (!p) return res;
        size_t n = p->rawValue.size() / 4;
        res.reserve(n);
        for (size_t i = 0; i < n; i++) res.push_back(ReadU32(p->rawValue.data() + i * 4));
        return res;
    }

    void SetOrAddU32(uint32_t nameHash, uint32_t propType, uint32_t value) {
        EnsureParsed();
        dirty = true;
        for (auto& p : props) {
            if (p.nameHash == nameHash) {
                p.type = propType;
                p.count = 1;
                p.rawValue.resize(4);
                WriteU32(p.rawValue.data(), value);
                return;
            }
        }
        IdokProp np;
        np.type = propType;
        np.count = 1;
        np.nameHash = nameHash;
        np.rawValue.resize(4);
        WriteU32(np.rawValue.data(), value);
        props.push_back(std::move(np));
    }

    void SetU32Array(uint32_t nameHash, const std::vector<uint32_t>& arr, uint32_t propType = 5) {
        EnsureParsed();
        dirty = true;
        for (auto& p : props) {
            if (p.nameHash == nameHash) {
                p.count = static_cast<uint32_t>(arr.size());
                p.rawValue.resize(arr.size() * 4);
                for (size_t i = 0; i < arr.size(); i++) WriteU32(p.rawValue.data() + i * 4, arr[i]);
                return;
            }
        }
        IdokProp np;
        np.type = propType;
        np.count = static_cast<uint32_t>(arr.size());
        np.nameHash = nameHash;
        np.rawValue.resize(arr.size() * 4);
        for (size_t i = 0; i < arr.size(); i++) WriteU32(np.rawValue.data() + i * 4, arr[i]);
        props.push_back(std::move(np));
    }

    void AppendNulString(uint32_t nameHash, std::string_view s, uint32_t propType = 1) {
        EnsureParsed();
        dirty = true;
        for (auto& p : props) {
            if (p.nameHash == nameHash) {
                size_t oldSz = p.rawValue.size();
                p.rawValue.resize(oldSz + s.size() + 1, 0);
                if (!s.empty()) std::memcpy(p.rawValue.data() + oldSz, s.data(), s.size());
                p.count = static_cast<uint32_t>(p.rawValue.size());
                return;
            }
        }
        IdokProp np;
        np.type = propType;
        np.nameHash = nameHash;
        np.rawValue.resize(s.size() + 1, 0);
        if (!s.empty()) std::memcpy(np.rawValue.data(), s.data(), s.size());
        np.count = static_cast<uint32_t>(np.rawValue.size());
        props.push_back(std::move(np));
    }

    IdokRecord Clone(uint32_t newOid) {
        IdokRecord c;
        c.isIdok = isIdok;
        c.oid = newOid;
        c.type = type;
        if (parsed && dirty) {
            c.props = props;
            c.parsed = true;
            c.dirty = true;
        } else {
            c.rawBytes = rawBytes;
            if (c.rawBytes.size() >= 0x10) WriteU32(c.rawBytes.data() + 0x0C, newOid);
            c.parsed = false;
            c.dirty = false;
        }
        return c;
    }

    std::vector<uint8_t> BuildAligned() const {
        if (!dirty && !rawBytes.empty()) {
            size_t al = (rawBytes.size() + 3u) & ~size_t(3);
            std::vector<uint8_t> out(al, 0);
            std::memcpy(out.data(), rawBytes.data(), rawBytes.size());
            if (out.size() >= 0x10 && isIdok) WriteU32(out.data() + 0x0C, oid);
            return out;
        }
        size_t metaLen = props.size() * 12u;
        size_t valLen = 0;
        for (const auto& p : props) valLen += p.rawValue.size();
        size_t total = 0x18 + metaLen + valLen;
        size_t al = (total + 3u) & ~size_t(3);
        std::vector<uint8_t> out(al, 0);
        std::memcpy(out.data(), "IDOK0000", 8);
        WriteU32(out.data() + 0x08, static_cast<uint32_t>(total));
        WriteU32(out.data() + 0x0C, oid);
        WriteU32(out.data() + 0x10, type);
        WriteU32(out.data() + 0x14, static_cast<uint32_t>(props.size()));
        size_t vpos = 0x18 + metaLen;
        for (size_t i = 0; i < props.size(); i++) {
            const auto& p = props[i];
            WriteU32(out.data() + 0x18 + i * 12 + 0, p.type);
            WriteU32(out.data() + 0x18 + i * 12 + 4, p.count);
            WriteU32(out.data() + 0x18 + i * 12 + 8, p.nameHash);
            if (!p.rawValue.empty()) {
                std::memcpy(out.data() + vpos, p.rawValue.data(), p.rawValue.size());
                vpos += p.rawValue.size();
            }
        }
        return out;
    }
};

class KidsObjDbDocument {
public:
    std::vector<uint8_t> header;
    std::vector<IdokRecord> records;
    std::unordered_map<uint32_t, size_t> indexByOid;
    bool needsSort = false;
    bool dirty = false;

    bool Parse(const std::vector<uint8_t>& data) {
        records.clear();
        indexByOid.clear();
        needsSort = false;
        dirty = false;
        if (data.size() < 0x1C || std::memcmp(data.data(), "_DOK", 4) != 0) return false;
        uint32_t hdrSz = ReadU32(data.data() + 0x08);
        if (hdrSz < 0x1C || hdrSz > data.size()) hdrSz = 0x1C;
        header.assign(data.data(), data.data() + hdrSz);
        uint32_t estCount = ReadU32(data.data() + 0x10);
        records.reserve(estCount + 128);
        indexByOid.reserve(estCount + 128);

        size_t off = hdrSz;
        while (off + 8 <= data.size()) {
            bool isIdok = std::memcmp(data.data() + off, "IDOK", 4) == 0;
            bool isRdok = !isIdok && std::memcmp(data.data() + off, "RDOK", 4) == 0;
            if (!isIdok && !isRdok) {
                // Scan forward for next DOK0000
                bool found = false;
                for (size_t k = off + 1; k + 8 <= data.size(); k++) {
                    if ((data[k] == 'I' || data[k] == 'R') && std::memcmp(data.data() + k + 1, "DOK0000", 7) == 0) {
                        off = k;
                        found = true;
                        break;
                    }
                }
                if (!found) break;
                continue;
            }
            if (off + 0x14 > data.size()) break;
            uint32_t rsz = ReadU32(data.data() + off + 0x08);
            if (rsz < 0x14 || off + rsz > data.size()) break;

            IdokRecord rec;
            rec.isIdok = isIdok;
            rec.oid    = ReadU32(data.data() + off + 0x0C);
            rec.type   = ReadU32(data.data() + off + 0x10);
            rec.rawBytes.assign(data.data() + off, data.data() + off + rsz);
            if (!indexByOid.count(rec.oid)) {
                if (!records.empty() && records.back().oid > rec.oid) needsSort = true;
                indexByOid[rec.oid] = records.size();
                records.push_back(std::move(rec));
            }
            off = (off + rsz + 3u) & ~size_t(3);
        }
        return !records.empty();
    }

    bool Contains(uint32_t oid) const {
        return indexByOid.count(oid) != 0;
    }

    IdokRecord* Find(uint32_t oid) {
        auto it = indexByOid.find(oid);
        return it != indexByOid.end() ? &records[it->second] : nullptr;
    }

    void Insert(IdokRecord rec) {
        auto it = indexByOid.find(rec.oid);
        if (it != indexByOid.end()) {
            records[it->second] = std::move(rec);
        } else {
            if (!records.empty() && records.back().oid > rec.oid) needsSort = true;
            indexByOid[rec.oid] = records.size();
            records.push_back(std::move(rec));
        }
        dirty = true;
    }

    uint32_t AllocHashedOid(std::string_view seed) const {
        for (int n = 0; n < 10000; n++) {
            std::string s(seed);
            if (n > 0) {
                s += '#';
                s += std::to_string(n);
            }
            uint32_t oid = KatanaHashRaw(s);
            if (oid != 0 && !Contains(oid)) return oid;
        }
        uint32_t seq = 0x0FB00000u;
        while (Contains(seq) || seq == 0) seq++;
        return seq;
    }

    // Merge new/missing/updated records from a loose user override DB (e.g. REDELBE\KIDSSystemResource\CharacterEditor.kidssingletondb)
    void MergeRecordsFrom(const KidsObjDbDocument& other, bool onlyNew) {
        for (const auto& rec : other.records) {
            auto it = indexByOid.find(rec.oid);
            if (it == indexByOid.end()) {
                Insert(rec);
            } else if (!onlyNew) {
                const auto& cur = records[it->second];
                if (cur.rawBytes != rec.rawBytes || rec.dirty) {
                    records[it->second] = rec;
                    dirty = true;
                }
            }
        }
    }

    std::vector<uint8_t> Serialize() {
        if (needsSort) {
            std::sort(records.begin(), records.end(), [](const IdokRecord& a, const IdokRecord& b) {
                return a.oid < b.oid;
            });
            indexByOid.clear();
            for (size_t i = 0; i < records.size(); i++) indexByOid[records[i].oid] = i;
            needsSort = false;
        }

        std::vector<std::vector<uint8_t>> built(records.size());
        size_t total = header.size();
        for (size_t i = 0; i < records.size(); i++) {
            built[i] = records[i].BuildAligned();
            total += built[i].size();
        }
        std::vector<uint8_t> out(total, 0);
        std::memcpy(out.data(), header.data(), header.size());
        size_t pos = header.size();
        for (const auto& b : built) {
            std::memcpy(out.data() + pos, b.data(), b.size());
            pos += b.size();
        }
        WriteU32(out.data() + 0x10, static_cast<uint32_t>(records.size()));
        WriteU32(out.data() + 0x18, static_cast<uint32_t>(out.size()));
        return out;
    }
};

// ---------- MTL / KTID Parsers for non-.dokpatch.json Fallback ----------
inline std::vector<uint32_t> ParseMtlMaterialHashes(const std::vector<uint8_t>& buf) {
    std::vector<uint32_t> out;
    if (buf.size() < 0x10) return out;
    uint32_t numNames = ReadU32(buf.data());
    size_t off = 0x10;
    for (uint32_t i = 0; i < numNames && off + 8 <= buf.size(); i++) {
        uint32_t h = ReadU32(buf.data() + off);
        uint32_t cnt = ReadU32(buf.data() + off + 4);
        off += 8;
        if (off + static_cast<size_t>(cnt) * 4 > buf.size()) break;
        off += static_cast<size_t>(cnt) * 4;
        if (h != 0) out.push_back(h);
    }
    return out;
}

inline std::vector<std::pair<uint32_t, uint32_t>> ParseKtidEntries(const std::vector<uint8_t>& buf) {
    std::vector<std::pair<uint32_t, uint32_t>> out;
    size_t n = buf.size() / 8;
    out.reserve(n);
    for (size_t i = 0; i < n; i++) {
        uint32_t slot = ReadU32(buf.data() + i * 8);
        uint32_t objId = ReadU32(buf.data() + i * 8 + 4);
        out.emplace_back(slot, objId);
    }
    return out;
}

} // namespace r30ext
