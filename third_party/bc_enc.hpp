#pragma once
// Minimal header-only BC1 (DXT1) and BC7 Mode 6 block encoders (zero external deps).
// Designed for fast, high-quality ColorMask G1T cache compression (matches DOA6LR 0x59 / 0x5F).

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace r30ext {
namespace bcenc {

struct BitWriter {
    uint64_t lo = 0;
    uint64_t hi = 0;
    int pos = 0;

    inline void Write(uint32_t val, int bits) {
        uint64_t masked = static_cast<uint64_t>(val) & ((bits >= 64) ? ~0ULL : ((1ULL << bits) - 1ULL));
        if (pos < 64) {
            lo |= masked << pos;
            if (pos + bits > 64) hi |= masked >> (64 - pos);
        } else {
            hi |= masked << (pos - 64);
        }
        pos += bits;
    }

    inline void Store(uint8_t out[16]) const {
        std::memcpy(out, &lo, 8);
        std::memcpy(out + 8, &hi, 8);
    }
};

inline uint8_t ClampU8(float v) {
    int i = static_cast<int>(std::lround(v));
    return static_cast<uint8_t>(i < 0 ? 0 : (i > 255 ? 255 : i));
}

inline uint16_t PackRgb565(uint8_t r, uint8_t g, uint8_t b) {
    uint16_t r5 = static_cast<uint16_t>((static_cast<uint32_t>(r) * 31u + 127u) / 255u);
    uint16_t g6 = static_cast<uint16_t>((static_cast<uint32_t>(g) * 63u + 127u) / 255u);
    uint16_t b5 = static_cast<uint16_t>((static_cast<uint32_t>(b) * 31u + 127u) / 255u);
    return static_cast<uint16_t>((r5 << 11) | (g6 << 5) | b5);
}

inline void UnpackRgb565(uint16_t c, float out[3]) {
    uint32_t r5 = (c >> 11) & 0x1Fu;
    uint32_t g6 = (c >> 5) & 0x3Fu;
    uint32_t b5 = c & 0x1Fu;
    out[0] = static_cast<float>((r5 << 3) | (r5 >> 2));
    out[1] = static_cast<float>((g6 << 2) | (g6 >> 4));
    out[2] = static_cast<float>((b5 << 3) | (b5 >> 2));
}

inline void ExtractBlock4x4(const uint8_t* rgba, uint32_t w, uint32_t h,
                            uint32_t bx, uint32_t by, uint8_t blk[16][4]) {
    for (uint32_t y = 0; y < 4; y++) {
        uint32_t sy = std::min(by + y, h - 1);
        for (uint32_t x = 0; x < 4; x++) {
            uint32_t sx = std::min(bx + x, w - 1);
            const uint8_t* p = rgba + (size_t(sy) * w + sx) * 4;
            uint8_t* d = blk[y * 4 + x];
            d[0] = p[0]; d[1] = p[1]; d[2] = p[2]; d[3] = p[3];
        }
    }
}

// Compute principal 4D direction via power iteration on the block covariance matrix.
inline void PrincipalAxis4D(const float px[16][4], const float mean[4], bool ignoreAlpha,
                            const bool mask[16], float axis[4]) {
    float cov[4][4] = {};
    int cnt = 0;
    for (int i = 0; i < 16; i++) {
        if (mask && !mask[i]) continue;
        float d[4] = {
            px[i][0] - mean[0], px[i][1] - mean[1],
            px[i][2] - mean[2], ignoreAlpha ? 0.0f : (px[i][3] - mean[3])
        };
        for (int r = 0; r < 4; r++)
            for (int c = 0; c < 4; c++)
                cov[r][c] += d[r] * d[c];
        cnt++;
    }
    axis[0] = 1.0f; axis[1] = 1.0f; axis[2] = 1.0f; axis[3] = ignoreAlpha ? 0.0f : 1.0f;
    if (cnt == 0) return;

    for (int it = 0; it < 8; it++) {
        float nxt[4] = {};
        for (int r = 0; r < 4; r++)
            for (int c = 0; c < 4; c++)
                nxt[r] += cov[r][c] * axis[c];
        if (ignoreAlpha) nxt[3] = 0.0f;
        float len2 = nxt[0]*nxt[0] + nxt[1]*nxt[1] + nxt[2]*nxt[2] + nxt[3]*nxt[3];
        if (len2 < 1e-6f) break;
        float inv = 1.0f / std::sqrt(len2);
        for (int r = 0; r < 4; r++) axis[r] = nxt[r] * inv;
    }
}

inline void EncodeBc1Block(const uint8_t blk[16][4], uint8_t out[8]) {
    bool hasAlpha = false;
    bool opaqueMask[16];
    int opqCnt = 0;
    float px[16][4];
    float mean[4] = {};
    for (int i = 0; i < 16; i++) {
        px[i][0] = blk[i][0]; px[i][1] = blk[i][1]; px[i][2] = blk[i][2]; px[i][3] = blk[i][3];
        opaqueMask[i] = (blk[i][3] >= 128);
        if (!opaqueMask[i]) hasAlpha = true;
        else {
            mean[0] += px[i][0]; mean[1] += px[i][1]; mean[2] += px[i][2];
            opqCnt++;
        }
    }
    if (opqCnt == 0) {
        // All transparent: c0=0, c1=0 (c0<=c1), all index 3.
        uint16_t z = 0;
        uint32_t idxAll = 0xFFFFFFFFu;
        std::memcpy(out, &z, 2);
        std::memcpy(out + 2, &z, 2);
        std::memcpy(out + 4, &idxAll, 4);
        return;
    }
    for (int c = 0; c < 3; c++) mean[c] /= static_cast<float>(opqCnt);

    // Check constant color among opaque pixels
    bool isConst = true;
    for (int i = 1; i < 16 && isConst; i++) {
        if (!opaqueMask[i]) continue;
        for (int j = 0; j < 16; j++) {
            if (!opaqueMask[j]) continue;
            if (blk[i][0] != blk[j][0] || blk[i][1] != blk[j][1] || blk[i][2] != blk[j][2]) {
                isConst = false;
            }
            break;
        }
    }
    if (isConst) {
        int ref = 0;
        while (ref < 16 && !opaqueMask[ref]) ref++;
        uint16_t c565 = PackRgb565(blk[ref][0], blk[ref][1], blk[ref][2]);
        uint32_t idx = 0;
        if (hasAlpha) {
            for (int i = 0; i < 16; i++) if (!opaqueMask[i]) idx |= (3u << (i * 2));
        }
        std::memcpy(out, &c565, 2);
        std::memcpy(out + 2, &c565, 2);
        std::memcpy(out + 4, &idx, 4);
        return;
    }

    float axis[4];
    PrincipalAxis4D(px, mean, true, hasAlpha ? opaqueMask : nullptr, axis);
    float minD = 1e30f, maxD = -1e30f;
    float e0[3] = { mean[0], mean[1], mean[2] };
    float e1[3] = { mean[0], mean[1], mean[2] };
    for (int i = 0; i < 16; i++) {
        if (hasAlpha && !opaqueMask[i]) continue;
        float d = (px[i][0] - mean[0]) * axis[0] + (px[i][1] - mean[1]) * axis[1] + (px[i][2] - mean[2]) * axis[2];
        if (d < minD) { minD = d; e0[0] = px[i][0]; e0[1] = px[i][1]; e0[2] = px[i][2]; }
        if (d > maxD) { maxD = d; e1[0] = px[i][0]; e1[1] = px[i][1]; e1[2] = px[i][2]; }
    }

    const int nPal = hasAlpha ? 3 : 4;
    const float wTab4[4] = { 0.0f, 1.0f, 1.0f / 3.0f, 2.0f / 3.0f };
    const float wTab3[3] = { 0.0f, 1.0f, 0.5f };
    const float* wTab = hasAlpha ? wTab3 : wTab4;

    uint16_t bestC0 = PackRgb565(ClampU8(e0[0]), ClampU8(e0[1]), ClampU8(e0[2]));
    uint16_t bestC1 = PackRgb565(ClampU8(e1[0]), ClampU8(e1[1]), ClampU8(e1[2]));
    uint32_t bestIdx = 0;
    float bestErr = 1e30f;

    auto evalPair = [&](uint16_t c0, uint16_t c1, uint8_t outIdx[16]) -> float {
        float u0[3], u1[3];
        UnpackRgb565(c0, u0);
        UnpackRgb565(c1, u1);
        float pal[4][3];
        for (int c = 0; c < 3; c++) {
            pal[0][c] = u0[c];
            pal[1][c] = u1[c];
            if (hasAlpha) {
                pal[2][c] = (u0[c] + u1[c]) * 0.5f;
            } else {
                pal[2][c] = (2.0f * u0[c] + u1[c]) * (1.0f / 3.0f);
                pal[3][c] = (u0[c] + 2.0f * u1[c]) * (1.0f / 3.0f);
            }
        }
        float totalErr = 0.0f;
        for (int i = 0; i < 16; i++) {
            if (hasAlpha && !opaqueMask[i]) { outIdx[i] = 3; continue; }
            int bi = 0;
            float be = 1e30f;
            for (int k = 0; k < nPal; k++) {
                float dr = px[i][0] - pal[k][0];
                float dg = px[i][1] - pal[k][1];
                float db = px[i][2] - pal[k][2];
                float er = dr * dr + dg * dg + db * db;
                if (er < be) { be = er; bi = k; }
            }
            outIdx[i] = static_cast<uint8_t>(bi);
            totalErr += be;
        }
        return totalErr;
    };

    float curE0[3] = { e0[0], e0[1], e0[2] };
    float curE1[3] = { e1[0], e1[1], e1[2] };
    for (int it = 0; it < 3; it++) {
        uint16_t c0 = PackRgb565(ClampU8(curE0[0]), ClampU8(curE0[1]), ClampU8(curE0[2]));
        uint16_t c1 = PackRgb565(ClampU8(curE1[0]), ClampU8(curE1[1]), ClampU8(curE1[2]));
        if (!hasAlpha && c0 < c1) std::swap(c0, c1);
        else if (hasAlpha && c0 > c1) std::swap(c0, c1);
        if (!hasAlpha && c0 == c1) {
            uint8_t ti[16];
            float er = evalPair(c0, c1, ti);
            if (er < bestErr) {
                bestErr = er; bestC0 = c0; bestC1 = c1; bestIdx = 0;
            }
            break;
        }
        uint8_t ti[16];
        float er = evalPair(c0, c1, ti);
        if (er < bestErr) {
            bestErr = er; bestC0 = c0; bestC1 = c1;
            bestIdx = 0;
            for (int i = 0; i < 16; i++) bestIdx |= (static_cast<uint32_t>(ti[i]) << (i * 2));
        }
        if (it == 2) break;
        // Least-squares endpoint refinement
        float a = 0.0f, b = 0.0f, d = 0.0f;
        float s0[3] = {}, s1[3] = {};
        for (int i = 0; i < 16; i++) {
            if (hasAlpha && !opaqueMask[i]) continue;
            float w = wTab[ti[i]];
            float mw = 1.0f - w;
            a += mw * mw;
            b += mw * w;
            d += w * w;
            for (int c = 0; c < 3; c++) {
                s0[c] += mw * px[i][c];
                s1[c] += w * px[i][c];
            }
        }
        float det = a * d - b * b;
        if (std::fabs(det) < 1e-4f) break;
        float invDet = 1.0f / det;
        for (int c = 0; c < 3; c++) {
            curE0[c] = std::clamp((d * s0[c] - b * s1[c]) * invDet, 0.0f, 255.0f);
            curE1[c] = std::clamp((a * s1[c] - b * s0[c]) * invDet, 0.0f, 255.0f);
        }
    }

    std::memcpy(out, &bestC0, 2);
    std::memcpy(out + 2, &bestC1, 2);
    std::memcpy(out + 4, &bestIdx, 4);
}

inline float EncodeBc7Mode6Block(const uint8_t blk[16][4], uint8_t out[16]) {
    static constexpr uint8_t kW4[16] = { 0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64 };
    static constexpr float kWF4[16] = {
        0.0f/64.0f, 4.0f/64.0f, 9.0f/64.0f, 13.0f/64.0f,
        17.0f/64.0f, 21.0f/64.0f, 26.0f/64.0f, 30.0f/64.0f,
        34.0f/64.0f, 38.0f/64.0f, 43.0f/64.0f, 47.0f/64.0f,
        51.0f/64.0f, 55.0f/64.0f, 60.0f/64.0f, 64.0f/64.0f
    };

    bool constAlpha = true;
    bool constRgb = true;
    uint8_t aRef = blk[0][3];
    float px[16][4];
    float mean[4] = {};
    for (int i = 0; i < 16; i++) {
        for (int c = 0; c < 4; c++) {
            px[i][c] = blk[i][c];
            mean[c] += px[i][c];
        }
        if (blk[i][3] != aRef) constAlpha = false;
        if (blk[i][0] != blk[0][0] || blk[i][1] != blk[0][1] || blk[i][2] != blk[0][2]) constRgb = false;
    }
    for (int c = 0; c < 4; c++) mean[c] *= (1.0f / 16.0f);

    if (constRgb && constAlpha) {
        // Exact single color via 8-bit endpoints (e << 1) | p.
        uint8_t e[4], p0 = 0;
        for (int c = 0; c < 4; c++) e[c] = blk[0][c] >> 1;
        // Pick shared p-bit that minimizes sum of LSB mismatches (0 or 1).
        int ones = (blk[0][0] & 1) + (blk[0][1] & 1) + (blk[0][2] & 1) + (blk[0][3] & 1);
        p0 = (ones >= 2) ? 1 : 0;
        BitWriter bw;
        bw.Write(0x40u, 7); // Mode 6
        for (int c = 0; c < 4; c++) { bw.Write(e[c], 7); bw.Write(e[c], 7); }
        bw.Write(p0, 1); bw.Write(p0, 1);
        bw.Write(0, 3); // fix-up index 0
        for (int i = 1; i < 16; i++) bw.Write(0, 4);
        bw.Store(out);
        return 0.0f;
    }

    float axis[4];
    PrincipalAxis4D(px, mean, constAlpha, nullptr, axis);
    float minD = 1e30f, maxD = -1e30f;
    float e0[4] = { mean[0], mean[1], mean[2], mean[3] };
    float e1[4] = { mean[0], mean[1], mean[2], mean[3] };
    for (int i = 0; i < 16; i++) {
        float d = 0.0f;
        for (int c = 0; c < 4; c++) d += (px[i][c] - mean[c]) * axis[c];
        if (d < minD) { minD = d; for (int c = 0; c < 4; c++) e0[c] = px[i][c]; }
        if (d > maxD) { maxD = d; for (int c = 0; c < 4; c++) e1[c] = px[i][c]; }
    }
    if (constAlpha) { e0[3] = aRef; e1[3] = aRef; }

    auto quantize7p = [](float v, uint8_t p) -> uint8_t {
        int q = static_cast<int>(std::lround((std::clamp(v, 0.0f, 255.0f) - static_cast<float>(p)) * 0.5f));
        if (q < 0) q = 0;
        if (q > 127) q = 127;
        return static_cast<uint8_t>(q);
    };

    uint8_t bestQ0[4] = {}, bestQ1[4] = {};
    uint8_t bestP0 = 0, bestP1 = 0;
    uint8_t bestIdx[16] = {};
    float bestErr = 1e30f;

    auto evalMode6 = [&](const float f0[4], const float f1[4], uint8_t p0, uint8_t p1,
                         uint8_t outQ0[4], uint8_t outQ1[4], uint8_t outIdx[16]) -> float {
        int pal[16][4];
        for (int c = 0; c < 4; c++) {
            outQ0[c] = quantize7p(f0[c], p0);
            outQ1[c] = quantize7p(f1[c], p1);
            int v0 = (static_cast<int>(outQ0[c]) << 1) | p0;
            int v1 = (static_cast<int>(outQ1[c]) << 1) | p1;
            for (int k = 0; k < 16; k++) {
                int w = kW4[k];
                pal[k][c] = (v0 * (64 - w) + v1 * w + 32) >> 6;
            }
        }
        // Projective fast index selection (exact 4D nearest search across 16 entries for highest quality).
        float total = 0.0f;
        for (int i = 0; i < 16; i++) {
            int bi = 0;
            int be = 0x7FFFFFFF;
            int pr = blk[i][0], pg = blk[i][1], pb = blk[i][2], pa = blk[i][3];
            for (int k = 0; k < 16; k++) {
                int dr = pr - pal[k][0];
                int dg = pg - pal[k][1];
                int db = pb - pal[k][2];
                int da = pa - pal[k][3];
                int er = dr * dr + dg * dg + db * db + da * da;
                if (er < be) { be = er; bi = k; }
            }
            outIdx[i] = static_cast<uint8_t>(bi);
            total += static_cast<float>(be);
        }
        return total;
    };

    float cur0[4] = { e0[0], e0[1], e0[2], e0[3] };
    float cur1[4] = { e1[0], e1[1], e1[2], e1[3] };
    for (int it = 0; it < 3; it++) {
        uint8_t iterBestIdx[16] = {};
        float iterBestErr = 1e30f;
        for (uint8_t p0 = 0; p0 < 2; p0++) {
            for (uint8_t p1 = 0; p1 < 2; p1++) {
                uint8_t q0[4], q1[4], ti[16];
                float er = evalMode6(cur0, cur1, p0, p1, q0, q1, ti);
                if (er < iterBestErr) {
                    iterBestErr = er;
                    std::memcpy(iterBestIdx, ti, 16);
                }
                if (er < bestErr) {
                    bestErr = er;
                    bestP0 = p0; bestP1 = p1;
                    std::memcpy(bestQ0, q0, 4);
                    std::memcpy(bestQ1, q1, 4);
                    std::memcpy(bestIdx, ti, 16);
                }
            }
        }
        if (it == 2) break;
        // Least-squares endpoint refinement in 4D RGBA
        float a = 0.0f, b = 0.0f, d = 0.0f;
        float s0[4] = {}, s1[4] = {};
        for (int i = 0; i < 16; i++) {
            float w = kWF4[iterBestIdx[i]];
            float mw = 1.0f - w;
            a += mw * mw;
            b += mw * w;
            d += w * w;
            for (int c = 0; c < 4; c++) {
                s0[c] += mw * px[i][c];
                s1[c] += w * px[i][c];
            }
        }
        float det = a * d - b * b;
        if (std::fabs(det) < 1e-4f) break;
        float invDet = 1.0f / det;
        for (int c = 0; c < 4; c++) {
            cur0[c] = std::clamp((d * s0[c] - b * s1[c]) * invDet, 0.0f, 255.0f);
            cur1[c] = std::clamp((a * s1[c] - b * s0[c]) * invDet, 0.0f, 255.0f);
        }
        if (constAlpha) { cur0[3] = aRef; cur1[3] = aRef; }
    }

    // Enforce Mode 6 fix-up anchor bit: idx[0] MSB must be 0 (0..7).
    if (bestIdx[0] >= 8) {
        std::swap(bestP0, bestP1);
        for (int c = 0; c < 4; c++) std::swap(bestQ0[c], bestQ1[c]);
        for (int i = 0; i < 16; i++) bestIdx[i] = static_cast<uint8_t>(15 - bestIdx[i]);
    }

    BitWriter bw;
    bw.Write(0x40u, 7); // Mode 6
    for (int c = 0; c < 4; c++) {
        bw.Write(bestQ0[c], 7);
        bw.Write(bestQ1[c], 7);
    }
    bw.Write(bestP0, 1);
    bw.Write(bestP1, 1);
    bw.Write(bestIdx[0], 3);
    for (int i = 1; i < 16; i++) bw.Write(bestIdx[i], 4);
    bw.Store(out);
    return bestErr;
}

// BC7 Mode 5: separate 7-bit RGB + 8-bit Alpha with 2-bit color and 2-bit alpha indices (rotation=0).
// Eliminates RGB-vs-Alpha cross-talk on hair/foliage/alpha-blend textures.
inline float EncodeBc7Mode5Block(const uint8_t blk[16][4], uint8_t out[16]) {
    static constexpr uint8_t kW2[4] = { 0, 21, 43, 64 };
    static constexpr float kWF2[4] = { 0.0f / 64.0f, 21.0f / 64.0f, 43.0f / 64.0f, 64.0f / 64.0f };

    // Alpha is independent 1D: exact min/max endpoints in 8-bit!
    uint8_t aMin = blk[0][3], aMax = blk[0][3];
    float px[16][4];
    float mean[4] = {};
    for (int i = 0; i < 16; i++) {
        for (int c = 0; c < 4; c++) {
            px[i][c] = blk[i][c];
            mean[c] += px[i][c];
        }
        if (blk[i][3] < aMin) aMin = blk[i][3];
        if (blk[i][3] > aMax) aMax = blk[i][3];
    }
    for (int c = 0; c < 4; c++) mean[c] *= (1.0f / 16.0f);

    uint8_t aIdx[16] = {};
    float alphaErr = 0.0f;
    {
        int aPal[4];
        for (int k = 0; k < 4; k++) aPal[k] = (int(aMin) * (64 - kW2[k]) + int(aMax) * kW2[k] + 32) >> 6;
        for (int i = 0; i < 16; i++) {
            int bi = 0, be = 0x7FFFFFFF;
            int pa = blk[i][3];
            for (int k = 0; k < 4; k++) {
                int da = pa - aPal[k];
                int er = da * da;
                if (er < be) { be = er; bi = k; }
            }
            aIdx[i] = static_cast<uint8_t>(bi);
            alphaErr += static_cast<float>(be);
        }
    }

    // RGB 3D PCA + 2-iteration least-squares endpoint refinement
    float axis[4];
    PrincipalAxis4D(px, mean, true, nullptr, axis);
    float minD = 1e30f, maxD = -1e30f;
    float e0[3] = { mean[0], mean[1], mean[2] };
    float e1[3] = { mean[0], mean[1], mean[2] };
    for (int i = 0; i < 16; i++) {
        float d = (px[i][0] - mean[0]) * axis[0] + (px[i][1] - mean[1]) * axis[1] + (px[i][2] - mean[2]) * axis[2];
        if (d < minD) { minD = d; e0[0] = px[i][0]; e0[1] = px[i][1]; e0[2] = px[i][2]; }
        if (d > maxD) { maxD = d; e1[0] = px[i][0]; e1[1] = px[i][1]; e1[2] = px[i][2]; }
    }

    auto quant7 = [](float v) -> uint8_t {
        int q = static_cast<int>(std::lround(std::clamp(v, 0.0f, 255.0f) * (127.0f / 255.0f)));
        return static_cast<uint8_t>(q < 0 ? 0 : (q > 127 ? 127 : q));
    };

    uint8_t bestQ0[3] = {}, bestQ1[3] = {};
    uint8_t bestCIdx[16] = {};
    float bestRgbErr = 1e30f;
    float cur0[3] = { e0[0], e0[1], e0[2] };
    float cur1[3] = { e1[0], e1[1], e1[2] };

    for (int it = 0; it < 3; it++) {
        uint8_t q0[3], q1[3], ti[16];
        int pal[4][3];
        for (int c = 0; c < 3; c++) {
            q0[c] = quant7(cur0[c]);
            q1[c] = quant7(cur1[c]);
            int v0 = (int(q0[c]) << 1) | (q0[c] >> 6);
            int v1 = (int(q1[c]) << 1) | (q1[c] >> 6);
            for (int k = 0; k < 4; k++) pal[k][c] = (v0 * (64 - kW2[k]) + v1 * kW2[k] + 32) >> 6;
        }
        float rgbErr = 0.0f;
        for (int i = 0; i < 16; i++) {
            int bi = 0, be = 0x7FFFFFFF;
            int pr = blk[i][0], pg = blk[i][1], pb = blk[i][2];
            for (int k = 0; k < 4; k++) {
                int dr = pr - pal[k][0], dg = pg - pal[k][1], db = pb - pal[k][2];
                int er = dr * dr + dg * dg + db * db;
                if (er < be) { be = er; bi = k; }
            }
            ti[i] = static_cast<uint8_t>(bi);
            rgbErr += static_cast<float>(be);
        }
        if (rgbErr < bestRgbErr) {
            bestRgbErr = rgbErr;
            std::memcpy(bestQ0, q0, 3);
            std::memcpy(bestQ1, q1, 3);
            std::memcpy(bestCIdx, ti, 16);
        }
        if (it == 2) break;
        float a = 0.0f, b = 0.0f, d = 0.0f;
        float s0[3] = {}, s1[3] = {};
        for (int i = 0; i < 16; i++) {
            float w = kWF2[ti[i]];
            float mw = 1.0f - w;
            a += mw * mw; b += mw * w; d += w * w;
            for (int c = 0; c < 3; c++) { s0[c] += mw * px[i][c]; s1[c] += w * px[i][c]; }
        }
        float det = a * d - b * b;
        if (std::fabs(det) < 1e-4f) break;
        float invDet = 1.0f / det;
        for (int c = 0; c < 3; c++) {
            cur0[c] = std::clamp((d * s0[c] - b * s1[c]) * invDet, 0.0f, 255.0f);
            cur1[c] = std::clamp((a * s1[c] - b * s0[c]) * invDet, 0.0f, 255.0f);
        }
    }

    // Enforce Mode 5 fix-up anchor MSBs (bit 0 of 2-bit colorIdx[0] and alphaIdx[0] must be 0).
    if (bestCIdx[0] >= 2) {
        for (int c = 0; c < 3; c++) std::swap(bestQ0[c], bestQ1[c]);
        for (int i = 0; i < 16; i++) bestCIdx[i] = static_cast<uint8_t>(3 - bestCIdx[i]);
    }
    if (aIdx[0] >= 2) {
        std::swap(aMin, aMax);
        for (int i = 0; i < 16; i++) aIdx[i] = static_cast<uint8_t>(3 - aIdx[i]);
    }

    BitWriter bw;
    bw.Write(0x20u, 6); // Mode 5 (bit 5 set)
    bw.Write(0u, 2);    // rotation = 0
    for (int c = 0; c < 3; c++) {
        bw.Write(bestQ0[c], 7);
        bw.Write(bestQ1[c], 7);
    }
    bw.Write(aMin, 8);
    bw.Write(aMax, 8);
    bw.Write(bestCIdx[0], 1);
    for (int i = 1; i < 16; i++) bw.Write(bestCIdx[i], 2);
    bw.Write(aIdx[0], 1);
    for (int i = 1; i < 16; i++) bw.Write(aIdx[i], 2);
    bw.Store(out);
    return bestRgbErr + alphaErr;
}

inline void EncodeBc1Image(const uint8_t* rgba, uint32_t w, uint32_t h, uint8_t* outBlocks) {
    uint32_t bw = (w + 3) / 4, bh = (h + 3) / 4;
    for (uint32_t by = 0; by < bh; by++) {
        for (uint32_t bx = 0; bx < bw; bx++) {
            uint8_t blk[16][4];
            ExtractBlock4x4(rgba, w, h, bx * 4, by * 4, blk);
            EncodeBc1Block(blk, outBlocks + (size_t(by) * bw + bx) * 8);
        }
    }
}

inline void EncodeBc7Image(const uint8_t* rgba, uint32_t w, uint32_t h, uint8_t* outBlocks) {
    uint32_t bw = (w + 3) / 4, bh = (h + 3) / 4;
    for (uint32_t by = 0; by < bh; by++) {
        for (uint32_t bx = 0; bx < bw; bx++) {
            uint8_t blk[16][4];
            ExtractBlock4x4(rgba, w, h, bx * 4, by * 4, blk);
            uint8_t* dst = outBlocks + (size_t(by) * bw + bx) * 16;
            float err6 = EncodeBc7Mode6Block(blk, dst);
            if (err6 > 32.0f) {
                uint8_t a0 = blk[0][3];
                bool varAlpha = false;
                for (int i = 1; i < 16; i++) if (blk[i][3] != a0) { varAlpha = true; break; }
                if (varAlpha) {
                    uint8_t m5[16];
                    float err5 = EncodeBc7Mode5Block(blk, m5);
                    if (err5 < err6) std::memcpy(dst, m5, 16);
                }
            }
        }
    }
}

} // namespace bcenc
} // namespace r30ext
