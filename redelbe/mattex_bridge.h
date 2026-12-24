#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Initializes / loads or rebuilds REDELBE/.cache once before RDB virtualization.
void RedelbeMatTex_Init(const char* gameDirUtf8);

// If the given .rdb path (".../MaterialEditor.rdb", etc.) has a cached override,
// writes the override UTF-8 path to outBuf and returns 1.
int RedelbeMatTex_GetRdbOverride(const char* rdbPathUtf8, char* outBuf, size_t outBufSize);

// Returns 1 if a loose file in REDELBE/KIDSSystemResource/ was merged into .cache
// and should be skipped by REDELBE's loose file virtualization.
int RedelbeMatTex_ShouldSkipKidsLoose(const char* fileNameUtf8);

// Resolves a patched external .file hash (e.g. 0x2082ad97) to REDELBE/.cache/files/0x........file.
int RedelbeMatTex_GetExternalFileUtf8(uint32_t fileKtid, char* outBuf, size_t outBufSize);
int RedelbeMatTex_GetExternalFileW(uint32_t fileKtid, wchar_t* outBuf, size_t outBufCount);

// Returns a zero-copy virtual IDRK template + raw mod file path for a private FK, or 0 if not present.
int RedelbeMatTex_GetVirtualIdrkW(uint32_t fileKtid, wchar_t* outRawPathBuf, size_t outRawPathCount,
                                  const uint8_t** outPrefixPtr, size_t* outPrefixLen);

// Returns the private isolated slot hash (<CHAR3>_PRV_<HEX>) assigned to (modRel, origSlotHash), or 0.
uint32_t RedelbeMatTex_GetModPrivateSlot(const char* modRel, uint32_t origSlotHash);

// Returns the original vanilla/base slot hash mapped by privSlotHash, or 0 if privSlotHash is not synthetic.
uint32_t RedelbeMatTex_GetPrivateSourceSlot(uint32_t privSlotHash);

// Returns 1 if modRel isolates vanillaFk onto its own private FK, so handle_layer2 must skip matching vanillaFk for modRel.
int RedelbeMatTex_IsVanillaFkIsolatedForMod(const char* modRel, uint32_t vanillaFk);

// ColorMask 1..N color variant queries (0-based colorIdx).
int RedelbeMatTex_GetModColorCount(const char* modRel);
int RedelbeMatTex_GetModColorInfo(const char* modRel, int colorIdx, char* outNameBuf, size_t outNameSize, uint32_t* outSwatchRgb);
uint32_t RedelbeMatTex_GetModPrivateSlotForColor(const char* modRel, uint32_t origSlotHash, int colorIdx);
uint32_t RedelbeMatTex_GetModPrivateSlotForColorPlayer(const char* modRel, uint32_t origSlotHash, int colorIdx, int playerIdx);

// Live in-game ColorMask Editor API (targets: 0=Alb, 1=Rfr, 2=Emi, 3=Mm1Arr0; zones: 0=c01..3=c04).
int RedelbeMatTex_CE_GetModCount(void);
int RedelbeMatTex_CE_GetModRel(int idx, char* outBuf, size_t outBufSize);
int RedelbeMatTex_CE_OpenMod(const char* modRel, int forceReloadIni, char* outErrBuf, size_t outErrSize);
void RedelbeMatTex_CE_Close(void);
int RedelbeMatTex_CE_HasLiveScratch(void);
int RedelbeMatTex_CE_GetMeta(int* outAlphaLocked, int* outBlend, int* outRfrMode,
                             int* outPresetCount, int* outCachedPresetCount, int* outMatCount,
                             char* outIniPathBuf, size_t outIniPathSize);
int RedelbeMatTex_CE_SetMeta(int alphaLocked, int blend, int rfrMode);
int RedelbeMatTex_CE_GetMaterial(int matIdx, char* outShortBuf, size_t outShortSize,
                                 uint32_t* outMaskW, uint32_t* outMaskH,
                                 uint32_t* outUsedZonesBits, uint32_t* outTargetBits,
                                 int* outPkRfrSkipped);
int RedelbeMatTex_CE_GetPreset(int presetIdx, int* outIniIndex, char* outNameBuf, size_t outNameSize,
                               int* outBlendOv, int* outRfrOv, int* outHasSwatch, uint32_t* outSwatchRgb,
                               int* outIsCached);
int RedelbeMatTex_CE_SetPreset(int presetIdx, const char* name, int blendOv, int rfrOv,
                               int hasSwatch, uint32_t swatchRgb);
int RedelbeMatTex_CE_GetRule(int presetIdx, int matIdx, int zone, int target,
                             float outRgba[4], float* outScale, int* outIsLinear,
                             int* outActive, int* outCachedOnDisk);
int RedelbeMatTex_CE_SetRule(int presetIdx, int matIdx, int zone, int target,
                             int active, const float rgba[4], float scale, int isLinear);
int RedelbeMatTex_CE_SetRuleAllMats(int presetIdx, int zone, int target,
                                    int active, const float rgba[4], float scale, int isLinear);
int RedelbeMatTex_CE_AddPreset(int copyFromIdx);
int RedelbeMatTex_CE_DeletePreset(int presetIdx);
int RedelbeMatTex_CE_ApplyLive(int presetIdx, int playerIdx, char* outStatusBuf, size_t outStatusSize);
int RedelbeMatTex_CE_SaveIni(char* outStatusBuf, size_t outStatusSize);
int RedelbeMatTex_CE_ExportPreset(int presetIdx, char* outStatusBuf, size_t outStatusSize);
int RedelbeMatTex_CE_ExportPreset(int presetIdx, char* outStatusBuf, size_t outStatusSize);

#ifdef __cplusplus
}
#endif
