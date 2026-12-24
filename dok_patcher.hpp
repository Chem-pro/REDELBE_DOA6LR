#pragma once
#include <atomic>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "katana_types.hpp"
#include "color_mask.hpp"

namespace fs = std::filesystem;

namespace r30ext {

// DOA6 / DOA6LR Singleton & Type / Property constants
namespace KidsIds {
    constexpr uint32_t ScnDbFk     = 0x6D011726u; // ProjectCommonResource.motor.kidsscndb
    constexpr uint32_t CeFk        = 0xB290631Cu; // CharacterEditor.kidssingletondb
    constexpr uint32_t Ce1CommonFk = 0x2082AD97u; // CE1CommonResource.motor.kidsobjdb
    constexpr uint32_t MatEditorFk = 0xD956E4A2u; // MaterialEditor.kidssingletondb

    constexpr uint32_t T_ScnRoot     = 0xDAC911D7u;
    constexpr uint32_t T_CharSetting = 0xD186CEEBu;
    constexpr uint32_t T_MotorChar   = 0xC4B9B28Du;
    constexpr uint32_t T_Dm          = 0xD40B3C8Fu;
    constexpr uint32_t T_Mbe         = 0xA8F14404u;
    constexpr uint32_t T_Tbc         = 0x3059B9C3u;
    constexpr uint32_t T_TexCtx      = 0xFF7DBFD4u;

    constexpr uint32_t P_Scn_NameHashes = 0x8AF6C2ABu; // DOA6: hash(slotName)[] -> P_CosOids
    constexpr uint32_t P_Scn_Names      = 0x4D269345u; // DOA6 & DOA6LR: NUL strings[]
    constexpr uint32_t P_Scn_CosOids    = 0x8F9F2DA6u;
    constexpr uint32_t P_Scn_CharHashA  = 0x1E132334u;
    constexpr uint32_t P_Scn_CharHashB  = 0x4C52FE59u;

    constexpr uint32_t P_Cs_Motor       = 0x68A6F779u;
    constexpr uint32_t P_Cs_Cvn         = 0xB3A1E5AAu;
    constexpr uint32_t P_Cs_Mi          = 0x24C114F6u;

    constexpr uint32_t P_Mc_Dm          = 0x0B6E1578u;
    constexpr uint32_t P_Mc_NameArr     = 0xCEE5DDAEu;
    constexpr uint32_t P_Mc_DefaultMis  = 0x5EDA237Eu;
    constexpr uint32_t P_Mc_Mrnh        = 0x34CF9E5Cu; // interleaved (nameHash, miOid) pairs on DOA6 & DOA6LR

    constexpr uint32_t P_Dm_G1m         = 0x8AB68B3Fu;
    constexpr uint32_t P_Dm_Grp         = 0x3BBFD9A5u;
    constexpr uint32_t P_Dm_Mtl         = 0x7F0DE9A3u;
    constexpr uint32_t P_Dm_Swg         = 0xB4840ACAu;
    constexpr uint32_t P_Dm_Oidex       = 0x8DFD0584u;
    constexpr uint32_t P_Dm_Rigbin      = 0x1B4FF321u;
    constexpr uint32_t P_Dm_Mud         = 0x2B6EB4F6u;

    constexpr uint32_t P_Mbe_TbcObj     = 0xF92C5190u;
    constexpr uint32_t P_Mbe_Shd        = 0x3DDC205Cu;
    constexpr uint32_t P_Mbe_Kts        = 0x0A3D837Bu;
    constexpr uint32_t P_Tbc_Ktid       = 0x7A1E1EF8u;
    constexpr uint32_t P_Tbc_Flag       = 0x8D16812Du;
    constexpr uint32_t P_Tex_G1t        = 0x6C7321D2u;
    constexpr uint32_t P_Tex_Flag       = 0x00200571u;
}

inline std::string NormalizeRelPathLc(std::string_view p) {
    std::string out;
    out.reserve(p.size());
    for (char c : p) {
        if (c == '\\') c = '/';
        if (!out.empty() || c != '/') {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
            out.push_back(c);
        }
    }
    while (!out.empty() && out.back() == '/') out.pop_back();
    return out;
}

inline std::string StripUnderscoresLc(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '_') continue;
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
        out.push_back(c);
    }
    return out;
}

inline std::vector<uint8_t> BuildKtidBytes(const std::vector<std::pair<uint32_t, uint32_t>>& pairs) {
    std::vector<uint8_t> out(pairs.size() * 8u, 0);
    for (size_t i = 0; i < pairs.size(); i++) {
        WriteU32(out.data() + i * 8, pairs[i].first);
        WriteU32(out.data() + i * 8 + 4, pairs[i].second);
    }
    return out;
}

inline void WriteU16(uint8_t* p, uint16_t v) { std::memcpy(p, &v, 2); }

struct G1mTexSlot {
    uint16_t texId = 0;
    uint16_t primary = 0;
    uint16_t physics = 0;
};

inline std::unordered_map<uint32_t, uint32_t> ParseMtlHashToMatIdx(const std::vector<uint8_t>& buf) {
    std::unordered_map<uint32_t, uint32_t> out;
    if (buf.size() < 0x10) return out;
    uint32_t numNames = ReadU32(buf.data());
    size_t off = 0x10;
    for (uint32_t i = 0; i < numNames && off + 8 <= buf.size(); i++) {
        uint32_t h = ReadU32(buf.data() + off);
        uint32_t cnt = ReadU32(buf.data() + off + 4);
        off += 8;
        if (off + static_cast<size_t>(cnt) * 4 > buf.size()) break;
        if (h != 0 && cnt > 0 && !out.count(h)) {
            out[h] = ReadU32(buf.data() + off);
        }
        off += static_cast<size_t>(cnt) * 4;
    }
    return out;
}

inline std::vector<std::vector<G1mTexSlot>> ParseG1mMaterials(const std::vector<uint8_t>& g1m) {
    std::vector<std::vector<G1mTexSlot>> mats;
    if (g1m.size() < 0x18 || std::memcmp(g1m.data(), "_M1G", 4) != 0) return mats;
    uint32_t numChunks = ReadU32(g1m.data() + 0x14);
    size_t pos = ReadU32(g1m.data() + 0x0C);
    for (uint32_t c = 0; c < numChunks && pos + 0x0C <= g1m.size(); c++) {
        uint32_t sig = ReadU32(g1m.data() + pos);
        uint32_t size = ReadU32(g1m.data() + pos + 8);
        if (size < 0x0C || pos + size > g1m.size()) break;
        if (sig == 0x47314D47u && size >= 0x30) { // "G1MG"
            const uint8_t* chunk = g1m.data() + pos;
            uint32_t numSections = ReadU32(chunk + 0x2C);
            size_t sp = 0x30;
            for (uint32_t s = 0; s < numSections && sp + 8 <= size; s++) {
                uint32_t sid = ReadU32(chunk + sp);
                uint32_t ssz = ReadU32(chunk + sp + 4);
                if (ssz < 8 || sp + ssz > size) break;
                if (sid == 0x10002u && ssz >= 12) {
                    const uint8_t* sec = chunk + sp + 8;
                    size_t secLen = ssz - 8;
                    uint32_t matCount = ReadU32(sec);
                    size_t p = 4;
                    mats.reserve(matCount);
                    for (uint32_t m = 0; m < matCount && p + 16 <= secLen; m++) {
                        uint32_t numTex = ReadU32(sec + p + 4);
                        p += 16;
                        std::vector<G1mTexSlot> slots;
                        slots.reserve(numTex);
                        for (uint32_t t = 0; t < numTex && p + 12 <= secLen; t++) {
                            G1mTexSlot sl;
                            sl.texId = ReadU16(sec + p);
                            sl.primary = ReadU16(sec + p + 4);
                            sl.physics = ReadU16(sec + p + 6);
                            slots.push_back(sl);
                            p += 12;
                        }
                        mats.push_back(std::move(slots));
                    }
                    return mats;
                }
                sp += ssz;
            }
            return mats;
        }
        pos += size;
    }
    return mats;
}

inline std::vector<uint16_t> ParseKtsPrimaries(const std::vector<uint8_t>& kts) {
    std::vector<uint16_t> out;
    if (kts.size() < 0x10 || std::memcmp(kts.data(), "GSTK", 4) != 0) return out;
    uint16_t count = ReadU16(kts.data() + 0x08);
    out.reserve(count);
    for (uint16_t i = 0; i < count && 0x10 + static_cast<size_t>(i) * 12 + 8 <= kts.size(); i++) {
        out.push_back(ReadU16(kts.data() + 0x10 + static_cast<size_t>(i) * 12 + 4));
    }
    return out;
}

inline uint16_t KtsPhysicsForCategory(uint16_t primary, uint16_t fallback) {
    switch (primary) {
        case 1:  return 1;
        case 2:  return 59;
        case 3:  return 8;
        case 5:  return 0;
        case 8:  return 0;
        case 19: return 0;
        case 21: return 0;
        case 30: return 30;
        case 37: return 37;
        case 41: return 0;
        case 47: return 47;
        case 55: return 0;
        case 62: return 0;
        default: return fallback;
    }
}

inline std::vector<uint8_t> BuildKtsBytes(const std::vector<G1mTexSlot>& slots) {
    std::vector<uint8_t> buf(0x10 + slots.size() * 12u, 0);
    std::memcpy(buf.data(), "GSTK", 4);
    WriteU16(buf.data() + 0x08, static_cast<uint16_t>(slots.size()));
    WriteU16(buf.data() + 0x0A, 0x0001u);
    WriteU32(buf.data() + 0x0C, 0x00000001u);
    for (size_t i = 0; i < slots.size(); i++) {
        size_t off = 0x10 + i * 12u;
        WriteU32(buf.data() + off, static_cast<uint32_t>(i));
        WriteU16(buf.data() + off + 4, slots[i].primary);
        WriteU16(buf.data() + off + 6, KtsPhysicsForCategory(slots[i].primary, slots[i].physics));
        WriteU16(buf.data() + off + 8, 0x0004u);
        WriteU16(buf.data() + off + 10, 0x0004u);
    }
    return buf;
}

inline std::vector<uint16_t> G1mPrimaries(const std::vector<G1mTexSlot>& slots) {
    std::vector<uint16_t> out;
    out.reserve(slots.size());
    for (const auto& s : slots) out.push_back(s.primary);
    return out;
}

struct ModIniExtraEntry {
    std::string section;  // lowercase section header, e.g. "extra", "extra1", "accessory2"
    std::string slot;     // uppercase slot name, e.g. "MAR_EXTRA_001"
    std::string work;     // uppercase optional work/template slot
    std::string category; // optional category/part, e.g. "Head", "Hips", "Arms", "Legs"
    std::string label;    // optional display name override
};

struct ModIniInfo {
    std::string type = "costume"; // costume, hair, stage, extra/accessory
    std::string cosSlot, cosWork;
    std::string hairSlot, hairWork;
    std::string faceSlot, faceWork;
    std::string extraSlot, extraWork; // first entry mirror for single-extra callers
    std::vector<ModIniExtraEntry> extras;
};

inline bool IsExtraIniSectionName(std::string_view secLc) {
    if (secLc == "extra" || secLc == "accessory") return true;
    std::string_view rest;
    if (secLc.size() > 5 && secLc.substr(0, 5) == "extra") {
        rest = secLc.substr(5);
    } else if (secLc.size() > 9 && secLc.substr(0, 9) == "accessory") {
        rest = secLc.substr(9);
    } else {
        return false;
    }
    if (rest.empty()) return true;
    if (rest[0] >= '0' && rest[0] <= '9') {
        for (char c : rest) {
            if (c < '0' || c > '9') return false;
        }
        return true;
    }
    if ((rest[0] == '_' || rest[0] == '-') && rest.size() > 1) {
        return true;
    }
    return false;
}

inline std::string TrimAscii(std::string_view sv) {
    size_t s = 0, e = sv.size();
    while (s < e && (sv[s] == ' ' || sv[s] == '\t' || sv[s] == '\r' || sv[s] == '\n')) s++;
    while (e > s && (sv[e - 1] == ' ' || sv[e - 1] == '\t' || sv[e - 1] == '\r' || sv[e - 1] == '\n')) e--;
    if (e - s >= 2 && sv[s] == '"' && sv[e - 1] == '"') { s++; e--; }
    return std::string(sv.substr(s, e - s));
}

inline ModIniInfo ParseModIniFile(const fs::path& iniPath) {
    ModIniInfo info;
    std::vector<uint8_t> bytes;
    if (!ReadFileBytes(iniPath, bytes)) return info;
    std::string_view txt(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    if (txt.size() >= 3 && static_cast<uint8_t>(txt[0]) == 0xEF &&
        static_cast<uint8_t>(txt[1]) == 0xBB && static_cast<uint8_t>(txt[2]) == 0xBF) {
        txt.remove_prefix(3);
    }
    std::string section;
    int activeExtraIdx = -1;
    size_t pos = 0;
    while (pos < txt.size()) {
        size_t eol = txt.find('\n', pos);
        if (eol == std::string_view::npos) eol = txt.size();
        std::string line = TrimAscii(txt.substr(pos, eol - pos));
        pos = (eol < txt.size()) ? eol + 1 : eol;
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        if (line.front() == '[' && line.back() == ']') {
            section = ToLowerAscii(TrimAscii(std::string_view(line).substr(1, line.size() - 2)));
            activeExtraIdx = -1;
            if (IsExtraIniSectionName(section)) {
                for (size_t i = 0; i < info.extras.size(); i++) {
                    if (info.extras[i].section == section) {
                        activeExtraIdx = static_cast<int>(i);
                        break;
                    }
                }
                if (activeExtraIdx < 0) {
                    info.extras.push_back(ModIniExtraEntry{ section, {}, {}, {}, {} });
                    activeExtraIdx = static_cast<int>(info.extras.size() - 1);
                }
            }
            continue;
        }
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = ToLowerAscii(TrimAscii(std::string_view(line).substr(0, eq)));
        std::string val = TrimAscii(std::string_view(line).substr(eq + 1));
        if (section == "general" && key == "type") {
            info.type = ToLowerAscii(val);
        } else if (section == "costume") {
            if (key == "slot") info.cosSlot = ToUpperAscii(val);
            else if (key == "work") info.cosWork = ToUpperAscii(val);
        } else if (section == "hair") {
            if (key == "slot") info.hairSlot = ToUpperAscii(val);
            else if (key == "work") info.hairWork = ToUpperAscii(val);
        } else if (section == "face") {
            if (key == "slot") info.faceSlot = ToUpperAscii(val);
            else if (key == "work") info.faceWork = ToUpperAscii(val);
        } else if (activeExtraIdx >= 0) {
            auto& ex = info.extras[static_cast<size_t>(activeExtraIdx)];
            if (key == "slot") ex.slot = ToUpperAscii(val);
            else if (key == "work") ex.work = ToUpperAscii(val);
            else if (key == "category" || key == "part" || key == "group") ex.category = val;
            else if (key == "name" || key == "label") ex.label = val;
        }
    }
    if (!info.extras.empty()) {
        info.extraSlot = info.extras[0].slot;
        info.extraWork = info.extras[0].work;
    }
    return info;
}

// ---------- Lightweight JSON parser for .dokpatch.json ----------
struct JsonValue {
    enum Kind { Null, Bool, Number, String, Array, Object };
    Kind kind = Null;
    int64_t intVal = 0;
    std::string strVal;
    std::vector<JsonValue> arrVal;
    std::vector<std::pair<std::string, JsonValue>> objVal;

    const JsonValue* Get(std::string_view key) const {
        if (kind != Object) return nullptr;
        for (const auto& kv : objVal) {
            if (kv.first == key) return &kv.second;
        }
        return nullptr;
    }

    std::string GetStr(std::string_view key, std::string_view def = {}) const {
        const auto* v = Get(key);
        return (v && v->kind == String) ? v->strVal : std::string(def);
    }

    int GetInt(std::string_view key, int def = 0) const {
        const auto* v = Get(key);
        return (v && v->kind == Number) ? static_cast<int>(v->intVal) : def;
    }

    bool GetBool(std::string_view key, bool def = false) const {
        const auto* v = Get(key);
        if (!v) return def;
        if (v->kind == Bool || v->kind == Number) return v->intVal != 0;
        if (v->kind == String) {
            std::string lc = ToLowerAscii(v->strVal);
            if (lc == "true" || lc == "1") return true;
            if (lc == "false" || lc == "0") return false;
        }
        return def;
    }

    uint32_t GetHexOrU32(std::string_view key, uint32_t def = 0) const {
        const auto* v = Get(key);
        if (!v) return def;
        if (v->kind == Number) return static_cast<uint32_t>(v->intVal);
        if (v->kind == String) {
            uint32_t out = 0;
            if (TryParseHexKtid(v->strVal, out)) return out;
            if (!v->strVal.empty() && std::isdigit(static_cast<unsigned char>(v->strVal[0]))) {
                return static_cast<uint32_t>(std::strtoul(v->strVal.c_str(), nullptr, 10));
            }
        }
        return def;
    }
};

class JsonParser {
    const char* p_;
    const char* end_;

    void SkipWs() {
        while (p_ < end_ && (*p_ == ' ' || *p_ == '\t' || *p_ == '\r' || *p_ == '\n')) p_++;
    }

    static void AppendUtf8(std::string& out, uint32_t cp) {
        if (cp <= 0x7Fu) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FFu) {
            out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp <= 0xFFFFu) {
            out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else {
            out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
    }

    bool ReadHex4(uint32_t& out) {
        if (p_ + 4 > end_) return false;
        uint32_t v = 0;
        for (int i = 0; i < 4; i++) {
            char c = p_[i];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= static_cast<uint32_t>(c - 'A' + 10);
            else return false;
        }
        p_ += 4;
        out = v;
        return true;
    }

    bool ParseString(std::string& out) {
        if (p_ >= end_ || *p_ != '"') return false;
        p_++;
        out.clear();
        while (p_ < end_) {
            char c = *p_++;
            if (c == '"') return true;
            if (c == '\\') {
                if (p_ >= end_) return false;
                char esc = *p_++;
                switch (esc) {
                    case '"': case '\\': case '/': out.push_back(esc); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        uint32_t u1 = 0;
                        if (!ReadHex4(u1)) return false;
                        if (u1 >= 0xD800u && u1 <= 0xDBFFu && p_ + 2 <= end_ && p_[0] == '\\' && p_[1] == 'u') {
                            const char* save = p_;
                            p_ += 2;
                            uint32_t u2 = 0;
                            if (ReadHex4(u2) && u2 >= 0xDC00u && u2 <= 0xDFFFu) {
                                uint32_t cp = 0x10000u + (((u1 - 0xD800u) << 10) | (u2 - 0xDC00u));
                                AppendUtf8(out, cp);
                            } else {
                                p_ = save;
                                AppendUtf8(out, u1);
                            }
                        } else {
                            AppendUtf8(out, u1);
                        }
                        break;
                    }
                    default: out.push_back(esc); break;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool ParseValue(JsonValue& v) {
        SkipWs();
        if (p_ >= end_) return false;
        char c = *p_;
        if (c == '"') {
            v.kind = JsonValue::String;
            return ParseString(v.strVal);
        }
        if (c == '{') {
            p_++;
            v.kind = JsonValue::Object;
            SkipWs();
            if (p_ < end_ && *p_ == '}') { p_++; return true; }
            while (p_ < end_) {
                SkipWs();
                std::string key;
                if (!ParseString(key)) return false;
                SkipWs();
                if (p_ >= end_ || *p_ != ':') return false;
                p_++;
                JsonValue val;
                if (!ParseValue(val)) return false;
                v.objVal.emplace_back(std::move(key), std::move(val));
                SkipWs();
                if (p_ < end_ && *p_ == ',') { p_++; continue; }
                if (p_ < end_ && *p_ == '}') { p_++; return true; }
                return false;
            }
            return false;
        }
        if (c == '[') {
            p_++;
            v.kind = JsonValue::Array;
            SkipWs();
            if (p_ < end_ && *p_ == ']') { p_++; return true; }
            while (p_ < end_) {
                JsonValue elem;
                if (!ParseValue(elem)) return false;
                v.arrVal.push_back(std::move(elem));
                SkipWs();
                if (p_ < end_ && *p_ == ',') { p_++; continue; }
                if (p_ < end_ && *p_ == ']') { p_++; return true; }
                return false;
            }
            return false;
        }
        if (c == 't' && end_ - p_ >= 4 && std::memcmp(p_, "true", 4) == 0) {
            p_ += 4; v.kind = JsonValue::Bool; v.intVal = 1; return true;
        }
        if (c == 'f' && end_ - p_ >= 5 && std::memcmp(p_, "false", 5) == 0) {
            p_ += 5; v.kind = JsonValue::Bool; v.intVal = 0; return true;
        }
        if (c == 'n' && end_ - p_ >= 4 && std::memcmp(p_, "null", 4) == 0) {
            p_ += 4; v.kind = JsonValue::Null; return true;
        }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            v.kind = JsonValue::Number;
            char* next = nullptr;
            v.intVal = std::strtoll(p_, &next, 10);
            if (next == p_) return false;
            p_ = next;
            if (p_ < end_ && (*p_ == '.' || *p_ == 'e' || *p_ == 'E')) {
                while (p_ < end_ && (std::isdigit(static_cast<unsigned char>(*p_)) || *p_ == '.' || *p_ == 'e' || *p_ == 'E' || *p_ == '+' || *p_ == '-')) p_++;
            }
            return true;
        }
        return false;
    }

public:
    static bool Parse(const std::string& text, JsonValue& root) {
        size_t start = 0;
        if (text.size() >= 3 && static_cast<uint8_t>(text[0]) == 0xEF &&
            static_cast<uint8_t>(text[1]) == 0xBB && static_cast<uint8_t>(text[2]) == 0xBF) {
            start = 3;
        }
        JsonParser jp(text.data() + start, text.data() + text.size());
        return jp.ParseValue(root);
    }

private:
    JsonParser(const char* p, const char* e) : p_(p), end_(e) {}
};

// ---------- DokPatch data model ----------
struct DokTexEntry {
    uint32_t oid = 0;
    uint32_t g1tFileKtid = 0;
};

struct DokNewMaterial {
    std::string name;
    uint32_t nameHash = 0;
    uint32_t ktidFileKtid = 0;
    std::string templateSlotName;
    int templateMaterialSlot = -1;
    uint32_t templateMiOid = 0;
};

struct DokPatch {
    std::string sourceLabel;
    std::string slotName;
    std::string slotKind;
    bool isCustomSlot = false;
    bool onlyNewMaterials = false;
    uint32_t cosOid = 0;
    uint32_t renderSettingOid = 0;
    std::string templateSlotName;
    int templateMaterialSlot = -1;
    uint32_t templateMiOid = 0;
    std::vector<DokTexEntry> ceTextures;
    std::vector<DokTexEntry> matTextures;
    std::vector<DokNewMaterial> newMaterials;
};

inline bool ParseDokPatchFile(const fs::path& jsonPath, std::string_view label, DokPatch& out) {
    std::vector<uint8_t> bytes;
    if (!ReadFileBytes(jsonPath, bytes)) return false;
    std::string txt(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    JsonValue root;
    if (!JsonParser::Parse(txt, root) || root.kind != JsonValue::Object) return false;

    out = {};
    out.sourceLabel          = std::string(label);
    out.slotName             = root.GetStr("slotName");
    out.slotKind             = root.GetStr("slotKind");
    out.isCustomSlot         = root.GetBool("isCustomSlot", false);
    out.onlyNewMaterials     = root.GetBool("onlyNewMaterials", false);
    out.cosOid               = root.GetHexOrU32("cosOid");
    out.renderSettingOid     = root.GetHexOrU32("renderSettingOid");
    out.templateSlotName     = root.GetStr("templateSlotName");
    out.templateMaterialSlot = root.GetInt("templateMaterialSlot", -1);
    out.templateMiOid        = root.GetHexOrU32("templateMiOid");

    if (const auto* ceArr = root.Get("ceTextures"); ceArr && ceArr->kind == JsonValue::Array) {
        for (const auto& item : ceArr->arrVal) {
            DokTexEntry t;
            std::string tname = item.GetStr("name");
            t.oid = item.GetHexOrU32("oid");
            if (t.oid == 0 && !tname.empty()) t.oid = KatanaHashRaw(tname);
            t.g1tFileKtid = item.GetHexOrU32("g1tFileKtid");
            if (t.g1tFileKtid == 0) {
                std::string gfn = item.GetStr("g1tFileName");
                if (gfn.empty() && !tname.empty()) gfn = tname + ".g1t";
                ResolvedAsset ra;
                if (!gfn.empty() && TryResolveAssetFile(gfn, ra)) t.g1tFileKtid = ra.fileKtid;
            }
            if (t.oid != 0 && t.g1tFileKtid != 0) out.ceTextures.push_back(t);
        }
    }
    if (const auto* matArr = root.Get("matTextures"); matArr && matArr->kind == JsonValue::Array) {
        for (const auto& item : matArr->arrVal) {
            DokTexEntry t;
            std::string tname = item.GetStr("name");
            t.oid = item.GetHexOrU32("oid");
            if (t.oid == 0 && !tname.empty()) t.oid = KatanaHashRaw(tname);
            t.g1tFileKtid = item.GetHexOrU32("g1tFileKtid");
            if (t.g1tFileKtid == 0) {
                std::string gfn = item.GetStr("g1tFileName");
                if (gfn.empty() && !tname.empty()) gfn = tname + ".g1t";
                ResolvedAsset ra;
                if (!gfn.empty() && TryResolveAssetFile(gfn, ra)) t.g1tFileKtid = ra.fileKtid;
            }
            if (t.oid != 0 && t.g1tFileKtid != 0) out.matTextures.push_back(t);
        }
    }
    if (const auto* nmArr = root.Get("newMaterials"); nmArr && nmArr->kind == JsonValue::Array) {
        for (const auto& item : nmArr->arrVal) {
            DokNewMaterial m;
            m.name                 = item.GetStr("name");
            m.nameHash             = item.GetHexOrU32("nameHash");
            m.ktidFileKtid         = item.GetHexOrU32("ktidFileKtid");
            m.templateSlotName     = item.GetStr("templateSlotName");
            m.templateMaterialSlot = item.GetInt("templateMaterialSlot", -1);
            m.templateMiOid        = item.GetHexOrU32("templateMiOid");
            if (m.nameHash == 0 && !m.name.empty()) m.nameHash = KatanaHashRaw(m.name);
            if (m.ktidFileKtid == 0) {
                std::string kfn = item.GetStr("ktidFileName");
                if (kfn.empty() && !m.name.empty()) kfn = m.name + ".ktid";
                ResolvedAsset ra;
                if (!kfn.empty() && TryResolveAssetFile(kfn, ra)) m.ktidFileKtid = ra.fileKtid;
            }
            if (m.nameHash != 0 && m.ktidFileKtid != 0) out.newMaterials.push_back(std::move(m));
        }
    }
    return true;
}

// ---------- Singleton DB Applier ----------
class DokSet {
public:
    KidsObjDbDocument scn;
    KidsObjDbDocument ce;
    KidsObjDbDocument ce1;
    KidsObjDbDocument mat;

    std::vector<uint8_t> scnIdrkParam, ceIdrkParam, ce1IdrkParam, matIdrkParam;
    uint32_t scnEntryType = 1, ceEntryType = 1, ce1EntryType = 1, matEntryType = 1;

    std::unordered_map<std::string, uint32_t> slotNameToCosOid;

    bool dirtyScn = false;
    bool dirtyCe  = false;
    bool dirtyCe1 = false;
    bool dirtyMat = false;

    void BuildSlotIndex() {
        slotNameToCosOid.clear();
        // DOA6 ScnRoot (0xDAC911D7) has P_Scn_NameHashes (0x8AF6C2AB) + P_Scn_CosOids (0x8F9F2DA6)
        // We store by hash in a separate fast map too!
        hashToCosOid_.clear();
        for (auto& rec : scn.records) {
            if (!rec.isIdok || rec.type != KidsIds::T_ScnRoot) continue;
            auto hashes = rec.ReadU32ArrayProp(KidsIds::P_Scn_NameHashes);
            auto oids   = rec.ReadU32ArrayProp(KidsIds::P_Scn_CosOids);
            size_t n = std::min(hashes.size(), oids.size());
            for (size_t i = 0; i < n; i++) {
                if (hashes[i] != 0 && oids[i] != 0 && !hashToCosOid_.count(hashes[i])) {
                    hashToCosOid_[hashes[i]] = oids[i];
                }
            }
            // DOA6LR fallback: P_Scn_Names (type=1 NUL-separated ASCII strings)
            if (n == 0) {
                if (const auto* namesProp = rec.FindProp(KidsIds::P_Scn_Names); namesProp && namesProp->type == 1 && !namesProp->rawValue.empty()) {
                    const char* s = reinterpret_cast<const char*>(namesProp->rawValue.data());
                    size_t len = namesProp->rawValue.size();
                    size_t pos = 0, idx = 0;
                    while (pos < len && idx < oids.size()) {
                        size_t nul = pos;
                        while (nul < len && s[nul] != '\0') nul++;
                        std::string nm(s + pos, nul - pos);
                        if (!nm.empty() && oids[idx] != 0) {
                            uint32_t h = KatanaHashRaw(nm);
                            if (!hashToCosOid_.count(h)) hashToCosOid_[h] = oids[idx];
                        }
                        pos = nul + 1;
                        idx++;
                    }
                }
            }
        }
    }

    uint32_t LookupSlotCosOid(std::string_view slotName) const {
        if (slotName.empty()) return 0;
        uint32_t h = KatanaHashRaw(slotName);
        auto it = hashToCosOid_.find(h);
        if (it != hashToCosOid_.end()) return it->second;
        return 0;
    }

    uint32_t LookupSlotCosOidByHash(uint32_t slotHash) const {
        auto it = hashToCosOid_.find(slotHash);
        return (it != hashToCosOid_.end()) ? it->second : 0;
    }

    bool AddScnRootEntry(uint32_t slotHash, uint32_t cosOid, const std::string& slotName, uint32_t baseSlotHash = 0) {
        if (slotHash == 0 || cosOid == 0) return false;
        for (auto& rec : scn.records) {
            if (!rec.isIdok || rec.type != KidsIds::T_ScnRoot) continue;
            auto hashes = rec.ReadU32ArrayProp(KidsIds::P_Scn_NameHashes);
            auto oids   = rec.ReadU32ArrayProp(KidsIds::P_Scn_CosOids);
            size_t oldCount = oids.size();
            int origIdx = -1;
            if (baseSlotHash != 0) {
                for (size_t i = 0; i < hashes.size(); i++) {
                    if (hashes[i] == baseSlotHash) { origIdx = static_cast<int>(i); break; }
                }
                if (origIdx < 0) {
                    if (const auto* namesProp = rec.FindProp(KidsIds::P_Scn_Names); namesProp && namesProp->type == 1 && !namesProp->rawValue.empty()) {
                        const char* s = reinterpret_cast<const char*>(namesProp->rawValue.data());
                        size_t len = namesProp->rawValue.size();
                        size_t pos = 0, idx = 0;
                        while (pos < len && idx < oldCount) {
                            size_t nul = pos;
                            while (nul < len && s[nul] != '\0') nul++;
                            std::string nm(s + pos, nul - pos);
                            if (!nm.empty() && KatanaHashRaw(nm) == baseSlotHash) { origIdx = static_cast<int>(idx); break; }
                            pos = nul + 1;
                            idx++;
                        }
                    }
                }
            }
            hashes.push_back(slotHash);
            oids.push_back(cosOid);
            rec.SetU32Array(KidsIds::P_Scn_NameHashes, hashes, 5);
            rec.SetU32Array(KidsIds::P_Scn_CosOids, oids, 5);
            if (origIdx >= 0 && static_cast<size_t>(origIdx) < oldCount) {
                for (uint32_t copyProp : { KidsIds::P_Scn_CharHashA, KidsIds::P_Scn_CharHashB }) {
                    if (const auto* cp = rec.FindProp(copyProp); cp != nullptr) {
                        auto arr = rec.ReadU32ArrayProp(copyProp);
                        if (arr.size() == oldCount) {
                            arr.push_back(arr[static_cast<size_t>(origIdx)]);
                            rec.SetU32Array(copyProp, arr, cp->type);
                        }
                    }
                }
            }
            if (rec.FindProp(KidsIds::P_Scn_Names) != nullptr) {
                rec.AppendNulString(KidsIds::P_Scn_Names, slotName, 1);
            }
            scn.dirty = true;
            dirtyScn = true;
            hashToCosOid_[slotHash] = cosOid;
            return true;
        }
        return false;
    }

    uint32_t CloneRecordSafe(KidsObjDbDocument& dok, uint32_t srcOid, std::string_view seed) {
        auto* src = dok.Find(srcOid);
        if (!src || !src->isIdok) return 0;
        IdokRecord copy = *src;
        uint32_t newOid = dok.AllocHashedOid(seed);
        IdokRecord cloned = copy.Clone(newOid);
        dok.Insert(std::move(cloned));
        return newOid;
    }

    static bool UpsertStaticTexture(KidsObjDbDocument& dok, uint32_t oid, uint32_t g1tFk) {
        if (oid == 0 || g1tFk == 0) return false;
        auto* existing = dok.Find(oid);
        if (!existing) {
            IdokRecord nr;
            nr.isIdok = true;
            nr.oid = oid;
            nr.type = KidsIds::T_TexCtx;
            nr.parsed = true;
            nr.dirty = true;
            nr.SetOrAddU32(KidsIds::P_Tex_G1t, 5, g1tFk);
            nr.SetOrAddU32(KidsIds::P_Tex_Flag, 4, 0);
            dok.Insert(std::move(nr));
            return true;
        }
        if (!existing->isIdok) return false;
        if (existing->ReadU32Prop(KidsIds::P_Tex_G1t) == g1tFk) return false;
        existing->SetOrAddU32(KidsIds::P_Tex_G1t, 5, g1tFk);
        dok.dirty = true;
        return true;
    }

    IdokRecord* TryResolveSlotMbe(std::string_view slotName, int matSlotIdx) {
        if (matSlotIdx < 0 || slotName.empty()) return nullptr;
        uint32_t cosOid = LookupSlotCosOid(slotName);
        if (cosOid == 0) return nullptr;
        auto* csRec = ce1.Find(cosOid);
        if (!csRec || !csRec->isIdok) return nullptr;

        uint32_t rsOid = csRec->ReadU32Prop(KidsIds::P_Cs_Motor);
        if (rsOid != 0) {
            if (auto* rsRec = ce1.Find(rsOid); rsRec && rsRec->isIdok) {
                auto pairs = rsRec->ReadU32ArrayProp(KidsIds::P_Mc_Mrnh);
                if (static_cast<size_t>(matSlotIdx) * 2 + 1 < pairs.size()) {
                    if (auto* m = mat.Find(pairs[static_cast<size_t>(matSlotIdx) * 2 + 1]); m && m->isIdok) return m;
                }
                auto defMis = rsRec->ReadU32ArrayProp(KidsIds::P_Mc_DefaultMis);
                if (static_cast<size_t>(matSlotIdx) < defMis.size()) {
                    if (auto* m = mat.Find(defMis[matSlotIdx]); m && m->isIdok) return m;
                }
            }
        }
        auto csMi = csRec->ReadU32ArrayProp(KidsIds::P_Cs_Mi);
        if (static_cast<size_t>(matSlotIdx) < csMi.size()) {
            if (auto* m = mat.Find(csMi[matSlotIdx]); m && m->isIdok) return m;
        }
        return nullptr;
    }

    struct PatchIsolationCtx {
        bool isolated = false;
        std::string salt;
        const fs::path* gameDir = nullptr;
        const fs::path* filesDir = nullptr;
        RdbDocument* matRdb = nullptr;
        std::unordered_map<uint32_t, fs::path>* externalFileRedirects = nullptr;
        const std::unordered_map<uint32_t, uint32_t>* g1tFkRemap = nullptr;
        const std::unordered_map<uint32_t, uint32_t>* ktsFkRemap = nullptr;
        const std::unordered_map<uint32_t, uint32_t>* ktsFkByNameHash = nullptr;
        const std::unordered_map<uint32_t, uint32_t>* vanillaMbeByKtid = nullptr;
        const std::unordered_map<uint32_t, uint32_t>* vanillaMatByHash = nullptr;
        const std::unordered_set<uint32_t>* ce1OwnedMbes = nullptr;
        const std::vector<uint32_t>* ownedHairMbes = nullptr;
        const std::vector<uint32_t>* ownedRibbonMbes = nullptr;
        const std::unordered_map<uint32_t, uint32_t>* ownedMbeByKts = nullptr;
        const std::unordered_map<uint32_t, std::vector<uint16_t>>* vanillaKtsPrimaries = nullptr;
        const std::unordered_map<uint32_t, std::vector<G1mTexSlot>>* modMatG1mSlots = nullptr;
        const std::unordered_map<uint32_t, std::vector<std::pair<uint32_t, uint32_t>>>* modKtidPairs = nullptr;
        const std::unordered_map<uint32_t, uint32_t>* stemTexOidToPrivG1t = nullptr;
        std::unordered_map<uint32_t, uint32_t> synthKtsByMatHash;
        std::unordered_map<uint32_t, uint32_t> ceTexOidRemap;
        std::unordered_set<uint32_t> ownedCeTexOids;
        std::unordered_map<uint32_t, uint32_t> matTexOidRemap;
        std::unordered_map<uint32_t, uint32_t> matKtidFileRemap;
    };

    IdokRecord* ResolveTemplateMbe(const DokPatch& patch, const DokNewMaterial& m,
                                   const std::vector<uint32_t>& targetPairs,
                                   const std::vector<uint32_t>& targetDefaultMis,
                                   const std::vector<uint32_t>& targetCsMi,
                                   const PatchIsolationCtx* ctx = nullptr) {
        std::string tplSlot = !m.templateSlotName.empty() ? m.templateSlotName : patch.templateSlotName;
        int tplIdx          = m.templateMaterialSlot >= 0 ? m.templateMaterialSlot : patch.templateMaterialSlot;
        uint32_t tplMi      = m.templateMiOid != 0 ? m.templateMiOid : patch.templateMiOid;

        if (m.templateMiOid != 0) {
            if (auto* rec = mat.Find(m.templateMiOid); rec && rec->isIdok) return rec;
        }
        if (!tplSlot.empty() && _stricmp(tplSlot.c_str(), patch.slotName.c_str()) != 0) {
            if (auto* cross = TryResolveSlotMbe(tplSlot, tplIdx)) return cross;
        } else if (tplIdx >= 0) {
            size_t idx = static_cast<size_t>(tplIdx);
            if (idx * 2 + 1 < targetPairs.size()) {
                if (auto* rec = mat.Find(targetPairs[idx * 2 + 1]); rec && rec->isIdok) return rec;
            }
            if (idx < targetDefaultMis.size()) {
                if (auto* rec = mat.Find(targetDefaultMis[idx]); rec && rec->isIdok) return rec;
            }
            if (idx < targetCsMi.size()) {
                if (auto* rec = mat.Find(targetCsMi[idx]); rec && rec->isIdok) return rec;
            }
        }
        if (ctx && ctx->vanillaMbeByKtid && m.ktidFileKtid != 0) {
            if (auto it = ctx->vanillaMbeByKtid->find(m.ktidFileKtid); it != ctx->vanillaMbeByKtid->end()) {
                if (auto* rec = mat.Find(it->second); rec && rec->isIdok) return rec;
            }
        }
        if (ctx && ctx->vanillaMatByHash && m.nameHash != 0) {
            if (auto it = ctx->vanillaMatByHash->find(m.nameHash); it != ctx->vanillaMatByHash->end()) {
                if (auto* rec = mat.Find(it->second); rec && rec->isIdok) return rec;
            }
        }
        // Category- & KTS-aware fallback using strictly ce1-owned template MBEs (never orphan MBEs)
        if (ctx && ctx->modMatG1mSlots && m.nameHash != 0) {
            if (auto itG = ctx->modMatG1mSlots->find(m.nameHash); itG != ctx->modMatG1mSlots->end() && !itG->second.empty()) {
                auto wantPris = G1mPrimaries(itG->second);
                std::string nmLc = ToLowerAscii(m.name);
                bool hasAir = std::find(wantPris.begin(), wantPris.end(), uint16_t(41)) != wantPris.end();
                bool hasShlOrWtm = std::find(wantPris.begin(), wantPris.end(), uint16_t(37)) != wantPris.end() ||
                                   std::find(wantPris.begin(), wantPris.end(), uint16_t(47)) != wantPris.end();
                bool wantsRibbon = hasAir || nmLc.find("ribbon") != std::string::npos ||
                                   nmLc.find("cloth") != std::string::npos || nmLc.find("veil") != std::string::npos ||
                                   nmLc.find("cape") != std::string::npos || nmLc.find("skirt") != std::string::npos;
                bool wantsHair = !wantsRibbon && (hasShlOrWtm || nmLc.find("hair") != std::string::npos ||
                                                  nmLc.find("beard") != std::string::npos || nmLc.find("brow") != std::string::npos);

                auto pickFromPool = [&](const std::vector<uint32_t>* pool) -> IdokRecord* {
                    if (!pool || pool->empty()) return nullptr;
                    if (ctx->vanillaKtsPrimaries) {
                        for (uint32_t candOid : *pool) {
                            auto* rec = mat.Find(candOid);
                            if (!rec || !rec->isIdok) continue;
                            uint32_t ktsFk = rec->ReadU32Prop(KidsIds::P_Mbe_Kts);
                            if (auto itK = ctx->vanillaKtsPrimaries->find(ktsFk); itK != ctx->vanillaKtsPrimaries->end()) {
                                if (itK->second == wantPris) return rec;
                            }
                        }
                    }
                    for (uint32_t candOid : *pool) {
                        if (auto* rec = mat.Find(candOid); rec && rec->isIdok) return rec;
                    }
                    return nullptr;
                };

                if (wantsRibbon) {
                    if (auto* r = pickFromPool(ctx->ownedRibbonMbes)) return r;
                }
                if (wantsHair) {
                    if (auto* r = pickFromPool(ctx->ownedHairMbes)) return r;
                }
                if (ctx->ownedMbeByKts && ctx->vanillaKtsPrimaries) {
                    for (const auto& kv : *ctx->vanillaKtsPrimaries) {
                        if (kv.second != wantPris) continue;
                        if (auto itM = ctx->ownedMbeByKts->find(kv.first); itM != ctx->ownedMbeByKts->end()) {
                            if (auto* rec = mat.Find(itM->second); rec && rec->isIdok) return rec;
                        }
                    }
                }
            }
        }
        if (tplMi != 0) {
            if (auto* rec = mat.Find(tplMi); rec && rec->isIdok) return rec;
        }
        if (!tplSlot.empty() && tplIdx >= 0) {
            if (auto* byName = TryResolveSlotMbe(tplSlot, tplIdx)) return byName;
        }
        if (ctx && ctx->ce1OwnedMbes && !ctx->ce1OwnedMbes->empty()) {
            for (auto& r : mat.records) {
                if (r.isIdok && r.type == KidsIds::T_Mbe &&
                    r.FindProp(KidsIds::P_Mbe_TbcObj) != nullptr &&
                    ctx->ce1OwnedMbes->count(r.oid))
                    return &r;
            }
        }
        for (auto& r : mat.records) {
            if (r.isIdok && r.type == KidsIds::T_Mbe && r.FindProp(KidsIds::P_Mbe_TbcObj) != nullptr)
                return &r;
        }
        return nullptr;
    }

    bool AppendMaterialSlots(IdokRecord* csRec, IdokRecord* rsRec,
                             std::vector<uint32_t> curNameHashes,
                             std::vector<uint32_t> curDefaultMis,
                             std::vector<uint32_t> curPairs,
                             std::vector<uint32_t> curCsMi,
                             uint32_t curPalCnt, int oldSlotCount, bool resetPalToOne,
                             const std::vector<std::pair<uint32_t, uint32_t>>& addedPairs) {
        if (!csRec || !rsRec || addedPairs.empty()) return false;
        bool hasNameArr = (rsRec->FindProp(KidsIds::P_Mc_NameArr) != nullptr && !curNameHashes.empty());
        if (rsRec->FindProp(KidsIds::P_Mc_Mrnh) != nullptr || !hasNameArr) {
            for (const auto& pr : addedPairs) {
                curPairs.push_back(pr.first);
                curPairs.push_back(pr.second);
            }
            rsRec->SetU32Array(KidsIds::P_Mc_Mrnh, curPairs, 5);
        }
        if (rsRec->FindProp(KidsIds::P_Mc_NameArr) != nullptr) {
            for (const auto& pr : addedPairs) curNameHashes.push_back(pr.first);
            rsRec->SetU32Array(KidsIds::P_Mc_NameArr, curNameHashes, 5);
        }
        if (rsRec->FindProp(KidsIds::P_Mc_DefaultMis) != nullptr) {
            for (const auto& pr : addedPairs) curDefaultMis.push_back(pr.second);
            rsRec->SetU32Array(KidsIds::P_Mc_DefaultMis, curDefaultMis, 5);
        }
        if (curPalCnt == 0 || resetPalToOne) {
            csRec->SetOrAddU32(KidsIds::P_Cs_Cvn, 5, 1u);
        }
        if (csRec->FindProp(KidsIds::P_Cs_Mi) != nullptr || oldSlotCount == 0) {
            int addN = static_cast<int>(addedPairs.size());
            int newSlotCount = oldSlotCount + addN;
            int palBase = std::max(1, static_cast<int>(curPalCnt));
            int actualPals = (oldSlotCount > 0 && !curCsMi.empty())
                ? std::max(palBase, static_cast<int>(curCsMi.size()) / oldSlotCount)
                : palBase;
            std::vector<uint32_t> widened(static_cast<size_t>(actualPals) * newSlotCount, 0u);
            for (int pal = 0; pal < actualPals; pal++) {
                int srcOff = pal * oldSlotCount;
                int dstOff = pal * newSlotCount;
                int avail = static_cast<int>(curCsMi.size()) - srcOff;
                int copyCount = oldSlotCount > 0 ? std::min(oldSlotCount, std::max(0, avail)) : 0;
                for (int k = 0; k < copyCount; k++) widened[dstOff + k] = curCsMi[srcOff + k];
                if (pal == 0) {
                    for (int k = 0; k < addN; k++) widened[dstOff + oldSlotCount + k] = addedPairs[k].second;
                }
            }
            csRec->SetU32Array(KidsIds::P_Cs_Mi, widened, 5);
        }
        rsRec->SetOrAddU32(0x6AB12F24u, 5, 1u);
        if (resetPalToOne) {
            if (auto* dmPtr = ce.Find(rsRec->ReadU32Prop(KidsIds::P_Mc_Dm)); dmPtr && dmPtr->isIdok) {
                dmPtr->SetOrAddU32(0x45883D02u, 5, 1u);
                ce.dirty = true;
                dirtyCe = true;
            }
        }
        ce1.dirty = true;
        dirtyCe1 = true;
        return true;
    }

    static std::vector<std::pair<uint32_t, uint32_t>> ParseAndRemapKtidPairs(
        const std::vector<std::pair<uint32_t, uint32_t>>& pairs,
        KidsObjDbDocument& texDok,
        std::unordered_map<uint32_t, uint32_t>* texOidRemap,
        const std::unordered_map<uint32_t, uint32_t>* g1tFkRemap,
        std::string_view privSalt,
        bool forceCloneAll,
        bool& dokDirty,
        bool& anyRemapped,
        const std::unordered_map<uint32_t, uint32_t>* texOidToPrivG1t = nullptr)
    {
        anyRemapped = false;
        std::vector<std::pair<uint32_t, uint32_t>> out;
        out.reserve(pairs.size());
        for (const auto& pr : pairs) {
            uint32_t objId = pr.second;
            if (objId != 0 && texOidRemap) {
                auto itR = texOidRemap->find(objId);
                if (itR != texOidRemap->end()) {
                    objId = itR->second;
                    anyRemapped = true;
                } else {
                    auto* tr = texDok.Find(objId);
                    uint32_t curG1t = (tr && tr->isIdok) ? tr->ReadU32Prop(KidsIds::P_Tex_G1t) : 0;
                    uint32_t mappedG1t = 0;
                    if (g1tFkRemap) {
                        auto itG = g1tFkRemap->find(curG1t);
                        if (itG != g1tFkRemap->end()) mappedG1t = itG->second;
                    }
                    // Fallback by semantic TexCtx OID so DOA6LR-deduplicated textures (e.g.
                    // CRICOS033_a01_kidsnmh repointed to AYACOS033_a01_kidsnmh) still bind.
                    if (mappedG1t == 0 && texOidToPrivG1t) {
                        auto itT = texOidToPrivG1t->find(objId);
                        if (itT != texOidToPrivG1t->end()) mappedG1t = itT->second;
                    }
                    if (mappedG1t != 0 || (forceCloneAll && tr && tr->isIdok)) {
                        uint32_t finalG1t = (mappedG1t != 0) ? mappedG1t : curG1t;
                        char seed[256];
                        std::snprintf(seed, sizeof(seed), "PRV:MTX:%.*s:0x%08x",
                                      static_cast<int>(privSalt.size()), privSalt.data(), objId);
                        uint32_t privTexOid = texDok.AllocHashedOid(seed);
                        if (tr && tr->isIdok) {
                            IdokRecord clonedTex = tr->Clone(privTexOid);
                            clonedTex.SetOrAddU32(KidsIds::P_Tex_G1t, 5, finalG1t);
                            texDok.Insert(std::move(clonedTex));
                        } else {
                            UpsertStaticTexture(texDok, privTexOid, finalG1t);
                        }
                        dokDirty = true;
                        (*texOidRemap)[objId] = privTexOid;
                        objId = privTexOid;
                        anyRemapped = true;
                    }
                }
            }
            out.emplace_back(pr.first, objId);
        }
        return out;
    }

    static bool EmitPrivateKtidFile(RdbDocument& rdb, RnkDocument* rnk, bool hasRnk, bool& rnkDirty,
                                    const fs::path& filesDir,
                                    std::unordered_map<uint32_t, fs::path>& extRedirects,
                                    uint32_t& outFk, std::string_view seed, std::string_view ktidName,
                                    const std::vector<std::pair<uint32_t, uint32_t>>& pairs) {
        std::vector<uint8_t> raw = BuildKtidBytes(pairs);
        uint32_t fk = outFk;
        if (fk == 0) fk = rdb.AllocPrivateFileId(seed);
        rdb.UpsertExternal(fk, 0x8E39AA37u, raw.size());
        auto it = rdb.byFileId.find(fk);
        if (it == rdb.byFileId.end()) return false;
        const auto& ie = rdb.entries[it->second];
        auto wrapped = BuildUncompressedIdrkFile(raw.data(), raw.size(), fk, ie.typeId, ie.entryType, ie.paramBytes);
        char fname[32];
        std::snprintf(fname, sizeof(fname), "0x%08x.file", fk);
        fs::path outPath = filesDir / fname;
        if (!WriteFileBytes(outPath, wrapped.data(), wrapped.size())) return false;
        extRedirects[fk] = outPath;
        if (hasRnk && rnk && !ktidName.empty()) {
            ResolvedAsset ra;
            ra.fileKtid = fk;
            ra.typeKtid = 0x8E39AA37u;
            ra.ext = "ktid";
            ra.stem = std::string(ktidName);
            ra.isNamed = true;
            if (rnk->AddAssetIfMissing(ra)) rnkDirty = true;
        }
        outFk = fk;
        return true;
    }

    static bool EmitPrivateKtsFile(RdbDocument& rdb,
                                   const fs::path& filesDir,
                                   std::unordered_map<uint32_t, fs::path>& extRedirects,
                                   uint32_t& outFk, std::string_view seed,
                                   const std::vector<G1mTexSlot>& slots) {
        std::vector<uint8_t> raw = BuildKtsBytes(slots);
        uint32_t fk = outFk;
        if (fk == 0) fk = rdb.AllocPrivateFileId(seed);
        rdb.UpsertExternal(fk, 0xED410290u, raw.size());
        auto it = rdb.byFileId.find(fk);
        if (it == rdb.byFileId.end()) return false;
        const auto& ie = rdb.entries[it->second];
        auto wrapped = BuildUncompressedIdrkFile(raw.data(), raw.size(), fk, ie.typeId, ie.entryType, ie.paramBytes);
        char fname[32];
        std::snprintf(fname, sizeof(fname), "0x%08x.file", fk);
        fs::path outPath = filesDir / fname;
        if (!WriteFileBytes(outPath, wrapped.data(), wrapped.size())) return false;
        extRedirects[fk] = outPath;
        outFk = fk;
        return true;
    }

    void ApplyDokPatchTextures(const DokPatch& patch, PatchIsolationCtx* ctx, int& ceAdded, int& matTexAdded) {
        const bool isolate = (ctx && ctx->isolated);
        auto mapG1t = [&](uint32_t fk) -> uint32_t {
            if (ctx && ctx->g1tFkRemap) {
                auto it = ctx->g1tFkRemap->find(fk);
                if (it != ctx->g1tFkRemap->end()) return it->second;
            }
            return fk;
        };

        for (const auto& t : patch.ceTextures) {
            uint32_t targetG1t = mapG1t(t.g1tFileKtid);
            if (!isolate) {
                if (UpsertStaticTexture(ce, t.oid, targetG1t)) {
                    dirtyCe = true;
                    ceAdded++;
                }
            } else {
                // Always allocate a private CE TexCtx OID so mod ceTextures can never
                // shadow vanilla MaterialEditor OIDs (KTGL resolves CE over MAT globally)
                // or collide with other mods' custom CE OIDs.
                uint32_t oid = t.oid;
                if (auto it = ctx->ceTexOidRemap.find(oid); it != ctx->ceTexOidRemap.end()) {
                    oid = it->second;
                } else {
                    uint32_t attempt = 0;
                    do {
                        char seed[256];
                        if (attempt == 0)
                            std::snprintf(seed, sizeof(seed), "PRV:CE:%s:0x%08x", ctx->salt.c_str(), t.oid);
                        else
                            std::snprintf(seed, sizeof(seed), "PRV:CE:%s:0x%08x#%u", ctx->salt.c_str(), t.oid, attempt);
                        oid = ce.AllocHashedOid(seed);
                        attempt++;
                    } while (mat.Contains(oid) && attempt < 10000);
                    ctx->ceTexOidRemap[t.oid] = oid;
                }
                if (UpsertStaticTexture(ce, oid, targetG1t)) {
                    dirtyCe = true;
                    ceAdded++;
                }
                ctx->ownedCeTexOids.insert(oid);
            }
        }
        for (const auto& t : patch.matTextures) {
            uint32_t targetG1t = mapG1t(t.g1tFileKtid);
            if (!isolate) {
                if (UpsertStaticTexture(mat, t.oid, targetG1t)) {
                    dirtyMat = true;
                    matTexAdded++;
                }
            } else {
                uint32_t oid = t.oid;
                auto it = ctx->matTexOidRemap.find(t.oid);
                if (it != ctx->matTexOidRemap.end()) {
                    oid = it->second;
                } else {
                    char seed[256];
                    std::snprintf(seed, sizeof(seed), "PRV:MT:%s:0x%08x", ctx->salt.c_str(), t.oid);
                    oid = mat.AllocHashedOid(seed);
                    ctx->matTexOidRemap[t.oid] = oid;
                }
                if (UpsertStaticTexture(mat, oid, targetG1t)) {
                    dirtyMat = true;
                    matTexAdded++;
                }
            }
        }
    }

    bool ApplyDokPatchEx(const DokPatch& patch, PatchIsolationCtx* ctx, std::string& logMsg,
                         bool applyTextures = true, int preCeAdded = 0, int preMatTexAdded = 0) {
        int ceAdded = preCeAdded, matTexAdded = preMatTexAdded, matsAdded = 0, matsUpdated = 0;
        const bool isolate = (ctx && ctx->isolated);

        if (applyTextures) {
            ApplyDokPatchTextures(patch, ctx, ceAdded, matTexAdded);
        }

        if (!patch.newMaterials.empty()) {
            uint32_t cosOid = LookupSlotCosOid(patch.slotName);
            if (cosOid == 0) cosOid = patch.cosOid;
            auto* csRec = ce1.Find(cosOid);
            if (!csRec || !csRec->isIdok) {
                char buf[256];
                std::snprintf(buf, sizeof(buf), "SKIP newMaterials for '%s' (cosOid 0x%08x not found)",
                              patch.slotName.c_str(), cosOid);
                logMsg = buf;
                return (ceAdded + matTexAdded) > 0;
            }

            uint32_t rsOid = csRec->ReadU32Prop(KidsIds::P_Cs_Motor);
            if (rsOid == 0) rsOid = patch.renderSettingOid;
            auto* rsRec = ce1.Find(rsOid);
            if (!rsRec || !rsRec->isIdok) {
                char buf[256];
                std::snprintf(buf, sizeof(buf), "SKIP newMaterials for '%s' (rsOid 0x%08x not found)",
                              patch.slotName.c_str(), rsOid);
                logMsg = buf;
                return (ceAdded + matTexAdded) > 0;
            }

            auto curNameHashes = rsRec->ReadU32ArrayProp(KidsIds::P_Mc_NameArr);
            auto curDefaultMis = rsRec->ReadU32ArrayProp(KidsIds::P_Mc_DefaultMis);
            auto curPairs      = rsRec->ReadU32ArrayProp(KidsIds::P_Mc_Mrnh);
            auto curCsMi       = csRec->ReadU32ArrayProp(KidsIds::P_Cs_Mi);
            uint32_t curPalCnt = csRec->ReadU32Prop(KidsIds::P_Cs_Cvn);

            int oldSlotCount = !curNameHashes.empty() ? static_cast<int>(curNameHashes.size())
                             : !curDefaultMis.empty() ? static_cast<int>(curDefaultMis.size())
                             : (curPairs.size() >= 2 ? static_cast<int>(curPairs.size() / 2) : 0);

            bool resetPalToOne = false;
            if (isolate && patch.onlyNewMaterials && !patch.newMaterials.empty()) {
                curNameHashes.clear();
                curDefaultMis.clear();
                curPairs.clear();
                curCsMi.clear();
                curPalCnt = 1;
                oldSlotCount = 0;
                resetPalToOne = true;
            }

            auto resolvePrivateMatKtid = [&](const DokNewMaterial& m) -> uint32_t {
                uint32_t ktidFk = m.ktidFileKtid;
                if (!isolate || !ctx->matRdb || !ctx->filesDir || !ctx->externalFileRedirects) return ktidFk;
                if (auto itF = ctx->matKtidFileRemap.find(ktidFk); itF != ctx->matKtidFileRemap.end()) {
                    return itF->second;
                }
                const std::vector<std::pair<uint32_t, uint32_t>>* srcPairs = nullptr;
                std::vector<std::pair<uint32_t, uint32_t>> extracted;
                if (ctx->modKtidPairs) {
                    auto itP = ctx->modKtidPairs->find(ktidFk);
                    if (itP != ctx->modKtidPairs->end()) srcPairs = &itP->second;
                }
                if (!srcPairs && ctx->gameDir) {
                    std::vector<uint8_t> raw;
                    if (ctx->matRdb->ExtractPayload(*ctx->gameDir, "MaterialEditor.rdb", ktidFk, raw)) {
                        extracted = ParseKtidEntries(raw);
                        srcPairs = &extracted;
                    }
                }
                if (!srcPairs || srcPairs->empty()) return ktidFk;
                bool anyRemapped = false;
                auto remapped = ParseAndRemapKtidPairs(
                    *srcPairs, mat, &ctx->matTexOidRemap, ctx->g1tFkRemap, ctx->salt, false, dirtyMat, anyRemapped,
                    ctx->stemTexOidToPrivG1t);
                bool hasModKtid = (ctx->modKtidPairs && ctx->modKtidPairs->count(ktidFk) > 0);
                if (!anyRemapped && !hasModKtid) return ktidFk;
                uint32_t privFk = 0;
                char seed[256];
                std::snprintf(seed, sizeof(seed), "PRV:MK:%s:0x%08x", ctx->salt.c_str(), ktidFk);
                if (EmitPrivateKtidFile(*ctx->matRdb, nullptr, false, dirtyMat, *ctx->filesDir,
                                        *ctx->externalFileRedirects, privFk, seed, {}, remapped)) {
                    ctx->matKtidFileRemap[ktidFk] = privFk;
                    return privFk;
                }
                return ktidFk;
            };

            auto remapMbeKts = [&](IdokRecord* pm, const DokNewMaterial& m) {
                if (!pm || !isolate) return;
                uint32_t curKts = pm->ReadU32Prop(KidsIds::P_Mbe_Kts);
                if (ctx->ktsFkRemap) {
                    if (auto it = ctx->ktsFkRemap->find(curKts); it != ctx->ktsFkRemap->end()) {
                        pm->SetOrAddU32(KidsIds::P_Mbe_Kts, 5, it->second);
                        return;
                    }
                }
                if (ctx->ktsFkByNameHash && m.nameHash != 0) {
                    if (auto it = ctx->ktsFkByNameHash->find(m.nameHash); it != ctx->ktsFkByNameHash->end()) {
                        pm->SetOrAddU32(KidsIds::P_Mbe_Kts, 5, it->second);
                        return;
                    }
                }
                if (ctx->modMatG1mSlots && m.nameHash != 0 && ctx->matRdb && ctx->filesDir && ctx->externalFileRedirects) {
                    if (auto itG = ctx->modMatG1mSlots->find(m.nameHash); itG != ctx->modMatG1mSlots->end() && !itG->second.empty()) {
                        auto wantPris = G1mPrimaries(itG->second);
                        if (ctx->vanillaKtsPrimaries) {
                            if (auto itC = ctx->vanillaKtsPrimaries->find(curKts); itC != ctx->vanillaKtsPrimaries->end() && itC->second == wantPris) {
                                return; // template KTS already matches G1M slot layout exactly
                            }
                            for (const auto& kv : *ctx->vanillaKtsPrimaries) {
                                if (kv.second == wantPris) {
                                    pm->SetOrAddU32(KidsIds::P_Mbe_Kts, 5, kv.first);
                                    return;
                                }
                            }
                        }
                        if (auto itS = ctx->synthKtsByMatHash.find(m.nameHash); itS != ctx->synthKtsByMatHash.end()) {
                            pm->SetOrAddU32(KidsIds::P_Mbe_Kts, 5, itS->second);
                            return;
                        }
                        uint32_t privKts = 0;
                        char seed[256];
                        std::snprintf(seed, sizeof(seed), "PRV:SKTS:%s:0x%08x", ctx->salt.c_str(), m.nameHash);
                        if (EmitPrivateKtsFile(*ctx->matRdb, *ctx->filesDir, *ctx->externalFileRedirects,
                                               privKts, seed, itG->second)) {
                            ctx->synthKtsByMatHash[m.nameHash] = privKts;
                            pm->SetOrAddU32(KidsIds::P_Mbe_Kts, 5, privKts);
                        }
                    }
                }
            };

            std::vector<std::pair<uint32_t, uint32_t>> addedPairs;
            for (const auto& m : patch.newMaterials) {
                uint32_t effectiveKtidFk = resolvePrivateMatKtid(m);
                uint32_t existingMi = 0;
                for (size_t i = 0; i < curNameHashes.size() && i < curDefaultMis.size(); i++) {
                    if (curNameHashes[i] == m.nameHash && curDefaultMis[i] != 0) {
                        existingMi = curDefaultMis[i];
                        break;
                    }
                }
                if (existingMi == 0) {
                    for (size_t i = 0; i + 1 < curPairs.size(); i += 2) {
                        if (curPairs[i] == m.nameHash && curPairs[i + 1] != 0) {
                            existingMi = curPairs[i + 1];
                            break;
                        }
                    }
                }
                if (existingMi != 0) {
                    if (auto* miRec = mat.Find(existingMi); miRec && miRec->isIdok) {
                        uint32_t tbcOid = miRec->ReadU32Prop(KidsIds::P_Mbe_TbcObj);
                        auto* tbcRec = mat.Find(tbcOid);
                        if (tbcRec && tbcRec->isIdok) {
                            if (isolate) {
                                // Never mutate shared vanilla T_Mbe/T_Tbc: clone into private records for this slot
                                char seedBuf[256];
                                std::snprintf(seedBuf, sizeof(seedBuf), "PRV:TBC:%s:%s:0x%08x",
                                              ctx->salt.c_str(), m.name.c_str(), effectiveKtidFk);
                                uint32_t privTbc = CloneRecordSafe(mat, tbcOid, seedBuf);
                                if (auto* pt = mat.Find(privTbc)) {
                                    pt->SetOrAddU32(KidsIds::P_Tbc_Ktid, 5, effectiveKtidFk);
                                }
                                std::snprintf(seedBuf, sizeof(seedBuf), "PRV:MI:%s:%s:0x%08x",
                                              ctx->salt.c_str(), m.name.c_str(), privTbc);
                                uint32_t privMi = CloneRecordSafe(mat, existingMi, seedBuf);
                                if (auto* pm = mat.Find(privMi)) {
                                    pm->SetOrAddU32(KidsIds::P_Mbe_TbcObj, 5, privTbc);
                                    remapMbeKts(pm, m);
                                }
                                for (auto& v : curDefaultMis) if (v == existingMi) v = privMi;
                                for (size_t i = 0; i + 1 < curPairs.size(); i += 2) {
                                    if (curPairs[i + 1] == existingMi) curPairs[i + 1] = privMi;
                                }
                                for (auto& v : curCsMi) if (v == existingMi) v = privMi;
                                rsRec->SetU32Array(KidsIds::P_Mc_DefaultMis, curDefaultMis, 5);
                                rsRec->SetU32Array(KidsIds::P_Mc_Mrnh, curPairs, 5);
                                csRec->SetU32Array(KidsIds::P_Cs_Mi, curCsMi, 5);
                                ce1.dirty = true; dirtyCe1 = true;
                                mat.dirty = true; dirtyMat = true;
                                matsUpdated++;
                            } else if (tbcRec->ReadU32Prop(KidsIds::P_Tbc_Ktid) != effectiveKtidFk) {
                                tbcRec->SetOrAddU32(KidsIds::P_Tbc_Ktid, 5, effectiveKtidFk);
                                mat.dirty = true;
                                dirtyMat = true;
                                matsUpdated++;
                            }
                            continue;
                        }
                    }
                }

                // Always allocate a fresh template pointer AFTER previous inserts because
                // mat.Insert() might reallocate mat.records vector!
                auto* tplMbe = ResolveTemplateMbe(patch, m, curPairs, curDefaultMis, curCsMi, ctx);
                if (!tplMbe) continue;
                IdokRecord tplCopy = *tplMbe;

                char seedBuf[256];
                std::snprintf(seedBuf, sizeof(seedBuf), "TBC:%s:%s:0x%08x",
                              isolate ? ctx->salt.c_str() : "", m.name.c_str(), effectiveKtidFk);
                uint32_t tbcOid = mat.AllocHashedOid(seedBuf);

                IdokRecord tbcRec;
                tbcRec.isIdok = true;
                tbcRec.oid = tbcOid;
                tbcRec.type = KidsIds::T_Tbc;
                tbcRec.parsed = true;
                tbcRec.dirty = true;
                tbcRec.SetOrAddU32(KidsIds::P_Tbc_Ktid, 5, effectiveKtidFk);
                tbcRec.SetOrAddU32(KidsIds::P_Tbc_Flag, 5, 0);
                mat.Insert(std::move(tbcRec));

                std::snprintf(seedBuf, sizeof(seedBuf), "MI:%s:%s:0x%08x",
                              isolate ? ctx->salt.c_str() : "", m.name.c_str(), tbcOid);
                uint32_t miOid = mat.AllocHashedOid(seedBuf);
                IdokRecord clonedMbe = tplCopy.Clone(miOid);
                clonedMbe.SetOrAddU32(KidsIds::P_Mbe_TbcObj, 5, tbcOid);
                remapMbeKts(&clonedMbe, m);
                mat.Insert(std::move(clonedMbe));
                dirtyMat = true;

                addedPairs.emplace_back(m.nameHash, miOid);
                matsAdded++;
            }

            if (!addedPairs.empty()) {
                rsRec = ce1.Find(rsOid);
                csRec = ce1.Find(cosOid);
                AppendMaterialSlots(csRec, rsRec,
                                    std::move(curNameHashes), std::move(curDefaultMis),
                                    std::move(curPairs), std::move(curCsMi),
                                    curPalCnt, oldSlotCount, resetPalToOne, addedPairs);
            }
        }

        char buf[256];
        std::snprintf(buf, sizeof(buf), "slot='%s': +%d ceTex, +%d matTex, +%d newMats, ~%d updMats",
                      patch.slotName.c_str(), ceAdded, matTexAdded, matsAdded, matsUpdated);
        logMsg = buf;
        return (ceAdded + matTexAdded + matsAdded + matsUpdated) > 0;
    }

    bool ApplyDokPatch(const DokPatch& patch, std::string& logMsg) {
        return ApplyDokPatchEx(patch, nullptr, logMsg);
    }

private:
    std::unordered_map<uint32_t, uint32_t> hashToCosOid_;
};

// ---------- Active Layer2 Mod & Virtual RDB/Singleton Cache Builder ----------
inline uint64_t Fnv1a64Update(uint64_t h, const void* data, size_t n) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < n; i++) {
        h ^= p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

inline uint64_t Fnv1a64Str(uint64_t h, const std::string& s) {
    h = Fnv1a64Update(h, s.data(), s.size());
    uint8_t sep = '|';
    return Fnv1a64Update(h, &sep, 1);
}

struct ModAssetFile {
    fs::path path;
    std::string leaf;
    ResolvedAsset resolved;
    uint64_t size = 0;
};

struct ColorFolderPreset {
    int index = 0;       // 1-based from "XX_" prefix (or sequential if unnumbered)
    std::string dirName; // exact subfolder name under Colors/
    std::string name;    // display name
    std::unordered_map<std::string, fs::path> g1tOverridesLc; // lower(leaf) -> path
};

struct ActiveLayer2Mod {
    std::string relFolder; // relative to Layer2/, normalized forward slash lowercase key stored in relNorm
    std::string relNorm;
    fs::path modRoot;
    ModIniInfo ini;
    cmask::ColorMaskConfig colorMask;
    std::vector<ColorFolderPreset> colorFolders;
    std::vector<ModAssetFile> charAssets;
    std::vector<ModAssetFile> matAssets;
    std::vector<ModAssetFile> kidsAssets;
    std::vector<ModAssetFile> field4Assets;
    std::vector<ModAssetFile> rrpAssets;
    std::vector<fs::path> dokPatchFiles;
};

struct VirtualIdrkEntry {
    fs::path rawPath;
    uint32_t fileId = 0;
    uint32_t typeId = 0;
    uint32_t entryType = 0;
    std::vector<uint8_t> paramBytes;
    std::vector<uint8_t> idrkPrefix; // cached IDRK0000 header without payload
};

struct ModColorInfo {
    int index = 0; // 1-based from [Color.K]
    std::string name;
    uint32_t swatchRgb = 0x808080u;
    std::unordered_map<uint32_t, uint32_t> privSlots; // origSlotHash -> privSlotHash for this color
    std::unordered_map<std::string, uint32_t> colorG1tFks; // lower(base mat leaf) -> synthesized cache G1T privFk
};

struct ModLiveScratchSlot {
    std::unordered_map<uint32_t, uint32_t> privSlots; // origSlotHash -> scratch privSlotHash
    std::unordered_map<std::string, uint32_t> colorG1tFks; // lower(base mat leaf) -> scratch cache G1T privFk
};

struct CacheBuildResult {
    bool ok = false;
    bool rebuilt = false;
    std::unordered_map<std::string, fs::path> rdbRedirects;      // lowercase "materialeditor.rdb" -> cached .rdb path
    std::unordered_map<uint32_t, fs::path> externalFileRedirects; // fk -> cached data\0x<fk>.file path
    std::unordered_map<uint32_t, VirtualIdrkEntry> virtualIdrkFiles; // fk -> zero-copy mod asset + IDRK prefix template
    std::unordered_set<std::string> hiddenKidsLooseNamesLc;       // lowercase names in REDELBE\KIDSSystemResource merged by us
    std::unordered_map<std::string, std::unordered_map<uint32_t, uint32_t>> modPrivateSlots; // relNorm -> (origSlotHash -> privSlotHash)
    std::unordered_map<std::string, std::vector<ModColorInfo>> modColors; // relNorm -> [Color.1..N]
    std::unordered_map<std::string, std::array<ModLiveScratchSlot, 2>> modLiveScratch; // relNorm -> P1/P2 live scratch slots
    std::unordered_map<uint32_t, uint32_t> privToOrigSlot;                                   // privSlotHash -> origSlotHash
    std::unordered_map<std::string, std::unordered_set<uint32_t>> modIsolatedVanillaFks;     // relNorm -> {vanilla FKs served via privFk}
    std::vector<std::string> logs;
};

inline void CollectDirAssets(const fs::path& dir, std::vector<ModAssetFile>& out, uint64_t& fp) {
    std::error_code ec;
    if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) return;
    std::vector<fs::directory_entry> items;
    for (const auto& de : fs::directory_iterator(dir, ec)) {
        if (de.is_regular_file(ec)) items.push_back(de);
    }
    std::sort(items.begin(), items.end(), [](const auto& a, const auto& b) {
        return a.path().filename().wstring() < b.path().filename().wstring();
    });
    for (const auto& de : items) {
        std::string leaf = PathToUtf8(de.path().filename());
        std::string lcLeaf = ToLowerAscii(leaf);
        if (lcLeaf.find(" - copy.") != std::string::npos) continue;
        uint64_t fsz = de.file_size(ec);
        auto mtime = de.last_write_time(ec).time_since_epoch().count();
        fp = Fnv1a64Str(fp, lcLeaf);
        fp = Fnv1a64Update(fp, &fsz, sizeof(fsz));
        fp = Fnv1a64Update(fp, &mtime, sizeof(mtime));

        ResolvedAsset ra;
        if (TryResolveAssetFile(leaf, ra)) {
            ModAssetFile maf;
            maf.path = de.path();
            maf.leaf = leaf;
            maf.resolved = ra;
            maf.size = fsz;
            out.push_back(std::move(maf));
        }
    }
}

inline void ScanActiveLayer2Mods(const fs::path& l2Dir, std::vector<ActiveLayer2Mod>& modsOut, uint64_t& fp) {
    modsOut.clear();
    std::error_code ec;
    if (!fs::exists(l2Dir, ec) || !fs::is_directory(l2Dir, ec)) return;

    // Mirror REDELBE Layer2 discovery: walk recursively for folders containing mod.ini
    std::vector<fs::path> modRoots;
    for (fs::recursive_directory_iterator it(l2Dir, fs::directory_options::skip_permission_denied, ec), end;
         it != end && !ec; it.increment(ec)) {
        if (it->is_regular_file(ec)) {
            if (ToLowerAscii(PathToUtf8(it->path().filename())) == "mod.ini") {
                modRoots.push_back(it->path().parent_path());
            }
        }
    }
    std::sort(modRoots.begin(), modRoots.end(), [](const fs::path& a, const fs::path& b) {
        return a.wstring() < b.wstring();
    });

    for (const auto& mr : modRoots) {
        ActiveLayer2Mod m;
        m.modRoot = mr;
        m.relFolder = PathToUtf8(fs::relative(mr, l2Dir, ec));
        m.relNorm = NormalizeRelPathLc(m.relFolder);
        fp = Fnv1a64Str(fp, m.relNorm);

        fs::path iniPath = mr / "mod.ini";
        if (fs::exists(iniPath, ec)) {
            uint64_t isz = fs::file_size(iniPath, ec);
            auto im = fs::last_write_time(iniPath, ec).time_since_epoch().count();
            fp = Fnv1a64Update(fp, &isz, sizeof(isz));
            fp = Fnv1a64Update(fp, &im, sizeof(im));
            m.ini = ParseModIniFile(iniPath);
            m.colorMask = cmask::ParseColorMaskFromIni(iniPath);
        }

        // Collect *.dokpatch.json in modRoot and Character/ and Material/
        std::vector<fs::path> patchDirs = { mr, mr / "Character", mr / "Material" };
        std::vector<fs::path> foundJson;
        for (const auto& pd : patchDirs) {
            if (!fs::exists(pd, ec) || !fs::is_directory(pd, ec)) continue;
            for (const auto& de : fs::directory_iterator(pd, ec)) {
                if (!de.is_regular_file(ec)) continue;
                std::string fn = ToLowerAscii(PathToUtf8(de.path().filename()));
                constexpr std::string_view kPatchExt = ".dokpatch.json";
                if (fn.size() >= kPatchExt.size() &&
                    fn.compare(fn.size() - kPatchExt.size(), kPatchExt.size(), kPatchExt) == 0) {
                    foundJson.push_back(de.path());
                }
            }
        }
        std::sort(foundJson.begin(), foundJson.end(), [](const fs::path& a, const fs::path& b) {
            return a.wstring() < b.wstring();
        });
        foundJson.erase(std::unique(foundJson.begin(), foundJson.end()), foundJson.end());
        for (const auto& jp : foundJson) {
            uint64_t jsz = fs::file_size(jp, ec);
            auto jm = fs::last_write_time(jp, ec).time_since_epoch().count();
            fp = Fnv1a64Str(fp, PathToUtf8(jp));
            fp = Fnv1a64Update(fp, &jsz, sizeof(jsz));
            fp = Fnv1a64Update(fp, &jm, sizeof(jm));
        }
        m.dokPatchFiles = std::move(foundJson);

        CollectDirAssets(mr / "Character", m.charAssets, fp);
        CollectDirAssets(mr / "Material",  m.matAssets,  fp);
        CollectDirAssets(mr / "KIDS",      m.kidsAssets, fp);
        CollectDirAssets(mr / "Field4",    m.field4Assets, fp);
        CollectDirAssets(mr / "RRP",       m.rrpAssets,  fp);

        // Scan optional Colors/<XX_Name>/*.g1t non-destructive override folders
        {
            fs::path colRoot = mr / "Colors";
            if (fs::exists(colRoot, ec) && fs::is_directory(colRoot, ec)) {
                std::vector<fs::path> subDirs;
                for (const auto& de : fs::directory_iterator(colRoot, ec)) {
                    if (de.is_directory(ec)) subDirs.push_back(de.path());
                }
                std::sort(subDirs.begin(), subDirs.end(), [](const fs::path& a, const fs::path& b) {
                    return a.filename().wstring() < b.filename().wstring();
                });
                std::unordered_set<int> usedIdx;
                std::vector<ColorFolderPreset> pendingUnnum;
                for (const auto& sd : subDirs) {
                    ColorFolderPreset cfp;
                    cfp.dirName = PathToUtf8(sd.filename());
                    std::vector<fs::path> g1ts;
                    for (const auto& fe : fs::directory_iterator(sd, ec)) {
                        if (!fe.is_regular_file(ec)) continue;
                        std::string leaf = PathToUtf8(fe.path().filename());
                        if (cmask::EndsWithI(leaf, ".g1t")) g1ts.push_back(fe.path());
                    }
                    if (g1ts.empty()) continue;
                    std::sort(g1ts.begin(), g1ts.end(), [](const fs::path& a, const fs::path& b) {
                        return a.filename().wstring() < b.filename().wstring();
                    });
                    fp = Fnv1a64Str(fp, "col:" + ToLowerAscii(cfp.dirName));
                    for (const auto& gp : g1ts) {
                        std::string leaf = PathToUtf8(gp.filename());
                        std::string lcLeaf = ToLowerAscii(leaf);
                        uint64_t fsz = fs::file_size(gp, ec);
                        auto mt = fs::last_write_time(gp, ec).time_since_epoch().count();
                        fp = Fnv1a64Str(fp, lcLeaf);
                        fp = Fnv1a64Update(fp, &fsz, sizeof(fsz));
                        fp = Fnv1a64Update(fp, &mt, sizeof(mt));
                        cfp.g1tOverridesLc[lcLeaf] = gp;
                    }
                    size_t p = 0;
                    while (p < cfp.dirName.size() && cfp.dirName[p] >= '0' && cfp.dirName[p] <= '9') p++;
                    if (p > 0) {
                        int parsed = std::atoi(cfp.dirName.substr(0, p).c_str());
                        size_t q = p;
                        while (q < cfp.dirName.size() && (cfp.dirName[q] == '_' || cfp.dirName[q] == '-' ||
                               cfp.dirName[q] == ' ' || cfp.dirName[q] == '.')) q++;
                        cfp.name = (q < cfp.dirName.size()) ? cfp.dirName.substr(q) : ("Color " + std::to_string(parsed));
                        if (parsed >= 1 && parsed <= 64 && usedIdx.insert(parsed).second) {
                            cfp.index = parsed;
                            m.colorFolders.push_back(std::move(cfp));
                        } else {
                            pendingUnnum.push_back(std::move(cfp));
                        }
                    } else {
                        cfp.name = cfp.dirName;
                        pendingUnnum.push_back(std::move(cfp));
                    }
                }
                int nextIdx = 1;
                for (auto& cfp : pendingUnnum) {
                    while (usedIdx.count(nextIdx)) nextIdx++;
                    if (nextIdx > 64) break;
                    cfp.index = nextIdx++;
                    usedIdx.insert(cfp.index);
                    m.colorFolders.push_back(std::move(cfp));
                }
                std::sort(m.colorFolders.begin(), m.colorFolders.end(), [](const ColorFolderPreset& a, const ColorFolderPreset& b) {
                    return a.index < b.index;
                });
            }
        }

        // Also support flat Layer2 mod folders containing loose .g1m/.mtl/.ktid/.g1t directly at modRoot
        std::vector<ModAssetFile> rootLoose;
        CollectDirAssets(mr, rootLoose, fp);
        for (auto& ra : rootLoose) {
            const std::string& ex = ra.resolved.ext;
            if (ex == "g1t" || ex == "kts") {
                m.matAssets.push_back(std::move(ra));
            } else if (ex == "ktid") {
                // Slot .ktid matches <CHAR3>_<COS/HAIR/FACE>_NNN; Material .ktid goes to matAssets
                std::string stUc = ToUpperAscii(ra.resolved.stem);
                bool isSlotKtid = (stUc.find("_COS_") != std::string::npos ||
                                   stUc.find("_HAIR_") != std::string::npos ||
                                   stUc.find("_FACE_") != std::string::npos ||
                                   stUc.find("_EXTRA_") != std::string::npos);
                if (isSlotKtid) m.charAssets.push_back(std::move(ra));
                else m.matAssets.push_back(std::move(ra));
            } else {
                m.charAssets.push_back(std::move(ra));
            }
        }
        modsOut.push_back(std::move(m));
    }
}

inline bool BuildVirtualIdrkEntry(uint32_t fk, uint32_t typeId, uint32_t entryType,
                                 const std::vector<uint8_t>& paramBytes, const fs::path& rawPath,
                                 VirtualIdrkEntry& out) {
    out.rawPath = rawPath;
    out.fileId = fk;
    out.typeId = typeId;
    out.entryType = entryType;
    out.paramBytes = paramBytes;
    out.idrkPrefix = BuildUncompressedIdrkFile(nullptr, 0, fk, typeId, entryType, paramBytes);
    return !out.idrkPrefix.empty();
}

inline void PrepareTemplateParams(const RdbDocument& rdb, uint32_t vanillaFk, uint32_t typeId,
                                  uint32_t& outEt, std::vector<uint8_t>& outParams) {
    if (vanillaFk != 0) {
        if (auto it = rdb.byFileId.find(vanillaFk); it != rdb.byFileId.end()) {
            const auto& e = rdb.entries[it->second];
            outEt = e.entryType;
            outParams = e.paramBytes;
            return;
        }
    }
    if (const auto* tpl = rdb.FindTemplateForType(typeId)) {
        outEt = tpl->entryType;
        outParams = tpl->paramBytes;
        return;
    }
    outParams = RdbDocument::DefaultParamsForType(typeId, outEt);
}

inline void RegisterVirtualIdrk(RdbDocument& rdb, CacheBuildResult& res,
                                uint32_t fk, uint32_t typeId, uint64_t fsz,
                                uint32_t et, const std::vector<uint8_t>& params, const fs::path& rawPath) {
    rdb.UpsertExternalWithTemplate(fk, typeId, fsz, et, params);
    VirtualIdrkEntry ve;
    if (BuildVirtualIdrkEntry(fk, typeId, et, params, rawPath, ve)) {
        res.virtualIdrkFiles[fk] = std::move(ve);
    }
}

inline uint32_t AllocSlotAssetFk(const RdbDocument& rdb, std::string_view privSlotName,
                                 std::string_view extNoDot, std::string_view fallbackSeed) {
    ResolvedAsset cand;
    if (!privSlotName.empty() &&
        TryResolveAssetFile(std::string(privSlotName) + "." + std::string(extNoDot), cand) &&
        cand.fileKtid != 0 && rdb.byFileId.find(cand.fileKtid) == rdb.byFileId.end()) {
        return cand.fileKtid;
    }
    return rdb.AllocPrivateFileId(fallbackSeed);
}

inline std::string AllocUniquePrivSlotName(const DokSet& dokSet, std::string_view origSlotName,
                                           std::string_view salt, uint32_t& outHash) {
    std::string prefix = "CMN";
    size_t us = origSlotName.find('_');
    if (us > 0 && us != std::string_view::npos && us <= 8) {
        prefix = ToUpperAscii(std::string(origSlotName.substr(0, us)));
    }
    for (uint32_t attempt = 0; attempt < 10000; attempt++) {
        uint64_t h = 14695981039346656037ULL;
        h = Fnv1a64Update(h, salt.data(), salt.size());
        h = Fnv1a64Update(h, "|", 1);
        h = Fnv1a64Update(h, origSlotName.data(), origSlotName.size());
        h = Fnv1a64Update(h, &attempt, sizeof(attempt));
        uint32_t v = static_cast<uint32_t>(h ^ (h >> 32));
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%s_PRV_%08X", prefix.c_str(), v);
        uint32_t kh = KatanaHashRaw(buf);
        if (kh != 0 && dokSet.LookupSlotCosOidByHash(kh) == 0) {
            outHash = kh;
            return std::string(buf);
        }
    }
    outHash = 0;
    return {};
}

struct ModIsolateState {
    bool vanillaIdxBuilt = false;
    std::unordered_map<uint32_t, std::vector<std::pair<uint32_t, uint32_t>>> vanillaMatKtidCache;
    std::unordered_set<uint32_t> ce1OwnedMbes;
    std::unordered_map<uint32_t, uint32_t> vanillaMatByHash; // P_Mc_Mrnh nameHash -> ce1-owned vanilla miOid
    std::unordered_map<uint32_t, uint32_t> vanillaMbeByKtid; // T_Tbc::P_Tbc_Ktid -> ce1-owned vanilla miOid
    std::unordered_map<uint32_t, uint32_t> ownedMbeByKts;    // P_Mbe_Kts -> ce1-owned vanilla miOid
    std::vector<uint32_t> ownedHairMbes;                     // ce1-owned T_Mbe with shd=0xfd5a1c2b
    std::vector<uint32_t> ownedRibbonMbes;                   // ce1-owned T_Mbe with shd=0x795e78b4
    std::unordered_map<uint32_t, std::vector<uint16_t>> vanillaKtsPrimaries;

    void EnsureVanillaIndexes(DokSet& dokSet, const RdbDocument& matRdb, const fs::path& gameDir) {
        if (vanillaIdxBuilt) return;
        vanillaIdxBuilt = true;
        for (auto& r : dokSet.ce1.records) {
            if (!r.isIdok) continue;
            if (r.type == KidsIds::T_MotorChar) {
                auto pairs = r.ReadU32ArrayProp(KidsIds::P_Mc_Mrnh);
                for (size_t i = 0; i + 1 < pairs.size(); i += 2) {
                    if (pairs[i] != 0 && pairs[i + 1] != 0) {
                        ce1OwnedMbes.insert(pairs[i + 1]);
                        vanillaMatByHash.emplace(pairs[i], pairs[i + 1]);
                    }
                }
                for (uint32_t mi : r.ReadU32ArrayProp(KidsIds::P_Mc_DefaultMis)) {
                    if (mi != 0) ce1OwnedMbes.insert(mi);
                }
            } else if (r.type == KidsIds::T_CharSetting) {
                for (uint32_t mi : r.ReadU32ArrayProp(KidsIds::P_Cs_Mi)) {
                    if (mi != 0) ce1OwnedMbes.insert(mi);
                }
            }
        }
        // Seed preferred clean templates at front of category pools
        auto pushPreferred = [&](std::vector<uint32_t>& pool, uint32_t oid, uint32_t expectShd) {
            if (!ce1OwnedMbes.count(oid)) return;
            if (auto* rec = dokSet.mat.Find(oid); rec && rec->isIdok && rec->ReadU32Prop(KidsIds::P_Mbe_Shd) == expectShd) {
                pool.push_back(oid);
            }
        };
        pushPreferred(ownedHairMbes,   0x1ec5ff69u, 0xfd5a1c2bu); // MAR_HAIR_001[0]
        pushPreferred(ownedHairMbes,   0x19643be8u, 0xfd5a1c2bu); // KAS_HAIR_001[0]
        pushPreferred(ownedRibbonMbes, 0xc253acf7u, 0x795e78b4u); // KAS_HAIR_001[1]
        pushPreferred(ownedRibbonMbes, 0x1aef4b3au, 0x795e78b4u); // NYO_COS_036[0]

        for (auto& r : dokSet.mat.records) {
            if (!r.isIdok || r.type != KidsIds::T_Mbe) continue;
            if (!ce1OwnedMbes.count(r.oid)) continue; // skip orphan MBEs
            uint32_t tbcOid = r.ReadU32Prop(KidsIds::P_Mbe_TbcObj);
            if (auto* tbc = dokSet.mat.Find(tbcOid); tbc && tbc->isIdok) {
                uint32_t ktidFk = tbc->ReadU32Prop(KidsIds::P_Tbc_Ktid);
                if (ktidFk != 0) vanillaMbeByKtid.emplace(ktidFk, r.oid);
            }
            uint32_t ktsFk = r.ReadU32Prop(KidsIds::P_Mbe_Kts);
            if (ktsFk != 0) {
                ownedMbeByKts.emplace(ktsFk, r.oid);
                if (!vanillaKtsPrimaries.count(ktsFk)) {
                    std::vector<uint8_t> rawKts;
                    if (matRdb.ExtractPayload(gameDir, "MaterialEditor.rdb", ktsFk, rawKts)) {
                        auto pris = ParseKtsPrimaries(rawKts);
                        if (!pris.empty()) vanillaKtsPrimaries.emplace(ktsFk, std::move(pris));
                    }
                }
            }
            uint32_t shd = r.ReadU32Prop(KidsIds::P_Mbe_Shd);
            if (shd == 0xfd5a1c2bu && std::find(ownedHairMbes.begin(), ownedHairMbes.end(), r.oid) == ownedHairMbes.end()) {
                ownedHairMbes.push_back(r.oid);
            } else if (shd == 0x795e78b4u && std::find(ownedRibbonMbes.begin(), ownedRibbonMbes.end(), r.oid) == ownedRibbonMbes.end()) {
                ownedRibbonMbes.push_back(r.oid);
            }
        }
    }
};

inline const std::vector<std::pair<uint32_t, uint32_t>>* GetVanillaMatKtidPairs(
    ModIsolateState& st, const RdbDocument& matRdb, const fs::path& gameDir, uint32_t ktidFk) {
    if (ktidFk == 0) return nullptr;
    auto it = st.vanillaMatKtidCache.find(ktidFk);
    if (it != st.vanillaMatKtidCache.end()) {
        return it->second.empty() ? nullptr : &it->second;
    }
    std::vector<uint8_t> raw;
    std::vector<std::pair<uint32_t, uint32_t>> parsed;
    if (matRdb.ExtractPayload(gameDir, "MaterialEditor.rdb", ktidFk, raw)) {
        parsed = ParseKtidEntries(raw);
    }
    auto [ins, ok] = st.vanillaMatKtidCache.emplace(ktidFk, std::move(parsed));
    return ins->second.empty() ? nullptr : &ins->second;
}

inline bool DoesVanillaCosUseAnyModMat(
    ModIsolateState& st, DokSet& dokSet, const RdbDocument& matRdb, const fs::path& gameDir,
    uint32_t cosOid,
    const std::unordered_map<uint32_t, uint32_t>& modG1tRemap,
    const std::unordered_map<uint32_t, uint32_t>& modKtsRemap,
    const std::unordered_set<uint32_t>& modMatKtidOrigFks,
    const std::unordered_map<uint32_t, uint32_t>& modStemTexOidToPrivG1t) {
    if (modG1tRemap.empty() && modKtsRemap.empty() && modMatKtidOrigFks.empty() && modStemTexOidToPrivG1t.empty()) return false;
    auto* cs = dokSet.ce1.Find(cosOid);
    if (!cs || !cs->isIdok) return false;
    std::unordered_set<uint32_t> mbeOids;
    for (uint32_t v : cs->ReadU32ArrayProp(KidsIds::P_Cs_Mi)) if (v) mbeOids.insert(v);
    uint32_t rsOid = cs->ReadU32Prop(KidsIds::P_Cs_Motor);
    if (auto* rs = dokSet.ce1.Find(rsOid); rs && rs->isIdok) {
        for (uint32_t v : rs->ReadU32ArrayProp(KidsIds::P_Mc_DefaultMis)) if (v) mbeOids.insert(v);
        auto pairs = rs->ReadU32ArrayProp(KidsIds::P_Mc_Mrnh);
        for (size_t i = 1; i < pairs.size(); i += 2) if (pairs[i]) mbeOids.insert(pairs[i]);
    }
    for (uint32_t mOid : mbeOids) {
        auto* mbe = dokSet.mat.Find(mOid);
        if (!mbe || !mbe->isIdok) continue;
        if (uint32_t kts = mbe->ReadU32Prop(KidsIds::P_Mbe_Kts); kts && modKtsRemap.count(kts)) return true;
        uint32_t tbcOid = mbe->ReadU32Prop(KidsIds::P_Mbe_TbcObj);
        auto* tbc = dokSet.mat.Find(tbcOid);
        if (!tbc || !tbc->isIdok) continue;
        uint32_t ktidFk = tbc->ReadU32Prop(KidsIds::P_Tbc_Ktid);
        if (modMatKtidOrigFks.count(ktidFk)) return true;
        const auto* pairs = GetVanillaMatKtidPairs(st, matRdb, gameDir, ktidFk);
        if (!pairs) continue;
        for (const auto& pr : *pairs) {
            if (modStemTexOidToPrivG1t.count(pr.second)) return true;
            auto* tx = dokSet.mat.Find(pr.second);
            if (tx && tx->isIdok && modG1tRemap.count(tx->ReadU32Prop(KidsIds::P_Tex_G1t))) return true;
        }
    }
    return false;
}

inline bool IsolateCharacterMod(
    ModIsolateState& isoState,
    const ActiveLayer2Mod& mod,
    const std::vector<DokPatch>& parsedDokPatches,
    const fs::path& gameDir,
    const fs::path& filesDir,
    const fs::path& colorsDir,
    RdbDocument& charRdb,
    RdbDocument& matRdb,
    RdbDocument& kidsRdb,
    RnkDocument* matRnk, bool hasMatRnk, bool& matRnkDirty,
    DokSet& dokSet,
    CacheBuildResult& result,
    std::unordered_set<uint32_t>& outClaimedOrigFks,
    std::vector<std::string>& outLogs)
{
    if (mod.ini.type == "stage") return false;
    if (mod.charAssets.empty() && mod.matAssets.empty() && parsedDokPatches.empty()) return false;
    isoState.EnsureVanillaIndexes(dokSet, matRdb, gameDir);

    struct RoleSpec {
        std::string slotName;
        std::string baseSlotName;
        bool isPrimary;
        bool isCustomExtra = false;
    };
    std::vector<RoleSpec> candidateRoles;
    auto addCandidate = [&](const std::string& slot, const std::string& work, bool isPrimary) {
        if (slot.empty() || work == "RANDOM") return;
        std::string base = (!work.empty() && work != "RANDOM") ? work : slot;
        candidateRoles.push_back({ slot, base, isPrimary, false });
    };
    auto resolveExtraBaseSlot = [&](const std::string& extraSlot, const std::string& extraWork) -> std::string {
        if (!extraWork.empty() && extraWork != "RANDOM" && dokSet.LookupSlotCosOid(extraWork) != 0)
            return extraWork;
        if (extraSlot.size() >= 4) {
            std::string pfx = ToUpperAscii(extraSlot.substr(0, 3));
            for (const char* suf : { "_HAIR_001", "_COS_001" }) {
                std::string cand = pfx + suf;
                if (dokSet.LookupSlotCosOid(cand) != 0) return cand;
            }
        }
        std::string extraSlotLc = ToLowerAscii(extraSlot);
        for (const auto& jp : parsedDokPatches) {
            if (!extraSlotLc.empty() && ToLowerAscii(jp.slotName) == extraSlotLc &&
                !jp.templateSlotName.empty() && dokSet.LookupSlotCosOid(jp.templateSlotName) != 0)
                return jp.templateSlotName;
        }
        for (const auto& jp : parsedDokPatches) {
            if (!jp.templateSlotName.empty() && dokSet.LookupSlotCosOid(jp.templateSlotName) != 0)
                return jp.templateSlotName;
        }
        if (dokSet.LookupSlotCosOid("MAR_HAIR_001") != 0) return "MAR_HAIR_001";
        if (dokSet.LookupSlotCosOid("KAS_COS_001") != 0) return "KAS_COS_001";
        return {};
    };
    if (mod.ini.type == "extra" || mod.ini.type == "accessory") {
        std::unordered_set<std::string> seenExtraSlots;
        auto pushExtraCandidate = [&](const std::string& eslot, const std::string& ework) {
            if (eslot.empty()) return;
            std::string lc = ToLowerAscii(eslot);
            if (!seenExtraSlots.insert(lc).second) return;
            std::string base = resolveExtraBaseSlot(eslot, ework);
            if (!base.empty()) {
                candidateRoles.push_back({ eslot, base, candidateRoles.empty(), true });
            }
        };
        for (const auto& ex : mod.ini.extras) {
            std::string eslot = ex.slot;
            if (eslot.empty() && mod.ini.extras.size() == 1) {
                if (!parsedDokPatches.empty()) eslot = parsedDokPatches[0].slotName;
                if (eslot.empty()) {
                    for (const auto& ca : mod.charAssets) {
                        if (ca.resolved.ext == "g1m" && ca.resolved.isNamed) {
                            eslot = ca.resolved.stem;
                            break;
                        }
                    }
                }
            }
            pushExtraCandidate(eslot, ex.work);
        }
        if (candidateRoles.empty()) {
            for (const auto& jp : parsedDokPatches) {
                pushExtraCandidate(jp.slotName, mod.ini.extraWork);
            }
            for (const auto& ca : mod.charAssets) {
                if (ca.resolved.ext == "g1m" && ca.resolved.isNamed) {
                    pushExtraCandidate(ca.resolved.stem, mod.ini.extraWork);
                }
            }
        }
    } else if (mod.ini.type == "hair") {
        addCandidate(mod.ini.hairSlot, mod.ini.hairWork, true);
        addCandidate(mod.ini.faceSlot, mod.ini.faceWork, false);
    } else if (mod.ini.type == "face") {
        addCandidate(mod.ini.faceSlot, mod.ini.faceWork, true);
        addCandidate(mod.ini.hairSlot, mod.ini.hairWork, false);
    } else {
        addCandidate(mod.ini.cosSlot, mod.ini.cosWork, true);
        addCandidate(mod.ini.hairSlot, mod.ini.hairWork, false);
        addCandidate(mod.ini.faceSlot, mod.ini.faceWork, false);
    }
    if (candidateRoles.empty()) return false;

    // 1. Pre-index mod Material assets (g1t / kts / ktid) onto per-mod private FKs
    std::unordered_map<uint32_t, uint32_t> modG1tRemap;
    std::unordered_map<uint32_t, uint32_t> modKtsRemap;
    std::unordered_map<uint32_t, uint32_t> modKtsByNameHash;
    std::unordered_map<uint32_t, uint32_t> modStemTexOidToPrivG1t;
    std::vector<std::pair<const ModAssetFile*, uint32_t>> modG1tsWithPrivFk;
    std::unordered_map<uint32_t, const ModAssetFile*> matKtidByNameHash;
    std::unordered_map<uint32_t, const ModAssetFile*> matKtidByOrigFk;
    std::unordered_set<uint32_t> matKtidOrigFks;
    std::unordered_map<uint32_t, std::vector<std::pair<uint32_t, uint32_t>>> ktidParsedByOrigFk;
    std::unordered_set<uint32_t> pendingIsolatedFks;

    struct PendingVirtual {
        uint32_t privFk;
        uint32_t origFk;
        const ModAssetFile* maf;
        uint32_t et;
        std::vector<uint8_t> params;
        fs::path rawPath;
        uint64_t rawSize;
    };
    std::vector<PendingVirtual> pendingMatVirtuals;
    std::unordered_map<std::string, fs::path> modMaskPathsLc; // lowercase matStem -> *_kidsmask.g1t
    std::unordered_map<std::string, cmask::DecodedFloatImage> decodedMasksLc;
    struct ColorMaskMatSource {
        uint32_t basePrivFk;
        const ModAssetFile* maf;
        std::string matStem;
        cmask::TexTarget target;
        uint32_t et;
        std::vector<uint8_t> params;
    };
    std::vector<ColorMaskMatSource> colorMaskCandidates;

    for (const auto& ma : mod.matAssets) {
        if (ma.resolved.ext == "g1t" && cmask::IsKidsMaskG1tName(ma.leaf)) {
            std::string matStem, sufLc;
            if (cmask::SplitKidsTextureLeaf(ma.leaf, matStem, sufLc)) {
                modMaskPathsLc[cmask::LowerCopy(matStem)] = ma.path;
            }
            continue;
        }
        if (ma.resolved.ext == "g1t") {
            uint32_t et = 0; std::vector<uint8_t> params;
            PrepareTemplateParams(matRdb, ma.resolved.fileKtid, 0xAFBEC60Cu, et, params);
            uint32_t privG1t = matRdb.AllocPrivateFileId("PRV:G1T:" + mod.relNorm + ":" + ma.leaf);
            pendingMatVirtuals.push_back({ privG1t, ma.resolved.fileKtid, &ma, et, params, ma.path, ma.size });
            modG1tRemap[ma.resolved.fileKtid] = privG1t;
            modG1tsWithPrivFk.emplace_back(&ma, privG1t);
            if (ma.resolved.isNamed) {
                uint32_t texOid = KatanaHashRaw("CE1ResourceStaticTexture\xEF\xBC\xBB" + ma.resolved.stem + "\xEF\xBC\xBD");
                modStemTexOidToPrivG1t[texOid] = privG1t;
                std::string matStem, sufLc;
                if (cmask::SplitKidsTextureLeaf(ma.leaf, matStem, sufLc)) {
                    cmask::TexTarget tgt = cmask::TargetFromKidsSuffix(sufLc);
                    if (tgt != cmask::TexTarget::None) {
                        colorMaskCandidates.push_back({ privG1t, &ma, std::move(matStem), tgt, et, params });
                    }
                }
            }
            pendingIsolatedFks.insert(ma.resolved.fileKtid);
        } else if (ma.resolved.ext == "kts") {
            uint32_t et = 0; std::vector<uint8_t> params;
            PrepareTemplateParams(matRdb, ma.resolved.fileKtid, 0xED410290u, et, params);
            uint32_t privKts = matRdb.AllocPrivateFileId("PRV:KTS:" + mod.relNorm + ":" + ma.leaf);
            pendingMatVirtuals.push_back({ privKts, ma.resolved.fileKtid, &ma, et, std::move(params), ma.path, ma.size });
            modKtsRemap[ma.resolved.fileKtid] = privKts;
            if (ma.resolved.isNamed) modKtsByNameHash[KatanaHashRaw(ma.resolved.stem)] = privKts;
            pendingIsolatedFks.insert(ma.resolved.fileKtid);
        } else if (ma.resolved.ext == "ktid") {
            std::vector<uint8_t> kb;
            if (ReadFileBytes(ma.path, kb)) {
                ktidParsedByOrigFk[ma.resolved.fileKtid] = ParseKtidEntries(kb);
                matKtidByOrigFk[ma.resolved.fileKtid] = &ma;
                matKtidOrigFks.insert(ma.resolved.fileKtid);
                if (ma.resolved.isNamed) matKtidByNameHash[KatanaHashRaw(ma.resolved.stem)] = &ma;
            }
        }
    }

    // 2. Decide which roles actually get customized by this mod
    std::vector<RoleSpec> activeRoles;
    for (const auto& rs : candidateRoles) {
        uint32_t baseCosOid = dokSet.LookupSlotCosOid(rs.baseSlotName);
        if (baseCosOid == 0) continue;

        bool iso = rs.isPrimary;
        if (!iso) {
            std::string slotLc = ToLowerAscii(rs.slotName);
            std::string baseLc = ToLowerAscii(rs.baseSlotName);
            for (const auto& ca : mod.charAssets) {
                if (ca.resolved.isNamed) {
                    std::string stLc = ToLowerAscii(ca.resolved.stem);
                    if (stLc == slotLc || stLc == baseLc) { iso = true; break; }
                }
            }
            if (!iso) {
                for (const auto& jp : parsedDokPatches) {
                    std::string pLc = ToLowerAscii(jp.slotName);
                    if (pLc == slotLc || pLc == baseLc) { iso = true; break; }
                }
            }
            if (!iso) {
                std::string strippedSlot = StripUnderscoresLc(rs.slotName);
                for (const auto& ma : mod.matAssets) {
                    if (ma.resolved.isNamed && !strippedSlot.empty()) {
                        std::string mLc = ToLowerAscii(ma.resolved.stem);
                        if (mLc.find(strippedSlot) != std::string::npos) { iso = true; break; }
                    }
                }
            }
            if (!iso && DoesVanillaCosUseAnyModMat(isoState, dokSet, matRdb, gameDir, baseCosOid,
                                                   modG1tRemap, modKtsRemap, matKtidOrigFks, modStemTexOidToPrivG1t)) {
                iso = true;
            }
        }
        if (iso) activeRoles.push_back(rs);
    }
    if (activeRoles.empty()) return false;

    // Apply [ColorMask] / [Color.1] onto pendingMatVirtuals (pal 0) before committing virtual IDRKs
    auto getOrDecodeMask = [&](const std::string& matStemLc) -> const cmask::DecodedFloatImage* {
        auto itD = decodedMasksLc.find(matStemLc);
        if (itD != decodedMasksLc.end()) return &itD->second;
        auto itP = modMaskPathsLc.find(matStemLc);
        if (itP == modMaskPathsLc.end()) return nullptr;
        cmask::DecodedFloatImage img;
        std::string derr;
        if (!cmask::DecodeG1tMaskMip0(itP->second, img, derr)) {
            outLogs.push_back("[" + mod.relFolder + "] CMASK SKIP mask '" + matStemLc + "': " + derr);
            return nullptr;
        }
        auto [ins, ok] = decodedMasksLc.emplace(matStemLc, std::move(img));
        return ok ? &ins->second : nullptr;
    };

    // Merge [Color.K] (mod.ini + _kidsmask.g1t) and Colors/XX_Name/*.g1t overrides by 1-based index.
    // Folder overrides take precedence per matching material leaf; unoverridden leaves fall back to _kidsmask.
    struct MergedColorPreset {
        int index = 0;
        std::string name;
        uint32_t swatchRgb = 0x808080u;
        const cmask::ColorPreset* ini = nullptr;
        const ColorFolderPreset* folder = nullptr;
    };
    std::vector<MergedColorPreset> mergedPresets;
    {
        std::vector<int> allIndices;
        if (!modMaskPathsLc.empty()) {
            for (const auto& cp : mod.colorMask.colors) allIndices.push_back(cp.index);
        }
        for (const auto& cf : mod.colorFolders) allIndices.push_back(cf.index);
        std::sort(allIndices.begin(), allIndices.end());
        allIndices.erase(std::unique(allIndices.begin(), allIndices.end()), allIndices.end());
        for (int idx : allIndices) {
            MergedColorPreset mp;
            mp.index = idx;
            if (!modMaskPathsLc.empty()) {
                for (const auto& cp : mod.colorMask.colors) {
                    if (cp.index == idx) { mp.ini = &cp; break; }
                }
            }
            for (const auto& cf : mod.colorFolders) {
                if (cf.index == idx) { mp.folder = &cf; break; }
            }
            if (mp.ini) {
                mp.name = mp.ini->name;
                mp.swatchRgb = mp.ini->swatchRgb;
            } else if (mp.folder) {
                mp.name = mp.folder->name;
                mp.swatchRgb = 0x808080u;
            }
            mergedPresets.push_back(std::move(mp));
        }
    }

    // Queue all [Color.1..N] BC-compressed G1T synthesis jobs and run them in parallel across logical CPUs.
    struct ColorSynthJob {
        size_t ci = 0;
        int presetIndex = 0;
        std::string presetName;
        size_t candIdx = 0;
        const cmask::DecodedFloatImage* mask = nullptr;
        cmask::ZoneBindings zones;
        cmask::BlendMode blend = cmask::BlendMode::Multiply;
        cmask::RfrMode rfrMode = cmask::RfrMode::MetalOnly;
        uint32_t palFk = 0;
        std::string leafLc;
        fs::path outP;
        bool ok = false;
        uint64_t outSz = 0;
        std::string err;
    };
    struct FolderOverrideEntry {
        size_t ci = 0;
        uint32_t palFk = 0;
        uint32_t basePrivFk = 0;
        uint32_t typeKtid = 0;
        uint64_t fsz = 0;
        uint32_t et = 0;
        std::vector<uint8_t> params;
        fs::path path;
        std::string logLine;
    };

    std::vector<ColorSynthJob> synthJobs;
    std::vector<FolderOverrideEntry> folderOvEntries;
    std::unordered_map<std::string, uint32_t> pal0G1tFks;

    if (!mergedPresets.empty()) {
        // Preset 0 (base slot overrides + queued synthesis)
        const auto& m0 = mergedPresets[0];
        std::unordered_set<std::string> pal0FolderOverridden;
        if (m0.folder) {
            std::error_code ecOv;
            for (auto& pv : pendingMatVirtuals) {
                if (!pv.maf || pv.maf->resolved.ext != "g1t") continue;
                std::string leafLc = cmask::LowerCopy(pv.maf->leaf);
                auto itOv = m0.folder->g1tOverridesLc.find(leafLc);
                if (itOv == m0.folder->g1tOverridesLc.end()) continue;
                uint64_t fsz = fs::file_size(itOv->second, ecOv);
                if (ecOv || fsz == 0) continue;
                pv.rawPath = itOv->second;
                pv.rawSize = fsz;
                pal0FolderOverridden.insert(leafLc);
                char lbuf[384];
                std::snprintf(lbuf, sizeof(lbuf),
                              "[%s] CFOLDER [Color.%d '%s'] %s -> Colors/%s/%s (%llu B)",
                              mod.relFolder.c_str(), m0.index, m0.name.c_str(),
                              pv.maf->leaf.c_str(), m0.folder->dirName.c_str(), pv.maf->leaf.c_str(),
                              static_cast<unsigned long long>(fsz));
                outLogs.push_back(lbuf);
            }
        }
        if (m0.ini && !modMaskPathsLc.empty()) {
            const auto& c0 = *m0.ini;
            cmask::BlendMode c0Blend = c0.hasBlendOverride ? c0.blend : mod.colorMask.blend;
            cmask::RfrMode c0RfrMode = c0.hasRfrModeOverride ? c0.rfrMode : mod.colorMask.rfrMode;
            for (size_t k = 0; k < colorMaskCandidates.size(); k++) {
                const auto& cand = colorMaskCandidates[k];
                std::string leafLc = cmask::LowerCopy(cand.maf->leaf);
                if (pal0FolderOverridden.count(leafLc)) continue;
                auto zones = cmask::CollectZonesForMaterial(c0, cand.matStem, cand.target);
                if (!zones.Any()) continue;
                const auto* mask = getOrDecodeMask(cmask::LowerCopy(cand.matStem));
                if (!mask) continue;
                char fn[48];
                std::snprintf(fn, sizeof(fn), "0x%08x.g1t", cand.basePrivFk);
                ColorSynthJob j;
                j.ci = 0;
                j.presetIndex = c0.index;
                j.presetName = c0.name;
                j.candIdx = k;
                j.mask = mask;
                j.zones = zones;
                j.blend = c0Blend;
                j.rfrMode = c0RfrMode;
                j.palFk = cand.basePrivFk;
                j.leafLc = std::move(leafLc);
                j.outP = colorsDir / fn;
                synthJobs.push_back(std::move(j));
            }
        }

        // Presets 1..N-1 (deterministic ID allocation on main thread before parallel encode)
        for (size_t ci = 1; ci < mergedPresets.size(); ci++) {
            const auto& mp = mergedPresets[ci];
            std::unordered_set<std::string> palFolderOverridden;
            if (mp.folder) {
                std::error_code ecOv;
                for (const auto& pv : pendingMatVirtuals) {
                    if (!pv.maf || pv.maf->resolved.ext != "g1t") continue;
                    std::string leafLc = cmask::LowerCopy(pv.maf->leaf);
                    auto itOv = mp.folder->g1tOverridesLc.find(leafLc);
                    if (itOv == mp.folder->g1tOverridesLc.end()) continue;
                    uint64_t fsz = fs::file_size(itOv->second, ecOv);
                    if (ecOv || fsz == 0) continue;
                    char seed[256];
                    std::snprintf(seed, sizeof(seed), "PRV:G1TF:%s:%d:%s", mod.relNorm.c_str(), mp.index, pv.maf->leaf.c_str());
                    uint32_t palFk = matRdb.AllocPrivateFileId(seed);
                    char lbuf[384];
                    std::snprintf(lbuf, sizeof(lbuf),
                                  "[%s] CFOLDER [Color.%d '%s'] %s -> Colors/%s/%s (%llu B)",
                                  mod.relFolder.c_str(), mp.index, mp.name.c_str(),
                                  pv.maf->leaf.c_str(), mp.folder->dirName.c_str(), pv.maf->leaf.c_str(),
                                  static_cast<unsigned long long>(fsz));
                    folderOvEntries.push_back({ ci, palFk, pv.privFk, pv.maf->resolved.typeKtid, fsz, pv.et, pv.params, itOv->second, lbuf });
                    palFolderOverridden.insert(leafLc);
                }
            }
            if (mp.ini && !modMaskPathsLc.empty()) {
                const auto& cp = *mp.ini;
                cmask::BlendMode cBlend = cp.hasBlendOverride ? cp.blend : mod.colorMask.blend;
                cmask::RfrMode cRfrMode = cp.hasRfrModeOverride ? cp.rfrMode : mod.colorMask.rfrMode;
                for (size_t k = 0; k < colorMaskCandidates.size(); k++) {
                    const auto& cand = colorMaskCandidates[k];
                    std::string leafLc = cmask::LowerCopy(cand.maf->leaf);
                    if (palFolderOverridden.count(leafLc)) continue;
                    auto zones = cmask::CollectZonesForMaterial(cp, cand.matStem, cand.target);
                    if (!zones.Any()) continue;
                    const auto* mask = getOrDecodeMask(cmask::LowerCopy(cand.matStem));
                    if (!mask) continue;
                    char seed[256];
                    std::snprintf(seed, sizeof(seed), "PRV:G1TC:%s:%d:%s", mod.relNorm.c_str(), cp.index, cand.maf->leaf.c_str());
                    uint32_t palFk = matRdb.AllocPrivateFileId(seed);
                    char fn[48];
                    std::snprintf(fn, sizeof(fn), "0x%08x.g1t", palFk);
                    ColorSynthJob j;
                    j.ci = ci;
                    j.presetIndex = cp.index;
                    j.presetName = cp.name;
                    j.candIdx = k;
                    j.mask = mask;
                    j.zones = zones;
                    j.blend = cBlend;
                    j.rfrMode = cRfrMode;
                    j.palFk = palFk;
                    j.leafLc = std::move(leafLc);
                    j.outP = colorsDir / fn;
                    synthJobs.push_back(std::move(j));
                }
            }
        }
    }

    // Run BC-compressed color synthesis across up to 12 logical CPUs (no shared mutable state).
    if (!synthJobs.empty()) {
        size_t hw = std::max<size_t>(1, std::thread::hardware_concurrency());
        size_t nWorkers = std::min(synthJobs.size(), std::min<size_t>(12, hw));
        std::atomic<size_t> nextIdx{ 0 };
        auto workerFn = [&]() {
            for (;;) {
                size_t idx = nextIdx.fetch_add(1, std::memory_order_relaxed);
                if (idx >= synthJobs.size()) break;
                auto& j = synthJobs[idx];
                const auto& cand = colorMaskCandidates[j.candIdx];
                j.ok = cmask::SynthesizeMaskedG1t(cand.maf->path, *j.mask, j.zones, cand.target,
                                                  j.blend, j.rfrMode, mod.colorMask.alphaLocked,
                                                  j.outP, j.outSz, j.err, /*compressOutput=*/true);
            }
        };
        if (nWorkers <= 1) {
            workerFn();
        } else {
            std::vector<std::thread> workers;
            workers.reserve(nWorkers);
            for (size_t wi = 0; wi < nWorkers; wi++) workers.emplace_back(workerFn);
            for (auto& th : workers) th.join();
        }
    }

    // Apply [Color.1] results onto pendingMatVirtuals before committing virtual IDRKs
    for (const auto& j : synthJobs) {
        if (j.ci != 0) continue;
        const auto& cand = colorMaskCandidates[j.candIdx];
        if (j.ok) {
            pal0G1tFks[j.leafLc] = j.palFk;
            for (auto& pv : pendingMatVirtuals) {
                if (pv.privFk == cand.basePrivFk) {
                    pv.rawPath = j.outP;
                    pv.rawSize = j.outSz;
                    break;
                }
            }
            char lbuf[384];
            std::snprintf(lbuf, sizeof(lbuf),
                          "[%s] CMASK [Color.%d '%s'] %s (%s) -> 0x%08x.g1t (%llu B, mask=%ux%u, BC)",
                          mod.relFolder.c_str(), j.presetIndex, j.presetName.c_str(),
                          cand.maf->leaf.c_str(), cmask::TargetName(cand.target),
                          j.palFk, static_cast<unsigned long long>(j.outSz), j.mask->w, j.mask->h);
            outLogs.push_back(lbuf);
        } else {
            outLogs.push_back("[" + mod.relFolder + "] CMASK SKIP " + cand.maf->leaf + ": " + j.err);
        }
    }

    // Commit Material virtual IDRKs now that at least one character role will isolate
    for (const auto& pv : pendingMatVirtuals) {
        RegisterVirtualIdrk(matRdb, result, pv.privFk, pv.maf->resolved.typeKtid,
                            pv.rawSize, pv.et, pv.params, pv.rawPath);
    }
    for (uint32_t fk : pendingIsolatedFks) {
        result.modIsolatedVanillaFks[mod.relNorm].insert(fk);
        outClaimedOrigFks.insert(fk);
    }

    // Commit [Color.2..Color.N] G1T files once per mod (shared across roles of this mod)
    std::vector<std::unordered_map<uint32_t, uint32_t>> modPalG1tRemaps;
    if (!mergedPresets.empty()) {
        size_t numPals = mergedPresets.size();
        modPalG1tRemaps.resize(numPals);
        auto& mcVec = result.modColors[mod.relNorm];
        if (mcVec.empty()) {
            mcVec.resize(numPals);
            for (size_t ci = 0; ci < numPals; ci++) {
                mcVec[ci].index = mergedPresets[ci].index;
                mcVec[ci].name = mergedPresets[ci].name;
                mcVec[ci].swatchRgb = mergedPresets[ci].swatchRgb;
            }
        }
        if (mcVec[0].colorG1tFks.empty()) mcVec[0].colorG1tFks = pal0G1tFks;
        for (const auto& fo : folderOvEntries) {
            RegisterVirtualIdrk(matRdb, result, fo.palFk, fo.typeKtid, fo.fsz, fo.et, fo.params, fo.path);
            modPalG1tRemaps[fo.ci][fo.basePrivFk] = fo.palFk;
            outLogs.push_back(fo.logLine);
        }
        for (const auto& j : synthJobs) {
            if (j.ci == 0) continue;
            const auto& cand = colorMaskCandidates[j.candIdx];
            if (j.ok) {
                RegisterVirtualIdrk(matRdb, result, j.palFk, cand.maf->resolved.typeKtid,
                                    j.outSz, cand.et, cand.params, j.outP);
                modPalG1tRemaps[j.ci][cand.basePrivFk] = j.palFk;
                mcVec[j.ci].colorG1tFks[j.leafLc] = j.palFk;
                char lbuf[384];
                std::snprintf(lbuf, sizeof(lbuf),
                              "[%s] CMASK [Color.%d '%s'] %s (%s) -> 0x%08x.g1t (%llu B, BC)",
                              mod.relFolder.c_str(), j.presetIndex, j.presetName.c_str(),
                              cand.maf->leaf.c_str(), cmask::TargetName(cand.target),
                              j.palFk, static_cast<unsigned long long>(j.outSz));
                outLogs.push_back(lbuf);
            } else {
                outLogs.push_back("[" + mod.relFolder + "] CMASK SKIP Color." + std::to_string(j.presetIndex) +
                                  " " + cand.maf->leaf + ": " + j.err);
            }
        }
    }

    // Reserve 2 dedicated live scratch palettes (P1 & P2) for every mod with _kidsmask.g1t files
    // so adding new presets or enabling new map rules works in-game with zero restarts.
    std::array<std::unordered_map<uint32_t, uint32_t>, 2> livePalG1tRemaps;
    bool hasLiveScratch = false;
    if (!modMaskPathsLc.empty()) {
        std::error_code ecCp;
        auto& liveArr = result.modLiveScratch[mod.relNorm];
        for (int li = 0; li < 2; li++) {
            for (const auto& cand : colorMaskCandidates) {
                if (!modMaskPathsLc.count(cmask::LowerCopy(cand.matStem))) continue;
                if (cand.target == cmask::TexTarget::Rfr && cmask::CheckG1tIsPkRfr(cand.maf->path)) continue;
                std::string leafLc = cmask::LowerCopy(cand.maf->leaf);
                char seed[256];
                std::snprintf(seed, sizeof(seed), "PRV:G1TL:%s:L%d:%s", mod.relNorm.c_str(), li, cand.maf->leaf.c_str());
                uint32_t scratchFk = matRdb.AllocPrivateFileId(seed);
                char fn[48];
                std::snprintf(fn, sizeof(fn), "0x%08x.g1t", scratchFk);
                fs::path outP = colorsDir / fn;
                fs::copy_file(cand.maf->path, outP, fs::copy_options::overwrite_existing, ecCp);
                if (ecCp) { ecCp.clear(); continue; }
                uint64_t outSz = fs::file_size(outP, ecCp);
                if (ecCp || outSz == 0) { ecCp.clear(); continue; }
                RegisterVirtualIdrk(matRdb, result, scratchFk, cand.maf->resolved.typeKtid,
                                    outSz, cand.et, cand.params, outP);
                livePalG1tRemaps[li][cand.basePrivFk] = scratchFk;
                liveArr[li].colorG1tFks[leafLc] = scratchFk;
                hasLiveScratch = true;
            }
        }
    }

    // 3. Isolate each active role into its own <CHAR3>_PRV_<8HEX> DB chain
    for (const auto& rs : activeRoles) {
        uint32_t origSlotHash = KatanaHashRaw(rs.slotName);
        uint32_t baseSlotHash = KatanaHashRaw(rs.baseSlotName);
        uint32_t baseCosOid   = dokSet.LookupSlotCosOid(rs.baseSlotName);
        auto* baseCsPtr = dokSet.ce1.Find(baseCosOid);
        if (!baseCsPtr || !baseCsPtr->isIdok) continue;

        uint32_t baseRsOid = baseCsPtr->ReadU32Prop(KidsIds::P_Cs_Motor);
        auto* baseRsPtr = dokSet.ce1.Find(baseRsOid);
        if (!baseRsPtr || !baseRsPtr->isIdok) continue;
        uint32_t baseDmOid = baseRsPtr->ReadU32Prop(KidsIds::P_Mc_Dm);
        auto* baseDmPtr = dokSet.ce.Find(baseDmOid);
        if (!baseDmPtr || !baseDmPtr->isIdok) continue;

        uint32_t baseG1mFk = baseDmPtr->ReadU32Prop(KidsIds::P_Dm_G1m);
        uint32_t baseOidFk = 0;
        if (baseG1mFk != 0) {
            if (auto itG = charRdb.byFileId.find(baseG1mFk); itG != charRdb.byFileId.end()) {
                const auto& gp = charRdb.entries[itG->second].paramBytes;
                if (gp.size() >= 0x30) baseOidFk = ReadU32(gp.data() + 0x2C);
            }
        }

        uint32_t privSlotHash = 0;
        std::string privSlotName = AllocUniquePrivSlotName(dokSet, rs.slotName, mod.relNorm, privSlotHash);
        if (privSlotName.empty() || privSlotHash == 0) continue;

        std::string csSeed = "PRV:CS:" + privSlotName;
        std::string rsSeed = "PRV:MC:" + privSlotName;
        std::string dmSeed = "PRV:DM:" + privSlotName;

        uint32_t privCsOid = dokSet.CloneRecordSafe(dokSet.ce1, baseCosOid, csSeed);
        uint32_t privRsOid = dokSet.CloneRecordSafe(dokSet.ce1, baseRsOid,  rsSeed);
        uint32_t privDmOid = dokSet.CloneRecordSafe(dokSet.ce,  baseDmOid,  dmSeed);
        if (!privCsOid || !privRsOid || !privDmOid) continue;

        if (auto* pcs = dokSet.ce1.Find(privCsOid)) pcs->SetOrAddU32(KidsIds::P_Cs_Motor, 5, privRsOid);
        if (auto* prs = dokSet.ce1.Find(privRsOid)) prs->SetOrAddU32(KidsIds::P_Mc_Dm, 5, privDmOid);
        dokSet.ce1.dirty = true; dokSet.dirtyCe1 = true;
        dokSet.ce.dirty  = true; dokSet.dirtyCe  = true;

        dokSet.AddScnRootEntry(privSlotHash, privCsOid, privSlotName, baseSlotHash);
        result.modPrivateSlots[mod.relNorm][origSlotHash] = privSlotHash;
        result.privToOrigSlot[privSlotHash] = baseSlotHash;

        // 3a. Virtualize Character/<slot>.* onto privDm + charRdb
        std::string slotLc = ToLowerAscii(rs.slotName);
        std::string baseLc = ToLowerAscii(rs.baseSlotName);
        auto findCharAsset = [&](std::string_view ext) -> const ModAssetFile* {
            const ModAssetFile* baseMatch = nullptr;
            for (const auto& ca : mod.charAssets) {
                if (ca.resolved.ext != ext || !ca.resolved.isNamed) continue;
                std::string stLc = ToLowerAscii(ca.resolved.stem);
                if (stLc == slotLc) return &ca;
                if (stLc == baseLc && !baseMatch) baseMatch = &ca;
            }
            return baseMatch;
        };

        auto* pdm = dokSet.ce.Find(privDmOid);
        uint32_t privOidFk = 0;
        if (const auto* oidAsset = findCharAsset("oid")) {
            uint32_t et = 0; std::vector<uint8_t> params;
            PrepareTemplateParams(charRdb, oidAsset->resolved.fileKtid, oidAsset->resolved.typeKtid, et, params);
            privOidFk = AllocSlotAssetFk(charRdb, privSlotName, "oid", "PRV:OID:" + privSlotName);
            RegisterVirtualIdrk(charRdb, result, privOidFk, oidAsset->resolved.typeKtid,
                                oidAsset->size, et, params, oidAsset->path);
            result.modIsolatedVanillaFks[mod.relNorm].insert(oidAsset->resolved.fileKtid);
            outClaimedOrigFks.insert(oidAsset->resolved.fileKtid);
        }

        if (const auto* g1mAsset = findCharAsset("g1m")) {
            uint32_t et = 0; std::vector<uint8_t> params;
            PrepareTemplateParams(charRdb, baseG1mFk ? baseG1mFk : g1mAsset->resolved.fileKtid, 0x563BDEF1u, et, params);
            uint32_t targetOid = (privOidFk != 0) ? privOidFk : baseOidFk;
            if (params.size() >= 0x30 && targetOid != 0) WriteU32(params.data() + 0x2C, targetOid);
            uint32_t privG1m = AllocSlotAssetFk(charRdb, privSlotName, "g1m", "PRV:G1M:" + privSlotName);
            RegisterVirtualIdrk(charRdb, result, privG1m, 0x563BDEF1u, g1mAsset->size, et, params, g1mAsset->path);
            pdm->SetOrAddU32(KidsIds::P_Dm_G1m, 5, privG1m);
            result.modIsolatedVanillaFks[mod.relNorm].insert(g1mAsset->resolved.fileKtid);
            outClaimedOrigFks.insert(g1mAsset->resolved.fileKtid);
        } else if (privOidFk != 0 && baseG1mFk != 0) {
            std::vector<uint8_t> rawG1m;
            if (charRdb.ExtractPayload(gameDir, "CharacterEditor.rdb", baseG1mFk, rawG1m)) {
                uint32_t et = 0; std::vector<uint8_t> params;
                PrepareTemplateParams(charRdb, baseG1mFk, 0x563BDEF1u, et, params);
                if (params.size() >= 0x30) WriteU32(params.data() + 0x2C, privOidFk);
                uint32_t privG1m = AllocSlotAssetFk(charRdb, privSlotName, "g1m", "PRV:G1M:" + privSlotName);
                charRdb.UpsertExternalWithTemplate(privG1m, 0x563BDEF1u, rawG1m.size(), et, params);
                auto wrapped = BuildUncompressedIdrkFile(rawG1m.data(), rawG1m.size(), privG1m, 0x563BDEF1u, et, params);
                char fn[32]; std::snprintf(fn, sizeof(fn), "0x%08x.file", privG1m);
                fs::path outP = filesDir / fn;
                if (WriteFileBytes(outP, wrapped.data(), wrapped.size())) {
                    result.externalFileRedirects[privG1m] = outP;
                    pdm->SetOrAddU32(KidsIds::P_Dm_G1m, 5, privG1m);
                }
            }
        }

        struct DmPropAsset { const char* ext; uint32_t propHash; };
        static const DmPropAsset kDmAssets[] = {
            { "grp",    KidsIds::P_Dm_Grp    },
            { "mtl",    KidsIds::P_Dm_Mtl    },
            { "swg",    KidsIds::P_Dm_Swg    },
            { "oidex",  KidsIds::P_Dm_Oidex  },
            { "rigbin", KidsIds::P_Dm_Rigbin },
        };
        for (const auto& da : kDmAssets) {
            if (const auto* ca = findCharAsset(da.ext)) {
                uint32_t et = 0; std::vector<uint8_t> params;
                PrepareTemplateParams(charRdb, ca->resolved.fileKtid, ca->resolved.typeKtid, et, params);
                uint32_t privFk = AllocSlotAssetFk(charRdb, privSlotName, da.ext,
                                                   std::string("PRV:") + da.ext + ":" + privSlotName);
                RegisterVirtualIdrk(charRdb, result, privFk, ca->resolved.typeKtid, ca->size, et, params, ca->path);
                pdm->SetOrAddU32(da.propHash, 5, privFk);
                result.modIsolatedVanillaFks[mod.relNorm].insert(ca->resolved.fileKtid);
                outClaimedOrigFks.insert(ca->resolved.fileKtid);
            } else if (rs.isCustomExtra && pdm->FindProp(da.propHash) != nullptr) {
                pdm->SetOrAddU32(da.propHash, 5, 0);
            }
        }

        if (const auto* mudAsset = findCharAsset("mud")) {
            uint32_t et = 0; std::vector<uint8_t> params;
            PrepareTemplateParams(kidsRdb, mudAsset->resolved.fileKtid, mudAsset->resolved.typeKtid, et, params);
            uint32_t privMud = AllocSlotAssetFk(kidsRdb, privSlotName, "mud", "PRV:MUD:" + privSlotName);
            RegisterVirtualIdrk(kidsRdb, result, privMud, mudAsset->resolved.typeKtid, mudAsset->size, et, params, mudAsset->path);
            pdm->SetOrAddU32(KidsIds::P_Dm_Mud, 5, privMud);
            dokSet.dirtyCe = true;
            result.modIsolatedVanillaFks[mod.relNorm].insert(mudAsset->resolved.fileKtid);
            outClaimedOrigFks.insert(mudAsset->resolved.fileKtid);
        }

        // Pre-parse Character/<slot>.mtl and Character/<slot>.g1m material slot layouts (0x00010002)
        // so KTS selection/synthesis matches the actual G1M shader texture slots.
        std::vector<uint32_t> mtlHashes;
        std::unordered_map<uint32_t, std::vector<G1mTexSlot>> modMatG1mSlots;
        if (const auto* mtlAsset = findCharAsset("mtl")) {
            std::vector<uint8_t> mb;
            if (ReadFileBytes(mtlAsset->path, mb)) {
                mtlHashes = ParseMtlMaterialHashes(mb);
                auto hashToIdx = ParseMtlHashToMatIdx(mb);
                if (const auto* g1mAsset = findCharAsset("g1m")) {
                    std::vector<uint8_t> gb;
                    if (ReadFileBytes(g1mAsset->path, gb)) {
                        auto g1mMats = ParseG1mMaterials(gb);
                        for (const auto& kv : hashToIdx) {
                            if (kv.second < g1mMats.size() && !g1mMats[kv.second].empty()) {
                                modMatG1mSlots[kv.first] = g1mMats[kv.second];
                            }
                        }
                    }
                }
            }
        }

        // 3b. Prepare PatchIsolationCtx for this private slot
        DokSet::PatchIsolationCtx ctx;
        ctx.isolated = true;
        ctx.salt = privSlotName;
        ctx.gameDir = &gameDir;
        ctx.filesDir = &filesDir;
        ctx.matRdb = &matRdb;
        ctx.externalFileRedirects = &result.externalFileRedirects;
        ctx.g1tFkRemap = &modG1tRemap;
        ctx.ktsFkRemap = &modKtsRemap;
        ctx.ktsFkByNameHash = &modKtsByNameHash;
        ctx.vanillaMbeByKtid = &isoState.vanillaMbeByKtid;
        ctx.vanillaMatByHash = &isoState.vanillaMatByHash;
        ctx.ce1OwnedMbes = &isoState.ce1OwnedMbes;
        ctx.ownedHairMbes = &isoState.ownedHairMbes;
        ctx.ownedRibbonMbes = &isoState.ownedRibbonMbes;
        ctx.ownedMbeByKts = &isoState.ownedMbeByKts;
        ctx.vanillaKtsPrimaries = &isoState.vanillaKtsPrimaries;
        ctx.modMatG1mSlots = &modMatG1mSlots;
        ctx.modKtidPairs = &ktidParsedByOrigFk;
        ctx.stemTexOidToPrivG1t = &modStemTexOidToPrivG1t;

        std::vector<const DokPatch*> matchingPatches;
        for (const auto& jp : parsedDokPatches) {
            std::string jpLc = ToLowerAscii(jp.slotName);
            if (jpLc.empty() || jpLc == slotLc || (!rs.isCustomExtra && jpLc == baseLc) || (rs.isCustomExtra && parsedDokPatches.size() == 1 && jpLc == baseLc)) {
                matchingPatches.push_back(&jp);
            }
        }

        // Pre-apply ceTextures & matTextures from matching .dokpatch.json BEFORE rewriting
        // Character/<slot>.ktid (Step 3b) and Material/*.ktid (Step 3c) so OID remaps apply cleanly.
        struct PreTexCounts { int ceAdded = 0; int matTexAdded = 0; };
        std::vector<PreTexCounts> preTexStats(matchingPatches.size());
        for (size_t pi = 0; pi < matchingPatches.size(); pi++) {
            dokSet.ApplyDokPatchTextures(*matchingPatches[pi], &ctx, preTexStats[pi].ceAdded, preTexStats[pi].matTexAdded);
        }

        // Load vanilla base slot .ktid pairs for safe fallback when a mod's Character/<slot>.ktid
        // omits or references foreign MaterialEditor TexCtx OIDs.
        std::unordered_map<uint32_t, uint32_t> vanCharOidBySlot;
        uint32_t vanCharKtid = 0;
        std::vector<uint8_t> vanKb;
        {
            auto* pdmCur = dokSet.ce.Find(privDmOid);
            uint32_t baseCharTbcOid = pdmCur ? pdmCur->ReadU32Prop(KidsIds::P_Mbe_TbcObj) : 0;
            auto* ptbcCur = baseCharTbcOid ? dokSet.ce.Find(baseCharTbcOid) : nullptr;
            vanCharKtid = ptbcCur ? ptbcCur->ReadU32Prop(KidsIds::P_Tbc_Ktid) : 0;
            if (vanCharKtid != 0 &&
                charRdb.ExtractPayload(gameDir, "CharacterEditor.rdb", vanCharKtid, vanKb)) {
                for (const auto& kv : ParseKtidEntries(vanKb)) {
                    if (kv.second != 0) vanCharOidBySlot[kv.first] = kv.second;
                }
            }
        }

        // Character/<slot>.ktid -> remap CE texture references into private CE TexCtx, emit private Char ktid,
        // and clone & wire privDm->P_Mbe_TbcObj (T_Tbc->P_Tbc_Ktid = privCharKtid) in dokSet.ce!
        const auto* ckt = findCharAsset("ktid");
        // Precompute CE1ResourceStaticTexture[<slotStem>_<g1tStem>] OIDs so DOA6LR-deduplicated
        // CE TexCtx entries (e.g. CRI_COS_033_..._CRICOS033_a01_kidsnmh -> AYACOS033_a01_kidsnmh)
        // still bind to the mod's private .g1t even when P_Tex_G1t points to another costume.
        std::unordered_map<uint32_t, uint32_t> charSlotTexOidToPrivG1t;
        auto addCharSlotTexOids = [&](const std::string& slotStem) {
            if (slotStem.empty()) return;
            for (const auto& gp : modG1tsWithPrivFk) {
                if (!gp.first->resolved.isNamed) continue;
                uint32_t cand = KatanaHashRaw("CE1ResourceStaticTexture\xEF\xBC\xBB" + slotStem + "_" + gp.first->resolved.stem + "\xEF\xBC\xBD");
                charSlotTexOidToPrivG1t.emplace(cand, gp.second);
            }
        };
        if (ckt && ckt->resolved.isNamed) addCharSlotTexOids(ckt->resolved.stem);
        addCharSlotTexOids(rs.slotName);
        if (rs.baseSlotName != rs.slotName) addCharSlotTexOids(rs.baseSlotName);

        std::vector<uint8_t> ktidBytes;
        if (ckt) {
            ReadFileBytes(ckt->path, ktidBytes);
        } else if (!modG1tRemap.empty() && !vanKb.empty()) {
            // Even when a mod omits Character/<slot>.ktid (e.g. MAR_HAIR_022 / DGO_COS_030 / faces),
            // clone & remap the vanilla .ktid onto privCharKtid if any Material/*.g1t overrides its textures.
            for (const auto& kv : ParseKtidEntries(vanKb)) {
                auto* ex = kv.second ? dokSet.ce.Find(kv.second) : nullptr;
                if ((ex && ex->isIdok && modG1tRemap.count(ex->ReadU32Prop(KidsIds::P_Tex_G1t))) ||
                    charSlotTexOidToPrivG1t.count(kv.second) ||
                    modStemTexOidToPrivG1t.count(kv.second)) {
                    ktidBytes = std::move(vanKb);
                    break;
                }
            }
        }
        if (!ktidBytes.empty()) {
            auto cPairs = ParseKtidEntries(ktidBytes);
            for (size_t i = 0; i < cPairs.size(); i++) {
                uint32_t objId = cPairs[i].second;
                if (objId == 0) continue;
                if (auto itRemap = ctx.ceTexOidRemap.find(objId); itRemap != ctx.ceTexOidRemap.end()) {
                    cPairs[i].second = itRemap->second;
                    continue;
                }
                if (ctx.ownedCeTexOids.count(objId)) {
                    continue;
                }
                auto* existing = dokSet.ce.Find(objId);
                uint32_t resolvedPrivG1t = 0;
                if (existing && existing->isIdok) {
                    uint32_t origG1t = existing->ReadU32Prop(KidsIds::P_Tex_G1t);
                    if (auto itG = modG1tRemap.find(origG1t); itG != modG1tRemap.end()) {
                        resolvedPrivG1t = itG->second;
                    } else if (auto itC = charSlotTexOidToPrivG1t.find(objId); itC != charSlotTexOidToPrivG1t.end()) {
                        resolvedPrivG1t = itC->second;
                    } else if (auto itS = modStemTexOidToPrivG1t.find(objId); itS != modStemTexOidToPrivG1t.end()) {
                        resolvedPrivG1t = itS->second;
                    }
                } else {
                    // Never fall back positionally to modG1tsWithPrivFk[i] — that corrupts eye/face slots!
                    if (auto itS = modStemTexOidToPrivG1t.find(objId); itS != modStemTexOidToPrivG1t.end()) {
                        resolvedPrivG1t = itS->second;
                    }
                    if (resolvedPrivG1t == 0) {
                        if (auto itC = charSlotTexOidToPrivG1t.find(objId); itC != charSlotTexOidToPrivG1t.end()) {
                            resolvedPrivG1t = itC->second;
                        }
                    }
                    if (resolvedPrivG1t == 0) {
                        if (auto itM = ctx.matTexOidRemap.find(objId); itM != ctx.matTexOidRemap.end()) {
                            if (auto* mr = dokSet.mat.Find(itM->second); mr && mr->isIdok) {
                                resolvedPrivG1t = mr->ReadU32Prop(KidsIds::P_Tex_G1t);
                            }
                        }
                    }
                    if (resolvedPrivG1t == 0) {
                        if (auto* matRec = dokSet.mat.Find(objId); matRec && matRec->isIdok) {
                            uint32_t mg = matRec->ReadU32Prop(KidsIds::P_Tex_G1t);
                            if (auto itG = modG1tRemap.find(mg); itG != modG1tRemap.end()) {
                                resolvedPrivG1t = itG->second;
                            } else {
                                resolvedPrivG1t = mg;
                            }
                        }
                    }
                    if (resolvedPrivG1t == 0) {
                        if (auto itV = vanCharOidBySlot.find(cPairs[i].first); itV != vanCharOidBySlot.end()) {
                            if (auto* vr = dokSet.ce.Find(itV->second); vr && vr->isIdok) {
                                uint32_t vg = vr->ReadU32Prop(KidsIds::P_Tex_G1t);
                                if (auto itG = modG1tRemap.find(vg); itG != modG1tRemap.end()) {
                                    resolvedPrivG1t = itG->second;
                                } else {
                                    cPairs[i].second = itV->second;
                                }
                            }
                        }
                    }
                }
                if (resolvedPrivG1t != 0) {
                    char seed[256];
                    std::snprintf(seed, sizeof(seed), "PRV:CE:%s:0x%08x", privSlotName.c_str(), objId);
                    uint32_t privTexOid = dokSet.ce.AllocHashedOid(seed);
                    DokSet::UpsertStaticTexture(dokSet.ce, privTexOid, resolvedPrivG1t);
                    dokSet.dirtyCe = true;
                    ctx.ceTexOidRemap[objId] = privTexOid;
                    cPairs[i].second = privTexOid;
                }
            }
            bool dummyDirty = false;
            uint32_t privCharKtid = AllocSlotAssetFk(charRdb, privSlotName, "ktid", "PRV:CKT:" + privSlotName);
            DokSet::EmitPrivateKtidFile(charRdb, nullptr, false, dummyDirty, filesDir,
                                        result.externalFileRedirects, privCharKtid, {}, {}, cPairs);

            uint32_t baseCharTbcOid = 0;
            if (auto* pdmCur = dokSet.ce.Find(privDmOid)) {
                baseCharTbcOid = pdmCur->ReadU32Prop(KidsIds::P_Mbe_TbcObj);
            }
            uint32_t privCharTbcOid = 0;
            if (baseCharTbcOid != 0 && dokSet.ce.Contains(baseCharTbcOid)) {
                privCharTbcOid = dokSet.CloneRecordSafe(dokSet.ce, baseCharTbcOid, "PRV:CTBC:" + privSlotName);
                if (auto* ptbc = dokSet.ce.Find(privCharTbcOid)) {
                    ptbc->SetOrAddU32(KidsIds::P_Tbc_Ktid, 5, privCharKtid);
                }
            } else {
                privCharTbcOid = dokSet.ce.AllocHashedOid("PRV:CTBC:" + privSlotName);
                IdokRecord tbcRec;
                tbcRec.isIdok = true;
                tbcRec.oid = privCharTbcOid;
                tbcRec.type = KidsIds::T_Tbc;
                tbcRec.parsed = true;
                tbcRec.dirty = true;
                tbcRec.SetOrAddU32(KidsIds::P_Tbc_Ktid, 5, privCharKtid);
                tbcRec.SetOrAddU32(KidsIds::P_Tbc_Flag, 5, 0);
                dokSet.ce.Insert(std::move(tbcRec));
            }
            if (auto* pdmNow = dokSet.ce.Find(privDmOid)) {
                pdmNow->SetOrAddU32(KidsIds::P_Mbe_TbcObj, 5, privCharTbcOid);
            }
            dokSet.ce.dirty = true;
            dokSet.dirtyCe = true;

            if (ckt) {
                result.modIsolatedVanillaFks[mod.relNorm].insert(ckt->resolved.fileKtid);
                outClaimedOrigFks.insert(ckt->resolved.fileKtid);
            }
        }
        // Vanilla slots with MaterialRegisterType==0, NoUseTextures==0, and empty P_Mc_Mrnh/NameArr
        // (e.g. LEI_HAIR_033 / MAR_HAIR_022 / faces) bind textures via G1MG + Character/<slot>.ktid.
        // Do not inject T_Mbe/KTS overrides for hashes already belonging to the slot's own vanilla .mtl.
        if (!rs.isCustomExtra && !mtlHashes.empty()) {
            auto* basePrs = dokSet.ce1.Find(privRsOid);
            auto* basePdm = dokSet.ce.Find(privDmOid);
            if (basePrs && basePdm &&
                basePrs->ReadU32Prop(0x6AB12F24u) == 0u &&
                basePdm->ReadU32Prop(0x45883D02u) == 0u &&
                basePrs->ReadU32ArrayProp(KidsIds::P_Mc_Mrnh).empty() &&
                basePrs->ReadU32ArrayProp(KidsIds::P_Mc_NameArr).empty()) {
                ResolvedAsset raBaseMtl;
                std::vector<uint8_t> vanMtlBytes;
                if (TryResolveAssetFile(rs.baseSlotName + ".mtl", raBaseMtl) &&
                    charRdb.ExtractPayload(gameDir, "CharacterEditor.rdb", raBaseMtl.fileKtid, vanMtlBytes)) {
                    auto vanHashes = ParseMtlMaterialHashes(vanMtlBytes);
                    std::unordered_set<uint32_t> vanSet(vanHashes.begin(), vanHashes.end());
                    std::erase_if(mtlHashes, [&](uint32_t h) { return vanSet.count(h) != 0; });
                }
            }
        }

        bool skipExistingMatClone = false;
        if (rs.isCustomExtra && !matchingPatches.empty()) {
            skipExistingMatClone = true;
            for (const auto* jp : matchingPatches) {
                if (!jp->onlyNewMaterials) { skipExistingMatClone = false; break; }
            }
        }

        // 3b-pre. Resolve foreign vanilla material hashes in Character/<slot>.mtl (e.g. swapped costumes)
        // into privCs / privRs BEFORE Step 3c so mod .g1t/.kts edits also clone them cleanly.
        size_t swappedMatAdded = 0;
        if (!skipExistingMatClone && !mtlHashes.empty()) {
            auto* pcs = dokSet.ce1.Find(privCsOid);
            auto* prs = dokSet.ce1.Find(privRsOid);
            auto curNameHashes = prs->ReadU32ArrayProp(KidsIds::P_Mc_NameArr);
            auto curDefaultMis = prs->ReadU32ArrayProp(KidsIds::P_Mc_DefaultMis);
            auto curPairs      = prs->ReadU32ArrayProp(KidsIds::P_Mc_Mrnh);
            auto curCsMi       = pcs->ReadU32ArrayProp(KidsIds::P_Cs_Mi);
            uint32_t curPalCnt = pcs->ReadU32Prop(KidsIds::P_Cs_Cvn);
            int oldSlotCount   = !curNameHashes.empty() ? static_cast<int>(curNameHashes.size())
                               : !curDefaultMis.empty() ? static_cast<int>(curDefaultMis.size())
                               : (curPairs.size() >= 2 ? static_cast<int>(curPairs.size() / 2) : 0);

            std::unordered_set<uint32_t> knownHashes;
            for (uint32_t h : curNameHashes) knownHashes.insert(h);
            for (size_t i = 0; i + 1 < curPairs.size(); i += 2) knownHashes.insert(curPairs[i]);

            std::vector<std::pair<uint32_t, uint32_t>> swappedPairs;
            for (uint32_t mh : mtlHashes) {
                if (knownHashes.count(mh) || matKtidByNameHash.count(mh)) continue;
                auto itV = isoState.vanillaMatByHash.find(mh);
                if (itV == isoState.vanillaMatByHash.end() || itV->second == 0) continue;
                knownHashes.insert(mh);
                swappedPairs.emplace_back(mh, itV->second);
            }
            if (!swappedPairs.empty()) {
                dokSet.AppendMaterialSlots(pcs, prs,
                                           std::move(curNameHashes), std::move(curDefaultMis),
                                           std::move(curPairs), std::move(curCsMi),
                                           curPalCnt, oldSlotCount, false, swappedPairs);
                swappedMatAdded = swappedPairs.size();
            }
        }

        // 3c. Clone existing material slots on privCs / privRs referencing modified .g1t / .kts / Material/*.ktid
        if (!skipExistingMatClone)
        {
            auto* pcs = dokSet.ce1.Find(privCsOid);
            auto* prs = dokSet.ce1.Find(privRsOid);
            auto curCsMi = pcs->ReadU32ArrayProp(KidsIds::P_Cs_Mi);
            auto curDefMis = prs->ReadU32ArrayProp(KidsIds::P_Mc_DefaultMis);
            auto curPairs = prs->ReadU32ArrayProp(KidsIds::P_Mc_Mrnh);

            std::unordered_set<uint32_t> uniqueMbe;
            for (uint32_t v : curCsMi) if (v) uniqueMbe.insert(v);
            for (uint32_t v : curDefMis) if (v) uniqueMbe.insert(v);
            for (size_t i = 1; i < curPairs.size(); i += 2) if (curPairs[i]) uniqueMbe.insert(curPairs[i]);

            std::unordered_map<uint32_t, uint32_t> mbeRemap;
            for (uint32_t origMbe : uniqueMbe) {
                auto* mbeRec = dokSet.mat.Find(origMbe);
                if (!mbeRec || !mbeRec->isIdok) continue;
                uint32_t origKts = mbeRec->ReadU32Prop(KidsIds::P_Mbe_Kts);
                uint32_t newKts = modKtsRemap.count(origKts) ? modKtsRemap[origKts] : 0;
                uint32_t origTbc = mbeRec->ReadU32Prop(KidsIds::P_Mbe_TbcObj);
                auto* tbcRec = dokSet.mat.Find(origTbc);
                bool hasValidTbc = (tbcRec && tbcRec->isIdok);
                uint32_t origKtid = hasValidTbc ? tbcRec->ReadU32Prop(KidsIds::P_Tbc_Ktid) : 0;

                const std::vector<std::pair<uint32_t, uint32_t>>* pairsPtr = nullptr;
                bool hasModKtidFile = false;
                if (auto itMK = ktidParsedByOrigFk.find(origKtid); itMK != ktidParsedByOrigFk.end()) {
                    pairsPtr = &itMK->second;
                    hasModKtidFile = true;
                } else {
                    pairsPtr = GetVanillaMatKtidPairs(isoState, matRdb, gameDir, origKtid);
                }

                uint32_t newKtidFk = 0;
                if (pairsPtr) {
                    bool anyTexChanged = false;
                    auto remapped = DokSet::ParseAndRemapKtidPairs(
                        *pairsPtr, dokSet.mat, &ctx.matTexOidRemap, &modG1tRemap,
                        privSlotName, false, dokSet.dirtyMat, anyTexChanged,
                        &modStemTexOidToPrivG1t);
                    if (anyTexChanged || hasModKtidFile) {
                        char seed[256];
                        std::snprintf(seed, sizeof(seed), "PRV:EKT:%s:0x%08x", privSlotName.c_str(), origMbe);
                        DokSet::EmitPrivateKtidFile(matRdb, matRnk, hasMatRnk, matRnkDirty, filesDir,
                                                    result.externalFileRedirects, newKtidFk, seed, {}, remapped);
                        if (hasModKtidFile) {
                            result.modIsolatedVanillaFks[mod.relNorm].insert(origKtid);
                            outClaimedOrigFks.insert(origKtid);
                        }
                    }
                }
                if (newKtidFk != 0 || newKts != 0) {
                    uint32_t targetTbc = origTbc;
                    if (newKtidFk != 0 && hasValidTbc) {
                        char seed[256];
                        std::snprintf(seed, sizeof(seed), "PRV:ETBC:%s:0x%08x", privSlotName.c_str(), origMbe);
                        targetTbc = dokSet.CloneRecordSafe(dokSet.mat, origTbc, seed);
                        if (auto* pt = dokSet.mat.Find(targetTbc)) {
                            pt->SetOrAddU32(KidsIds::P_Tbc_Ktid, 5, newKtidFk);
                        }
                        dokSet.dirtyMat = true;
                    }
                    char seed[256];
                    std::snprintf(seed, sizeof(seed), "PRV:EMI:%s:0x%08x", privSlotName.c_str(), origMbe);
                    uint32_t newMbe = dokSet.CloneRecordSafe(dokSet.mat, origMbe, seed);
                    if (auto* pm = dokSet.mat.Find(newMbe)) {
                        if (targetTbc != origTbc) pm->SetOrAddU32(KidsIds::P_Mbe_TbcObj, 5, targetTbc);
                        if (newKts != 0) pm->SetOrAddU32(KidsIds::P_Mbe_Kts, 5, newKts);
                    }
                    dokSet.dirtyMat = true;
                    mbeRemap[origMbe] = newMbe;
                }
            }
            if (!mbeRemap.empty()) {
                for (auto& v : curCsMi) if (mbeRemap.count(v)) v = mbeRemap[v];
                for (auto& v : curDefMis) if (mbeRemap.count(v)) v = mbeRemap[v];
                for (size_t i = 1; i < curPairs.size(); i += 2) if (mbeRemap.count(curPairs[i])) curPairs[i] = mbeRemap[curPairs[i]];
                pcs->SetU32Array(KidsIds::P_Cs_Mi, curCsMi, 5);
                prs->SetU32Array(KidsIds::P_Mc_DefaultMis, curDefMis, 5);
                prs->SetU32Array(KidsIds::P_Mc_Mrnh, curPairs, 5);
                dokSet.ce1.dirty = true; dokSet.dirtyCe1 = true;
            }
        }

        // 3d. Apply explicit .dokpatch.json targeting this role OR fallback .mtl/.ktid detection onto privSlotName
        bool hadMatchingJson = false;
        for (size_t pi = 0; pi < matchingPatches.size(); pi++) {
            const auto& jp = *matchingPatches[pi];
            hadMatchingJson = true;
            DokPatch redirected = jp;
            redirected.slotName = privSlotName;
            redirected.cosOid = privCsOid;
            redirected.renderSettingOid = privRsOid;
            if (redirected.templateSlotName.empty()) redirected.templateSlotName = rs.baseSlotName;
            for (const auto& nm : redirected.newMaterials) {
                result.modIsolatedVanillaFks[mod.relNorm].insert(nm.ktidFileKtid);
                outClaimedOrigFks.insert(nm.ktidFileKtid);
            }
            std::string msg;
            dokSet.ApplyDokPatchEx(redirected, &ctx, msg, false, preTexStats[pi].ceAdded, preTexStats[pi].matTexAdded);
            outLogs.push_back("[" + mod.relFolder + " -> " + privSlotName + "] " + msg);
        }

        if (!hadMatchingJson && (parsedDokPatches.empty() || rs.isCustomExtra)) {
            DokPatch fbPatch;
            fbPatch.sourceLabel = mod.relFolder + " (auto)";
            fbPatch.slotName = privSlotName;
            fbPatch.cosOid = privCsOid;
            fbPatch.renderSettingOid = privRsOid;
            fbPatch.templateSlotName = rs.baseSlotName;

            if (parsedDokPatches.empty()) {
                for (const auto& kf : mod.matAssets) {
                    if (kf.resolved.ext != "ktid") continue;
                    auto itP = ktidParsedByOrigFk.find(kf.resolved.fileKtid);
                    if (itP == ktidParsedByOrigFk.end()) continue;
                    const auto& pairs = itP->second;
                    for (size_t i = 0; i < pairs.size(); i++) {
                        uint32_t objId = pairs[i].second;
                        if (objId == 0) continue;
                        auto* existing = dokSet.mat.Find(objId);
                        if (existing && existing->isIdok) {
                            uint32_t og = existing->ReadU32Prop(KidsIds::P_Tex_G1t);
                            if (modG1tRemap.count(og)) {
                                fbPatch.matTextures.push_back({ objId, og });
                            } else if (auto itS = modStemTexOidToPrivG1t.find(objId); itS != modStemTexOidToPrivG1t.end()) {
                                fbPatch.matTextures.push_back({ objId, itS->second });
                            }
                            continue;
                        }
                        uint32_t g1tFk = 0;
                        if (auto itS = modStemTexOidToPrivG1t.find(objId); itS != modStemTexOidToPrivG1t.end()) {
                            g1tFk = itS->second;
                        } else if (kf.resolved.isNamed) {
                            for (const auto& gp : modG1tsWithPrivFk) {
                                if (!gp.first->resolved.isNamed) continue;
                                uint32_t cand = KatanaHashRaw("CE1ResourceStaticTexture\xEF\xBC\xBB" + kf.resolved.stem + "_" + gp.first->resolved.stem + "\xEF\xBC\xBD");
                                if (cand == objId) { g1tFk = gp.second; break; }
                            }
                        }
                        if (g1tFk != 0) fbPatch.matTextures.push_back({ objId, g1tFk });
                    }
                }
            }

            if (!mtlHashes.empty()) {
                auto* prs = dokSet.ce1.Find(privRsOid);
                std::unordered_set<uint32_t> existingHashes;
                for (uint32_t h : prs->ReadU32ArrayProp(KidsIds::P_Mc_NameArr)) existingHashes.insert(h);
                auto mcPairs = prs->ReadU32ArrayProp(KidsIds::P_Mc_Mrnh);
                for (size_t i = 0; i + 1 < mcPairs.size(); i += 2) existingHashes.insert(mcPairs[i]);

                bool anyVanillaMatKept = false;
                for (uint32_t mh : mtlHashes) {
                    if (existingHashes.count(mh)) {
                        anyVanillaMatKept = true;
                        continue;
                    }
                    auto itK = matKtidByNameHash.find(mh);
                    if (itK == matKtidByNameHash.end()) continue;
                    existingHashes.insert(mh);
                    DokNewMaterial nm;
                    nm.name = itK->second->resolved.stem;
                    nm.nameHash = mh;
                    nm.ktidFileKtid = itK->second->resolved.fileKtid;
                    nm.templateSlotName = rs.baseSlotName;
                    nm.templateMaterialSlot = 0;
                    size_t wantSlots = ktidParsedByOrigFk[nm.ktidFileKtid].size();
                    for (size_t s = 0; s * 2 + 1 < mcPairs.size(); s++) {
                        auto* mRec = dokSet.mat.Find(mcPairs[s * 2 + 1]);
                        if (!mRec || !mRec->isIdok) continue;
                        uint32_t tbc = mRec->ReadU32Prop(KidsIds::P_Mbe_TbcObj);
                        auto* tRec = dokSet.mat.Find(tbc);
                        if (!tRec || !tRec->isIdok) continue;
                        uint32_t tplKtid = tRec->ReadU32Prop(KidsIds::P_Tbc_Ktid);
                        if (const auto* tplPairs = GetVanillaMatKtidPairs(isoState, matRdb, gameDir, tplKtid)) {
                            if (tplPairs->size() == wantSlots) {
                                nm.templateMaterialSlot = static_cast<int>(s);
                                break;
                            }
                        }
                    }
                    result.modIsolatedVanillaFks[mod.relNorm].insert(nm.ktidFileKtid);
                    outClaimedOrigFks.insert(nm.ktidFileKtid);
                    fbPatch.newMaterials.push_back(std::move(nm));
                }
                if (rs.isCustomExtra && !anyVanillaMatKept && !fbPatch.newMaterials.empty()) {
                    fbPatch.onlyNewMaterials = true;
                }
            }

            if (!fbPatch.ceTextures.empty() || !fbPatch.matTextures.empty() || !fbPatch.newMaterials.empty()) {
                std::string msg;
                dokSet.ApplyDokPatchEx(fbPatch, &ctx, msg);
                if (swappedMatAdded > 0) msg += ", +" + std::to_string(swappedMatAdded) + " swappedMats";
                outLogs.push_back("[" + mod.relFolder + " -> " + privSlotName + " (auto)] " + msg);
            } else if (swappedMatAdded > 0) {
                outLogs.push_back("[" + mod.relFolder + " -> " + privSlotName + " (auto)] slot='" + privSlotName +
                                  "': +" + std::to_string(swappedMatAdded) + " swappedMats");
            }
        }

        // 3e. Clone one private slot per [Color.2..Color.N] so unlimited colors work on
        // Costumes, Hair, Faces, and Extras with full P1/P2 independence (zero P_Cs_Cvn cap).
        if (auto itMc = result.modColors.find(mod.relNorm); itMc != result.modColors.end() && !itMc->second.empty()) {
            itMc->second[0].privSlots[origSlotHash] = privSlotHash;
        }
        if (modPalG1tRemaps.size() > 1 || hasLiveScratch) {
            auto loadKtidPairsFromRedirectOrVanilla = [&](uint32_t ktidFk, RdbDocument& rdbDoc, const char* rdbLabel) -> std::vector<std::pair<uint32_t, uint32_t>> {
                std::vector<std::pair<uint32_t, uint32_t>> pairs;
                if (ktidFk == 0) return pairs;
                if (auto itExt = result.externalFileRedirects.find(ktidFk); itExt != result.externalFileRedirects.end()) {
                    std::vector<uint8_t> rawK;
                    if (ReadFileBytes(itExt->second, rawK) && rawK.size() >= 0x30 && std::memcmp(rawK.data(), "IDRK", 4) == 0) {
                        uint64_t tot = ReadU64(rawK.data() + 8), comp = ReadU64(rawK.data() + 0x10);
                        if (tot <= rawK.size() && comp <= tot) {
                            std::vector<uint8_t> pay(rawK.begin() + (tot - comp), rawK.begin() + tot);
                            pairs = ParseKtidEntries(pay);
                        }
                    }
                    return pairs;
                }
                if (const auto* vp = GetVanillaMatKtidPairs(isoState, rdbDoc, gameDir, ktidFk)) {
                    return *vp;
                }
                std::vector<uint8_t> rawV;
                if (rdbDoc.ExtractPayload(gameDir, rdbLabel, ktidFk, rawV)) {
                    pairs = ParseKtidEntries(rawV);
                }
                return pairs;
            };

            auto cloneColorSlotChain = [&](const char* palSalt, const std::unordered_map<uint32_t, uint32_t>& palRemap) -> uint32_t {
                if (palRemap.empty()) return privSlotHash;
                uint32_t palPrivSlotHash = 0;
                std::string palPrivSlotName = AllocUniquePrivSlotName(dokSet, rs.slotName, palSalt, palPrivSlotHash);
                if (palPrivSlotName.empty() || palPrivSlotHash == 0) return privSlotHash;

                uint32_t palCsOid = dokSet.CloneRecordSafe(dokSet.ce1, privCsOid, "PRV:CS:" + palPrivSlotName);
                uint32_t palRsOid = dokSet.CloneRecordSafe(dokSet.ce1, privRsOid, "PRV:MC:" + palPrivSlotName);
                uint32_t palDmOid = dokSet.CloneRecordSafe(dokSet.ce,  privDmOid, "PRV:DM:" + palPrivSlotName);
                if (!palCsOid || !palRsOid || !palDmOid) return privSlotHash;

                if (auto* pcs = dokSet.ce1.Find(palCsOid)) pcs->SetOrAddU32(KidsIds::P_Cs_Motor, 5, palRsOid);
                if (auto* prs = dokSet.ce1.Find(palRsOid)) prs->SetOrAddU32(KidsIds::P_Mc_Dm, 5, palDmOid);
                dokSet.ce1.dirty = true; dokSet.dirtyCe1 = true;
                dokSet.ce.dirty  = true; dokSet.dirtyCe  = true;

                // Clone Character/<slot>.ktid (dokSet.ce) remapping P_Tex_G1t via palRemap
                {
                    uint32_t baseCharTbc = 0;
                    if (auto* pdm = dokSet.ce.Find(palDmOid)) baseCharTbc = pdm->ReadU32Prop(KidsIds::P_Mbe_TbcObj);
                    if (auto* tbcRec = baseCharTbc ? dokSet.ce.Find(baseCharTbc) : nullptr; tbcRec && tbcRec->isIdok) {
                        uint32_t baseCharKtid = tbcRec->ReadU32Prop(KidsIds::P_Tbc_Ktid);
                        auto baseCPairs = loadKtidPairsFromRedirectOrVanilla(baseCharKtid, charRdb, "CharacterEditor.rdb");
                        if (!baseCPairs.empty()) {
                            bool anyCeChg = false;
                            std::unordered_map<uint32_t, uint32_t> ceTexRemap;
                            auto remappedC = DokSet::ParseAndRemapKtidPairs(
                                baseCPairs, dokSet.ce, &ceTexRemap, &palRemap,
                                palPrivSlotName + ":CE", false, dokSet.dirtyCe, anyCeChg, nullptr);
                            if (anyCeChg) {
                                bool dummyD = false;
                                uint32_t palCharKtid = AllocSlotAssetFk(charRdb, palPrivSlotName, "ktid", "PRV:CKT:" + palPrivSlotName);
                                if (DokSet::EmitPrivateKtidFile(charRdb, nullptr, false, dummyD, filesDir,
                                                                result.externalFileRedirects, palCharKtid, {}, {}, remappedC)) {
                                    uint32_t palCharTbc = dokSet.CloneRecordSafe(dokSet.ce, baseCharTbc, "PRV:CTBC:" + palPrivSlotName);
                                    if (auto* ptbc = dokSet.ce.Find(palCharTbc)) ptbc->SetOrAddU32(KidsIds::P_Tbc_Ktid, 5, palCharKtid);
                                    if (auto* pdm = dokSet.ce.Find(palDmOid)) pdm->SetOrAddU32(KidsIds::P_Mbe_TbcObj, 5, palCharTbc);
                                    dokSet.ce.dirty = true; dokSet.dirtyCe = true;
                                }
                            }
                        }
                    }
                }

                // Clone Material T_Mbe / T_Tbc / .ktid / T_TexCtx (dokSet.mat) remapping P_Tex_G1t via palRemap
                {
                    std::vector<uint32_t> curCsMi, curDefMis, curPairs;
                    if (auto* pcs = dokSet.ce1.Find(palCsOid)) curCsMi = pcs->ReadU32ArrayProp(KidsIds::P_Cs_Mi);
                    if (auto* prs = dokSet.ce1.Find(palRsOid)) {
                        curDefMis = prs->ReadU32ArrayProp(KidsIds::P_Mc_DefaultMis);
                        curPairs  = prs->ReadU32ArrayProp(KidsIds::P_Mc_Mrnh);
                    }
                    std::unordered_set<uint32_t> uniqueMbe;
                    for (uint32_t v : curCsMi) if (v) uniqueMbe.insert(v);
                    for (uint32_t v : curDefMis) if (v) uniqueMbe.insert(v);
                    for (size_t k = 1; k < curPairs.size(); k += 2) if (curPairs[k]) uniqueMbe.insert(curPairs[k]);

                    std::unordered_map<uint32_t, uint32_t> mbeRemap;
                    std::unordered_map<uint32_t, uint32_t> matTexRemap;
                    for (uint32_t origMbe : uniqueMbe) {
                        auto* mbeRec = dokSet.mat.Find(origMbe);
                        if (!mbeRec || !mbeRec->isIdok) continue;
                        uint32_t origTbc = mbeRec->ReadU32Prop(KidsIds::P_Mbe_TbcObj);
                        auto* tbcRec = origTbc ? dokSet.mat.Find(origTbc) : nullptr;
                        if (!tbcRec || !tbcRec->isIdok) continue;
                        uint32_t origKtid = tbcRec->ReadU32Prop(KidsIds::P_Tbc_Ktid);
                        auto basePairs = loadKtidPairsFromRedirectOrVanilla(origKtid, matRdb, "MaterialEditor.rdb");
                        if (basePairs.empty()) continue;

                        bool anyTexChg = false;
                        auto remapped = DokSet::ParseAndRemapKtidPairs(
                            basePairs, dokSet.mat, &matTexRemap, &palRemap,
                            palPrivSlotName + ":MAT", false, dokSet.dirtyMat, anyTexChg, nullptr);
                        if (!anyTexChg) continue;

                        uint32_t palKtidFk = 0;
                        char kseed[256];
                        std::snprintf(kseed, sizeof(kseed), "PRV:CKT:%s:0x%08x", palPrivSlotName.c_str(), origMbe);
                        if (!DokSet::EmitPrivateKtidFile(matRdb, matRnk, hasMatRnk, matRnkDirty, filesDir,
                                                         result.externalFileRedirects, palKtidFk, kseed, {}, remapped)) {
                            continue;
                        }
                        char tseed[256], mseed[256];
                        std::snprintf(tseed, sizeof(tseed), "PRV:CTBC:%s:0x%08x", palPrivSlotName.c_str(), origMbe);
                        uint32_t palTbc = dokSet.CloneRecordSafe(dokSet.mat, origTbc, tseed);
                        if (auto* pt = dokSet.mat.Find(palTbc)) pt->SetOrAddU32(KidsIds::P_Tbc_Ktid, 5, palKtidFk);
                        std::snprintf(mseed, sizeof(mseed), "PRV:CMI:%s:0x%08x", palPrivSlotName.c_str(), origMbe);
                        uint32_t palMbe = dokSet.CloneRecordSafe(dokSet.mat, origMbe, mseed);
                        if (auto* pm = dokSet.mat.Find(palMbe)) pm->SetOrAddU32(KidsIds::P_Mbe_TbcObj, 5, palTbc);
                        dokSet.dirtyMat = true;
                        mbeRemap[origMbe] = palMbe;
                    }
                    if (!mbeRemap.empty()) {
                        for (auto& v : curCsMi) if (mbeRemap.count(v)) v = mbeRemap[v];
                        for (auto& v : curDefMis) if (mbeRemap.count(v)) v = mbeRemap[v];
                        for (size_t k = 1; k < curPairs.size(); k += 2) if (mbeRemap.count(curPairs[k])) curPairs[k] = mbeRemap[curPairs[k]];
                        if (auto* pcs = dokSet.ce1.Find(palCsOid)) pcs->SetU32Array(KidsIds::P_Cs_Mi, curCsMi, 5);
                        if (auto* prs = dokSet.ce1.Find(palRsOid)) {
                            prs->SetU32Array(KidsIds::P_Mc_DefaultMis, curDefMis, 5);
                            prs->SetU32Array(KidsIds::P_Mc_Mrnh, curPairs, 5);
                        }
                        dokSet.ce1.dirty = true; dokSet.dirtyCe1 = true;
                    }
                }

                dokSet.AddScnRootEntry(palPrivSlotHash, palCsOid, palPrivSlotName, baseSlotHash);
                result.privToOrigSlot[palPrivSlotHash] = baseSlotHash;
                return palPrivSlotHash;
            };

            if (modPalG1tRemaps.size() > 1) {
                auto& mcVec = result.modColors[mod.relNorm];
                for (size_t ci = 1; ci < modPalG1tRemaps.size(); ci++) {
                    char palSalt[192];
                    std::snprintf(palSalt, sizeof(palSalt), "%s:C%d", mod.relNorm.c_str(), mcVec[ci].index);
                    mcVec[ci].privSlots[origSlotHash] = cloneColorSlotChain(palSalt, modPalG1tRemaps[ci]);
                }
                char cbuf[256];
                std::snprintf(cbuf, sizeof(cbuf), "[%s] CMASK created %zu color slot variant(s) for '%s'",
                              mod.relFolder.c_str(), modPalG1tRemaps.size(), rs.slotName.c_str());
                outLogs.push_back(cbuf);
            }
            if (hasLiveScratch) {
                auto& liveArr = result.modLiveScratch[mod.relNorm];
                for (int li = 0; li < 2; li++) {
                    char lSalt[192];
                    std::snprintf(lSalt, sizeof(lSalt), "%s:LIVE%d", mod.relNorm.c_str(), li);
                    liveArr[li].privSlots[origSlotHash] = cloneColorSlotChain(lSalt, livePalG1tRemaps[li]);
                }
                outLogs.push_back("[" + mod.relFolder + "] CMASK reserved P1/P2 live scratch slots for '" + rs.slotName + "'");
            }
        }
    }
    return true;
}

inline bool TryBuildOrLoadExtensionCache(const fs::path& gameDir, CacheBuildResult& result) {
    result = {};
    const fs::path redelbeDir = gameDir / "REDELBE";
    const fs::path l2Dir      = redelbeDir / "Layer2";
    const fs::path cacheDir   = redelbeDir / ".cache";
    const fs::path filesDir   = cacheDir / "files";
    const fs::path colorsDir  = cacheDir / "colors";
    const fs::path stateFile  = cacheDir / "cache_state_v1.bin";

    std::error_code ec;
    fs::create_directories(filesDir, ec);
    fs::create_directories(colorsDir, ec);

    // 1. Compute deterministic fingerprint over vanilla RDBs, REDELBE/KIDSSystemResource, and active Layer2 mods
    const bool isDoa6lr = fs::exists(gameDir / "fdata_package" / "root.rdb", ec);
    g_doa6lrMode = isDoa6lr;

    uint64_t fp = 14695981039346656037ULL;
    constexpr uint32_t kExtSchemaMagic = 0x52333045u; // "R30E"
    constexpr uint32_t kExtSchemaVer   = 24u;
    fp = Fnv1a64Update(fp, &kExtSchemaVer, sizeof(kExtSchemaVer));
    uint32_t modeFlag = isDoa6lr ? 1u : 0u;
    fp = Fnv1a64Update(fp, &modeFlag, sizeof(modeFlag));

    std::vector<std::string> rdbNames;
    if (isDoa6lr) {
        rdbNames = { "root.rdb" };
        const char* fpFiles[] = { "fdata_package/root.rdb", "fdata_package/root.rdx" };
        for (const char* rn : fpFiles) {
            fs::path rp = gameDir / rn;
            if (fs::exists(rp, ec)) {
                uint64_t sz = fs::file_size(rp, ec);
                auto mt = fs::last_write_time(rp, ec).time_since_epoch().count();
                fp = Fnv1a64Str(fp, rn);
                fp = Fnv1a64Update(fp, &sz, sizeof(sz));
                fp = Fnv1a64Update(fp, &mt, sizeof(mt));
            }
        }
    } else {
        rdbNames = { "CharacterEditor.rdb", "MaterialEditor.rdb", "KIDSSystemResource.rdb" };
        for (const auto& rn : rdbNames) {
            fs::path rp = gameDir / rn;
            if (fs::exists(rp, ec)) {
                uint64_t sz = fs::file_size(rp, ec);
                auto mt = fs::last_write_time(rp, ec).time_since_epoch().count();
                fp = Fnv1a64Str(fp, rn);
                fp = Fnv1a64Update(fp, &sz, sizeof(sz));
                fp = Fnv1a64Update(fp, &mt, sizeof(mt));
            }
        }
    }

    // Track loose DBs in REDELBE\KIDSSystemResource\ that target the 4 singletons
    struct LooseDbEntry {
        fs::path path;
        std::string lcName;
        uint32_t targetFk;
    };
    std::vector<LooseDbEntry> looseKidsDbs;
    const fs::path kidsModDir = redelbeDir / "KIDSSystemResource";
    if (fs::exists(kidsModDir, ec) && fs::is_directory(kidsModDir, ec)) {
        std::vector<fs::path> items;
        for (const auto& de : fs::directory_iterator(kidsModDir, ec)) {
            if (de.is_regular_file(ec)) items.push_back(de.path());
        }
        std::sort(items.begin(), items.end(), [](const fs::path& a, const fs::path& b) {
            return a.wstring() < b.wstring();
        });
        for (const auto& kp : items) {
            std::string leaf = PathToUtf8(kp.filename());
            uint64_t sz = fs::file_size(kp, ec);
            auto mt = fs::last_write_time(kp, ec).time_since_epoch().count();
            fp = Fnv1a64Str(fp, ToLowerAscii(leaf));
            fp = Fnv1a64Update(fp, &sz, sizeof(sz));
            fp = Fnv1a64Update(fp, &mt, sizeof(mt));

            ResolvedAsset ra;
            if (TryResolveAssetFile(leaf, ra) &&
                (ra.fileKtid == KidsIds::ScnDbFk || ra.fileKtid == KidsIds::CeFk ||
                 ra.fileKtid == KidsIds::Ce1CommonFk || ra.fileKtid == KidsIds::MatEditorFk)) {
                looseKidsDbs.push_back({ kp, ToLowerAscii(leaf), ra.fileKtid });
                result.hiddenKidsLooseNamesLc.insert(ToLowerAscii(leaf));
            }
        }
    }

    std::vector<ActiveLayer2Mod> mods;
    ScanActiveLayer2Mods(l2Dir, mods, fp);

    // 2. Try loading cache_state_v1.bin if fingerprint matches
    {
        std::vector<uint8_t> st;
        if (ReadFileBytes(stateFile, st) && st.size() >= 24) {
            uint32_t mg = ReadU32(st.data());
            uint32_t vr = ReadU32(st.data() + 4);
            uint64_t savedFp = ReadU64(st.data() + 8);
            if (mg == kExtSchemaMagic && vr == kExtSchemaVer && savedFp == fp) {
                size_t pos = 16;
                uint32_t numRdbs = ReadU32(st.data() + pos); pos += 4;
                uint32_t numExts = ReadU32(st.data() + pos); pos += 4;
                bool valid = true;
                auto readStr = [&](std::string& outS) -> bool {
                    if (pos + 2 > st.size()) return false;
                    uint16_t len = ReadU16(st.data() + pos); pos += 2;
                    if (pos + len > st.size()) return false;
                    outS.assign(reinterpret_cast<const char*>(st.data() + pos), len);
                    pos += len;
                    return true;
                };
                auto readU32 = [&](uint32_t& v) -> bool {
                    if (pos + 4 > st.size()) return false;
                    v = ReadU32(st.data() + pos); pos += 4;
                    return true;
                };
                for (uint32_t i = 0; i < numRdbs && valid; i++) {
                    std::string rname, cpath;
                    if (!readStr(rname) || !readStr(cpath)) { valid = false; break; }
                    fs::path p = Utf8ToWide(cpath);
                    if (!fs::exists(p, ec)) { valid = false; break; }
                    result.rdbRedirects[rname] = std::move(p);
                }
                for (uint32_t i = 0; i < numExts && valid; i++) {
                    uint32_t fk = 0; std::string cpath;
                    if (!readU32(fk) || !readStr(cpath)) { valid = false; break; }
                    fs::path p = Utf8ToWide(cpath);
                    if (!fs::exists(p, ec)) { valid = false; break; }
                    result.externalFileRedirects[fk] = std::move(p);
                }
                uint32_t numVirts = 0;
                if (valid && readU32(numVirts)) {
                    for (uint32_t i = 0; i < numVirts && valid; i++) {
                        uint32_t fk = 0, typeId = 0, et = 0, plen = 0;
                        std::string rawPathUtf8;
                        if (!readU32(fk) || !readU32(typeId) || !readU32(et) || !readU32(plen) ||
                            pos + plen > st.size()) { valid = false; break; }
                        std::vector<uint8_t> params(st.data() + pos, st.data() + pos + plen);
                        pos += plen;
                        if (!readStr(rawPathUtf8)) { valid = false; break; }
                        fs::path rp = Utf8ToWide(rawPathUtf8);
                        if (!fs::exists(rp, ec)) { valid = false; break; }
                        VirtualIdrkEntry ve;
                        BuildVirtualIdrkEntry(fk, typeId, et, params, rp, ve);
                        result.virtualIdrkFiles[fk] = std::move(ve);
                    }
                } else valid = false;
                uint32_t numSlotMods = 0;
                if (valid && readU32(numSlotMods)) {
                    for (uint32_t i = 0; i < numSlotMods && valid; i++) {
                        std::string rel; uint32_t nPairs = 0;
                        if (!readStr(rel) || !readU32(nPairs)) { valid = false; break; }
                        auto& mp = result.modPrivateSlots[rel];
                        for (uint32_t j = 0; j < nPairs; j++) {
                            uint32_t oh = 0, ph = 0;
                            if (!readU32(oh) || !readU32(ph)) { valid = false; break; }
                            mp[oh] = ph;
                        }
                    }
                } else valid = false;
                uint32_t numPrivMap = 0;
                if (valid && readU32(numPrivMap)) {
                    for (uint32_t i = 0; i < numPrivMap && valid; i++) {
                        uint32_t ph = 0, base = 0;
                        if (!readU32(ph) || !readU32(base)) { valid = false; break; }
                        result.privToOrigSlot[ph] = base;
                    }
                } else valid = false;
                uint32_t numIsoMods = 0;
                if (valid && readU32(numIsoMods)) {
                    for (uint32_t i = 0; i < numIsoMods && valid; i++) {
                        std::string rel; uint32_t nFks = 0;
                        if (!readStr(rel) || !readU32(nFks)) { valid = false; break; }
                        auto& fset = result.modIsolatedVanillaFks[rel];
                        for (uint32_t j = 0; j < nFks; j++) {
                            uint32_t fk = 0;
                            if (!readU32(fk)) { valid = false; break; }
                            fset.insert(fk);
                        }
                    }
                } else valid = false;
                uint32_t numColMods = 0;
                if (valid && readU32(numColMods)) {
                    for (uint32_t i = 0; i < numColMods && valid; i++) {
                        std::string rel; uint32_t nCols = 0;
                        if (!readStr(rel) || !readU32(nCols)) { valid = false; break; }
                        auto& vec = result.modColors[rel];
                        vec.resize(nCols);
                        for (uint32_t c = 0; c < nCols && valid; c++) {
                            uint32_t idx = 0, sw = 0, nSlots = 0;
                            if (!readU32(idx) || !readStr(vec[c].name) || !readU32(sw) || !readU32(nSlots)) { valid = false; break; }
                            vec[c].index = static_cast<int>(idx);
                            vec[c].swatchRgb = sw;
                            for (uint32_t s = 0; s < nSlots; s++) {
                                uint32_t oh = 0, ph = 0;
                                if (!readU32(oh) || !readU32(ph)) { valid = false; break; }
                                vec[c].privSlots[oh] = ph;
                            }
                            uint32_t nG1ts = 0;
                            if (valid && readU32(nG1ts)) {
                                for (uint32_t g = 0; g < nG1ts && valid; g++) {
                                    std::string leaf; uint32_t fk = 0;
                                    if (!readStr(leaf) || !readU32(fk)) { valid = false; break; }
                                    vec[c].colorG1tFks[leaf] = fk;
                                }
                            } else valid = false;
                        }
                    }
                } else valid = false;
                uint32_t numLiveMods = 0;
                if (valid && readU32(numLiveMods)) {
                    for (uint32_t i = 0; i < numLiveMods && valid; i++) {
                        std::string rel;
                        if (!readStr(rel)) { valid = false; break; }
                        auto& arr = result.modLiveScratch[rel];
                        for (int li = 0; li < 2 && valid; li++) {
                            uint32_t nSlots = 0, nG1ts = 0;
                            if (!readU32(nSlots)) { valid = false; break; }
                            for (uint32_t s = 0; s < nSlots && valid; s++) {
                                uint32_t oh = 0, ph = 0;
                                if (!readU32(oh) || !readU32(ph)) { valid = false; break; }
                                arr[li].privSlots[oh] = ph;
                            }
                            if (!valid || !readU32(nG1ts)) { valid = false; break; }
                            for (uint32_t g = 0; g < nG1ts && valid; g++) {
                                std::string leaf; uint32_t fk = 0;
                                if (!readStr(leaf) || !readU32(fk)) { valid = false; break; }
                                arr[li].colorG1tFks[leaf] = fk;
                            }
                        }
                    }
                } else valid = false;
                if (valid) {
                    result.logs.push_back("Cache hit (up to date).");
                    result.ok = true;
                    result.rebuilt = false;
                    return true;
                }
                result.rdbRedirects.clear();
                result.externalFileRedirects.clear();
                result.virtualIdrkFiles.clear();
                result.modPrivateSlots.clear();
                result.modColors.clear();
                result.modLiveScratch.clear();
                result.privToOrigSlot.clear();
                result.modIsolatedVanillaFks.clear();
            }
        }
    }

    // 3. Rebuild virtual RDBs, .rdb.name, Singletons, and fallback .file payloads
    result.rebuilt = true;
    for (const auto& de : fs::directory_iterator(filesDir, ec)) {
        if (de.is_regular_file(ec)) fs::remove(de.path(), ec);
    }
    for (const auto& de : fs::directory_iterator(colorsDir, ec)) {
        if (de.is_regular_file(ec)) fs::remove(de.path(), ec);
    }
    for (const auto& rn : rdbNames) {
        fs::remove(cacheDir / rn, ec);
    }
    auto loadRdb = [&](const char* rdbFile, RdbDocument& doc) -> bool {
        std::vector<uint8_t> raw;
        if (!ReadFileBytes(gameDir / rdbFile, raw)) return false;
        return doc.Parse(raw);
    };
    RdbDocument rootRdb, charRdb, matRdb, kidsRdb;
    if (isDoa6lr) {
        if (!rootRdb.LoadRdx(gameDir / "fdata_package" / "root.rdx", gameDir / "fdata_package") ||
            !loadRdb("fdata_package/root.rdb", rootRdb)) {
            result.logs.push_back("ERROR: Failed to parse DOA6LR fdata_package/root.rdb / root.rdx.");
            return false;
        }
    } else {
        if (!loadRdb("CharacterEditor.rdb", charRdb) ||
            !loadRdb("MaterialEditor.rdb", matRdb) ||
            !loadRdb("KIDSSystemResource.rdb", kidsRdb)) {
            result.logs.push_back("ERROR: Failed to parse one or more vanilla .rdb files.");
            return false;
        }
    }
    RdbDocument& rdbChar = isDoa6lr ? rootRdb : charRdb;
    RdbDocument& rdbMat  = isDoa6lr ? rootRdb : matRdb;
    RdbDocument& rdbKids = isDoa6lr ? rootRdb : kidsRdb;

    auto loadRnk = [&](const char* rdbName, const RdbDocument& rdb, RnkDocument& rnk,
                       std::vector<uint8_t>& idrkParams, uint32_t& idrkEtype) -> bool {
        if (rdb.nameDbFile == 0) return false;
        std::vector<uint8_t> raw, prefix;
        if (!rdb.ExtractPayload(gameDir, rdbName, rdb.nameDbFile, raw, &prefix)) return false;
        if (prefix.size() >= 0x30) {
            idrkEtype = ReadU32(prefix.data() + 0x20);
            idrkParams.assign(prefix.begin() + 0x30, prefix.end());
        } else {
            idrkEtype = 0;
            idrkParams.assign(8, 0);
        }
        return rnk.Parse(raw);
    };

    RnkDocument rootRnk, charRnk, matRnk, kidsRnk;
    std::vector<uint8_t> rootRnkParam, charRnkParam, matRnkParam, kidsRnkParam;
    uint32_t rootRnkEt = 0, charRnkEt = 0, matRnkEt = 0, kidsRnkEt = 0;
    bool hasRootRnk = false, hasCharRnk = false, hasMatRnk = false, hasKidsRnk = false;
    if (isDoa6lr) {
        hasRootRnk = loadRnk("root.rdb", rootRdb, rootRnk, rootRnkParam, rootRnkEt);
    } else {
        hasCharRnk = loadRnk("CharacterEditor.rdb", charRdb, charRnk, charRnkParam, charRnkEt);
        hasMatRnk  = loadRnk("MaterialEditor.rdb",  matRdb,  matRnk,  matRnkParam,  matRnkEt);
        hasKidsRnk = loadRnk("KIDSSystemResource.rdb", kidsRdb, kidsRnk, kidsRnkParam, kidsRnkEt);
    }

    bool rootRnkDirty = false, charRnkDirty = false, matRnkDirty = false, kidsRnkDirty = false;
    RnkDocument& rnkChar = isDoa6lr ? rootRnk : charRnk;
    RnkDocument& rnkMat  = isDoa6lr ? rootRnk : matRnk;
    RnkDocument& rnkKids = isDoa6lr ? rootRnk : kidsRnk;
    bool hasRnkChar = isDoa6lr ? hasRootRnk : hasCharRnk;
    bool hasRnkMat  = isDoa6lr ? hasRootRnk : hasMatRnk;
    bool hasRnkKids = isDoa6lr ? hasRootRnk : hasKidsRnk;
    bool& dirtyRnkChar = isDoa6lr ? rootRnkDirty : charRnkDirty;
    bool& dirtyRnkMat  = isDoa6lr ? rootRnkDirty : matRnkDirty;
    bool& dirtyRnkKids = isDoa6lr ? rootRnkDirty : kidsRnkDirty;

    std::unordered_map<uint32_t, ModAssetFile> newExtChar, newExtMat, newExtKids;

    // 4. Load 4 DOA6 / DOA6LR singletons (and merge any loose DBs in REDELBE/KIDSSystemResource/)
    DokSet dokSet;
    auto loadSingleton = [&](uint32_t fk, KidsObjDbDocument& dok, std::vector<uint8_t>& idrkParam, uint32_t& et) -> bool {
        std::vector<uint8_t> raw, prefix;
        if (!rdbKids.ExtractPayload(gameDir, isDoa6lr ? "root.rdb" : "KIDSSystemResource.rdb", fk, raw, &prefix)) return false;
        if (prefix.size() >= 0x30) {
            et = ReadU32(prefix.data() + 0x20);
            idrkParam.assign(prefix.begin() + 0x30, prefix.end());
        }
        return dok.Parse(raw);
    };

    bool dokReady =
        loadSingleton(KidsIds::ScnDbFk,     dokSet.scn, dokSet.scnIdrkParam, dokSet.scnEntryType) &&
        loadSingleton(KidsIds::CeFk,        dokSet.ce,  dokSet.ceIdrkParam,  dokSet.ceEntryType) &&
        loadSingleton(KidsIds::Ce1CommonFk, dokSet.ce1, dokSet.ce1IdrkParam, dokSet.ce1EntryType) &&
        loadSingleton(KidsIds::MatEditorFk, dokSet.mat, dokSet.matIdrkParam, dokSet.matEntryType);

    auto registerUnclaimedAssets = [&](const std::vector<ModAssetFile>& list,
                                       RdbDocument& rdb,
                                       RnkDocument* rnk, bool hasRnk, bool& rnkDirty,
                                       std::unordered_map<uint32_t, ModAssetFile>& newExtMap,
                                       const std::unordered_set<uint32_t>* skipFks) {
        for (const auto& maf : list) {
            if (cmask::IsKidsMaskG1tName(maf.leaf)) continue;
            const uint32_t fk = maf.resolved.fileKtid;
            if (fk == 0) continue;
            if (skipFks && skipFks->count(fk)) continue;
            if (rdb.byFileId.count(fk) == 0) {
                rdb.UpsertExternal(fk, maf.resolved.typeKtid, maf.size);
                if (!newExtMap.count(fk)) newExtMap[fk] = maf;
            }
            if (hasRnk && rnk && maf.resolved.isNamed) {
                if (rnk->AddAssetIfMissing(maf.resolved)) rnkDirty = true;
            }
        }
    };

    size_t isolatedModCount = 0;
    if (dokReady) {
        // Merge loose user DBs in REDELBE\KIDSSystemResource\ FIRST (lowest priority base)
        for (const auto& ldb : looseKidsDbs) {
            std::vector<uint8_t> raw;
            if (!ReadFileBytes(ldb.path, raw)) continue;
            std::vector<uint8_t> dokBytes;
            if (raw.size() >= 0x30 && std::memcmp(raw.data(), "IDRK", 4) == 0) {
                uint64_t tot = ReadU64(raw.data() + 8), comp = ReadU64(raw.data() + 0x10), unc = ReadU64(raw.data() + 0x18);
                if (tot <= raw.size() && comp <= tot) {
                    const uint8_t* pay = raw.data() + (tot - comp);
                    if (comp == unc) dokBytes.assign(pay, pay + comp);
                    else DecompressKatanaPayload(pay, static_cast<size_t>(comp), static_cast<size_t>(unc), dokBytes);
                }
            } else {
                dokBytes = std::move(raw);
            }
            KidsObjDbDocument parsed;
            if (!parsed.Parse(dokBytes)) continue;
            if (ldb.targetFk == KidsIds::ScnDbFk)          { dokSet.scn.MergeRecordsFrom(parsed, false); dokSet.dirtyScn = true; }
            else if (ldb.targetFk == KidsIds::CeFk)        { dokSet.ce.MergeRecordsFrom(parsed, false);  dokSet.dirtyCe  = true; }
            else if (ldb.targetFk == KidsIds::Ce1CommonFk) { dokSet.ce1.MergeRecordsFrom(parsed, false); dokSet.dirtyCe1 = true; }
            else if (ldb.targetFk == KidsIds::MatEditorFk) { dokSet.mat.MergeRecordsFrom(parsed, false); dokSet.dirtyMat = true; }
            char lbuf[256];
            std::snprintf(lbuf, sizeof(lbuf), "Merged loose REDELBE/KIDSSystemResource/%s (%zu records)", ldb.lcName.c_str(), parsed.records.size());
            result.logs.push_back(lbuf);
        }

        dokSet.BuildSlotIndex();
        ModIsolateState isoState;

        for (const auto& mod : mods) {
            std::vector<DokPatch> parsedPatches;
            for (const auto& jp : mod.dokPatchFiles) {
                DokPatch patch;
                if (!ParseDokPatchFile(jp, mod.relFolder, patch)) {
                    result.logs.push_back("WARN: Failed parsing " + PathToUtf8(jp));
                    continue;
                }
                parsedPatches.push_back(std::move(patch));
            }

            std::unordered_set<uint32_t> claimedFks;
            bool isolated = IsolateCharacterMod(
                isoState, mod, parsedPatches, gameDir, filesDir, colorsDir,
                rdbChar, rdbMat, rdbKids, &rnkMat, hasRnkMat, dirtyRnkMat,
                dokSet, result, claimedFks, result.logs);

            if (isolated) {
                isolatedModCount++;
            } else {
                for (const auto& patch : parsedPatches) {
                    std::string msg;
                    dokSet.ApplyDokPatch(patch, msg);
                    result.logs.push_back("[" + mod.relFolder + "] " + msg);
                }
            }

            registerUnclaimedAssets(mod.charAssets, rdbChar, &rnkChar, hasRnkChar, dirtyRnkChar, newExtChar, &claimedFks);
            registerUnclaimedAssets(mod.matAssets,  rdbMat,  &rnkMat,  hasRnkMat,  dirtyRnkMat,  newExtMat,  &claimedFks);
            registerUnclaimedAssets(mod.kidsAssets, rdbKids, &rnkKids, hasRnkKids, dirtyRnkKids, newExtKids, nullptr);
        }

        auto emitFallbackFiles = [&](const RdbDocument& rdb, const std::unordered_map<uint32_t, ModAssetFile>& extMap) {
            for (const auto& kv : extMap) {
                uint32_t fk = kv.first;
                if (result.virtualIdrkFiles.count(fk) || result.externalFileRedirects.count(fk)) continue;
                const auto& maf = kv.second;
                std::vector<uint8_t> raw;
                if (!ReadFileBytes(maf.path, raw)) continue;
                auto it = rdb.byFileId.find(fk);
                if (it == rdb.byFileId.end()) continue;
                const auto& ie = rdb.entries[it->second];
                auto wrapped = BuildUncompressedIdrkFile(raw.data(), raw.size(), fk, ie.typeId, ie.entryType, ie.paramBytes);
                char fname[32];
                std::snprintf(fname, sizeof(fname), "0x%08x.file", fk);
                fs::path outPath = filesDir / fname;
                if (WriteFileBytes(outPath, wrapped.data(), wrapped.size())) {
                    result.externalFileRedirects[fk] = outPath;
                }
            }
        };
        emitFallbackFiles(rdbChar, newExtChar);
        emitFallbackFiles(rdbMat,  newExtMat);
        emitFallbackFiles(rdbKids, newExtKids);

        auto writeSingleton = [&](uint32_t fk, KidsObjDbDocument& dok, uint32_t et, const std::vector<uint8_t>& param) {
            std::vector<uint8_t> raw = dok.Serialize();
            auto wrapped = BuildUncompressedIdrkFile(raw.data(), raw.size(), fk, 0x20A6A0BBu, et, param);
            char fname[32];
            std::snprintf(fname, sizeof(fname), "0x%08x.file", fk);
            fs::path outPath = filesDir / fname;
            if (WriteFileBytes(outPath, wrapped.data(), wrapped.size())) {
                rdbKids.MarkEntryExternal(fk, raw.size());
                result.externalFileRedirects[fk] = outPath;
            }
        };

        if (dokSet.dirtyScn) writeSingleton(KidsIds::ScnDbFk,     dokSet.scn, dokSet.scnEntryType, dokSet.scnIdrkParam);
        if (dokSet.dirtyCe)  writeSingleton(KidsIds::CeFk,        dokSet.ce,  dokSet.ceEntryType,  dokSet.ceIdrkParam);
        if (dokSet.dirtyCe1) writeSingleton(KidsIds::Ce1CommonFk, dokSet.ce1, dokSet.ce1EntryType, dokSet.ce1IdrkParam);
        if (dokSet.dirtyMat) writeSingleton(KidsIds::MatEditorFk, dokSet.mat, dokSet.matEntryType, dokSet.matIdrkParam);
    }

    // 5. Write modified .rdb.name files & .rdb files
    auto writeRnkIfDirty = [&](RdbDocument& rdb, const RnkDocument& rnk, bool dirty,
                               uint32_t et, const std::vector<uint8_t>& param) {
        if (!dirty || rdb.nameDbFile == 0) return;
        std::vector<uint8_t> raw = rnk.Serialize();
        auto wrapped = BuildUncompressedIdrkFile(raw.data(), raw.size(), rdb.nameDbFile, 0xBF6B52C7u, et, param);
        char fname[32];
        std::snprintf(fname, sizeof(fname), "0x%08x.file", rdb.nameDbFile);
        fs::path outPath = filesDir / fname;
        if (WriteFileBytes(outPath, wrapped.data(), wrapped.size())) {
            rdb.MarkEntryExternal(rdb.nameDbFile, raw.size());
            result.externalFileRedirects[rdb.nameDbFile] = outPath;
        }
    };
    if (isDoa6lr) {
        writeRnkIfDirty(rootRdb, rootRnk, rootRnkDirty, rootRnkEt, rootRnkParam);
    } else {
        writeRnkIfDirty(charRdb, charRnk, charRnkDirty, charRnkEt, charRnkParam);
        writeRnkIfDirty(matRdb,  matRnk,  matRnkDirty,  matRnkEt,  matRnkParam);
        writeRnkIfDirty(kidsRdb, kidsRnk, kidsRnkDirty, kidsRnkEt, kidsRnkParam);
    }

    auto writeRdbIfDirty = [&](const char* rdbName, const RdbDocument& rdb) {
        if (!rdb.dirty) return;
        std::vector<uint8_t> bytes = rdb.Serialize();
        fs::path outPath = cacheDir / rdbName;
        if (WriteFileBytes(outPath, bytes.data(), bytes.size())) {
            result.rdbRedirects[ToLowerAscii(rdbName)] = outPath;
        }
    };
    if (isDoa6lr) {
        writeRdbIfDirty("root.rdb", rootRdb);
    } else {
        writeRdbIfDirty("CharacterEditor.rdb", charRdb);
        writeRdbIfDirty("MaterialEditor.rdb",  matRdb);
        writeRdbIfDirty("KIDSSystemResource.rdb", kidsRdb);
    }

    // 6. Save cache state manifest so repeat launches skip rebuilding
    {
        std::vector<uint8_t> st(24, 0);
        WriteU32(st.data() + 0, kExtSchemaMagic);
        WriteU32(st.data() + 4, kExtSchemaVer);
        WriteU64(st.data() + 8, fp);
        WriteU32(st.data() + 16, static_cast<uint32_t>(result.rdbRedirects.size()));
        WriteU32(st.data() + 20, static_cast<uint32_t>(result.externalFileRedirects.size()));
        auto appendU32 = [&](uint32_t v) {
            size_t b = st.size();
            st.resize(b + 4);
            WriteU32(st.data() + b, v);
        };
        auto appendStr = [&](const std::string& s) {
            uint16_t len = static_cast<uint16_t>(std::min<size_t>(s.size(), 65535u));
            size_t b = st.size();
            st.resize(b + 2 + len);
            std::memcpy(st.data() + b, &len, 2);
            std::memcpy(st.data() + b + 2, s.data(), len);
        };
        for (const auto& kv : result.rdbRedirects) {
            appendStr(kv.first);
            appendStr(PathToUtf8(kv.second));
        }
        for (const auto& kv : result.externalFileRedirects) {
            appendU32(kv.first);
            appendStr(PathToUtf8(kv.second));
        }
        appendU32(static_cast<uint32_t>(result.virtualIdrkFiles.size()));
        for (const auto& kv : result.virtualIdrkFiles) {
            const auto& ve = kv.second;
            appendU32(ve.fileId);
            appendU32(ve.typeId);
            appendU32(ve.entryType);
            appendU32(static_cast<uint32_t>(ve.paramBytes.size()));
            if (!ve.paramBytes.empty()) {
                size_t b = st.size();
                st.resize(b + ve.paramBytes.size());
                std::memcpy(st.data() + b, ve.paramBytes.data(), ve.paramBytes.size());
            }
            appendStr(PathToUtf8(ve.rawPath));
        }
        appendU32(static_cast<uint32_t>(result.modPrivateSlots.size()));
        for (const auto& kv : result.modPrivateSlots) {
            appendStr(kv.first);
            appendU32(static_cast<uint32_t>(kv.second.size()));
            for (const auto& sp : kv.second) {
                appendU32(sp.first);
                appendU32(sp.second);
            }
        }
        appendU32(static_cast<uint32_t>(result.privToOrigSlot.size()));
        for (const auto& kv : result.privToOrigSlot) {
            appendU32(kv.first);
            appendU32(kv.second);
        }
        appendU32(static_cast<uint32_t>(result.modIsolatedVanillaFks.size()));
        for (const auto& kv : result.modIsolatedVanillaFks) {
            appendStr(kv.first);
            appendU32(static_cast<uint32_t>(kv.second.size()));
            for (uint32_t fk : kv.second) appendU32(fk);
        }
        appendU32(static_cast<uint32_t>(result.modColors.size()));
        for (const auto& kv : result.modColors) {
            appendStr(kv.first);
            appendU32(static_cast<uint32_t>(kv.second.size()));
            for (const auto& mc : kv.second) {
                appendU32(static_cast<uint32_t>(mc.index));
                appendStr(mc.name);
                appendU32(mc.swatchRgb);
                appendU32(static_cast<uint32_t>(mc.privSlots.size()));
                for (const auto& sp : mc.privSlots) {
                    appendU32(sp.first);
                    appendU32(sp.second);
                }
                appendU32(static_cast<uint32_t>(mc.colorG1tFks.size()));
                for (const auto& gp : mc.colorG1tFks) {
                    appendStr(gp.first);
                    appendU32(gp.second);
                }
            }
        }
        appendU32(static_cast<uint32_t>(result.modLiveScratch.size()));
        for (const auto& kv : result.modLiveScratch) {
            appendStr(kv.first);
            for (int li = 0; li < 2; li++) {
                appendU32(static_cast<uint32_t>(kv.second[li].privSlots.size()));
                for (const auto& sp : kv.second[li].privSlots) {
                    appendU32(sp.first);
                    appendU32(sp.second);
                }
                appendU32(static_cast<uint32_t>(kv.second[li].colorG1tFks.size()));
                for (const auto& gp : kv.second[li].colorG1tFks) {
                    appendStr(gp.first);
                    appendU32(gp.second);
                }
            }
        }
        WriteFileBytes(stateFile, st.data(), st.size());
    }

    char sumBuf[256];
    std::snprintf(sumBuf, sizeof(sumBuf),
                  "Cache built: %zu mods (%zu isolated -> %zu privSlots), %zu virtualIdrk, %zu rdb, %zu ext.",
                  mods.size(), isolatedModCount, result.privToOrigSlot.size(),
                  result.virtualIdrkFiles.size(), result.rdbRedirects.size(), result.externalFileRedirects.size());
    result.logs.push_back(sumBuf);
    result.ok = true;
    return true;
}

} // namespace r30ext
