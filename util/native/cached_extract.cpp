// 阶段一：读取四个有效竞赛输入，提取几何、连接、围栏和M1供电极性。
// Compact input extraction for the agreed ICCAD2017 placement interface.
// It deliberately does not implement routing, via, or signal-pin DRC analysis.
#include <algorithm>
#include <array>
#include <chrono>
#include <cerrno>
#include <cctype>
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
#include <tuple>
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
// Flags shared by the cached flip interface: Y reflection=1, X reflection=4.
I symmetry_flags(const std::vector<View> &symbols) {
    bool x = false, y = false, rotation = false;
    for (auto token : symbols) {
        std::string name = token.str();
        for (char &letter : name) letter = char(std::toupper(static_cast<unsigned char>(letter)));
        x = x || name == "X";
        y = y || name == "Y";
        rotation = rotation || name == "R90";
    }
    if (rotation && (x || y)) x = y = true;
    return (y ? 1 : 0) | (x ? 4 : 0);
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
struct Master {
    View name;
    Map<std::array<double,2>> centers;
    double width = 0, height = 0, ox = 0, oy = 0;
    I pg = -1;
    double bottom = 1e99;
    View site;
    I symmetry = 0;
    std::array<std::string, 2> edge_types{{"DEFAULT", "DEFAULT"}};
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
struct Row {
    View site;
    I x, y, n, step, o;
};
struct Rail {
    I y, left, right, type;
};
struct Data {
    struct Connection { I net, instance; View pin; };
    std::vector<Connection> connections;
    Map<std::array<double,2>> ports;
    std::string def_text, lef_text, tech_text, constraint_text;
    std::vector<Master> masters;
    Map<I> master_id, region_id;
    std::vector<Inst> instances;
    std::vector<Row> rows;
    std::vector<Region> regions;
    std::vector<std::pair<View, I>> patterns;
    std::vector<Box> obstacles;
    std::vector<Rail> rails;
    Map<I> routing_layers;
    Map<std::vector<std::array<int64_t, 5>>> pin_vias;
    std::vector<std::array<int64_t, 8>> pin_rects, pin_fixed;
    std::vector<std::tuple<std::string, std::string, double>> edge_rules;
    std::vector<std::array<I, 5>> supply_rectangles;
    Map<std::array<double, 2>> sites;
    Map<I> site_symmetry;
    Box die{};
    I dbu = 0, movable = 0, pitch = 0, height = 0, x0 = 0, y0 = 0, nrows = 0;
    double utilization = 0, max_movement = -1;
    std::vector<std::array<I, 3>> strips, types;
    std::vector<I> row_ptr{0}, row_pg, boundary_pg;
    std::vector<std::array<I, 2>> original_xy, cell_index;
    std::vector<std::array<float, 2>> xy;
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
#include "pin_input.inc"
void parse_def(Data &d) {
    Lexer l(d.def_text);
    Map<I> instances;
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
                   v == "SPECIALNETS" || v == "BLOCKAGES" || v == "VIAS") {
            View section = v;
            I count = integer(l.next());
            l.next();
            if (section == "COMPONENTS") {
                d.instances.reserve(count);
            }
            if (section == "NETS") {
                instances.reserve(d.instances.size());
                for (I i=0; i<I(d.instances.size()); ++i) instances.emplace(d.instances[i].name,i);
                d.connections.reserve(size_t(count)*3);
                for (I net=0; l.next() != "END"; ++net) {
                    statement(l,t);
                    const auto start = d.connections.size();
                    for (size_t k=1; k<t.size(); ++k) {
                        if (t[k] == "+") {
                            for (; k+1<t.size(); ++k)
                                if (t[k]=="USE" && (t[k+1]=="POWER" || t[k+1]=="GROUND"))
                                    d.connections.resize(start);
                            break;
                        }
                        if (t[k]=="(" && k+3<t.size() && t[k+3]==")") {
                            I inst = t[k+1]=="PIN" ? -1 : instances.at(t[k+1]);
                            d.connections.push_back({net,inst,t[k+2]});
                            k+=3;
                        }
                    }
                }
                l.next();
                continue;
            }
            while (true) {
                auto first = l.next();
                if (first == "END") {
                    l.next();
                    break;
                };
                statement(l, t);
                if (section == "COMPONENTS") {
                    Inst a{};
                    a.name = t[0];
                    a.master = d.master(t[1]);
                    a.region = -1;
                    a.movable = -1;
                    for (size_t k = 2; k < t.size(); ++k) {
                        if (t[k] == "FIXED" || t[k] == "PLACED" || t[k] == "COVER") {
                            a.fixed = t[k] != "PLACED";
                            a.x = integer(t[k + 2]);
                            a.y = integer(t[k + 3]);
                            a.o = orient(t[k + 5]);
                            a.placement_field = {t[k - 1].p - d.def_text.data(),
                                t[k + 5].p + t[k + 5].n - d.def_text.data()};
                        } else if (t[k] == "REGION")
                            a.region = d.region(t.at(k + 1));
                    };
                    if (!a.fixed)
                        a.movable = d.movable++;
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
                } else if (section == "VIAS") {
                    pin_read_via(d, t);
                } else if (section == "PINS") {
                    pin_read_port(d, t);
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
                    pin_read_routes(d, use, t);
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
    // Reuse the NETS index. Processing GROUPS in declaration order preserves
    // the last matching region even when explicit names and globs overlap.
    if (!d.patterns.empty() && instances.empty()) {
        instances.reserve(d.instances.size());
        for (I i=0;i<I(d.instances.size());++i) instances.emplace(d.instances[i].name,i);
    }
    for (auto p : d.patterns) {
        const View name = p.first;
        if (std::memchr(name.p, '*', name.n) || std::memchr(name.p, '?', name.n)) {
            for (auto &a : d.instances)
                if (glob(a.name, name)) a.region = p.second;
        } else {
            auto at = instances.find(name);
            if (at != instances.end()) d.instances[at->second].region = p.second;
        }
    }
}
void parse_tech(Data &d) {
    Lexer l(d.tech_text);
    std::vector<View> t;
    for (auto v = l.next(); v.n; v = l.next())
        if (v == "PROPERTYDEFINITIONS") {
            for (auto token = l.next(); token.n; token = l.next()) {
                if (token == "END" && l.peek() == "PROPERTYDEFINITIONS") { l.next(); break; }
                if (token.p[0] == '"' && token.str().find("CELLEDGESPACINGTABLE") != std::string::npos)
                    pin_edge_property(d, nullptr, token);
            }
        } else if (v == "LAYER") {
            View name = l.next();
            if (l.peek() == ";") continue; // VIA/VIARULE中的层引用，不是层定义。
            for (auto token = l.next(); token.n; token = l.next()) {
                if (token == "TYPE" && l.next() == "ROUTING")
                    d.routing_layers.emplace(name, I(d.routing_layers.size()));
                if (token == "END" && l.peek() == name) { l.next(); break; }
            }
        } else if (v.n && v.p[0] == '"' && v.str().find("CELLEDGESPACINGTABLE") != std::string::npos) {
            pin_edge_property(d, nullptr, v);
        } else if (v == "SITE") {
            View name = l.next();
            double w = 0, h = 0;
            I symmetry = 0;
            for (auto a = l.next(); a.n; a = l.next()) {
                if (a == "SIZE") {
                    statement(l, t);
                    w = number(t.at(0));
                    h = number(t.at(2));
                } else if (a == "SYMMETRY") {
                    statement(l, t);
                    symmetry = symmetry_flags(t);
                } else if (a == "END" && l.peek() == name) {
                    l.next();
                    break;
                }
            }
            if (w > 0 && h > 0) {
                d.sites.emplace(name, std::array<double, 2>{w, h});
                d.site_symmetry.emplace(name, symmetry);
            }
        }
}
// Use the same x-slab partition for polygon pins as for the HPWL reference.
template<typename Emit>
void split_pin_polygon(const std::vector<View> &t, Emit emit) {
    std::vector<double> x, y;
    for (size_t k = 0; k < t.size(); k += 2) {
        x.push_back(number(t[k]));
        y.push_back(number(t[k+1]));
    }
    auto cuts = x;
    std::sort(cuts.begin(), cuts.end());
    cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());
    std::vector<double> crossings;
    for (size_t k = 1; k < cuts.size(); ++k) {
        crossings.clear();
        const double mid = (cuts[k-1] + cuts[k]) / 2;
        for (size_t i = 0, j = x.size()-1; i < x.size(); j = i++) {
            if (y[i] != y[j] && x[i] != x[j])
                throw std::runtime_error("Nonorthogonal LEF pin polygon");
            if ((x[i] < mid) != (x[j] < mid)) crossings.push_back(y[i]);
        }
        std::sort(crossings.begin(), crossings.end());
        for (size_t i = 1; i < crossings.size(); i += 2)
            emit(cuts[k-1], crossings[i-1], cuts[k], crossings[i]);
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
            I pin_id = 0;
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
                } else if (a == "SYMMETRY") {
                    statement(l, t);
                    if (m) m->symmetry = symmetry_flags(t);
                } else if (a == "SITE") {
                    statement(l, t);
                    if (m) m->site = t[0];
                } else if (a == "PROPERTY") {
                    statement(l, t);
                    if (m && t.size() >= 2 && t[0] == "LEF58_EDGETYPE") pin_edge_property(d, m, t[1]);
                } else if (a == "PIN") {
                    View pin = l.next();
                    double sx = 0, sy = 0;
                    I boxes = 0;
                    const size_t first_rect = d.pin_rects.size();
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
                        } else if (b == "RECT" || b == "POLYGON") {
                            statement(l, t);
                            auto add_box = [&](double x1,double y1,double x2,double y2) {
                                sx += std::round(x1*d.dbu) + std::round(x2*d.dbu);
                                sy += std::round(y1*d.dbu) + std::round(y2*d.dbu);
                                ++boxes;
                                if (m && routing_layer(d, layer) >= 0) {
                                    const double scale = 2. * d.dbu;
                                    d.pin_rects.push_back({found->second, pin_id, -1, routing_layer(d, layer),
                                        std::llround(x1 * scale), std::llround(y1 * scale),
                                        std::llround(x2 * scale), std::llround(y2 * scale)});
                                }
                                if (layer == "metal1") bottom = std::min(bottom, (y1 + y2) / 2);
                            };
                            if (b == "POLYGON") split_pin_polygon(t, add_box);
                            else add_box(number(t[0]),number(t[1]),number(t[2]),number(t[3]));
                        }
                    }
                    if (m && boxes) m->centers[pin] = {{sx/(2*boxes),sy/(2*boxes)}};
                    if (pg >= 0 || pin == "vdd" || pin == "vss" || pin == "VDD" || pin == "VSS")
                        d.pin_rects.resize(first_rect);
                    ++pin_id;
                    if (m && pg >= 0 && bottom < m->bottom) {
                        m->bottom = bottom;
                        m->pg = pg;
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
    bytes += write_array(out + "/strips.npy", d.strips, "<i4");
    bytes += write_vector(out + "/row_ptr.npy", d.row_ptr);
    bytes += write_vector(out + "/row_pg.npy", d.row_pg);
    std::vector<I> row_orientations(d.nrows);
    // Overlapping taller-SITE rows do not define the base-grid orientation.
    for (const auto &row : d.rows)
        if (row.site == d.rows.front().site)
            row_orientations[(row.y - d.y0) / d.height] = row.o;
    bytes += write_vector(out + "/row_orientations.npy", row_orientations);
    return bytes;
}
struct RetainedDef {
    std::string text;
    std::vector<std::array<double,8>> terminals;
    std::vector<std::array<int64_t, 2>> fields;
    std::vector<std::array<int64_t, 8>> pins, fixed;
    std::vector<I> symmetry;
};
void write_spacing_table(const std::string &path, const std::vector<I> &table, size_t types) {
    std::string n = std::to_string(types);
    std::string header = "{'descr': '<i4', 'fortran_order': False, 'shape': (" + n + ", " + n + "), }";
    header += std::string((64 - (10 + header.size() + 1) % 64) % 64, ' ') + '\n';
    std::ofstream file(path, std::ios::binary);
    file.write("\x93NUMPY\x01\x00", 8);
    file.put(header.size() & 255);
    file.put(header.size() >> 8);
    file.write(header.data(), header.size());
    file.write(reinterpret_cast<const char *>(table.data()), table.size() * sizeof(I));
    require(bool(file), "Cannot write edge spacing table");
}
RetainedDef *extract_retained(const char **argv) {
        auto started = Clock::now();
        std::string output = argv[5];
        Data d;
        d.def_text = read_file(argv[3]);
        d.lef_text = read_file(argv[2]);
        d.tech_text = read_file(argv[1]);
        d.constraint_text = read_file(argv[4]);
        auto read = Clock::now();
        parse_tech(d);
        parse_def(d);
        auto def = Clock::now();
        parse_lef(d);
        auto lef = Clock::now();
        finalize(d);
        auto built = Clock::now();
        size_t bytes = write_data(d, output);
        std::map<std::string, I> labels{{"DEFAULT", 0}};
        auto edge_id = [&](const std::string &name) { return labels.emplace(name, I(labels.size())).first->second; };
        for (auto &rule : d.edge_rules) {
            edge_id(std::get<0>(rule));
            edge_id(std::get<1>(rule));
        }
        std::vector<std::array<I, 2>> types(d.masters.size());
        for (size_t i = 0; i < types.size(); ++i)
            types[i] = {edge_id(d.masters[i].edge_types[0]), edge_id(d.masters[i].edge_types[1])};
        std::vector<I> edge_spacing(labels.size() * labels.size());
        for (auto &rule : d.edge_rules) {
            size_t a = labels[std::get<0>(rule)], b = labels[std::get<1>(rule)];
            I sites = I(std::ceil(std::get<2>(rule) * d.dbu / d.pitch - 1e-9));
            edge_spacing[a * labels.size() + b] = edge_spacing[b * labels.size() + a] = sites;
        }
        std::vector<std::array<I, 2>> edge_types;
        for (auto cell : d.cell_index) edge_types.push_back(types[cell[0]]);
        std::vector<I> row_mirror(d.nrows);
        for (const auto &row : d.rows)
            if (row.site == d.rows.front().site)
                row_mirror[(row.y - d.y0) / d.height] = row.o == 2 || row.o == 3;
        write_array(output + "/edge_types.npy", edge_types, "<i4");
        write_spacing_table(output + "/edge_spacing.npy", edge_spacing, labels.size());
        write_vector(output + "/row_mirror.npy", row_mirror);
        auto written = Clock::now();
        auto seconds = [](auto a, auto b) { return std::chrono::duration<double>(b - a).count(); };
        struct rusage usage{};
        getrusage(RUSAGE_SELF, &usage);
        std::ofstream f(output + "/metadata.json");
        f << std::setprecision(10) << "{\"schema\":\"compact-iccad-input-v1\",\"movable\":" << d.movable
          << ",\"templates\":" << d.masters.size()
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
        // Store port and initial GP coordinates in DBU and retain the local
        // pin center so that a change of row can reflect it without reparsing.
        retained->terminals.reserve(d.connections.size());
        for (const auto &con : d.connections) {
            if (con.instance < 0) {
                const auto &p = d.ports.at(con.pin);
                retained->terminals.push_back({double(con.net),-1.,p[0],p[1],0.,0.,0.,0.});
            } else {
                const auto &inst = d.instances[con.instance];
                const auto &m = d.masters[inst.master];
                const auto &p = m.centers.at(con.pin);
                const double w = std::round(m.width*d.dbu), h = std::round(m.height*d.dbu);
                const auto local = transform(p[0],p[1],inst.o);
                const auto corner = transform(w,h,inst.o);
                const double px = std::trunc(inst.x+local.first-std::min(0.,corner.first));
                const double py = std::trunc(inst.y+local.second-std::min(0.,corner.second));
                retained->terminals.push_back({double(con.net),double(inst.movable),px,py,p[0],p[1],w,h});
            }
        }
        retained->fields.reserve(d.movable);
        for (const auto &instance : d.instances) {
            if (!instance.fixed)
                retained->fields.push_back(instance.placement_field);
        }
        retained->pins = std::move(d.pin_rects);
        retained->fixed = std::move(d.pin_fixed);
        for (auto &master : d.masters) {
            auto site = d.site_symmetry.find(master.site);
            I site_y = site != d.site_symmetry.end() && (site->second & 1);
            retained->symmetry.push_back(master.symmetry | (site_y ? 2 : 0));
        }
        retained->text.swap(d.def_text);
        return retained;
}
