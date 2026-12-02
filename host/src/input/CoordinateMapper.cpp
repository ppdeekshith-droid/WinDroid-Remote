#include "CoordinateMapper.h"
#include <algorithm>
#include <cmath>

namespace windroid {

CoordinateMapper::CoordinateMapper(std::vector<MonitorInfo> monitors)
    : monitors_(std::move(monitors)) {}

void CoordinateMapper::setMonitors(std::vector<MonitorInfo> monitors) {
    std::lock_guard lock(mutex_);
    monitors_ = std::move(monitors);
}

std::vector<MonitorInfo> CoordinateMapper::monitors() const {
    std::lock_guard lock(mutex_);
    return monitors_;
}

bool CoordinateMapper::mapNormalizedToVirtualDesktop(
    double norm_x,
    double norm_y,
    int monitor_index,
    int& out_pixel_x,
    int& out_pixel_y,
    int& out_abs_x,
    int& out_abs_y) const {

    if (!std::isfinite(norm_x) || !std::isfinite(norm_y)) {
        return false;
    }

    norm_x = std::clamp(norm_x, 0.0, 1.0);
    norm_y = std::clamp(norm_y, 0.0, 1.0);

    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vcx = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int vcy = GetSystemMetrics(SM_CYVIRTUALSCREEN);

    if (vcx <= 0 || vcy <= 0) {
        vx = 0;
        vy = 0;
        vcx = GetSystemMetrics(SM_CXSCREEN);
        vcy = GetSystemMetrics(SM_CYSCREEN);
    }
    if (vcx <= 1) vcx = 2;
    if (vcy <= 1) vcy = 2;

    int mon_left = vx;
    int mon_top = vy;
    int mon_w = vcx;
    int mon_h = vcy;

    {
        std::lock_guard lock(mutex_);
        if (!monitors_.empty()) {
            size_t idx = 0;
            if (monitor_index >= 0 && static_cast<size_t>(monitor_index) < monitors_.size()) {
                idx = static_cast<size_t>(monitor_index);
            } else {
                for (size_t i = 0; i < monitors_.size(); ++i) {
                    if (monitors_[i].primary) {
                        idx = i;
                        break;
                    }
                }
            }
            const auto& m = monitors_[idx];
            mon_left = m.bounds.left;
            mon_top = m.bounds.top;
            mon_w = m.bounds.right - m.bounds.left;
            mon_h = m.bounds.bottom - m.bounds.top;
        }
    }

    if (mon_w <= 0) mon_w = 1;
    if (mon_h <= 0) mon_h = 1;

    out_pixel_x = mon_left + static_cast<int>(std::round(norm_x * (mon_w - 1)));
    out_pixel_y = mon_top + static_cast<int>(std::round(norm_y * (mon_h - 1)));

    double abs_xf = ((out_pixel_x - vx) * 65535.0) / (vcx - 1);
    double abs_yf = ((out_pixel_y - vy) * 65535.0) / (vcy - 1);

    out_abs_x = std::clamp(static_cast<int>(std::round(abs_xf)), 0, 65535);
    out_abs_y = std::clamp(static_cast<int>(std::round(abs_yf)), 0, 65535);

    return true;
}

void CoordinateMapper::mapRelative(
    double dx,
    double dy,
    int& out_dx,
    int& out_dy,
    double scale) const {

    if (!std::isfinite(dx) || !std::isfinite(dy)) {
        out_dx = 0;
        out_dy = 0;
        return;
    }

    out_dx = static_cast<int>(std::round(dx * scale));
    out_dy = static_cast<int>(std::round(dy * scale));
}

} // namespace windroid
