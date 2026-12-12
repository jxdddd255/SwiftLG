#include "cxx14_compat.hpp"
// 单条带容量的最小费用流，以及由小数支持关系引导的整单元容量传播。
#include <lemon/smart_graph.h>
#include <lemon/network_simplex.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <numeric>
#include <thread>
#include <tuple>
#include <vector>
#ifdef _WIN32
#define EXPORT_FUNCTION extern "C" __declspec(dllexport)
#else
#define EXPORT_FUNCTION extern "C"
#endif
using I = int32_t;
using L = int64_t;
using Clock = std::chrono::steady_clock;
constexpr I choices = 16;
double elapsed(Clock::time_point started) {
    return std::chrono::duration<double>(Clock::now() - started).count();
}
// 每个单元供应其宽度，每条带向汇点提供自身宽度容量。结果允许一个单元拆成多股site流量。
EXPORT_FUNCTION I solve_transport(I cells, I channels, const I *widths, const I *ids,
    const I *capacity, const L *prices, L *flows, double *statistics) {
    const auto started = Clock::now();
    using Graph = lemon::SmartDigraph;
    Graph graph;
    std::vector<Graph::Node> nodes;
    for (I i = 0; i <= cells + channels; ++i)
        nodes.push_back(graph.addNode());
    const I sink = cells + channels;
    Graph::ArcMap<L> upper(graph), cost(graph);
    Graph::NodeMap<L> supply(graph, 0);
    std::vector<std::pair<I, Graph::Arc>> options;
    for (I i = 0; i < cells; ++i) {
        supply[nodes[i]] = widths[i];
        supply[nodes[sink]] -= widths[i];
        for (I k = 0; k < choices; ++k) {
            const I index = choices * i + k;
            if (ids[index] < 0)
                continue;
            const auto edge = graph.addArc(nodes[i], nodes[cells + ids[index]]);
            upper[edge] = widths[i];
            cost[edge] = prices[index];
            options.emplace_back(index, edge);
        }
    }
    for (I c = 0; c < channels; ++c) {
        const auto edge = graph.addArc(nodes[cells + c], nodes[sink]);
        upper[edge] = capacity[c];
        cost[edge] = 0;
    }
    lemon::NetworkSimplex<Graph, L, L> solver(graph);
    statistics[0] = elapsed(started);
    const auto solve_started = Clock::now();
    const auto status = solver.upperMap(upper).costMap(cost).supplyMap(supply).run();
    statistics[1] = elapsed(solve_started);
    statistics[2] = graph.nodeNum();
    statistics[3] = graph.arcNum();
    std::fill(flows, flows + cells * choices, 0);
    if (status != decltype(solver)::OPTIMAL)
        return status == decltype(solver)::INFEASIBLE ? 1 : 2;
    for (const auto &entry : options)
        flows[entry.first] = solver.flow(entry.second);
    return 0;
}
struct Partition {
    std::vector<I> parent;
    explicit Partition(I size) : parent(size) { std::iota(parent.begin(), parent.end(), 0); }
    I find(I x) {
        while (parent[x] != x) {
            parent[x] = parent[parent[x]];
            x = parent[x];
        }
        return x;
    }
    void join(I a, I b) {
        a = find(a);
        b = find(b);
        if (a != b)
            parent[std::max(a, b)] = std::min(a, b);
    }
};
struct Move {
    I cell;
    I before;
    I after;
};
struct Counters {
    L moves = 0, searches = 0, failed = 0, largest_chain = 0;
};
struct Propagation {
    const I *widths;
    const I *ids;
    const I *capacity;
    const L *flow;
    const L *cost;
    const std::vector<std::vector<I>> &members;
    std::vector<L> &load;
    I *selection;
    I *marks;
    std::vector<I> seen;
    I epoch = 0;
    Counters counts;
    void move(I cell, I rank, std::vector<Move> &path) {
        const I before = selection[cell];
        path.push_back({cell, before, rank});
        load[ids[choices * cell + before]] -= widths[cell];
        load[ids[choices * cell + rank]] += widths[cell];
        selection[cell] = rank;
    }
    void rollback(std::vector<Move> &path, size_t checkpoint) {
        while (path.size() > checkpoint) {
            const auto last = path.back();
            load[ids[choices * last.cell + last.after]] -= widths[last.cell];
            load[ids[choices * last.cell + last.before]] += widths[last.cell];
            selection[last.cell] = last.before;
            path.pop_back();
        }
    }
    bool room(I channel, L need, std::vector<Move> &path) {
        ++counts.searches;
        if (capacity[channel] - load[channel] >= need)
            return true;
        if (seen[channel] == epoch)
            return false;
        seen[channel] = epoch;
        std::vector<std::tuple<L, L, I, I>> options;
        for (I cell : members[channel]) {
            const I current = selection[cell];
            if (ids[choices * cell + current] != channel)
                continue;
            for (I rank = 0; rank < choices; ++rank) {
                const I index = choices * cell + rank;
                if (rank == current || flow[index] == 0)
                    continue;
                const L delta = L(widths[cell]) * (cost[index] - cost[choices * cell + current]);
                options.emplace_back(delta, -flow[index], cell, rank);
            }
        }
        std::sort(options.begin(), options.end());
        const size_t checkpoint = path.size();
        for (const auto &option : options) { const auto delta = std::get<0>(option); const auto mass = std::get<1>(option); const auto cell = std::get<2>(option); const auto rank = std::get<3>(option);
            if (ids[choices * cell + selection[cell]] != channel)
                continue;
            const I target = ids[choices * cell + rank];
            if (seen[target] == epoch)
                continue;
            const size_t before = path.size();
            if (room(target, widths[cell], path)) {
                move(cell, rank, path);
                if (capacity[channel] - load[channel] >= need)
                    return true;
            } else {
                rollback(path, before);
            }
        }
        rollback(path, checkpoint);
        return false;
    }
    void resolve(const std::vector<I> &channels) {
        std::vector<I> sources = channels;
        std::sort(sources.begin(), sources.end(), [&](I a, I b) {
            const L da = load[a] - capacity[a], db = load[b] - capacity[b];
            return da != db ? da > db : a < b;
        });
        for (I source : sources) {
            if (load[source] <= capacity[source])
                continue;
            ++epoch;
            std::vector<Move> path;
            if (room(source, 0, path)) {
                counts.moves += path.size();
                counts.largest_chain = std::max(counts.largest_chain, L(path.size()));
                for (const auto &step : path)
                    marks[step.cell] = 3;
            } else {
                ++counts.failed;
            }
        }
    }
};
// 跨条带小数单元定义传播分量；不同分量无公共单元或容量，线程使用相同顺序独立处理。
// marks为1表示LP已完整归属，2表示取最高份额，3表示经传播改选。
EXPORT_FUNCTION void propagate(I cells, I channels, const I *widths, const I *ids, const I *capacity,
    const L *flows, const L *prices, I threads, I *selection, I *marks, double *statistics) {
    const auto started = Clock::now();
    Partition partition(channels);
    std::vector<std::vector<I>> members(channels);
    std::vector<L> load(channels, 0);
    L split = 0;
    for (I i = 0; i < cells; ++i) {
        I best = 0, first = -1, support = 0;
        for (I k = 0; k < choices; ++k) {
            const I index = choices * i + k;
            if (flows[index] <= 0)
                continue;
            if (flows[index] > flows[choices * i + best])
                best = k;
            if (first < 0)
                first = ids[index];
            else
                partition.join(first, ids[index]);
            ++support;
        }
        selection[i] = best;
        marks[i] = support == 1 ? 1 : 2;
        load[ids[choices * i + best]] += widths[i];
        if (support > 1) {
            ++split;
            for (I k = 0; k < choices; ++k)
                if (flows[choices * i + k] > 0)
                    members[ids[choices * i + k]].push_back(i);
        }
    }
    std::vector<std::vector<I>> groups(channels);
    for (I c = 0; c < channels; ++c)
        if (!members[c].empty())
            groups[partition.find(c)].push_back(c);
    std::vector<I> tasks;
    for (I c = 0; c < channels; ++c)
        if (!groups[c].empty())
            tasks.push_back(c);
    std::vector<std::atomic<I>> owner(channels);
    for (auto &mark : owner)
        mark.store(-1, std::memory_order_relaxed);
    std::atomic<I> next{0};
    const I worker_count = std::min(threads, std::max(I(1), I(tasks.size())));
    std::vector<Counters> measurements(worker_count);
    auto work = [&](I worker) {
        Propagation algorithm{widths, ids, capacity, flows, prices, members, load, selection, marks,
                              std::vector<I>(channels, 0)};
        for (;;) {
            const I task = next.fetch_add(1);
            if (task >= I(tasks.size()))
                break;
            const auto &group = groups[tasks[task]];
            for (I c : group) {
                I empty = -1;
                if (!owner[c].compare_exchange_strong(empty, worker))
                    std::terminate();
            }
            algorithm.resolve(group);
            for (I c : group)
                owner[c].store(-1, std::memory_order_release);
        }
        measurements[worker] = algorithm.counts;
    };
    std::vector<std::thread> workers;
    for (I t = 1; t < worker_count; ++t)
        workers.emplace_back(work, t);
    work(0);
    for (auto &worker : workers)
        worker.join();
    statistics[0] = elapsed(started);
    statistics[1] = split;
    statistics[2] = tasks.size();
    for (I c = 0; c < channels; ++c) {
        statistics[3] += load[c] > capacity[c];
        statistics[4] += std::max(L(0), load[c] - capacity[c]);
    }
    for (const auto &counter : measurements) {
        statistics[5] += counter.moves;
        statistics[6] += counter.searches;
        statistics[7] += counter.failed;
        statistics[8] = std::max(statistics[8], double(counter.largest_chain));
    }
    for (I c : tasks)
        statistics[9] = std::max(statistics[9], double(groups[c].size()));
}
