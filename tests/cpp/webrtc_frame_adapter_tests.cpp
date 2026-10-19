#include "stream/CapturedFrameAdapter.h"

#include <cstdio>
#include <stdexcept>
#include <vector>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
}

int main() {
    try {
        windroid::CpuFrame source;
        source.width = 1920;
        source.height = 1080;
        source.stride = source.width * 4;
        source.bgra.assign(static_cast<std::size_t>(source.stride) * source.height, 0);
        for (std::size_t i = 3; i < source.bgra.size(); i += 4) source.bgra[i] = 255;

        auto frame = windroid::CapturedFrameAdapter::adapt(source);
        require(frame != nullptr, "adapter returned a null WebRTC frame");
        require(frame->width() == 1280 && frame->height() == 720, "1920x1080 was not bounded to 720p");
        require(frame->StrideY() >= frame->width(), "invalid luma stride");
        require(frame->StrideU() >= frame->width() / 2, "invalid chroma stride");
        require(frame->DataY()[0] == 16, "black luma conversion is incorrect");
        require(frame->DataU()[0] == 128 && frame->DataV()[0] == 128, "black chroma conversion is incorrect");

        windroid::CpuFrame compact;
        compact.width = 8;
        compact.height = 6;
        compact.stride = compact.width * 4;
        compact.bgra.assign(static_cast<std::size_t>(compact.stride) * compact.height, 255);
        auto compact_frame = windroid::CapturedFrameAdapter::adapt(compact);
        require(compact_frame->width() == 8 && compact_frame->height() == 6, "small frame was unexpectedly scaled");

        bool rejected = false;
        try {
            (void)windroid::CapturedFrameAdapter::adapt(windroid::CpuFrame{});
        } catch (const std::invalid_argument&) {
            rejected = true;
        }
        require(rejected, "invalid capture frame was accepted");
    } catch (const std::exception& error) {
        std::fprintf(stderr, "WebRTC frame adapter test failed: %s\n", error.what());
        return 1;
    }
    return 0;
}
