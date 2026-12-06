#include "network.h"

#include "core/hash.h"
#include "core/noise.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <queue>
#include <unordered_map>

namespace rota::physical {

using noise::smoothstep;

namespace {

constexpr int DX8[8] = { 1, 1, 0, -1, -1, -1, 0, 1 };
constexpr int DY8[8] = { 0, 1, 1, 1, 0, -1, -1, -1 };
constexpr float DD8[8] = { 1.f, 1.4142f, 1.f, 1.4142f, 1.f, 1.4142f, 1.f, 1.4142f };

struct AStar {
    int w = 0, h = 0;
    std::vector<float> g;
    std::vector<int> from;
    std::vector<std::uint32_t> stamp;
    std::uint32_t cur = 0;

    void init(int width, int height) {
        w = width;
        h = height;
        const std::size_t n = static_cast<std::size_t>(w) * h;
        g.assign(n, 0.f);
        from.assign(n, -1);
        stamp.assign(n, 0);
    }

    // Path of cell indices from a to b over the cost grid (multiplied by `mul`), searching only
    // inside a box around both ends. Empty if unreachable.
    std::vector<int> find(const Grid<float>& cost, const std::vector<float>& mul, int a, int b, float min_cost, int margin) {
        ++cur;
        const int ax = a % w, az = a / w, bx = b % w, bz = b / w;
        const int x0 = std::max(0, std::min(ax, bx) - margin), x1 = std::min(w - 1, std::max(ax, bx) + margin);
        const int z0 = std::max(0, std::min(az, bz) - margin), z1 = std::min(h - 1, std::max(az, bz) + margin);
        struct Node {
            float f;
            int i;
            bool operator>(const Node& o) const { return f > o.f || (f == o.f && i > o.i); }
        };
        std::priority_queue<Node, std::vector<Node>, std::greater<Node>> open;
        auto heur = [&](int i) {
            const float dx = static_cast<float>(i % w - bx);
            const float dz = static_cast<float>(i / w - bz);
            return std::sqrt(dx * dx + dz * dz) * min_cost;
        };
        stamp[static_cast<std::size_t>(a)] = cur;
        g[static_cast<std::size_t>(a)] = 0.f;
        from[static_cast<std::size_t>(a)] = -1;
        open.push({ heur(a), a });
        while (!open.empty()) {
            const Node n = open.top();
            open.pop();
            if (n.i == b) break;
            const std::size_t ni = static_cast<std::size_t>(n.i);
            if (n.f - heur(n.i) > g[ni] + 1e-4f) continue;
            const int x = n.i % w, z = n.i / w;
            const float c0 = cost[ni] * mul[ni];
            for (int k = 0; k < 8; ++k) {
                const int nx = x + DX8[k], nz = z + DY8[k];
                if (nx < x0 || nx > x1 || nz < z0 || nz > z1) continue;
                const int j = nz * w + nx;
                const std::size_t jj = static_cast<std::size_t>(j);
                const float c1 = cost[jj] * mul[jj];
                if (cost[jj] >= 1e8f) continue;
                const float ng = g[ni] + 0.5f * (c0 + c1) * DD8[k];
                if (stamp[jj] != cur || ng < g[jj]) {
                    stamp[jj] = cur;
                    g[jj] = ng;
                    from[jj] = n.i;
                    open.push({ ng + heur(j), j });
                }
            }
        }
        std::vector<int> path;
        if (stamp[static_cast<std::size_t>(b)] != cur) return path;
        for (int c = b; c >= 0; c = from[static_cast<std::size_t>(c)]) {
            path.push_back(c);
            if (c == a) break;
        }
        std::reverse(path.begin(), path.end());
        return path;
    }
};

void smooth_route(Route& r, int iterations) {
    for (int it = 0; it < iterations; ++it) {
        const std::size_t n = r.x.size();
        if (n < 3) return;
        std::vector<float> nx{ r.x[0] }, nz{ r.z[0] };
        for (std::size_t i = 0; i + 1 < n; ++i) {
            nx.push_back(0.75f * r.x[i] + 0.25f * r.x[i + 1]);
            nz.push_back(0.75f * r.z[i] + 0.25f * r.z[i + 1]);
            nx.push_back(0.25f * r.x[i] + 0.75f * r.x[i + 1]);
            nz.push_back(0.25f * r.z[i] + 0.75f * r.z[i + 1]);
        }
        nx.push_back(r.x[n - 1]);
        nz.push_back(r.z[n - 1]);
        r.x.swap(nx);
        r.z.swap(nz);
    }
}

} // namespace

std::vector<std::vector<float>> Network::roads_near(float x, float z, float radius) const {
    std::vector<std::vector<float>> out;
    for (const Route& r : routes) {
        if (r.kind == ROUTE_RAIL || r.kind == ROUTE_SEA) continue;
        bool near = false;
        for (std::size_t i = 0; i < r.x.size() && !near; i += 4) near = std::hypot(r.x[i] - x, r.z[i] - z) < radius;
        if (!near) continue;
        std::vector<float> pts;
        for (std::size_t i = 0; i < r.x.size(); ++i) {
            pts.push_back(r.x[i]);
            pts.push_back(r.z[i]);
        }
        out.push_back(std::move(pts));
    }
    return out;
}

void Network::build(const Terrain& t, const Ecology& e, const Human& hu, const WorldState& st, const NetworkParams& p, std::uint32_t seed) {
    const auto t0 = std::chrono::steady_clock::now();
    routes.clear();
    bridges.clear();
    mines.clear();
    const int w = t.prepared.w, h = t.prepared.h;
    const float s = t.spacing;
    const auto& S = hu.settlements;
    const int n = static_cast<int>(S.size());
    auto cell = [&](float x, float z) {
        return std::clamp(static_cast<int>(z / s), 0, h - 1) * w + std::clamp(static_cast<int>(x / s), 0, w - 1);
    };

    // links: each settlement to its nearest few, pruned to the relative-neighbourhood graph
    struct Link {
        int a, b;
        float d, importance;
    };
    std::vector<Link> links;
    for (int i = 0; i < n; ++i) {
        if (S[static_cast<std::size_t>(i)].population <= 0.f) continue;
        std::vector<std::pair<float, int>> near;
        for (int j = 0; j < n; ++j) {
            if (j == i || S[static_cast<std::size_t>(j)].population <= 0.f) continue;
            const float d = std::hypot(S[static_cast<std::size_t>(i)].x - S[static_cast<std::size_t>(j)].x, S[static_cast<std::size_t>(i)].z - S[static_cast<std::size_t>(j)].z);
            if (d < 30000.f * p.link_reach) near.emplace_back(d, j);
        }
        std::sort(near.begin(), near.end());
        for (std::size_t k = 0; k < std::min<std::size_t>(near.size(), 5); ++k) {
            const int j = near[k].second;
            if (j < i && std::any_of(links.begin(), links.end(), [&](const Link& l) { return l.a == j && l.b == i; })) continue;
            links.push_back({ i, j, near[k].first, 0.f });
        }
    }
    std::vector<Link> kept;
    for (const Link& l : links) {
        bool pruned = false;
        for (int c = 0; c < n && !pruned; ++c) {
            if (c == l.a || c == l.b || S[static_cast<std::size_t>(c)].population <= 0.f) continue;
            const float dac = std::hypot(S[static_cast<std::size_t>(l.a)].x - S[static_cast<std::size_t>(c)].x, S[static_cast<std::size_t>(l.a)].z - S[static_cast<std::size_t>(c)].z);
            const float dbc = std::hypot(S[static_cast<std::size_t>(l.b)].x - S[static_cast<std::size_t>(c)].x, S[static_cast<std::size_t>(l.b)].z - S[static_cast<std::size_t>(c)].z);
            pruned = std::max(dac, dbc) < l.d * 0.98f;
        }
        if (pruned) continue;
        Link k = l;
        k.importance = std::sqrt(S[static_cast<std::size_t>(l.a)].population * S[static_cast<std::size_t>(l.b)].population) / std::max(1.f, l.d * 0.001f);
        kept.push_back(k);
    }
    std::sort(kept.begin(), kept.end(), [](const Link& a, const Link& b) { return a.importance > b.importance || (a.importance == b.importance && (a.a < b.a || (a.a == b.a && a.b < b.b))); });

    AStar astar;
    astar.init(w, h);
    std::vector<float> mul(static_cast<std::size_t>(w) * h, 1.f);
    float min_cost = 1e30f;
    for (std::size_t i = 0; i < hu.travel_cost.size(); ++i) min_cost = std::min(min_cost, hu.travel_cost[i]);
    const float infra = [&] {
        float sum = 0.f;
        for (const auto& L : st.locations) sum += L.infrastructure;
        return st.locations.empty() ? 0.4f : sum / static_cast<float>(st.locations.size());
    }();

    auto add_route = [&](const std::vector<int>& path, int kind, float imp, int from, int to, float reuse) {
        if (path.size() < 2) return;
        Route r;
        r.kind = kind;
        r.importance = imp;
        r.from = from;
        r.to = to;
        for (int c : path) {
            r.x.push_back((static_cast<float>(c % w) + 0.5f) * s);
            r.z.push_back((static_cast<float>(c / w) + 0.5f) * s);
            mul[static_cast<std::size_t>(c)] = std::min(mul[static_cast<std::size_t>(c)], reuse);
        }
        if (from >= 0) {
            r.x.front() = S[static_cast<std::size_t>(from)].x;
            r.z.front() = S[static_cast<std::size_t>(from)].z;
        }
        if (to >= 0) {
            r.x.back() = S[static_cast<std::size_t>(to)].x;
            r.z.back() = S[static_cast<std::size_t>(to)].z;
        }
        smooth_route(r, 3);
        routes.push_back(std::move(r));
    };

    for (const Link& l : kept) {
        const auto& A = S[static_cast<std::size_t>(l.a)];
        const auto& B = S[static_cast<std::size_t>(l.b)];
        const int margin = 10 + static_cast<int>(l.d / s * 0.35f);
        const auto path = astar.find(hu.travel_cost, mul, cell(A.x, A.z), cell(B.x, B.z), min_cost * p.road_reuse, margin);
        const float minpop = std::min(A.population, B.population);
        int kind = ROUTE_TRACK;
        if (minpop > 1500.f || (A.named && B.named)) kind = ROUTE_ROAD;
        if (st.era >= 3.5f && minpop > 4000.f && infra > 0.5f) kind = ROUTE_HIGHWAY;
        add_route(path, kind, l.importance, l.a, l.b, p.road_reuse);
    }

    // railways once the era allows: between the larger towns, avoiding grades
    if (st.era >= p.rail_era && infra > 0.25f) {
        std::vector<int> towns;
        for (int i = 0; i < n; ++i)
            if (S[static_cast<std::size_t>(i)].population >= p.rail_min_population) towns.push_back(i);
        Grid<float> rail_cost = hu.travel_cost;
        for (std::size_t i = 0; i < rail_cost.size(); ++i) {
            if (rail_cost[i] >= 1e8f) continue;
            const float sl = e.slope[i];
            rail_cost[i] = s * 0.001f * (1.f + 400.f * sl * sl + 30.f * std::max(0.f, sl - 0.06f));
        }
        std::vector<float> rmul(static_cast<std::size_t>(w) * h, 1.f);
        // a tree over the towns (Prim's on straight distance), then one extra link per town
        std::vector<char> in(towns.size(), 0);
        if (!towns.empty()) in[0] = 1;
        for (std::size_t step = 1; step < towns.size(); ++step) {
            float best = 1e30f;
            int ba = -1, bb = -1;
            for (std::size_t i = 0; i < towns.size(); ++i) {
                if (!in[i]) continue;
                for (std::size_t j = 0; j < towns.size(); ++j) {
                    if (in[j]) continue;
                    const float d = std::hypot(S[static_cast<std::size_t>(towns[i])].x - S[static_cast<std::size_t>(towns[j])].x, S[static_cast<std::size_t>(towns[i])].z - S[static_cast<std::size_t>(towns[j])].z);
                    if (d < best) {
                        best = d;
                        ba = static_cast<int>(i);
                        bb = static_cast<int>(j);
                    }
                }
            }
            if (bb < 0) break;
            in[static_cast<std::size_t>(bb)] = 1;
            const auto& A = S[static_cast<std::size_t>(towns[static_cast<std::size_t>(ba)])];
            const auto& B = S[static_cast<std::size_t>(towns[static_cast<std::size_t>(bb)])];
            const auto path = astar.find(rail_cost, rmul, cell(A.x, A.z), cell(B.x, B.z), s * 0.001f * 0.5f, 20 + static_cast<int>(best / s * 0.4f));
            Route r;
            if (path.size() >= 2) {
                for (int c : path) rmul[static_cast<std::size_t>(c)] = 0.5f;
            }
            const std::size_t before = routes.size();
            add_route(path, ROUTE_RAIL, 0.f, towns[static_cast<std::size_t>(ba)], towns[static_cast<std::size_t>(bb)], 1.f);
            if (routes.size() > before) smooth_route(routes.back(), 1);
        }
    }

    // mines: worked where the ground is mountainous and the local economy has industry
    if (p.mines > 0.f) {
        struct Site {
            float x, z, score;
        };
        std::vector<Site> sites;
        const float gs = 3500.f;
        for (int j = 0; j < static_cast<int>(t.depth_m() / gs); ++j) {
            for (int i = 0; i < static_cast<int>(t.width_m() / gs); ++i) {
                const std::uint32_t hh = hash2(i, j, seed ^ SALT_MINE);
                const float x = (static_cast<float>(i) + 0.2f + 0.6f * unit(hh)) * gs;
                const float z = (static_cast<float>(j) + 0.2f + 0.6f * unit(rehash(hh, 1))) * gs;
                const int c = cell(x, z);
                const std::size_t ci = static_cast<std::size_t>(c);
                if (t.water_kind[ci] != WATER_NONE) continue;
                const float ore = noise::fbm(x / 11000.f, z / 11000.f, 3, seed ^ SALT_MINE);
                const float sl = e.slope[ci];
                const float sc = smoothstep(0.1f, 0.45f, ore) * smoothstep(30.f, 150.f, t.relief[ci]) * smoothstep(0.08f, 0.2f, sl) * (1.f - smoothstep(0.5f, 0.8f, sl));
                const int l = hu.locations.at(x, z, s);
                const float ind = (l >= 0 && static_cast<std::size_t>(l) < st.locations.size()) ? st.locations[static_cast<std::size_t>(l)].industry : 0.f;
                const float worked = p.mines * (0.15f + ind) * smoothstep(0.5f, 1.5f, st.era);
                if (sc > 0.15f && unit(rehash(hh, 2)) < worked) sites.push_back({ x, z, sc });
            }
        }
        for (const Site& m : sites) {
            // spur road to the nearest settlement
            int best = -1;
            float bd = 1e30f;
            for (int i = 0; i < n; ++i) {
                if (S[static_cast<std::size_t>(i)].population <= 0.f) continue;
                const float d = std::hypot(S[static_cast<std::size_t>(i)].x - m.x, S[static_cast<std::size_t>(i)].z - m.z);
                if (d < bd) {
                    bd = d;
                    best = i;
                }
            }
            const float ang = std::atan2(t.height_at(m.x, m.z + 30.f) - t.height_at(m.x, m.z - 30.f), t.height_at(m.x + 30.f, m.z) - t.height_at(m.x - 30.f, m.z));
            mines.push_back({ m.x, m.z, ang, 1.f + m.score });
            if (best >= 0 && bd < 15000.f) {
                const auto path = astar.find(hu.travel_cost, mul, cell(m.x, m.z), cell(S[static_cast<std::size_t>(best)].x, S[static_cast<std::size_t>(best)].z), min_cost * p.road_reuse, 30);
                add_route(path, ROUTE_TRACK, 0.f, -1, best, p.road_reuse);
            }
        }
    }

    // bridges where a road or railway crosses a river carrying water
    std::unordered_map<std::int64_t, std::vector<std::array<float, 4>>> river_bins;
    const float rb = 200.f;
    auto key = [](int a, int b) { return (static_cast<std::int64_t>(a) << 32) ^ static_cast<std::uint32_t>(b); };
    for (const River& rv : t.rivers) {
        if (!rv.visible) continue;
        for (std::size_t i = 0; i + 1 < rv.x.size(); ++i) {
            const float ang = std::atan2(rv.z[i + 1] - rv.z[i], rv.x[i + 1] - rv.x[i]);
            river_bins[key(static_cast<int>(rv.x[i] / rb), static_cast<int>(rv.z[i] / rb))].push_back({ rv.x[i], rv.z[i], rv.width[i], ang });
        }
    }
    for (const Route& r : routes) {
        if (r.kind == ROUTE_SEA) continue;
        bool inside = false;
        float sx = 0.f, sz = 0.f;
        float wmax = 0.f;
        for (std::size_t i = 0; i < r.x.size(); ++i) {
            float best_w = 0.f;
            const int bx = static_cast<int>(r.x[i] / rb), bz = static_cast<int>(r.z[i] / rb);
            for (int dz = -1; dz <= 1; ++dz) {
                for (int dx = -1; dx <= 1; ++dx) {
                    auto it = river_bins.find(key(bx + dx, bz + dz));
                    if (it == river_bins.end()) continue;
                    for (const auto& q : it->second) {
                        const float d = std::hypot(q[0] - r.x[i], q[1] - r.z[i]);
                        if (d < q[2] * 0.5f + 8.f) best_w = std::max(best_w, q[2]);
                    }
                }
            }
            if (best_w > 0.f && !inside) {
                inside = true;
                sx = r.x[i];
                sz = r.z[i];
                wmax = best_w;
            } else if (best_w > 0.f) {
                wmax = std::max(wmax, best_w);
            } else if (inside) {
                inside = false;
                const float ex = r.x[i], ez = r.z[i];
                const float ang = std::atan2(ez - sz, ex - sx);
                const float len = std::max(std::hypot(ex - sx, ez - sz), wmax) + 14.f;
                bridges.push_back({ 0.5f * (sx + ex), 0.5f * (sz + ez), ang, len, r.kind });
            }
        }
    }

    // sea lanes between ports, over water on a coarse grid
    std::vector<int> ports;
    for (int i = 0; i < n; ++i)
        if (S[static_cast<std::size_t>(i)].port && S[static_cast<std::size_t>(i)].has_port_site) ports.push_back(i);
    if (ports.size() >= 2) {
        Grid<float> sea_cost;
        sea_cost.resize(w, h, 1e9f);
        for (std::size_t i = 0; i < sea_cost.size(); ++i) {
            if (t.water_kind[i] == WATER_SEA) sea_cost[i] = s * 0.001f * (1.f + 3.f * (1.f - smoothstep(-60.f, -5.f, -t.prepared[i])));
        }
        std::vector<float> smul(static_cast<std::size_t>(w) * h, 1.f);
        for (std::size_t a = 0; a < ports.size(); ++a) {
            for (std::size_t b = a + 1; b < ports.size(); ++b) {
                const auto& A = S[static_cast<std::size_t>(ports[a])];
                const auto& B = S[static_cast<std::size_t>(ports[b])];
                const float ca = std::cos(A.port_angle), sa = std::sin(A.port_angle);
                const float cb = std::cos(B.port_angle), sb = std::sin(B.port_angle);
                const int from = cell(A.port_x + ca * 250.f, A.port_z + sa * 250.f);
                const int to = cell(B.port_x + cb * 250.f, B.port_z + sb * 250.f);
                if (t.water_kind[static_cast<std::size_t>(from)] != WATER_SEA || t.water_kind[static_cast<std::size_t>(to)] != WATER_SEA) continue;
                const auto path = astar.find(sea_cost, smul, from, to, s * 0.001f, 200);
                if (path.size() < 2) continue;
                Route r;
                r.kind = ROUTE_SEA;
                r.from = ports[a];
                r.to = ports[b];
                for (std::size_t k = 0; k < path.size(); k += 3) {
                    r.x.push_back((static_cast<float>(path[k] % w) + 0.5f) * s);
                    r.z.push_back((static_cast<float>(path[k] / w) + 0.5f) * s);
                }
                r.x.push_back((static_cast<float>(path.back() % w) + 0.5f) * s);
                r.z.push_back((static_cast<float>(path.back() / w) + 0.5f) * s);
                smooth_route(r, 3);
                routes.push_back(std::move(r));
            }
        }
    }
    build_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

}
