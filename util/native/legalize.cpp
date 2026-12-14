#include "cxx14_compat.hpp"
// 当前基线FAST-order-refine；删去自测、重复校验，保留求解主流程。
// Whole-cell fixed-charge approximation on the frozen FAST source model.
#include <lemon/smart_graph.h>
#include <lemon/network_simplex.h>
#include <algorithm>
#include <atomic>
#include <exception>
#include <thread>
#include <climits>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <numeric>
#include <queue>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#pragma comment(lib, "psapi.lib")
struct rusage {
    long long ru_maxrss;
};
constexpr int RUSAGE_SELF = 0;
int getrusage(int, rusage *r) {
    PROCESS_MEMORY_COUNTERS p{};
    GetProcessMemoryInfo(GetCurrentProcess(), &p, sizeof(p));
    r->ru_maxrss = p.PeakWorkingSetSize / 1024;
    return 0;
}
#else
#include <sys/resource.h>
#endif
using Clock = std::chrono::steady_clock;
using I = int32_t;
using L = long long;
using Key = std::pair<double, I>;
// Network score-loss coefficient remains exactly one. These are relative
// physical-cost weights; constraints and the event/search budgets are unchanged.
double excess_weight = 0;
double height_weights[5] = {1,1,1,1,1};
// 位移单位统一为行高；不是硬上限，也不按案例或单元宽度分支。
double movement_cost(double d, double limit, int height) {
    return height_weights[height]*d + (limit > 0 ? excess_weight * std::max(0., d - limit) : 0.);
}
double distance_weight = .02;
double congestion_weight = .002;
double activation_weight = .01;
double eviction_weight = .02;
double eviction_count_weight = .25;
I solver_threads = 1;
double order_anchor_fraction = .5;
bool joint_near_rescue = false;
double elapsed(Clock::time_point t) { return std::chrono::duration<double>(Clock::now() - t).count(); }
bool simplify_flow = false;
bool reduce_constraints = false;
const char *flow_profile_path = nullptr;
I flow_round = 0;
struct FlowSample {
    I round, cells, arcs;
    double seconds;
};
void need(bool ok, const char *message) {
    if (!ok)
        throw std::runtime_error(message);
}
struct Times {
    double load = 0, channels = 0, mock = 0, activation = 0, initial_check = 0, witness = 0, candidate = 0,
           dp = 0, plan = 0, links = 0, incremental = 0, flow_build = 0, flow_solve = 0, final_check = 0,
           core_seed = 0, joint_build = 0, joint_solve = 0;
    L flow_calls = 0, spacing_arcs = 0;
    std::vector<FlowSample> flow_samples;
};
struct Counts {
    L events = 0, moves = 0, distinct = 0, dp_calls = 0, dp_states = 0, candidates = 0, plans = 0,
      transfers = 0, relaxed = 0, witness_cells = 0, exhausted = 0, higher = 0, initial_bad = 0,
      final_bad = 0, max_pending = 0, partial_batches = 0, proven_first = 0, joint_lp_calls = 0,
      joint_removed = 0, joint_partial = 0, whole_rounds = 0, whole_selected_round = 0,
      whole_initial_charge = 0, whole_selected_charge = 0, whole_high_sites = 0, whole_selected_partial = 0,
      cost_cache_builds = 0, expanded_options = 0;
    bool budget = false;
};
template <class T> std::vector<T> npy(const std::string &path, const char *dtype) {
    std::ifstream f(path, std::ios::binary);
    need(bool(f), "Cannot open numeric input");
    char head[10];
    f.read(head, 10);
    unsigned n = static_cast<unsigned char>(head[8]) + 256 * static_cast<unsigned char>(head[9]);
    std::string header(n, ' ');
    f.read(&header[0], n);
    auto start = f.tellg();
    f.seekg(0, std::ios::end);
    size_t bytes = static_cast<size_t>(f.tellg() - start);
    f.seekg(start);
    std::vector<T> a(bytes / sizeof(T));
    f.read(reinterpret_cast<char *>(a.data()), bytes);
    return a;
}
double json_number(const std::string &text, const std::string &key) {
    auto p = text.find('"' + key + '"');
    p = text.find(':', p);
    return std::strtod(text.c_str() + p + 1, nullptr);
}
// 单元：w为site宽度，h为行高倍数，pg为底部供电极性；gx/gy为GP位置，anchor为横向DBU。
struct Cell {
    I w, h, pg, region;
    double gx, gy;
    L anchor;
};
// 资源：某一物理行、某一围栏内的连续可放置半开区间。
struct Resource {
    I row, region, left, right;
};
struct Channel {
    I row, h, region, left, right;
    std::array<I, 4> resources{{-1, -1, -1, -1}};
};
struct Scene {
    I rows = 0, pitch = 200, height = 2000;
    double rho = .1;
    double movement_limit = -1;
    std::vector<double> horizontal_budget;
    I origin_y = 0;
    std::vector<I> original_xy;
    std::vector<Cell> cells;
    std::vector<Resource> resources;
    std::vector<std::vector<I>> by_row;
    std::vector<I> pg;
    // 表值是最小间距site数；边类型是单元模板的类别，不送入网络。
    std::vector<I> edge_types, edge_spacing, row_mirror;
    I edge_type_count = 0;
    double edge_weight = 0;
};
Scene load_scene(const std::string &root) {
    Scene s;
    auto height_values = npy<double>(root + "/height_weights.npy", "<f8");
    for (int h=1; h<=4; ++h) height_weights[h]=height_values[h];
    auto index = npy<I>(root + "/cell_index.npy", "<i4"), types = npy<I>(root + "/templates.npy", "<i4"),
         orig = npy<I>(root + "/original_xy.npy", "<i4"), strips = npy<I>(root + "/strips.npy", "<i4"),
         ptr = npy<I>(root + "/row_ptr.npy", "<i4");
    auto xy = npy<float>(root + "/cell_xy.npy", "<f4");
    s.pg = npy<I>(root + "/row_pg.npy", "<i4");
    s.edge_types = npy<I>(root + "/edge_types.npy", "<i4");
    s.edge_spacing = npy<I>(root + "/edge_spacing.npy", "<i4");
    s.row_mirror = npy<I>(root + "/row_mirror.npy", "<i4");
    s.edge_type_count = I(std::sqrt(double(s.edge_spacing.size())));
    s.rows = ptr.size() - 1;
    s.by_row.resize(s.rows);
    std::ifstream in(root + "/metadata.json");
    std::string meta((std::istreambuf_iterator<char>(in)), {});
    s.pitch = json_number(meta, "pitch_dbu");
    s.height = json_number(meta, "row_height_dbu");
    s.rho = double(s.pitch) / s.height;
    s.movement_limit = json_number(meta, "maximum_movement_rows");
    auto origin = meta.find("[", meta.find("\"origin\""));
    I origin_x = std::strtol(meta.c_str() + origin + 1, nullptr, 10);
    s.origin_y = std::strtol(meta.c_str() + meta.find(',', origin) + 1, nullptr, 10);
    for (I r = 0; r < s.rows; ++r)
        for (I j = ptr[r]; j < ptr[r + 1]; ++j) {
            s.by_row[r].push_back(s.resources.size());
            s.resources.push_back({r, strips[3 * j], strips[3 * j + 1], strips[3 * j + 2]});
        }
    for (size_t i = 0; i < index.size() / 2; ++i) {
        I m = index[2 * i];
        s.cells.push_back({types[3 * m], types[3 * m + 1], types[3 * m + 2], index[2 * i + 1], xy[2 * i],
                           xy[2 * i + 1], orig[2 * i] - origin_x});
    }
    s.original_xy = std::move(orig);
    return s;
}
struct ChannelTable {
    std::vector<Channel> all;
    std::vector<std::vector<I>> at;
    explicit ChannelTable(const Scene &s) : at(5 * s.rows) {
        for (I row = 0; row < s.rows; ++row) {
            std::vector<Channel> spans;
            for (I id : s.by_row[row]) {
                auto r = s.resources[id];
                Channel c{row, 1, r.region, r.left, r.right};
                c.resources[0] = id;
                spans.push_back(c);
            }
            for (I h = 1; h <= 4 && row + h <= s.rows; ++h) {
                for (auto c : spans) {
                    c.h = h;
                    at[h * s.rows + row].push_back(all.size());
                    all.push_back(c);
                }
                if (h == 4 || row + h >= s.rows)
                    break;
                std::vector<Channel> next;
                size_t a = 0, b = 0;
                auto &rr = s.by_row[row + h];
                while (a < spans.size() && b < rr.size()) {
                    auto c = spans[a];
                    auto r = s.resources[rr[b]];
                    if (c.region < r.region) {
                        ++a;
                        continue;
                    }
                    if (c.region > r.region) {
                        ++b;
                        continue;
                    }
                    I l = std::max(c.left, r.left), u = std::min(c.right, r.right);
                    if (l < u) {
                        c.left = l;
                        c.right = u;
                        c.resources[h] = rr[b];
                        next.push_back(c);
                    }
                    if (spans[a].right < r.right)
                        ++a;
                    else
                        ++b;
                }
                spans.swap(next);
            }
        }
    }
    I find(const Scene &s, const Cell &c, I row) const {
        if (row < 0 || row + c.h > s.rows || (c.h % 2 == 0 && s.pg[row] != c.pg))
            return -1;
        I best = -1;
        double cost = 1e100;
        for (I k : at[c.h * s.rows + row]) {
            auto a = all[k];
            if (a.region != c.region || a.right - a.left < c.w)
                continue;
            double d = std::abs(std::max(double(a.left), std::min(c.gx, double(a.right - c.w))) - c.gx);
            if (d < cost) {
                cost = d;
                best = k;
            }
        }
        return best;
    }
};
constexpr I CANDIDATES = 16;
struct Predictions {
    std::vector<std::array<I, CANDIDATES>> ids;
    std::vector<std::array<double, CANDIDATES>> loss;
    L perturbed = 0;
};
struct Move {
    I cell, rank;
    double base;
};
struct Option {
    I cell, rank, width;
    double cost;
};
// 顺序与容量图：维护各物理行中的先后关系、负载和最早可行横坐标。
struct Graph {
    const Scene &s;
    const ChannelTable &t;
    const Predictions &p;
    Times &times;
    Counts &counts;
    std::vector<I> rank, lower, upper, earliest, parent;
    std::vector<double> key;
    std::vector<std::array<I, 4>> prev, next;
    std::vector<unsigned char> active, moved;
    std::vector<std::set<Key>> members;
    std::vector<I> load;
    std::queue<I> pending;
    std::vector<unsigned char> queued;
    std::vector<Key> heap;
    std::vector<unsigned char> in_heap;
    I stage = 4;
    std::vector<I> source_removed;
    bool source_ready = false;
    Graph(const Scene &s_, const ChannelTable &t_, const Predictions &p_, Times &a, Counts &b)
        : s(s_), t(t_), p(p_), times(a), counts(b), rank(s.cells.size(), 0), lower(rank.size()),
          upper(rank.size()), earliest(rank.size()), parent(rank.size(), -1), key(rank.size()),
          prev(rank.size()), next(rank.size()), active(rank.size(), 0), moved(rank.size(), 0),
          members(s.resources.size()), load(members.size(), 0), queued(members.size() + rank.size(), 0),
          in_heap(rank.size(), 0) {
        for (size_t i = 0; i < rank.size(); ++i) {
            bounds(i);
            prev[i].fill(-1);
            next[i].fill(-1);
            earliest[i] = lower[i];
        }
    }
    const Channel &channel(I i) const { return t.all[p.ids[i][rank[i]]]; }
    void bounds(I i) {
        auto a = channel(i);
        lower[i] = a.left;
        upper[i] = a.right - s.cells[i].w;
        key[i] = std::max(double(lower[i]), std::min(s.cells[i].gx, double(upper[i]))) + s.cells[i].w * order_anchor_fraction;
    }
    I slot(I cell, I resource) const {
        auto c = channel(cell);
        for (I j = 0; j < c.h; ++j)
            if (c.resources[j] == resource)
                return j;
        throw std::runtime_error("Missing resource link");
    }
    void enqueue(I item) {
        if (!queued[item]) {
            queued[item] = 1;
            pending.push(item);
            counts.max_pending = std::max(counts.max_pending, L(pending.size()));
        }
    }
    void queue_overloaded_resource(I r) {
        if (load[r] > s.resources[r].right - s.resources[r].left)
            enqueue(r);
    }
    void queue_infeasible_cell(I i) {
        if (active[i] && earliest[i] > upper[i])
            enqueue(members.size() + i);
    }
    void seed(I i) {
        if (i < 0 || !active[i] || in_heap[i])
            return;
        in_heap[i] = 1;
        heap.emplace_back(key[i], i);
        std::push_heap(heap.begin(), heap.end(), std::greater<Key>());
    }
    void insert(I i, bool update) {
        auto c = channel(i);
        active[i] = 1;
        for (I k = 0; k < c.h; ++k) {
            I r = c.resources[k];
            auto &set = members[r];
            auto right = set.lower_bound({key[i], i});
            I b = right == set.end() ? -1 : right->second,
              a = right == set.begin() ? -1 : std::prev(right)->second;
            prev[i][k] = a;
            next[i][k] = b;
            if (a >= 0)
                next[a][slot(a, r)] = i;
            if (b >= 0)
                prev[b][slot(b, r)] = i;
            set.emplace_hint(right, key[i], i);
            load[r] += s.cells[i].w;
            if (update) {
                seed(b);
                queue_overloaded_resource(r);
            }
        }
        if (update)
            seed(i);
    }
    void remove(I i) {
        auto c = channel(i);
        for (I k = 0; k < c.h; ++k) {
            I r = c.resources[k], a = prev[i][k], b = next[i][k];
            if (a >= 0)
                next[a][slot(a, r)] = b;
            if (b >= 0)
                prev[b][slot(b, r)] = a;
            members[r].erase({key[i], i});
            load[r] -= s.cells[i].w;
            seed(b);
            queue_overloaded_resource(r);
        }
        prev[i].fill(-1);
        next[i].fill(-1);
    }
    I value(I i) {
        I result = lower[i], pred = -1;
        for (I j = 0; j < s.cells[i].h; ++j) {
            I a = prev[i][j];
            if (a >= 0 && earliest[a] + s.cells[a].w > result) {
                result = earliest[a] + s.cells[a].w;
                pred = a;
            }
        }
        parent[i] = pred;
        return result;
    }
    void propagate_all(bool queue) {
        std::vector<Key> ordered;
        for (size_t i = 0; i < rank.size(); ++i)
            if (active[i])
                ordered.emplace_back(key[i], i);
        std::sort(ordered.begin(), ordered.end());
        for (auto q : ordered)
            earliest[q.second] = value(q.second);
        if (queue) {
            for (size_t r = 0; r < members.size(); ++r)
                queue_overloaded_resource(r);
            for (auto q : ordered)
                queue_infeasible_cell(q.second);
        }
    }
    void apply(const std::vector<Move> &batch) {
        auto start = Clock::now();
        for (auto m : batch)
            remove(m.cell);
        for (auto m : batch) {
            I i = m.cell;
            rank[i] = m.rank;
            bounds(i);
            insert(i, true);
            ++counts.moves;
            if (!moved[i]) {
                moved[i] = 1;
                ++counts.distinct;
            }
            if (s.cells[i].h > stage)
                ++counts.higher;
        }
        times.links += elapsed(start);
        start = Clock::now();
        while (!heap.empty()) {
            std::pop_heap(heap.begin(), heap.end(), std::greater<Key>());
            auto entry = heap.back();
            I i = entry.second;
            heap.pop_back();
            in_heap[i] = 0;
            if (entry.first != key[i]) {
                seed(i);
                continue;
            }
            I e = value(i);
            ++counts.relaxed;
            if (e != earliest[i]) {
                earliest[i] = e;
                for (I k = 0; k < s.cells[i].h; ++k)
                    seed(next[i][k]);
            }
            queue_infeasible_cell(i);
        }
        times.incremental += elapsed(start);
    }
    I bad_count() const {
        I n = 0;
        for (size_t i = 0; i < rank.size(); ++i)
            if (active[i] && earliest[i] > upper[i])
                ++n;
        return n;
    }
};
// Each cell contributes at most one alternative. Saturation gives a small
// minimum-cost covering knapsack, exact for the shortlisted cells and demand.
// 给定带成本的整单元候选和待释放宽度，DP寻找低成本覆盖组合。
std::vector<Move> cover(const std::vector<Option> &options, I demand, Counts &count) {
    ++count.dp_calls;
    if (options.empty())
        return {};
    I scale = 0;
    for (auto option : options) {
        I x = scale, y = option.width;
        while (y) {
            I next = x % y;
            x = y;
            y = next;
        }
        scale = x;
    }
    I target = (demand + scale - 1) / scale, n = target + 1;
    std::vector<I> best;
    for (I j = 0; j < I(options.size()); ++j) {
        if (best.empty() || options[best.back()].cell != options[j].cell)
            best.push_back(j);
        else {
            if (options[j].cost < options[best.back()].cost)
                best.back() = j;
        }
    }
    const double inf = 1e100;
    std::vector<double> cost(n, inf);
    cost[0] = 0;
    std::vector<I> choice(best.size() * n, -1), from(best.size() * n);
    for (size_t g = 0; g < best.size(); ++g) {
        auto next = cost;
        I j = best[g];
        for (I v = 0; v < n; ++v)
            from[g * n + v] = v;
        for (I v = 0; v < n; ++v)
            if (cost[v] < inf) {
                I q = std::min(target, v + options[j].width / scale);
                ++count.dp_states;
                double c = cost[v] + options[j].cost;
                if (c < next[q]) {
                    next[q] = c;
                    choice[g * n + q] = j;
                    from[g * n + q] = v;
                }
            }
        cost.swap(next);
    }
    if (cost[target] >= inf)
        return {};
    std::vector<Move> answer;
    I v = target;
    for (I g = best.size() - 1; g >= 0; --g) {
        I j = choice[g * n + v];
        if (j >= 0)
            answer.push_back({options[j].cell, options[j].rank, options[j].cost});
        v = from[g * n + v];
    }
    return answer;
}
bool contains(const Channel &c, I resource) {
    for (I k = 0; k < c.h; ++k)
        if (c.resources[k] == resource)
            return true;
    return false;
}
double distance(const Scene &s, I i, const Channel &c) {
    auto a = s.cells[i];
    return std::abs(c.row - a.gy) +
           s.rho * std::abs(std::max(double(c.left), std::min(a.gx, double(c.right - a.w))) - a.gx);
}
// All-height temporary compression is a source-side planning relaxation.
// Every selected cell is removed at its ORIGINAL width before reinsertion.
// All paths are represented; height priority is soft and finite.
struct SourcePlan {
    std::vector<I> removed, compression;
    L objective = 0;
};
bool enable_source_plan = false;
// Exact series reduction of each single-height run between multi-row anchors.
// The dual arc slopes retain the individual per-site prices. Original cell
// widths and all cross-row anchor variables remain unchanged.
// 联合源压缩LP：求出需要迁出的单元，避免逐个盲目尝试。
SourcePlan compression_plan(Graph &g, const std::vector<L> &price) {
    auto begin = Clock::now();
    using Digraph = lemon::SmartDigraph;
    Digraph network;
    std::vector<Digraph::Node> nodes{network.addNode()};
    I n = g.s.cells.size();
    std::vector<I> left_node(n, -1), right_node(n, -1);
    L hard = 1;
    for (I i = 0; i < n; ++i)
        hard += price[i];
    for (I i = 0; i < n; ++i) {
        if (g.s.cells[i].h == 1)
            continue;
        left_node[i] = I(nodes.size());
        nodes.push_back(network.addNode());
        right_node[i] = I(nodes.size());
        nodes.push_back(network.addNode());
    }
    Digraph::ArcMap<L> capacity(network), cost(network);
    Digraph::NodeMap<L> supply(network, 0);
    auto add = [&](I a, I b, L c, L cap) {
        auto edge = network.addArc(nodes[a], nodes[b]);
        capacity[edge] = cap;
        cost[edge] = c;
    };
    for (I i = 0; i < n; ++i)
        if (left_node[i] >= 0) {
            I a = left_node[i], b = right_node[i], w = g.s.cells[i].w;
            add(0, a, -g.lower[i], hard);
            add(b, 0, L(g.upper[i]) + w, hard);
            add(b, a, w, hard);
            add(a, b, 0, hard);
            supply[nodes[a]] -= price[i];
            supply[nodes[b]] += price[i];
        }
    struct Run {
        I a, b;
        L offset_a, offset_b;
        std::vector<I> cells;
    };
    std::vector<Run> runs;
    auto close_run = [&](Run run) {
        std::sort(run.cells.begin(), run.cells.end(),
                  [&](I a, I b) { return price[a] != price[b] ? price[a] < price[b] : a < b; });
        L remaining = 0;
        for (I i : run.cells)
            remaining += g.s.cells[i].w;
        L previous = 0;
        for (size_t j = 0; j < run.cells.size();) {
            L p = price[run.cells[j]];
            add(run.a, run.b, run.offset_b - run.offset_a - remaining, p - previous);
            while (j < run.cells.size() && price[run.cells[j]] == p)
                remaining -= g.s.cells[run.cells[j++]].w;
            previous = p;
        }
        add(run.a, run.b, run.offset_b - run.offset_a, hard);
        runs.push_back(std::move(run));
    };
    for (I rid = 0; rid < I(g.members.size()); ++rid) {
        Run run{0, 0, g.s.resources[rid].left, 0, {}};
        for (auto member : g.members[rid]) {
            I i = member.second;
            if (g.s.cells[i].h == 1)
                run.cells.push_back(i);
            else {
                run.b = left_node[i];
                run.offset_b = 0;
                close_run(std::move(run));
                run = Run{right_node[i], 0, 0, 0, {}};
            }
        }
        run.b = 0;
        run.offset_b = g.s.resources[rid].right;
        close_run(std::move(run));
    }
    lemon::NetworkSimplex<Digraph, L, L> solver(network);
    g.times.joint_build += elapsed(begin);
    begin = Clock::now();
    auto status = solver.upperMap(capacity).costMap(cost).supplyMap(supply).run();
    g.times.joint_solve += elapsed(begin);
    ++g.counts.joint_lp_calls;
    need(status == decltype(solver)::OPTIMAL, "Contracted source flow did not solve");
    auto x = [&](I node) { return solver.potential(nodes[0]) - solver.potential(nodes[node]); };
    SourcePlan plan;
    plan.compression.resize(n);
    L high_constant = 0;
    for (I i = 0; i < n; ++i)
        if (left_node[i] >= 0) {
            L a = x(left_node[i]), b = x(right_node[i]);
            I amount = g.s.cells[i].w - I(b - a);
            plan.compression[i] = amount;
            high_constant += price[i] * g.s.cells[i].w;
            if (amount) {
                plan.removed.push_back(i);
                plan.objective += price[i] * amount;
                g.counts.joint_partial += amount < g.s.cells[i].w;
            }
        }
    for (const auto &run : runs) {
        L room = x(run.b) + run.offset_b - x(run.a) - run.offset_a, total = 0;
        for (I i : run.cells)
            total += g.s.cells[i].w;
        L deficit = std::max(L(0), total - room);
        for (I i : run.cells) {
            I amount = I(std::min<L>(deficit, g.s.cells[i].w));
            if (!amount)
                break;
            plan.compression[i] = amount;
            plan.removed.push_back(i);
            plan.objective += price[i] * amount;
            deficit -= amount;
            g.counts.joint_partial += amount < g.s.cells[i].w;
        };
    };
    g.counts.joint_removed += plan.removed.size();
    return plan;
}
// One high-cell site costs more than the maximum possible total secondary
// compression cost. This is a finite lexicographic objective, not a hard lock.
std::vector<L> height_priority(Graph &g, std::vector<L> price) {
    L bound = 1;
    for (I i = 0; i < I(price.size()); ++i)
        bound += price[i] * g.s.cells[i].w;
    for (I i = 0; i < I(price.size()); ++i)
        if (g.s.cells[i].h > 1)
            price[i] += bound;
    return price;
}
// An activated whole-cell move costs base_price * original_width. The old
// linear relaxation paid only for the compressed fraction. This concave
// surrogate pays at least half the whole charge for any nonzero integer
// compression, and exactly the whole charge at full compression:
//     phi(t) = base_price * (width + 1) * t / (t + 1).
// Each tangent is another linear flow problem with the same feasible set.
I whole_round_limit = 1;
using WholeKey = std::pair<L, L>;
WholeKey whole_move_key(const Graph &g, const SourcePlan &plan, const std::vector<L> &base) {
    L high_sites = 0, charge = 0;
    for (I i : plan.removed) {
        charge += base[i] * g.s.cells[i].w;
        if (g.s.cells[i].h > 1)
            high_sites += plan.compression[i];
    }
    return {high_sites, charge};
}
SourcePlan whole_move_plan(Graph &g, const std::vector<L> &base, I rounds) {
    std::vector<I> previous(g.s.cells.size(), 0);
    SourcePlan best;
    WholeKey best_key;
    bool have_best = false;
    for (I round = 0; round < rounds; ++round) {
        std::vector<L> weights(base.size());
        for (I i = 0; i < I(base.size()); ++i) {
            long double denominator = static_cast<long double>(previous[i]) + 1;
            long double tangent =
                static_cast<long double>(base[i]) * (g.s.cells[i].w + 1) / (denominator * denominator);
            weights[i] = std::max(L(1), L(std::llround(tangent)));
        }
        auto plan = compression_plan(g, height_priority(g, std::move(weights)));
        auto key = whole_move_key(g, plan, base);
        ++g.counts.whole_rounds;
        if (!round)
            g.counts.whole_initial_charge = key.second;
        // Compare the whole-cell charges, not incomparable tangent objectives.
        if (!have_best || key < best_key) {
            best = plan;
            best_key = key;
            have_best = true;
            g.counts.whole_selected_round = round + 1;
        }
        if (plan.compression == previous)
            break;
        previous = std::move(plan.compression);
    }
    g.counts.whole_selected_charge = best_key.second;
    g.counts.whole_high_sites = best_key.first;
    g.counts.whole_selected_partial = 0;
    for (I i : best.removed)
        g.counts.whole_selected_partial += best.compression[i] < g.s.cells[i].w;
    return best;
}
SourcePlan make_source_plan(Graph &g) {
    std::vector<L> price(g.s.cells.size(), 0);
    for (I i = 0; i < I(g.s.cells.size()); ++i) {
        double best = 1e100;
        I width = g.s.cells[i].w;
        for (I k = g.rank[i]; k < CANDIDATES; ++k) {
            I id = g.p.ids[i][k];
            if (id < 0)
                continue;
            auto channel = g.t.all[id];
            I r = channel.resources[0], cap = g.s.resources[r].right - g.s.resources[r].left;
            double value = g.p.loss[i][k] - g.p.loss[i][g.rank[i]] + distance_weight * height_weights[g.s.cells[i].h] * distance(g.s, i, channel) +
                           excess_weight * (std::max(0., distance(g.s, i, channel) - g.s.movement_limit) - std::max(0., distance(g.s, i, g.channel(i)) - g.s.movement_limit)) +
                           congestion_weight * std::max(I(0), g.load[r] + width - cap) + activation_weight;
            best = std::min(best, value);
        }
        // This is the unchanged per-site base price. Whole-move planning accounts
        // for activating an entire original-width cell, not only the compressed part.
        price[i] = std::max(L(1), L(std::llround(best * 10000)));
    }
    return whole_move_plan(g, price, whole_round_limit);
}
// 高度递减激活与联动改选；拥挤和最早/最晚约束用于驱动算法，不是格式检查。
struct Repair {
    Graph &g;
    I plan_limit, event_limit;
    double pressure;
    std::vector<I> cached_rank, cached_count;
    std::vector<double> cached_ratio;
    std::vector<uint32_t> cached_mask;
    std::vector<std::array<double, CANDIDATES>> cached_cost;
    Repair(Graph &a, I q, I e, double lambda)
        : g(a), plan_limit(q), event_limit(e), pressure(lambda), cached_rank(a.rank.size(), -1),
          cached_count(a.rank.size()), cached_ratio(a.rank.size()), cached_mask(a.rank.size()),
          cached_cost(a.rank.size()) {}
    double congestion(const std::vector<Move> &batch) {
        std::map<I, I> delta;
        for (auto m : batch) {
            auto old = g.channel(m.cell), next = g.t.all[g.p.ids[m.cell][m.rank]];
            I w = g.s.cells[m.cell].w;
            for (I k = 0; k < old.h; ++k)
                delta[old.resources[k]] -= w;
            for (I k = 0; k < next.h; ++k)
                delta[next.resources[k]] += w;
        }
        double value = 0;
        for (auto q : delta) {
            I cap = g.s.resources[q.first].right - g.s.resources[q.first].left;
            value += std::max(0, std::max(0, g.load[q.first] + q.second - cap) -
                                     std::max(0, g.load[q.first] - cap));
        }
        return value;
    }
    std::vector<Move> choose(I item) {
        auto start = Clock::now();
        I resource = item < I(g.members.size()) ? item : -1, node = item - I(g.members.size()), deficit = 0;
        std::vector<I> witness;
        if (resource >= 0) {
            deficit = g.load[resource] - (g.s.resources[resource].right - g.s.resources[resource].left);
            if (deficit <= 0)
                return {};
            for (auto q : g.members[resource])
                witness.push_back(q.second);
        }
        else {
            if (g.earliest[node] <= g.upper[node])
                return {};
            deficit = g.earliest[node] - g.upper[node];
            for (I i = node; i >= 0 && witness.size() < 512; i = g.parent[i])
                witness.push_back(i);
        }
        g.counts.witness_cells += witness.size();
        g.times.witness += elapsed(start);
        start = Clock::now();
        struct Candidate {
            I cell;
            double ratio;
            std::vector<Option> alternatives;
        };
        std::vector<Candidate> pool;
        for (I i : witness) {
            Candidate c{i, 1e100, {}};
            auto current = g.channel(i);
            if (cached_rank[i] != g.rank[i]) {
                double old_distance = distance(g.s, i, current);
                cached_mask[i] = 0;
                cached_count[i] = 0;
                cached_ratio[i] = 1e100;
                for (I k = g.rank[i] + 1; k < CANDIDATES; ++k) {
                    I id = g.p.ids[i][k];
                    if (id < 0)
                        continue;
                    const auto &next = g.t.all[id];
                    double cost = g.p.loss[i][k] - g.p.loss[i][g.rank[i]] +
                                  distance_weight * height_weights[g.s.cells[i].h] * (distance(g.s, i, next) - old_distance) + activation_weight +
                                  excess_weight * (std::max(0., distance(g.s, i, next) - g.s.movement_limit) - std::max(0., old_distance - g.s.movement_limit));
                    cached_cost[i][k] = cost;
                    if (next.row == current.row && next.left == current.left && next.right == current.right)
                        continue;
                    cached_mask[i] |= uint32_t(1) << k;
                    ++cached_count[i];
                    cached_ratio[i] = std::min(cached_ratio[i], cost / g.s.cells[i].w);
                }
                cached_rank[i] = g.rank[i];
                ++g.counts.cost_cache_builds;
            }
            // Node conflicts share the same static alternatives at this rank. Rank all
            // witness cells using cached minima; expand only the chosen shortlist.
            if (resource < 0) {
                g.counts.candidates += cached_count[i];
                if (cached_mask[i])
                    pool.push_back({i, cached_ratio[i], {}});
                continue;
            }
            for (I k = g.rank[i] + 1; k < CANDIDATES; ++k) {
                I id = g.p.ids[i][k];
                if (id < 0)
                    continue;
                auto next = g.t.all[id];
                if (resource >= 0 && contains(next, resource))
                    continue;
                if (resource < 0 && next.row == current.row && next.left == current.left &&
                    next.right == current.right)
                    continue;
                double cost = cached_cost[i][k];
                c.alternatives.push_back({i, k, g.s.cells[i].w, cost});
                c.ratio = std::min(c.ratio, cost / g.s.cells[i].w);
                ++g.counts.candidates;
            }
            if (!c.alternatives.empty())
                pool.push_back(c);
        }
        std::sort(pool.begin(), pool.end(), [&](const Candidate &a, const Candidate &b) {
            bool ah = g.s.cells[a.cell].h > g.stage, bh = g.s.cells[b.cell].h > g.stage;
            if (ah != bh)
                return ah < bh;
            if (a.ratio != b.ratio)
                return a.ratio < b.ratio;
            return a.cell < b.cell;
        });
        I demand = std::min(deficit, 256), available = 0;
        size_t limit = 0;
        for (; limit < pool.size() && limit < 64; ++limit) {
            bool high = g.s.cells[pool[limit].cell].h > g.stage;
            if (high && available >= demand)
                break;
            available += g.s.cells[pool[limit].cell].w;
        }
        std::vector<Option> options;
        for (size_t j = 0; j < limit; ++j) {
            I i = pool[j].cell;
            if (resource < 0) {
                for (I k = g.rank[i] + 1; k < CANDIDATES; ++k)
                    if (cached_mask[i] & (uint32_t(1) << k))
                        options.push_back({i, k, g.s.cells[i].w, cached_cost[i][k]});
            } else
                for (auto option : pool[j].alternatives)
                    options.push_back(option);
        }
        g.counts.expanded_options += options.size();
        g.times.candidate += elapsed(start);
        if (available < demand)
            return {};
        start = Clock::now();
        std::vector<Move> first = cover(options, demand, g.counts);
        g.times.dp += elapsed(start);
        if (first.empty())
            return {};
        std::vector<Move> best;
        double best_value = 1e100;
        for (I trial = 0; trial < plan_limit; ++trial) {
            std::vector<Move> batch;
            if (!trial)
                batch = first;
            else {
                if (trial > I(first.size()))
                    break;
                std::vector<Option> alternative;
                auto ban = first[trial - 1];
                for (auto a : options)
                    if (a.cell != ban.cell || a.rank != ban.rank)
                        alternative.push_back(a);
                start = Clock::now();
                batch = cover(alternative, demand, g.counts);
                g.times.dp += elapsed(start);
            }
            if (batch.empty())
                continue;
            start = Clock::now();
            double added_congestion = congestion(batch);
            double value = pressure * added_congestion;
            for (auto m : batch)
                value += m.base;
            ++g.counts.plans;
            if (value < best_value) {
                best_value = value;
                best = batch;
            }
            g.times.plan += elapsed(start);
            // The first cover minimizes base cost over this shortlist. With no added
            // congestion, the nonnegative penalty cannot improve any other cover.
            if (!trial && added_congestion == 0) {
                ++g.counts.proven_first;
                break;
            }
        }
        if (!best.empty()) {
            if (congestion(best) > 0)
                ++g.counts.transfers;
            I width = 0;
            for (auto m : best)
                width += g.s.cells[m.cell].w;
            if (width < deficit)
                ++g.counts.partial_batches;
        }
        return best;
    }
    void run() {
        for (g.stage = 4; g.stage >= 1; --g.stage) {
            while (!g.pending.empty())
                g.pending.pop();
            std::fill(g.queued.begin(), g.queued.end(), 0);
            auto start = Clock::now();
            for (I i = 0; i < I(g.s.cells.size()); ++i)
                if (g.s.cells[i].h == g.stage)
                    g.insert(i, false);
            g.times.activation += elapsed(start);
            start = Clock::now();
            g.propagate_all(true);
            g.times.initial_check += elapsed(start);
            g.counts.initial_bad += g.bad_count();
            if (enable_source_plan && g.stage == 1 && g.counts.events < event_limit && g.bad_count()) {
                auto plan = make_source_plan(g);
                g.source_removed = std::move(plan.removed);
                g.source_ready = true;
                break;
            }
            while (!g.pending.empty() && g.counts.events < event_limit) {
                I item = g.pending.front();
                g.pending.pop();
                g.queued[item] = 0;
                bool bad = item < I(g.members.size())
                               ? g.load[item] > g.s.resources[item].right - g.s.resources[item].left
                               : g.earliest[item - g.members.size()] > g.upper[item - g.members.size()];
                if (!bad)
                    continue;
                ++g.counts.events;
                auto batch = choose(item);
                if (batch.empty()) {
                    ++g.counts.exhausted;
                    continue;
                }
                g.apply(batch);
                if (item < I(g.members.size()))
                    g.queue_overloaded_resource(item);
                else
                    g.queue_infeasible_cell(item - I(g.members.size()));
            }
            if (!g.pending.empty())
                g.counts.budget = true;
        }
        auto start = Clock::now();
        g.counts.final_bad = g.bad_count();
        g.times.final_check += elapsed(start);
    }
};
struct FlowResult {
    bool ran = false;
    L arcs = 0;
    double objective = 0;
    std::vector<L> x;
    std::vector<I> selected;
};
// 固定先后关系后的横向L1最小化，由LEMON网络单纯形精确求解。
FlowResult flow(const Scene &s, const std::vector<I> &lo, const std::vector<I> &hi,
                const std::vector<std::pair<I, I>> &edges, Times &times) {
    auto start = Clock::now();
    using Digraph = lemon::SmartDigraph;
    Digraph graph;
    std::vector<Digraph::Node> nodes;
    for (size_t i = 0; i <= s.cells.size(); ++i)
        nodes.push_back(graph.addNode());
    Digraph::ArcMap<L> caps(graph), costs(graph);
    auto add = [&](I a, I b, L cap, L cost) {
        if (simplify_flow && cap == 0)
            return;
        auto edge = graph.addArc(nodes[a], nodes[b]);
        caps[edge] = cap;
        costs[edge] = cost;
    };
    // lambda为0时保留原容量及解的确定性；非零时扩大4倍，精确表达本轮1/4档权重。
    const L objective_scale = 4096;
    const L spacing_capacity = L(std::llround(s.edge_weight * s.pitch * objective_scale));
    const L excess_capacity = L(std::llround(excess_weight * s.pitch * objective_scale));
    L soft_capacity_sum = 0;
    for (auto e : edges) {
        const I a = s.edge_types[2 * e.first + 1], b = s.edge_types[2 * e.second];
        if (s.edge_spacing[a * s.edge_type_count + b] > 0)
            soft_capacity_sum += spacing_capacity;
    }
    // 所有有限惩罚边容量之和也是硬边容量上界的一部分，避免软项压过硬几何。
    double weight_sum=0;
    for (const auto &cell : s.cells) weight_sum += height_weights[cell.h];
    L hard = 2*(L(std::llround(s.pitch*objective_scale*weight_sum))+excess_capacity*s.cells.size())+soft_capacity_sum+1;
    // A retained neighbor can already imply a propagated hard bound.
    std::vector<char> needLo(s.cells.size(), 1), needHi(s.cells.size(), 1);
    for (auto e : edges) {
        const I a = e.first, b = e.second, w = s.cells[a].w;
        if (lo[a] + w >= lo[b]) needLo[b] = 0;
        if (hi[b] - w <= hi[a]) needHi[a] = 0;
    }
    for (I i = 0; i < I(s.cells.size()); ++i) {
        I u = i + 1;
        if (needHi[i]) add(u, 0, hard, hi[i]);
        if (needLo[i]) add(0, u, hard, -lo[i]);
        L q = s.cells[i].anchor / s.pitch, f = s.cells[i].anchor % s.pitch;
        if (f < 0) {
            --q;
            f += s.pitch;
        }
        // Outside the feasible interval a hinge is zero or linear throughout.
        auto anchorCost = [&](L x, L capacity) {
            if (x > lo[i]) add(0, u, capacity, -x);
            if (x < hi[i]) add(u, 0, capacity, x);
        };
        const double slope = objective_scale * height_weights[s.cells[i].h];
        anchorCost(q, L(std::llround((s.pitch - f) * slope)));
        anchorCost(q + 1, L(std::llround(f * slope)));
        if (excess_capacity) {
            // 固定y后：超限量是x偏离[GPx-budget,GPx+budget]的凸分段线性代价。
            const double center = double(s.cells[i].anchor) / s.pitch;
            auto hinge = [&](double point, bool lower) {
                // 此侧在整个可行域内罚分为0时，无需在对偶网络中表示该折点。
                if (simplify_flow && (lower ? point <= lo[i] : point >= hi[i]))
                    return;
                L floor = L(std::floor(point));
                L upper_capacity = L(std::llround(excess_capacity * (point - floor)));
                L lower_capacity = excess_capacity - upper_capacity;
                if (lower) {
                    add(0, u, lower_capacity, -floor);
                    add(0, u, upper_capacity, -floor - 1);
                } else {
                    add(u, 0, lower_capacity, floor);
                    add(u, 0, upper_capacity, floor + 1);
                }
            };
            hinge(center - s.horizontal_budget[i], true);
            hinge(center + s.horizontal_budget[i], false);
        }
    }
    for (auto e : edges) {
        add(e.first + 1, e.second + 1, hard, -s.cells[e.first].w);
        const I left_type = s.edge_types[2 * e.first + 1];
        const I right_type = s.edge_types[2 * e.second];
        const I gap = s.edge_spacing[left_type * s.edge_type_count + right_type];
        if (gap > 0 && s.edge_weight > 0) {
            // 硬边保留不重叠；有限容量的平行边对应lambda*max(0,所缺间距)。
            // 原位移目标的斜率按pitch缩放，惩罚容量使用同一缩放。
            add(e.first + 1, e.second + 1, spacing_capacity,
                -s.cells[e.first].w - gap);
            ++times.spacing_arcs;
        }
    }
    lemon::NetworkSimplex<Digraph, L, L> solver(graph, false);
    times.flow_build += elapsed(start);
    start = Clock::now();
    ++times.flow_calls;
    auto result = solver.upperMap(caps).costMap(costs).run();
    times.flow_solve += elapsed(start);
    if (flow_profile_path)
        times.flow_samples.push_back({flow_round, I(s.cells.size()), graph.arcNum(), elapsed(start)});
    need(result == decltype(solver)::OPTIMAL, "Unexpected LEMON status on feasible graph");
    start = Clock::now();
    std::vector<L> x(s.cells.size());
    double loss = 0;
    for (I i = 0; i < I(s.cells.size()); ++i) {
        x[i] = solver.potential(nodes[0]) - solver.potential(nodes[i + 1]);
        loss += height_weights[s.cells[i].h] * std::llabs(x[i] * s.pitch - s.cells[i].anchor);
    }
    times.final_check += elapsed(start);
    return {true, graph.arcNum(), double(loss), std::move(x)};
}
struct Components {
    std::vector<I> parent, size;
    explicit Components(I n) : parent(n), size(n, 1) { std::iota(parent.begin(), parent.end(), 0); }
    I find(I x) {
        while (parent[x] != x) {
            parent[x] = parent[parent[x]];
            x = parent[x];
        }
        return x;
    }
    void unite(I a, I b) {
        a = find(a);
        b = find(b);
        if (a == b)
            return;
        if (size[a] < size[b])
            std::swap(a, b);
        parent[b] = a;
        size[a] += size[b];
    }
};
FlowResult component_flow(const Scene &s, const std::vector<I> &lo, const std::vector<I> &hi,
                          const std::vector<std::pair<I, I>> &edges, Times &times, I &count, I &largest) {
    I n = s.cells.size();
    Components partition(n);
    for (auto e : edges)
        partition.unite(e.first, e.second);
    std::vector<I> root_group(n, -1), group(n), local(n);
    std::vector<std::vector<I>> members;
    for (I i = 0; i < n; ++i) {
        I root = partition.find(i);
        if (root_group[root] < 0) {
            root_group[root] = members.size();
            members.emplace_back();
        }
        I g = root_group[root];
        group[i] = g;
        local[i] = members[g].size();
        members[g].push_back(i);
    }
    count = members.size();
    largest = 0;
    if (count == 1) {
        largest = n;
        return flow(s, lo, hi, edges, times);
    }
    std::vector<std::vector<std::pair<I, I>>> links(count);
    for (auto e : edges) {
        links[group[e.first]].emplace_back(local[e.first], local[e.second]);
    }
    std::vector<FlowResult> answers(count);
    std::vector<Times> measurements(count);
    std::vector<std::exception_ptr> errors(count);
    std::atomic<I> next_group{0};
    // 不同连通分量无公共约束；只并行求解，不改分量内节点或边的顺序。
    auto solve_groups = [&]() {
        while (true) {
            I g = next_group.fetch_add(1);
            if (g >= count)
                return;
            if (reduce_constraints && members[g].size() == 1) {
                // 无邻接约束时，L1与超限代价都在离GP最近的可行站点取最小值。
                const I i = members[g].front();
                const L site = std::llround(double(s.cells[i].anchor) / s.pitch);
                const L x = clamp_value(site, L(lo[i]), L(hi[i]));
                answers[g] = {true, 0, double(std::llabs(x * s.pitch - s.cells[i].anchor)), {x}};
                continue;
            }
            try {
                Scene part;
                part.pitch = s.pitch;
                part.height = s.height;
                part.movement_limit = s.movement_limit;
                part.edge_weight = s.edge_weight;
                part.edge_type_count = s.edge_type_count;
                part.edge_spacing = s.edge_spacing;
                std::vector<I> lower, upper;
                for (I i : members[g]) {
                    part.cells.push_back(s.cells[i]);
                    if (excess_weight > 0) part.horizontal_budget.push_back(s.horizontal_budget[i]);
                    part.edge_types.push_back(s.edge_types[2 * i]);
                    part.edge_types.push_back(s.edge_types[2 * i + 1]);
                    lower.push_back(lo[i]);
                    upper.push_back(hi[i]);
                }
                answers[g] = flow(part, lower, upper, links[g], measurements[g]);
            } catch (...) {
                errors[g] = std::current_exception();
            }
        }
    };
    std::vector<std::thread> workers;
    I thread_count = std::min(solver_threads, count);
    for (I thread = 1; thread < thread_count; ++thread)
        workers.emplace_back(solve_groups);
    solve_groups();
    for (auto &worker : workers)
        worker.join();
    FlowResult result;
    result.ran = true;
    result.x.resize(n);
    // 每个求解器只写自己的结果和计数；按原分量顺序归并，避免共享统计竞争。
    for (I g = 0; g < count; ++g) {
        if (errors[g])
            std::rethrow_exception(errors[g]);
        const auto &f = answers[g];
        const auto &measurement = measurements[g];
        times.flow_build += measurement.flow_build;
        times.flow_solve += measurement.flow_solve;
        times.final_check += measurement.final_check;
        times.flow_calls += measurement.flow_calls;
        times.spacing_arcs += measurement.spacing_arcs;
        if (flow_profile_path)
            times.flow_samples.insert(times.flow_samples.end(), measurement.flow_samples.begin(),
                                      measurement.flow_samples.end());
        largest = std::max(largest, I(members[g].size()));
        result.objective += f.objective;
        result.arcs += f.arcs;
        for (I j = 0; j < I(members[g].size()); ++j)
            result.x[members[g][j]] = f.x[j];
    }
    return result;
}
// Change only adjacent horizontal precedence, while keeping channels fixed.
// Each cell may use the current empty corridor on every row it occupies.
// Reversing a pair inside those corridors is a constructive legality proof.
struct OrderStats {
    L tested = 0, changed = 0, gain_dbu = 0;
    double seconds = 0;
} order_stats;
// 在两单元共享空走廊内精确尝试反向顺序，仅接受严格降低两者L1的合法调整。
bool reverse_pair(const Scene &s, const ChannelTable &table, const std::vector<I> &selected,
                  std::vector<L> &x, std::vector<std::set<std::pair<L, I>>> &rows, I a, I b) {
    if (x[a] > x[b])
        std::swap(a, b);
    const auto ca = table.all[selected[a]], cb = table.all[selected[b]];
    const auto &cell_a = s.cells[a];
    const auto &cell_b = s.cells[b];
    auto edit = [&](I i, bool add) {
        const auto &c = table.all[selected[i]];
        for (I k = 0; k < c.h; ++k) {
            auto &members = rows[c.resources[k]];
            if (add)
                members.emplace(x[i], i);
            else
                members.erase({x[i], i});
        }
    };
    edit(a, false);
    edit(b, false);
    auto corridor = [&](I i) {
        const auto &c = table.all[selected[i]];
        L lo = c.left, hi = c.right - s.cells[i].w;
        for (I k = 0; k < c.h; ++k) {
            const auto &members = rows[c.resources[k]];
            auto next = members.lower_bound({x[i], i});
            if (next != members.end())
                hi = std::min(hi, next->first - s.cells[i].w);
            if (next != members.begin()) {
                auto previous = std::prev(next);
                lo = std::max(lo, previous->first + s.cells[previous->second].w);
            }
        }
        return std::pair<L, L>{lo, hi};
    };
    const auto bounds_a = corridor(a), bounds_b = corridor(b);
    const L wa = cell_a.w, wb = cell_b.w;
    L lo_b = bounds_b.first, hi_b = std::min(bounds_b.second, bounds_a.second - wb);
    auto loss = [&](L ax, L bx) {
        return L(std::llround(height_weights[cell_a.h]*std::llabs(ax*s.pitch-cell_a.anchor)+height_weights[cell_b.h]*std::llabs(bx*s.pitch-cell_b.anchor)));
    };
    const L old_loss = loss(x[a], x[b]);
    L best_loss = old_loss, best_a = x[a], best_b = x[b];
    if (lo_b <= hi_b) {
        // For fixed b, a is the nearest feasible site to its GP x. The resulting
        // convex piecewise-linear L1 cost changes slope only at these breakpoints.
        std::vector<L> candidates{lo_b, hi_b, bounds_a.first - wb, bounds_a.second - wb};
        for (L anchor : {cell_b.anchor, cell_a.anchor - wb * s.pitch}) {
            L floor = anchor / s.pitch;
            if (anchor % s.pitch < 0)
                --floor;
            candidates.push_back(floor);
            candidates.push_back(floor + 1);
        }
        for (L bx : candidates) {
            bx = std::max(lo_b, std::min(bx, hi_b));
            const L lo_a = std::max(bounds_a.first, bx + wb), hi_a = bounds_a.second;
            L floor = cell_a.anchor / s.pitch;
            if (cell_a.anchor % s.pitch < 0)
                --floor;
            for (L ax : {floor, floor + 1}) {
                ax = std::max(lo_a, std::min(ax, hi_a));
                const L cost = loss(ax, bx);
                if (cost < best_loss) {
                    best_loss = cost;
                    best_a = ax;
                    best_b = bx;
                }
            }
        }
    }
    const bool changed = best_loss < old_loss;
    if (changed) {
        x[a] = best_a;
        x[b] = best_b;
        ++order_stats.changed;
        order_stats.gain_dbu += old_loss - best_loss;
    }
    edit(a, true);
    edit(b, true);
    ++order_stats.tested;
    return changed;
}
// A tall cell and at most one neighboring single per row may change order
// together. Each outside neighbor stays fixed. Across at most four rows the
// small set of possible orders can be enumerated exactly.
struct CrossStats {
    L tested = 0, feasible = 0, accepted = 0, multiple = 0;
    double seconds = 0;
} cross_stats;

template<class Cost> L best_site(L lo, L hi, const Cost &cost) {
    while (lo < hi) {
        const L mid = lo + (hi - lo) / 2;
        if (cost(mid) <= cost(mid + 1)) hi = mid;
        else lo = mid + 1;
    }
    return lo;
}

// Keep single-row order fixed while moving the tall cell towards its GP.
// Only the single-row cells along that path are movable. For each possible
// insertion cut, push outwards just enough to restore non-overlap.
struct ChainStats {
    L tested = 0, feasible = 0, accepted = 0, positions = 0, passed = 0;
    double seconds = 0;
} chain_stats;

template<class Move, class Gap, class Vertical>
void chain_order(const Scene &s, const Channel &span, std::vector<L> &x,
                 std::vector<std::set<std::pair<L, I>>> &rows, I tall, bool leftward,
                 const Move &move, const Gap &gap, const Vertical &vertical) {
    struct Window {
        I left = -1, right = -1;
        L lo, hi;
        std::vector<I> ids;
        std::vector<L> trial, current, best;
    };
    std::array<Window, 4> bands;
    const I w = s.cells[tall].w;
    const L start = x[tall];
    L target = std::llround(double(s.cells[tall].anchor)/s.pitch);
    target = std::max<L>(span.left, std::min<L>(target, span.right - w));
    if (start == target) return;
    bool has_chain = false;
    for (I k = 0; k < span.h; ++k) {
        auto &b = bands[k];
        const I resource = span.resources[k];
        const auto &line = rows[resource];
        auto at = line.find({start, tall}), first = at, last = std::next(at);
        if (leftward) {
            while (first != line.begin()) {
                const I j = std::prev(first)->second;
                if (s.cells[j].h > 1 || x[j] + s.cells[j].w <= target) break;
                --first;
            }
            for (auto it = first; it != at; ++it) b.ids.push_back(it->second);
        } else {
            while (last != line.end()) {
                const I j = last->second;
                if (s.cells[j].h > 1 || x[j] >= target+w) break;
                b.ids.push_back(j);
                ++last;
            }
        }
        if (first != line.begin()) b.left = std::prev(first)->second;
        if (last != line.end()) b.right = last->second;
        b.lo = b.left < 0 ? s.resources[resource].left : x[b.left] + s.cells[b.left].w;
        b.hi = b.right < 0 ? s.resources[resource].right : x[b.right];
        b.trial.resize(b.ids.size());
        b.current.resize(b.ids.size());
        has_chain |= b.ids.size() >= 2;
    }
    if (!has_chain) return;
    ++chain_stats.tested;
    for (I k = 0; k < span.h; ++k)
        target = std::max(bands[k].lo, std::min(target, bands[k].hi-w));
    const double limit = s.movement_limit * s.height;
    const double inf = std::numeric_limits<double>::infinity();
    const auto penalty = [&](I i, L site) {
        const L dx = std::llabs(site*s.pitch - s.cells[i].anchor);
        if (limit > 0 && dx > std::llabs(x[i]*s.pitch - s.cells[i].anchor)) {
            const L dy = vertical(i);
            if (dx+dy > limit && std::llabs(x[i]*s.pitch-s.cells[i].anchor)+dy <= limit)
                return inf;
        }
        return move(i, site);
    };

    // The original cut (at start) provides the reference price. For later
    // sites, only cells intersecting the new footprint need a choice of side.
    L best_t = start, best_crossings = 0;
    double best_price = inf;
    bool possible = false;
    const I step = leftward ? -1 : 1;
    for (L t = start; t != target + step; t += step) {
        ++chain_stats.positions;
        L crossed = 0;
        bool long_move = false;
        double price = move(tall, t);
        std::array<I,4> prev_left{{-1,-1,-1,-1}}, prev_right = prev_left;
        for (I k = 0; k < span.h; ++k) {
            auto &b = bands[k];
            const I n = b.ids.size();
            I lo = 0, hi = n;
            while (lo < n && x[b.ids[lo]]+s.cells[b.ids[lo]].w <= t) ++lo;
            while (hi > lo && x[b.ids[hi-1]] >= t+w) --hi;
            double row_best = inf;
            I selected_cut = -1;
            for (I cut = lo; cut <= hi; ++cut) {
                L end = t, begin = t+w;
                for (I a = cut; a-- > 0;) {
                    const I i = b.ids[a];
                    end = b.trial[a] = std::min(x[i], end - s.cells[i].w);
                }
                for (I a = cut; a < n; ++a) {
                    const I i = b.ids[a];
                    b.trial[a] = std::max(x[i], begin);
                    begin = b.trial[a] + s.cells[i].w;
                }
                if (end < b.lo || begin > b.hi) continue;
                double value = 0.;
                I prior = b.left;
                L px = prior < 0 ? b.lo : x[prior];
                for (I a = 0; a <= n; ++a) {
                    const I idx = a - (a > cut);
                    const I i = a == cut ? tall : b.ids[idx];
                    const L pos = a == cut ? t : b.trial[idx];
                    if (i != tall) value += penalty(i,pos);
                    if (prior >= 0 && !(i == tall && a == 0 &&
                            std::find(prev_left.begin(),prev_left.begin()+k,prior) != prev_left.begin()+k))
                        value += gap(prior,px,i,pos);
                    prior = i;
                    px = pos;
                }
                if (b.right >= 0 && !(prior == tall &&
                        std::find(prev_right.begin(),prev_right.begin()+k,b.right) != prev_right.begin()+k))
                    value += gap(prior,px,b.right,x[b.right]);
                if (value < row_best) {
                    selected_cut = cut;
                    row_best = value;
                    b.current = b.trial;
                }
            }
            if (selected_cut < 0) {price = inf; break;}
            if (selected_cut == 0) prev_left[k] = b.left;
            if (selected_cut == n) prev_right[k] = b.right;
            const I count = leftward ? n - selected_cut : selected_cut;
            long_move |= count >= 2;
            crossed += count;
            price += row_best;
        }
        if (long_move && std::isfinite(price)) possible = true;
        if ((t == start || long_move) && price + 1e-7 < best_price) {
            best_price = price;
            best_t = t;
            best_crossings = crossed;
            for (I k = 0; k < span.h; ++k) bands[k].best = bands[k].current;
        }
    }
    chain_stats.feasible += possible;
    if (best_t == start) return;
    ++chain_stats.accepted;
    chain_stats.passed += best_crossings;
    ++order_stats.changed;
    for (I k = 0; k < span.h; ++k) {
        const auto &b = bands[k];
        auto &line = rows[span.resources[k]];
        line.erase({start,tall});
        line.emplace(best_t,tall);
        for (I a = 0; a < I(b.ids.size()); ++a) {
            const I j = b.ids[a];
            if (b.best[a] == x[j]) continue;
            line.erase({x[j],j});
            x[j] = b.best[a];
            line.emplace(x[j],j);
        }
    }
    x[tall] = best_t;
}

void cross_row_order(const Scene &s, const ChannelTable &table, const std::vector<I> &selected,
                     std::vector<L> &x, std::vector<std::set<std::pair<L, I>>> &rows,
                     I tall, bool to_left, bool extend = false) {
    const auto &cell = s.cells[tall];
    const auto &span = table.all[selected[tall]];
    const L offset = cell.anchor - x[tall] * s.pitch;
    if (cell.h < 2 || std::llabs(offset) * 2 <= s.pitch || (offset < 0) != to_left) return;
    struct Band {
        I left = -1, right = -1, single = -1;
        L lo = 0, hi = 0;
    };
    std::array<Band, 4> band;
    const auto vertical = [&](I i) {
        return std::llabs(L(table.all[selected[i]].row) * s.height + s.origin_y - s.original_xy[2*i+1]);
    };
    // Distances in DBU give the same slopes as the final horizontal flow.
    const double limit = s.movement_limit * s.height;
    const auto move = [&](I i, L at) {
        const L dx = std::llabs(at * s.pitch - s.cells[i].anchor);
        return height_weights[s.cells[i].h] * dx +
            (limit > 0 ? excess_weight * std::max(0., dx + vertical(i) - limit) : 0.);
    };
    const auto edge = [&](I i, I right) {
        if (s.cells[i].h == 1 && s.row_mirror[table.all[selected[i]].row]) right ^= 1;
        return s.edge_types[2*i+right];
    };
    const auto gap = [&](I i, L xi, I j, L xj) {
        const I d = s.edge_spacing[edge(i, 1)*s.edge_type_count + edge(j, 0)];
        return s.edge_weight * s.pitch * std::max<L>(0, xi + s.cells[i].w + d - xj);
    };
    if (extend) {
        chain_order(s, span, x, rows, tall, to_left, move, gap, vertical);
        return;
    }
    I movable = 0;
    L low = span.left, high = span.right - cell.w;
    for (I k = 0; k < cell.h; ++k) {
        auto &b = band[k];
        const auto &line = rows[span.resources[k]];
        const auto at = line.find({x[tall], tall});
        auto left = at, right = std::next(at);
        if (to_left && left != line.begin() && s.cells[std::prev(left)->second].h == 1)
            b.single = (--left)->second;
        if (!to_left && right != line.end() && s.cells[right->second].h == 1)
            b.single = (right++)->second;
        if (left != line.begin()) b.left = std::prev(left)->second;
        if (right != line.end()) b.right = right->second;
        const auto &strip = s.resources[span.resources[k]];
        const L begin = b.left < 0 ? strip.left : x[b.left] + s.cells[b.left].w;
        const L end = b.right < 0 ? strip.right : x[b.right];
        low = std::max(low, begin);
        high = std::min(high, end - cell.w);
        if (b.single < 0) continue;
        movable |= 1 << k;
        const I j = b.single;
        b.lo = begin;
        b.hi = end - s.cells[j].w;
        const double budget = limit - vertical(j);
        if (limit > 0 && std::llabs(s.cells[j].anchor - x[j]*s.pitch) <= budget) {
            b.lo = std::max(b.lo, L(std::ceil((s.cells[j].anchor - budget)/s.pitch)));
            b.hi = std::min(b.hi, L(std::floor((s.cells[j].anchor + budget)/s.pitch)));
        }
    }
    if (!(movable & (movable - 1))) return;
    ++cross_stats.tested;
    const L reach = (2*std::llabs(offset)-1)/s.pitch;
    low = std::max(low, x[tall] + (to_left ? -reach : 1));
    high = std::min(high, x[tall] + (to_left ? -1 : reach));
    if (low > high) return;

    // For a fixed order and tall x the single-row subproblems are independent.
    // Their optimal costs and their sum are discrete convex in tall x.
    using Sites = std::array<L, 4>;
    auto score = [&](I before, L t, Sites &sites, bool original) {
        double cost = move(tall, t);
        I last_left = -1, last_right = -1;
        for (I k = 0; k < cell.h; ++k) {
            const auto &b = band[k];
            const I j = b.single;
            const bool first = before & (1<<k);
            // A pair of tall neighbors can touch on several physical rows.
            if ((j < 0 || !first) && b.left >= 0 && b.left != last_left) {
                cost += gap(b.left, x[b.left], tall, t);
                last_left = b.left;
            }
            if ((j < 0 || first) && b.right >= 0 && b.right != last_right) {
                cost += gap(tall, t, b.right, x[b.right]);
                last_right = b.right;
            }
            if (j < 0) continue;
            const auto single_cost = [&](L a) {
                double v = move(j, a);
                if (first) {
                    v += gap(j, a, tall, t);
                    if (b.left >= 0) v += gap(b.left, x[b.left], j, a);
                } else {
                    v += gap(tall, t, j, a);
                    if (b.right >= 0) v += gap(j, a, b.right, x[b.right]);
                }
                return v;
            };
            const L lo = first ? b.lo : std::max(b.lo, t + cell.w);
            const L hi = first ? std::min(b.hi, t - s.cells[j].w) : b.hi;
            sites[k] = original ? x[j] : best_site(lo, hi, single_cost);
            cost += single_cost(sites[k]);
        }
        return cost;
    };
    const I old_order = to_left ? movable : 0;
    Sites best{}, trial{};
    double best_cost = score(old_order, x[tall], best, true);
    L best_t = x[tall];
    I changed = 0;
    bool feasible = false;
    for (I flip = movable; flip; flip = (flip - 1) & movable) {
        I before = old_order ^ flip;
        L lo = low, hi = high;
        for (I k = 0; k < cell.h; ++k) {
            const auto &b = band[k];
            if (b.single < 0) continue;
            if (before & (1<<k)) lo = std::max(lo, b.lo + s.cells[b.single].w);
            else hi = std::min(hi, b.hi - cell.w);
        }
        if (lo > hi) continue;
        feasible = true;
        const L t = best_site(lo, hi, [&](L z) {return score(before, z, trial, false);});
        const double price = score(before, t, trial, false);
        if (price + 1e-7 < best_cost) {
            best_cost = price;
            best_t = t;
            best = trial;
            changed = flip;
        }
    }
    cross_stats.feasible += feasible;
    if (!changed) return;
    ++cross_stats.accepted;
    cross_stats.multiple += (changed & (changed - 1)) != 0;
    ++order_stats.changed;
    for (I k = 0; k < cell.h; ++k) {
        auto &line = rows[span.resources[k]];
        const I j = band[k].single;
        line.erase({x[tall], tall});
        line.emplace(best_t, tall);
        if (j < 0) continue;
        line.erase({x[j], j});
        x[j] = best[k];
        line.emplace(x[j], j);
    }
    x[tall] = best_t;
}
void refine_pair_order(const Scene &s, const ChannelTable &table, const std::vector<I> &selected,
                       std::vector<L> &x) {
    const auto began = Clock::now();
    std::vector<std::set<std::pair<L, I>>> rows(s.resources.size());
    for (I i = 0; i < I(s.cells.size()); ++i) {
        const auto &c = table.all[selected[i]];
        for (I k = 0; k < c.h; ++k)
            rows[c.resources[k]].emplace(x[i], i);
    }
    // One bidirectional sweep gives bounded O(N log N) work. Both directions
    // avoid a fixed bias towards the left end of a dense row.
    for (bool backwards : {false, true}) {
        std::vector<std::pair<L, I>> order;
        order.reserve(s.cells.size());
        for (I i = 0; i < I(s.cells.size()); ++i)
            order.emplace_back(x[i], i);
        std::sort(order.begin(), order.end());
        if (backwards)
            std::reverse(order.begin(), order.end());
        for (auto entry : order) {
            const I i = entry.second;
            const auto &c = table.all[selected[i]];
            std::vector<I> neighbors;
            for (I k = 0; k < c.h; ++k) {
                const auto &members = rows[c.resources[k]];
                auto at = members.find({x[i], i});
                if (backwards) {
                    if (at != members.begin())
                        neighbors.push_back(std::prev(at)->second);
                } else if (std::next(at) != members.end())
                    neighbors.push_back(std::next(at)->second);
            }
            std::sort(neighbors.begin(), neighbors.end());
            neighbors.erase(std::unique(neighbors.begin(), neighbors.end()), neighbors.end());
            for (I other : neighbors)
                reverse_pair(s, table, selected, x, rows, i, other);
            if (c.h > 1) {
                const auto start = Clock::now();
                cross_row_order(s, table, selected, x, rows, i, backwards);
                cross_stats.seconds += elapsed(start);
                const auto prior = Clock::now();
                cross_row_order(s, table, selected, x, rows, i, backwards, true);
                chain_stats.seconds += elapsed(prior);
            }
        }
    }
    order_stats.seconds += elapsed(began);
}
FlowResult finish_basic(Graph &g, bool partition = false) {
    if (g.counts.final_bad)
        return {};
    auto start = Clock::now();
    std::vector<std::pair<I, I>> edges;
    for (I i = 0; i < I(g.s.cells.size()); ++i)
        for (I k = 0; k < g.s.cells[i].h; ++k)
            if (g.next[i][k] >= 0)
                edges.emplace_back(i, g.next[i][k]);
    std::sort(edges.begin(), edges.end());
    edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
    ++flow_round;
    g.times.flow_build += elapsed(start);
    Scene oriented = g.s;
    if (excess_weight > 0) {
        oriented.horizontal_budget.resize(g.s.cells.size());
        for (I i = 0; i < I(g.s.cells.size()); ++i) {
            double vertical = std::abs(L(g.channel(i).row) * g.s.height + g.s.origin_y - g.s.original_xy[2 * i + 1]);
            oriented.horizontal_budget[i] = std::max(0., g.s.movement_limit * g.s.height - vertical) / g.s.pitch;
        }
    }
    for (I i = 0; i < I(oriented.cells.size()); ++i) {
        const I row = g.channel(i).row;
        if (oriented.cells[i].h == 1 && oriented.row_mirror[row])
            std::swap(oriented.edge_types[2 * i], oriented.edge_types[2 * i + 1]);
    }
    if (reduce_constraints) {
        // 最早位置沿拓扑序已传播。在逆序传播最晚位置后，丢弃恒成立的边，
        // 让由这些边连接的独立子问题可分别求解。
        auto start = Clock::now();
        std::vector<I> latest = g.upper;
        std::vector<I> order(oriented.cells.size());
        std::iota(order.begin(), order.end(), 0);
        std::sort(order.begin(), order.end(), [&](I a, I b) {
            return Key{g.key[a], a} > Key{g.key[b], b};
        });
        for (I i : order)
            for (I k = 0; k < oriented.cells[i].h; ++k)
                if (g.next[i][k] >= 0)
                    latest[i] = std::min(latest[i], latest[g.next[i][k]] - oriented.cells[i].w);
        // Past the anchor and all preferred predecessor gaps, moving left
        // improves displacement without increasing any spacing penalty.
        // Propagate this upper bound forward and its mirror backward.
        auto gap = [&](I a, I b) {
            const I right = oriented.edge_types[2*a+1], left = oriented.edge_types[2*b];
            return oriented.edge_weight > 0 ? oriented.edge_spacing[right*oriented.edge_type_count+left] : 0;
        };
        std::vector<I> lower = g.earliest, upper = g.earliest;
        for (auto it = order.rbegin(); it != order.rend(); ++it) {
            const I i = *it;
            const auto &cell = oriented.cells[i];
            const I target = I(std::ceil(double(cell.anchor) / oriented.pitch));
            upper[i] = std::min(latest[i], std::max(upper[i], target));
            for (I k = 0; k < cell.h; ++k) {
                const I j = g.next[i][k];
                if (j >= 0)
                    upper[j] = std::max(upper[j], upper[i] + cell.w + gap(i, j));
            }
        }
        for (I i : order) {
            const auto &cell = oriented.cells[i];
            I target = std::min(latest[i], I(std::floor(double(cell.anchor) / oriented.pitch)));
            for (I k = 0; k < cell.h; ++k) {
                const I j = g.next[i][k];
                if (j >= 0)
                    target = std::min(target, lower[j] - cell.w - gap(i, j));
            }
            lower[i] = std::max(lower[i], target);
        }
        auto redundant = [&](std::pair<I, I> edge) {
            const auto a = edge.first, b = edge.second;
            return L(upper[a]) + oriented.cells[a].w + gap(a, b) <= lower[b];
        };
        edges.erase(std::remove_if(edges.begin(), edges.end(), redundant), edges.end());
        g.times.flow_build += elapsed(start);
        I groups = 0, largest = 0;
        return component_flow(oriented, lower, upper, edges, g.times, groups, largest);
    }
    if (!partition)
        return flow(oriented, g.lower, g.upper, edges, g.times);
    I groups = 0, largest = 0;
    return component_flow(oriented, g.lower, g.upper, edges, g.times, groups, largest);
}
FlowResult finish(Graph &g, bool partition = false) {
    auto original = finish_basic(g, partition);
    if (!original.ran)
        return original;
    std::vector<I> selected(g.s.cells.size());
    for (I i = 0; i < I(selected.size()); ++i)
        selected[i] = g.p.ids[i][g.rank[i]];
    const L changes = order_stats.changed;
    auto witness = original.x;
    refine_pair_order(g.s, g.t, selected, witness);
    if (order_stats.changed == changes)
        return original;
    Graph reordered(g.s, g.t, g.p, g.times, g.counts);
    reordered.rank = g.rank;
    for (I i = 0; i < I(selected.size()); ++i) {
        reordered.bounds(i);
        reordered.key[i] = witness[i] + g.s.cells[i].w * .5;
        reordered.insert(i, false);
    }
    reordered.propagate_all(false);
    auto result = finish_basic(reordered, partition);
    return result;
}
// Keep the feasible majority, then repair only the residual cells in real gaps.
// A final full-cell flow uses the achieved row order, rather than forcing the
// old GP order back onto the newly inserted cells.
struct FallbackStats {
    L removed = 0, inserted = 0, outside_topk = 0, unplaced = 0, channels_tried = 0, evicted = 0,
      ripup_candidates = 0, push_attempts = 0, push_inserted = 0, order_recovered = 0;
    double free_index = 0, insertion = 0, refinement = 0, push_seconds = 0;
} fallback;
struct FreeSlots {
    const Scene &s;
    std::vector<std::map<I, I>> free;
    explicit FreeSlots(const Scene &scene) : s(scene), free(scene.resources.size()) {
        for (I i = 0; i < I(s.resources.size()); ++i)
            free[i][s.resources[i].left] = s.resources[i].right;
    }
    void occupy(const Channel &c, I x, I width) {
        for (I k = 0; k < c.h; ++k) {
            auto &spans = free[c.resources[k]];
            auto p = spans.upper_bound(x);
            --p;
            I lo = p->first, hi = p->second;
            spans.erase(p);
            if (lo < x)
                spans[lo] = x;
            if (x + width < hi)
                spans[x + width] = hi;
        }
    }
    void release(const Channel &c, I x, I width) {
        for (I k = 0; k < c.h; ++k) {
            auto &spans = free[c.resources[k]];
            auto next = spans.lower_bound(x);
            I lo = x, hi = x + width;
            if (next != spans.begin()) {
                auto prev = std::prev(next);
                if (prev->second == x) {
                    lo = prev->first;
                    spans.erase(prev);
                }
            }
            if (next != spans.end() && next->first == x + width) {
                hi = next->second;
                spans.erase(next);
            }
            spans[lo] = hi;
        }
    }
    I right(const Channel &c, I width, I x) const {
        while (x <= c.right - width) {
            I before = x;
            for (I k = 0; k < c.h; ++k) {
                const auto &spans = free[c.resources[k]];
                auto p = spans.upper_bound(x);
                if (p != spans.begin() && std::prev(p)->second >= x + width)
                    continue;
                while (p != spans.end() && p->second - p->first < width)
                    ++p;
                if (p == spans.end())
                    return INT32_MAX;
                x = p->first;
            }
            if (x == before)
                return x;
        }
        return INT32_MAX;
    }
    I left(const Channel &c, I width, I x) const {
        while (x >= c.left) {
            I before = x;
            for (I k = 0; k < c.h; ++k) {
                const auto &spans = free[c.resources[k]];
                auto p = spans.upper_bound(x);
                if (p == spans.begin())
                    return INT32_MIN;
                --p;
                while (p->second - p->first < width) {
                    if (p == spans.begin())
                        return INT32_MIN;
                    --p;
                }
                x = std::min(x, p->second - width);
            }
            if (x == before)
                return x;
        }
        return INT32_MIN;
    }
    I nearest(const Cell &cell, const Channel &c) const {
        I a = std::max(c.left, std::min(I(std::floor(cell.gx)), c.right - cell.w));
        I b = std::max(c.left, std::min(I(std::ceil(cell.gx)), c.right - cell.w));
        I l = left(c, cell.w, a), u = right(c, cell.w, b);
        if (l == INT32_MIN)
            return u;
        if (u == INT32_MAX)
            return l;
        return std::abs(l - cell.gx) <= std::abs(u - cell.gx) ? l : u;
    }
};
// A literal empty gap is stronger than legalizability: fragmented free width
// may fit after shifting neighbors. Try bounded row-order insertions and prove
// feasibility by the complete shared-row difference constraints before LEMON.
// For a fixed feasible order, forward earliest and backward latest coordinates
// characterize exactly where one additional cell can fit. Inspect order gaps,
// rather than repeatedly forcing its original GP center as the insertion key.
struct Insertion {
    I channel = -1;
    double key = 0, cost = 1e100;
};
Insertion find_order_insertion(Graph &g, I cell, const std::vector<std::pair<double, I>> &options) {
    g.propagate_all(false);
    std::vector<Key> ordered;
    for (I i = 0; i < I(g.s.cells.size()); ++i)
        if (g.active[i])
            ordered.emplace_back(g.key[i], i);
    std::sort(ordered.begin(), ordered.end());
    std::vector<I> latest = g.upper;
    for (auto q = ordered.rbegin(); q != ordered.rend(); ++q) {
        I i = q->second;
        for (I k = 0; k < g.channel(i).h; ++k) {
            I next = g.next[i][k];
            if (next >= 0)
                latest[i] = std::min(latest[i], latest[next] - g.s.cells[i].w);
        }
    }
    Insertion best;
    I tried = 0;
    const auto &a = g.s.cells[cell];
    for (auto option : options) {
        if (++tried > 64)
            break;
        const auto &c = g.t.all[option.second];
        std::vector<double> centers;
        for (I k = 0; k < c.h; ++k)
            for (auto q : g.members[c.resources[k]])
                centers.push_back(q.first);
        std::sort(centers.begin(), centers.end());
        centers.erase(std::unique(centers.begin(), centers.end()), centers.end());
        std::vector<double> keys;
        if (centers.empty())
            keys.push_back(a.gx + a.w * .5);
        else {
            keys.push_back(centers.front() - 1);
            for (size_t k = 0; k < centers.size(); ++k) {
                keys.push_back(centers[k]);
                if (k + 1 < centers.size())
                    keys.push_back((centers[k] + centers[k + 1]) * .5);
            }
            keys.push_back(centers.back() + 1);
        }
        for (double key : keys) {
            I low = c.left, high = c.right - a.w;
            for (I k = 0; k < c.h; ++k) {
                const auto &members = g.members[c.resources[k]];
                auto next = members.lower_bound({key, cell});
                if (next != members.end())
                    high = std::min(high, latest[next->second] - a.w);
                if (next != members.begin()) {
                    I prev = std::prev(next)->second;
                    low = std::max(low, g.earliest[prev] + g.s.cells[prev].w);
                }
            }
            if (low > high)
                continue;
            double x = std::max(double(low), std::min(std::round(a.gx), double(high)));
            double cost = std::abs(c.row - a.gy) + g.s.rho * std::abs(x - a.gx);
            if (cost < best.cost - 1e-12)
                best = {option.second, key, cost};
        }
    }
    return best;
}
FlowResult finish_with_push(Graph &base, const FlowResult &seed, std::vector<I> selected,
                            const std::vector<I> &missing) {
    auto begin = Clock::now();
    Predictions fixed;
    fixed.ids.resize(base.s.cells.size());
    fixed.loss.resize(base.s.cells.size());
    std::vector<unsigned char> absent(base.s.cells.size(), 0);
    for (I i : missing)
        absent[i] = 1;
    for (I i = 0; i < I(base.s.cells.size()); ++i) {
        fixed.ids[i].fill(-1);
        fixed.loss[i].fill(1e9);
        fixed.ids[i][0] = selected[i];
        fixed.loss[i][0] = 0;
    }
    Graph work(base.s, base.t, fixed, base.times, base.counts);
    for (I i = 0; i < I(base.s.cells.size()); ++i)
        if (!absent[i]) {
            work.key[i] = seed.x[i] + base.s.cells[i].w * .5;
            work.insert(i, false);
        }
    work.propagate_all(false);
    I left = 0;
    for (I i : missing) {
        auto cell = base.s.cells[i];
        std::vector<std::pair<double, I>> options;
        for (I id = 0; id < I(base.t.all.size()); ++id) {
            auto c = base.t.all[id];
            if (c.h != cell.h || c.region != cell.region || c.right - c.left < cell.w ||
                (cell.h % 2 == 0 && base.s.pg[c.row] != cell.pg))
                continue;
            bool capacity = true;
            for (I k = 0; k < c.h; ++k) {
                I rid = c.resources[k];
                if (work.load[rid] + cell.w > base.s.resources[rid].right - base.s.resources[rid].left)
                    capacity = false;
            }
            if (capacity)
                options.emplace_back(distance(base.s, i, c), id);
        }
        std::sort(options.begin(), options.end());
        bool done = false;
        I tries = 0;
        for (auto option : options) {
            if (++tries > 64)
                break;
            ++fallback.push_attempts;
            fixed.ids[i][0] = option.second;
            work.bounds(i);
            work.insert(i, false);
            work.propagate_all(false);
            if (work.bad_count() == 0) {
                selected[i] = option.second;
                done = true;
                ++fallback.push_inserted;
                break;
            }
            work.remove(i);
            work.active[i] = 0;
        }
        if (!done) {
            auto insertion = find_order_insertion(work, i, options);
            if (insertion.channel >= 0) {
                fixed.ids[i][0] = insertion.channel;
                work.bounds(i);
                work.key[i] = insertion.key;
                work.insert(i, false);
                work.propagate_all(false);
                selected[i] = insertion.channel;
                done = true;
                ++fallback.push_inserted;
                ++fallback.order_recovered;
            }
        }
        if (!done)
            ++left;
    }
    fallback.unplaced = left;
    fallback.push_seconds = elapsed(begin);
    if (left)
        return {};
    begin = Clock::now();
    work.propagate_all(false);
    auto result = finish(work, true);
    result.selected = std::move(selected);
    fallback.refinement += elapsed(begin);
    return result;
}
// A feasible seed is enough to construct residual free slots. Leave horizontal
// optimization to the existing final LEMON solve after every cell is present.
FlowResult feasible_core_seed(Graph &g) {
    auto begin = Clock::now();
    std::vector<Key> ordered;
    for (I i = 0; i < I(g.s.cells.size()); ++i)
        if (g.active[i])
            ordered.emplace_back(g.key[i], i);
    std::sort(ordered.begin(), ordered.end());
    std::vector<I> latest = g.upper;
    for (auto at = ordered.rbegin(); at != ordered.rend(); ++at) {
        I i = at->second;
        for (I k = 0; k < g.s.cells[i].h; ++k) {
            I next = g.next[i][k];
            if (next >= 0)
                latest[i] = std::min(latest[i], latest[next] - g.s.cells[i].w);
        }
    }
    std::vector<L> x(g.s.cells.size());
    for (I i = 0; i < I(x.size()); ++i)
        x[i] = std::max<L>(g.lower[i],
                           std::min<L>(std::llround(double(g.s.cells[i].anchor) / g.s.pitch), g.upper[i]));
    for (auto entry : ordered) {
        I i = entry.second;
        L low = g.lower[i];
        for (I k = 0; k < g.s.cells[i].h; ++k) {
            I previous = g.prev[i][k];
            if (previous >= 0)
                low = std::max(low, x[previous] + g.s.cells[previous].w);
        };
        x[i] = std::max(low, std::min<L>(x[i], latest[i]));
    }
    L objective = 0;
    for (I i = 0; i < I(x.size()); ++i)
        objective += L(std::llround(height_weights[g.s.cells[i].h]*std::llabs(x[i]*g.s.pitch-g.s.cells[i].anchor)));
    g.times.core_seed += elapsed(begin);
    return {true, 0, double(objective), std::move(x)};
}
// 通用剩余单元恢复：从可行核心和空段资源出发落位，不设置案例或宽度特判。
FlowResult finish_with_reinsertion(Graph &g) {
    if (!g.counts.final_bad)
        return finish(g, true);
    I original_bad = g.counts.final_bad;
    std::vector<I> pending;
    if (g.source_ready)
        pending = g.source_removed;
    else
        for (I i = 0; i < I(g.s.cells.size()); ++i)
            if (g.active[i] && g.earliest[i] > g.upper[i])
                pending.push_back(i);
    fallback.removed = pending.size();
    auto begin = Clock::now();
    for (I i : pending) {
        g.remove(i);
        g.active[i] = 0;
    }
    g.heap.clear();
    std::fill(g.in_heap.begin(), g.in_heap.end(), 0);
    g.propagate_all(false);
    g.counts.final_bad = g.bad_count();
    auto placed = feasible_core_seed(g);
    FreeSlots slots(g.s);
    std::vector<I> selected(g.s.cells.size());
    for (I i = 0; i < I(g.s.cells.size()); ++i) {
        selected[i] = g.p.ids[i][g.rank[i]];
        if (g.active[i])
            slots.occupy(g.channel(i), I(placed.x[i]), g.s.cells[i].w);
    }
    fallback.free_index = elapsed(begin);
    // Strict priority makes cascades finite: newly evicted cells always have a
    // lower (height,width,stable-ID) priority than the cell being placed.
    auto lower_priority = [&](I a, I b) {
        auto x = g.s.cells[a], y = g.s.cells[b];
        if (x.h != y.h)
            return x.h < y.h;
        if (x.w != y.w)
            return x.w < y.w;
        return a > b;
    };
    std::priority_queue<I, std::vector<I>, decltype(lower_priority)> todo(lower_priority);
    for (I i : pending)
        todo.push(i);
    std::vector<L> core_x = placed.x;
    std::vector<unsigned char> core_active = g.active;
    std::vector<std::vector<I>> core_members(g.members.size());
    for (I rid = 0; rid < I(g.members.size()); ++rid)
        for (auto q : g.members[rid])
            core_members[rid].push_back(q.second);
    begin = Clock::now();
    std::vector<I> visited(g.t.all.size(), -1), unplaced_cells;
    while (!todo.empty()) {
        I i = todo.top();
        todo.pop();
        auto cell = g.s.cells[i];
        I chosen = -1, xbest = 0, best_rank = INT32_MAX;
        double best = 1e100;
        auto consider = [&](I id) {
            if (id < 0 || visited[id] == i)
                return;
            visited[id] = i;
            auto c = g.t.all[id];
            if (c.h != cell.h || c.region != cell.region || c.right - c.left < cell.w ||
                (cell.h % 2 == 0 && g.s.pg[c.row] != cell.pg))
                return;
            double lower = distance(g.s, i, c);
            if (lower > best + 1e-12)
                return;
            ++fallback.channels_tried;
            I x = slots.nearest(cell, c);
            if (x == INT32_MIN || x == INT32_MAX)
                return;
            double value = movement_cost(std::abs(c.row - cell.gy) + g.s.rho * std::abs(x - cell.gx), g.s.movement_limit, cell.h);
            I rank = CANDIDATES;
            for (I k = 0; k < CANDIDATES; ++k)
                if (g.p.ids[i][k] == id) {
                    rank = k;
                    break;
                }
            if (value < best - 1e-12 || (std::abs(value - best) <= 1e-12 && rank < best_rank)) {
                best = value;
                chosen = id;
                xbest = x;
                best_rank = rank;
            }
        };
        for (I k = 0; k < CANDIDATES; ++k)
            consider(g.p.ids[i][k]);
        I center = std::max(I(0), std::min(I(std::lround(cell.gy)), g.s.rows - cell.h));
        for (I d = 0; d < g.s.rows; ++d) {
            if (d - std::abs(center - cell.gy) > best + 1)
                break;
            for (I sign : d ? std::vector<I>{-1, 1} : std::vector<I>{1}) {
                I row = center + sign * d;
                if (row < 0 || row + cell.h > g.s.rows || (cell.h % 2 == 0 && g.s.pg[row] != cell.pg))
                    continue;
                for (I id : g.t.at[cell.h * g.s.rows + row])
                    consider(id);
            }
        }
        if (chosen < 0 || (joint_near_rescue && g.s.movement_limit > 0 && best > g.s.movement_limit)) {
            // 直接空放若已超限，也与近处协同腾位比较；保持原有代价和迁出优先级。
            double plan_cost = chosen < 0 ? 1e100 : best;
            std::vector<I> evict;
            auto plan = [&](I id) {
                if (id < 0 || visited[id] == -i - 2)
                    return;
                visited[id] = -i - 2;
                auto channel = g.t.all[id];
                if (channel.h != cell.h || channel.region != cell.region ||
                    channel.right - channel.left < cell.w ||
                    (cell.h % 2 == 0 && g.s.pg[channel.row] != cell.pg))
                    return;
                if (distance(g.s, i, channel) > plan_cost + 1e-12)
                    return;
                I center_x =
                    std::max(channel.left, std::min(I(std::lround(cell.gx)), channel.right - cell.w));
                std::vector<I> points{center_x, channel.left, channel.right - cell.w};
                for (I k = 0; k < channel.h; ++k) {
                    const auto &members = core_members[channel.resources[k]];
                    auto at = std::lower_bound(members.begin(), members.end(), center_x,
                                               [&](I b, I x) { return core_x[b] < x; });
                    I pos = at - members.begin();
                    for (I j = std::max(I(0), pos - 4); j < std::min(I(members.size()), pos + 5); ++j) {
                        I b = members[j];
                        points.push_back(core_x[b] - cell.w);
                        points.push_back(core_x[b] + g.s.cells[b].w);
                    }
                }
                std::sort(points.begin(), points.end());
                points.erase(std::unique(points.begin(), points.end()), points.end());
                for (I x : points) {
                    if (x < channel.left || x + cell.w > channel.right)
                        continue;
                    ++fallback.ripup_candidates;
                    bool valid = true;
                    std::vector<I> blockers;
                    for (I k = 0; k < channel.h && valid; ++k) {
                        I rid = channel.resources[k], covered = 0;
                        const auto &free = slots.free[rid];
                        auto f = free.upper_bound(x);
                        if (f != free.begin())
                            --f;
                        for (; f != free.end() && f->first < x + cell.w; ++f)
                            covered +=
                                std::max(I(0), std::min(x + cell.w, f->second) - std::max(x, f->first));
                        const auto &members = core_members[rid];
                        auto at = std::lower_bound(members.begin(), members.end(), x, [&](I b, I left) {
                            return core_x[b] + g.s.cells[b].w <= left;
                        });
                        for (; at != members.end() && core_x[*at] < x + cell.w; ++at) {
                            I b = *at;
                            if (!core_active[b])
                                continue;
                            if (!lower_priority(b, i)) {
                                valid = false;
                                break;
                            }
                            covered += std::min<L>(x + cell.w, core_x[b] + g.s.cells[b].w) -
                                       std::max<L>(x, core_x[b]);
                            blockers.push_back(b);
                        }
                        // Any uncovered part is occupied by an already processed/protected cell.
                        if (covered != cell.w)
                            valid = false;
                    }
                    if (!valid)
                        continue;
                    std::sort(blockers.begin(), blockers.end());
                    blockers.erase(std::unique(blockers.begin(), blockers.end()), blockers.end());
                    double cost = movement_cost(std::abs(channel.row - cell.gy) + g.s.rho * std::abs(x - cell.gx), g.s.movement_limit, cell.h) +
                                  eviction_count_weight * blockers.size();
                    for (I b : blockers)
                        cost += eviction_weight * g.s.rho * g.s.cells[b].w * g.s.cells[b].h;
                    if (cost < plan_cost - 1e-12) {
                        plan_cost = cost;
                        chosen = id;
                        xbest = x;
                        evict = blockers;
                        best_rank = CANDIDATES;
                        for (I rank = 0; rank < CANDIDATES; ++rank)
                            if (g.p.ids[i][rank] == id) {
                                best_rank = rank;
                                break;
                            }
                    }
                }
            };
            for (I rank = 0; rank < CANDIDATES; ++rank)
                plan(g.p.ids[i][rank]);
            I center = std::max(I(0), std::min(I(std::lround(cell.gy)), g.s.rows - cell.h));
            for (I d = 0; d < g.s.rows; ++d) {
                if (d - std::abs(center - cell.gy) > plan_cost + 1)
                    break;
                for (I sign : d ? std::vector<I>{-1, 1} : std::vector<I>{1}) {
                    I row = center + sign * d;
                    if (row < 0 || row + cell.h > g.s.rows || (cell.h % 2 == 0 && g.s.pg[row] != cell.pg))
                        continue;
                    for (I id : g.t.at[cell.h * g.s.rows + row])
                        plan(id);
                }
            }
            if (chosen >= 0)
                for (I b : evict) {
                    slots.release(g.t.all[selected[b]], core_x[b], g.s.cells[b].w);
                    core_active[b] = 0;
                    todo.push(b);
                    ++fallback.evicted;
                }
        }
        if (chosen < 0) {
            ++fallback.unplaced;
            unplaced_cells.push_back(i);
            continue;
        }
        selected[i] = chosen;
        placed.x[i] = xbest;
        slots.occupy(g.t.all[chosen], xbest, cell.w);
        ++fallback.inserted;
        if (best_rank == CANDIDATES)
            ++fallback.outside_topk;
    }
    fallback.insertion = elapsed(begin);
    if (fallback.unplaced) {
        auto result = finish_with_push(g, placed, selected, unplaced_cells);
        g.counts.final_bad = fallback.unplaced;
        return result;
    }
    begin = Clock::now();
    Predictions fixed;
    fixed.ids.resize(g.s.cells.size());
    fixed.loss.resize(g.s.cells.size());
    for (I i = 0; i < I(g.s.cells.size()); ++i) {
        fixed.ids[i].fill(-1);
        fixed.loss[i].fill(1e9);
        fixed.ids[i][0] = selected[i];
        fixed.loss[i][0] = 0;
    }
    Graph refined(g.s, g.t, fixed, g.times, g.counts);
    for (I i = 0; i < I(g.s.cells.size()); ++i) {
        refined.key[i] = placed.x[i] + g.s.cells[i].w * .5;
        refined.insert(i, false);
    }
    refined.propagate_all(false);
    g.counts.final_bad = refined.bad_count();
    auto final = finish(refined, true);
    final.selected = std::move(selected);
    fallback.refinement = elapsed(begin);
    return final;
}
void save_positions(const std::string &path, const Graph &g, const FlowResult &f) {
    std::vector<std::array<I, 4>> out;
    for (I i = 0; i < I(g.s.cells.size()); ++i) {
        I cid = f.selected.empty() ? g.p.ids[i][g.rank[i]] : f.selected[i], rank = -1;
        for (I k = 0; k < CANDIDATES; ++k)
            if (g.p.ids[i][k] == cid) {
                rank = k;
                break;
            }
        out.push_back({I(f.x[i]), g.t.all[cid].row, cid, rank});
    }
    std::string h =
        "{'descr': '<i4', 'fortran_order': False, 'shape': (" + std::to_string(out.size()) + ", 4), }";
    h += std::string((64 - (10 + h.size() + 1) % 64) % 64, ' ') + '\n';
    std::ofstream file(path, std::ios::binary);
    file.write("\x93NUMPY\x01\x00", 8);
    file.put(h.size() & 255);
    file.put(h.size() >> 8);
    file.write(h.data(), h.size());
    file.write(reinterpret_cast<const char *>(out.data()), out.size() * sizeof(out[0]));
    need(bool(file), "Cannot write coordinates");
}
// 读取本项目生成的候选数组；不重复审计形状、编号和静态兼容条件。
Predictions predictions(const Scene &scene, const ChannelTable &, const std::string &directory) {
    auto ids = npy<I>(directory + "/ids.npy", "<i4");
    auto losses = npy<float>(directory + "/score_loss.npy", "<f4");
    Predictions result;
    result.ids.resize(scene.cells.size());
    result.loss.resize(scene.cells.size());
    for (I cell = 0; cell < I(scene.cells.size()); ++cell) {
        for (I rank = 0; rank < CANDIDATES; ++rank) {
            result.ids[cell][rank] = ids[CANDIDATES * cell + rank];
            result.loss[cell][rank] = losses[CANDIDATES * cell + rank];
        }
    }
    return result;
}
struct SweepStats {
    L overloaded_resources = 0, missing_sites = 0, reassigned = 0, over_limit = 0;
    L placed = 0;
    bool feasible = false;
    double seconds = 0;
};
// 保留条带内、且从GP到该site的总位移不超过预算的横区间。
std::pair<I, I> seed_window(const Scene &scene, I i, const Channel &channel) {
    const auto &cell = scene.cells[i];
    I left = channel.left;
    I right = channel.right - cell.w;
    if (scene.movement_limit > 0) {
        const L vertical = std::llabs(L(channel.row) * scene.height + scene.origin_y - scene.original_xy[2 * i + 1]);
        const double remaining = scene.movement_limit * scene.height - vertical;
        if (remaining < 0)
            return {1, 0};
        left = std::max(left, I(std::ceil((cell.anchor - remaining) / scene.pitch)));
        right = std::min(right, I(std::floor((cell.anchor + remaining) / scene.pitch)));
    }
    return {left, right};
}
// 宽度总量满足时，最早位置传播仍可发现局部拥挤导致的位移不可行。
bool first_choices_fit(const Scene &scene, const ChannelTable &table, const Predictions &predicted,
                       std::vector<I> front) {
    std::vector<Key> order;
    const I cells = scene.cells.size();
    order.reserve(cells);
    for (I i = 0; i < cells; ++i) {
        const auto &cell = scene.cells[i];
        const auto &channel = table.all[predicted.ids[i][0]];
        const double x = clamp_value(cell.gx, double(channel.left), double(channel.right - cell.w));
        order.emplace_back(x + cell.w * order_anchor_fraction, i);
    }
    std::sort(order.begin(), order.end());
    for (const auto &entry : order) {
        const I i = entry.second;
        const auto &channel = table.all[predicted.ids[i][0]];
        const auto bounds = seed_window(scene, i, channel); auto left = bounds.first, right = bounds.second;
        for (I slot = 0; slot < channel.h; ++slot)
            left = std::max(left, front[channel.resources[slot]]);
        if (left > right)
            return false;
        for (I slot = 0; slot < channel.h; ++slot)
            front[channel.resources[slot]] = left + scene.cells[i].w;
    }
    return true;
}
// 几何候选只决定可选条带。这一遍在实际共享资源上构造无重叠的初始分配和顺序。
std::vector<I> seed_capacity(const Scene &scene, const ChannelTable &table, Predictions &predicted, SweepStats &stats) {
    const auto start = Clock::now();
    const I cells = scene.cells.size();
    const I resources = scene.resources.size();
    std::vector<L> demand(resources, 0);
    for (I i = 0; i < cells; ++i) {
        const auto &channel = table.all[predicted.ids[i][0]];
        for (I slot = 0; slot < channel.h; ++slot)
            demand[channel.resources[slot]] += scene.cells[i].w;
    }
    std::vector<I> front(resources);
    for (I r = 0; r < resources; ++r) {
        const auto &resource = scene.resources[r];
        front[r] = resource.left;
        const L difference = demand[r] - (resource.right - resource.left);
        if (difference > 0) {
            ++stats.overloaded_resources;
            stats.missing_sites += difference;
        }
    }
    if (!stats.overloaded_resources && first_choices_fit(scene, table, predicted, front)) {
        stats.seconds = elapsed(start);
        return {};
    }
    std::vector<Key> order;
    order.reserve(cells);
    for (I i = 0; i < cells; ++i)
        order.emplace_back(scene.cells[i].gx + .5 * scene.cells[i].w, i);
    std::sort(order.begin(), order.end());
    std::vector<I> selected(cells, -1), position(cells, INT32_MIN);
    // 前瞻余量取一个行高，在紧位移预算下最多占预算的一半。最终目标仍使用原始GP。
    const double reserve = (scene.movement_limit > 0 ? std::min(1., scene.movement_limit / 2) : 1.) / scene.rho;
    for (const auto &entry : order) { const auto center = entry.first; const auto i = entry.second;
        const auto &cell = scene.cells[i];
        const double reference = cell.gx - reserve;
        I best_rank = -1, best_x = 0;
        double best_cost = std::numeric_limits<double>::infinity();
        for (I rank = 0; rank < CANDIDATES && predicted.ids[i][rank] >= 0; ++rank) {
            const auto &channel = table.all[predicted.ids[i][rank]];
            const auto bounds = seed_window(scene, i, channel); auto left = bounds.first, right = bounds.second;
            for (I slot = 0; slot < channel.h; ++slot)
                left = std::max(left, front[channel.resources[slot]]);
            if (left > right)
                continue;
            const I x = clamp_value(I(std::llround(reference)), left, right);
            const double cost = std::abs(channel.row - cell.gy) + scene.rho * std::abs(x - reference);
            if (cost < best_cost) {
                best_cost = cost;
                best_rank = rank;
                best_x = x;
            }
        }
        // 已确认的空位可以直接提供给联动改选，无法预分配的单元继续走原来的分配。
        if (best_rank < 0)
            continue;
        selected[i] = best_rank;
        position[i] = best_x;
        ++stats.placed;
        const auto &channel = table.all[predicted.ids[i][best_rank]];
        for (I slot = 0; slot < channel.h; ++slot)
            front[channel.resources[slot]] = best_x + cell.w;
        if (scene.movement_limit > 0) {
            const L dx = std::llabs(L(best_x) * scene.pitch - cell.anchor);
            const L dy = std::llabs(L(channel.row) * scene.height + scene.origin_y - scene.original_xy[2 * i + 1]);
            stats.over_limit += dx + dy > scene.movement_limit * scene.height;
        }
    }
    for (I i = 0; i < cells; ++i) {
        const I rank = selected[i];
        if (rank <= 0)
            continue;
        stats.reassigned += rank > 0;
        auto &ids = predicted.ids[i];
        auto &loss = predicted.loss[i];
        std::rotate(ids.begin(), ids.begin() + rank, ids.begin() + rank + 1);
        std::rotate(loss.begin(), loss.begin() + rank, loss.begin() + rank + 1);
    }
    stats.feasible = stats.placed == cells;
    stats.seconds = elapsed(start);
    return position;
}
// 运行入口：加载数据→联动改选→LEMON及顺序改善→写出坐标；构建和外部评估不在这里。
int main(int argc, char **argv) {
    try {
        const char *weight = std::getenv("MOVEMENT_EXCESS_WEIGHT");
        if (weight) excess_weight = std::stod(weight);
        const char *rounds = std::getenv("LEGALIZER_WHOLE_ROUNDS");
        if (rounds) whole_round_limit = std::stoi(rounds);
        const char *reduction = std::getenv("LEGALIZER_FLOW_REDUCTION");
        simplify_flow = reduction && reduction[0] != '0';
        reduce_constraints = reduction && reduction[0] == '2';
        flow_profile_path = std::getenv("LEGALIZER_FLOW_PROFILE");
        enable_source_plan = true;
        auto begin = Clock::now();
        Times times;
        Counts count;
        auto start = Clock::now();
        Scene s = load_scene(argv[1]);
        s.edge_weight = argc >= 6 ? std::stod(argv[5]) : 0;
        if (argc >= 7) distance_weight = std::stod(argv[6]);
        if (argc >= 8) congestion_weight = std::stod(argv[7]);
        if (argc >= 9) activation_weight = std::stod(argv[8]);
        if (argc >= 10) eviction_weight = std::stod(argv[9]);
        if (argc >= 11) eviction_count_weight = std::stod(argv[10]);
        if (argc >= 12) solver_threads = std::stoi(argv[11]);
        if (argc >= 13) order_anchor_fraction = std::stod(argv[12]);
        if (argc >= 14) joint_near_rescue = std::stoi(argv[13]) != 0;
        times.load = elapsed(start);
        start = Clock::now();
        ChannelTable table(s);
        times.channels = elapsed(start);
        start = Clock::now();
        auto p = predictions(s, table, argv[2]);
        double prediction_load = elapsed(start);
        SweepStats sweep_stats;
        std::vector<I> seed;
        if (argc < 15 && std::getenv("LEGALIZER_CAPACITY_SWEEP"))
            seed = seed_capacity(s, table, p, sweep_stats);
        start = Clock::now();
        Graph g(s, table, p, times, count);
        times.activation += elapsed(start);
        I event_limit = argc >= 5 ? std::stoi(argv[4]) : I(s.cells.size() / 8);
        FlowResult result;
        if (argc < 15) {
            for (I i = 0; i < I(seed.size()); ++i) {
                if (seed[i] != INT32_MIN)
                    g.key[i] = seed[i] + s.cells[i].w * .5;
            }
            Repair(g, 8, event_limit, congestion_weight).run();
            result = finish_with_reinsertion(g);
        } else {
            // 对最终布局中的全部超限单元复用同一个重放过程，最多一遍。
            auto seed = npy<I>(argv[14], "<i4");
            Predictions current = p;
            for (I i = 0; i < I(s.cells.size()); ++i) {
                I id = seed[4 * i + 2], at = 1;
                current.ids[i].fill(-1);
                current.loss[i].fill(0);
                current.ids[i][0] = id;
                for (I k = 0; k < CANDIDATES && at < CANDIDATES; ++k)
                    if (p.ids[i][k] >= 0 && p.ids[i][k] != id)
                        current.ids[i][at++] = p.ids[i][k];
            }
            Graph work(s, table, current, times, count);
            FlowResult previous;
            previous.ran = true;
            previous.x.resize(s.cells.size());
            previous.selected.resize(s.cells.size());
            auto movement = [&](I i, L x, I cid) {
                return std::llabs(x * s.pitch - s.cells[i].anchor) +
                       std::llabs(L(table.all[cid].row) * s.height + s.origin_y - s.original_xy[2 * i + 1]);
            };
            for (I i = 0; i < I(s.cells.size()); ++i) {
                previous.x[i] = seed[4 * i];
                previous.selected[i] = seed[4 * i + 2];
                work.key[i] = previous.x[i] + s.cells[i].w * .5;
                work.insert(i, false);
                if (movement(i, previous.x[i], previous.selected[i]) > s.movement_limit * s.height)
                    work.source_removed.push_back(i);
            }
            // 接受准则是位移质量项Sam*Smm；这是优化目标，不是结果合法性复查。
            auto quality = [&](const FlowResult &f) {
                double sum[4]{}, population[4]{}, maximum = 0, excessive = 0, excess_length = 0;
                for (I i = 0; i < I(s.cells.size()); ++i) {
                    I cid = f.selected.empty() ? current.ids[i][0] : f.selected[i];
                    double d = double(movement(i, f.x[i], cid)) / s.height;
                    sum[s.cells[i].h - 1] += d;
                    population[s.cells[i].h - 1] += 1;
                    maximum = std::max(maximum, d);
                    if (d > s.movement_limit) excessive += d;
                    excess_length += std::max(0., d - s.movement_limit);
                }
                double average = 0;
                for (I h = 0; h < 4; ++h)
                    if (population[h]) average += sum[h] / population[h] / 4;
                return average * (1 + maximum / 100 * std::max(1., excessive / s.movement_limit)) + excess_weight * excess_length / s.cells.size();
            };
            result = previous;
            if (!work.source_removed.empty()) {
                work.source_ready = true;
                work.counts.final_bad = work.source_removed.size();
                auto candidate = finish_with_reinsertion(work);
                if (candidate.ran && quality(candidate) < quality(previous))
                    result = std::move(candidate);
            }
        }
        if (result.ran)
            save_positions(argv[3], g, result);
        if (flow_profile_path) {
            std::ofstream profile(flow_profile_path);
            profile << "round,cells,arcs,seconds\n";
            for (const auto &sample : times.flow_samples)
                profile << sample.round << ',' << sample.cells << ',' << sample.arcs << ',' << sample.seconds << '\n';
        }
        struct rusage usage;
        getrusage(RUSAGE_SELF, &usage);
        std::cout << std::setprecision(10) << "{\"status\":\""
                  << (result.ran ? "feasible" : "infeasible_top4") << "\",\"cells\":" << s.cells.size()
                  << ",\"rows\":" << s.rows << ",\"channels\":" << table.all.size()
                  << ",\"event_limit\":" << event_limit
                  << ",\"coefficients\":{\"network_loss\":1,\"distance\":" << distance_weight
                  << ",\"congestion\":" << congestion_weight << ",\"activation\":" << activation_weight
                  << ",\"eviction\":" << eviction_weight << ",\"edge\":" << s.edge_weight
                  << ",\"eviction_count\":" << eviction_count_weight << "}"
                  << ",\"event_budget_reached\":" << (count.budget ? "true" : "false")
                  << ",\"prediction_load_s\":" << prediction_load << ",\"wall_s\":" << elapsed(begin)
                  << ",\"peak_rss_bytes\":" << L(usage.ru_maxrss) * 1024
                  << ",\"chain_order\":{\"tested\":" << chain_stats.tested
                  << ",\"feasible\":" << chain_stats.feasible
                  << ",\"accepted\":" << chain_stats.accepted
                  << ",\"positions\":" << chain_stats.positions
                  << ",\"passed\":" << chain_stats.passed
                  << ",\"seconds\":" << chain_stats.seconds << "}"
                  << ",\"cross_row\":{\"tested\":" << cross_stats.tested
                  << ",\"feasible\":" << cross_stats.feasible
                  << ",\"accepted\":" << cross_stats.accepted
                  << ",\"multiple\":" << cross_stats.multiple
                  << ",\"seconds\":" << cross_stats.seconds << "}"
                  << ",\"horizontal_L1_dbu\":" << result.objective
                  << ",\"capacity_sweep\":{\"feasible\":" << (sweep_stats.feasible ? "true" : "false")
                  << ",\"overloaded_resources\":" << sweep_stats.overloaded_resources
                  << ",\"missing_sites\":" << sweep_stats.missing_sites
                  << ",\"reassigned\":" << sweep_stats.reassigned
                  << ",\"placed\":" << sweep_stats.placed
                  << ",\"over_limit\":" << (sweep_stats.placed ? sweep_stats.over_limit : -1)
                  << ",\"seconds\":" << sweep_stats.seconds << "}"
                  << ",\"fallback\":{\"removed\":" << fallback.removed
                  << ",\"inserted\":" << fallback.inserted << ",\"outside_top16\":" << fallback.outside_topk
                  << ",\"unplaced\":" << fallback.unplaced << ",\"evicted_core\":" << fallback.evicted
                  << ",\"ripup_candidates\":" << fallback.ripup_candidates
                  << ",\"push_attempts\":" << fallback.push_attempts
                  << ",\"push_inserted\":" << fallback.push_inserted
                  << ",\"order_recovered\":" << fallback.order_recovered
                  << ",\"push_seconds\":" << fallback.push_seconds
                  << ",\"channels_tried\":" << fallback.channels_tried
                  << ",\"core_and_free_index_s\":" << fallback.free_index
                  << ",\"insertion_s\":" << fallback.insertion
                  << ",\"full_refinement_s\":" << fallback.refinement << "},\"times\":{";
        bool comma = false;
#define OUT(field, object)                                                                                   \
    do {                                                                                                     \
        if (comma)                                                                                           \
            std::cout << ',';                                                                                \
        comma = true;                                                                                        \
        std::cout << '\"' << #field << "\":" << object.field;                                                \
    } while (0)
        OUT(load, times);
        OUT(channels, times);
        OUT(activation, times);
        OUT(initial_check, times);
        OUT(witness, times);
        OUT(candidate, times);
        OUT(dp, times);
        OUT(plan, times);
        OUT(links, times);
        OUT(incremental, times);
        OUT(flow_build, times);
        OUT(flow_solve, times);
        OUT(final_check, times);
        OUT(core_seed, times);
        OUT(joint_build, times);
        OUT(joint_solve, times);
        OUT(flow_calls, times);
        OUT(spacing_arcs, times);
        std::cout << "},\"counts\":{";
        comma = false;
        OUT(events, count);
        OUT(moves, count);
        OUT(distinct, count);
        OUT(exhausted, count);
        OUT(transfers, count);
        OUT(initial_bad, count);
        OUT(final_bad, count);
        OUT(dp_calls, count);
        OUT(dp_states, count);
        OUT(plans, count);
        OUT(relaxed, count);
        OUT(partial_batches, count);
        OUT(proven_first, count);
        OUT(joint_lp_calls, count);
        OUT(joint_removed, count);
        OUT(joint_partial, count);
        OUT(cost_cache_builds, count);
        OUT(expanded_options, count);
        OUT(candidates, count);
        OUT(tested, order_stats);
        OUT(changed, order_stats);
        OUT(gain_dbu, order_stats);
        OUT(seconds, order_stats);
        OUT(whole_rounds, count);
        OUT(whole_selected_round, count);
        OUT(whole_initial_charge, count);
        OUT(whole_selected_charge, count);
        OUT(whole_high_sites, count);
        OUT(whole_selected_partial, count);
        std::cout << "}}" << std::endl;
        return result.ran ? 0 : 3;
    } catch (const std::exception &e) {
        std::cerr << e.what() << std::endl;
        return 1;
    }
}
