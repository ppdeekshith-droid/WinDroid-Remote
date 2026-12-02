#pragma once

#include "capture/MonitorEnumerator.h"
#include <mutex>
#include <vector>

namespace windroid {

class CoordinateMapper {
public:
    CoordinateMapper() = default;
    explicit CoordinateMapper(std::vector<MonitorInfo> monitors);

    void setMonitors(std::vector<MonitorInfo> monitors);
    std::vector<MonitorInfo> monitors() const;

    // Maps normalized [0.0, 1.0] coordinates to absolute virtual desktop coordinates (0..65535)
    // and returns the target pixel coordinates.
    bool mapNormalizedToVirtualDesktop(
        double norm_x,
        double norm_y,
        int monitor_index,
        int& out_pixel_x,
        int& out_pixel_y,
        int& out_abs_x,
        int& out_abs_y) const;

    // Maps relative touchpad deltas with sensitivity/scaling
    void mapRelative(
        double dx,
        double dy,
        int& out_dx,
        int& out_dy,
        double scale = 1.0) const;

private:
    mutable std::mutex mutex_;
    std::vector<MonitorInfo> monitors_;
};

} // namespace windroid
