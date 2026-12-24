#pragma once
#include <cstdint>
#include <cstring>
#include <vector>

namespace r30ext {

namespace detail {

struct BitReader {
    const uint8_t* data;
    size_t size;
    size_t pos;
    uint32_t bitbuf;
    int bitcnt;

    void Init(const uint8_t* p, size_t n) {
        data = p;
        size = n;
        pos = 0;
        bitbuf = 0;
        bitcnt = 0;
    }

    bool Ensure(int n) {
        while (bitcnt < n) {
            if (pos >= size) return false;
            bitbuf |= static_cast<uint32_t>(data[pos++]) << bitcnt;
            bitcnt += 8;
        }
        return true;
    }

    uint32_t PeekBits(int n) const {
        return bitbuf & ((1u << n) - 1u);
    }

    bool ReadBits(int n, uint32_t& out) {
        if (!Ensure(n)) return false;
        out = bitbuf & ((1u << n) - 1u);
        bitbuf >>= n;
        bitcnt -= n;
        return true;
    }

    void AlignToByte() {
        int drop = bitcnt & 7;
        bitbuf >>= drop;
        bitcnt -= drop;
    }

    bool ReadBytes(uint8_t* dst, size_t n) {
        AlignToByte();
        while (n > 0 && bitcnt >= 8) {
            *dst++ = static_cast<uint8_t>(bitbuf & 0xFFu);
            bitbuf >>= 8;
            bitcnt -= 8;
            n--;
        }
        if (pos + n > size) return false;
        if (n > 0) {
            std::memcpy(dst, data + pos, n);
            pos += n;
        }
        return true;
    }
};

struct HuffTable {
    static constexpr int MAX_BITS = 15;
    static constexpr int MAX_SYMS = 288;
    int count[MAX_BITS + 1]{};
    int symbol[MAX_SYMS]{};
    int numSyms = 0;

    bool Build(const int* lengths, int n) {
        std::memset(count, 0, sizeof(count));
        numSyms = n;
        for (int i = 0; i < n; i++) {
            if (lengths[i] < 0 || lengths[i] > MAX_BITS) return false;
            count[lengths[i]]++;
        }
        if (count[0] == n) return true;

        int left = 1;
        for (int b = 1; b <= MAX_BITS; b++) {
            left <<= 1;
            left -= count[b];
            if (left < 0) return false;
        }

        int offs[MAX_BITS + 1]{};
        for (int b = 1; b < MAX_BITS; b++)
            offs[b + 1] = offs[b] + count[b];

        for (int i = 0; i < n; i++) {
            if (lengths[i] != 0)
                symbol[offs[lengths[i]]++] = i;
        }
        return true;
    }

    bool Decode(BitReader& br, int& symOut) const {
        int code = 0;
        int first = 0;
        int index = 0;
        for (int len = 1; len <= MAX_BITS; len++) {
            if (!br.Ensure(1)) return false;
            code |= static_cast<int>(br.bitbuf & 1u);
            br.bitbuf >>= 1;
            br.bitcnt -= 1;
            int cnt = count[len];
            if (code - cnt < first) {
                symOut = symbol[index + (code - first)];
                return true;
            }
            index += cnt;
            first += cnt;
            first <<= 1;
            code <<= 1;
        }
        return false;
    }
};

inline bool InflateRawDeflate(const uint8_t* src, size_t srcLen, std::vector<uint8_t>& out) {
    static const int lenBase[29] = {
        3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258
    };
    static const int lenExtra[29] = {
        0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0
    };
    static const int distBase[30] = {
        1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,
        1025,1537,2049,3073,4097,6145,8193,12289,16385,24577
    };
    static const int distExtra[30] = {
        0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13
    };
    static const int clOrder[19] = {
        16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15
    };

    BitReader br;
    br.Init(src, srcLen);

    for (;;) {
        uint32_t bfinal = 0, btype = 0;
        if (!br.ReadBits(1, bfinal) || !br.ReadBits(2, btype)) return false;

        if (btype == 0) {
            uint8_t hdr[4];
            if (!br.ReadBytes(hdr, 4)) return false;
            uint16_t len = static_cast<uint16_t>(hdr[0] | (hdr[1] << 8));
            uint16_t nlen = static_cast<uint16_t>(hdr[2] | (hdr[3] << 8));
            if (static_cast<uint16_t>(len ^ 0xFFFFu) != nlen) return false;
            size_t oldSz = out.size();
            out.resize(oldSz + len);
            if (len > 0 && !br.ReadBytes(out.data() + oldSz, len)) return false;
        } else if (btype == 1 || btype == 2) {
            HuffTable litTable, distTable;
            if (btype == 1) {
                int ll[288], dl[32];
                for (int i = 0; i <= 143; i++) ll[i] = 8;
                for (int i = 144; i <= 255; i++) ll[i] = 9;
                for (int i = 256; i <= 279; i++) ll[i] = 7;
                for (int i = 280; i <= 287; i++) ll[i] = 8;
                for (int i = 0; i < 32; i++) dl[i] = 5;
                if (!litTable.Build(ll, 288) || !distTable.Build(dl, 32)) return false;
            } else {
                uint32_t hlit = 0, hdist = 0, hclen = 0;
                if (!br.ReadBits(5, hlit) || !br.ReadBits(5, hdist) || !br.ReadBits(4, hclen)) return false;
                int nlit = static_cast<int>(hlit) + 257;
                int ndist = static_cast<int>(hdist) + 1;
                int ncl = static_cast<int>(hclen) + 4;
                if (nlit > 286 || ndist > 30) return false;

                int clLens[19]{};
                for (int i = 0; i < ncl; i++) {
                    uint32_t v = 0;
                    if (!br.ReadBits(3, v)) return false;
                    clLens[clOrder[i]] = static_cast<int>(v);
                }
                HuffTable clTable;
                if (!clTable.Build(clLens, 19)) return false;

                int total = nlit + ndist;
                int lens[320]{};
                int idx = 0;
                while (idx < total) {
                    int sym = 0;
                    if (!clTable.Decode(br, sym)) return false;
                    if (sym < 16) {
                        lens[idx++] = sym;
                    } else {
                        int rep = 0;
                        int val = 0;
                        uint32_t extra = 0;
                        if (sym == 16) {
                            if (idx == 0 || !br.ReadBits(2, extra)) return false;
                            val = lens[idx - 1];
                            rep = 3 + static_cast<int>(extra);
                        } else if (sym == 17) {
                            if (!br.ReadBits(3, extra)) return false;
                            rep = 3 + static_cast<int>(extra);
                        } else {
                            if (!br.ReadBits(7, extra)) return false;
                            rep = 11 + static_cast<int>(extra);
                        }
                        if (idx + rep > total) return false;
                        for (int k = 0; k < rep; k++) lens[idx++] = val;
                    }
                }
                if (!litTable.Build(lens, nlit) || !distTable.Build(lens + nlit, ndist)) return false;
            }

            for (;;) {
                int sym = 0;
                if (!litTable.Decode(br, sym)) return false;
                if (sym < 256) {
                    out.push_back(static_cast<uint8_t>(sym));
                } else if (sym == 256) {
                    break;
                } else {
                    int lidx = sym - 257;
                    if (lidx < 0 || lidx >= 29) return false;
                    uint32_t lex = 0;
                    if (lenExtra[lidx] > 0 && !br.ReadBits(lenExtra[lidx], lex)) return false;
                    size_t length = static_cast<size_t>(lenBase[lidx] + static_cast<int>(lex));

                    int dsym = 0;
                    if (!distTable.Decode(br, dsym) || dsym < 0 || dsym >= 30) return false;
                    uint32_t dex = 0;
                    if (distExtra[dsym] > 0 && !br.ReadBits(distExtra[dsym], dex)) return false;
                    size_t dist = static_cast<size_t>(distBase[dsym] + static_cast<int>(dex));
                    if (dist == 0 || dist > out.size()) return false;

                    size_t oldSz = out.size();
                    out.resize(oldSz + length);
                    for (size_t k = 0; k < length; k++)
                        out[oldSz + k] = out[oldSz - dist + k];
                }
            }
        } else {
            return false;
        }

        if (bfinal) break;
    }
    return true;
}

inline bool InflateZlibStream(const uint8_t* src, size_t srcLen, std::vector<uint8_t>& out) {
    if (srcLen < 6) return false;
    uint8_t cmf = src[0];
    uint8_t flg = src[1];
    if ((cmf & 0x0F) != 8) return false;
    if (((static_cast<uint16_t>(cmf) << 8) | flg) % 31 != 0) return false;
    size_t off = (flg & 0x20) ? 6 : 2;
    if (off + 4 > srcLen) return false;
    return InflateRawDeflate(src + off, srcLen - off - 4, out);
}

} // namespace detail

// Decompresses DOA6 4-byte-chunked zlib payload ([u32 csize][zlib]...) OR raw single zlib stream.
inline bool DecompressKatanaPayload(const uint8_t* payload, size_t payloadLen, size_t expectedOut, std::vector<uint8_t>& out) {
    out.clear();
    if (expectedOut > 0) out.reserve(expectedOut);
    if (!payload || payloadLen < 6) return false;

    auto isValidZlibHdr = [](const uint8_t* p) -> bool {
        uint8_t cmf = p[0], flg = p[1];
        return (cmf & 0x0F) == 8 && ((static_cast<uint16_t>(cmf) << 8) | flg) % 31 == 0;
    };

    auto tryChunked10 = [&]() -> bool {
        if (payloadLen < 16 || payload[10] != 0x78 || !isValidZlibHdr(payload + 10)) return false;
        out.clear();
        size_t pos = 0;
        while (pos + 10 <= payloadLen) {
            uint16_t csz = static_cast<uint16_t>(payload[pos] | (payload[pos + 1] << 8));
            pos += 10;
            if (csz == 0 || pos + csz > payloadLen) return false;
            if (!detail::InflateZlibStream(payload + pos, csz, out)) return false;
            pos += csz;
            if (expectedOut > 0 && out.size() >= expectedOut) break;
        }
        return expectedOut == 0 || out.size() == expectedOut;
    };

    auto tryChunked4 = [&]() -> bool {
        if (payloadLen < 10 || payload[4] != 0x78 || !isValidZlibHdr(payload + 4)) return false;
        out.clear();
        size_t pos = 0;
        while (pos + 4 <= payloadLen) {
            uint32_t csz = 0;
            std::memcpy(&csz, payload + pos, 4);
            pos += 4;
            if (csz == 0 || pos + csz > payloadLen) return false;
            if (!detail::InflateZlibStream(payload + pos, csz, out)) return false;
            pos += csz;
            if (expectedOut > 0 && out.size() >= expectedOut) break;
        }
        return expectedOut == 0 || out.size() == expectedOut;
    };

    // Prefer 10-byte ZlibExt chunk header when byte[10] is valid zlib (avoids false match if byte[4] of salt == 0x78)
    if (tryChunked10()) return true;
    // 4-byte chunked format used by DOA6 (RdbFile.cpp:1120)
    if (tryChunked4()) return true;

    out.clear();
    if (payload[0] == 0x78 && isValidZlibHdr(payload)) {
        return detail::InflateZlibStream(payload, payloadLen, out);
    }

    return false;
}

} // namespace r30ext
