#include "cxx14_compat.hpp"
// 固定行、顺序及高单元，联合优化单行链的横坐标。
// 非凸引脚/间距计数用精确格点DP；可行前驱用前缀最小值与单调队列。
#include "pin_geometry.hpp"
#include <deque>
#include <chrono>
double height_weights[5]={1,1,1,1,1};
EXPORT void set_height_weights(const double *weights) { for(int h=1;h<=4;++h) height_weights[h]=weights[h]; }
double joint_excess_weight=16.;
EXPORT void set_excess_weight(double weight) { joint_excess_weight=weight; }
struct PositionWindow { int id; L low, high; };
constexpr L infinity = INT64_MAX / 8;
template <typename Risk, typename Gap>
void optimize_chain(const Cell *cells, std::vector<PositionWindow> &chain, int left_barrier,
                    int right_barrier, Risk risk, Gap gap, L *positions, L ox, L oy,
                    L pitch, L rh, L limit, int pin_weight, int edge_weight, L *stats) {
    if (chain.empty()) return;
    for (size_t i = 1; i < chain.size(); ++i)
        chain[i].low = std::max(chain[i].low, chain[i-1].low + cells[chain[i-1].id].width);
    for (size_t i = chain.size()-1; i > 0; --i)
        chain[i-1].high = std::min(chain[i-1].high, chain[i].high - cells[chain[i-1].id].width);
    auto unary = [&](const Cell &c, L x) {
        L distance = std::abs(ox + x*pitch - c.gx) + std::abs(oy + c.row*rh - c.gy);
        return L(std::llround(height_weights[c.height]*distance)) + L(std::llround(joint_excess_weight*std::max(L(0), distance-limit))) + L(pin_weight)*rh*risk(c, x);
    };
    L edge_price = L(edge_weight)*rh;
    auto pair_cost = [&](int a, L ax, int b, L bx) -> L {
        if (a < 0 || b < 0) return 0;
        return bx - ax - cells[a].width < gap(a, b) ? edge_price : 0;
    };
    L old_cost = 0, old_pins = 0;
    for (size_t i = 0; i < chain.size(); ++i) {
        int id = chain[i].id;
        const Cell &c = cells[id];
        old_cost += unary(c, c.x);
        old_pins += risk(c, c.x);
        if (i) old_cost += pair_cost(chain[i-1].id, cells[chain[i-1].id].x, id, c.x);
    }
    const Cell &first = cells[chain.front().id], &last = cells[chain.back().id];
    if (left_barrier >= 0) old_cost += pair_cost(left_barrier, cells[left_barrier].x, chain.front().id, first.x);
    if (right_barrier >= 0) old_cost += pair_cost(chain.back().id, last.x, right_barrier, cells[right_barrier].x);
    stats[0] += old_pins;
    if (!old_pins) return;
    std::vector<std::vector<int>> parents(chain.size());
    std::vector<L> previous, current;
    L previous_low = 0, previous_width = 0;
    for (size_t i = 0; i < chain.size(); ++i) {
        auto &window = chain[i];
        const Cell &c = cells[window.id];
        current.resize(size_t(window.high-window.low+1));
        parents[i].resize(current.size());
        stats[5] += current.size();
        L spacing = i ? gap(chain[i-1].id, window.id) : 0;
        L prefix = infinity;
        int prefix_id = -1;
        size_t feasible_cursor = 0, spaced_cursor = 0;
        std::deque<int> deficient;
        for (L x = window.low; x <= window.high; ++x) {
            L best = 0;
            int predecessor = -1;
            if (i) {
                L feasible_end = x-previous_width;
                L spaced_end = feasible_end-spacing;
                while (feasible_cursor < previous.size() && previous_low+L(feasible_cursor) <= feasible_end) {
                    while (!deficient.empty() && previous[deficient.back()] >= previous[feasible_cursor])
                        deficient.pop_back();
                    deficient.push_back(int(feasible_cursor++));
                }
                while (spaced_cursor < previous.size() && previous_low+L(spaced_cursor) <= spaced_end) {
                    if (previous[spaced_cursor] < prefix) {
                        prefix = previous[spaced_cursor];
                        prefix_id = int(spaced_cursor);
                    }
                    ++spaced_cursor;
                }
                while (!deficient.empty() && size_t(deficient.front()) < spaced_cursor) deficient.pop_front();
                best = prefix;
                predecessor = prefix_id;
                if (!deficient.empty() && previous[deficient.front()]+edge_price < best) {
                    best = previous[deficient.front()]+edge_price;
                    predecessor = deficient.front();
                }
            } else if (left_barrier >= 0) {
                best += pair_cost(left_barrier, cells[left_barrier].x, window.id, x);
            }
            if (i+1 == chain.size() && right_barrier >= 0)
                best += pair_cost(window.id, x, right_barrier, cells[right_barrier].x);
            size_t state = size_t(x-window.low);
            current[state] = best + unary(c, x);
            parents[i][state] = predecessor;
        }
        previous.swap(current);
        previous_low = window.low;
        previous_width = c.width;
    }
    auto best = std::min_element(previous.begin(), previous.end());
    if (*best >= old_cost) { stats[1] += old_pins; return; }
    int predecessor = int(best-previous.begin());
    L new_pins = 0;
    std::vector<L> proposal(chain.size());
    for (size_t i = chain.size(); i-- > 0;) {
        proposal[i] = chain[i].low+predecessor;
        new_pins += risk(cells[chain[i].id], proposal[i]);
        predecessor = parents[i][predecessor];
    }
    // 以同一目标全链比较，避免逐单元移动时忽略对邻居的影响。
    for (size_t i = 0; i < chain.size(); ++i) {
        positions[chain[i].id] = proposal[i];
        stats[2] += proposal[i] != cells[chain[i].id].x;
    }
    stats[1] += new_pins;
    ++stats[3];
    stats[4] += old_cost-*best;
}
// stats: 单行初始引脚、单行新引脚、横移数、改进链数、目标减少、DP状态、固定高单元引脚。
EXPORT void joint_shared(Cell *cells, int n, const L *pins, int np, const L *fixed, int nf,
                        const int *edge_types, const int *spacing, int types, int masters, int rows,
                        L ox, L oy, L pitch, L rh, double limit_rows, int pin_weight,
                        int edge_weight, L *positions, L *stats, double sam,
                        double pin_factor, double edge_factor, const double *weights, double *measured) {
    auto stage_start = std::chrono::steady_clock::now();
    for (int h=1; h<=4; ++h) height_weights[h]=weights[h];
    std::vector<std::vector<const L *>> master_pins(masters), obstacles(rows);
    L margin = 0, max_height = 0;
    for (int i = 0; i < np; ++i) {
        const L *p = pins+8*i;
        master_pins[p[0]].push_back(p);
        margin = std::max({margin, std::abs(p[5]), std::abs(p[7])});
    }
    std::vector<std::vector<int>> row_cells(rows);
    for (int i = 0; i < n; ++i) {
        const Cell &c = cells[i];
        positions[i] = c.x;
        max_height = std::max(max_height, c.height);
        for (L y = c.row; y < c.row+c.height; ++y) row_cells[y].push_back(i);
    }
    for (int i = 0; i < nf; ++i) {
        const L *p = fixed+8*i;
        L low = floor_div(p[3]-oy-max_height*rh-margin, rh)+1;
        L high = floor_div(p[5]+margin-oy-1, rh);
        for (L y = std::max(L(0), low); y <= std::min(L(rows-1), high); ++y) obstacles[y].push_back(p);
    }
    // The seed count and DP consume the same row/master/orientation profiles.
    // Each row is owned by one thread in each pass; only the join separates passes.
    std::vector<std::map<std::pair<L,L>, std::vector<Point>>> row_profiles(rows);
    auto profile_risk = [&](int y, const Cell &c, L x) {
        auto &profiles = row_profiles[y];
        auto key = std::make_pair(c.master,c.orientation);
        auto item = profiles.find(key);
        if (item == profiles.end())
            item = profiles.emplace(key, risk_profile(c,c.orientation,ox,oy+c.row*rh,
                pitch,rh,master_pins[c.master],obstacles[y])).first;
        return risk_at(item->second,x);
    };
    std::vector<L> seed_by_row(rows,0);
    std::atomic<int> seed_row{0};
    auto count_seed = [&]() {
        for (int y=seed_row.fetch_add(1); y<rows; y=seed_row.fetch_add(1))
            for (int id : row_cells[y])
                if (cells[id].row==y) seed_by_row[y]+=profile_risk(y,cells[id],cells[id].x);
    };
    std::vector<std::thread> seed_workers;
    for (int i=1; i<std::min(8,rows); ++i) seed_workers.emplace_back(count_seed);
    count_seed();
    for (auto &worker : seed_workers) worker.join();
    L seed=0, singles=0;
    for (L value : seed_by_row) seed+=value;
    for (int i=0; i<n; ++i) singles+=cells[i].height==1;
    double alpha=4*singles/double(n)*sam/(1+seed/double(n));
    int scale=int(std::nearbyint(alpha));
    pin_weight=int(std::nearbyint(scale*pin_factor));
    edge_weight=int(std::nearbyint(scale*edge_factor));
    auto seed_finished=std::chrono::steady_clock::now();
    measured[0]=seed; measured[1]=alpha; measured[2]=scale;
    measured[3]=pin_weight; measured[4]=edge_weight;
    measured[5]=std::chrono::duration<double>(seed_finished-stage_start).count();
    std::vector<std::array<L, 7>> row_stats(rows);
    std::atomic<int> next_row{0};
    auto work = [&]() {
        for (int y = next_row.fetch_add(1); y < rows; y = next_row.fetch_add(1)) {
            auto &ids = row_cells[y];
            std::sort(ids.begin(), ids.end(), [&](int a, int b) { return cells[a].x < cells[b].x; });
            auto risk = [&](const Cell &c, L x) { return profile_risk(y,c,x); };
            auto gap = [&](int a, int b) -> L {
                int right = edge_types[2*a+((cells[a].orientation & 2) ? 0 : 1)];
                int left = edge_types[2*b+((cells[b].orientation & 2) ? 1 : 0)];
                return spacing[right*types+left];
            };
            std::vector<PositionWindow> chain;
            int left_barrier = -1;
            auto flush = [&](int right_barrier) {
                if (right_barrier >= 0)
                    for (auto &w : chain) w.high = std::min(w.high, cells[right_barrier].x-cells[w.id].width);
                optimize_chain(cells, chain, left_barrier, right_barrier, risk, gap, positions,
                    ox, oy, pitch, rh, L(std::llround(limit_rows*rh)), pin_weight, edge_weight, row_stats[y].data());
                chain.clear();
            };
            for (int id : ids) {
                const Cell &c = cells[id];
                if (c.height > 1) {
                    flush(id);
                    left_barrier = id;
                    if (c.row == y) row_stats[y][6] += risk(c,c.x);
                } else {
                    L low = c.left;
                    if (left_barrier >= 0) low = std::max(low, cells[left_barrier].x+cells[left_barrier].width);
                    chain.push_back({id,low,c.right});
                }
            }
            flush(-1);
        }
    };
    std::vector<std::thread> workers;
    for (int i = 1; i < std::min(8,rows); ++i) workers.emplace_back(work);
    work();
    for (auto &worker : workers) worker.join();
    measured[6]=std::chrono::duration<double>(std::chrono::steady_clock::now()-seed_finished).count();
    for (const auto &row : row_stats)
        for (int k = 0; k < 7; ++k) stats[k] += row[k];
}
