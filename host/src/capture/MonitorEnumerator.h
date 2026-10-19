#pragma once
#include <windows.h>
#include <string>
#include <vector>
namespace windroid {
struct MonitorInfo {
    HMONITOR handle{};
    RECT bounds{}, workArea{};
    bool primary{};
    std::wstring deviceName;
};
std::vector<MonitorInfo> enumerateMonitors();
} // namespace windroid
