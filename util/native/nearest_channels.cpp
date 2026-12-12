// 为每个单元查询几何距离最近的静态兼容条带，复用输入阶段生成的多行条带。
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <thread>
#include <vector>
#ifdef _WIN32
#define EXPORT_FUNCTION extern "C" __declspec(dllexport)
#else
#define EXPORT_FUNCTION extern "C"
#endif
using Integer = int32_t;
using GroupKey = std::array<Integer, 3>;
constexpr Integer candidate_slots = 16;
struct ChannelRow {
    Integer row;
    Integer max_width = 0;
    std::vector<Integer> ids;
};
struct Choice {
    float distance;
    Integer id;
    bool operator<(const Choice &other) const {
        if (distance != other.distance) return distance < other.distance;
        return id < other.id;
    }
};
// 同一行且同组的条带互不重叠。二分定位后，向两侧扫描的横向距离单调不减。
void query(const std::vector<ChannelRow> &rows, const Integer *table, float x, float y, Integer width,
           float ratio, Integer count, Integer *ids, float *losses) {
    const float infinity = std::numeric_limits<float>::infinity();
    std::array<Choice, candidate_slots> choices;
    choices.fill({infinity, -1});
    auto end = choices.begin() + count;
    auto upper = std::lower_bound(rows.begin(), rows.end(), y,
        [](const ChannelRow &row, float position) { return row.row < position; });
    auto lower = std::make_reverse_iterator(upper);
    while (lower != rows.rend() || upper != rows.end()) {
        float below = lower == rows.rend() ? infinity : y - lower->row;
        float above = upper == rows.end() ? infinity : upper->row - y;
        float dy = std::min(below, above);
        // 纵向位移已经超过第K近距离的后续各行都可以跳过。同距继续比较原条带编号。
        if (dy > (end - 1)->distance) break;
        const ChannelRow &row = below <= above ? *lower++ : *upper++;
        if (row.max_width < width) continue;
        auto split = std::upper_bound(row.ids.begin(), row.ids.end(), x,
            [table](float position, Integer id) { return position < table[9 * id + 3]; });
        auto consider = [&](Integer id, float dx) {
            Choice choice{dx * ratio + dy, id};
            if (choice.distance > (end - 1)->distance) return false;
            const Integer *channel = table + 9 * id;
            if (channel[4] - channel[3] >= width && choice < *(end - 1)) {
                auto position = std::lower_bound(choices.begin(), end, choice);
                std::move_backward(position, end - 1, end);
                *position = choice;
            }
            return true;
        };
        for (auto cursor = std::make_reverse_iterator(split); cursor != row.ids.rend(); ++cursor) {
            float dx = std::max(0.0f, x - float(table[9 * *cursor + 4] - width));
            if (!consider(*cursor, dx)) break;
        }
        for (auto cursor = split; cursor != row.ids.end(); ++cursor) {
            if (!consider(*cursor, float(table[9 * *cursor + 3]) - x)) break;
        }
    }
    for (Integer rank = 0; rank < candidate_slots; ++rank) {
        ids[rank] = choices[rank].id;
        losses[rank] = ids[rank] < 0 ? infinity : 0.0f;
    }
}
// 输入为基线紧凑数组和C×9条带表。按距离、原条带编号输出N×16候选，空槽用-1和无穷。
EXPORT_FUNCTION void find_nearest_channels(const Integer *table, Integer channel_count, const Integer *row_pg,
    const float *cell_xy, const Integer *cell_index, const Integer *templates, Integer cell_count, float ratio,
    Integer count, Integer threads, Integer *ids, float *losses) {
    std::map<GroupKey, std::vector<ChannelRow>> groups;
    for (Integer id = 0; id < channel_count; ++id) {
        const Integer *channel = table + 9 * id;
        Integer row = channel[0], height = channel[1], fence = channel[2];
        auto &rows = groups[{height, fence, height % 2 == 0 ? row_pg[row] : -1}];
        if (rows.empty() || rows.back().row != row) rows.push_back({row});
        auto &entry = rows.back();
        entry.max_width = std::max(entry.max_width, channel[4] - channel[3]);
        entry.ids.push_back(id);
    }
    // 查询期间各线程共享只读索引，写入互不相交的单元范围。
    const auto &index = groups;
    auto process = [&](Integer first, Integer last) {
        for (Integer cell = first; cell < last; ++cell) {
            const Integer *master = templates + 3 * cell_index[2 * cell];
            Integer height = master[1], fence = cell_index[2 * cell + 1];
            const auto &rows = index.at({height, fence, height % 2 == 0 ? master[2] : -1});
            query(rows, table, cell_xy[2 * cell], cell_xy[2 * cell + 1], master[0], ratio, count,
                  ids + candidate_slots * cell, losses + candidate_slots * cell);
        }
    };
    std::vector<std::thread> workers;
    for (Integer rank = 1; rank < threads; ++rank) {
        workers.emplace_back(process, cell_count * rank / threads, cell_count * (rank + 1) / threads);
    }
    process(0, cell_count / threads);
    for (auto &worker : workers) worker.join();
}
