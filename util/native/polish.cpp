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
    constexpr int repairRadius = 2;
    constexpr int sweeps = 4;
    constexpr double minDistance = 0.5;
    constexpr int localRadius = 5;
    constexpr int localAttempts = 6;
    constexpr double groupWeight = 0.08;
    constexpr double densityWeight = 0.95;
    constexpr int routeDepth = 3;
    constexpr int extendedRadius = 23;
    constexpr int extendedAttempts = 144;
    constexpr int repairBudget = 58;
    constexpr int boundaryRadius = 5;
    const int n = shape[0], rows = shape[2], nc = shape[3];
    const L ox = shape[4], oy = shape[5], pt = shape[6], rh = shape[7],
            limit = std::llround(meta[0] * rh);
    auto m = [&](I i) { return index[2 * i]; };
    struct Geometry {
        I h, w, span, gx, gy;
    };
    std::vector<Geometry> cell(n);
    for (I i = 0; i < n; i++) {
        I width = tmpl[3 * m(i)];
        cell[i] = {tmpl[3 * m(i) + 1], width, width + pad[i], I(std::lround(double(gp[2 * i] - ox) / pt)),
                   I(std::lround(double(gp[2 * i + 1] - oy) / rh))};
    }
    auto h = [&](I i) { return cell[i].h; };
    auto w = [&](I i) { return cell[i].w; };
    auto span = [&](I i) { return cell[i].span; };
    auto xx = [&](I i, Place p) { return p.x + ((p.o & 2) ? 0 : pad[i]); };
    auto dist = [&](I i, Place p) {
        return std::abs(ox + pt * xx(i, p) - gp[2 * i]) + std::abs(oy + rh * p.y - gp[2 * i + 1]);
    };
    auto gx = [&](I i) { return cell[i].gx; };
    auto gy = [&](I i) { return cell[i].gy; };
    auto base_o = [&](I i, I y) {
        return h(i) == 1 ? ro[y] : I(h(i) % 2 && pg[y] != tmpl[3 * m(i) + 2]);
    };
    auto mirror = [&](I i) { return (sym[m(i)] & 3) == 3; };
    std::vector<std::vector<const L *>> rects(shape[1]), obs(rows);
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
    // routing vacancies, including tentative moves and rollbacks.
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
    std::vector<L> d(n);
    L peak = 0, total = 0;
    for (I i = 0; i < n; i++) {
        Place p{out[4 * i] - pad[i], out[4 * i + 1], out[4 * i + 2], -1};
        for (I id : bands[h(i) * rows + p.y]) {
            const I *c = ch + 9 * id;
            if (c[2] == index[2 * i + 1] && c[3] <= p.x && c[4] >= p.x + span(i)) {
                p.channel = id;
                break;
            }
        }
        if (p.channel < 0)
            return 1;
        pos[i] = p;
        paint(i, p, i);
        order[i] = i;
        d[i] = dist(i, p);
        peak = std::max(peak, d[i]);
        total += d[i];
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
                    if (dist(i, q) <= std::min(peak, std::max(limit, d[i])) && risk(i, q) < bad[i])
                        p = q;
                }
            }
    };
    std::vector<std::thread> workers;
    for (int j = 1; j < 8; j++)
        workers.emplace_back(seed);
    seed();
    for (auto &a : workers)
        a.join();
    for (I i : order) {
        rep[1] += bad[i];
        bad[i] = risk(i, pos[i]);
        rep[2] += bad[i];
        total += dist(i, pos[i]) - d[i];
        d[i] = dist(i, pos[i]);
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
    std::vector<double> weight(n);
    double excess = 0;
    for (I i : order)
        if (d[i] > limit)
            excess += double(d[i]) / limit;
    const double severity = 1 + peak / (100. * rh) * std::max(1., excess);
    for (I i : order)
        weight[i] = (1 + groupWeight * severity * double(n) / (classes * hist[h(i)])) /
                    (1 + groupWeight * severity);
    // A displacement in a small height class has a larger impact on the score.
    // Limit the cost per repaired pin in both placement and score units.
    auto allowance = [&](I i) {
        const double sensitivity = severity * double(n) / (classes * hist[h(i)]);
        return std::min<double>(repairBudget, 580.0 * weight[i] / sensitivity) * rh * bad[i];
    };
    auto deltaD = [&](I i, Place p) { return L(std::llround(weight[i] * (dist(i, p) - d[i]))); };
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
            groupID[i] = domains.at(index[2 * i + 1]);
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
    auto allowed = [&](I i, Place p) { return dist(i, p) <= std::min(peak, std::max(d[i], limit)); };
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
    auto squeeze = [&](I i, Place p, int bias, L &cost, L ceiling) {
        ++stamp;
        for (I y = p.y; y < p.y + h(i); y++) {
            const I cut = p.x + span(i) / 2;
            const I pivot = at(cut, y);
            I split = cut;
            if (pivot >= 0) {
                const I l = pos[pivot].x, r = l + span(pivot);
                split = (bias < 0 || (!bias && l + r < 2 * p.x + span(i))) ? r : l;
            }
            for (I dir : {-1, 1}) {
                I x = dir < 0 ? split - 1 : split, wall = dir < 0 ? p.x : p.x + span(i);
                while (dir < 0 ? x >= wall : x < wall) {
                    I j = at(x, y);
                    if (j < 0) {
                        x += dir;
                        continue;
                    }
                    if (seen[j] == stamp || moves.size() > 28)
                        return false;
                    Place q = pos[j];
                    q.x = dir < 0 ? wall - span(j) : wall;
                    const I *c = ch + 9 * q.channel;
                    auto ok = [&]() {
                        if (q.x < c[3] || q.x + span(j) > c[4])
                            return false;
                        if (clean(j, q))
                            return allowed(j, q);
                        return false;
                    };
                    for (int s = 0; !ok(); s++) {
                        if (s >= 4)
                            return false;
                        q.x += dir;
                    }
                    if (h(j) > 1) {
                        for (I b = q.y; b < q.y + h(j); b++)
                            if (b != y) {
                                if (b >= p.y && b < p.y + h(i))
                                    return false;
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
                    wall = dir < 0 ? q.x : q.x + span(j);
                    x = dir < 0 ? pos[j].x - 1 : pos[j].x + span(j);
                }
            }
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
        for (I y = std::max(0, p.y - 1); y < std::min(rows, p.y + h(i) + 1); ++y) {
            auto line = recent.begin() + size_t(y) * tiles;
            std::fill(line + std::max(0, p.x / tile - 1),
                      line + std::min(tiles, (p.x + span(i) - 1) / tile + 2), pass);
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
            total += dist(j, a.p) - d[j];
            pos[j] = a.p;
            d[j] = dist(j, a.p);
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
                if (index[2 * i + 1] != index[2 * j + 1])
                    return false;
                Place q{a.x + b.x - p.x, a.y + b.y - p.y, 0, -1};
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
                        if (c[2] == index[2 * j + 1] && c[3] <= q.x && q.x + span(j) <= c[4]) {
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
            I left = p.x, right = p.x + span(i);
            for (I dir : {1, -1}) {
                I boundary = dir > 0 ? right : left;
                I prev = dir > 0 ? p.x : p.x + span(i);
                for (I step = 0; step < 6; step++) {
                    I slot = dir > 0 ? prev - 1 : prev;
                    if (slot < 0 || slot >= cols)
                        break;
                    I j = at(slot, y);
                    if (j < 0 || h(j) > 1)
                        break;
                    Place q = pos[j];
                    I home = gx(j) - pad[j];
                    I target = dir > 0 ? std::min(home, boundary - span(j)) : std::max(home, boundary);
                    if ((target - q.x) * dir <= 0)
                        break;
                    const auto c = ch + 9 * q.channel;
                    q.x = target;
                    if (q.x < c[3] || q.x + span(j) > c[4] || !clean(j, q) || dist(j, q) >= d[j])
                        break;
                    if (!step) {
                        if (dir > 0)
                            left = q.x + span(j);
                        else
                            right = q.x;
                    }
                    saving -= deltaD(j, q);
                    relief.push_back({j, q});
                    prev = pos[j].x + (dir > 0 ? 0 : span(j));
                    boundary = q.x + (dir > 0 ? 0 : span(j));
                }
            }
        }
        return saving;
    };
    std::vector<I> nearRow(n, -1);
    std::vector<L> lower(n);
    std::vector<std::vector<I>> byType(domains.size() * 5);
    for (I id = 0; id < nc; id++)
        byType[domains.at(ch[9 * id + 2]) * 5 + ch[9 * id + 1]].push_back(id);
    auto relocate = [&](I i, bool heal, int rad) {
        const Place prev = pos[i];
        const L saving = heal ? 0 : reclaim(i);
        paint(i, prev, -1);
        best.clear();
        L best_cost = heal ? L((std::max(peak, d[i]) + 4 * rh) * (1 + weight[i])) : 0;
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
            }
        };
        const I target = gx(i) - pad[i];
        I y0 = std::min(rows - 1, std::max(0, gy(i)));
        if (!heal && d[i] > rh * 2) {
            if (nearRow[i] < 0) {
                L shortest = INT64_MAX;
                for (I id : byType[domains.at(index[2 * i + 1]) * 5 + h(i)]) {
                    const I *c = ch + 9 * id;
                    if (c[1] != h(i) || c[2] != index[2 * i + 1] || c[4] - c[3] < span(i) ||
                        !compatible(i, c[0]))
                        continue;
                    const I x = std::max(c[3], std::min(target, c[4] - span(i)));
                    L distance = dist(i, {x, c[0], base_o(i, c[0]), id});
                    if (distance < shortest) {
                        shortest = distance;
                        y0 = c[0];
                    }
                }
                nearRow[i] = y0;
                lower[i] = shortest;
            }
            y0 = nearRow[i];
            if (lower[i] >= d[i]) {
                paint(i, prev, i);
                return;
            }
            if (lower[i] >= rh * 2)
                rad = I(boundaryRadius);
        }
        for (I offset = 0; offset <= rad; offset++) {
            if (offset && (offset - 1) * rh > d[i] + best_cost + rh / 2 + saving)
                break;
            for (I sign : {-1, 1}) {
                if (sign == 1 && offset == 0)
                    continue;
                I y = y0 + sign * offset;
                if (y < 0 || y + h(i) > rows || !compatible(i, y))
                    continue;
                L vy = std::abs(oy + rh * y - gp[2 * i + 1]);
                if (vy > d[i] + best_cost + rh / 2 + saving)
                    continue;
                for (I cid : bands[h(i) * rows + y]) {
                    const I *c = ch + 9 * cid;
                    if (c[2] != index[2 * i + 1] || c[4] - c[3] < span(i))
                        continue;
                    const I start = std::max(c[3], std::min(target, c[4] - span(i)));
                    const I steps = I(std::min<L>(heal ? rad * rh / pt : rh / pt,
                                                  (d[i] + best_cost + saving + rh / 2 - vy) / pt + 1));
                    for (I t = 0; t <= 2 * steps; t++) {
                        if (!heal && t > 4 && (t % 4 > 1))
                            continue;
                        I x = start + ((t & 1) ? -1 : 1) * ((t + 1) / 2);
                        if (x < c[3] || x + span(i) > c[4] || (!heal && x == prev.x && y == prev.y))
                            continue;
                        Place p{x, y, base_o(i, y), cid};
                        if (!clean(i, p) || !allowed(i, p))
                            continue;
                        L delta = deltaD(i, p);
                        if (delta >= best_cost + (heal ? rh / 2 : saving))
                            continue;
                        bool free = free_at(i, p);
                        if (!free && (heal || delta < best_cost)) {
                            L cost = delta;
                            moves.clear();
                            if (trade(i, p, cost))
                                submit(p, cost);
                        }
                        int tries = free ? 1 : heal ? 3 : 1;
                        for (I a = 0; a < tries; a++) {
                            L cost = delta;
                            moves.clear();
                            if (!free && !squeeze(i, p, a == 0 ? 0 : a == 1 ? -1 : 1, cost, best_cost))
                                continue;
                            submit(p, cost);
                        }
                    }
                }
            }
        }
        apply(i);
    };
    auto sites = [&](I i, I rad, const std::function<void(Place)> &callback) {
        const I px = gx(i) - pad[i], py = gy(i), rx = rad * rh / pt;
        for (I y = std::max(0, py - rad); y <= std::min(rows - h(i), py + rad); y++)
            if (compatible(i, y))
                for (I cid : bands[h(i) * rows + y]) {
                    const I *c = ch + 9 * cid;
                    if (c[2] != index[2 * i + 1])
                        continue;
                    for (I x = std::max(c[3], px - rx); x <= std::min(c[4] - span(i), px + rx); ++x) {
                        Place p{x, y, base_o(i, y), cid};
                        if (clean(i, p) && allowed(i, p))
                            callback(p);
                    }
                }
    };
    // Jump past occupied intervals when searching a free spot for a blocker.
    auto vacant = [&](I i, I rad, Place &target) {
        I px = gx(i) - pad[i], py = gy(i);
        L bestDist = std::min({limit, peak, rad * rh}) + 1;
        bool found = false;
        for (I offset = 0; offset <= rad && (offset - 1) * rh < bestDist; offset++)
            for (I sign : {-1, 1}) {
                if (!offset && sign < 0)
                    continue;
                const I y = py + sign * offset;
                if (y < 0 || y + h(i) > rows || !compatible(i, y))
                    continue;
                const L vertical = std::abs(oy + rh * y - gp[2 * i + 1]);
                if (vertical >= bestDist)
                    continue;
                for (I cid : bands[h(i) * rows + y]) {
                    const I *c = ch + 9 * cid;
                    if (c[2] != index[2 * i + 1])
                        continue;
                    const I radius = 1 + (bestDist - vertical) / pt + pad[i];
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
                                if (clean(i, p) && dist(i, p) < bestDist) {
                                    target = p;
                                    bestDist = dist(i, p);
                                    found = true;
                                }
                                starts &= starts - 1;
                            }
                        }
                        continue;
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
                }
            }
        return found;
    };
    auto blockers = [&](I i, Place p, std::vector<I> &group) {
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
                    seen[j] = stamp;
                    group.push_back(j);
                }
                x = pos[j].x + span(j);
            }
    };
    std::vector<Action> pending, packing;
    std::vector<char> locked(n);
    // Route a vacancy backwards through one-occupant insertions. Every
    // tentative placement in the path occupies the board during the search.
    std::vector<I> visits(n);
    I searchId = 0, available = 0;
    std::function<bool(I, I, I)> route = [&](I i, I rad, I depth) {
        if (!available || visits[i] == searchId)
            return false;
        visits[i] = searchId;
        --available;
        Place gap;
        if (vacant(i, rad, gap)) {
            packing.push_back({i, gap});
            return true;
        }
        if (depth == 0)
            return false;
        struct Link {
            L price;
            I j;
            Place p;
        };
        std::vector<Link> links;
        const I rx = std::min(rad, depth >= 2 ? 3 : 2);
        sites(i, rx, [&](Place p) {
            I j = -1;
            for (I y = p.y; y < p.y + h(i); y++) {
                for (I x = p.x; x < p.x + span(i);) {
                    I a = at(x, y);
                    if (a < 0) {
                        x++;
                        continue;
                    }
                    if ((j >= 0 && a != j) || locked[a] || visits[a] == searchId || h(a) > h(i))
                        return;
                    j = a;
                    x = pos[a].x + span(a);
                }
            }
            if (j < 0)
                return;
            L price = dist(i, p) - std::min(d[j], rh) + pt * (span(j) - span(i));
            links.push_back({price, j, p});
        });
        std::sort(links.begin(), links.end(),
                  [](const Link &a, const Link &b) { return a.price < b.price; });
        I tries = 0;
        for (auto link : links) {
            const I j = link.j;
            if (visits[j] == searchId)
                continue;
            if (tries++ >= 6 || !available)
                break;
            Place before = pos[i];
            paint(j, pos[j], -1);
            pos[i] = link.p;
            paint(i, pos[i], i);
            locked[i] = 1;
            bool found = route(j, rad, depth - 1);
            locked[i] = 0;
            paint(i, pos[i], -1);
            pos[i] = before;
            paint(j, pos[j], j);
            if (found) {
                packing.push_back({i, link.p});
                return true;
            }
        }
        return false;
    };
    auto eject = [&](I i, I rad, I attempts) {
        struct Option {
            L cost;
            Place p;
        };
        std::vector<Option> opts;
        std::vector<I> group;
        paint(i, pos[i], -1);
        sites(i, rad, [&](Place p) {
            blockers(i, p, group);
            L cost = dist(i, p);
            for (I j : group)
                cost += rh * (1 + h(j) * h(j)) / 3 + span(j) * span(j) * pt / 6;
            opts.push_back({cost, p});
        });
        I count = std::min<I>(opts.size(), attempts);
        std::partial_sort(opts.begin(), opts.begin() + count, opts.end(),
                          [](Option a, Option b) { return a.cost < b.cost; });
        best.clear();
        L bestCost = INT64_MAX;
        std::vector<Place> saved;
        for (int t = 0; t < count; t++) {
            Place p = opts[t].p;
            blockers(i, p, group);
            std::sort(group.begin(), group.end(),
                      [&](I a, I b) { return h(a) * span(a) > h(b) * span(b); });
            for (I j : group)
                paint(j, pos[j], -1);
            pending.clear();
            saved.clear();
            auto put = [&](I j, Place q) {
                pending.push_back({j, q});
                saved.push_back(pos[j]);
                pos[j] = q;
                paint(j, q, j);
                locked[j] = 1;
            };
            put(i, p);
            L price = deltaD(i, p);
            bool ok = true;
            for (I j : group) {
                ++searchId;
                available = 18;
                packing.clear();
                route(j, rad, routeDepth);
                if (packing.empty()) {
                    ok = false;
                    break;
                }
                for (auto a : packing)
                    if (a.i != j)
                        paint(a.i, pos[a.i], -1);
                for (auto a : packing) {
                    price += deltaD(a.i, a.p);
                    put(a.i, a.p);
                }
            }
            for (size_t k = 0; k < pending.size(); k++) {
                I j = pending[k].i;
                paint(j, pos[j], -1);
                pos[j] = saved[k];
                locked[j] = 0;
            }
            for (auto a : pending)
                if (a.i != i)
                    paint(a.i, pos[a.i], a.i);
            for (I j : group)
                paint(j, pos[j], j);
            if (ok) {
                moves = pending;
                price += binCost(false);
                if (price < bestCost) {
                    best = pending;
                    bestCost = price;
                }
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
    for (I i : todo)
        if (bad[i])
            relocate(i, true, int(repairRadius));
    if (!todo.empty()) {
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
            eject(i, int(localRadius), int(localAttempts));
    for (I i : todo)
        if (bad[i])
            eject(i, int(extendedRadius), int(extendedAttempts));

    vacantBits.clear();
    for (pass = 1; pass <= sweeps; pass++) {
        for (I i : order)
            if (!bad[i] && d[i] > L(minDistance * rh) && active(i))
                relocate(i, false, 2);
        slide(1);
        slide(-1);
        std::reverse(order.begin(), order.end());
    }
    if (shape[10]) {
        NetBoxes nets(n, term, shape[10]);
        std::vector<Change> point;
        auto stage = [&](I i, Place p) {
            nets.stage(i, p.o, ox + xx(i, p) * pt, oy + p.y * rh);
            point.push_back({i, xx(i, p), p.y, p.channel});
        };
        for (I i : order)
            stage(i, pos[i]);
        nets.finish(point, true);
        for (I i : order)
            if (mirror(i) && !pad[i]) {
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
