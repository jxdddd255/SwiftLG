// Same two-pass exchange and per-group traversal as the frozen slot backend.
// Only independent groups run in parallel; arrays are borrowed from the caller.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <map>
#include <numeric>
#include <thread>
#include <vector>
using I = int32_t;
using L = int64_t;
#include "search_order.hpp"
using Clock = std::chrono::steady_clock;
struct Group {
    std::vector<L> rows;
    std::vector<std::vector<std::pair<L, I>>> slots;
};
#ifdef _WIN32
#define EXPORT extern "C" __declspec(dllexport)
#else
#define EXPORT extern "C"
#endif
EXPORT void optimize_slots(const L *original, const L *xy, const I *cell_index,
                           const I *orientations, I n, double movement_limit,
                           double excess_weight, I *assignment, double *statistics) {
    auto begin = Clock::now();
    std::map<std::array<I, 3>, I> group_numbers;
    std::vector<I> labels(n);
    for (I i = 0; i < n; ++i) {
        std::array<I, 3> key{{cell_index[2*i], cell_index[2*i+1], orientations[i]}};
        auto found = group_numbers.find(key);
        if (found == group_numbers.end())
            found = group_numbers.emplace(key, group_numbers.size()).first;
        labels[i] = found->second;
    }
        I group_count = *std::max_element(labels.begin(), labels.end()) + 1;
        std::vector<std::map<L, std::vector<std::pair<L, I>>>> entries(group_count);
        for (I i = 0; i < n; ++i)
            entries[labels[i]][xy[2 * i + 1]].push_back({xy[2 * i], i});
        std::vector<Group> groups(group_count);
        for (I k = 0; k < group_count; ++k) {
            for (auto &row : entries[k]) {
                std::sort(row.second.begin(), row.second.end());
                groups[k].rows.push_back(row.first);
                groups[k].slots.push_back(std::move(row.second));
            }
        }
        auto distance = [&](I i, I slot) {
            return std::abs(original[2 * i] - xy[2 * slot]) +
                   std::abs(original[2 * i + 1] - xy[2 * slot + 1]);
        };
        std::vector<I> assigned(n), owner(n);
        std::iota(assigned.begin(), assigned.end(), 0);
        owner = assigned;
        std::vector<L> costs(n);
        for (I i = 0; i < n; ++i)
            costs[i] = distance(i, i);
        auto objective = [&](L d) {
            return double(d) + excess_weight * std::max(0., d - movement_limit);
        };
        L before_sum = std::accumulate(costs.begin(), costs.end(), L(0));
        L before_max = *std::max_element(costs.begin(), costs.end()), swaps = 0;
        // Exchanges never cross a compatibility group. Preserve each group's
        // exact descending-cost/ID traversal and run only independent groups in parallel.
        std::vector<std::vector<I>> group_order(group_count);
        for (I i = 0; i < n; ++i) group_order[labels[i]].push_back(i);
        std::vector<L> group_swaps(group_count, 0);
        auto solve_group = [&](I k) {
            auto &order = group_order[k];
            for (I pass = 0; pass < 2; ++pass) {
            // Python's stable descending sort retains increasing IDs on ties.
            std::sort(order.begin(), order.end(),
                      [&](I a, I b) { return costs[a] != costs[b] ? costs[a] > costs[b] : a < b; });
            for (I i : order) {
                if (!costs[i])
                    continue;
                const auto &group = groups[labels[i]];
                I at = std::lower_bound(group.rows.begin(), group.rows.end(), original[2 * i + 1]) -
                       group.rows.begin();
                double best_gain = 0;
                L best_a = 0, best_b = 0;
                I best_j = -1;
                for (I row = std::max(I(0), at - 2); row < std::min(I(group.rows.size()), at + 3); ++row) {
                    const auto &slots = group.slots[row];
                    I pos = std::lower_bound(slots.begin(), slots.end(), original[2 * i],
                                             [](const std::pair<L, I> &p, L x) { return p.first < x; }) -
                            slots.begin();
                    for (I index = std::max(I(0), pos - 2); index < std::min(I(slots.size()), pos + 3);
                         ++index) {
                        I j = owner[slots[index].second];
                        if (i == j)
                            continue;
                        const I u=assigned[i],v=assigned[j];
                        auto x=exchange_slots(xy[2*u],xy[2*v],original[2*i],original[2*j],L(0));
                        L a=std::abs(original[2*i]-x.first)+std::abs(original[2*i+1]-xy[2*v+1]);
                        L b=std::abs(original[2*j]-x.second)+std::abs(original[2*j+1]-xy[2*u+1]);
                        double gain = objective(costs[i]) + objective(costs[j]) - objective(a) - objective(b);
                        if (gain > best_gain && std::max(a, b) <= std::max(costs[i], costs[j])) {
                            best_gain = gain;
                            best_j = j;
                            best_a = a;
                            best_b = b;
                        }
                    }
                }
                if (best_j >= 0) {
                    I j = best_j;
                    std::swap(assigned[i], assigned[j]);
                    owner[assigned[i]] = i;
                    owner[assigned[j]] = j;
                    costs[i] = best_a;
                    costs[j] = best_b;
                    ++group_swaps[k];
                }
            }
        }
        };
        std::vector<I> tasks(group_count);
        std::iota(tasks.begin(), tasks.end(), 0);
        std::sort(tasks.begin(), tasks.end(), [&](I a, I b) {
            return group_order[a].size() > group_order[b].size();
        });
        std::atomic<I> next_group{0};
        auto work = [&]() {
            for (I task = next_group.fetch_add(1); task < group_count; task = next_group.fetch_add(1))
                solve_group(tasks[task]);
        };
        std::vector<std::thread> workers;
        for (I i = 1; i < std::min(I(8), group_count); ++i) workers.emplace_back(work);
        work();
        for (auto &worker : workers) worker.join();
        swaps = std::accumulate(group_swaps.begin(), group_swaps.end(), L(0));
        L after_sum = std::accumulate(costs.begin(), costs.end(), L(0)),
          after_max = *std::max_element(costs.begin(), costs.end()), changed = 0;
        for (I i = 0; i < n; ++i) {
            changed += assigned[i] != i;
        };
    std::copy(assigned.begin(), assigned.end(), assignment);
    statistics[0] = swaps;
    statistics[1] = changed;
    statistics[2] = before_sum;
    statistics[3] = after_sum;
    statistics[4] = before_max;
    statistics[5] = after_max;
    statistics[6] = std::chrono::duration<double>(Clock::now() - begin).count();
}
