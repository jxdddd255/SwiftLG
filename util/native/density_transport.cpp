#include "cxx14_compat.hpp"
// 在原运输图中增加软窗口容量。窗口只影响费用，不限制最终横坐标。
#include "propagation_gcc14.cpp"
EXPORT_FUNCTION I solve_density_transport(I cells, I channels, const I *widths,
    const I *ids, const I *capacity, const L *prices, I buckets, const I *bucket_ids,
    const I *bucket_channel, const I *bucket_capacity, L overflow_price,
    L *flows, double *statistics) {
    const auto started = Clock::now();
    using Graph = lemon::SmartDigraph;
    Graph graph;
    const I bucket_start = cells;
    const I channel_start = cells + buckets;
    const I sink = channel_start + channels;
    std::vector<Graph::Node> nodes;
    for (I i = 0; i <= sink; ++i)
        nodes.push_back(graph.addNode());
    Graph::ArcMap<L> upper(graph), cost(graph);
    Graph::NodeMap<L> supply(graph, 0);
    std::vector<std::pair<I, Graph::Arc>> options;
    L total_width = 0;
    for (I i = 0; i < cells; ++i) {
        supply[nodes[i]] = widths[i];
        total_width += widths[i];
        for (I rank = 0; rank < choices; ++rank) {
            const I index = choices * i + rank;
            if (ids[index] < 0)
                continue;
            const auto edge = graph.addArc(nodes[i], nodes[bucket_start + bucket_ids[index]]);
            upper[edge] = widths[i];
            cost[edge] = prices[index];
            options.emplace_back(index, edge);
        }
    }
    supply[nodes[sink]] = -total_width;
    for (I bucket = 0; bucket < buckets; ++bucket) {
        const auto from = nodes[bucket_start + bucket];
        const auto to = nodes[channel_start + bucket_channel[bucket]];
        auto edge = graph.addArc(from, to);
        upper[edge] = bucket_capacity[bucket];
        cost[edge] = 0;
        // 付费溢出边保留所有原有可行分配，不把软窗口变成不可跨越的分箱。
        edge = graph.addArc(from, to);
        upper[edge] = total_width;
        cost[edge] = overflow_price;
    }
    for (I channel = 0; channel < channels; ++channel) {
        const auto edge = graph.addArc(nodes[channel_start + channel], nodes[sink]);
        upper[edge] = capacity[channel];
        cost[edge] = 0;
    }
    lemon::NetworkSimplex<Graph, L, L> solver(graph);
    statistics[0] = elapsed(started);
    const auto solving = Clock::now();
    const auto status = solver.upperMap(upper).costMap(cost).supplyMap(supply).run();
    statistics[1] = elapsed(solving);
    statistics[2] = graph.nodeNum();
    statistics[3] = graph.arcNum();
    std::fill(flows, flows + cells * choices, 0);
    if (status != decltype(solver)::OPTIMAL)
        return status == decltype(solver)::INFEASIBLE ? 1 : 2;
    for (const auto &entry : options)
        flows[entry.first] = solver.flow(entry.second);
    return 0;
}
