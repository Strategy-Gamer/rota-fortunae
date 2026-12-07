// Runs the planet backend without Godot over camera paths on the real map, and reports generation
// work, cache behaviour, memory and the cost of a localized change. Built and driven by lab.py:
//     py tools/physical_lab/lab.py planet <out_dir> [path=NAME@MPP,...] [change=1]
#include "physical/planet/planet.h"
#include "physical/meshgen.h"

#include <algorithm>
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
constexpr double SYMBOL_BASE_MPP = 1.5, MAX_OBJECT_MPP = 600.0;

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
    if (v.mpp <= MAX_OBJECT_MPP) {
        const int k = symbol_level(v.mpp);
        const int n = P.chunks_x(k);
        cover(chunk_size(k), 0, [&](int i, int j) { items.push_back({ 1, k, ((i % n) + n) % n, j, 0 }); });
    }
    const int band = ribbon_band(VIEW_W * v.mpp);
    const int k = symbol_level(v.mpp);
    for (int what = 0; what <= 4; ++what) {
        if ((what == 1 || what == 2) && band > 2) continue;
        if (what == 3 && k > 1) continue;
        if (what == 4 && k > 3) continue;
        const int b = what >= 3 ? 0 : band;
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

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "planet_lab <input_dir> <out_dir> [path=NAME@MPP,...] [change=1]\n");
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

    // a journey: the whole world, down to a valley town, across the world to another, and back
    std::string path = kv.count("path") ? kv["path"]
                                        : "world@20000,Tirol@600,Tirol@120,Tirol@24,Tirol@6,Tirol@1.5,Tirol@0.5,Yunnan@120,Yunnan@6,Yunnan@1.5,Tirol@6,Tirol@1.5";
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
    std::printf("\n%-14s %5s %3s %3s | %6s %8s | %6s %8s | %6s %8s | %8s %7s %7s\n", "view", "mpp", "L", "k", "pages", "ms", "chunks", "ms", "ribbon", "ms", "inst MB",
        "page$", "town$");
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
        std::printf("%-14s %5.1f %3d %3d | %6.0f %8.1f | %6.0f %8.1f | %6.0f %8.1f | %8.1f %7zu %7zu\n", v.name.c_str(), v.mpp, vt_level(v.mpp), symbol_level(v.mpp), made[0], ms[0],
            made[1], ms[1], made[2], ms[2], inst_bytes / 1048576.0, P.page_cache_count(), P.layout_cache_count());
        std::fflush(stdout);
    }
    auto& S = P.stats();
    std::printf("\ntotals: pages %llu (%.1f ms avg), chunks %llu (%.1f ms avg), ribbon tiles %llu (%.1f ms avg)\n",
        static_cast<unsigned long long>(S.pages_generated.load()), S.page_ms_x1000.load() / 1000.0 / std::max<std::uint64_t>(1, S.pages_generated.load()),
        static_cast<unsigned long long>(S.chunks_built.load()), S.chunk_ms_x1000.load() / 1000.0 / std::max<std::uint64_t>(1, S.chunks_built.load()),
        static_cast<unsigned long long>(S.ribbons_built.load()), S.ribbon_ms_x1000.load() / 1000.0 / std::max<std::uint64_t>(1, S.ribbons_built.load()));
    std::printf("towns laid out %llu (%.1f ms avg, %llu reused), routes refined %llu (%.1f ms avg, %llu reused), river curves %llu\n",
        static_cast<unsigned long long>(S.layouts_grown.load()), S.layout_ms_x1000.load() / 1000.0 / std::max<std::uint64_t>(1, S.layouts_grown.load()),
        static_cast<unsigned long long>(S.layout_hits.load()), static_cast<unsigned long long>(S.routes_refined.load()),
        S.route_ms_x1000.load() / 1000.0 / std::max<std::uint64_t>(1, S.routes_refined.load()), static_cast<unsigned long long>(S.route_hits.load()),
        static_cast<unsigned long long>(S.river_polylines.load()));

    if (kv.count("change")) {
        // a localized change: the location under the last view gains people; regenerate what its rect dirties
        const View& v = views.back();
        const std::uint32_t l = P.location_at(v.x, v.z);
        WorldState::Location s = P.state(l);
        s.population *= 1.3f;
        const auto rect = P.set_state(l, s);
        std::size_t dirty = 0, changed = 0;
        double ms = 0.0, ms_all = 0.0;
        for (auto& [it, c] : resident) {
            const auto r = item_rect(it);
            bool hit = false;
            for (int k = -1; k <= 1 && !hit; ++k) {
                const double ox = k * P.width_m();
                hit = rect[0] + ox < r[2] && rect[2] + ox > r[0] && rect[1] < r[3] && rect[3] > r[1];
            }
            double t;
            std::size_t b;
            if (!hit) {
                continue;
            }
            ++dirty;
            Content fresh = generate(P, it, t, b);
            ms += t;
            if (fresh.bytes != c.bytes) ++changed;
        }
        // the cost of regenerating the whole working set, which a pipeline without dependency rects pays
        Planet& Q = P;
        Q.invalidate({ -1e30, -1e30, 1e30, 1e30 });
        for (const auto& [it, c] : resident) {
            double t;
            std::size_t b;
            generate(Q, it, t, b);
            ms_all += t;
        }
        std::printf("\nchange: %s population x1.3 dirties %.0f x %.0f km\n", P.location(l).name.c_str(), (rect[2] - rect[0]) / 1000.0, (rect[3] - rect[1]) / 1000.0);
        std::printf("  regenerated %zu of %zu resident items (%.1f%%) in %.0f ms; %zu of them changed; whole set %.0f ms; work saved %.1f%%\n", dirty, resident.size(),
            100.0 * dirty / std::max<std::size_t>(1, resident.size()), ms, changed, ms_all, 100.0 * (1.0 - ms / std::max(ms_all, 1e-9)));
    }
    return 0;
}
