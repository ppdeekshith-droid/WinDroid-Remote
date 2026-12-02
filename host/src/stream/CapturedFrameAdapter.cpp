#include "CapturedFrameAdapter.h"
#include <algorithm>
#include <stdexcept>
#include <vector>

namespace windroid {
namespace {
inline std::uint8_t clampByte(int value) noexcept {
    if (value < 0) return 0;
    if (value > 255) return 255;
    return static_cast<std::uint8_t>(value);
}
}

libwebrtc::scoped_refptr<libwebrtc::RTCVideoFrame> CapturedFrameAdapter::adapt(
    const CpuFrame& frame, std::uint32_t maximum_width, std::uint32_t maximum_height) {
    if (frame.width < 2 || frame.height < 2 || frame.stride < frame.width * 4 ||
        frame.bgra.size() < static_cast<std::size_t>(frame.stride) * frame.height ||
        maximum_width < 2 || maximum_height < 2) {
        throw std::invalid_argument("Invalid BGRA capture frame or output bounds");
    }

    const double scale = std::min(
        1.0,
        std::min(static_cast<double>(maximum_width) / frame.width,
                 static_cast<double>(maximum_height) / frame.height));
    const auto width = std::max(2u, (static_cast<std::uint32_t>(frame.width * scale) & ~1u));
    const auto height = std::max(2u, (static_cast<std::uint32_t>(frame.height * scale) & ~1u));
    const auto chroma_width = width / 2;
    const auto chroma_height = height / 2;

    std::vector<std::uint8_t> y_plane(static_cast<std::size_t>(width) * height);
    std::vector<std::uint8_t> u_plane(static_cast<std::size_t>(chroma_width) * chroma_height);
    std::vector<std::uint8_t> v_plane(u_plane.size());

    // Precalculate row mappings
    std::vector<std::uint32_t> src_x_map(width);
    for (std::uint32_t x = 0; x < width; ++x) {
        src_x_map[x] = std::min(frame.width - 1, x * frame.width / width);
    }

    std::vector<std::uint32_t> src_y_map(height);
    for (std::uint32_t y = 0; y < height; ++y) {
        src_y_map[y] = std::min(frame.height - 1, y * frame.height / height);
    }

    const std::uint8_t* const bgra_data = frame.bgra.data();
    const std::uint32_t stride = frame.stride;
    std::uint8_t* const y_data = y_plane.data();

    #pragma omp parallel for schedule(static)
    for (int y_idx = 0; y_idx < static_cast<int>(height); ++y_idx) {
        const auto y = static_cast<std::uint32_t>(y_idx);
        const std::uint8_t* const src_row = bgra_data + static_cast<std::size_t>(src_y_map[y]) * stride;
        std::uint8_t* const dst_row = y_data + static_cast<std::size_t>(y) * width;
        for (std::uint32_t x = 0; x < width; ++x) {
            const std::uint8_t* const p = src_row + src_x_map[x] * 4;
            const int b = p[0], g = p[1], r = p[2];
            dst_row[x] = clampByte(((66 * r + 129 * g + 25 * b + 128) >> 8) + 16);
        }
    }

    std::vector<std::uint32_t> chroma_x_map(chroma_width);
    for (std::uint32_t cx = 0; cx < chroma_width; ++cx) {
        chroma_x_map[cx] = std::min(frame.width - 2, cx * 2 * frame.width / width);
    }

    std::vector<std::uint32_t> chroma_y_map(chroma_height);
    for (std::uint32_t cy = 0; cy < chroma_height; ++cy) {
        chroma_y_map[cy] = std::min(frame.height - 2, cy * 2 * frame.height / height);
    }

    std::uint8_t* const u_data = u_plane.data();
    std::uint8_t* const v_data = v_plane.data();

    #pragma omp parallel for schedule(static)
    for (int cy_idx = 0; cy_idx < static_cast<int>(chroma_height); ++cy_idx) {
        const auto cy = static_cast<std::uint32_t>(cy_idx);
        const std::uint32_t sy = chroma_y_map[cy];
        const std::uint8_t* const row0 = bgra_data + static_cast<std::size_t>(sy) * stride;
        const std::uint8_t* const row1 = bgra_data + static_cast<std::size_t>(sy + 1) * stride;
        std::uint8_t* const u_row = u_data + static_cast<std::size_t>(cy) * chroma_width;
        std::uint8_t* const v_row = v_data + static_cast<std::size_t>(cy) * chroma_width;

        for (std::uint32_t cx = 0; cx < chroma_width; ++cx) {
            const std::uint32_t sx = chroma_x_map[cx];
            const std::uint8_t* const p00 = row0 + sx * 4;
            const std::uint8_t* const p01 = p00 + 4;
            const std::uint8_t* const p10 = row1 + sx * 4;
            const std::uint8_t* const p11 = p10 + 4;

            const int sum_b = p00[0] + p01[0] + p10[0] + p11[0];
            const int sum_g = p00[1] + p01[1] + p10[1] + p11[1];
            const int sum_r = p00[2] + p01[2] + p10[2] + p11[2];

            const int r = (sum_r + 2) / 4;
            const int g = (sum_g + 2) / 4;
            const int b = (sum_b + 2) / 4;

            u_row[cx] = clampByte(((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128);
            v_row[cx] = clampByte(((112 * r - 94 * g - 18 * b + 128) >> 8) + 128);
        }
    }

    return libwebrtc::RTCVideoFrame::Create(
        static_cast<int>(width), static_cast<int>(height),
        y_plane.data(), static_cast<int>(width),
        u_plane.data(), static_cast<int>(chroma_width),
        v_plane.data(), static_cast<int>(chroma_width));
}
} // namespace windroid
