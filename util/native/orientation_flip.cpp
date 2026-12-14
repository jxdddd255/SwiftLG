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
EXPORT void refine_pins(const Cell *cells, int n, const L *pins, int np, const L *fixed, int nf,
                        int masters, int rows, L origin_x, L origin_y, L pitch, L row_height,
                        double limit, int mode, double pin_weight, int threads, L *poses, L *stats) {
    std::vector<std::vector<const L *>> master_pins(masters), row_obstacles(rows);
    L margin = 0, max_height = 0;
    for (int i = 0; i < np; ++i) {
        const L *p = pins + 8 * i;
        master_pins[p[0]].push_back(p);
        margin = std::max({margin, std::abs(p[5]), std::abs(p[7])});
    }
    std::vector<std::vector<int>> row_cells(rows);
    std::vector<std::vector<int>> by_start_row(rows);
    for (int i = 0; i < n; ++i) {
        const auto &c = cells[i];
        poses[2 * i] = c.x;
        poses[2 * i + 1] = c.orientation;
        max_height = std::max(max_height, c.height);
        if (mode == 0) by_start_row[c.row].push_back(i);
        else for (L y = c.row; y < c.row + c.height; ++y) row_cells[y].push_back(i);
    }
    std::vector<std::array<int, 4>> left(n), right(n);
    for (int y = 0; y < rows; ++y) {
        auto &ids = row_cells[y];
        std::sort(ids.begin(), ids.end(), [&](int a, int b) { return cells[a].x < cells[b].x; });
        for (size_t j = 0; j < ids.size(); ++j) {
            int i = ids[j];
            left[i][y - cells[i].row] = j ? ids[j - 1] : -1;
            right[i][y - cells[i].row] = j + 1 < ids.size() ? ids[j + 1] : -1;
        }
        L bottom = origin_y + y * row_height;
        for (int j = 0; j < nf; ++j) {
            const L *q = fixed + 8 * j;
            if (q[3] < bottom + max_height * row_height + margin && q[5] > bottom - margin)
                row_obstacles[y].push_back(q);
        }
    }
    std::vector<std::map<std::pair<L, L>, std::vector<Point>>> profiles(rows);
    auto profile = [&](const Cell &c, L o) -> const std::vector<Point> & {
        auto entry = profiles[c.row].emplace(std::make_pair(c.master, o), std::vector<Point>());
        if (entry.second)
            entry.first->second = risk_profile(c, o, origin_x, origin_y + c.row * row_height, pitch,
                                              row_height, master_pins[c.master], row_obstacles[c.row]);
        return entry.first->second;
    };

    auto optimize_cell = [&](int i, L *totals) {
        const auto &c = cells[i];
        const auto &initial = profile(c, c.orientation);
        int before = risk_at(initial, c.x);
        totals[0] += before;
        totals[1] += before;
        if (!before)
            return;
        L lo = c.x, hi = c.x;
        if (mode != 0) {
            // 只在原通道、原左右顺序内寻找16个site以内的合法位置。
            lo = std::max(c.left, c.x - 16);
            hi = std::min(c.right, c.x + 16);
            for (L y = 0; y < c.height; ++y) {
                int a = left[i][y], b = right[i][y];
                if (a >= 0) lo = std::max(lo, poses[2 * a] + cells[a].width);
                if (b >= 0) hi = std::min(hi, poses[2 * b] - c.width);
            }
        }
        auto displacement = [&](L x) {
            return double(std::abs(origin_x + x * pitch - c.gx) +
                          std::abs(origin_y + c.row * row_height - c.gy)) / row_height;
        };
        auto cost = [&](L x, int pins_hit) {
            double d = displacement(x);
            return d + 16 * std::max(0., d - limit) + pin_weight * pins_hit;
        };
        L best_x = c.x, best_o = c.orientation;
        int best_count = before;
        double best_cost = cost(c.x, before);
        auto consider = [&](L o, const std::vector<Point> &risk) {
            for (L x = lo; x <= hi; ++x) {
                const int hit = risk_at(risk, x);
                const double value = cost(x, hit);
                bool better = pin_weight >= 0 ? value < best_cost - 1e-10 :
                              hit < best_count || (hit == best_count && hit < before && value < best_cost - 1e-10);
                if (better) {
                    best_x = x;
                    best_o = o;
                    best_count = hit;
                    best_cost = value;
                }
            }
        };
        consider(c.orientation, initial);
        if (mode != 1 && c.can_mirror)
            consider(c.orientation ^ 2, profile(c, c.orientation ^ 2));
        poses[2 * i] = best_x;
        poses[2 * i + 1] = best_o;
        totals[1] += best_count - before;
        totals[2] += best_o != c.orientation;
        totals[3] += best_x != c.x;
    };
    if (mode != 0) {
        for (int i = 0; i < n; ++i) optimize_cell(i, stats);
        return;
    }
    // 镜像不动几何。每个起始行由一个工作线程独占，缓存与输出均不共享写入。
    std::vector<std::array<L, 4>> row_stats(rows);
    std::atomic<int> next_row{0};
    auto work = [&]() {
        for (int row = next_row.fetch_add(1); row < rows; row = next_row.fetch_add(1))
            for (int i : by_start_row[row]) optimize_cell(i, row_stats[row].data());
    };
    std::vector<std::thread> workers;
    for (int i = 1; i < threads; ++i) workers.emplace_back(work);
    work();
    for (auto &worker : workers) worker.join();
    for (const auto &part : row_stats)
        for (int i = 0; i < 4; ++i) stats[i] += part[i];
}
