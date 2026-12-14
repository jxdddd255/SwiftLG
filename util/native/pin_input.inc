// 在已有分词记录上补充引脚几何。几何缓存统一使用半DBU。
using WideBox = std::array<int64_t, 4>;
I routing_layer(const Data &d, View name) {
    auto layer = d.routing_layers.find(name);
    return layer == d.routing_layers.end() ? -1 : layer->second;
}
size_t pin_point(const std::vector<View> &t, size_t start, const std::array<int64_t, 3> &previous,
                 std::array<int64_t, 3> &point) {
    point = {t[start + 1] == "*" ? previous[0] : 2LL * integer(t[start + 1]),
             t[start + 2] == "*" ? previous[1] : 2LL * integer(t[start + 2]), 0};
    if (t[start + 3] == ")") return start + 4;
    point[2] = 2LL * integer(t[start + 3]);
    return start + 5;
}
void pin_add_fixed(Data &d, I use, I layer, WideBox box) {
    if (layer >= 0) d.pin_fixed.push_back({use, layer, box[0], box[1], box[2], box[3], 0, 0});
}
void pin_read_via(Data &d, const std::vector<View> &t) {
    auto &shapes = d.pin_vias[t[0]];
    for (size_t k = 1; k + 9 < t.size(); ++k) {
        if (t[k] != "RECT") continue;
        I layer = routing_layer(d, t[k + 1]);
        if (layer >= 0)
            shapes.push_back({layer, 2LL * integer(t[k + 3]), 2LL * integer(t[k + 4]),
                              2LL * integer(t[k + 7]), 2LL * integer(t[k + 8])});
    }
}
void pin_read_routes(Data &d, I use, const std::vector<View> &t) {
    I layer = -1;
    int64_t width = 0;
    bool routing = false, have_point = false;
    std::array<int64_t, 3> previous{};
    for (size_t k = 1; k < t.size();) {
        auto token = t[k];
        if (token == "ROUTED" || token == "NEW" || token == "FIXED" || token == "COVER") {
            routing = true;
            have_point = false;
            layer = routing_layer(d, t[k + 1]);
            width = integer(t[k + 2]); // half the full width, expressed in half-DBU
            k += 3;
        } else if (token == "RECT" && k + 9 < t.size()) {
            routing = false;
            pin_add_fixed(d, use, routing_layer(d, t[k + 1]),
                          {2LL * integer(t[k + 3]), 2LL * integer(t[k + 4]),
                           2LL * integer(t[k + 7]), 2LL * integer(t[k + 8])});
            k += 10;
        } else if (routing && token == "(") {
            std::array<int64_t, 3> point{};
            k = pin_point(t, k, previous, point);
            if (have_point && width > 0) {
                auto a = previous, b = point;
                if (a[0] == b[0]) {
                    if (b[1] < a[1]) std::swap(a, b);
                    pin_add_fixed(d, use, layer, {a[0] - width, a[1] - a[2], b[0] + width, b[1] + b[2]});
                } else if (a[1] == b[1]) {
                    if (b[0] < a[0]) std::swap(a, b);
                    pin_add_fixed(d, use, layer, {a[0] - a[2], a[1] - width, b[0] + b[2], b[1] + width});
                }
            }
            if (k < t.size()) {
                auto via = d.pin_vias.find(t[k]);
                if (via != d.pin_vias.end()) {
                    for (const auto &v : via->second)
                        pin_add_fixed(d, use, I(v[0]), {v[1] + point[0], v[2] + point[1],
                                                       v[3] + point[0], v[4] + point[1]});
                    ++k;
                }
            }
            previous = point;
            have_point = true;
        } else {
            ++k;
        }
    }
}
void pin_read_port(Data &d, const std::vector<View> &t) {
    struct Position { I x = 0, y = 0, orientation = 0; bool placed = false; };
    std::vector<Position> positions(1);
    std::vector<std::tuple<I, size_t, Box>> shapes;
    for (size_t k = 1; k < t.size(); ++k) {
        if (t[k] == "PORT") positions.emplace_back();
        else if (t[k] == "PLACED" || t[k] == "FIXED" || t[k] == "COVER")
            positions.back() = {integer(t[k + 2]), integer(t[k + 3]), orient(t[k + 5]), true};
        else if (t[k] == "LAYER") {
            I layer = routing_layer(d, t[k + 1]);
            size_t j = k + 2;
            while (j < t.size() && t[j] != "(" && t[j] != "+") ++j;
            shapes.emplace_back(layer, positions.size() - 1,
                                Box{integer(t[j + 1]), integer(t[j + 2]), integer(t[j + 5]), integer(t[j + 6])});
        }
    }
    double lx=1e99, ly=1e99, ux=-1e99, uy=-1e99;
    for (const auto &entry : shapes) {
        auto layer = std::get<0>(entry);
        auto position = positions[std::get<1>(entry)];
        if (!position.placed) position = positions[0];
        auto rect = std::get<2>(entry);
        auto a = transform(rect[0], rect[1], position.orientation);
        auto b = transform(rect[2], rect[3], position.orientation);
        lx=std::min(lx,position.x+std::min(a.first,b.first));
        ly=std::min(ly,position.y+std::min(a.second,b.second));
        ux=std::max(ux,position.x+std::max(a.first,b.first));
        uy=std::max(uy,position.y+std::max(a.second,b.second));
        pin_add_fixed(d, 2, layer, {2LL * int64_t(std::min(a.first, b.first) + position.x),
                                   2LL * int64_t(std::min(a.second, b.second) + position.y),
                                   2LL * int64_t(std::max(a.first, b.first) + position.x),
                                   2LL * int64_t(std::max(a.second, b.second) + position.y)});
    }
    if (!shapes.empty()) d.ports[t[0]]={{(lx+ux)*.5,(ly+uy)*.5}};
}
void pin_edge_property(Data &d, Master *master, View value) {
    if (!value.n || value.p[0] != '"') return;
    std::string property(value.p + 1, value.n - 2);
    Lexer lex(property);
    for (auto token = lex.next(); token.n; token = lex.next()) {
        if (token != "EDGETYPE") continue;
        std::string left = lex.next().str(), right = lex.next().str();
        if (master) {
            if (left == "LEFT") master->edge_types[0] = right;
            if (left == "RIGHT") master->edge_types[1] = right;
        } else {
            d.edge_rules.emplace_back(left, right, number(lex.next()));
        }
    }
}
