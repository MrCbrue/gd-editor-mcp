#include "PngEncoder.hpp"

#include "GDObjectCodec.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace editor_mcp {

namespace {

uint32_t crc32Update(uint32_t crc, uint8_t const* data, size_t len) {
    static const std::array<uint32_t, 256> kTable = []() {
        std::array<uint32_t, 256> t{};
        for (uint32_t n = 0; n < 256; ++n) {
            uint32_t c = n;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            }
            t[n] = c;
        }
        return t;
    }();

    uint32_t c = crc ^ 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        c = kTable[(c ^ data[i]) & 0xFFu] ^ (c >> 8);
    }
    return c ^ 0xFFFFFFFFu;
}

uint32_t adler32Compute(uint8_t const* data, size_t len) {
    constexpr uint32_t kMod = 65521u;
    uint32_t s1 = 1u;
    uint32_t s2 = 0u;
    for (size_t i = 0; i < len; ++i) {
        s1 = (s1 + data[i]) % kMod;
        s2 = (s2 + s1) % kMod;
    }
    return (s2 << 16) | s1;
}

void writeBe32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>(v & 0xFF));
}

void appendChunk(std::vector<uint8_t>& png, char const type[4], uint8_t const* data, size_t len) {
    writeBe32(png, static_cast<uint32_t>(len));
    size_t typeOffset = png.size();
    png.insert(png.end(), type, type + 4);
    if (len > 0) {
        png.insert(png.end(), data, data + len);
    }
    uint32_t crc = crc32Update(0, png.data() + typeOffset, 4 + len);
    writeBe32(png, crc);
}

// Bit writer (LSB-first per RFC 1951 deflate specification)
struct BitWriter {
    std::vector<uint8_t> bytes;
    uint32_t bitBuf = 0;
    int bitCount = 0;

    void writeBits(uint32_t value, int nBits) {
        bitBuf |= (value << bitCount);
        bitCount += nBits;
        while (bitCount >= 8) {
            bytes.push_back(static_cast<uint8_t>(bitBuf & 0xFFu));
            bitBuf >>= 8;
            bitCount -= 8;
        }
    }

    // Write Huffman code (MSB-first code reversed into LSB-first stream)
    void writeHuffman(uint32_t code, int nBits) {
        uint32_t rev = 0;
        for (int i = 0; i < nBits; ++i) {
            rev = (rev << 1) | ((code >> i) & 1u);
        }
        writeBits(rev, nBits);
    }

    void flushByte() {
        if (bitCount > 0) {
            bytes.push_back(static_cast<uint8_t>(bitBuf & 0xFFu));
            bitBuf = 0;
            bitCount = 0;
        }
    }
};

void emitFixedLitLen(BitWriter& bw, uint32_t sym) {
    if (sym <= 143) {
        bw.writeHuffman(0x30u + sym, 8);
    } else if (sym <= 255) {
        bw.writeHuffman(0x190u + (sym - 144u), 9);
    } else if (sym <= 279) {
        bw.writeHuffman(sym - 256u, 7);
    } else {
        bw.writeHuffman(0xC0u + (sym - 280u), 8);
    }
}

void emitLength(BitWriter& bw, int length) {
    static constexpr int kLenBase[29] = {
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
        35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
    };
    static constexpr int kLenExtra[29] = {
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
        3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
    };
    int idx = 28;
    for (int i = 0; i < 28; ++i) {
        if (length < kLenBase[i + 1]) {
            idx = i;
            break;
        }
    }
    emitFixedLitLen(bw, static_cast<uint32_t>(257 + idx));
    if (kLenExtra[idx] > 0) {
        bw.writeBits(static_cast<uint32_t>(length - kLenBase[idx]), kLenExtra[idx]);
    }
}

void emitDistance(BitWriter& bw, int dist) {
    static constexpr int kDistBase[30] = {
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
        257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577
    };
    static constexpr int kDistExtra[30] = {
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
        7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
    };
    int idx = 29;
    for (int i = 0; i < 29; ++i) {
        if (dist < kDistBase[i + 1]) {
            idx = i;
            break;
        }
    }
    bw.writeHuffman(static_cast<uint32_t>(idx), 5);
    if (kDistExtra[idx] > 0) {
        bw.writeBits(static_cast<uint32_t>(dist - kDistBase[idx]), kDistExtra[idx]);
    }
}

std::vector<uint8_t> zlibDeflateFixed(uint8_t const* src, size_t len) {
    BitWriter bw;
    bw.bytes.reserve(len / 2 + 64);

    // Zlib header: CMF=0x78 (deflate, 32K window), FLG=0x01 (FCHECK valid, no dict)
    bw.bytes.push_back(0x78);
    bw.bytes.push_back(0x01);

    // Final deflate block with fixed Huffman codes: BFINAL=1, BTYPE=01
    bw.writeBits(1u, 1);
    bw.writeBits(1u, 2);

    // 32K-slot hash table mapping 3-byte hash -> most recent position
    constexpr size_t kHashSize = 1 << 15;
    constexpr size_t kHashMask = kHashSize - 1;
    std::vector<int32_t> head(kHashSize, -1);

    auto hash3 = [&](size_t pos) -> size_t {
        uint32_t v = (static_cast<uint32_t>(src[pos]) << 16) ^
                     (static_cast<uint32_t>(src[pos + 1]) << 8) ^
                     static_cast<uint32_t>(src[pos + 2]);
        return ((v * 2654435761u) >> 17) & kHashMask;
    };

    size_t pos = 0;
    while (pos < len) {
        int bestLen = 0;
        int bestDist = 0;

        if (pos + 3 <= len) {
            size_t h = hash3(pos);
            int32_t cand = head[h];
            head[h] = static_cast<int32_t>(pos);

            if (cand >= 0) {
                size_t dist = pos - static_cast<size_t>(cand);
                if (dist >= 1 && dist <= 32768) {
                    size_t maxMatch = std::min<size_t>(258, len - pos);
                    size_t mlen = 0;
                    while (mlen < maxMatch && src[static_cast<size_t>(cand) + mlen] == src[pos + mlen]) {
                        ++mlen;
                    }
                    if (mlen >= 3) {
                        bestLen = static_cast<int>(mlen);
                        bestDist = static_cast<int>(dist);
                    }
                }
            }
        }

        if (bestLen >= 3) {
            emitLength(bw, bestLen);
            emitDistance(bw, bestDist);
            // Update hash entries inside matched run for better subsequent matches
            size_t endPos = pos + static_cast<size_t>(bestLen);
            for (size_t p = pos + 1; p < endPos && p + 3 <= len; ++p) {
                head[hash3(p)] = static_cast<int32_t>(p);
            }
            pos = endPos;
        } else {
            emitFixedLitLen(bw, src[pos]);
            ++pos;
        }
    }

    // End-of-block symbol 256
    emitFixedLitLen(bw, 256);
    bw.flushByte();

    // Adler-32 checksum (big-endian)
    uint32_t adler = adler32Compute(src, len);
    writeBe32(bw.bytes, adler);
    return bw.bytes;
}

} // namespace

RgbaImage PngEncoder::downsampleRgba(
    uint8_t const* rgba,
    uint32_t srcW,
    uint32_t srcH,
    uint32_t maxW,
    uint32_t maxH,
    bool flipVertical
) {
    RgbaImage out;
    if (!rgba || srcW == 0 || srcH == 0) return out;

    double scale = 1.0;
    if (maxW > 0 && srcW > maxW) {
        scale = std::min(scale, static_cast<double>(maxW) / static_cast<double>(srcW));
    }
    if (maxH > 0 && srcH > maxH) {
        scale = std::min(scale, static_cast<double>(maxH) / static_cast<double>(srcH));
    }

    uint32_t dstW = std::max<uint32_t>(1, static_cast<uint32_t>(std::round(srcW * scale)));
    uint32_t dstH = std::max<uint32_t>(1, static_cast<uint32_t>(std::round(srcH * scale)));
    out.width = dstW;
    out.height = dstH;
    out.pixels.resize(static_cast<size_t>(dstW) * dstH * 4);

    if (dstW == srcW && dstH == srcH) {
        for (uint32_t y = 0; y < dstH; ++y) {
            uint32_t sy = flipVertical ? (srcH - 1 - y) : y;
            std::memcpy(
                out.pixels.data() + static_cast<size_t>(y) * dstW * 4,
                rgba + static_cast<size_t>(sy) * srcW * 4,
                static_cast<size_t>(dstW) * 4
            );
        }
        return out;
    }

    double xRatio = static_cast<double>(srcW) / static_cast<double>(dstW);
    double yRatio = static_cast<double>(srcH) / static_cast<double>(dstH);

    for (uint32_t dy = 0; dy < dstH; ++dy) {
        uint32_t sy0 = static_cast<uint32_t>(std::floor(dy * yRatio));
        uint32_t sy1 = std::min<uint32_t>(srcH, std::max<uint32_t>(sy0 + 1, static_cast<uint32_t>(std::ceil((dy + 1) * yRatio))));

        for (uint32_t dx = 0; dx < dstW; ++dx) {
            uint32_t sx0 = static_cast<uint32_t>(std::floor(dx * xRatio));
            uint32_t sx1 = std::min<uint32_t>(srcW, std::max<uint32_t>(sx0 + 1, static_cast<uint32_t>(std::ceil((dx + 1) * xRatio))));

            uint64_t r = 0, g = 0, b = 0, a = 0;
            uint64_t count = 0;
            for (uint32_t sy = sy0; sy < sy1; ++sy) {
                uint32_t row = flipVertical ? (srcH - 1 - sy) : sy;
                uint8_t const* rowPtr = rgba + static_cast<size_t>(row) * srcW * 4;
                for (uint32_t sx = sx0; sx < sx1; ++sx) {
                    size_t off = static_cast<size_t>(sx) * 4;
                    r += rowPtr[off];
                    g += rowPtr[off + 1];
                    b += rowPtr[off + 2];
                    a += rowPtr[off + 3];
                    ++count;
                }
            }

            size_t dstOff = (static_cast<size_t>(dy) * dstW + dx) * 4;
            out.pixels[dstOff] = static_cast<uint8_t>(r / count);
            out.pixels[dstOff + 1] = static_cast<uint8_t>(g / count);
            out.pixels[dstOff + 2] = static_cast<uint8_t>(b / count);
            out.pixels[dstOff + 3] = static_cast<uint8_t>(a / count);
        }
    }

    return out;
}

std::vector<uint8_t> PngEncoder::encodeRgbaToPng(
    uint8_t const* rgba,
    uint32_t width,
    uint32_t height
) {
    if (!rgba || width == 0 || height == 0) return {};

    // Build filtered scanlines using PNG Filter Type 1 (Sub, bpp=4) for great compression on flat/UI art
    size_t rowBytes = static_cast<size_t>(width) * 4;
    std::vector<uint8_t> filtered;
    filtered.reserve((rowBytes + 1) * height);

    for (uint32_t y = 0; y < height; ++y) {
        filtered.push_back(1); // Sub filter
        uint8_t const* row = rgba + static_cast<size_t>(y) * rowBytes;
        for (size_t x = 0; x < rowBytes; ++x) {
            uint8_t left = (x >= 4) ? row[x - 4] : 0;
            filtered.push_back(static_cast<uint8_t>(row[x] - left));
        }
    }

    auto compressed = zlibDeflateFixed(filtered.data(), filtered.size());

    std::vector<uint8_t> png;
    png.reserve(64 + compressed.size());

    static constexpr uint8_t kSig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    png.insert(png.end(), kSig, kSig + 8);

    std::vector<uint8_t> ihdr;
    ihdr.reserve(13);
    writeBe32(ihdr, width);
    writeBe32(ihdr, height);
    ihdr.push_back(8); // bit depth
    ihdr.push_back(6); // color type RGBA
    ihdr.push_back(0); // compression
    ihdr.push_back(0); // filter
    ihdr.push_back(0); // interlace
    appendChunk(png, "IHDR", ihdr.data(), ihdr.size());

    appendChunk(png, "IDAT", compressed.data(), compressed.size());
    appendChunk(png, "IEND", nullptr, 0);

    return png;
}

std::string PngEncoder::encodeRgbaToBase64Png(
    uint8_t const* rgba,
    uint32_t width,
    uint32_t height
) {
    auto bytes = encodeRgbaToPng(rgba, width, height);
    if (bytes.empty()) return {};
    return GDObjectCodec::base64EncodeBytes(bytes.data(), bytes.size(), false);
}

} // namespace editor_mcp
