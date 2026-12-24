#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

#include "../dok_patcher.hpp"
#include "mattex_bridge.h"

namespace fs = std::filesystem;
using namespace r30ext;

namespace {

std::once_flag g_initOnce;
fs::path g_gameDir;
CacheBuildResult g_cache;
bool g_initialized = false;

void WriteExtLog(const std::vector<std::string>& lines) {
    if (g_gameDir.empty()) return;
    fs::path logPath = g_gameDir / "REDELBE" / "redelbe_mattex_log.txt";
    std::string text;
    SYSTEMTIME st{};
    GetLocalTime(&st);
    char hdr[160];
    std::snprintf(hdr, sizeof(hdr),
                  "[%04u-%02u-%02u %02u:%02u:%02u] REDELBE 3.1 Single-DLL Mat/Tex Extension\r\n",
                  st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    text += hdr;
    for (const auto& l : lines) {
        text += "  ";
        text += l;
        text += "\r\n";
    }
    WriteFileBytes(logPath, reinterpret_cast<const uint8_t*>(text.data()), text.size());
}

std::string FileNameLower(const char* pathUtf8) {
    if (!pathUtf8) return {};
    std::string s(pathUtf8);
    size_t pos = s.find_last_of("/\\");
    if (pos != std::string::npos) s = s.substr(pos + 1);
    return ToLowerAscii(s);
}

int CopyUtf8(const std::string& src, char* outBuf, size_t outBufSize) {
    if (!outBuf || outBufSize == 0 || src.size() + 1 > outBufSize) return 0;
    std::memcpy(outBuf, src.data(), src.size());
    outBuf[src.size()] = '\0';
    return 1;
}

std::string NormalizeModRelKey(const char* rawRel) {
    if (!rawRel || !*rawRel) return {};
    int wlen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, rawRel, -1, nullptr, 0);
    UINT cp = CP_UTF8;
    if (wlen <= 0) {
        cp = CP_ACP;
        wlen = MultiByteToWideChar(CP_ACP, 0, rawRel, -1, nullptr, 0);
    }
    if (wlen <= 1) return NormalizeRelPathLc(rawRel);
    std::wstring ws(static_cast<size_t>(wlen - 1), L'\0');
    MultiByteToWideChar(cp, (cp == CP_UTF8) ? MB_ERR_INVALID_CHARS : 0, rawRel, -1, ws.data(), wlen);
    int ulen = WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), nullptr, 0, nullptr, nullptr);
    if (ulen <= 0) return NormalizeRelPathLc(rawRel);
    std::string utf8(static_cast<size_t>(ulen), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), utf8.data(), ulen, nullptr, nullptr);
    return NormalizeRelPathLc(utf8);
}

} // namespace

extern "C" void RedelbeMatTex_Init(const char* gameDirUtf8) {
    std::call_once(g_initOnce, [gameDirUtf8]() {
        if (!gameDirUtf8 || !*gameDirUtf8) return;
        std::string gd(gameDirUtf8);
        while (!gd.empty() && (gd.back() == '/' || gd.back() == '\\')) gd.pop_back();
        g_gameDir = Utf8ToWide(gd);
        g_initialized = TryBuildOrLoadExtensionCache(g_gameDir, g_cache);
        WriteExtLog(g_cache.logs);
    });
}

extern "C" int RedelbeMatTex_GetRdbOverride(const char* rdbPathUtf8, char* outBuf, size_t outBufSize) {
    if (!g_initialized) return 0;
    std::string key = FileNameLower(rdbPathUtf8);
    auto it = g_cache.rdbRedirects.find(key);
    if (it == g_cache.rdbRedirects.end()) return 0;
    return CopyUtf8(PathToUtf8(it->second), outBuf, outBufSize);
}

extern "C" int RedelbeMatTex_ShouldSkipKidsLoose(const char* fileNameUtf8) {
    if (!g_initialized) return 0;
    std::string key = FileNameLower(fileNameUtf8);
    return g_cache.hiddenKidsLooseNamesLc.count(key) ? 1 : 0;
}

extern "C" int RedelbeMatTex_GetExternalFileUtf8(uint32_t fileKtid, char* outBuf, size_t outBufSize) {
    if (!g_initialized) return 0;
    auto it = g_cache.externalFileRedirects.find(fileKtid);
    if (it == g_cache.externalFileRedirects.end()) return 0;
    return CopyUtf8(PathToUtf8(it->second), outBuf, outBufSize);
}

extern "C" int RedelbeMatTex_GetExternalFileW(uint32_t fileKtid, wchar_t* outBuf, size_t outBufCount) {
    if (!g_initialized || !outBuf || outBufCount == 0) return 0;
    auto it = g_cache.externalFileRedirects.find(fileKtid);
    if (it == g_cache.externalFileRedirects.end()) return 0;
    const std::wstring& w = it->second.native();
    if (w.size() + 1 > outBufCount) return 0;
    std::memcpy(outBuf, w.data(), w.size() * sizeof(wchar_t));
    outBuf[w.size()] = L'\0';
    return 1;
}

extern "C" int RedelbeMatTex_GetVirtualIdrkW(uint32_t fileKtid, wchar_t* outRawPathBuf, size_t outRawPathCount,
                                             const uint8_t** outPrefixPtr, size_t* outPrefixLen) {
    if (!g_initialized || !outRawPathBuf || outRawPathCount == 0 || !outPrefixPtr || !outPrefixLen) return 0;
    auto it = g_cache.virtualIdrkFiles.find(fileKtid);
    if (it == g_cache.virtualIdrkFiles.end()) return 0;
    const auto& ve = it->second;
    const std::wstring& w = ve.rawPath.native();
    if (w.size() + 1 > outRawPathCount || ve.idrkPrefix.empty()) return 0;
    std::memcpy(outRawPathBuf, w.data(), w.size() * sizeof(wchar_t));
    outRawPathBuf[w.size()] = L'\0';
    *outPrefixPtr = ve.idrkPrefix.data();
    *outPrefixLen = ve.idrkPrefix.size();
    return 1;
}

extern "C" uint32_t RedelbeMatTex_GetModPrivateSlot(const char* modRel, uint32_t origSlotHash) {
    if (!g_initialized || !modRel || origSlotHash == 0) return 0;
    std::string key = NormalizeModRelKey(modRel);
    auto it = g_cache.modPrivateSlots.find(key);
    if (it == g_cache.modPrivateSlots.end()) return 0;
    auto it2 = it->second.find(origSlotHash);
    return (it2 != it->second.end()) ? it2->second : 0;
}

extern "C" uint32_t RedelbeMatTex_GetPrivateSourceSlot(uint32_t privSlotHash) {
    if (!g_initialized || privSlotHash == 0) return 0;
    auto it = g_cache.privToOrigSlot.find(privSlotHash);
    return (it != g_cache.privToOrigSlot.end()) ? it->second : 0;
}

extern "C" int RedelbeMatTex_IsVanillaFkIsolatedForMod(const char* modRel, uint32_t vanillaFk) {
    if (!g_initialized || !modRel || vanillaFk == 0) return 0;
    std::string key = NormalizeModRelKey(modRel);
    auto it = g_cache.modIsolatedVanillaFks.find(key);
    if (it == g_cache.modIsolatedVanillaFks.end()) return 0;
    return it->second.count(vanillaFk) ? 1 : 0;
}

extern "C" __declspec(dllexport) BOOL WINAPI Redelbe30Ext_BuildCacheForDir(LPCWSTR gameDirW) {
    if (!gameDirW || !*gameDirW) return FALSE;
    fs::path dir(gameDirW);
    CacheBuildResult res;
    bool ok = TryBuildOrLoadExtensionCache(dir, res);
    g_gameDir = dir;
    WriteExtLog(res.logs);
    return ok ? TRUE : FALSE;
}

// ---------- Live in-game ColorMask Editor API ----------
namespace {

struct CeMaterial {
    std::string stem;
    std::string stemLc;
    std::string shortName;
    std::string shortLc;
    fs::path maskPath;
    cmask::DecodedFloatImage mask;
    uint8_t usedZonesBits = 0;
    bool hasTarget[4] = {};
    fs::path targetPath[4];
    std::string targetLeafLc[4];
    bool pkRfrSkipped = false;
};

struct CeScratchStamp {
    int presetIdx = -1;
    uint64_t rev = 0;
};

struct CeLiveMod {
    std::string modRel;
    fs::path modRoot;
    fs::path iniPath;
    cmask::ColorMaskConfig cfg;
    std::vector<CeMaterial> mats;
    std::vector<bool> forceScratch;
    uint64_t rev = 1;
    CeScratchStamp playerStamp[2];
};

std::mutex g_ceMutex;
std::unordered_map<std::string, CeLiveMod> g_liveMods;
bool g_ceOpen = false;
std::string g_ceActiveRel;
std::vector<std::string> g_ceModList;

CeLiveMod* CeActiveLocked() {
    if (!g_ceOpen || g_ceActiveRel.empty()) return nullptr;
    auto it = g_liveMods.find(g_ceActiveRel);
    return (it != g_liveMods.end()) ? &it->second : nullptr;
}

cmask::TexTarget CeTargetFromIdx(int t) {
    switch (t) {
        case 0: return cmask::TexTarget::Alb;
        case 1: return cmask::TexTarget::Rfr;
        case 2: return cmask::TexTarget::Emi;
        case 3: return cmask::TexTarget::Mm1Arr0;
        default: return cmask::TexTarget::None;
    }
}

int CeTargetToIdx(cmask::TexTarget t) {
    switch (t) {
        case cmask::TexTarget::Alb: return 0;
        case cmask::TexTarget::Rfr: return 1;
        case cmask::TexTarget::Emi: return 2;
        case cmask::TexTarget::Mm1Arr0: return 3;
        default: return -1;
    }
}

void CeRefreshModListLocked() {
    g_ceModList.clear();
    for (const auto& kv : g_cache.modColors) {
        if (!kv.second.empty()) g_ceModList.push_back(kv.first);
    }
    for (const auto& kv : g_cache.modLiveScratch) {
        if (std::find(g_ceModList.begin(), g_ceModList.end(), kv.first) == g_ceModList.end())
            g_ceModList.push_back(kv.first);
    }
    std::sort(g_ceModList.begin(), g_ceModList.end());
}

void CeComputeFallbackSwatch(cmask::ColorPreset& cp) {
    if (cp.hasSwatchOverride || cp.rules.empty()) return;
    const auto& cv = cp.rules[0].color;
    uint32_t r = static_cast<uint32_t>(std::clamp(std::lround((cv.isLinear ? cmask::LinearToSrgb(cv.r) : cv.r) * 255.0f), 0l, 255l));
    uint32_t g = static_cast<uint32_t>(std::clamp(std::lround((cv.isLinear ? cmask::LinearToSrgb(cv.g) : cv.g) * 255.0f), 0l, 255l));
    uint32_t b = static_cast<uint32_t>(std::clamp(std::lround((cv.isLinear ? cmask::LinearToSrgb(cv.b) : cv.b) * 255.0f), 0l, 255l));
    cp.swatchRgb = (r << 16) | (g << 8) | b;
}

void CeSyncForceScratchSizeLocked(CeLiveMod& lm) {
    if (lm.forceScratch.size() != lm.cfg.colors.size())
        lm.forceScratch.resize(lm.cfg.colors.size(), false);
}

void CeSetRuleForOneMatLocked(CeLiveMod& lm, cmask::ColorPreset& cp, size_t matIdx, int zone, cmask::TexTarget tgt,
                              bool active, const float rgba[4], float scale, bool isLinear) {
    const auto& m = lm.mats[matIdx];
    for (auto& r : cp.rules) {
        if (r.zoneMask != static_cast<uint8_t>(zone) || r.target != tgt) continue;
        bool hasWild = false;
        for (const auto& s : r.selectorsLc) {
            if (s == "*" || s == "all") { hasWild = true; break; }
        }
        if (hasWild) {
            r.selectorsLc.clear();
            for (const auto& other : lm.mats) {
                if (other.shortLc != m.shortLc) r.selectorsLc.push_back(other.shortLc);
            }
        } else {
            r.selectorsLc.erase(std::remove_if(r.selectorsLc.begin(), r.selectorsLc.end(),
                [&](const std::string& s) { return s == m.shortLc || s == m.stemLc; }), r.selectorsLc.end());
        }
    }
    cp.rules.erase(std::remove_if(cp.rules.begin(), cp.rules.end(),
        [](const cmask::ColorRule& r) { return r.selectorsLc.empty(); }), cp.rules.end());

    if (active) {
        cmask::ColorRule nr;
        nr.selectorsLc.push_back(m.shortLc);
        nr.zoneMask = static_cast<uint8_t>(zone);
        nr.target = tgt;
        nr.color.r = std::clamp(rgba[0], 0.0f, 1.0f);
        nr.color.g = std::clamp(rgba[1], 0.0f, 1.0f);
        nr.color.b = std::clamp(rgba[2], 0.0f, 1.0f);
        nr.color.a = std::clamp(rgba[3], 0.0f, 1.0f);
        nr.color.hasAlpha = true;
        nr.color.scale = std::clamp(scale, 0.0f, 64.0f);
        nr.color.isLinear = isLinear;
        cp.rules.push_back(std::move(nr));
    }
    CeComputeFallbackSwatch(cp);
}

bool CeAtomicReplaceFile(const fs::path& tmpPath, const fs::path& dstPath) {
    if (MoveFileExW(tmpPath.c_str(), dstPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        return true;
    }
    std::error_code ec;
    fs::remove(tmpPath, ec);
    return false;
}

fs::path CeFindFolderOverridePathLocked(const fs::path& modRoot, int presetIdx1Based, const std::string& leafLc) {
    fs::path colRoot = modRoot / "Colors";
    std::error_code ec;
    if (!fs::exists(colRoot, ec) || !fs::is_directory(colRoot, ec)) return {};
    for (const auto& de : fs::directory_iterator(colRoot, ec)) {
        if (!de.is_directory(ec)) continue;
        std::string dn = PathToUtf8(de.path().filename());
        size_t p = 0;
        while (p < dn.size() && dn[p] >= '0' && dn[p] <= '9') p++;
        if (p == 0) continue;
        if (std::atoi(dn.substr(0, p).c_str()) != presetIdx1Based) continue;
        for (const auto& fe : fs::directory_iterator(de.path(), ec)) {
            if (!fe.is_regular_file(ec)) continue;
            if (cmask::LowerCopy(PathToUtf8(fe.path().filename())) == leafLc) return fe.path();
        }
    }
    return {};
}

bool CeHasFolderOverrideLocked(const fs::path& modRoot, int presetIdx1Based, const std::string& leafLc) {
    return !CeFindFolderOverridePathLocked(modRoot, presetIdx1Based, leafLc).empty();
}

std::string CeSanitizeFolderPart(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '\\' || c == '/' || c == ':' || c == '*' || c == '?' ||
            c == '"' || c == '<' || c == '>' || c == '|' || static_cast<unsigned char>(c) < 32) {
            out.push_back('_');
        } else {
            out.push_back(c);
        }
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
    if (out.empty()) out = "Color";
    return out;
}

void CeUpdateZoneBitsLocked(CeLiveMod& lm) {
    for (auto& m : lm.mats) {
        m.usedZonesBits = cmask::DetectMaskZones(m.mask, lm.cfg.alphaLocked);
    }
}

bool CeNeedsScratchLocked(const CeLiveMod& lm, int presetIdx) {
    if (presetIdx < 0 || static_cast<size_t>(presetIdx) >= lm.cfg.colors.size()) return false;
    auto itMc = g_cache.modColors.find(lm.modRel);
    if (itMc == g_cache.modColors.end() || static_cast<size_t>(presetIdx) >= itMc->second.size()) return true;
    if (lm.cfg.colors[static_cast<size_t>(presetIdx)].index != itMc->second[static_cast<size_t>(presetIdx)].index) return true;
    if (static_cast<size_t>(presetIdx) < lm.forceScratch.size() && lm.forceScratch[static_cast<size_t>(presetIdx)]) return true;
    return false;
}

bool CeSynthesizeIntoScratchLocked(CeLiveMod& lm, int presetIdx, int playerIdx,
                                   int& outUpdated, int& outFailed, std::string& outLastErr) {
    outUpdated = 0; outFailed = 0; outLastErr.clear();
    auto itLive = g_cache.modLiveScratch.find(lm.modRel);
    if (itLive == g_cache.modLiveScratch.end()) {
        outLastErr = "no live scratch slot cached";
        return false;
    }
    int pi = (playerIdx == 1) ? 1 : 0;
    const auto& slot = itLive->second[pi];
    if (slot.colorG1tFks.empty() || slot.privSlots.empty()) {
        outLastErr = "live scratch slot empty";
        return false;
    }
    const auto& cp = lm.cfg.colors[static_cast<size_t>(presetIdx)];
    cmask::BlendMode cBlend = cp.hasBlendOverride ? cp.blend : lm.cfg.blend;
    cmask::RfrMode cRfrMode = cp.hasRfrModeOverride ? cp.rfrMode : lm.cfg.rfrMode;
    fs::path colorsDir = g_gameDir / "REDELBE" / ".cache" / "colors";
    std::error_code ec;
    fs::create_directories(colorsDir, ec);

    for (const auto& m : lm.mats) {
        for (int t = 0; t < 4; t++) {
            if (!m.hasTarget[t]) continue;
            if (t == 1 && m.pkRfrSkipped) continue;
            auto itFk = slot.colorG1tFks.find(m.targetLeafLc[t]);
            if (itFk == slot.colorG1tFks.end() || itFk->second == 0) continue;
            char fn[48];
            std::snprintf(fn, sizeof(fn), "0x%08x.g1t", itFk->second);
            fs::path outP = colorsDir / fn;
            fs::path tmpP = outP;
            tmpP += L".tmp";

            fs::path folderOv = CeFindFolderOverridePathLocked(lm.modRoot, cp.index, m.targetLeafLc[t]);
            if (!folderOv.empty()) {
                ec.clear();
                fs::copy_file(folderOv, tmpP, fs::copy_options::overwrite_existing, ec);
                if (!ec && CeAtomicReplaceFile(tmpP, outP)) outUpdated++;
                else { outFailed++; outLastErr = "folder override copy failed"; fs::remove(tmpP, ec); }
                continue;
            }
            cmask::TexTarget tgt = CeTargetFromIdx(t);
            auto zones = cmask::CollectZonesForMaterial(cp, m.stem, tgt);
            if (!zones.Any()) {
                ec.clear();
                fs::copy_file(m.targetPath[t], tmpP, fs::copy_options::overwrite_existing, ec);
                if (!ec && CeAtomicReplaceFile(tmpP, outP)) outUpdated++;
                else { outFailed++; outLastErr = "base copy failed"; fs::remove(tmpP, ec); }
                continue;
            }
            uint64_t outSz = 0;
            std::string serr;
            if (cmask::SynthesizeMaskedG1t(m.targetPath[t], m.mask, zones, tgt, cBlend, cRfrMode,
                                           lm.cfg.alphaLocked, tmpP, outSz, serr) &&
                CeAtomicReplaceFile(tmpP, outP)) {
                outUpdated++;
            } else {
                outFailed++;
                outLastErr = serr.empty() ? "replace failed" : serr;
                fs::remove(tmpP, ec);
            }
        }
    }
    lm.playerStamp[pi].presetIdx = presetIdx;
    lm.playerStamp[pi].rev = lm.rev;
    return outFailed == 0;
}

} // namespace

extern "C" int RedelbeMatTex_GetModColorCount(const char* modRel) {
    if (!g_initialized || !modRel) return 0;
    std::string key = NormalizeModRelKey(modRel);
    {
        std::lock_guard<std::mutex> lk(g_ceMutex);
        auto itLm = g_liveMods.find(key);
        if (itLm != g_liveMods.end() && !itLm->second.cfg.colors.empty())
            return static_cast<int>(itLm->second.cfg.colors.size());
    }
    auto it = g_cache.modColors.find(key);
    return (it != g_cache.modColors.end()) ? static_cast<int>(it->second.size()) : 0;
}

extern "C" int RedelbeMatTex_GetModColorInfo(const char* modRel, int colorIdx, char* outNameBuf, size_t outNameSize, uint32_t* outSwatchRgb) {
    if (!g_initialized || !modRel || colorIdx < 0) return 0;
    std::string key = NormalizeModRelKey(modRel);
    {
        std::lock_guard<std::mutex> lk(g_ceMutex);
        auto itLm = g_liveMods.find(key);
        if (itLm != g_liveMods.end() && static_cast<size_t>(colorIdx) < itLm->second.cfg.colors.size()) {
            const auto& cp = itLm->second.cfg.colors[static_cast<size_t>(colorIdx)];
            if (outSwatchRgb) *outSwatchRgb = cp.swatchRgb;
            if (outNameBuf && outNameSize > 0) return CopyUtf8(cp.name, outNameBuf, outNameSize);
            return 1;
        }
    }
    auto it = g_cache.modColors.find(key);
    if (it == g_cache.modColors.end() || static_cast<size_t>(colorIdx) >= it->second.size()) return 0;
    const auto& mc = it->second[static_cast<size_t>(colorIdx)];
    if (outSwatchRgb) *outSwatchRgb = mc.swatchRgb;
    if (outNameBuf && outNameSize > 0) return CopyUtf8(mc.name, outNameBuf, outNameSize);
    return 1;
}

extern "C" uint32_t RedelbeMatTex_GetModPrivateSlotForColor(const char* modRel, uint32_t origSlotHash, int colorIdx) {
    if (!g_initialized || !modRel || origSlotHash == 0) return 0;
    std::string key = NormalizeModRelKey(modRel);
    if (colorIdx >= 0) {
        auto itC = g_cache.modColors.find(key);
        if (itC != g_cache.modColors.end() && !itC->second.empty()) {
            size_t idx = std::min(static_cast<size_t>(colorIdx), itC->second.size() - 1);
            auto itS = itC->second[idx].privSlots.find(origSlotHash);
            if (itS != itC->second[idx].privSlots.end() && itS->second != 0) return itS->second;
        }
    }
    auto it = g_cache.modPrivateSlots.find(key);
    if (it == g_cache.modPrivateSlots.end()) return 0;
    auto it2 = it->second.find(origSlotHash);
    return (it2 != it->second.end()) ? it2->second : 0;
}

extern "C" uint32_t RedelbeMatTex_GetModPrivateSlotForColorPlayer(const char* modRel, uint32_t origSlotHash, int colorIdx, int playerIdx) {
    if (!g_initialized || !modRel || origSlotHash == 0) return 0;
    std::string key = NormalizeModRelKey(modRel);
    if (colorIdx >= 0) {
        std::lock_guard<std::mutex> lk(g_ceMutex);
        auto itLm = g_liveMods.find(key);
        if (itLm != g_liveMods.end() && static_cast<size_t>(colorIdx) < itLm->second.cfg.colors.size()) {
            auto& lm = itLm->second;
            if (CeNeedsScratchLocked(lm, colorIdx)) {
                auto itLive = g_cache.modLiveScratch.find(key);
                if (itLive != g_cache.modLiveScratch.end()) {
                    int pi = (playerIdx == 1) ? 1 : 0;
                    auto itS = itLive->second[pi].privSlots.find(origSlotHash);
                    if (itS != itLive->second[pi].privSlots.end() && itS->second != 0) {
                        if (lm.playerStamp[pi].presetIdx != colorIdx || lm.playerStamp[pi].rev != lm.rev) {
                            int upd = 0, fld = 0; std::string lerr;
                            CeSynthesizeIntoScratchLocked(lm, colorIdx, pi, upd, fld, lerr);
                        }
                        return itS->second;
                    }
                }
            }
        }
    }
    return RedelbeMatTex_GetModPrivateSlotForColor(modRel, origSlotHash, colorIdx);
}

extern "C" int RedelbeMatTex_CE_GetModCount(void) {
    if (!g_initialized) return 0;
    std::lock_guard<std::mutex> lk(g_ceMutex);
    CeRefreshModListLocked();
    return static_cast<int>(g_ceModList.size());
}

extern "C" int RedelbeMatTex_CE_GetModRel(int idx, char* outBuf, size_t outBufSize) {
    if (!g_initialized || idx < 0) return 0;
    std::lock_guard<std::mutex> lk(g_ceMutex);
    CeRefreshModListLocked();
    if (static_cast<size_t>(idx) >= g_ceModList.size()) return 0;
    return CopyUtf8(g_ceModList[static_cast<size_t>(idx)], outBuf, outBufSize);
}

extern "C" int RedelbeMatTex_CE_OpenMod(const char* modRel, int forceReloadIni, char* outErrBuf, size_t outErrSize) {
    if (!g_initialized || !modRel || !*modRel) {
        CopyUtf8("MatTex extension not initialized.", outErrBuf, outErrSize);
        return 0;
    }
    std::lock_guard<std::mutex> lk(g_ceMutex);
    std::string key = NormalizeModRelKey(modRel);
    if (!forceReloadIni) {
        auto itEx = g_liveMods.find(key);
        if (itEx != g_liveMods.end()) {
            g_ceOpen = true;
            g_ceActiveRel = key;
            if (outErrBuf && outErrSize > 0) outErrBuf[0] = '\0';
            return 1;
        }
    }

    fs::path modRoot = g_gameDir / "REDELBE" / "Layer2" / Utf8ToWide(key);
    std::error_code ec;
    if (!fs::exists(modRoot, ec) || !fs::is_directory(modRoot, ec)) {
        CopyUtf8("Mod folder not found: " + key, outErrBuf, outErrSize);
        return 0;
    }
    fs::path matDir = modRoot / "Material";
    if (!fs::exists(matDir, ec) || !fs::is_directory(matDir, ec)) {
        CopyUtf8("No Material/ folder in mod.", outErrBuf, outErrSize);
        return 0;
    }

    std::vector<fs::path> g1ts;
    for (const auto& de : fs::directory_iterator(matDir, ec)) {
        if (!de.is_regular_file(ec)) continue;
        std::string leaf = PathToUtf8(de.path().filename());
        if (cmask::EndsWithI(leaf, ".g1t")) g1ts.push_back(de.path());
    }
    std::sort(g1ts.begin(), g1ts.end(), [](const fs::path& a, const fs::path& b) {
        return a.filename().wstring() < b.filename().wstring();
    });

    std::unordered_map<std::string, size_t> stemToIdx;
    std::vector<CeMaterial> mats;
    for (const auto& gp : g1ts) {
        std::string leaf = PathToUtf8(gp.filename());
        if (!cmask::IsKidsMaskG1tName(leaf)) continue;
        std::string stem, suf;
        if (!cmask::SplitKidsTextureLeaf(leaf, stem, suf)) continue;
        CeMaterial m;
        m.stem = stem;
        m.stemLc = cmask::LowerCopy(stem);
        m.shortName = cmask::ExtractShortMatName(stem);
        m.shortLc = cmask::LowerCopy(m.shortName);
        m.maskPath = gp;
        std::string derr;
        if (!cmask::DecodeG1tMaskMip0(gp, m.mask, derr)) continue;
        stemToIdx[m.stemLc] = mats.size();
        mats.push_back(std::move(m));
    }
    if (mats.empty()) {
        CopyUtf8("No readable _kidsmask.g1t files found in Material/.", outErrBuf, outErrSize);
        return 0;
    }

    for (const auto& gp : g1ts) {
        std::string leaf = PathToUtf8(gp.filename());
        if (cmask::IsKidsMaskG1tName(leaf)) continue;
        std::string stem, suf;
        if (!cmask::SplitKidsTextureLeaf(leaf, stem, suf)) continue;
        int ti = CeTargetToIdx(cmask::TargetFromKidsSuffix(suf));
        if (ti < 0) continue;
        auto it = stemToIdx.find(cmask::LowerCopy(stem));
        if (it == stemToIdx.end()) continue;
        auto& m = mats[it->second];
        m.hasTarget[ti] = true;
        m.targetPath[ti] = gp;
        m.targetLeafLc[ti] = cmask::LowerCopy(leaf);
        if (ti == 1) m.pkRfrSkipped = cmask::CheckG1tIsPkRfr(gp);
    }

    fs::path iniPath = modRoot / "mod.ini";
    cmask::ColorMaskConfig cfg = cmask::ParseColorMaskFromIni(iniPath);
    if (!cfg.hasSection) cfg.alphaLocked = true;

    CeLiveMod lm;
    lm.modRel = key;
    lm.modRoot = std::move(modRoot);
    lm.iniPath = std::move(iniPath);
    lm.cfg = std::move(cfg);
    lm.mats = std::move(mats);
    lm.forceScratch.assign(lm.cfg.colors.size(), false);
    lm.rev = forceReloadIni ? (g_liveMods.count(key) ? g_liveMods[key].rev + 1 : 1) : 1;
    CeUpdateZoneBitsLocked(lm);
    g_liveMods[key] = std::move(lm);
    g_ceOpen = true;
    g_ceActiveRel = key;
    if (outErrBuf && outErrSize > 0) outErrBuf[0] = '\0';
    return 1;
}

extern "C" void RedelbeMatTex_CE_Close(void) {
    std::lock_guard<std::mutex> lk(g_ceMutex);
    g_ceOpen = false;
    g_ceActiveRel.clear();
}

extern "C" int RedelbeMatTex_CE_HasLiveScratch(void) {
    std::lock_guard<std::mutex> lk(g_ceMutex);
    CeLiveMod* lm = CeActiveLocked();
    if (!lm) return 0;
    auto it = g_cache.modLiveScratch.find(lm->modRel);
    return (it != g_cache.modLiveScratch.end() && !it->second[0].privSlots.empty()) ? 1 : 0;
}

extern "C" int RedelbeMatTex_CE_GetMeta(int* outAlphaLocked, int* outBlend, int* outRfrMode,
                                        int* outPresetCount, int* outCachedPresetCount, int* outMatCount,
                                        char* outIniPathBuf, size_t outIniPathSize) {
    std::lock_guard<std::mutex> lk(g_ceMutex);
    CeLiveMod* lm = CeActiveLocked();
    if (!lm) return 0;
    if (outAlphaLocked) *outAlphaLocked = lm->cfg.alphaLocked ? 1 : 0;
    if (outBlend) *outBlend = static_cast<int>(lm->cfg.blend);
    if (outRfrMode) *outRfrMode = static_cast<int>(lm->cfg.rfrMode);
    if (outPresetCount) *outPresetCount = static_cast<int>(lm->cfg.colors.size());
    if (outCachedPresetCount) {
        auto it = g_cache.modColors.find(lm->modRel);
        *outCachedPresetCount = (it != g_cache.modColors.end()) ? static_cast<int>(it->second.size()) : 0;
    }
    if (outMatCount) *outMatCount = static_cast<int>(lm->mats.size());
    if (outIniPathBuf && outIniPathSize > 0) CopyUtf8(PathToUtf8(lm->iniPath), outIniPathBuf, outIniPathSize);
    return 1;
}

extern "C" int RedelbeMatTex_CE_SetMeta(int alphaLocked, int blend, int rfrMode) {
    std::lock_guard<std::mutex> lk(g_ceMutex);
    CeLiveMod* lm = CeActiveLocked();
    if (!lm) return 0;
    bool newAlpha = (alphaLocked != 0);
    if (newAlpha != lm->cfg.alphaLocked) {
        lm->cfg.alphaLocked = newAlpha;
        CeUpdateZoneBitsLocked(*lm);
    }
    lm->cfg.blend = static_cast<cmask::BlendMode>(std::clamp(blend, 0, 2));
    lm->cfg.rfrMode = static_cast<cmask::RfrMode>(std::clamp(rfrMode, 0, 1));
    lm->rev++;
    return 1;
}

extern "C" int RedelbeMatTex_CE_GetMaterial(int matIdx, char* outShortBuf, size_t outShortSize,
                                            uint32_t* outMaskW, uint32_t* outMaskH,
                                            uint32_t* outUsedZonesBits, uint32_t* outTargetBits,
                                            int* outPkRfrSkipped) {
    std::lock_guard<std::mutex> lk(g_ceMutex);
    CeLiveMod* lm = CeActiveLocked();
    if (!lm || matIdx < 0 || static_cast<size_t>(matIdx) >= lm->mats.size()) return 0;
    const auto& m = lm->mats[static_cast<size_t>(matIdx)];
    if (outShortBuf && outShortSize > 0) CopyUtf8(m.shortName, outShortBuf, outShortSize);
    if (outMaskW) *outMaskW = m.mask.w;
    if (outMaskH) *outMaskH = m.mask.h;
    if (outUsedZonesBits) *outUsedZonesBits = m.usedZonesBits;
    if (outTargetBits) {
        uint32_t tb = 0;
        for (int t = 0; t < 4; t++) if (m.hasTarget[t]) tb |= (1u << t);
        *outTargetBits = tb;
    }
    if (outPkRfrSkipped) *outPkRfrSkipped = m.pkRfrSkipped ? 1 : 0;
    return 1;
}

extern "C" int RedelbeMatTex_CE_GetPreset(int presetIdx, int* outIniIndex, char* outNameBuf, size_t outNameSize,
                                          int* outBlendOv, int* outRfrOv, int* outHasSwatch, uint32_t* outSwatchRgb,
                                          int* outIsCached) {
    std::lock_guard<std::mutex> lk(g_ceMutex);
    CeLiveMod* lm = CeActiveLocked();
    if (!lm || presetIdx < 0 || static_cast<size_t>(presetIdx) >= lm->cfg.colors.size()) return 0;
    const auto& cp = lm->cfg.colors[static_cast<size_t>(presetIdx)];
    if (outIniIndex) *outIniIndex = cp.index;
    if (outNameBuf && outNameSize > 0) CopyUtf8(cp.name, outNameBuf, outNameSize);
    if (outBlendOv) *outBlendOv = cp.hasBlendOverride ? static_cast<int>(cp.blend) : -1;
    if (outRfrOv) *outRfrOv = cp.hasRfrModeOverride ? static_cast<int>(cp.rfrMode) : -1;
    if (outHasSwatch) *outHasSwatch = cp.hasSwatchOverride ? 1 : 0;
    if (outSwatchRgb) *outSwatchRgb = cp.swatchRgb;
    if (outIsCached) *outIsCached = CeNeedsScratchLocked(*lm, presetIdx) ? 0 : 1;
    return 1;
}

extern "C" int RedelbeMatTex_CE_SetPreset(int presetIdx, const char* name, int blendOv, int rfrOv,
                                          int hasSwatch, uint32_t swatchRgb) {
    std::lock_guard<std::mutex> lk(g_ceMutex);
    CeLiveMod* lm = CeActiveLocked();
    if (!lm || presetIdx < 0 || static_cast<size_t>(presetIdx) >= lm->cfg.colors.size()) return 0;
    auto& cp = lm->cfg.colors[static_cast<size_t>(presetIdx)];
    if (name && *name) cp.name = name;
    if (blendOv < 0) cp.hasBlendOverride = false;
    else { cp.hasBlendOverride = true; cp.blend = static_cast<cmask::BlendMode>(std::clamp(blendOv, 0, 2)); }
    if (rfrOv < 0) cp.hasRfrModeOverride = false;
    else { cp.hasRfrModeOverride = true; cp.rfrMode = static_cast<cmask::RfrMode>(std::clamp(rfrOv, 0, 1)); }
    cp.hasSwatchOverride = (hasSwatch != 0);
    if (cp.hasSwatchOverride) cp.swatchRgb = swatchRgb & 0xFFFFFFu;
    else CeComputeFallbackSwatch(cp);
    lm->rev++;
    return 1;
}

extern "C" int RedelbeMatTex_CE_GetRule(int presetIdx, int matIdx, int zone, int target,
                                        float outRgba[4], float* outScale, int* outIsLinear,
                                        int* outActive, int* outCachedOnDisk) {
    std::lock_guard<std::mutex> lk(g_ceMutex);
    CeLiveMod* lm = CeActiveLocked();
    if (!lm || presetIdx < 0 || static_cast<size_t>(presetIdx) >= lm->cfg.colors.size() ||
        matIdx < 0 || static_cast<size_t>(matIdx) >= lm->mats.size() || zone < 0 || zone >= 4) return 0;
    cmask::TexTarget tgt = CeTargetFromIdx(target);
    if (tgt == cmask::TexTarget::None) return 0;
    const auto& cp = lm->cfg.colors[static_cast<size_t>(presetIdx)];
    const auto& m = lm->mats[static_cast<size_t>(matIdx)];
    auto zb = cmask::CollectZonesForMaterial(cp, m.stem, tgt);
    bool active = zb.has[zone];
    if (outActive) *outActive = active ? 1 : 0;
    if (active) {
        const auto& cv = zb.color[zone];
        if (outRgba) { outRgba[0] = cv.r; outRgba[1] = cv.g; outRgba[2] = cv.b; outRgba[3] = cv.a; }
        if (outScale) *outScale = cv.scale;
        if (outIsLinear) *outIsLinear = cv.isLinear ? 1 : 0;
    } else {
        if (outRgba) { outRgba[0] = 1.0f; outRgba[1] = 1.0f; outRgba[2] = 1.0f; outRgba[3] = 1.0f; }
        if (outScale) *outScale = 1.0f;
        if (outIsLinear) *outIsLinear = 0;
    }
    if (outCachedOnDisk) {
        int cached = 0;
        if (!CeNeedsScratchLocked(*lm, presetIdx)) {
            auto it = g_cache.modColors.find(lm->modRel);
            if (it != g_cache.modColors.end() && static_cast<size_t>(presetIdx) < it->second.size() && m.hasTarget[target]) {
                if (it->second[static_cast<size_t>(presetIdx)].colorG1tFks.count(m.targetLeafLc[target])) cached = 1;
            }
        }
        *outCachedOnDisk = cached;
    }
    return 1;
}

extern "C" int RedelbeMatTex_CE_SetRule(int presetIdx, int matIdx, int zone, int target,
                                        int active, const float rgba[4], float scale, int isLinear) {
    std::lock_guard<std::mutex> lk(g_ceMutex);
    CeLiveMod* lm = CeActiveLocked();
    if (!lm || presetIdx < 0 || static_cast<size_t>(presetIdx) >= lm->cfg.colors.size() ||
        matIdx < 0 || static_cast<size_t>(matIdx) >= lm->mats.size() || zone < 0 || zone >= 4 || !rgba) return 0;
    cmask::TexTarget tgt = CeTargetFromIdx(target);
    if (tgt == cmask::TexTarget::None) return 0;
    CeSetRuleForOneMatLocked(*lm, lm->cfg.colors[static_cast<size_t>(presetIdx)], static_cast<size_t>(matIdx),
                             zone, tgt, active != 0, rgba, scale, isLinear != 0);
    lm->rev++;
    return 1;
}

extern "C" int RedelbeMatTex_CE_SetRuleAllMats(int presetIdx, int zone, int target,
                                               int active, const float rgba[4], float scale, int isLinear) {
    std::lock_guard<std::mutex> lk(g_ceMutex);
    CeLiveMod* lm = CeActiveLocked();
    if (!lm || presetIdx < 0 || static_cast<size_t>(presetIdx) >= lm->cfg.colors.size() ||
        zone < 0 || zone >= 4 || !rgba) return 0;
    cmask::TexTarget tgt = CeTargetFromIdx(target);
    if (tgt == cmask::TexTarget::None) return 0;
    for (size_t mi = 0; mi < lm->mats.size(); mi++) {
        if (!lm->mats[mi].hasTarget[target]) continue;
        if (target == 1 && lm->mats[mi].pkRfrSkipped) continue;
        CeSetRuleForOneMatLocked(*lm, lm->cfg.colors[static_cast<size_t>(presetIdx)], mi,
                                 zone, tgt, active != 0, rgba, scale, isLinear != 0);
    }
    lm->rev++;
    return 1;
}

extern "C" int RedelbeMatTex_CE_AddPreset(int copyFromIdx) {
    std::lock_guard<std::mutex> lk(g_ceMutex);
    CeLiveMod* lm = CeActiveLocked();
    if (!lm || lm->cfg.colors.size() >= 64) return -1;
    int nextIdx = 1;
    for (const auto& cp : lm->cfg.colors) if (cp.index >= nextIdx) nextIdx = cp.index + 1;
    cmask::ColorPreset np;
    if (copyFromIdx >= 0 && static_cast<size_t>(copyFromIdx) < lm->cfg.colors.size()) {
        np = lm->cfg.colors[static_cast<size_t>(copyFromIdx)];
        np.name += " Copy";
    } else {
        np.name = "Color " + std::to_string(nextIdx);
    }
    np.index = nextIdx;
    lm->cfg.colors.push_back(std::move(np));
    lm->forceScratch.push_back(true);
    lm->rev++;
    return static_cast<int>(lm->cfg.colors.size()) - 1;
}

extern "C" int RedelbeMatTex_CE_DeletePreset(int presetIdx) {
    std::lock_guard<std::mutex> lk(g_ceMutex);
    CeLiveMod* lm = CeActiveLocked();
    if (!lm || lm->cfg.colors.size() <= 1 ||
        presetIdx < 0 || static_cast<size_t>(presetIdx) >= lm->cfg.colors.size()) return 0;
    lm->cfg.colors.erase(lm->cfg.colors.begin() + presetIdx);
    CeSyncForceScratchSizeLocked(*lm);
    lm->forceScratch.erase(lm->forceScratch.begin() + presetIdx);
    lm->playerStamp[0] = {};
    lm->playerStamp[1] = {};
    lm->rev++;
    return 1;
}

extern "C" int RedelbeMatTex_CE_ApplyLive(int presetIdx, int playerIdx, char* outStatusBuf, size_t outStatusSize) {
    std::lock_guard<std::mutex> lk(g_ceMutex);
    CeLiveMod* lm = CeActiveLocked();
    if (!lm || presetIdx < 0 || static_cast<size_t>(presetIdx) >= lm->cfg.colors.size()) {
        CopyUtf8("No preset selected.", outStatusBuf, outStatusSize);
        return 0;
    }
    uint64_t t0 = GetTickCount64();
    int pi = (playerIdx == 1) ? 1 : 0;
    const auto& cp = lm->cfg.colors[static_cast<size_t>(presetIdx)];
    bool hasScratch = (g_cache.modLiveScratch.count(lm->modRel) &&
                       !g_cache.modLiveScratch[lm->modRel][pi].privSlots.empty());
    bool useScratch = CeNeedsScratchLocked(*lm, presetIdx);

    if (!useScratch) {
        auto itMc = g_cache.modColors.find(lm->modRel);
        auto& mc = itMc->second[static_cast<size_t>(presetIdx)];
        bool needsNewRule = false;
        for (const auto& m : lm->mats) {
            for (int t = 0; t < 4; t++) {
                if (!m.hasTarget[t] || (t == 1 && m.pkRfrSkipped)) continue;
                auto zones = cmask::CollectZonesForMaterial(cp, m.stem, CeTargetFromIdx(t));
                if (zones.Any() && !mc.colorG1tFks.count(m.targetLeafLc[t]) &&
                    !CeHasFolderOverrideLocked(lm->modRoot, cp.index, m.targetLeafLc[t])) {
                    needsNewRule = true;
                    break;
                }
            }
            if (needsNewRule) break;
        }
        if (needsNewRule && hasScratch) {
            CeSyncForceScratchSizeLocked(*lm);
            lm->forceScratch[static_cast<size_t>(presetIdx)] = true;
            useScratch = true;
        }
    }

    if (useScratch) {
        int updated = 0, failed = 0;
        std::string lastErr;
        bool ok = CeSynthesizeIntoScratchLocked(*lm, presetIdx, pi, updated, failed, lastErr);
        uint64_t dt = GetTickCount64() - t0;
        char msg[256];
        if (!ok) {
            std::snprintf(msg, sizeof(msg), "Scratch apply: %d updated, %d failed (%s) in %llums.",
                          updated, failed, lastErr.c_str(), static_cast<unsigned long long>(dt));
        } else {
            std::snprintf(msg, sizeof(msg), "Applied %d tex live to P%d scratch slot in %llums.",
                          updated, pi + 1, static_cast<unsigned long long>(dt));
        }
        CopyUtf8(msg, outStatusBuf, outStatusSize);
        return ok ? 1 : 0;
    }

    auto itMc = g_cache.modColors.find(lm->modRel);
    auto& mc = itMc->second[static_cast<size_t>(presetIdx)];
    mc.name = cp.name;
    mc.swatchRgb = cp.swatchRgb;

    cmask::BlendMode cBlend = cp.hasBlendOverride ? cp.blend : lm->cfg.blend;
    cmask::RfrMode cRfrMode = cp.hasRfrModeOverride ? cp.rfrMode : lm->cfg.rfrMode;
    fs::path colorsDir = g_gameDir / "REDELBE" / ".cache" / "colors";
    std::error_code ec;
    fs::create_directories(colorsDir, ec);

    int updated = 0, pendingRestart = 0, manualKept = 0, failed = 0;
    std::string lastErr;
    for (const auto& m : lm->mats) {
        for (int t = 0; t < 4; t++) {
            if (!m.hasTarget[t]) continue;
            if (t == 1 && m.pkRfrSkipped) continue;
            cmask::TexTarget tgt = CeTargetFromIdx(t);
            auto zones = cmask::CollectZonesForMaterial(cp, m.stem, tgt);
            auto itFk = mc.colorG1tFks.find(m.targetLeafLc[t]);
            if (itFk == mc.colorG1tFks.end() || itFk->second == 0) {
                if (CeHasFolderOverrideLocked(lm->modRoot, cp.index, m.targetLeafLc[t])) manualKept++;
                else if (zones.Any()) pendingRestart++;
                continue;
            }
            char fn[48];
            std::snprintf(fn, sizeof(fn), "0x%08x.g1t", itFk->second);
            fs::path outP = colorsDir / fn;
            fs::path tmpP = outP;
            tmpP += L".tmp";
            if (!zones.Any()) {
                fs::copy_file(m.targetPath[t], tmpP, fs::copy_options::overwrite_existing, ec);
                if (!ec && CeAtomicReplaceFile(tmpP, outP)) updated++;
                else { failed++; lastErr = "base copy failed"; }
                continue;
            }
            uint64_t outSz = 0;
            std::string serr;
            if (cmask::SynthesizeMaskedG1t(m.targetPath[t], m.mask, zones, tgt, cBlend, cRfrMode,
                                           lm->cfg.alphaLocked, tmpP, outSz, serr) &&
                CeAtomicReplaceFile(tmpP, outP)) {
                updated++;
            } else {
                failed++;
                lastErr = serr.empty() ? "replace failed" : serr;
                fs::remove(tmpP, ec);
            }
        }
    }

    uint64_t dt = GetTickCount64() - t0;
    char msg[256];
    if (failed > 0) {
        std::snprintf(msg, sizeof(msg), "Updated %d, failed %d (%s) in %llums.",
                      updated, failed, lastErr.c_str(), static_cast<unsigned long long>(dt));
    } else if (pendingRestart > 0 || manualKept > 0) {
        std::snprintf(msg, sizeof(msg), "Applied %d tex in %llums (%d Colors/ override(s) kept, %d new rule(s) need restart).",
                      updated, static_cast<unsigned long long>(dt), manualKept, pendingRestart);
    } else {
        std::snprintf(msg, sizeof(msg), "Applied %d texture(s) live in %llums.",
                      updated, static_cast<unsigned long long>(dt));
    }
    CopyUtf8(msg, outStatusBuf, outStatusSize);
    return (updated > 0 || failed == 0) ? 1 : 0;
}

extern "C" int RedelbeMatTex_CE_SaveIni(char* outStatusBuf, size_t outStatusSize) {
    std::lock_guard<std::mutex> lk(g_ceMutex);
    CeLiveMod* lm = CeActiveLocked();
    if (!lm) {
        CopyUtf8("No mod open.", outStatusBuf, outStatusSize);
        return 0;
    }
    std::string err;
    if (!cmask::SaveColorMaskToIni(lm->iniPath, lm->cfg, err)) {
        CopyUtf8("Save failed: " + err, outStatusBuf, outStatusSize);
        return 0;
    }
    CopyUtf8("Saved mod.ini (" + std::to_string(lm->cfg.colors.size()) + " preset(s)).", outStatusBuf, outStatusSize);
    return 1;
}

extern "C" int RedelbeMatTex_CE_ExportPreset(int presetIdx, char* outStatusBuf, size_t outStatusSize) {
    std::lock_guard<std::mutex> lk(g_ceMutex);
    CeLiveMod* lm = CeActiveLocked();
    if (!lm || presetIdx < 0 || static_cast<size_t>(presetIdx) >= lm->cfg.colors.size()) {
        CopyUtf8("No preset selected.", outStatusBuf, outStatusSize);
        return 0;
    }
    const auto& cp = lm->cfg.colors[static_cast<size_t>(presetIdx)];
    cmask::BlendMode cBlend = cp.hasBlendOverride ? cp.blend : lm->cfg.blend;
    cmask::RfrMode cRfrMode = cp.hasRfrModeOverride ? cp.rfrMode : lm->cfg.rfrMode;

    char pfx[24];
    std::snprintf(pfx, sizeof(pfx), "%02d_", cp.index);
    std::string folderName = std::string(pfx) + CeSanitizeFolderPart(cp.name);
    fs::path outDir = lm->modRoot / "Colors" / Utf8ToWide(folderName);
    std::error_code ec;
    fs::create_directories(outDir, ec);
    if (ec) {
        CopyUtf8("Failed to create Colors/" + folderName + "/", outStatusBuf, outStatusSize);
        return 0;
    }

    int exported = 0, failed = 0;
    std::string lastErr;
    for (const auto& m : lm->mats) {
        for (int t = 0; t < 4; t++) {
            if (!m.hasTarget[t]) continue;
            if (t == 1 && m.pkRfrSkipped) continue;
            cmask::TexTarget tgt = CeTargetFromIdx(t);
            auto zones = cmask::CollectZonesForMaterial(cp, m.stem, tgt);
            if (!zones.Any()) continue;
            fs::path outP = outDir / m.targetPath[t].filename();
            fs::path tmpP = outP;
            tmpP += L".tmp";
            uint64_t outSz = 0;
            std::string serr;
            if (cmask::SynthesizeMaskedG1t(m.targetPath[t], m.mask, zones, tgt, cBlend, cRfrMode,
                                           lm->cfg.alphaLocked, tmpP, outSz, serr, /*compressOutput=*/true) &&
                CeAtomicReplaceFile(tmpP, outP)) {
                exported++;
            } else {
                failed++;
                lastErr = serr.empty() ? "replace failed" : serr;
                fs::remove(tmpP, ec);
            }
        }
    }

    char msg[256];
    if (failed > 0) {
        std::snprintf(msg, sizeof(msg), "Exported %d, failed %d (%s) to Colors/%s/",
                      exported, failed, lastErr.c_str(), folderName.c_str());
    } else if (exported == 0) {
        std::snprintf(msg, sizeof(msg), "Nothing exported (no active rules for Color.%d).", cp.index);
    } else {
        std::snprintf(msg, sizeof(msg), "Exported %d file(s) to Colors/%s/ (overrides cache on next launch).",
                      exported, folderName.c_str());
    }
    CopyUtf8(msg, outStatusBuf, outStatusSize);
    return (failed == 0 && exported > 0) ? 1 : 0;
}
