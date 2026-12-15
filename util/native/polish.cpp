#include "pin_geometry.hpp"
#include <numeric>
#include <unordered_map>
#ifdef _MSC_VER
#include <intrin.h>
#endif
static unsigned firstSet(uint32_t word) {
#ifdef _MSC_VER
    unsigned long bit;
    _BitScanForward(&bit, word);
    return bit;
#else
    return static_cast<unsigned>(__builtin_ctz(word));
#endif
}
#include <functional>
using I = int32_t;
#include "net_boxes.hpp"
#include "search_order.hpp"
struct Place {
    I x, y, o, channel;
};
struct Action {
    I i;
    Place p;
};
EXPORT int polish(const L *shape, const I *index, const I *tmpl, const I *gp, I *out, const I *ch,
                  const I *pg, const I *ro, const I *sym, const I *pad, const L *pins, const L *fixed,
                  const double *term, const double *meta, double *rep) {
    // Layout of the parameter array is shared with finish.improve.
    const int sweeps = static_cast<int>(meta[2]);
    const double minDistance = meta[3], groupWeight = meta[4], densityWeight = meta[5];
    const int repairAttempts = static_cast<int>(meta[6]), repairBudget = static_cast<int>(meta[7]);
    const int n = shape[0], rows = shape[2], nc = shape[3];
    const L ox = shape[4], oy = shape[5], pt = shape[6], rh = shape[7],
            limit = std::llround(meta[0] * rh);
    // Trial moves query the same cell repeatedly. Keep its physical geometry
    // and lookup keys together, including the exact pre-rounding position.
    struct Geometry {
        I h, w, span, gx, gy, padding, master, region;
        L x0, y0, displacement;
        double weight;
    };
    std::vector<Geometry> cell(n);
    for (I i = 0; i < n; i++) {
        const I id = index[2*i], width = tmpl[3*id];
        const L x0 = gp[2*i] - ox, y0 = gp[2*i+1] - oy;
        cell[i] = {tmpl[3*id + 1], width, width + pad[i], I(std::lround(double(x0)/pt)),
                   I(std::lround(double(y0)/rh)), pad[i], id, index[2*i+1], x0, y0, 0, 0};
    }
    auto m = [&](I i) { return cell[i].master; };
    auto h = [&](I i) { return cell[i].h; };
    auto w = [&](I i) { return cell[i].w; };
    auto span = [&](I i) { return cell[i].span; };
    auto xx = [&](I i, Place p) { return p.x + ((p.o & 2) ? 0 : cell[i].padding); };
    auto dist = [&](I i, Place p) {
        return std::abs(pt * xx(i, p) - cell[i].x0) + std::abs(rh * p.y - cell[i].y0);
    };
    auto gx = [&](I i) { return cell[i].gx; };
    auto gy = [&](I i) { return cell[i].gy; };
    auto base_o = [&](I i, I y) {
        return h(i) == 1 ? ro[y] : I(h(i) % 2 && pg[y] != tmpl[3 * m(i) + 2]);
    };
    auto mirror = [&](I i) { return (sym[m(i)] & 3) == 3; };
    std::vector<std::vector<const L *>> rects(shape[1]);
    std::vector<RowObstacles> obs(rows);
    L margin = 0;
    for (int k = 0; k < shape[8]; k++) {
        const L *p = pins + 8 * k;
        rects[p[0]].push_back(p);
        margin = std::max({margin, std::abs(p[5]), std::abs(p[7])});
    }
    for (int k = 0; k < shape[9]; k++) {
        const L *p = fixed + 8 * k;
        const L lo = floor_div(p[3] - 2 * oy - 8 * rh - margin, 2 * rh) + 1,
                hi = floor_div(p[5] + margin - 2 * oy - 1, 2 * rh);
        for (L y = std::max<L>(0, lo); y <= std::min<L>(hi, rows - 1); y++)
            obs[y].push_back(p);
    }
    int cols = 0;
    std::vector<std::vector<I>> bands(5 * rows);
    for (int j = 0; j < nc; j++) {
        const I *c = ch + 9 * j;
        bands[c[1] * rows + c[0]].push_back(j);
        cols = std::max(cols, c[4]);
    }
    using Profile = std::vector<unsigned char>;
    const bool flat = shape[1] * rows < 250000;
    std::vector<Profile> fast(flat ? 4 * shape[1] * rows : 0);
    std::vector<std::unordered_map<int, Profile>> memo(flat ? 0 : rows);
    auto risk = [&](I i, Place p) -> int {
        const int y = p.y;
        if (obs[y].empty())
            return 0;
        const int key = m(i) * 4 + p.o;
        auto &table = flat ? fast[4 * y * shape[1] + key] : memo[y][key];
        if (table.empty()) {
            Cell cell{p.x, y, m(i), w(i), h(i), p.o, 0, 0, 0, 0, 0};
            auto profile =
                risk_profile(cell, p.o, 2 * ox, 2 * (oy + y * rh), 2 * pt, 2 * rh, rects[m(i)], obs[y]);
            if (profile.empty()) {
                table.resize(1);
                return 0;
            }
            table.resize(cols);
            I u = 0, price = 0;
            for (auto point : profile) {
                const I v = I(std::min<L>(cols, std::max<L>(point.first, 0)));
                std::fill(table.begin() + u, table.begin() + v, price);
                price = point.second;
                u = v;
            }
            std::fill(table.begin() + u, table.end(), price);
            return table[xx(i, p)];
        }
        return table.size() == 1 ? 0 : table[xx(i, p)];
    };
    std::vector<Place> pos(n);
    std::vector<I> board(size_t(cols) * rows, -1), bad(n), todo, order(n);
    auto at = [&](I x, I y) { return board[size_t(y) * cols + x]; };
    // One bit per vacant site. Maintain the auxiliary index only while
    // finding vacancies, including tentative moves and rollbacks.
    const I stride = (cols + 31) / 32 + 1;
    std::vector<uint32_t> vacantBits;
    auto paint = [&](I i, Place p, I val) {
        for (I y = p.y; y < p.y + h(i); ++y) {
            std::fill_n(board.data() + size_t(y) * cols + p.x, span(i), val);
            if (vacantBits.empty())
                continue;
            for (I x = p.x, end = p.x + span(i); x < end;) {
                auto &word = vacantBits[size_t(y) * stride + x / 32];
                I bits = std::min(32 - x % 32, end - x);
                uint32_t mask = (~uint32_t(0) >> (32 - bits)) << (x % 32);
                if (val < 0)
                    word |= mask;
                else
                    word &= ~mask;
                x += bits;
            }
        }
    };
    L peak = 0, total = 0;
    for (I i = 0; i < n; i++) {
        Place p{out[4 * i] - cell[i].padding, out[4 * i + 1], out[4 * i + 2], -1};
        for (I id : bands[h(i) * rows + p.y]) {
            const I *c = ch + 9 * id;
            if (c[2] == cell[i].region && c[3] <= p.x && c[4] >= p.x + span(i)) {
                p.channel = id;
                break;
            }
        }
        if (p.channel < 0)
            return 1;
        pos[i] = p;
        paint(i, p, i);
        order[i] = i;
        cell[i].displacement = dist(i, p);
        peak = std::max(peak, cell[i].displacement);
        total += cell[i].displacement;
    }
    std::atomic<I> work{0};
    std::vector<std::vector<I>> starting(rows);
    for (I i : order)
        starting[pos[i].y].push_back(i);
    auto seed = [&]() {
        for (I y = work++; y < rows; y = work++)
            for (I i : starting[y]) {
                auto &p = pos[i];
                bad[i] = risk(i, p);
                if (bad[i] && mirror(i)) {
                    auto q = p;
                    q.o ^= 2;
                    if (dist(i, q) <= std::min(peak, std::max(limit, cell[i].displacement)) && risk(i, q) < bad[i])
                        p = q;
                }
            }
    };
    auto build_boxes=std::async(std::launch::async,[&] {
        return NetBoxes(n, term, shape[10]);
    });
    std::vector<std::thread> workers;
    for (int j = 1; j < 7; j++)
        workers.emplace_back(seed);
    seed();
    for (auto &a : workers)
        a.join();
    auto nets=build_boxes.get();
    for (I i : order) {
        rep[1] += bad[i];
        bad[i] = risk(i, pos[i]);
        rep[2] += bad[i];
        total += dist(i, pos[i]) - cell[i].displacement;
        cell[i].displacement = dist(i, pos[i]);
        if (bad[i])
            todo.push_back(i);
    }
    // Price both the per-cell mean and the per-height mean, and account for
    // local density on the same grid as the row refinement.
    I hist[5] = {};
    int classes = 0;
    L area = 0;
    for (I i : order) {
        if (!hist[h(i)]++)
            classes++;
        area += L(w(i)) * h(i) * pt;
    }
    double excess = 0;
    for (I i : order)
        if (cell[i].displacement > limit)
            excess += double(cell[i].displacement) / limit;
    const double severity = 1 + peak / (100. * rh) * std::max(1., excess);
    for (I i : order)
        cell[i].weight = (1 + groupWeight * severity * double(n) / (classes * hist[h(i)])) /
                    (1 + groupWeight * severity);
    // A displacement in a small height class has a larger impact on the score.
    // Limit the cost per repaired pin in both placement and score units.
    auto allowance = [&](I i) {
        const double sensitivity = severity * double(n) / (classes * hist[h(i)]);
        return std::min<double>(repairBudget, 10.0 * repairBudget * cell[i].weight / sensitivity) * rh * bad[i];
    };
    // Equal heights have equal weights. Tabulate short moves in DBU;
    // llround is odd, so both directions use the same entry.
    const L cached = std::min<L>(4 * rh, 8192);
    std::vector<L> price[5];
    for (const auto &c : cell) {
        auto &line = price[c.h];
        if (!line.empty()) continue;
        line.resize(cached + 1);
        for (L k = 0; k <= cached; ++k) line[k] = std::llround(c.weight * k);
    }
    auto deltaD = [&](I i, Place p) -> L {
        const L delta = dist(i, p) - cell[i].displacement;
        if (std::abs(delta) > cached) return std::llround(cell[i].weight * delta);
        const L value = price[h(i)][std::abs(delta)];
        return delta < 0 ? -value : value;
    };
    const L side = 8 * rh;
    const I nx = (cols * pt + side - 1) / side, ny = (rows + 7) / 8;
    struct Bin {
        double load = 0, cap = 0;
        L diff = 0;
        bool seen = false;
    };
    std::map<I, I> domains;
    for (I id = 0; id < nc; id++)
        if (!domains.count(ch[9 * id + 2])) {
            I g = domains.size();
            domains[ch[9 * id + 2]] = g;
        }
    std::vector<I> groupID(n);
    std::vector<Bin> bins(domains.size() * nx * ny);
    std::vector<double> load(domains.size()), capacity(domains.size());
    bool density = meta[1] < 1 && densityWeight > 0;
    std::vector<Bin *> touched;
    auto charge = [&](I i, Place p, I sign) {
        const L end = (xx(i, p) + w(i)) * pt;
        for (I y = p.y; y < p.y + h(i); ++y)
            for (L l = xx(i, p) * pt; l < end;) {
                L r = std::min(end, (l / side + 1) * side);
                auto &b = bins[(groupID[i] * ny + y / 8) * nx + l / side];
                if (sign) {
                    b.diff += sign * (r - l);
                    if (!b.seen) {
                        touched.push_back(&b);
                        b.seen = true;
                    }
                } else
                    b.load += r - l;
                l = r;
            }
    };
    if (density) {
        for (I i : order) {
            groupID[i] = domains.at(cell[i].region);
            load[groupID[i]] += L(w(i)) * h(i) * pt;
            charge(i, pos[i], 0);
        }
        for (I id = 0; id < nc; id++)
            if (ch[9 * id + 1] == 1) {
                auto c = ch + 9 * id;
                I g = domains.at(c[2]);
                for (L l = c[3] * pt; l < c[4] * pt;) {
                    L r = std::min(c[4] * pt, (l / side + 1) * side);
                    bins[(g * ny + c[0] / 8) * nx + l / side].cap += r - l;
                    capacity[g] += r - l;
                    l = r;
                }
            }
        for (size_t j = 0; j < bins.size(); ++j) {
            auto g = j / (nx * ny);
            bins[j].cap *= std::max(meta[1], load[g] / std::max(1., capacity[g]));
        }
    }
    auto free_at = [&](I i, Place p) {
        for (I y = p.y; y < p.y + h(i); y++)
            for (I x = p.x; x < p.x + span(i); x++)
                if (at(x, y) >= 0)
                    return false;
        return true;
    };
    auto clean = [&](I i, Place &p) {
        if (!risk(i, p))
            return true;
        if (!mirror(i))
            return false;
        p.o ^= 2;
        return !risk(i, p);
    };
    auto allowed = [&](I i, Place p) { return dist(i, p) <= std::min(peak, std::max(cell[i].displacement, limit)); };
    auto compatible = [&](I i, I y) {
        return (h(i) % 2 || pg[y] == tmpl[3 * m(i) + 2]) && (!(base_o(i, y) & 1) || (sym[m(i)] & 4));
    };
    std::vector<Action> moves, best;
    moves.reserve(32);
    best.reserve(32);
    auto binCost = [&](bool commit) {
        if (!density)
            return L(0);
        for (auto a : commit ? best : moves) {
            const auto before = pos[a.i];
            const auto after = a.p;
            I x1 = xx(a.i, before), x2 = xx(a.i, after);
            if ((before.y == after.y || (h(a.i) == 1 && before.y / 8 == after.y / 8)) &&
                std::min(x1, x2) * pt / side == ((std::max(x1, x2) + w(a.i)) * pt - 1) / side)
                continue;
            charge(a.i, before, -1);
            charge(a.i, a.p, 1);
        }
        double dl = 0;
        for (auto b : touched) {
            dl += std::max(0., b->load + b->diff - b->cap) - std::max(0., b->load - b->cap);
            if (commit)
                b->load += b->diff;
            b->diff = 0;
            b->seen = false;
        }
        touched.clear();
        return L(std::llround(dl * densityWeight * rh * n / area));
    };
    std::vector<I> seen(n, -1);
    int stamp = 0;
    auto squeeze = [&](I i, Place p, unsigned flips, L &cost, L ceiling) {
        ++stamp;
        for (I y = p.y; y < p.y + h(i); y++) {
            const I cut = p.x + span(i) / 2;
            const I pivot = at(cut, y);
            I split = cut;
            if (pivot >= 0) {
                const I l = pos[pivot].x, r = l + span(pivot);
                split=center_cut(p.x,span(i),l,r);
                if (flips & (1u<<(y-p.y))) split=split==l?r:l;
            }
            if(!insert_row(p.x,span(i),split,-1,
                [&](I col){return at(col,y);},[&](I j){return pos[j].x;},span,
                [&](I j,I dir,I& start) {
                    if (seen[j] == stamp)
                        return false;
                    Place q = pos[j];
                    if (std::min(q.y + h(j), p.y + h(i)) - std::max(q.y, p.y) > 1)
                        return false;
                    q.x = start;
                    const I *c = ch + 9 * q.channel;
                    // Stop at the strip edge, or when the outward distance
                    // alone exceeds the displacement limit in both orientations.
                    while (true) {
                        if (q.x<c[3] || q.x+span(j)>c[4]) return false;
                        if (clean(j,q) && allowed(j,q)) break;
                        if ((dir<0 ? q.x+cell[j].padding<=gx(j) : q.x>=gx(j)) &&
                            dist(j,q)-cell[j].padding*pt>std::min(peak,std::max(cell[j].displacement,limit))) return false;
                        q.x+=dir;
                    }
                    if (h(j) > 1) {
                        for (I b = q.y; b < q.y + h(j); b++)
                            if (b != y) {
                                for (I a = q.x; a < q.x + span(j); a++)
                                    if (at(a, b) != -1 && at(a, b) != j)
                                        return false;
                            }
                    }
                    seen[j] = stamp;
                    cost += deltaD(j, q);
                    if (cost > ceiling + rh)
                        return false;
                    moves.push_back({j, q});
                    start=q.x;
                    return true;
                })) return false;
        }
        return true;
    };
    // On later sweeps revisit neighborhoods that gained or lost occupancy.
    // One tile covers one row and roughly one row height in x.
    const I tile = std::max<I>(1, rh / pt);
    const I tiles = (cols + tile - 1) / tile;
    std::vector<unsigned char> recent(size_t(rows) * tiles);
    I pass = 0;
    auto mark = [&](I i, Place p) {
        for (I y = p.y; y < p.y+h(i); ++y) {
            auto line = recent.begin() + size_t(y) * tiles;
            std::fill(line + p.x/tile,
                      line + (p.x+span(i)-1)/tile+1, pass);
        }
    };
    auto active = [&](I i) {
        const Place p = pos[i];
        if (recent[size_t(p.y) * tiles + (p.x + span(i)/2)/tile] + 1 >= pass)
            return true;
        const I x = std::max(0, std::min(cols-1, gx(i) + w(i)/2));
        const I y = std::max(0, std::min(rows-1, gy(i)));
        return recent[size_t(y) * tiles + x/tile] + 1 >= pass;
    };
    auto apply = [&](I i) {
        if (best.empty()) {
            paint(i, pos[i], i);
            return;
        }
        binCost(true);
        for (auto a : best)
            paint(a.i, pos[a.i], -1);
        for (auto a : best) {
            I j = a.i;
            if (pass) {
                mark(j, pos[j]);
                mark(j, a.p);
            }
            total += dist(j, a.p) - cell[j].displacement;
            pos[j] = a.p;
            cell[j].displacement = dist(j, a.p);
            bad[j] = risk(j, a.p);
            paint(j, a.p, j);
        }
    };
    // Trade the vacancy for a rectangular block. Each displaced cell
    // has to be contained in the block and legal at its translated position.
    auto trade = [&](I i, Place p, L &cost) {
        auto a = pos[i];
        if (p.y < a.y + h(i) && p.y + h(i) > a.y && p.x < a.x + span(i) && p.x + span(i) > a.x)
            return false;
        const auto swapped=exchange_slots(a.x,p.x,gx(i),p.x,0);
        const I shift=swapped.second-swapped.first;
        for (I y = p.y; y < p.y + h(i); y++) {
            for (I x = p.x; x < p.x + span(i);) {
                const I j = at(x, y);
                if (j < 0) {
                    ++x;
                    continue;
                }
                Place b = pos[j];
                if (b.x < x || b.y < p.y || b.x + span(j) > p.x + span(i) || b.y + h(j) > p.y + h(i))
                    return false;
                x = b.x + span(j);
                if (b.y != y)
                    continue;
                if (cell[i].region != cell[j].region)
                    return false;
                Place q{b.x + shift, a.y + b.y - p.y, 0, -1};
                if (!compatible(j, q.y))
                    return false;
                q.o = base_o(j, q.y);
                if (!clean(j, q) || !allowed(j, q))
                    return false;
                if (h(j) == h(i))
                    q.channel = a.channel;
                else
                    for (I id : bands[h(j) * rows + q.y]) {
                        const I *c = ch + 9 * id;
                        if (c[2] == cell[j].region && c[3] <= q.x && q.x + span(j) <= c[4]) {
                            q.channel = id;
                            break;
                        }
                    }
                if (q.channel < 0)
                    return false;
                moves.push_back({j, q});
                cost += deltaD(j, q);
            }
        }
        return true;
    };
    // When moving to another row, let the adjacent single-row chains
    // absorb the released space. Sliding keeps their order and domain.
    std::vector<Action> relief;
    auto reclaim = [&](I i) {
        relief.clear();
        Place p = pos[i];
        L saving = 0;
        for (I y = p.y; y < p.y + h(i); y++) {
            slide_into_gap(p.x,span(i),[&](I x){return x<0||x>=cols?-1:at(x,y);},span,
                           [&](I j,I dir,I slack)->I {
                if(h(j)>1) return 0;
                Place q=pos[j];
                const I shift=std::min(slack,dir*(gx(j)-cell[j].padding-q.x));
                if(shift<=0) return 0;
                q.x+=dir*shift;
                const auto c=ch+9*q.channel;
                if(q.x<c[3] || q.x+span(j)>c[4] || !clean(j,q) || dist(j,q)>=cell[j].displacement) return 0;
                saving-=deltaD(j,q);
                relief.push_back({j,q});
                return shift;
            });
        }
        return saving;
    };
    // Pin-clean positions may spend the saved violation cost, while a
    // displacement pass can spend only the movement recovered by its chain.
    auto budget=[&](I i,L credit) {
        const L cap=std::min(peak,std::max(cell[i].displacement,limit));
        return std::min(cap,cell[i].displacement+L(std::ceil(std::max<L>(0,credit)/cell[i].weight)));
    };
    // A pin can become clear strictly inside a vacancy. Otherwise test
    // the projection, nearby sites, and touching or flush edges.
    std::vector<I> anchors;
    anchors.reserve(32);
    auto sites = [&](I i,const L &reach,const std::function<void(Place)> &callback) {
        const I px=gx(i)-cell[i].padding;
        near_rows(rows,h(i),cell[i].y0,rh,reach+1,[&](I y,L dy) {
            if (dy>reach || !compatible(i,y)) return;
            near_bands(bands[h(i)*rows+y],ch,cell[i].region,span(i),px,-1,[&](I cid,const I *c,I x){
                if (dist(i,{x,y,base_o(i,y),cid})>reach) return false;
                auto offer=[&](I u) {
                    Place p{u,y,base_o(i,y),cid};
                    if (dist(i,p)>reach) return;
                    if (clean(i,p) && allowed(i,p)) callback(p);
                };
                if (bad[i]) {
                    offer(x);
                    for (I step=1;dy+(step-1)*pt<=reach;++step) {
                        if (x-step<c[3] && x+step+span(i)>c[4]) break;
                        if (x-step>=c[3]) offer(x-step);
                        if (x+step+span(i)<=c[4]) offer(x+step);
                    }
                    return true;
                }
                anchors.clear();
                // The final step toward the projection can open a new gap
                // even if the projection itself would require a long push.
                for (I dir : {-1,1}) anchors.push_back(x+dir);
                for (I r=y;r<y+h(i);++r) for (I u=x;u<x+span(i);) {
                    const I j=at(u,r);
                    if (j<0) {++u;continue;}
                    anchors.push_back(pos[j].x-span(i));
                    anchors.push_back(pos[j].x+span(j));
                    // A rectangular exchange can cover its neighbor exactly.
                    if (span(j)<=span(i)) {
                        anchors.push_back(pos[j].x);
                        anchors.push_back(pos[j].x+span(j)-span(i));
                    }
                    u=pos[j].x+span(j);
                }
                contact_sites(x,span(i),c[3],c[4],anchors);
                for (I u:anchors) offer(u);
                return true;
            });
        });
    };
    // Jump past occupied intervals when searching a free spot for a blocker.
    auto vacant = [&](I i, L reach, Place &target) {
        const I px = gx(i) - cell[i].padding;
        L bestDist = std::min({limit, peak, reach}) + 1;
        bool found = false;
        near_rows(rows,h(i),cell[i].y0,rh,bestDist,[&](I y,L vertical) {
                if (!compatible(i,y)) return;
                near_bands(bands[h(i)*rows+y],ch,cell[i].region,span(i),px,-1,[&](I cid,const I *c,I x0){
                    if(dist(i,{x0,y,base_o(i,y),cid})>=bestDist+cell[i].padding*pt) return false;
                    const I radius = 1 + (bestDist - vertical) / pt + cell[i].padding;
                    // Intersect all rows. A run of w consecutive one bits
                    // admits a width-w cell. Enumerate legal starts in x order.
                    if (span(i) <= 32) {
                        I lo = std::max(c[3], px - radius), hi = std::min(c[4] - span(i), px + radius);
                        for (I x = lo / 32 * 32; x <= hi; x += 32) {
                            uint64_t mask = ~uint64_t(0);
                            for (I b = y; b < y + h(i); b++) {
                                const auto *a = vacantBits.data() + size_t(b) * stride + x / 32;
                                mask &= uint64_t(a[0]) | (uint64_t(a[1]) << 32);
                            }
                            if (!uint32_t(mask)) continue;
                            for (I run = 1; run < span(i); run *= 2)
                                mask &= mask >> std::min(run, span(i) - run);
                            uint32_t starts = uint32_t(mask);
                            if (x < lo)
                                starts &= ~uint32_t(0) << (lo - x);
                            while (starts) {
                                I site = x + firstSet(starts);
                                if (site > hi)
                                    break;
                                Place p{site, y, base_o(i, y), cid};
                                // A mirror can save at most pad sites. Beyond the GP
                                // even that lower bound increases toward the right.
                                if (dist(i,p)-cell[i].padding*pt >= bestDist) {
                                    if(site >= gx(i)) return true;
                                    starts &= starts-1;
                                    continue;
                                }
                                if (clean(i, p) && dist(i, p) < bestDist) {
                                    target = p;
                                    bestDist = dist(i, p);
                                    found = true;
                                }
                                starts &= starts - 1;
                            }
                        }
                        return true;
                    }
                    for (I x = std::max(c[3], px - radius); x <= std::min(c[4] - span(i), px + radius);) {
                        I next = x;
                        for (I b = y; b < y + h(i) && next == x; b++)
                            for (I l = x + span(i) - 1; l >= x; l--) {
                                I j = at(l, b);
                                if (j >= 0) {
                                    next = pos[j].x + span(j);
                                    break;
                                }
                            }
                        if (next > x) {
                            x = next;
                            continue;
                        }
                        Place p{x++, y, base_o(i, y), cid};
                        if (clean(i, p) && dist(i, p) < bestDist) {
                            target = p;
                            bestDist = dist(i, p);
                            found = true;
                        }
                    }
                return true;
                });
        });
        return found;
    };
    auto blockers = [&](I i, Place p, std::vector<I> &group, I cap) {
        ++stamp;
        group.clear();
        for (I y = p.y; y < p.y + h(i); y++)
            for (I x = p.x; x < p.x + span(i);) {
                I j = at(x, y);
                if (j < 0) {
                    x++;
                    continue;
                }
                if (seen[j] != stamp) {
                    if(I(group.size())==cap || !can_yield(h(i),h(j))) return false;
                    seen[j] = stamp;
                    group.push_back(j);
                }
                x = pos[j].x + span(j);
            }
        return true;
    };
    // A gap must be pin-clean at this stage. If none exists, propagate the
    // vacancy by another joint move, keeping earlier placements locked.
    std::vector<Action> lifted, placed;
    std::vector<I> visited(n);
    std::vector<char> locked(n);
    auto lift=[&](I j) {
        lifted.push_back({j,pos[j]});
        paint(j,pos[j],-1);
    };
    auto put=[&](Action a) {
        placed.push_back({a.i,pos[a.i]});
        pos[a.i]=a.p;
        paint(a.i,a.p,a.i);
        locked[a.i]=1;
    };
    auto restore=[&](size_t start,size_t holes) {
        while(placed.size()>start) {
            const auto a=placed.back();
            placed.pop_back();
            paint(a.i,pos[a.i],-1);
            pos[a.i]=a.p;
            locked[a.i]=0;
        }
        while(lifted.size()>holes) {
            const auto a=lifted.back();
            lifted.pop_back();
            paint(a.i,a.p,a.i);
        }
    };
    auto priority=[&](I j){return cell[j].weight;};
    I searchId=0,available=0;
    std::function<bool(I,L,int)> fill=[&](I i,L reach,int depth) {
        if(!available || visited[i]==searchId) return false;
        visited[i]=searchId;
        --available;
        Place gap;
        if(vacant(i,reach,gap)) {put({i,gap});return true;}
        if(!depth) return false;
        struct Link { L price; I j; Place p; };
        std::vector<Link> choices;
        std::vector<I> group;
        sites(i,reach,[&](Place p) {
            if(!blockers(i,p,group,1) || group.empty()) return;
            const I j=group[0];
            if(locked[j] || visited[j]==searchId) return;
            choices.push_back({dist(i,p)-std::min(cell[j].displacement,rh)+pt*(span(j)-span(i)),j,p});
        });
        std::sort(choices.begin(),choices.end(),[](const Link &a,const Link &b){return a.price<b.price;});
        I tries=0;
        for(const auto &link:choices) {
            if(visited[link.j]==searchId) continue;
            if(++tries>6 || !available) break;
            const size_t start=placed.size(),holes=lifted.size();
            group.assign(1,link.j);
            if(rehome_group(Action{i,link.p},group,priority,lift,put,
                            [&](I j){return fill(j,reach,depth-1);})) return true;
            restore(start,holes);
        }
        return false;
    };
    auto eject = [&](I i, I attempts) {
        L reach=budget(i,L(allowance(i)));
        struct Option {
            L cost;
            Place p;
        };
        std::vector<Option> opts;
        auto cheaper=[](const Option &a,const Option &b) {
            return std::tie(a.cost,a.p.y,a.p.x)<std::tie(b.cost,b.p.y,b.p.x);
        };
        std::vector<I> group;
        paint(i, pos[i], -1);
        sites(i, reach, [&](Place p) {
            L cost = dist(i, p);
            if (I(opts.size()) == attempts && cost > opts.front().cost) return;
            if (!blockers(i, p, group, max_blockers)) return;
            for (I j : group)
                cost += rh * (1 + h(j) * h(j)) / 3 + span(j) * span(j) * pt / 6;
            const Option entry{cost,p};
            if (I(opts.size())==attempts) {
                if (!cheaper(entry,opts.front())) return;
                std::pop_heap(opts.begin(),opts.end(),cheaper);
                opts.pop_back();
            }
            opts.push_back(entry);
            std::push_heap(opts.begin(),opts.end(),cheaper);
            // Obstacle charges are nonnegative. No farther site can enter
            // the shortlist once its own displacement exceeds the last price.
            if (I(opts.size())==attempts) reach=std::min(reach,opts.front().cost+cell[i].padding*pt);
        });
        const I count=I(opts.size());
        std::sort_heap(opts.begin(),opts.end(),cheaper);
        best.clear();
        L bestCost = INT64_MAX;
        const L credit=L(allowance(i));
        for (int t = 0; t < count; t++) {
            Place p = opts[t].p;
            if(!blockers(i,p,group,max_blockers)) continue;
            bool ok=rehome_group(Action{i,p},group,priority,lift,put,[&](I j) {
                ++searchId;
                available=18;
                return fill(j,budget(j,credit),3);
            });
            moves.clear();
            if(ok) for(auto a:placed) moves.push_back({a.i,pos[a.i]});
            restore(0,0);
            if(ok) {
                L price=binCost(false);
                for(const auto &a:moves) price+=deltaD(a.i,a.p);
                if(price<bestCost) {bestCost=price;best=moves;}
            }
            if (bestCost < 2 * rh || (bestCost < INT64_MAX && t >= 2))
                break;
        }
        if (bestCost > allowance(i))
            best.clear();
        apply(i);
    };
    std::sort(todo.begin(), todo.end(),
              [&](I a, I b) { return h(a) != h(b) ? h(a) > h(b) : span(a) > span(b); });
    auto slide = [&](int dir) {
        for (I i : order) {
            const Place p = pos[i];
            if (bad[i] || dir * (gx(i) - xx(i, p)) <= 0)
                continue;
            ++stamp;
            seen[i] = stamp;
            moves.clear();
            moves.push_back({i, p});
            L price = 0;
            bool ok = true;
            for (size_t k = 0; k < moves.size() && ok; k++) {
                const I j = moves[k].i;
                Place q = pos[j];
                I wall = dir > 0 ? q.x + span(j) : q.x - 1;
                q.x += dir;
                const I *c = ch + 9 * q.channel;
                if (q.x < c[3] || q.x + span(j) > c[4] || !clean(j, q) || !allowed(j, q)) {
                    ok = false;
                    break;
                }
                moves[k].p = q;
                price += deltaD(j, q);
                for (I y = q.y; y < q.y + h(j); y++) {
                    I b = at(wall, y);
                    if (b >= 0 && seen[b] != stamp) {
                        seen[b] = stamp;
                        moves.push_back({b, pos[b]});
                    }
                }
                if (moves.size() > 20 || price > pt * 3)
                    ok = false;
            }
            if (ok && price + binCost(false) < 0) {
                best = moves;
                apply(i);
            }
        }
    };
    std::vector<I> group;
    auto relocate = [&](I i, bool heal) {
        const Place prev = pos[i];
        const L saving = heal ? 0 : reclaim(i);
        paint(i, prev, -1);
        best.clear();
        L best_cost = heal ? L((std::max(peak, cell[i].displacement) + 4 * rh) * (1 + cell[i].weight)) : 0;
        L reach=budget(i,heal?L(allowance(i)):saving);
        const L credit=heal?rh/2:saving;
        auto submit = [&](Place p, L cost) {
            if (saving && (p.y >= prev.y + h(i) || p.y + h(i) <= prev.y)) {
                bool independent = true;
                for (auto a : moves)
                    if (a.p.y < prev.y + h(i) && a.p.y + h(a.i) > prev.y) {
                        independent = false;
                        break;
                    }
                if (independent) {
                    cost -= saving;
                    moves.insert(moves.end(), relief.begin(), relief.end());
                }
            }
            if (cost >= best_cost && !density)
                return;
            moves.push_back({i, p});
            cost += binCost(false);
            if (heal && cost > allowance(i))
                return;
            if (cost < best_cost) {
                best_cost = cost;
                best = moves;
                // A later move must pass deltaD < best_cost + credit.
                // Round outwards and keep the full possible mirror offset.
                if (!heal) {
                    const L upper = cell[i].displacement + L(std::ceil((best_cost + credit) / cell[i].weight));
                    reach = std::min(reach, upper + cell[i].padding * pt);
                }
            }
        };
        sites(i,reach,[&](Place p) {
            if (!heal && p.x==prev.x && p.y==prev.y) return;
            const L delta=deltaD(i,p);
            if (delta>=best_cost+credit) return;
            const bool free=free_at(i,p);
            if (!free && (heal || delta<best_cost)) {
                L cost=delta;
                moves.clear();
                if (trade(i,p,cost)) submit(p,cost);
            }
            // Each occupied pivot has two relative orders, one per side.
            // Enumerate only rows whose order actually changes, center first.
            unsigned choices=0;
            bool sharedPivot=false;
            if (!free) {
                I last=-1;
                for (I k=0;k<h(i);++k) {
                    const I j=at(p.x+span(i)/2,p.y+k);
                    if (j>=0 && j==last) { sharedPivot=true; break; }
                    if (j>=0) choices|=1u<<k;
                    last=j;
                }
            }
            // squeeze rejects a pushed neighbor occupying another target row.
            // A shared pivot must be pushed for every choice of its cut.
            unsigned flips=0;
            if (!sharedPivot) do {
                L cost=delta;
                moves.clear();
                if (free || squeeze(i,p,flips,cost,best_cost)) submit(p,cost);
                flips=(flips-choices)&choices;
            } while (flips);
            // With the target pinned, ask the shared gap search for a new
            // home for each blocker. The old board is restored before scoring.
            if (!heal && !free && delta<best_cost && blockers(i,p,group,max_blockers)) {
                const bool ok=rehome_group(Action{i,p},group,priority,lift,put,[&](I j){
                    Place q;
                    if (!vacant(j,budget(j,saving-delta),q)) return false;
                    put({j,q});
                    return true;
                });
                moves.clear();
                if (ok)
                    for (auto a:placed) if (a.i!=i) moves.push_back({a.i,pos[a.i]});
                restore(0,0);
                if (ok) {
                    L cost=delta;
                    for (auto a:moves) cost+=deltaD(a.i,a.p);
                    submit(p,cost);
                }
            }
            // deltaD is rounded; retain one DBU of slack on the price bound.
            reach=std::min(reach,cell[i].displacement+L(std::ceil(double(best_cost+credit+1)/cell[i].weight))+cell[i].padding*pt);
        });
        apply(i);
    };
    for (I i : todo)
        if (bad[i])
            relocate(i, true);
    {
        vacantBits.resize(size_t(rows) * stride);
        work = 0;
        auto indexRows = [&]() {
            for (I y = work++; y < rows; y = work++) {
                auto *words = vacantBits.data() + size_t(y) * stride;
                for (I x = 0; x < cols; x++)
                    if (at(x, y) < 0)
                        words[x / 32] |= uint32_t(1) << (x % 32);
            }
        };
        workers.clear();
        for (I t = 1; t < 8; t++)
            workers.emplace_back(indexRows);
        indexRows();
        for (auto &t : workers)
            t.join();
    }
    for (I i : todo)
        if (bad[i])
            eject(i, int(repairAttempts));

    for (pass = 1; pass <= sweeps; pass++) {
        for (I i : order)
            if (!bad[i] && cell[i].displacement > L(minDistance * rh) && active(i))
                relocate(i, false);
        slide(1);
        slide(-1);
        std::reverse(order.begin(), order.end());
    }
    if (shape[10]) {

        std::vector<Change> point;
        auto stage = [&](I i, Place p) {
            nets.stage(i, p.o, ox + xx(i, p) * pt, oy + p.y * rh);
            point.push_back({i, xx(i, p), p.y, p.channel});
        };
        nets.initialize([&](I i) {
            const Place p = pos[i];
            return NetBoxes::Origin{p.o, ox + xx(i, p) * pt, oy + p.y * rh};
        });
        for (I i : order)
            if (mirror(i) && !cell[i].padding) {
                Place q = pos[i];
                q.o ^= 2;
                if (risk(i, q) > bad[i])
                    continue;
                point.clear();
                stage(i, q);
                if (nets.finish(point, false) < 0) {
                    point.clear();
                    stage(i, q);
                    nets.finish(point, true);
                    pos[i] = q;
                    bad[i] = risk(i, q);
                }
            }
    }

    std::fill(board.begin(), board.end(), -1);
    for (I i : order) {
        Place p = pos[i];
        rep[6] += bad[i];
        rep[12] += p.o >= 2;
        if (!free_at(i, p))
            return 2;
        paint(i, p, i);
        out[4 * i] = xx(i, p);
        out[4 * i + 1] = p.y;
        out[4 * i + 2] = p.o;
    }
    return 0;
}
