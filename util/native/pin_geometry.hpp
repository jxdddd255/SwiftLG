#include "cxx14_compat.hpp"
// 同行合法位置上的引脚软约束试验。所有坐标/矩形为半DBU，站点与行号除外。
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <map>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>
#ifdef _WIN32
#define EXPORT extern "C" __declspec(dllexport)
#else
#define EXPORT extern "C"
#endif
using L = int64_t;
using Point = std::pair<L, int>;
struct Cell {
    L x, row, master, width, height, orientation, can_mirror, left, right, gx, gy;
};
L floor_div(L value, L pitch) {
    return value / pitch - (value % pitch < 0);
}
// 按引脚并集生成站点事件。短路和接入作用于同一引脚时也只加一次。
std::vector<Point> risk_profile(const Cell &cell, L orientation, L origin_x, L y,
                                L pitch, L row_height, const std::vector<const L *> &pins,
                                const std::vector<const L *> &obstacles) {
    std::vector<Point> events;
    for (size_t i = 0; i < pins.size();) {
        const L number = pins[i][1];
        std::vector<std::pair<L, L>> intervals;
        while (i < pins.size() && pins[i][1] == number) {
            const L *p = pins[i++];
            L l = p[4], b = p[5], r = p[6], t = p[7];
            if (orientation & 2) {
                l = cell.width * pitch - p[6];
                r = cell.width * pitch - p[4];
            }
            if (orientation & 1) {
                b = cell.height * row_height - p[7];
                t = cell.height * row_height - p[5];
            }
            for (const L *q : obstacles) {
                if ((q[1] != p[3] && q[1] != p[3] + 1) || q[3] >= y + t || q[5] <= y + b)
                    continue;
                L first = floor_div(q[2] - r - origin_x, pitch) + 1;
                L last = floor_div(q[4] - l - origin_x - 1, pitch);
                if (first <= last)
                    intervals.emplace_back(first, last + 1);
            }
        }
        std::sort(intervals.begin(), intervals.end());
        for (size_t j = 0; j < intervals.size();) {
            L start = intervals[j].first, end = intervals[j++].second;
            while (j < intervals.size() && intervals[j].first <= end)
                end = std::max(end, intervals[j++].second);
            events.emplace_back(start, 1);
            events.emplace_back(end, -1);
        }
    }
    std::sort(events.begin(), events.end());
    std::vector<Point> profile;
    int total = 0;
    for (size_t i = 0; i < events.size();) {
        L x = events[i].first;
        while (i < events.size() && events[i].first == x)
            total += events[i++].second;
        profile.emplace_back(x, total);
    }
    return profile;
}
int risk_at(const std::vector<Point> &profile, L x) {
    auto next = std::upper_bound(profile.begin(), profile.end(), x,
                                 [](L value, const Point &point) { return value < point.first; });
    return next == profile.begin() ? 0 : std::prev(next)->second;
}
// cells[N,11]按写DEF的可移动单元次序。poses[N,2]返回站点x与朝向。
// mode=0仅镜像，1仅平移，2两者。pin_weight<0时优先严格减少违规引脚数。
