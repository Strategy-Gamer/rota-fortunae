// Runs the planet backend without Godot over camera paths on the real map, and reports generation
// work, cache behaviour, memory and the cost of a localized change, or how consistent the page
// levels' land use is. Built and driven by lab.py:
//     py tools/physical_lab/lab.py planet <out_dir> [path=NAME@MPP,...] [era=E] [change=FACTOR] [consistency=NAME,... box=M]
#include "physical/planet/planet.h"
#include "physical/meshgen.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

using namespace rota::physical;
using namespace rota::physical::planet;
using Clock = std::chrono::steady_clock;

static double ms_since(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

static std::string read_file(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

// What a view needs, chosen as PlanetView chooses it (project/World/planet_view.gd).
constexpr double VIEW_W = 1600.0, VIEW_H = 900.0, PITCH_STRETCH = 1.3;
constexpr double SYMBOL_BASE_MPP = 1.5;
constexpr int ROADS_MAX_BAND = 3, ROADS_MAX_LEVEL = 8; // planet_ribbons.gd

struct View {
    std::string name;
    double x, z, mpp;
};

struct Item {
    int kind;   // 0 page, 1 chunk, 2 ribbon tile
    int a, b, c, d;
    bool operator<(const Item& o) const { return std::tie(kind, a, b, c, d) < std::tie(o.kind, o.a, o.b, o.c, o.d); }
};

static int vt_level(double mpp) { return std::clamp(static_cast<int>(std::lround(std::log2(mpp * 2.0 / TEXEL0_M))), 0, PAGE_LEVELS - 1); }
static int symbol_level(double mpp) { return std::clamp(static_cast<int>(std::lround(std::log2(mpp / SYMBOL_BASE_MPP))), 0, MAX_SYMBOL_LEVEL); }
static int ribbon_band(double view_w) { return std::clamp(static_cast<int>(std::lround(std::log(view_w / 3.0 / 4096.0) / std::log(4.0))), 0, RIBBON_BANDS - 1); }

static std::array<double, 4> view_rect(const View& v) {
    const double hw = 0.5 * VIEW_W * v.mpp, hh = 0.5 * VIEW_H * v.mpp * PITCH_STRETCH;
    return { v.x - hw, v.z - hh, v.x + hw, v.z + hh };
}

static std::vector<Item> working_set(const Planet& P, const View& v) {
    std::vector<Item> items;
    const auto r = view_rect(v);
    auto cover = [&](double cell, int ring, auto fn) {
        const int i0 = static_cast<int>(std::floor(r[0] / cell)) - ring, i1 = static_cast<int>(std::floor(r[2] / cell)) + ring;
        const int j0 = std::max(0, static_cast<int>(std::floor(r[1] / cell)) - ring), j1 = std::min(static_cast<int>(P.depth_m() / cell - 1e-9), static_cast<int>(std::floor(r[3] / cell)) + ring);
        for (int j = j0; j <= j1; ++j)
            for (int i = i0; i <= i1; ++i) fn(i, j);
    };
    const int L = vt_level(v.mpp);
    for (int l = L; l <= std::min(L + 1, PAGE_LEVELS - 1); ++l) {
        const int n = P.pages_x(l);
        cover(page_size(l), l == L ? 1 : 0, [&](int i, int j) { items.push_back({ 0, l, ((i % n) + n) % n, j, 0 }); });
    }
    const int k = symbol_level(v.mpp);
    const int nk = P.chunks_x(k);
    cover(chunk_size(k), 0, [&](int i, int j) { items.push_back({ 1, k, ((i % nk) + nk) % nk, j, 0 }); });
    const int band = ribbon_band(VIEW_W * v.mpp);
    for (int what = 0; what <= 2; ++what) {
        if (what > 0 && k > ROADS_MAX_LEVEL) continue;
        const int b = what > 0 ? std::min(band, ROADS_MAX_BAND) : band;
        const int n = static_cast<int>(P.width_m() / ribbon_tile_size(b) + 0.5);
        cover(ribbon_tile_size(b), 0, [&](int i, int j) { items.push_back({ 2, what, b, ((i % n) + n) % n, j }); });
    }
    std::sort(items.begin(), items.end());
    items.erase(std::unique(items.begin(), items.end(), [](const Item& a, const Item& b) { return !(a < b) && !(b < a); }), items.end());
    return items;
}

static std::array<double, 4> item_rect(const Item& it) {
    double s;
    if (it.kind == 0) s = page_size(it.a);
    else if (it.kind == 1) s = chunk_size(it.a);
    else s = ribbon_tile_size(it.b);
    const int i = it.kind == 2 ? it.c : it.b, j = it.kind == 2 ? it.d : it.c;
    return { i * s, j * s, (i + 1) * s, (j + 1) * s };
}

// the area the rectangles cover together, overlaps counted once
static double union_km2(const std::vector<std::array<double, 4>>& rects) {
    std::vector<double> xs, zs;
    for (const auto& r : rects) {
        xs.insert(xs.end(), { r[0], r[2] });
        zs.insert(zs.end(), { r[1], r[3] });
    }
    std::sort(xs.begin(), xs.end());
    std::sort(zs.begin(), zs.end());
    double m2 = 0.0;
    for (std::size_t i = 0; i + 1 < xs.size(); ++i)
        for (std::size_t j = 0; j + 1 < zs.size(); ++j) {
            const double cx = 0.5 * (xs[i] + xs[i + 1]), cz = 0.5 * (zs[j] + zs[j + 1]);
            for (const auto& r : rects)
                if (cx > r[0] && cx < r[2] && cz > r[1] && cz < r[3]) {
                    m2 += (xs[i + 1] - xs[i]) * (zs[j + 1] - zs[j]);
                    break;
                }
        }
    return m2 * 1e-6;
}

struct Content {
    std::vector<std::uint8_t> bytes;
};

// Generates an item; returns its content so a regeneration can be compared byte for byte.
static Content generate(Planet& P, const Item& it, double& ms, std::size_t& bytes) {
    const auto t0 = Clock::now();
    Content c;
    auto put = [&](const void* p, std::size_t n) {
        const auto* b = static_cast<const std::uint8_t*>(p);
        c.bytes.insert(c.bytes.end(), b, b + n);
    };
    if (it.kind == 0) {
        auto pg = P.page(it.a, it.b, it.c);
        put(pg->hw.data(), pg->hw.size() * 4);
        put(pg->a.data(), pg->a.size());
        put(pg->b.data(), pg->b.size());
        put(pg->c.data(), pg->c.size());
        bytes = static_cast<std::size_t>(PAGE_TEXELS) * 20; // VT layer: RG32F height + water, three RGBA8
    } else if (it.kind == 1) {
        int n = 0;
        auto bufs = P.build_chunk(it.a, it.b, it.c, &n);
        bytes = 0;
        for (const auto& b : bufs) {
            put(b.data(), b.size() * 4);
            bytes += b.size() * 4;
        }
    } else {
        Ribbon rb = P.ribbon_tile(it.a, it.b, it.c, it.d);
        put(rb.pos.data(), rb.pos.size() * 4);
        put(rb.data.data(), rb.data.size() * 4);
        bytes = (rb.pos.size() + rb.side.size() + rb.data.size()) * 4 + rb.idx.size() * 4;
    }
    ms = ms_since(t0);
    return c;
}

// The page layers as the GPU filters them at one level: bilinear between texel centres.
static std::array<float, 8> page_sample(Planet& P, int level, double x, double z) {
    const double t = texel_size(level), s = page_size(level);
    const int px = static_cast<int>(std::floor(x / s)), pz = static_cast<int>(std::floor(z / s));
    const std::shared_ptr<const PageData> pg = P.page(level, px, pz);
    const double u = (x - px * s) / t + PAGE_GUTTER - 0.5, v = (z - pz * s) / t + PAGE_GUTTER - 0.5; // page texel PAGE_GUTTER is centred half a texel in
    const int i = static_cast<int>(std::floor(u)), j = static_cast<int>(std::floor(v));
    const float fu = static_cast<float>(u - i), fv = static_cast<float>(v - j);
    std::array<float, 8> r{};
    for (int c = 0; c < 8; ++c) {
        const std::vector<std::uint8_t>& L = c < 4 ? pg->a : pg->b;
        auto at = [&](int a, int b) { return L[static_cast<std::size_t>((b * PAGE_SIDE + a) * 4 + c % 4)] / 255.f; };
        r[static_cast<std::size_t>(c)] = (at(i, j) * (1 - fu) + at(i + 1, j) * fu) * (1 - fv) + (at(i, j + 1) * (1 - fu) + at(i + 1, j + 1) * fu) * fv;
    }
    return r;
}

// Zoom consistency of the pages: the mean of each land-use layer over a box around each place, as
// every level draws it. A coarse level that agrees with the fine ones keeps an area's colour as the
// view zooms.
static void consistency(Planet& P, const std::string& names, double box) {
    std::stringstream ss(names);
    std::string name;
    static const char* LAYERS[] = { "cultivated", "forest", "urban", "pasture", "rock" };
    while (std::getline(ss, name, ',')) {
        const std::uint32_t l = P.find_location(name);
        if (l >= P.location_count()) {
            std::fprintf(stderr, "no location %s\n", name.c_str());
            continue;
        }
        const LocationGeo& g = P.location(l);
        std::printf("\n%s, %.0f km box   level:", name.c_str(), box / 1000.0);
        for (int L = 0; L < PAGE_LEVELS; ++L) std::printf(" %6d", L);
        std::printf("\n");
        constexpr int N = 192;
        std::array<std::array<double, 5>, PAGE_LEVELS> mean{};
        for (int L = 0; L < PAGE_LEVELS; ++L)
            for (int j = 0; j < N; ++j)
                for (int i = 0; i < N; ++i) {
                    const auto s = page_sample(P, L, g.seat_x + ((i + 0.5) / N - 0.5) * box, g.seat_z + ((j + 0.5) / N - 0.5) * box);
                    for (int c = 0; c < 4; ++c) mean[static_cast<std::size_t>(L)][static_cast<std::size_t>(c)] += s[static_cast<std::size_t>(c)] / (N * N);
                    mean[static_cast<std::size_t>(L)][4] += s[7] / (N * N);
                }
        for (int c = 0; c < 5; ++c) {
            std::printf("  %-26s", LAYERS[c]);
            for (int L = 0; L < PAGE_LEVELS; ++L) std::printf(" %6.3f", mean[static_cast<std::size_t>(L)][static_cast<std::size_t>(c)]);
            std::printf("\n");
        }
        // how far each level strays from the level finer than it, averaged over one of its own texels:
        // what changes on screen as the view zooms across the level
        for (const int c : { 0, 1 }) {
            std::printf("  %-26s       ", (std::string(LAYERS[c]) + " off the finer level").c_str());
            for (int L = 1; L < PAGE_LEVELS; ++L) {
                constexpr int M = 48, K = 4;
                const double t = texel_size(L);
                double off = 0.0;
                for (int j = 0; j < M; ++j)
                    for (int i = 0; i < M; ++i) {
                        const double x = g.seat_x + ((i + 0.5) / M - 0.5) * box, z = g.seat_z + ((j + 0.5) / M - 0.5) * box;
                        double fine = 0.0;
                        for (int b = 0; b < K; ++b)
                            for (int a = 0; a < K; ++a)
                                fine += page_sample(P, L - 1, x + ((a + 0.5) / K - 0.5) * t, z + ((b + 0.5) / K - 0.5) * t)[static_cast<std::size_t>(c)] / (K * K);
                        off += std::fabs(page_sample(P, L, x, z)[static_cast<std::size_t>(c)] - fine) / (M * M);
                    }
                std::printf(" %6.3f", off);
            }
            std::printf("\n");
        }
        // the slope each level's land use sees: central differences between its texels
        std::string relief = "?";
        for (const auto& [k, v] : P.inspect(g.seat_x, g.seat_z))
            if (k == "relief below the map") relief = v;
        std::printf("  %-26s", ("rms slope, relief " + relief).c_str());
        for (int L = 0; L < PAGE_LEVELS; ++L) {
            const double t = texel_size(L), s = page_size(L);
            double sum = 0.0;
            int n = 0;
            for (int pz = static_cast<int>(std::floor((g.seat_z - box / 2) / s)); pz <= static_cast<int>(std::floor((g.seat_z + box / 2) / s)); ++pz)
                for (int px = static_cast<int>(std::floor((g.seat_x - box / 2) / s)); px <= static_cast<int>(std::floor((g.seat_x + box / 2) / s)); ++px) {
                    const std::shared_ptr<const PageData> pg = P.page(L, px, pz);
                    for (int j = PAGE_GUTTER; j < PAGE_GUTTER + PAGE_DATA; ++j)
                        for (int i = PAGE_GUTTER; i < PAGE_GUTTER + PAGE_DATA; ++i) {
                            const double x = px * s + (i - PAGE_GUTTER + 0.5) * t, z = pz * s + (j - PAGE_GUTTER + 0.5) * t;
                            if (std::fabs(x - g.seat_x) > box / 2 || std::fabs(z - g.seat_z) > box / 2) continue;
                            auto h = [&](int a, int b) { return pg->hw[static_cast<std::size_t>((b * PAGE_SIDE + a) * 2)]; };
                            const double gx = (h(i + 1, j) - h(i - 1, j)) / (2 * t), gz = (h(i, j + 1) - h(i, j - 1)) / (2 * t);
                            sum += gx * gx + gz * gz;
                            ++n;
                        }
                }
            std::printf(" %6.3f", n ? std::sqrt(sum / n) : 0.0);
        }
        std::printf("\n");
    }
}

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "planet_lab <input_dir> <out_dir> [path=NAME@MPP,...] [era=E] [change=FACTOR] [consistency=NAME,... box=M]\n");
        return 2;
    }
    const std::string in = argv[1];
    std::map<std::string, std::string> kv;
    for (int i = 3; i < argc; ++i) {
        std::string a = argv[i];
        const auto eq = a.find('=');
        if (eq != std::string::npos) kv[a.substr(0, eq)] = a.substr(eq + 1);
    }
    int W = 0, H = 0;
    {
        std::ifstream meta(in + "/planet_meta.txt");
        meta >> W >> H;
    }
    const std::string rgb = read_file(in + "/provinces.rgb"), hgt = read_file(in + "/height.rgb");
    Planet P;
    std::string err;
    if (!P.load(reinterpret_cast<const std::uint8_t*>(rgb.data()), W, H, read_file(in + "/provinces_locations.txt"), read_file(in + "/provinces_straits.txt"),
            reinterpret_cast<const std::uint8_t*>(hgt.data()), W, H, 12000.f, 2.f, read_file(in + "/locations.csv"), &err)) {
        std::fprintf(stderr, "load failed: %s\n", err.c_str());
        return 1;
    }
    const auto& T = P.load_timings();
    std::printf("load %.0f ms (geography %.0f, height %.0f, coast %.0f, climate %.0f, drainage %.0f, places %.0f)\n", T.total, T.geography, T.height, T.coast, T.climate,
        T.drainage, T.places);
    std::printf("map %d x %d px = %.0f x %.0f km; macro layer %.1f MB; %zu river nodes, %zu trunk edges, %u locations\n", W, H, P.width_m() / 1000.0, P.depth_m() / 1000.0,
        P.macro_bytes() / 1048576.0, P.river_node_count(), P.trunk_edge_count(), P.location_count());
    if (kv.count("era")) P.set_era(std::stof(kv["era"]));
    if (kv.count("consistency")) {
        consistency(P, kv["consistency"], kv.count("box") ? std::stod(kv["box"]) : 16000.0);
        return 0;
    }

    // a journey: the whole world, down to a province, across the world to another, and back
    std::string path = kv.count("path") ? kv["path"] : "world@20000,Innsbruck@2500,Innsbruck@400,Innsbruck@100,Kūnmíng@400,Kūnmíng@100,Innsbruck@400,Innsbruck@100";
    std::vector<View> views;
    {
        std::stringstream ss(path);
        std::string tok;
        while (std::getline(ss, tok, ',')) {
            const auto at = tok.find('@');
            const std::string name = tok.substr(0, at);
            const double mpp = std::atof(tok.c_str() + at + 1);
            if (name == "world") {
                views.push_back({ name, P.width_m() * 0.5, P.depth_m() * 0.5, mpp });
                continue;
            }
            const std::uint32_t l = P.find_location(name);
            if (l >= P.location_count()) {
                std::fprintf(stderr, "no location %s\n", name.c_str());
                return 1;
            }
            const LocationGeo& g = P.location(l);
            views.push_back({ name, g.seat_x, g.seat_z, mpp });
        }
    }

    std::map<Item, Content> resident; // what the renderer would hold after each view
    std::printf("\n%-14s %5s %3s %3s | %6s %8s | %6s %8s | %6s %8s | %8s %7s\n", "view", "mpp", "L", "k", "pages", "ms", "chunks", "ms", "ribbon", "ms", "inst MB",
        "page$");
    for (const View& v : views) {
        const auto set = working_set(P, v);
        double ms[3] = {}, made[3] = {};
        std::size_t inst_bytes = 0;
        std::map<Item, Content> next;
        for (const Item& it : set) {
            auto old = resident.find(it);
            if (old != resident.end()) {
                next.emplace(it, std::move(old->second));
                continue;
            }
            double t;
            std::size_t b;
            next.emplace(it, generate(P, it, t, b));
            ms[it.kind] += t;
            made[it.kind] += 1;
        }
        for (const auto& [it, c] : next)
            if (it.kind == 1) inst_bytes += c.bytes.size();
        resident.swap(next);
        std::printf("%-14s %5.1f %3d %3d | %6.0f %8.1f | %6.0f %8.1f | %6.0f %8.1f | %8.1f %7zu\n", v.name.c_str(), v.mpp, vt_level(v.mpp), symbol_level(v.mpp), made[0], ms[0],
            made[1], ms[1], made[2], ms[2], inst_bytes / 1048576.0, P.page_cache_count());
        std::fflush(stdout);
    }
    auto& S = P.stats();
    std::printf("\ntotals: pages %llu (%.1f ms avg), chunks %llu (%.1f ms avg), ribbon tiles %llu (%.1f ms avg)\n",
        static_cast<unsigned long long>(S.pages_generated.load()), S.page_ms_x1000.load() / 1000.0 / std::max<std::uint64_t>(1, S.pages_generated.load()),
        static_cast<unsigned long long>(S.chunks_built.load()), S.chunk_ms_x1000.load() / 1000.0 / std::max<std::uint64_t>(1, S.chunks_built.load()),
        static_cast<unsigned long long>(S.ribbons_built.load()), S.ribbon_ms_x1000.load() / 1000.0 / std::max<std::uint64_t>(1, S.ribbons_built.load()));
    std::printf("routes refined %llu (%.1f ms avg, %llu reused), river curves %llu\n", static_cast<unsigned long long>(S.routes_refined.load()),
        S.route_ms_x1000.load() / 1000.0 / std::max<std::uint64_t>(1, S.routes_refined.load()), static_cast<unsigned long long>(S.route_hits.load()),
        static_cast<unsigned long long>(S.river_polylines.load()));

    if (kv.count("change")) {
        // a localized change: the people of the last view's location are scaled; regenerate what it reaches
        const float factor = std::stof(kv["change"]);
        const View& v = views.back();
        const std::uint32_t l = v.name == "world" ? P.location_at(v.x, v.z) : P.find_location(v.name);
        WorldState::Location s = P.state(l);
        s.population *= factor;
        const auto t_set = Clock::now();
        const Planet::StateReach reach = P.set_state(l, s);
        const double set_ms = ms_since(t_set);
        std::vector<std::array<double, 4>> all = reach.land;
        all.insert(all.end(), reach.roads.begin(), reach.roads.end());
        // work on an item whose regenerated bytes come out identical was unnecessary
        std::size_t dirty = 0, changed = 0;
        double ms = 0.0, waste = 0.0;
        std::map<Item, Content> after;
        for (auto& [it, c] : resident) {
            // as PlanetPages, ObjectChunks and PlanetRibbons widen their items
            auto r = item_rect(it);
            const double m = it.kind == 0 ? P.page_reach(it.a) : it.kind == 1 ? P.chunk_reach(it.a) : 0.5 * (r[2] - r[0]) + P.ribbon_reach();
            r = { r[0] - m, r[1] - m, r[2] + m, r[3] + m };
            bool hit = false;
            for (const auto& rect : it.kind == 0 ? reach.land : all)  // pages draw no roads
                for (int k = -1; k <= 1 && !hit; ++k) {
                    const double ox = k * P.width_m();
                    hit = rect[0] + ox < r[2] && rect[2] + ox > r[0] && rect[1] < r[3] && rect[3] > r[1];
                }
            if (!hit) continue;
            ++dirty;
            double t;
            std::size_t b;
            Content fresh = generate(P, it, t, b);
            ms += t;
            if (fresh.bytes != c.bytes) ++changed;
            else waste += t;
            after.emplace(it, std::move(fresh));
        }
        // a pipeline without dependency rects or a separate ground cache regenerates the whole working set
        P.invalidate({ { -1e30, -1e30, 1e30, 1e30 } }, true);
        std::size_t changed_all = 0, mismatched = 0;
        double ms_all = 0.0, waste_all = 0.0;
        for (const auto& [it, c] : resident) {
            double t;
            std::size_t b;
            Content fresh = generate(P, it, t, b);
            ms_all += t;
            if (fresh.bytes != c.bytes) ++changed_all;
            else waste_all += t;
            const auto done = after.find(it);
            if ((done != after.end() ? done->second.bytes : c.bytes) != fresh.bytes) ++mismatched;
        }
        std::printf("\nchange: %s population x%g covers %.0f km2 in %zu rectangles, and neighbours whose roads change class %.0f km2 more (found in %.1f ms)\n", P.location(l).name.c_str(),
            factor, union_km2(reach.land), reach.land.size(), union_km2(all) - union_km2(reach.land), set_ms);
        std::printf("  localized: regenerated %zu of %zu items in %.0f ms, %zu changed; %.0f ms on unchanged items\n", dirty, resident.size(), ms, changed, waste);
        std::printf("  whole set: regenerated %zu items in %.0f ms, %zu changed; %.0f ms on unchanged items\n", resident.size(), ms_all, changed_all, waste_all);
        std::printf("  work saved %.1f%%, unnecessary work saved %.1f%%; %zu items differ between the two results\n", 100.0 * (1.0 - ms / std::max(ms_all, 1e-9)),
            100.0 * (1.0 - waste / std::max(waste_all, 1e-9)), mismatched);
    }
    return 0;
}
