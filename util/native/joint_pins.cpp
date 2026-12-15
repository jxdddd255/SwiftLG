#include <memory>
#include "cxx14_compat.hpp"
// 固定行和多行高单元，先按现有顺序横移，再尝试相邻交换。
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
                    int right_barrier, Risk risk, Gap gap, const std::vector<const std::vector<Point>*> &profiles, L *positions, L ox, L oy,
                    L pitch, L rh, L limit, L pin_price, int edge_weight, L *stats) {
    if (chain.empty()) return;
    // Keep the seed feasible. A cell inside its displacement budget stays
    // inside, and an existing violation can only keep or reduce its distance.
    for (auto &w : chain) {
        const Cell &c=cells[w.id];
        const L dy=std::abs(oy+c.row*rh-c.gy);
        const L radius=std::max(limit-dy,std::abs(ox+c.x*pitch-c.gx));
        w.low=std::max(w.low,-floor_div(ox-c.gx+radius,pitch));
        w.high=std::min(w.high,floor_div(c.gx-ox+radius,pitch));
    }
    for (size_t i = 1; i < chain.size(); ++i)
        chain[i].low = std::max(chain[i].low, chain[i-1].low + cells[chain[i-1].id].width);
    for (size_t i = chain.size()-1; i > 0; --i)
        chain[i-1].high = std::min(chain[i-1].high, chain[i].high - cells[chain[i-1].id].width);
    auto unary = [&](const Cell &c, L x) {
        L distance = std::abs(ox + x*pitch - c.gx) + std::abs(oy + c.row*rh - c.gy);
        return L(std::llround(height_weights[c.height]*distance)) + (distance<=limit?0:L(std::llround(joint_excess_weight*(distance-limit)))) + pin_price*risk(c, x);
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
    // On clean rows the objective is local compaction. Neighbouring
    // moves within one row height suffice, and retain every current site.
    if (!old_pins) {
        const L reach=std::max<L>(1,rh/pitch);
        for (auto &w:chain) {
            const L x=cells[w.id].x;
            w.low=std::max(w.low,x-reach);
            w.high=std::min(w.high,x+reach);
        }
    }
    std::vector<size_t> offset(chain.size()+1);
    for(size_t k=0;k<chain.size();++k)
        offset[k+1]=offset[k]+size_t(chain[k].high-chain[k].low+1);
    std::unique_ptr<int[]> parents(new int[offset.back()]);
    std::deque<int> deficient;
    std::vector<L> previous, current;
    L previous_low = 0, previous_width = 0;
    for (size_t i = 0; i < chain.size(); ++i) {
        auto &window = chain[i];
        const Cell &c = cells[window.id];
        current.resize(size_t(window.high-window.low+1));
        deficient.clear();
        stats[5] += current.size();
        L spacing = i ? gap(chain[i-1].id, window.id) : 0;
        L prefix = infinity;
        int prefix_id = -1;
        size_t feasible_cursor = 0, spaced_cursor = 0;
        // When spacing is zero the prefix already covers every feasible predecessor.
        // With zero required spacing each additional site unlocks just
        // one more predecessor. A strict comparison keeps the first tie.
        if (i && !spacing && (i+1<chain.size() || right_barrier<0)) {
            const auto &profile=*profiles[window.id];
            auto it=std::upper_bound(profile.begin(),profile.end(),window.low,
                [](L x,const Point &p){return x<p.first;});
            L price=it==profile.begin()?0:pin_price*std::prev(it)->second;
            const double weight=height_weights[c.height];
            const L dy=std::abs(oy+c.row*rh-c.gy);
            const L integerWeight=L(weight);
            const bool integral=weight==double(integerWeight);
            const L first=window.low-previous_width-previous_low;
            size_t cursor=0;
            int *parent=parents.get()+offset[i];
            for (size_t k=0;k<current.size();++k) {
                while (cursor<previous.size() && L(cursor)<=first+L(k)) {
                    if (previous[cursor]<prefix) {
                        prefix=previous[cursor];
                        prefix_id=int(cursor);
                    }
                    ++cursor;
                }
                const L x=window.low+L(k);
                if (it!=profile.end() && it->first==x) {
                    price=pin_price*it->second;
                    ++it;
                }
                const L distance=std::abs(ox+x*pitch-c.gx)+dy;
                const L move=integral?integerWeight*distance:L(std::llround(weight*distance));
                current[k]=prefix+price+move+(distance<=limit?0:L(std::llround(joint_excess_weight*(distance-limit))));
                parent[k]=prefix_id;
            }
        } else for (L x = window.low; x <= window.high; ++x) {
            L best = 0;
            int predecessor = -1;
            if (i) {
                L feasible_end = x-previous_width;
                L spaced_end = feasible_end-spacing;
                while (spacing>0 && feasible_cursor < previous.size() && previous_low+L(feasible_cursor) <= feasible_end) {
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
            parents[offset[i]+state] = predecessor;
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
        predecessor = parents[offset[i]+predecessor];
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
                        L ox, L oy, L pitch, L rh, double limit_rows, int,
                        int edge_weight, L *positions, L *stats, double sam,
                        double pin_factor, double edge_factor, const double *weights, double *measured) {
    auto stage_start = std::chrono::steady_clock::now();
    for (int h=1; h<=4; ++h) height_weights[h]=weights[h];
    std::vector<std::vector<const L *>> master_pins(masters);
    std::vector<RowObstacles> obstacles(rows);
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
    // The seed pass owns the row, then DP just reads the same profile.
    std::vector<const std::vector<Point>*> cell_profile(n);
    auto build_profile = [&](int y, const Cell &c) {
        auto &profiles = row_profiles[y];
        auto key = std::make_pair(c.master,c.orientation);
        auto item = profiles.find(key);
        if (item == profiles.end())
            item = profiles.emplace(key, risk_profile(c,c.orientation,ox,oy+c.row*rh,
                pitch,rh,master_pins[c.master],obstacles[y])).first;
        return &item->second;
    };
    std::vector<L> seed_by_row(rows,0);
    std::atomic<int> seed_row{0};
    auto count_seed = [&]() {
        for (int y=seed_row.fetch_add(1); y<rows; y=seed_row.fetch_add(1))
            for (int id : row_cells[y])
                if (cells[id].row==y) {
                    cell_profile[id]=build_profile(y,cells[id]);
                    seed_by_row[y]+=risk_at(*cell_profile[id],cells[id].x);
                }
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
    // Preserve fractional pin costs until converting to the DP half-DBU unit.
    const L pin_price=L(std::nearbyint(alpha*pin_factor*rh));
    edge_weight=int(std::nearbyint(scale*edge_factor));
    auto seed_finished=std::chrono::steady_clock::now();
    measured[0]=seed; measured[1]=alpha; measured[2]=double(pin_price)/rh;
    measured[3]=double(pin_price)/rh; measured[4]=edge_weight;
    measured[5]=std::chrono::duration<double>(seed_finished-stage_start).count();
    std::vector<std::array<L, 10>> row_stats(rows);
    std::atomic<int> next_row{0};
    auto work = [&]() {
        for (int y = next_row.fetch_add(1); y < rows; y = next_row.fetch_add(1)) {
            auto &ids = row_cells[y];
            std::sort(ids.begin(), ids.end(), [&](int a, int b) { return cells[a].x < cells[b].x; });
            auto risk = [&](const Cell &c, L x) { return risk_at(*cell_profile[&c-cells],x); };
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
                optimize_chain(cells, chain, left_barrier, right_barrier, risk, gap, cell_profile, positions,
                    ox, oy, pitch, rh, L(std::llround(limit_rows*rh)), pin_price, edge_weight, row_stats[y].data());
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
            auto &st=row_stats[y];
            // The two outer endpoints stay fixed, so only three gaps can change.
            const L limit=L(std::llround(limit_rows*rh));
            auto displacement=[&](int i,L x) {
                return std::abs(ox+x*pitch-cells[i].gx)+std::abs(oy+y*rh-cells[i].gy);
            };
            // An exchange can expose new neighbors on either side.
            // Alternate direction and stop after a stationary sweep.
            for (int pass=0;pass<4;++pass) {
                const L prior=st[7];
                for (size_t step=1;step<ids.size();++step) {
                    const size_t k=(pass&1) ? ids.size()-step : step;
                    const int a=ids[k-1],b=ids[k];
                    if (cells[a].height!=1 || cells[b].height!=1) continue;
                    const L x=positions[a], z=positions[b], end=z+cells[b].width;
                    const L u=end-cells[a].width;
                    if (u>cells[a].right || x<cells[b].left) continue;
                    const L da=displacement(a,x), db=displacement(b,z);
                    const L na=displacement(a,u), nb=displacement(b,x);
                    if (na>std::max(da,limit) || nb>std::max(db,limit)) continue;
                    const bool shorter=na+nb<da+db && std::max(na,nb)<=std::max(da,db);
                    if (!shorter && !st[1]) continue;
                    const int pins=risk(cells[a],x)+risk(cells[b],z);
                    if (!pins && !shorter) continue;
                    const int gain=pins-risk(cells[a],u)-risk(cells[b],x);
                    if (gain<0 || (!gain && !shorter)) continue;
                    auto bad_edges=[&](int left,int right) {
                        int count=z-x-cells[a].width<gap(left,right);
                        if (k>1) {
                            const int i=ids[k-2];
                            count+=x-positions[i]-cells[i].width<gap(i,left);
                        }
                        if (k+1<ids.size()) count+=positions[ids[k+1]]-end<gap(right,ids[k+1]);
                        return count;
                    };
                    auto cost=[&](L d) {
                        return L(std::llround(height_weights[1]*d))
                             + L(std::llround(joint_excess_weight*std::max(L(0),d-limit)));
                    };
                    const int fewer_edges=bad_edges(a,b)-bad_edges(b,a);
                    if (!gain && fewer_edges!=0) continue;
                    const L saving=pin_price*gain+rh*edge_weight*fewer_edges
                                  +cost(da)+cost(db)-cost(na)-cost(nb);
                    if (saving<=0) continue;
                    st[1]-=gain;
                    st[2]+=(u!=cells[a].x)+(x!=cells[b].x)-(x!=cells[a].x)-(z!=cells[b].x);
                    st[4]+=saving;
                    ++st[7]; st[8]+=gain;
                    st[9]+=gain==0;
                    positions[a]=u;
                    positions[b]=x;
                    std::swap(ids[k-1],ids[k]);
                }
                if (st[7]==prior) break;
            }
        }
    };
    std::vector<std::thread> workers;
    for (int i = 1; i < std::min(8,rows); ++i) workers.emplace_back(work);
    work();
    for (auto &worker : workers) worker.join();
    measured[6]=std::chrono::duration<double>(std::chrono::steady_clock::now()-seed_finished).count();
    for (const auto &row : row_stats)
        for (int k = 0; k < 10; ++k) stats[k] += row[k];
}
