// 阶段五：兼容槽位两遍置换；只保留算法接受条件，不重复审计输出排列。
// Exact C++ port of the two-pass Python slot-identity diagnostic.
// Group IDs encode identical master, actual orientation and fence membership.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <numeric>
#include <stdexcept>
#include <string>
#include <vector>

using I = int32_t;
using L = int64_t;
using Clock = std::chrono::steady_clock;

void need(bool value, const char *message) {
    if (!value)
        throw std::runtime_error(message);
}

template <class T> std::vector<T> load(const std::string &path, const char *dtype) {
    std::ifstream file(path, std::ios::binary);
    need(bool(file), "Missing input");
    char prefix[10];
    file.read(prefix, 10);
    unsigned length = static_cast<unsigned char>(prefix[8]) + 256 * static_cast<unsigned char>(prefix[9]);
    std::string header(length, ' ');
    file.read(&header[0], length);
    auto start = file.tellg();
    file.seekg(0, std::ios::end);
    size_t bytes = static_cast<size_t>(file.tellg() - start);
    file.seekg(start);
    std::vector<T> values(bytes / sizeof(T));
    file.read(reinterpret_cast<char *>(values.data()), bytes);
    need(bool(file), "Truncated NPY");
    return values;
}

void save(const std::string &path, const std::vector<I> &values) {
    std::string header =
        "{'descr': '<i4', 'fortran_order': False, 'shape': (" + std::to_string(values.size()) + ",), }";
    header += std::string((64 - (10 + header.size() + 1) % 64) % 64, ' ') + '\n';
    std::ofstream file(path, std::ios::binary);
    file.write("\x93NUMPY\x01\x00", 8);
    file.put(header.size() & 255);
    file.put(header.size() >> 8);
    file.write(header.data(), header.size());
    file.write(reinterpret_cast<const char *>(values.data()), values.size() * sizeof(I));
    need(bool(file), "Cannot write assignment");
}

struct Group {
    std::vector<L> rows;
    std::vector<std::vector<std::pair<L, I>>> slots;
};

int main(int argc, char **argv) {
    try {
        auto begin = Clock::now();
        std::string root = argv[1];
        auto original = load<L>(root + "/original.npy", "<i8");
        auto xy = load<L>(root + "/slots.npy", "<i8");
        auto labels = load<I>(root + "/groups.npy", "<i4");
        I n = labels.size();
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
        std::vector<I> assigned(n), owner(n), order(n);
        std::iota(assigned.begin(), assigned.end(), 0);
        owner = assigned;
        order = assigned;
        std::vector<L> costs(n);
        for (I i = 0; i < n; ++i)
            costs[i] = distance(i, i);
        L before_sum = std::accumulate(costs.begin(), costs.end(), L(0));
        L before_max = *std::max_element(costs.begin(), costs.end()), swaps = 0;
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
                L best_gain = 0, best_a = 0, best_b = 0;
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
                        L a = distance(i, assigned[j]), b = distance(j, assigned[i]);
                        L gain = costs[i] + costs[j] - a - b;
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
                    ++swaps;
                }
            }
        }
        L after_sum = std::accumulate(costs.begin(), costs.end(), L(0)),
          after_max = *std::max_element(costs.begin(), costs.end()), changed = 0;

        for (I i = 0; i < n; ++i) {
            changed += assigned[i] != i;
        };
        save(argv[2], assigned);
        std::cout.precision(12);
        std::cout << "{\"algorithm_seconds\":" << std::chrono::duration<double>(Clock::now() - begin).count()
                  << ",\"swaps\":" << swaps << ",\"changed_instances\":" << changed
                  << ",\"sum_L1_dbu_before\":" << before_sum << ",\"sum_L1_dbu_after\":" << after_sum
                  << ",\"max_L1_dbu_before\":" << before_max << ",\"max_L1_dbu_after\":" << after_max << "}"
                  << std::endl;
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << std::endl;
        return 1;
    }
}
