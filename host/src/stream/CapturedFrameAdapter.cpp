#include "CapturedFrameAdapter.h"
#include <algorithm>
#include <stdexcept>
#include <vector>

namespace windroid {
namespace {
int clampByte(int value) { return std::clamp(value, 0, 255); }

void readBgra(const CpuFrame& frame, std::uint32_t x, std::uint32_t y, int& b, int& g, int& r) {
    const auto* pixel = frame.bgra.data() + static_cast<std::size_t>(y) * frame.stride + x * 4;
    b = pixel[0]; g = pixel[1]; r = pixel[2];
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

    for (std::uint32_t y = 0; y < height; ++y) {
        const auto source_y = std::min(frame.height - 1, y * frame.height / height);
        for (std::uint32_t x = 0; x < width; ++x) {
            const auto source_x = std::min(frame.width - 1, x * frame.width / width);
            int b{}, g{}, r{};
            readBgra(frame, source_x, source_y, b, g, r);
            y_plane[static_cast<std::size_t>(y) * width + x] =
                static_cast<std::uint8_t>(clampByte(((66 * r + 129 * g + 25 * b + 128) >> 8) + 16));
        }
    }

    for (std::uint32_t cy = 0; cy < chroma_height; ++cy) {
        const auto source_y = std::min(frame.height - 2, cy * 2 * frame.height / height);
        for (std::uint32_t cx = 0; cx < chroma_width; ++cx) {
            const auto source_x = std::min(frame.width - 2, cx * 2 * frame.width / width);
            int sum_r = 0, sum_g = 0, sum_b = 0;
            for (std::uint32_t dy = 0; dy < 2; ++dy) {
                for (std::uint32_t dx = 0; dx < 2; ++dx) {
                    int b{}, g{}, r{};
                    readBgra(frame, source_x + dx, source_y + dy, b, g, r);
                    sum_b += b; sum_g += g; sum_r += r;
                }
            }
            const int r = (sum_r + 2) / 4, g = (sum_g + 2) / 4, b = (sum_b + 2) / 4;
            const auto index = static_cast<std::size_t>(cy) * chroma_width + cx;
            u_plane[index] = static_cast<std::uint8_t>(clampByte(((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128));
            v_plane[index] = static_cast<std::uint8_t>(clampByte(((112 * r - 94 * g - 18 * b + 128) >> 8) + 128));
        }
    }

    return libwebrtc::RTCVideoFrame::Create(
        static_cast<int>(width), static_cast<int>(height),
        y_plane.data(), static_cast<int>(width),
        u_plane.data(), static_cast<int>(chroma_width),
        v_plane.data(), static_cast<int>(chroma_width));
}
} // namespace windroid
