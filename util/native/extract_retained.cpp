// 阶段一：读取四个有效竞赛输入，提取几何、连接、围栏和M1供电极性。
// Compact input extraction for the agreed ICCAD2017 placement interface.
// It deliberately does not implement routing, via, or signal-pin DRC analysis.
#include <algorithm>
#include <array>
#include <chrono>
#include <cerrno>
#include <cstdlib>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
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
int getrusage(int, rusage *usage) {
    PROCESS_MEMORY_COUNTERS counters{};
    GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters));
    usage->ru_maxrss = counters.PeakWorkingSetSize / 1024;
    return 0;
}
#else
#include <sys/resource.h>
#endif

using I = int32_t;
using Interval = std::pair<I, I>; // half-open intervals
using Box = std::array<I, 4>;
using Clock = std::chrono::steady_clock;
struct View {
    const char *p = nullptr;
    size_t n = 0;
    View() = default;
    View(const char *p_, size_t n_) : p(p_), n(n_) {}
    bool operator==(View b) const { return n == b.n && (!n || std::memcmp(p, b.p, n) == 0); }
    bool operator==(const char *b) const { return n == std::strlen(b) && std::memcmp(p, b, n) == 0; }
    bool operator!=(const char *b) const { return !(*this == b); }
    std::string str() const { return n ? std::string(p, n) : std::string(); }
};
struct Hash {
    size_t operator()(View s) const {
        size_t h = 1469598103934665603ULL;
        for (size_t i = 0; i < s.n; ++i)
            h = (h ^ static_cast<unsigned char>(s.p[i])) * 1099511628211ULL;
        return h;
    }
};
template <class T> using Map = std::unordered_map<View, T, Hash>;
void require(bool ok, const std::string &message) {
    if (!ok)
        throw std::runtime_error(message);
}
void require(bool ok, const char *message) {
    if (!ok)
        throw std::runtime_error(message);
}
bool punctuation(char c) { return c == '(' || c == ')' || c == ';' || c == '+'; }
struct Lexer {
    const char *p;
    const char *end;
    explicit Lexer(const std::string &s) : p(s.data()), end(s.data() + s.size()) {}
    View next() {
        while (p < end) {
            if (static_cast<unsigned char>(*p) <= 32) {
                ++p;
                continue;
            }
            if (*p == '#') {
                while (p < end && *p != '\n')
                    ++p;
                continue;
            }
            break;
        }
        if (p == end)
            return {};
        const char *begin = p;
        if (*p == '"') {
            ++p;
            while (p < end) {
                if (*p == '\\' && p + 1 < end)
                    p += 2;
                else if (*p++ == '"')
                    break;
            }
        } else if (punctuation(*p))
            ++p;
        else
            while (p < end && static_cast<unsigned char>(*p) > 32 && !punctuation(*p))
                ++p;
        return {begin, static_cast<size_t>(p - begin)};
    }
    View peek() {
        const char *saved = p;
        auto v = next();
        p = saved;
        return v;
    }
};

// 输入已分词的数值，直接转换；不重复审计输入格式和数值范围。
double number(View value) { return std::strtod(value.p, nullptr); }
I integer(View value) { return static_cast<I>(std::strtol(value.p, nullptr, 10)); }

std::string read_file(const std::string &p) {
    std::ifstream f(p, std::ios::binary | std::ios::ate);
    require(bool(f), "Cannot open " + p);
    auto bytes = f.tellg();
    std::string s(static_cast<size_t>(bytes), '\0');
    f.seekg(0);
    f.read(&s[0], s.size());
    require(bool(f), "Cannot read " + p);
    return s;
}
void statement(Lexer &l, std::vector<View> &t) {
    t.clear();
    for (auto v = l.next(); v.n && v != ";"; v = l.next())
        t.push_back(v);
}
I orient(View v) {
    const char *names[] = {"N", "FS", "FN", "S", "E", "FE", "W", "FW"};
    for (I i = 0; i < 8; ++i)
        if (v == names[i])
            return i;
    throw std::runtime_error("Unknown orientation: " + v.str());
}
std::pair<double, double> transform(double x, double y, I o) {
    switch (o) {
    case 0:
        return {x, y};
    case 1:
        return {x, -y};
    case 2:
        return {-x, y};
    case 3:
        return {-x, -y};
    case 4:
        return {y, -x};
    case 5:
        return {-y, -x};
    case 6:
        return {-y, x};
    case 7:
        return {y, x};
    }
    throw std::runtime_error("Bad orientation code");
}
bool glob(View text, View pattern) {
    size_t t = 0, p = 0, star = std::string::npos, retry = 0;
    while (t < text.n) {
        if (p < pattern.n && (pattern.p[p] == '?' || pattern.p[p] == text.p[t])) {
            ++p;
            ++t;
        } else if (p < pattern.n && pattern.p[p] == '*') {
            star = p++;
            retry = t;
        } else if (star != std::string::npos) {
            p = star + 1;
            t = ++retry;
        } else
            return false;
    }
    while (p < pattern.n && pattern.p[p] == '*')
        ++p;
    return p == pattern.n;
}
std::vector<Interval> merge(std::vector<Interval> v) {
    std::sort(v.begin(), v.end());
    std::vector<Interval> out;
    for (auto a : v)
        if (a.first < a.second) {
            if (!out.empty() && a.first <= out.back().second)
                out.back().second = std::max(out.back().second, a.second);
            else
                out.push_back(a);
        }
    return out;
}
std::vector<Interval> intersect(const std::vector<Interval> &a, const std::vector<Interval> &b) {
    std::vector<Interval> out;
    size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        I l = std::max(a[i].first, b[j].first), r = std::min(a[i].second, b[j].second);
        if (l < r)
            out.emplace_back(l, r);
        if (a[i].second < b[j].second)
            ++i;
        else
            ++j;
    }
    return out;
}
std::vector<Interval> subtract(const std::vector<Interval> &a, const std::vector<Interval> &b) {
    std::vector<Interval> out;
    size_t j = 0;
    for (auto q : a) {
        I x = q.first;
        while (j < b.size() && b[j].second <= x)
            ++j;
        for (size_t k = j; k < b.size() && b[k].first < q.second; ++k) {
            if (x < b[k].first)
                out.emplace_back(x, std::min(q.second, b[k].first));
            x = std::max(x, b[k].second);
            if (x >= q.second)
                break;
        }
        if (x < q.second)
            out.emplace_back(x, q.second);
    }
    return out;
}
struct Pin {
    double x = 0, y = 0;
    int count = 0;
};
struct Master {
    View name;
    double width = 0, height = 0, ox = 0, oy = 0;
    I pg = -1;
    double bottom = 1e99;
    bool fixed = false;
    Map<Pin> pins;
};
struct Inst {
    View name;
    I master, x, y, o, region = -1, movable = -1;
    bool fixed;
    std::array<int64_t, 2> placement_field{};
};
struct Region {
    View name;
    bool fence = true;
    std::vector<Box> boxes;
};
struct Fixed {
    View name, pin;
    I inst = -1;
    double x = 0, y = 0;
};
struct Row {
    View site;
    I x, y, n, step, o;
};
struct Rail {
    I y, left, right, type;
};
struct Data {
    std::string def_text, lef_text, tech_text, constraint_text;
    std::vector<Master> masters;
    Map<I> master_id, instance_id, port_id, region_id;
    std::vector<Inst> instances;
    std::vector<Row> rows;
    std::vector<Region> regions;
    std::vector<Fixed> fixed;
    std::vector<std::pair<View, I>> patterns;
    std::vector<View> net_names;
    std::vector<I> members, net_ptr{0};
    std::vector<Box> obstacles;
    std::vector<Rail> rails;
    std::vector<std::array<I, 5>> supply_rectangles;
    Map<std::array<double, 2>> sites;
    Box die{};
    I dbu = 0, movable = 0, pitch = 0, height = 0, x0 = 0, y0 = 0, nrows = 0;
    double utilization = 0, max_movement = -1;
    std::vector<std::array<I, 3>> strips, types;
    std::vector<I> row_ptr{0}, row_pg, boundary_pg;
    std::vector<std::array<I, 2>> original_xy, cell_index;
    std::vector<std::array<float, 2>> xy, fixed_xy;
    I master(View name) {
        auto q = master_id.find(name);
        if (q != master_id.end())
            return q->second;
        I id = masters.size();
        masters.push_back(Master{});
        masters.back().name = name;
        master_id.emplace(name, id);
        return id;
    }
    I region(View name) {
        auto q = region_id.find(name);
        return q->second;
    }
};

void parse_def(Data &d) {
    Lexer l(d.def_text);
    std::vector<View> t;
    for (auto v = l.next(); v.n; v = l.next()) {
        if (v == "UNITS") {
            statement(l, t);
            d.dbu = integer(t[2]);
        } else if (v == "DIEAREA") {
            statement(l, t);
            d.die = {integer(t[1]), integer(t[2]), integer(t[5]), integer(t[6])};
        } else if (v == "ROW") {
            statement(l, t);
            I ny = integer(t[8]);
            for (I j = 0; j < ny; ++j)
                d.rows.push_back({t[1], integer(t[2]), integer(t[3]) + j * integer(t[11]), integer(t[6]),
                                  integer(t[10]), orient(t[4])});
        } else if (v == "COMPONENTS" || v == "PINS" || v == "REGIONS" || v == "GROUPS" || v == "NETS" ||
                   v == "SPECIALNETS" || v == "BLOCKAGES") {
            View section = v;
            I count = integer(l.next());
            l.next();
            if (section == "COMPONENTS") {
                d.instances.reserve(count);
                d.instance_id.reserve(count);
                d.members.reserve(count * 4);
            }
            if (section == "NETS") {
                d.net_names.reserve(count);
                d.net_ptr.reserve(count + 1);
            }
            I actual = 0;
            while (true) {
                auto first = l.next();
                if (first == "END") {
                    l.next();
                    break;
                };
                statement(l, t);
                ++actual;
                if (section == "COMPONENTS") {
                    Inst a{};
                    a.name = t[0];
                    a.master = d.master(t[1]);
                    a.region = -1;
                    a.movable = -1;
                    bool placed = false;
                    for (size_t k = 2; k < t.size(); ++k) {
                        if (t[k] == "FIXED" || t[k] == "PLACED" || t[k] == "COVER") {
                            a.fixed = t[k] != "PLACED";
                            a.x = integer(t[k + 2]);
                            a.y = integer(t[k + 3]);
                            a.o = orient(t[k + 5]);
                            a.placement_field = {t[k - 1].p - d.def_text.data(),
                                t[k + 5].p + t[k + 5].n - d.def_text.data()};
                            placed = true;
                        } else if (t[k] == "REGION")
                            a.region = d.region(t.at(k + 1));
                    };
                    if (!a.fixed)
                        a.movable = d.movable++;
                    else
                        d.masters[a.master].fixed = true;
                    d.instance_id.emplace(a.name, d.instances.size());
                    d.instances.push_back(a);
                } else if (section == "REGIONS") {
                    Region r{};
                    r.name = t.at(0);
                    for (size_t k = 1; k < t.size(); ++k) {
                        if (t[k] == "(") {
                            r.boxes.push_back(
                                {integer(t[k + 1]), integer(t[k + 2]), integer(t[k + 5]), integer(t[k + 6])});
                            k += 7;
                        } else if (t[k] == "TYPE")
                            r.fence = t.at(k + 1) == "FENCE";
                    }
                    I id = d.regions.size() + 1;
                    d.region_id.emplace(r.name, id);
                    d.regions.push_back(std::move(r));
                } else if (section == "GROUPS") {
                    size_t k = 1;
                    while (k < t.size() && t[k] != "+")
                        ++k;
                    I region = -1;
                    for (size_t j = k; j + 1 < t.size(); ++j)
                        if (t[j] == "REGION")
                            region = d.region(t[j + 1]);
                    for (size_t j = 1; j < k; ++j)
                        d.patterns.emplace_back(t[j], region);
                } else if (section == "PINS") {
                    I px = 0, py = 0, o = 0;
                    bool placed = false;
                    double xmin = 1e99, ymin = 1e99, xmax = -1e99, ymax = -1e99;
                    std::vector<Box> shapes;
                    for (size_t k = 1; k < t.size(); ++k) {
                        if (t[k] == "LAYER") {
                            size_t j = k + 2;
                            while (j < t.size() && t[j] != "(" && t[j] != "+")
                                ++j;
                            shapes.push_back(
                                {integer(t[j + 1]), integer(t[j + 2]), integer(t[j + 5]), integer(t[j + 6])});
                        } else if (t[k] == "PLACED" || t[k] == "FIXED" || t[k] == "COVER") {
                            px = integer(t.at(k + 2));
                            py = integer(t.at(k + 3));
                            o = orient(t.at(k + 5));
                            placed = true;
                        }
                    };
                    for (auto b : shapes)
                        for (int u = 0; u < 2; ++u)
                            for (int v = 0; v < 2; ++v) {
                                auto q = transform(b[u * 2], b[1 + v * 2], o);
                                xmin = std::min(xmin, q.first);
                                xmax = std::max(xmax, q.first);
                                ymin = std::min(ymin, q.second);
                                ymax = std::max(ymax, q.second);
                            }
                    d.port_id.emplace(t[0], d.fixed.size());
                    d.fixed.push_back({t[0], {}, -1, px + (xmin + xmax) / 2, py + (ymin + ymax) / 2});
                } else if (section == "NETS") {
                    I begin = d.members.size();
                    bool pg = false;
                    for (size_t k = 1; k + 1 < t.size(); ++k)
                        if (t[k] == "USE" && (t[k + 1] == "POWER" || t[k + 1] == "GROUND"))
                            pg = true;
                    if (pg)
                        continue;
                    for (size_t k = 1; k < t.size() && t[k] != "+"; ++k)
                        if (t[k] == "(") {
                            I id;
                            if (t[k + 1] == "PIN") {
                                auto q = d.port_id.find(t[k + 2]);
                                id = -1 - q->second;
                            } else {
                                auto q = d.instance_id.find(t[k + 1]);
                                if (q == d.instance_id.end())
                                    throw std::runtime_error("Unknown instance: " + t[k + 1].str());
                                auto &a = d.instances[q->second];
                                if (!a.fixed)
                                    id = a.movable;
                                else {
                                    id = -1 - static_cast<I>(d.fixed.size());
                                    d.fixed.push_back({a.name, t[k + 2], q->second, 0, 0});
                                }
                            }
                            d.members.push_back(id);
                            k += 3;
                        };
                    d.net_names.push_back(t[0]);
                    d.net_ptr.push_back(d.members.size());
                } else if (section == "SPECIALNETS") {
                    I use = -1;
                    for (size_t k = 1; k + 1 < t.size(); ++k)
                        if (t[k] == "USE") {
                            if (t[k + 1] == "POWER")
                                use = 1;
                            else if (t[k + 1] == "GROUND")
                                use = 0;
                        }
                    if (use < 0)
                        continue;
                    bool m1 = false, previous = false;
                    I x = 0, y = 0;
                    for (size_t k = 1; k < t.size(); ++k) {
                        if (t[k] == "ROUTED" || t[k] == "NEW" || t[k] == "FIXED" || t[k] == "COVER") {
                            m1 = t.at(k + 1) == "metal1";
                            previous = false;
                        } else if (t[k] == "RECT") {
                            // RECT is a separate special-wire shape, never a continuation
                            // of the preceding centerline path.
                            m1 = false;
                            previous = false;
                            if (k + 1 < t.size() && t[k + 1] == "metal1") {
                                d.supply_rectangles.push_back({integer(t[k + 3]), integer(t[k + 4]),
                                                               integer(t[k + 7]), integer(t[k + 8]), use});
                                k += 9;
                            }
                        } else if (m1 && t[k] == "(") {
                            I nx = t[k + 1] == "*" ? x : integer(t[k + 1]),
                              ny = t[k + 2] == "*" ? y : integer(t[k + 2]);
                            if (previous) {
                                d.rails.push_back({y, std::min(x, nx), std::max(x, nx), use});
                            }
                            x = nx;
                            y = ny;
                            previous = true;
                            k += 3;
                        }
                    }
                } else if (section == "BLOCKAGES") {
                    if (t.empty() || t[0] != "PLACEMENT")
                        continue; // Routing blockages are not placement obstacles.
                    bool soft = false;
                    for (auto a : t)
                        if (a == "SOFT" || a == "PARTIAL")
                            soft = true;
                    if (soft)
                        continue;
                    for (size_t k = 1; k < t.size(); ++k)
                        if (t[k] == "RECT") {
                            d.obstacles.push_back(
                                {integer(t[k + 2]), integer(t[k + 3]), integer(t[k + 6]), integer(t[k + 7])});
                            k += 8;
                        }
                }
            };
        }
        // All other top-level syntax is scanned but not materialized.
    };
}

void parse_tech(Data &d) {
    Lexer l(d.tech_text);
    std::vector<View> t;
    for (auto v = l.next(); v.n; v = l.next())
        if (v == "SITE") {
            View name = l.next();
            double w = 0, h = 0;
            for (auto a = l.next(); a.n; a = l.next()) {
                if (a == "SIZE") {
                    statement(l, t);
                    w = number(t.at(0));
                    h = number(t.at(2));
                } else if (a == "END" && l.peek() == name) {
                    l.next();
                    break;
                }
            }
            if (w > 0 && h > 0)
                d.sites.emplace(name, std::array<double, 2>{w, h});
        }
}
void parse_lef(Data &d) {
    Lexer l(d.lef_text);
    std::vector<View> t;
    for (auto v = l.next(); v.n; v = l.next())
        if (v == "MACRO") {
            View name = l.next();
            auto found = d.master_id.find(name);
            Master *m = found == d.master_id.end() ? nullptr : &d.masters[found->second];
            for (auto a = l.next(); a.n; a = l.next()) {
                if (a == "END" && l.peek() == name) {
                    l.next();
                    break;
                }
                if (a == "SIZE") {
                    statement(l, t);
                    if (m) {
                        m->width = number(t.at(0));
                        m->height = number(t.at(2));
                    }
                } else if (a == "ORIGIN") {
                    statement(l, t);
                    if (m) {
                        m->ox = number(t.at(0));
                        m->oy = number(t.at(1));
                    }
                } else if (a == "PIN") {
                    View pin = l.next();
                    Pin geometry;
                    I pg = -1;
                    View layer;
                    double bottom = 1e99;
                    for (auto b = l.next(); b.n; b = l.next()) {
                        if (b == "END" && l.peek() == pin) {
                            l.next();
                            break;
                        }
                        if (b == "USE") {
                            auto use = l.next();
                            pg = use == "POWER" ? 1 : use == "GROUND" ? 0 : -1;
                        } else if (b == "LAYER") {
                            layer = l.next();
                        } else if (b == "RECT") {
                            statement(l, t);
                            double x1 = number(t[0]), y1 = number(t[1]), x2 = number(t[2]), y2 = number(t[3]);
                            if (m && m->fixed) {
                                geometry.x += (std::lround(x1 * d.dbu) + std::lround(x2 * d.dbu)) / 2.;
                                geometry.y += (std::lround(y1 * d.dbu) + std::lround(y2 * d.dbu)) / 2.;
                                ++geometry.count;
                            }
                            if (layer == "metal1")
                                bottom = std::min(bottom, (y1 + y2) / 2);
                        } else if (b == "POLYGON" && m && m->fixed)
                            throw std::runtime_error(
                                "Fixed macro polygon pin requires exact geometry support");
                    }
                    if (m && pg >= 0 && bottom < m->bottom) {
                        m->bottom = bottom;
                        m->pg = pg;
                    }
                    if (m && m->fixed && geometry.count) {
                        geometry.x /= geometry.count;
                        geometry.y /= geometry.count;
                        m->pins.emplace(pin, geometry);
                    }
                }
            }
        }
}

std::vector<Interval> covering(const std::vector<Box> &boxes, I bottom, I top) {
    std::vector<I> walls{bottom, top};
    for (auto b : boxes)
        if (b[1] < top && b[3] > bottom) {
            walls.push_back(std::max(bottom, b[1]));
            walls.push_back(std::min(top, b[3]));
        }
    std::sort(walls.begin(), walls.end());
    walls.erase(std::unique(walls.begin(), walls.end()), walls.end());
    std::vector<Interval> answer;
    bool first = true;
    for (size_t k = 1; k < walls.size(); ++k) {
        std::vector<Interval> slab;
        for (auto b : boxes)
            if (b[1] <= walls[k - 1] && b[3] >= walls[k])
                slab.emplace_back(b[0], b[2]);
        slab = merge(std::move(slab));
        if (first) {
            answer = std::move(slab);
            first = false;
        } else
            answer = intersect(answer, slab);
        if (answer.empty())
            break;
    }
    return answer;
}
I floor_div(I x, I y) {
    I q = x / y, r = x % y;
    return q - (r < 0);
}
I ceil_div(I x, I y) { return -floor_div(-x, y); }
void finalize(Data &d) {
    for (auto &a : d.instances)
        for (auto p : d.patterns)
            if (glob(a.name, p.first)) {
                a.region = p.second;
            }
    for (auto &a : d.instances)
        if (a.region < 0)
            a.region = 0;
    auto site = d.sites.find(d.rows.front().site);
    d.pitch = std::lround(site->second[0] * d.dbu);
    d.height = std::lround(site->second[1] * d.dbu);
    d.x0 = d.rows.front().x;
    d.y0 = d.rows.front().y;
    I ymax = d.y0;
    for (auto r : d.rows) {
        d.x0 = std::min(d.x0, r.x);
        d.y0 = std::min(d.y0, r.y);
        ymax = std::max(ymax, r.y);
    };
    d.nrows = (ymax - d.y0) / d.height + 1;
    d.types.reserve(d.masters.size());
    for (auto &m : d.masters) {
        I w = std::lround(m.width * d.dbu), h = std::lround(m.height * d.dbu);
        d.types.push_back({w / d.pitch, h / d.height, m.pg});
    }
    for (auto &a : d.instances) {
        if (a.fixed) {
            auto &m = d.masters[a.master];
            I w = std::lround(m.width * d.dbu), h = std::lround(m.height * d.dbu);
            if (a.o >= 4)
                std::swap(w, h);
            d.obstacles.push_back({a.x, a.y, a.x + w, a.y + h});
        } else {
            d.original_xy.push_back({a.x, a.y});
            d.xy.push_back({float(double(a.x - d.x0) / d.pitch), float(double(a.y - d.y0) / d.height)});
            d.cell_index.push_back({a.master, a.region});
        }
    }
    for (auto &f : d.fixed) {
        if (f.inst >= 0) {
            auto &a = d.instances[f.inst];
            auto &m = d.masters[a.master];
            auto p = m.pins.find(f.pin);
            auto q = transform(p->second.x, p->second.y, a.o);
            I w = std::lround(m.width * d.dbu), h = std::lround(m.height * d.dbu);
            double minx = 1e99, miny = 1e99;
            for (int i = 0; i < 2; ++i)
                for (int j = 0; j < 2; ++j) {
                    auto c = transform(i * w, j * h, a.o);
                    minx = std::min(minx, c.first);
                    miny = std::min(miny, c.second);
                }
            // OpenDB quantizes each LEF rectangle first, then truncates the final
            // world-coordinate average toward zero. Rounding here shifts some pins.
            f.x = static_cast<I>(a.x + q.first - minx);
            f.y = static_cast<I>(a.y + q.second - miny);
        }
        d.fixed_xy.push_back({float((f.x - d.x0) / d.pitch), float((f.y - d.y0) / d.height)});
    }
    for (auto &i : d.members)
        if (i < 0)
            i = d.movable + (-1 - i);
    std::vector<std::vector<Interval>> base(d.nrows), occupied(d.nrows);
    for (auto r : d.rows) {
        auto st = d.sites.find(r.site);
        if (r.y < d.die[1] || r.y + d.height > d.die[3])
            continue;
        I left = std::max(r.x, d.die[0]), right = std::min(r.x + r.n * r.step, d.die[2]);
        if (left < right)
            base[(r.y - d.y0) / d.height].emplace_back(left, right);
    }
    for (auto b : d.obstacles)
        if (b[0] < b[2] && b[1] < b[3]) {
            I first = std::max(I(0), floor_div(b[1] - d.y0, d.height)),
              last = std::min(d.nrows - 1, ceil_div(b[3] - d.y0, d.height) - 1);
            for (I r = first; r <= last; ++r)
                occupied[r].emplace_back(b[0], b[2]);
        }
    for (I r = 0; r < d.nrows; ++r) {
        auto free = subtract(merge(std::move(base[r])), merge(std::move(occupied[r])));
        I y = d.y0 + r * d.height;
        std::vector<Interval> forbidden;
        for (auto &region : d.regions)
            if (region.fence)
                for (auto b : region.boxes)
                    if (b[1] < y + d.height && b[3] > y)
                        forbidden.emplace_back(b[0], b[2]);
        auto add = [&](I region, const std::vector<Interval> &intervals) {
            std::vector<Interval> sites;
            for (auto q : intervals)
                sites.emplace_back(ceil_div(q.first - d.x0, d.pitch), floor_div(q.second - d.x0, d.pitch));
            for (auto q : merge(std::move(sites)))
                d.strips.push_back({region, q.first, q.second});
        };
        add(0, subtract(free, merge(std::move(forbidden))));
        for (size_t i = 0; i < d.regions.size(); ++i)
            if (d.regions[i].fence)
                add(i + 1, intersect(free, covering(d.regions[i].boxes, y, y + d.height)));
        d.row_ptr.push_back(d.strips.size());
    }
    for (auto rect : d.supply_rectangles) {
        I first = ceil_div(rect[1] - d.y0, d.height);
        I last = floor_div(rect[3] - d.y0, d.height);
        d.rails.push_back({d.y0 + first * d.height, rect[0], rect[2], rect[4]});
    }
    d.boundary_pg.assign(d.nrows + 1, -1);
    I phase = -1;
    for (auto rail : d.rails) {
        I r = (rail.y - d.y0) / d.height;
        if (r < 0 || r > d.nrows)
            continue;
        d.boundary_pg[r] = rail.type;
        I p = rail.type ^ (r & 1);
        phase = p;
    };
    for (I r = 0; r < d.nrows; ++r)
        d.row_pg.push_back(phase ^ (r & 1));
    Lexer c(d.constraint_text);
    for (auto v = c.next(); v.n; v = c.next()) {
        std::string s = v.str();
        auto pos = s.find('=');
        if (pos == std::string::npos)
            continue;
        std::string name = s.substr(0, pos), value = s.substr(pos + 1);
        char *end = nullptr;
        double n = std::strtod(value.c_str(), &end);
        if (name == "maximum_utilization")
            d.utilization = n / 100;
        else if (name == "maximum_movement")
            d.max_movement = n;
        else
            throw std::runtime_error("Unrecognized placement constraint: " + name);
    }
}

template <class T, size_t K>
size_t write_array(const std::string &path, const std::vector<std::array<T, K>> &rows, const char *dtype) {
    std::string h = "{'descr': '" + std::string(dtype) + "', 'fortran_order': False, 'shape': (" +
                    std::to_string(rows.size()) + ", " + std::to_string(K) + "), }";
    h += std::string((64 - (10 + h.size() + 1) % 64) % 64, ' ') + '\n';
    std::ofstream f(path, std::ios::binary);
    f.write("\x93NUMPY\x01\x00", 8);
    uint16_t n = h.size();
    f.put(n & 255);
    f.put(n >> 8);
    f.write(h.data(), h.size());
    f.write(reinterpret_cast<const char *>(rows.data()), rows.size() * sizeof(std::array<T, K>));
    require(bool(f), "Cannot write array");
    return rows.size() * sizeof(std::array<T, K>);
}
size_t write_vector(const std::string &path, const std::vector<I> &rows) {
    std::vector<std::array<I, 1>> out;
    out.reserve(rows.size());
    for (auto a : rows)
        out.push_back({a});
    return write_array(path, out, "<i4");
}
void json_name(std::ostream &out, View name) {
    out.put('"');
    size_t begin = 0;
    for (size_t i = 0; i < name.n; ++i) {
        unsigned char c = name.p[i];
        if (c == '"' || c == '\\' || c < 32) {
            out.write(name.p + begin, i - begin);
            if (c >= 32) {
                out.put('\\');
                out.put(c);
            } else {
                const char *hex = "0123456789abcdef";
                out << "\\u00";
                out.put(hex[c >> 4]);
                out.put(hex[c & 15]);
            }
            begin = i + 1;
        }
    }
    if (begin < name.n)
        out.write(name.p + begin, name.n - begin);
    out.put('"');
}
size_t write_data(const Data &d, const std::string &out) {
    size_t bytes = 0;
    bytes += write_array(out + "/cell_xy.npy", d.xy, "<f4");
    bytes += write_array(out + "/cell_index.npy", d.cell_index, "<i4");
    bytes += write_array(out + "/original_xy.npy", d.original_xy, "<i4");
    bytes += write_array(out + "/templates.npy", d.types, "<i4");
    bytes += write_array(out + "/fixed_xy.npy", d.fixed_xy, "<f4");
    bytes += write_array(out + "/strips.npy", d.strips, "<i4");
    bytes += write_vector(out + "/row_ptr.npy", d.row_ptr);
    bytes += write_vector(out + "/row_pg.npy", d.row_pg);
    std::vector<I> row_orientations(d.nrows);
    for (const auto &row : d.rows)
        row_orientations[(row.y - d.y0) / d.height] = row.o;
    bytes += write_vector(out + "/row_orientations.npy", row_orientations);
    bytes += write_vector(out + "/boundary_pg.npy", d.boundary_pg);
    bytes += write_vector(out + "/net_ptr.npy", d.net_ptr);
    bytes += write_vector(out + "/net_members.npy", d.members);
    std::ofstream names(out + "/names.json");
    names << "{\"movable\":[";
    bool first = true;
    for (auto a : d.instances)
        if (!a.fixed) {
            if (!first)
                names << ',';
            first = false;
            json_name(names, a.name);
        }
    names << "],\"masters\":[";
    for (size_t i = 0; i < d.masters.size(); ++i) {
        if (i)
            names << ',';
        json_name(names, d.masters[i].name);
    }
    names << "],\"nets\":[";
    for (size_t i = 0; i < d.net_names.size(); ++i) {
        if (i)
            names << ',';
        json_name(names, d.net_names[i]);
    }
    names << "],\"fixed\":[";
    for (size_t i = 0; i < d.fixed.size(); ++i) {
        if (i)
            names << ',';
        names << '[';
        json_name(names, d.fixed[i].name);
        names << ',';
        json_name(names, d.fixed[i].pin);
        names << ']';
    }
    names << "],\"regions\":[null";
    for (auto &region : d.regions) {
        names << ',';
        json_name(names, region.name);
    }
    names << "]}";
    require(bool(names), "Cannot write names");
    return bytes;
}
struct RetainedDef {
    std::string text;
    std::vector<std::array<int64_t, 2>> fields;
};

RetainedDef *extract_retained(const char **argv) {
        auto started = Clock::now();
        std::string output = argv[5];
        Data d;
        d.def_text = read_file(argv[3]);
        d.lef_text = read_file(argv[2]);
        d.tech_text = read_file(argv[1]);
        d.constraint_text = read_file(argv[4]);
        auto read = Clock::now();
        parse_def(d);
        auto def = Clock::now();
        parse_tech(d);
        parse_lef(d);
        auto lef = Clock::now();
        finalize(d);
        auto built = Clock::now();

        size_t bytes = write_data(d, output);
        std::ofstream movable_names(output + "/movable_names.txt");
        for (const auto &instance : d.instances) {
            if (!instance.fixed)
                movable_names << instance.name.str() << '\n';
        }
        auto written = Clock::now();
        auto seconds = [](auto a, auto b) { return std::chrono::duration<double>(b - a).count(); };
        struct rusage usage{};
        getrusage(RUSAGE_SELF, &usage);
        std::ofstream f(output + "/metadata.json");
        f << std::setprecision(10) << "{\"schema\":\"compact-iccad-input-v1\",\"movable\":" << d.movable
          << ",\"fixed_endpoints\":" << d.fixed.size() << ",\"templates\":" << d.masters.size()
          << ",\"nets\":" << d.net_names.size() << ",\"members\":" << d.members.size()
          << ",\"rows\":" << d.nrows << ",\"strips\":" << d.strips.size()
          << ",\"fences\":" << d.regions.size() << ",\"pitch_dbu\":" << d.pitch
          << ",\"row_height_dbu\":" << d.height << ",\"origin\":[" << d.x0 << ',' << d.y0
          << "],\"horizontal_vertical_ratio\":" << double(d.pitch) / d.height
          << ",\"utilization\":" << d.utilization << ",\"maximum_movement_rows\":" << d.max_movement
          << ",\"numeric_bytes\":" << bytes << ",\"peak_rss_bytes\":" << usage.ru_maxrss * 1024
          << ",\"seconds\":{\"read\":" << seconds(started, read) << ",\"def\":" << seconds(read, def)
          << ",\"lef\":" << seconds(def, lef) << ",\"finalize_including_strips\":" << seconds(lef, built)
          << ",\"write_arrays_and_names\":" << seconds(built, written)
          << ",\"total\":" << seconds(started, written) << "},\"teacher_inputs\":false}";
        // 实例顺序就是紧凑数组编号；偏移在首次分词时取得，不再扫描DEF。
        auto retained = new RetainedDef;
        retained->fields.reserve(d.movable);
        for (const auto &instance : d.instances) {
            if (!instance.fixed)
                retained->fields.push_back(instance.placement_field);
        }
        retained->text.swap(d.def_text);
        return retained;
}
