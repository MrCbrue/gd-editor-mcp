#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace editor_mcp {

struct RgbaImage {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> pixels; // RGBA8888, row-major top-to-bottom (width * height * 4)
};

class PngEncoder {
public:
    /// Downsamples an RGBA8888 image with box/area averaging to fit within maxWidth x maxHeight.
    static RgbaImage downsampleRgba(
        uint8_t const* rgba,
        uint32_t srcW,
        uint32_t srcH,
        uint32_t maxW,
        uint32_t maxH,
        bool flipVertical = false
    );

    /// Encodes an RGBA8888 image (top-to-bottom rows) to standard compressed PNG bytes.
    /// Pure C++ RFC 1950 + RFC 1951 (fixed-Huffman LZ77 deflate) + PNG Sub filter.
    static std::vector<uint8_t> encodeRgbaToPng(
        uint8_t const* rgba,
        uint32_t width,
        uint32_t height
    );

    static std::string encodeRgbaToBase64Png(
        uint8_t const* rgba,
        uint32_t width,
        uint32_t height
    );
};

} // namespace editor_mcp
