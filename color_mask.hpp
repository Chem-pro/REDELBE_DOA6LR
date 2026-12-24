#pragma once
// REDELBE_DOA6LR ColorMask (_kidsmask.g1t + mod.ini hex) Phase 1 G1T synthesizer.
// Compiled only by mattex_bridge.o (-std=c++20). Zero external runtime dependencies.

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "katana_types.hpp"

#define BCDEC_IMPLEMENTATION
#define BCDEC_STATIC
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "third_party/bcdec.h"
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif
#include "third_party/bc_enc.hpp"

namespace r30ext {
namespace cmask {

namespace fs = std::filesystem;

enum class TexTarget : uint8_t {
    None = 0,
    Alb,      // _kidsalb (0x09 RGBA8 out; alpha preserved verbatim)
    Rfr,      // _kidsrfr (Non-Pk only! 0x09 RGBA8 out; alpha roughness preserved verbatim)
    Emi,      // _kidsemi / _kidsalem (0x09 RGBA8 or 0x03 RGBA16F out; alpha preserved)
    Mm1Arr0,  // _kidsmm1 slice 0 only (0x03 RGBA16F out; slice 1 preserved verbatim)
};

enum class BlendMode : uint8_t {
    Multiply = 0, // base * target (exact for grayscale bases)
    Colorize,     // target * (base_luma / zone_median_luma) (matches exact hex midtone)
    Replace,      // flat target
};

enum class RfrMode : uint8_t {
    MetalOnly = 0, // weight Non-Pk _kidsrfr tint by smoothstep(0.12, 0.35, max(rgb))
    All,           // tint all masked pixels in Non-Pk _kidsrfr.rgb
};

struct ColorValue {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;
    float scale = 1.0f;
    bool isLinear = false;
    bool hasAlpha = false;
    std::string raw;
};

struct ColorRule {
    std::vector<std::string> selectorsLc; // "*" or lowercase short/full material stems
    uint8_t zoneMask = 0;                 // 0=c01(R), 1=c02(Black), 2=c03(G), 3=c04(B)
    TexTarget target = TexTarget::None;
    ColorValue color;
};

struct ColorPreset {
    int index = 0; // 1-based from [Color.K]
    std::string name;
    bool hasSwatchOverride = false;
    uint32_t swatchRgb = 0x808080u;
    bool hasBlendOverride = false;
    BlendMode blend = BlendMode::Multiply;
    bool hasRfrModeOverride = false;
    RfrMode rfrMode = RfrMode::MetalOnly;
    std::vector<ColorRule> rules;
};

struct ColorMaskConfig {
    bool hasSection = false;
    bool alphaLocked = true; // true = standard polarity (A=0 locked, A=1 colorable)
    RfrMode rfrMode = RfrMode::MetalOnly;
    BlendMode blend = BlendMode::Multiply;
    std::vector<ColorPreset> colors;

    bool Active() const { return !colors.empty(); }
};

// ---------- Case / trim helpers ----------
inline std::string TrimView(std::string_view sv) {
    size_t s = 0, e = sv.size();
    while (s < e && (sv[s] == ' ' || sv[s] == '\t' || sv[s] == '\r' || sv[s] == '\n')) s++;
    while (e > s && (sv[e - 1] == ' ' || sv[e - 1] == '\t' || sv[e - 1] == '\r' || sv[e - 1] == '\n')) e--;
    if (e - s >= 2 && sv[s] == '"' && sv[e - 1] == '"') { s++; e--; }
    return std::string(sv.substr(s, e - s));
}

inline std::string LowerCopy(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    return out;
}

inline bool EndsWithI(std::string_view s, std::string_view suf) {
    if (s.size() < suf.size()) return false;
    size_t off = s.size() - suf.size();
    for (size_t i = 0; i < suf.size(); i++) {
        if (std::tolower(static_cast<unsigned char>(s[off + i])) !=
            std::tolower(static_cast<unsigned char>(suf[i]))) return false;
    }
    return true;
}

// ---------- Material filename decomposition ----------
inline bool IsKidsMaskG1tName(std::string_view leaf) {
    return EndsWithI(leaf, "_kidsmask.g1t");
}

// Splits "MPR_Muscle_Character_DGOHAIR001_hair_a01_BLEND_kidsalb.g1t"
// -> matStem = "MPR_Muscle_Character_DGOHAIR001_hair_a01_BLEND", suffixLc = "kidsalb"
inline bool SplitKidsTextureLeaf(std::string_view leaf, std::string& outMatStem, std::string& outSuffixLc) {
    if (!EndsWithI(leaf, ".g1t")) return false;
    std::string_view base = leaf.substr(0, leaf.size() - 4);
    size_t pos = base.rfind("_kids");
    if (pos == std::string_view::npos) pos = base.rfind("_KIDS");
    if (pos == std::string_view::npos) {
        std::string lc = LowerCopy(base);
        pos = lc.rfind("_kids");
        if (pos == std::string_view::npos) return false;
    }
    outMatStem = std::string(base.substr(0, pos));
    outSuffixLc = LowerCopy(base.substr(pos + 1)); // e.g. "kidsalb", "kidsmask", "kidsmm1"
    return !outMatStem.empty() && !outSuffixLc.empty();
}

// Extracts short material name from "MPR_Muscle_Character_<SLOT>_<SHORT>" -> "<SHORT>"
inline std::string ExtractShortMatName(std::string_view matStem) {
    std::string lc = LowerCopy(matStem);
    static const char* kPrefixes[] = {
        "mpr_muscle_character_",
        "mpr_muscle_stage_",
        "character_",
    };
    for (const char* pfx : kPrefixes) {
        size_t plen = std::strlen(pfx);
        if (lc.size() > plen && lc.compare(0, plen, pfx) == 0) {
            size_t us = matStem.find('_', plen);
            if (us != std::string_view::npos && us + 1 < matStem.size()) {
                return std::string(matStem.substr(us + 1));
            }
            return std::string(matStem.substr(plen));
        }
    }
    return std::string(matStem);
}

inline TexTarget TargetFromKidsSuffix(std::string_view suffixLc) {
    if (suffixLc == "kidsalb") return TexTarget::Alb;
    if (suffixLc == "kidsrfr") return TexTarget::Rfr;
    if (suffixLc == "kidsemi" || suffixLc == "kidsalem") return TexTarget::Emi;
    if (suffixLc == "kidsmm1") return TexTarget::Mm1Arr0;
    return TexTarget::None;
}

inline TexTarget TargetFromIniToken(std::string_view tokLc) {
    if (tokLc == "alb" || tokLc == "kidsalb") return TexTarget::Alb;
    if (tokLc == "rfr" || tokLc == "kidsrfr") return TexTarget::Rfr;
    if (tokLc == "emi" || tokLc == "alem" || tokLc == "kidsemi" || tokLc == "kidsalem") return TexTarget::Emi;
    if (tokLc == "mm1" || tokLc == "mm1_arr0" || tokLc == "kidsmm1" || tokLc == "kidsmm1_arr0") return TexTarget::Mm1Arr0;
    return TexTarget::None;
}

inline const char* TargetName(TexTarget t) {
    switch (t) {
        case TexTarget::Alb: return "alb";
        case TexTarget::Rfr: return "rfr";
        case TexTarget::Emi: return "emi";
        case TexTarget::Mm1Arr0: return "mm1_arr0";
        default: return "none";
    }
}

// ---------- Colorspace & half-float math ----------
inline float SrgbToLinear(float c) {
    c = std::clamp(c, 0.0f, 1.0f);
    return (c <= 0.04045f) ? (c / 12.92f) : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

inline float LinearToSrgb(float c) {
    c = std::clamp(c, 0.0f, 1.0f);
    return (c <= 0.0031308f) ? (c * 12.92f) : (1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f);
}

inline float SmoothStep(float e0, float e1, float x) {
    float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

inline float HalfToFloat(uint16_t h) {
    uint32_t s = (static_cast<uint32_t>(h) & 0x8000u) << 16;
    uint32_t e = (h >> 10) & 0x1Fu;
    uint32_t m = h & 0x03FFu;
    uint32_t out = 0;
    if (e == 0) {
        if (m == 0) {
            out = s;
        } else {
            e = 1;
            while ((m & 0x0400u) == 0) { m <<= 1; e--; }
            m &= 0x03FFu;
            out = s | ((e + 127u - 15u) << 23) | (m << 13);
        }
    } else if (e == 31) {
        out = s | 0x7F800000u | (m << 13);
    } else {
        out = s | ((e + 127u - 15u) << 23) | (m << 13);
    }
    float f = 0.0f;
    std::memcpy(&f, &out, 4);
    return f;
}

inline uint16_t FloatToHalf(float f) {
    if (!(f == f)) return 0x7E00u; // NaN
    uint32_t bits = 0;
    std::memcpy(&bits, &f, 4);
    uint32_t s = (bits >> 16) & 0x8000u;
    int32_t e = static_cast<int32_t>((bits >> 23) & 0xFFu) - 127 + 15;
    uint32_t m = bits & 0x007FFFFFu;
    if (e <= 0) {
        if (e < -10) return static_cast<uint16_t>(s);
        m |= 0x00800000u;
        uint32_t shift = static_cast<uint32_t>(14 - e);
        uint32_t hm = (m + (1u << (shift - 1))) >> shift;
        return static_cast<uint16_t>(s | hm);
    }
    if (e >= 31) return static_cast<uint16_t>(s | 0x7C00u);
    uint32_t hm = (m + 0x1000u) >> 13;
    if (hm >= 0x0400u) { hm = 0; e++; if (e >= 31) return static_cast<uint16_t>(s | 0x7C00u); }
    return static_cast<uint16_t>(s | (static_cast<uint32_t>(e) << 10) | hm);
}

// ---------- Hex color parser ----------
inline int HexNibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

inline bool ParseColorExpr(std::string_view rawIn, ColorValue& out) {
    out = {};
    out.raw = TrimView(rawIn);
    std::string_view s = out.raw;
    if (s.empty()) return false;

    // Strip inline trailing comment (; or //)
    size_t semi = s.find(';');
    if (semi != std::string_view::npos) s = s.substr(0, semi);
    std::string t = TrimView(s);
    if (t.empty()) return false;

    // Optional "* scale" HDR multiplier
    size_t star = t.find('*');
    if (star != std::string::npos) {
        std::string scStr = TrimView(std::string_view(t).substr(star + 1));
        char* endp = nullptr;
        float sc = std::strtof(scStr.c_str(), &endp);
        if (endp != scStr.c_str() && std::isfinite(sc) && sc >= 0.0f) {
            out.scale = sc;
        }
        t = TrimView(std::string_view(t).substr(0, star));
    }

    std::string tLc = LowerCopy(t);
    std::string_view hex = t;
    if (tLc.size() > 7 && tLc.compare(0, 7, "linear:") == 0) {
        out.isLinear = true;
        hex = std::string_view(t).substr(7);
    } else if (tLc.size() > 4 && tLc.compare(0, 4, "lin:") == 0) {
        out.isLinear = true;
        hex = std::string_view(t).substr(4);
    } else if (tLc.size() > 5 && tLc.compare(0, 5, "srgb:") == 0) {
        out.isLinear = false;
        hex = std::string_view(t).substr(5);
    }
    std::string hs = TrimView(hex);
    if (!hs.empty() && hs[0] == '#') hs.erase(hs.begin());
    else if (hs.size() > 2 && hs[0] == '0' && (hs[1] == 'x' || hs[1] == 'X')) hs.erase(0, 2);

    if (hs.size() != 6 && hs.size() != 8) return false;
    uint8_t ch[4] = { 0, 0, 0, 255 };
    size_t count = hs.size() / 2;
    for (size_t i = 0; i < count; i++) {
        int hi = HexNibble(hs[i * 2]);
        int lo = HexNibble(hs[i * 2 + 1]);
        if (hi < 0 || lo < 0) return false;
        ch[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    out.r = ch[0] / 255.0f;
    out.g = ch[1] / 255.0f;
    out.b = ch[2] / 255.0f;
    out.a = ch[3] / 255.0f;
    out.hasAlpha = (count == 4);
    return true;
}

inline bool ParseBlendMode(std::string_view val, BlendMode& out) {
    std::string lc = LowerCopy(TrimView(val));
    if (lc == "multiply" || lc == "mul") { out = BlendMode::Multiply; return true; }
    if (lc == "colorize" || lc == "tint" || lc == "luma") { out = BlendMode::Colorize; return true; }
    if (lc == "replace" || lc == "flat" || lc == "solid") { out = BlendMode::Replace; return true; }
    return false;
}

inline bool ParseRfrMode(std::string_view val, RfrMode& out) {
    std::string lc = LowerCopy(TrimView(val));
    if (lc == "metal_only" || lc == "metal" || lc == "auto") { out = RfrMode::MetalOnly; return true; }
    if (lc == "all" || lc == "full") { out = RfrMode::All; return true; }
    return false;
}

// Parse key: "<matSelector>.<c01..c04>.<target>"
// where <matSelector> is "*", "hair_c01", or "(hair_BLEND, hair_a01_BLEND, hair_b01_BLEND)"
inline bool ParseColorRuleKey(std::string_view rawKey, std::vector<std::string>& outSelsLc,
                              uint8_t& outZone, TexTarget& outTarget) {
    outSelsLc.clear();
    std::string key = TrimView(rawKey);
    if (key.empty()) return false;

    std::string_view selPart;
    std::string_view restPart;
    if (key.front() == '(') {
        size_t closeP = key.find(')');
        if (closeP == std::string::npos || closeP + 1 >= key.size() || key[closeP + 1] != '.') return false;
        selPart = std::string_view(key).substr(1, closeP - 1);
        restPart = std::string_view(key).substr(closeP + 2);
    } else {
        size_t dot1 = key.find('.');
        if (dot1 == std::string::npos) return false;
        selPart = std::string_view(key).substr(0, dot1);
        restPart = std::string_view(key).substr(dot1 + 1);
    }

    size_t dot2 = restPart.find('.');
    if (dot2 == std::string_view::npos) return false;
    std::string zoneLc = LowerCopy(TrimView(restPart.substr(0, dot2)));
    std::string tgtLc  = LowerCopy(TrimView(restPart.substr(dot2 + 1)));

    if (zoneLc == "c01" || zoneLc == "c1" || zoneLc == "r") outZone = 0;
    else if (zoneLc == "c02" || zoneLc == "c2" || zoneLc == "k" || zoneLc == "black") outZone = 1;
    else if (zoneLc == "c03" || zoneLc == "c3" || zoneLc == "g") outZone = 2;
    else if (zoneLc == "c04" || zoneLc == "c4" || zoneLc == "b") outZone = 3;
    else return false;

    outTarget = TargetFromIniToken(tgtLc);
    if (outTarget == TexTarget::None) return false;

    // Split selector list on commas
    size_t p = 0;
    while (p <= selPart.size()) {
        size_t comma = selPart.find(',', p);
        if (comma == std::string_view::npos) comma = selPart.size();
        std::string item = LowerCopy(TrimView(selPart.substr(p, comma - p)));
        if (!item.empty()) outSelsLc.push_back(std::move(item));
        if (comma == selPart.size()) break;
        p = comma + 1;
    }
    return !outSelsLc.empty();
}

// Parse [ColorMask] and [Color.K] / [ColorK] from mod.ini
inline ColorMaskConfig ParseColorMaskFromIni(const fs::path& iniPath) {
    ColorMaskConfig cfg;
    std::vector<uint8_t> bytes;
    if (!ReadFileBytes(iniPath, bytes)) return cfg;
    std::string_view txt(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    if (txt.size() >= 3 && static_cast<uint8_t>(txt[0]) == 0xEF &&
        static_cast<uint8_t>(txt[1]) == 0xBB && static_cast<uint8_t>(txt[2]) == 0xBF) {
        txt.remove_prefix(3);
    }

    std::string section;
    int activeColorIdx = -1;
    size_t pos = 0;
    while (pos < txt.size()) {
        size_t eol = txt.find('\n', pos);
        if (eol == std::string_view::npos) eol = txt.size();
        std::string line = TrimView(txt.substr(pos, eol - pos));
        pos = (eol < txt.size()) ? eol + 1 : eol;
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;

        if (line.front() == '[' && line.back() == ']') {
            section = LowerCopy(TrimView(std::string_view(line).substr(1, line.size() - 2)));
            activeColorIdx = -1;
            if (section == "colormask") {
                cfg.hasSection = true;
            } else {
                std::string_view numStr;
                if (section.size() > 6 && section.compare(0, 6, "color.") == 0) {
                    numStr = std::string_view(section).substr(6);
                } else if (section.size() > 5 && section.compare(0, 5, "color") == 0 &&
                           section[5] >= '0' && section[5] <= '9') {
                    numStr = std::string_view(section).substr(5);
                }
                if (!numStr.empty()) {
                    bool allDigits = true;
                    for (char c : numStr) if (c < '0' || c > '9') { allDigits = false; break; }
                    if (allDigits) {
                        int idx = std::atoi(std::string(numStr).c_str());
                        if (idx >= 1 && idx <= 64) {
                            for (size_t i = 0; i < cfg.colors.size(); i++) {
                                if (cfg.colors[i].index == idx) { activeColorIdx = static_cast<int>(i); break; }
                            }
                            if (activeColorIdx < 0) {
                                ColorPreset cp;
                                cp.index = idx;
                                cp.name = "Color " + std::to_string(idx);
                                cfg.colors.push_back(std::move(cp));
                                activeColorIdx = static_cast<int>(cfg.colors.size() - 1);
                            }
                        }
                    }
                }
            }
            continue;
        }

        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string rawKey = TrimView(std::string_view(line).substr(0, eq));
        std::string keyLc  = LowerCopy(rawKey);
        std::string rawVal = TrimView(std::string_view(line).substr(eq + 1));

        if (section == "colormask") {
            // Strip inline comment on option value
            size_t sc = rawVal.find(';');
            if (sc != std::string::npos) rawVal = TrimView(std::string_view(rawVal).substr(0, sc));
            if (keyLc == "alpha_locked") {
                cfg.alphaLocked = (rawVal != "0" && LowerCopy(rawVal) != "false");
            } else if (keyLc == "rfr_mode") {
                ParseRfrMode(rawVal, cfg.rfrMode);
            } else if (keyLc == "blend") {
                ParseBlendMode(rawVal, cfg.blend);
            }
        } else if (activeColorIdx >= 0) {
            auto& cp = cfg.colors[static_cast<size_t>(activeColorIdx)];
            if (keyLc == "name" || keyLc == "label") {
                size_t sc = rawVal.find(';');
                if (sc != std::string::npos) rawVal = TrimView(std::string_view(rawVal).substr(0, sc));
                if (!rawVal.empty()) cp.name = rawVal;
            } else if (keyLc == "swatch") {
                ColorValue sw;
                if (ParseColorExpr(rawVal, sw)) {
                    uint32_t r = static_cast<uint32_t>(std::clamp(std::lround(sw.r * 255.0f), 0l, 255l));
                    uint32_t g = static_cast<uint32_t>(std::clamp(std::lround(sw.g * 255.0f), 0l, 255l));
                    uint32_t b = static_cast<uint32_t>(std::clamp(std::lround(sw.b * 255.0f), 0l, 255l));
                    cp.swatchRgb = (r << 16) | (g << 8) | b;
                    cp.hasSwatchOverride = true;
                }
            } else if (keyLc == "blend") {
                BlendMode bm;
                if (ParseBlendMode(rawVal, bm)) { cp.hasBlendOverride = true; cp.blend = bm; }
            } else if (keyLc == "rfr_mode") {
                RfrMode rm;
                if (ParseRfrMode(rawVal, rm)) { cp.hasRfrModeOverride = true; cp.rfrMode = rm; }
            } else {
                ColorRule rule;
                if (ParseColorRuleKey(rawKey, rule.selectorsLc, rule.zoneMask, rule.target) &&
                    ParseColorExpr(rawVal, rule.color)) {
                    cp.rules.push_back(std::move(rule));
                }
            }
        }
    }

    std::sort(cfg.colors.begin(), cfg.colors.end(), [](const ColorPreset& a, const ColorPreset& b) {
        return a.index < b.index;
    });
    // Drop empty [Color.K] sections that have zero valid rules, and compute fallback swatch RGB
    cfg.colors.erase(
        std::remove_if(cfg.colors.begin(), cfg.colors.end(), [](const ColorPreset& cp) { return cp.rules.empty(); }),
        cfg.colors.end());
    for (auto& cp : cfg.colors) {
        if (!cp.hasSwatchOverride && !cp.rules.empty()) {
            const auto& cv = cp.rules[0].color;
            uint32_t r = static_cast<uint32_t>(std::clamp(std::lround((cv.isLinear ? LinearToSrgb(cv.r) : cv.r) * 255.0f), 0l, 255l));
            uint32_t g = static_cast<uint32_t>(std::clamp(std::lround((cv.isLinear ? LinearToSrgb(cv.g) : cv.g) * 255.0f), 0l, 255l));
            uint32_t b = static_cast<uint32_t>(std::clamp(std::lround((cv.isLinear ? LinearToSrgb(cv.b) : cv.b) * 255.0f), 0l, 255l));
            cp.swatchRgb = (r << 16) | (g << 8) | b;
        }
    }
    return cfg;
}

inline bool RuleMatchesMaterial(const ColorRule& rule, std::string_view matStemLc, std::string_view shortNameLc) {
    for (const auto& sel : rule.selectorsLc) {
        if (sel == "*" || sel == "all") return true;
        if (sel == shortNameLc || sel == matStemLc) return true;
    }
    return false;
}

struct ZoneBindings {
    bool has[4] = { false, false, false, false };
    ColorValue color[4];
    bool Any() const { return has[0] || has[1] || has[2] || has[3]; }
};

inline ZoneBindings CollectZonesForMaterial(const ColorPreset& preset, std::string_view matStem, TexTarget target) {
    ZoneBindings zb;
    std::string fullLc = LowerCopy(matStem);
    std::string shortLc = LowerCopy(ExtractShortMatName(matStem));
    for (const auto& r : preset.rules) {
        if (r.target != target) continue;
        if (!RuleMatchesMaterial(r, fullLc, shortLc)) continue;
        zb.has[r.zoneMask] = true;
        zb.color[r.zoneMask] = r.color;
    }
    return zb;
}

// ---------- G1T Decode / Recolor / Encode ----------
struct DecodedFloatImage {
    uint32_t w = 0;
    uint32_t h = 0;
    std::vector<float> rgba; // w * h * 4 floats
};

inline bool IsPkG1tFormat(uint8_t fmt) {
    return fmt == 0x06 || fmt == 0x10 || fmt == 0x59 || fmt == 0x60;
}

inline bool IsFloatOrHdrG1tFormat(uint8_t fmt) {
    return fmt == 0x02 || fmt == 0x03 || fmt == 0x04 || fmt == 0x0B || fmt == 0x0C || fmt == 0x0D ||
           fmt == 0x5E || fmt == 0x65;
}

inline size_t CalcG1tSliceMipBytes(uint8_t fmt, uint32_t w, uint32_t h) {
    switch (fmt) {
        case 0x04: case 0x0D: return size_t(w) * h * 16;
        case 0x03: case 0x0C: return size_t(w) * h * 8;
        case 0x00: case 0x01: case 0x02: case 0x09: case 0x0A: case 0x0B: return size_t(w) * h * 4;
        case 0x0F: case 0x18: case 0x2A: case 0x72: return size_t(w) * h;
        case 0x06: case 0x10: case 0x59: case 0x60: // BC1
        case 0x5C: case 0x63: // BC4
            return size_t((w + 3) / 4) * ((h + 3) / 4) * 8;
        case 0x07: case 0x11: case 0x5A: case 0x61: // BC2
        case 0x08: case 0x12: case 0x5B: case 0x62: // BC3
        case 0x5D: case 0x64: // BC5
        case 0x5E: case 0x65: // BC6H
        case 0x5F: case 0x66: // BC7
            return size_t((w + 3) / 4) * ((h + 3) / 4) * 16;
        default: return 0;
    }
}

inline bool DecodeG1tSliceMipToFloat(const uint8_t* src, size_t srcBytes, uint8_t fmt,
                                     uint32_t w, uint32_t h, std::vector<float>& outRgba) {
    size_t need = CalcG1tSliceMipBytes(fmt, w, h);
    if (need == 0 || srcBytes < need) return false;
    outRgba.assign(size_t(w) * h * 4, 0.0f);

    if (fmt == 0x00 || fmt == 0x09) { // RGBA8
        for (size_t i = 0; i < size_t(w) * h; i++) {
            outRgba[i * 4 + 0] = src[i * 4 + 0] / 255.0f;
            outRgba[i * 4 + 1] = src[i * 4 + 1] / 255.0f;
            outRgba[i * 4 + 2] = src[i * 4 + 2] / 255.0f;
            outRgba[i * 4 + 3] = src[i * 4 + 3] / 255.0f;
        }
        return true;
    }
    if (fmt == 0x01 || fmt == 0x0A) { // BGRA8
        for (size_t i = 0; i < size_t(w) * h; i++) {
            outRgba[i * 4 + 0] = src[i * 4 + 2] / 255.0f;
            outRgba[i * 4 + 1] = src[i * 4 + 1] / 255.0f;
            outRgba[i * 4 + 2] = src[i * 4 + 0] / 255.0f;
            outRgba[i * 4 + 3] = src[i * 4 + 3] / 255.0f;
        }
        return true;
    }
    if (fmt == 0x02 || fmt == 0x0B) { // R32F
        for (size_t i = 0; i < size_t(w) * h; i++) {
            float v = 0.0f;
            std::memcpy(&v, src + i * 4, 4);
            outRgba[i * 4 + 0] = v;
            outRgba[i * 4 + 1] = v;
            outRgba[i * 4 + 2] = v;
            outRgba[i * 4 + 3] = 1.0f;
        }
        return true;
    }
    if (fmt == 0x03 || fmt == 0x0C) { // RGBA16F
        const uint16_t* hp = reinterpret_cast<const uint16_t*>(src);
        for (size_t i = 0; i < size_t(w) * h * 4; i++) outRgba[i] = HalfToFloat(hp[i]);
        return true;
    }
    if (fmt == 0x04 || fmt == 0x0D) { // RGBA32F
        std::memcpy(outRgba.data(), src, size_t(w) * h * 16);
        return true;
    }
    if (fmt == 0x0F || fmt == 0x18) { // A8
        for (size_t i = 0; i < size_t(w) * h; i++) {
            outRgba[i * 4 + 3] = src[i] / 255.0f;
        }
        return true;
    }
    if (fmt == 0x2A || fmt == 0x72) { // R8
        for (size_t i = 0; i < size_t(w) * h; i++) {
            float v = src[i] / 255.0f;
            outRgba[i * 4 + 0] = v;
            outRgba[i * 4 + 1] = v;
            outRgba[i * 4 + 2] = v;
            outRgba[i * 4 + 3] = 1.0f;
        }
        return true;
    }

    // BC6H HDR (unsigned half-float UF16)
    if (fmt == 0x5E || fmt == 0x65) {
        size_t off = 0;
        for (uint32_t y = 0; y < h; y += 4) {
            for (uint32_t x = 0; x < w; x += 4) {
                alignas(16) float blk[48]{};
                bcdec_bc6h_float(src + off, blk, 12, 0);
                off += 16;
                for (uint32_t by = 0; by < 4 && y + by < h; by++) {
                    for (uint32_t bx = 0; bx < 4 && x + bx < w; bx++) {
                        size_t di = (size_t(y + by) * w + (x + bx)) * 4;
                        size_t si = (size_t(by) * 4 + bx) * 3;
                        outRgba[di + 0] = blk[si + 0];
                        outRgba[di + 1] = blk[si + 1];
                        outRgba[di + 2] = blk[si + 2];
                        outRgba[di + 3] = 1.0f;
                    }
                }
            }
        }
        return true;
    }

    // BC4 (R)
    if (fmt == 0x5C || fmt == 0x63) {
        size_t off = 0;
        for (uint32_t y = 0; y < h; y += 4) {
            for (uint32_t x = 0; x < w; x += 4) {
                alignas(16) uint8_t blk[16]{};
                bcdec_bc4(src + off, blk, 4);
                off += 8;
                for (uint32_t by = 0; by < 4 && y + by < h; by++) {
                    for (uint32_t bx = 0; bx < 4 && x + bx < w; bx++) {
                        float v = blk[by * 4 + bx] / 255.0f;
                        size_t di = (size_t(y + by) * w + (x + bx)) * 4;
                        outRgba[di + 0] = v;
                        outRgba[di + 1] = v;
                        outRgba[di + 2] = v;
                        outRgba[di + 3] = 1.0f;
                    }
                }
            }
        }
        return true;
    }

    // BC1 / BC2 / BC3 / BC7
    size_t bs = (fmt == 0x06 || fmt == 0x10 || fmt == 0x59 || fmt == 0x60) ? 8 : 16;
    size_t off = 0;
    for (uint32_t y = 0; y < h; y += 4) {
        for (uint32_t x = 0; x < w; x += 4) {
            alignas(16) uint8_t blk[64]{};
            if (bs == 8) bcdec_bc1(src + off, blk, 16);
            else if (fmt == 0x07 || fmt == 0x11 || fmt == 0x5A || fmt == 0x61) bcdec_bc2(src + off, blk, 16);
            else if (fmt == 0x08 || fmt == 0x12 || fmt == 0x5B || fmt == 0x62) bcdec_bc3(src + off, blk, 16);
            else if (fmt == 0x5F || fmt == 0x66) bcdec_bc7(src + off, blk, 16);
            else return false;
            off += bs;
            for (uint32_t by = 0; by < 4 && y + by < h; by++) {
                for (uint32_t bx = 0; bx < 4 && x + bx < w; bx++) {
                    size_t di = (size_t(y + by) * w + (x + bx)) * 4;
                    size_t si = (size_t(by) * 4 + bx) * 4;
                    outRgba[di + 0] = blk[si + 0] / 255.0f;
                    outRgba[di + 1] = blk[si + 1] / 255.0f;
                    outRgba[di + 2] = blk[si + 2] / 255.0f;
                    outRgba[di + 3] = blk[si + 3] / 255.0f;
                }
            }
        }
    }
    return true;
}

inline bool DecodeG1tMaskMip0(const fs::path& maskPath, DecodedFloatImage& outMask, std::string& err) {
    std::vector<uint8_t> src;
    if (!ReadFileBytes(maskPath, src)) { err = "read failed"; return false; }
    if (src.size() < 0x28 || ReadU32(src.data()) != 0x47315447u || ReadU32(src.data() + 8) != src.size()) {
        err = "invalid GT1G header";
        return false;
    }
    size_t table = ReadU32(src.data() + 0x0C);
    uint32_t count = ReadU32(src.data() + 0x10);
    if (count == 0 || table < 0x20 || table + 4 > src.size()) { err = "invalid G1T table"; return false; }
    size_t begin = table + ReadU32(src.data() + table);
    size_t end = (count > 1 && table + 8 <= src.size()) ? (table + ReadU32(src.data() + table + 4)) : src.size();
    if (begin + 8 > src.size() || end > src.size() || end < begin + 8) { err = "invalid mask bounds"; return false; }

    uint8_t fmt = src[begin + 1];
    uint32_t w = 1u << (src[begin + 2] & 0x0Fu);
    uint32_t h = 1u << ((src[begin + 2] >> 4) & 0x0Fu);
    size_t data = begin + 8;
    if (src[begin + 7] != 0) {
        if (data + 4 > end) { err = "truncated mask extra header"; return false; }
        uint32_t esz = ReadU32(src.data() + data);
        if (esz < 4 || data + esz > end) { err = "bad mask extra header"; return false; }
        if (esz >= 0x10) w = ReadU32(src.data() + data + 0x0C);
        if (esz >= 0x14) h = ReadU32(src.data() + data + 0x10);
        data += esz;
    }
    if (!w || !h || w > 8192 || h > 8192) { err = "invalid mask dims"; return false; }
    if (!DecodeG1tSliceMipToFloat(src.data() + data, end - data, fmt, w, h, outMask.rgba)) {
        err = "mask decode failed";
        return false;
    }
    outMask.w = w;
    outMask.h = h;
    return true;
}

inline void SampleMaskBilinear(const DecodedFloatImage& mask, float u, float v, float out[4]) {
    if (mask.w == 1 && mask.h == 1) {
        out[0] = mask.rgba[0]; out[1] = mask.rgba[1]; out[2] = mask.rgba[2]; out[3] = mask.rgba[3];
        return;
    }
    float fx = std::clamp(u * mask.w - 0.5f, 0.0f, float(mask.w - 1));
    float fy = std::clamp(v * mask.h - 0.5f, 0.0f, float(mask.h - 1));
    uint32_t x0 = static_cast<uint32_t>(fx), y0 = static_cast<uint32_t>(fy);
    uint32_t x1 = std::min(x0 + 1, mask.w - 1), y1 = std::min(y0 + 1, mask.h - 1);
    float tx = fx - x0, ty = fy - y0;
    const float* p00 = &mask.rgba[(size_t(y0) * mask.w + x0) * 4];
    const float* p10 = &mask.rgba[(size_t(y0) * mask.w + x1) * 4];
    const float* p01 = &mask.rgba[(size_t(y1) * mask.w + x0) * 4];
    const float* p11 = &mask.rgba[(size_t(y1) * mask.w + x1) * 4];
    for (int c = 0; c < 4; c++) {
        float top = p00[c] * (1.0f - tx) + p10[c] * tx;
        float bot = p01[c] * (1.0f - tx) + p11[c] * tx;
        out[c] = top * (1.0f - ty) + bot * ty;
    }
}

inline void ResolveTargetRgb(const ColorValue& cv, bool wantLinear, float outRgb[3]) {
    float rgb[3] = { cv.r, cv.g, cv.b };
    if (wantLinear && !cv.isLinear) {
        for (int c = 0; c < 3; c++) rgb[c] = SrgbToLinear(rgb[c]);
    } else if (!wantLinear && cv.isLinear) {
        for (int c = 0; c < 3; c++) rgb[c] = LinearToSrgb(rgb[c]);
    }
    for (int c = 0; c < 3; c++) outRgb[c] = rgb[c] * cv.scale;
}

inline void ComputeZoneMedianLuma(const std::vector<float>& rgba, uint32_t w, uint32_t h,
                                  const DecodedFloatImage& mask, bool alphaLocked,
                                  bool isAlbedo, float outMedian[4]) {
    std::vector<float> samples[4];
    for (int z = 0; z < 4; z++) samples[z].reserve(1024);
    uint32_t step = std::max(1u, std::min(w, h) / 128u);
    for (uint32_t y = 0; y < h; y += step) {
        float v = (y + 0.5f) / h;
        for (uint32_t x = 0; x < w; x += step) {
            size_t idx = (size_t(y) * w + x) * 4;
            if (isAlbedo && rgba[idx + 3] < 0.08f) continue;
            float m[4];
            SampleMaskBilinear(mask, (x + 0.5f) / w, v, m);
            float paint = alphaLocked ? m[3] : (1.0f - m[3]);
            if (paint < 0.25f) continue;
            float w1 = std::max(0.0f, m[0]), w3 = std::max(0.0f, m[1]), w4 = std::max(0.0f, m[2]);
            float s = w1 + w3 + w4;
            float w2 = 0.0f;
            if (s > 1.0f) { w1 /= s; w3 /= s; w4 /= s; } else { w2 = 1.0f - s; }
            float ws[4] = { w1, w2, w3, w4 };
            int bestZ = 0;
            for (int z = 1; z < 4; z++) if (ws[z] > ws[bestZ]) bestZ = z;
            if (ws[bestZ] < 0.5f) continue;
            float l = 0.2126f * rgba[idx + 0] + 0.7152f * rgba[idx + 1] + 0.0722f * rgba[idx + 2];
            samples[bestZ].push_back(l);
        }
    }
    for (int z = 0; z < 4; z++) {
        if (samples[z].empty()) {
            outMedian[z] = 1.0f;
        } else {
            size_t mid = samples[z].size() / 2;
            std::nth_element(samples[z].begin(), samples[z].begin() + mid, samples[z].end());
            outMedian[z] = std::max(0.05f, samples[z][mid]);
        }
    }
}

inline void ApplyMaskRecolorToSlice(std::vector<float>& rgba, uint32_t w, uint32_t h,
                                    const DecodedFloatImage& mask, const ZoneBindings& zones,
                                    TexTarget target, BlendMode blend, RfrMode rfrMode,
                                    bool alphaLocked, bool wantLinear, const float zoneMedianLuma[4]) {
    float zRgb[4][3]{};
    for (int z = 0; z < 4; z++) {
        if (zones.has[z]) ResolveTargetRgb(zones.color[z], wantLinear, zRgb[z]);
    }
    bool clampToOne = (target != TexTarget::Mm1Arr0 && target != TexTarget::Emi) || !wantLinear;

    for (uint32_t y = 0; y < h; y++) {
        float v = (y + 0.5f) / h;
        for (uint32_t x = 0; x < w; x++) {
            float u = (x + 0.5f) / w;
            float m[4];
            SampleMaskBilinear(mask, u, v, m);
            float paint = std::clamp(alphaLocked ? m[3] : (1.0f - m[3]), 0.0f, 1.0f);
            if (paint <= 0.0001f) continue;

            float w1 = std::max(0.0f, m[0]), w3 = std::max(0.0f, m[1]), w4 = std::max(0.0f, m[2]);
            float s = w1 + w3 + w4;
            float w2 = 0.0f;
            if (s > 1.0f) { w1 /= s; w3 /= s; w4 /= s; } else { w2 = 1.0f - s; }
            float ws[4] = { w1, w2, w3, w4 };

            float activeW = 0.0f;
            float targetRgb[3] = { 0.0f, 0.0f, 0.0f };
            float normMed = 0.0f;
            for (int z = 0; z < 4; z++) {
                if (zones.has[z] && ws[z] > 0.0f) {
                    activeW += ws[z];
                    targetRgb[0] += ws[z] * zRgb[z][0];
                    targetRgb[1] += ws[z] * zRgb[z][1];
                    targetRgb[2] += ws[z] * zRgb[z][2];
                    normMed += ws[z] * zoneMedianLuma[z];
                }
            }
            if (activeW <= 0.0001f) continue;
            for (int c = 0; c < 3; c++) targetRgb[c] /= activeW;
            normMed = std::max(0.05f, normMed / activeW);

            float fac = std::clamp(paint * activeW, 0.0f, 1.0f);
            size_t idx = (size_t(y) * w + x) * 4;
            float br = rgba[idx + 0], bg = rgba[idx + 1], bb = rgba[idx + 2];

            if (target == TexTarget::Rfr && rfrMode == RfrMode::MetalOnly) {
                float maxF0 = std::max({ br, bg, bb });
                fac *= SmoothStep(0.12f, 0.35f, maxF0);
                if (fac <= 0.0001f) continue;
            }

            float nr = br, ng = bg, nb = bb;
            if (blend == BlendMode::Replace) {
                nr = targetRgb[0]; ng = targetRgb[1]; nb = targetRgb[2];
            } else if (blend == BlendMode::Colorize) {
                float luma = 0.2126f * br + 0.7152f * bg + 0.0722f * bb;
                float shade = luma / normMed;
                nr = targetRgb[0] * shade;
                ng = targetRgb[1] * shade;
                nb = targetRgb[2] * shade;
            } else { // Multiply
                nr = br * targetRgb[0];
                ng = bg * targetRgb[1];
                nb = bb * targetRgb[2];
            }

            float outR = br * (1.0f - fac) + nr * fac;
            float outG = bg * (1.0f - fac) + ng * fac;
            float outB = bb * (1.0f - fac) + nb * fac;
            if (clampToOne) {
                outR = std::clamp(outR, 0.0f, 1.0f);
                outG = std::clamp(outG, 0.0f, 1.0f);
                outB = std::clamp(outB, 0.0f, 1.0f);
            } else {
                outR = std::clamp(outR, 0.0f, 65504.0f);
                outG = std::clamp(outG, 0.0f, 65504.0f);
                outB = std::clamp(outB, 0.0f, 65504.0f);
            }
            rgba[idx + 0] = outR;
            rgba[idx + 1] = outG;
            rgba[idx + 2] = outB;
            // Alpha (rgba[idx + 3]) is ALWAYS preserved verbatim!
        }
    }
}

// Synthesize a masked-recolored G1T from baseG1tPath + decoded mask.
// Writes 0x09 (RGBA8_UNORM) for fast live preview, 0x59/0x5F (BC1/BC7) when compressOutput=true,
// or 0x03 (RGBA16F) for HDR/BC6H (_kidsmm1).
// Returns false (with reason in err) if unsupported (e.g. Pk BC1 _kidsrfr).
inline bool SynthesizeMaskedG1t(const fs::path& baseG1tPath, const DecodedFloatImage& mask,
                                const ZoneBindings& zones, TexTarget target,
                                BlendMode blend, RfrMode rfrMode, bool alphaLocked,
                                const fs::path& outG1tPath, uint64_t& outSize, std::string& err,
                                bool compressOutput = false) {
    std::vector<uint8_t> src;
    if (!ReadFileBytes(baseG1tPath, src)) { err = "read base g1t failed"; return false; }
    if (src.size() < 0x28 || ReadU32(src.data()) != 0x47315447u || ReadU32(src.data() + 8) != src.size() ||
        ReadU32(src.data() + 0x14) != 10u) {
        err = "expected PC GT1G with matching size";
        return false;
    }

    size_t table = ReadU32(src.data() + 0x0C);
    uint32_t count = ReadU32(src.data() + 0x10);
    uint32_t unkSz = ReadU32(src.data() + 0x18);
    if (count == 0 || count > 64 || table < 0x20 || table > src.size() ||
        size_t(count) * 4 + unkSz > src.size() - table) {
        err = "invalid G1T table";
        return false;
    }
    size_t headEnd = table + size_t(count) * 4 + unkSz;
    std::vector<uint8_t> out(src.begin(), src.begin() + headEnd);

    for (uint32_t i = 0; i < count; i++) {
        size_t begin = table + ReadU32(src.data() + table + i * 4);
        size_t end = (i + 1 < count) ? (table + ReadU32(src.data() + table + (i + 1) * 4)) : src.size();
        if (begin < headEnd || end > src.size() || end < begin + 8) {
            err = "invalid G1T entry bounds";
            return false;
        }
        uint8_t mips = src[begin] >> 4;
        if (mips == 0) mips = 1;
        uint8_t fmt = src[begin + 1];
        uint32_t w = 1u << (src[begin + 2] & 0x0Fu);
        uint32_t h = 1u << ((src[begin + 2] >> 4) & 0x0Fu);
        uint32_t arraySize = 1;
        size_t data = begin + 8;
        if (src[begin + 7] != 0) {
            if (data + 4 > end) { err = "truncated extra header"; return false; }
            uint32_t esz = ReadU32(src.data() + data);
            if (esz < 4 || data + esz > end) { err = "bad extra header"; return false; }
            if (esz >= 0x0C) arraySize = std::max(1u, static_cast<uint32_t>(src[data + 8] >> 4));
            if (esz >= 0x10) w = ReadU32(src.data() + data + 0x0C);
            if (esz >= 0x14) h = ReadU32(src.data() + data + 0x10);
            data += esz;
        }
        if (!w || !h || w > 8192 || h > 8192) { err = "unsupported dims"; return false; }

        // Safety: Never tint Pk (BC1) _kidsrfr!
        if (target == TexTarget::Rfr && IsPkG1tFormat(fmt)) {
            err = "skipped Pk (BC1) kidsrfr";
            return false;
        }

        size_t expected = 0;
        {
            uint32_t mw = w, mh = h;
            for (uint8_t m = 0; m < mips; m++) {
                size_t sb = CalcG1tSliceMipBytes(fmt, mw, mh);
                if (sb == 0) { err = "unsupported g1t format"; return false; }
                expected += sb * arraySize;
                mw = std::max(1u, mw / 2);
                mh = std::max(1u, mh / 2);
            }
        }
        if (end - data != expected) { err = "unexpected mip/array payload size"; return false; }

        bool useHalfOut = (target == TexTarget::Mm1Arr0) || IsFloatOrHdrG1tFormat(fmt);
        bool wantLinear = useHalfOut || (target == TexTarget::Rfr);
        bool outBc1 = IsPkG1tFormat(fmt);
        bool useBcOut = compressOutput && !useHalfOut;
        uint8_t outFmt = useHalfOut ? 0x03u : (useBcOut ? (outBc1 ? 0x59u : 0x5Fu) : 0x09u);

        // Record new table offset and copy entry header + extra header
        WriteU32(out.data() + table + i * 4, static_cast<uint32_t>(out.size() - table));
        size_t dstHdr = out.size();
        out.insert(out.end(), src.begin() + begin, src.begin() + data);
        out[dstHdr + 1] = outFmt;

        // Compute zone median luma from mip0 slice0 if Colorize mode is active
        float zoneMedian[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
        if (blend == BlendMode::Colorize) {
            std::vector<float> mip0;
            if (DecodeG1tSliceMipToFloat(src.data() + data, end - data, fmt, w, h, mip0)) {
                ComputeZoneMedianLuma(mip0, w, h, mask, alphaLocked, target == TexTarget::Alb, zoneMedian);
            }
        }

        // G1T Texture2DArray stores data mip-major: for mip: for slice:
        uint32_t mw = w, mh = h;
        size_t cur = data;
        for (uint8_t m = 0; m < mips; m++) {
            size_t sliceBytes = CalcG1tSliceMipBytes(fmt, mw, mh);
            for (uint32_t sl = 0; sl < arraySize; sl++) {
                std::vector<float> rgba;
                if (!DecodeG1tSliceMipToFloat(src.data() + cur, sliceBytes, fmt, mw, mh, rgba)) {
                    err = "slice decode failed";
                    return false;
                }
                cur += sliceBytes;

                // Only recolor slice 0 for _kidsmm1_arr0 (preserve slice 1 IOR verbatim!)
                bool shouldRecolor = (target != TexTarget::Mm1Arr0) || (sl == 0);
                if (shouldRecolor) {
                    ApplyMaskRecolorToSlice(rgba, mw, mh, mask, zones, target, blend, rfrMode,
                                            alphaLocked, wantLinear, zoneMedian);
                }

                size_t pixCount = size_t(mw) * mh;
                size_t dstOff = out.size();
                if (useHalfOut) {
                    out.resize(dstOff + pixCount * 8);
                    uint16_t* hp = reinterpret_cast<uint16_t*>(out.data() + dstOff);
                    for (size_t p = 0; p < pixCount * 4; p++) hp[p] = FloatToHalf(rgba[p]);
                } else if (useBcOut) {
                    std::vector<uint8_t> u8(pixCount * 4);
                    for (size_t p = 0; p < pixCount * 4; p++) {
                        u8[p] = static_cast<uint8_t>(std::clamp(std::lround(rgba[p] * 255.0f), 0l, 255l));
                    }
                    size_t bcBytes = CalcG1tSliceMipBytes(outFmt, mw, mh);
                    out.resize(dstOff + bcBytes);
                    if (outBc1) bcenc::EncodeBc1Image(u8.data(), mw, mh, out.data() + dstOff);
                    else bcenc::EncodeBc7Image(u8.data(), mw, mh, out.data() + dstOff);
                } else {
                    out.resize(dstOff + pixCount * 4);
                    uint8_t* bp = out.data() + dstOff;
                    for (size_t p = 0; p < pixCount * 4; p++) {
                        bp[p] = static_cast<uint8_t>(std::clamp(std::lround(rgba[p] * 255.0f), 0l, 255l));
                    }
                }
            }
            mw = std::max(1u, mw / 2);
            mh = std::max(1u, mh / 2);
        }

        if (out.size() > 512ULL * 1024ULL * 1024ULL) { err = "output exceeds 512MB safety cap"; return false; }
    }

    WriteU32(out.data() + 8, static_cast<uint32_t>(out.size()));
    std::error_code ec;
    fs::create_directories(outG1tPath.parent_path(), ec);
    if (!WriteFileBytes(outG1tPath, out.data(), out.size())) {
        err = "write synthesized g1t failed";
        return false;
    }
    outSize = out.size();
    return true;
}

inline uint8_t DetectMaskZones(const DecodedFloatImage& mask, bool alphaLocked) {
    if (mask.w == 0 || mask.h == 0 || mask.rgba.size() < size_t(mask.w) * mask.h * 4) return 0;
    uint8_t bits = 0;
    uint32_t step = std::max(1u, std::min(mask.w, mask.h) / 128u);
    for (uint32_t y = 0; y < mask.h; y += step) {
        for (uint32_t x = 0; x < mask.w; x += step) {
            size_t idx = (size_t(y) * mask.w + x) * 4;
            float paint = alphaLocked ? mask.rgba[idx + 3] : (1.0f - mask.rgba[idx + 3]);
            if (paint < 0.05f) continue;
            float w1 = std::max(0.0f, mask.rgba[idx + 0]);
            float w3 = std::max(0.0f, mask.rgba[idx + 1]);
            float w4 = std::max(0.0f, mask.rgba[idx + 2]);
            float s = w1 + w3 + w4;
            float w2 = (s < 1.0f) ? (1.0f - s) : 0.0f;
            if (w1 >= 0.05f) bits |= (1u << 0);
            if (w2 >= 0.05f) bits |= (1u << 1);
            if (w3 >= 0.05f) bits |= (1u << 2);
            if (w4 >= 0.05f) bits |= (1u << 3);
            if (bits == 0x0Fu) return bits;
        }
    }
    return bits;
}

inline bool CheckG1tIsPkRfr(const fs::path& g1tPath) {
    std::vector<uint8_t> src;
    if (!ReadFileBytes(g1tPath, src) || src.size() < 0x28) return false;
    if (ReadU32(src.data()) != 0x47315447u) return false;
    size_t table = ReadU32(src.data() + 0x0C);
    uint32_t count = ReadU32(src.data() + 0x10);
    if (count == 0 || table < 0x20 || table + 4 > src.size()) return false;
    size_t begin = table + ReadU32(src.data() + table);
    if (begin + 2 > src.size()) return false;
    return IsPkG1tFormat(src[begin + 1]);
}

inline const char* BlendModeName(BlendMode bm) {
    switch (bm) {
        case BlendMode::Colorize: return "colorize";
        case BlendMode::Replace: return "replace";
        default: return "multiply";
    }
}

inline const char* RfrModeName(RfrMode rm) {
    return (rm == RfrMode::All) ? "all" : "metal_only";
}

inline std::string FormatColorExpr(const ColorValue& cv) {
    uint32_t r = static_cast<uint32_t>(std::clamp(std::lround(cv.r * 255.0f), 0l, 255l));
    uint32_t g = static_cast<uint32_t>(std::clamp(std::lround(cv.g * 255.0f), 0l, 255l));
    uint32_t b = static_cast<uint32_t>(std::clamp(std::lround(cv.b * 255.0f), 0l, 255l));
    uint32_t a = static_cast<uint32_t>(std::clamp(std::lround(cv.a * 255.0f), 0l, 255l));
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%s#%02X%02X%02X%02X", cv.isLinear ? "linear:" : "", r, g, b, a);
    std::string s(buf);
    if (std::fabs(cv.scale - 1.0f) > 0.001f) {
        char sc[32];
        std::snprintf(sc, sizeof(sc), " * %.2f", cv.scale);
        s += sc;
    }
    return s;
}

inline bool SaveColorMaskToIni(const fs::path& iniPath, const ColorMaskConfig& cfg, std::string& err) {
    std::string kept;
    std::vector<uint8_t> bytes;
    if (ReadFileBytes(iniPath, bytes)) {
        std::string_view txt(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        bool hasBom = (txt.size() >= 3 && static_cast<uint8_t>(txt[0]) == 0xEF &&
                       static_cast<uint8_t>(txt[1]) == 0xBB && static_cast<uint8_t>(txt[2]) == 0xBF);
        if (hasBom) txt.remove_prefix(3);

        bool skipping = false;
        size_t pos = 0;
        while (pos < txt.size()) {
            size_t eol = txt.find('\n', pos);
            std::string_view rawLine = (eol == std::string_view::npos) ? txt.substr(pos) : txt.substr(pos, eol - pos);
            pos = (eol == std::string_view::npos) ? txt.size() : (eol + 1);
            std::string lineNoCr(rawLine);
            if (!lineNoCr.empty() && lineNoCr.back() == '\r') lineNoCr.pop_back();
            std::string tr = TrimView(lineNoCr);
            if (tr.size() >= 2 && tr.front() == '[' && tr.back() == ']') {
                std::string sec = LowerCopy(TrimView(std::string_view(tr).substr(1, tr.size() - 2)));
                skipping = false;
                if (sec == "colormask") {
                    skipping = true;
                } else {
                    std::string_view numStr;
                    if (sec.size() > 6 && sec.compare(0, 6, "color.") == 0) numStr = std::string_view(sec).substr(6);
                    else if (sec.size() > 5 && sec.compare(0, 5, "color") == 0 && sec[5] >= '0' && sec[5] <= '9') numStr = std::string_view(sec).substr(5);
                    if (!numStr.empty()) {
                        bool allDig = true;
                        for (char c : numStr) if (c < '0' || c > '9') { allDig = false; break; }
                        if (allDig) skipping = true;
                    }
                }
            }
            if (!skipping) {
                kept += lineNoCr;
                kept += "\r\n";
            }
        }
    }

    while (!kept.empty() && (kept.back() == '\n' || kept.back() == '\r' || kept.back() == ' ' || kept.back() == '\t')) {
        kept.pop_back();
    }
    if (!kept.empty()) kept += "\r\n\r\n";

    std::string out = kept;
    out += "[ColorMask]\r\n";
    out += std::string("alpha_locked = ") + (cfg.alphaLocked ? "1" : "0") + "\r\n";
    out += std::string("rfr_mode = ") + RfrModeName(cfg.rfrMode) + "\r\n";
    out += std::string("blend = ") + BlendModeName(cfg.blend) + "\r\n";

    for (const auto& cp : cfg.colors) {
        out += "\r\n[Color." + std::to_string(cp.index) + "]\r\n";
        out += "name = " + cp.name + "\r\n";
        if (cp.hasSwatchOverride) {
            char sw[24];
            std::snprintf(sw, sizeof(sw), "#%06X", cp.swatchRgb & 0xFFFFFFu);
            out += std::string("swatch = ") + sw + "\r\n";
        }
        if (cp.hasBlendOverride) out += std::string("blend = ") + BlendModeName(cp.blend) + "\r\n";
        if (cp.hasRfrModeOverride) out += std::string("rfr_mode = ") + RfrModeName(cp.rfrMode) + "\r\n";

        // Group rules with identical (zone, target, value) so saved mod.ini stays compact.
        struct GroupedRule {
            uint8_t zone;
            TexTarget target;
            std::string expr;
            std::vector<std::string> sels;
        };
        std::vector<GroupedRule> grouped;
        for (const auto& r : cp.rules) {
            std::string expr = FormatColorExpr(r.color);
            bool merged = false;
            for (auto& gr : grouped) {
                if (gr.zone == r.zoneMask && gr.target == r.target && gr.expr == expr) {
                    for (const auto& s : r.selectorsLc) {
                        if (std::find(gr.sels.begin(), gr.sels.end(), s) == gr.sels.end()) gr.sels.push_back(s);
                    }
                    merged = true;
                    break;
                }
            }
            if (!merged) {
                grouped.push_back({ r.zoneMask, r.target, std::move(expr), r.selectorsLc });
            }
        }
        for (const auto& gr : grouped) {
            if (gr.sels.empty()) continue;
            if (gr.sels.size() == 1) {
                out += gr.sels[0];
            } else {
                out += "(";
                for (size_t i = 0; i < gr.sels.size(); i++) {
                    if (i > 0) out += ", ";
                    out += gr.sels[i];
                }
                out += ")";
            }
            char tail[48];
            std::snprintf(tail, sizeof(tail), ".c%02u.%s = ", static_cast<unsigned>(gr.zone + 1), TargetName(gr.target));
            out += tail;
            out += gr.expr;
            out += "\r\n";
        }
    }

    std::error_code ec;
    fs::create_directories(iniPath.parent_path(), ec);
    fs::path tmpPath = iniPath;
    tmpPath += L".tmp";
    if (!WriteFileBytes(tmpPath, reinterpret_cast<const uint8_t*>(out.data()), out.size())) {
        err = "write temp mod.ini failed";
        return false;
    }
    fs::rename(tmpPath, iniPath, ec);
    if (ec) {
        std::error_code ec2;
        fs::remove(iniPath, ec2);
        ec.clear();
        fs::rename(tmpPath, iniPath, ec);
        if (ec) {
            fs::remove(tmpPath, ec2);
            err = "replace mod.ini failed";
            return false;
        }
    }
    return true;
}

} // namespace cmask
} // namespace r30ext
