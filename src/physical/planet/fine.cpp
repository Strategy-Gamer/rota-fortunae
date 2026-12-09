#include "planet.h"

#include "../core/hash.h"
#include "../core/noise.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

namespace rota::physical::planet {

using noise::fast_floor;
using noise::lerp;
using noise::saturate;
using noise::smoothstep;

namespace {

using Clock = std::chrono::steady_clock;
double ms_since(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

constexpr float PI = 3.14159265f;
constexpr double DETAIL_TOP = 4096.0;   // longest wavelength of relief finer than the map
constexpr int DETAIL_OCTAVES = 8;
constexpr double COAST_TOP = 8192.0;
constexpr int COAST_OCTAVES = 9;
constexpr float RIVER_STEP = 40.f;      // metres between river curve samples
constexpr float CATCHMENT = 1.4f;       // how far a settlement's fields reach, in multiples of its built-up and farmland radii
constexpr double CLASS_WANDER = 2500.0;  // metres a vegetation or terrain class border strays from the map's
constexpr double PLACE_WINDOW = 6000.0;  // settlements this far past a page's edge still shape its ground
constexpr double PLACE_CELL = 4096.0;    // the grid a page finds the settlements near each texel in
constexpr float ACCESS_REACH = 4000.f;   // further than an hour from a settlement, crop_pair no longer tells how far
constexpr int POINT_LEVELS = 6;           // pages finer than this take a texel's land use at its centre; coarser ones across it
constexpr int VILLAGE_LEVELS = 8;         // pages finer than this place every village; coarser ones expect them
constexpr int COARSE_SAMPLES = 6;         // samples a coarse texel averages its seats, villages and slopes over
constexpr float VILLAGE_BUILT = 1.919f;   // a village's built-up area per radius squared (its smoothstep edge integrated)
constexpr float OCTAVE_SLOPE = 1.9e-4f;   // rms slope one octave of relief detail adds per metre of relief (measured with the planet lab)
constexpr float MISSING_SLOPE[3] = { 0.6039f, 1.1774f, 1.8930f }; // Rayleigh quantiles at 1/6, 1/2 and 5/6
constexpr float OCTAVE_SD = 0.305f;       // standard deviation of one octave of gradient noise
// where fields and woods lie: the map's landform, with weights on the relief drawn below it and on
// the rivers, and how loosely they follow it all (the land noise draws the edge within that)
constexpr float LANDFORM_SD = 0.9f;       // landform's spread once filtered between map pixels (measured)
constexpr float FORM_RELIEF = 0.25f;
constexpr int FORM_OCTAVES = 4;
constexpr float FORM_RIVER = 1.5f;
constexpr float FORM_EDGE = 0.1f;
constexpr float SHIFT_SHARE = 0.3f;       // the fields share a location's form shifts are solved at
constexpr float CLAIMED = 0.25f;          // the share of the ground fields and pasture need before woods keep wholly to the high ground
const float FORM_SPREAD = std::sqrt(LANDFORM_SD * LANDFORM_SD + FORM_RELIEF * FORM_RELIEF + FORM_EDGE * FORM_EDGE);

// Gradient noise on a lattice of the given spacing that wraps east-west with the world, sampled in
// double precision so it stays exact on the far side of the planet.
float lattice(double x, double z, double lambda, double world_w, std::uint32_t seed, double ox, double oz) {
    const double u = x / lambda + ox, v = z / lambda + oz;
    const double fu = fast_floor(u), fv = fast_floor(v);
    const auto period = static_cast<std::int64_t>(world_w / lambda + 0.5);
    std::int64_t iu = static_cast<std::int64_t>(fu);
    if (iu < 0 || iu >= period) {
        iu %= period;
        if (iu < 0) iu += period;
    }
    const int ix = static_cast<int>(iu);
    const int ix1 = iu + 1 == period ? 0 : static_cast<int>(iu + 1);
    const int iy = static_cast<int>(fv);
    return noise::gradient_cell(ix, iy, ix1, iy + 1, static_cast<float>(u - fu), static_cast<float>(v - fv), seed);
}

float catmull(float p0, float p1, float p2, float p3, float t) {
    const float t2 = t * t, t3 = t2 * t;
    return 0.5f * (2.f * p1 + (p2 - p0) * t + (2.f * p0 - 5.f * p1 + 4.f * p2 - p3) * t2 + (3.f * p1 - p0 - 3.f * p2 + p3) * t3);
}

std::uint8_t q8(float v) { return static_cast<std::uint8_t>(std::clamp(v, 0.f, 1.f) * 255.f + 0.5f); }

// One octave of the relief finer than the map, of DETAIL_TOP halved k times.
float detail_octave(double x, double z, int k, double world_w) {
    return lattice(x, z, DETAIL_TOP / static_cast<double>(1 << k), world_w, SALT_TERRAIN + 10U + static_cast<std::uint32_t>(k), 0.37 * k + 0.11, 0.61 * k + 0.23);
}

float normal_cdf(float x) { return 0.5f * std::erfc(-x * 0.70710678f); }

// A share of the ground moved onto where `at` is lowest, given at's spread and how loosely it follows it;
// `follow` below 1 trades following `at` for following the land noise alone.
float settle(float share, float at, float edge, float follow = 1.f) {
    if (share < 1e-3f) return 0.f;
    if (share > 1.f - 1e-3f) return 1.f;
    const float loose = std::sqrt(edge * edge + (1.f - follow * follow) * (FORM_SPREAD * FORM_SPREAD - edge * edge));
    return normal_cdf((normal_quantile(share) * FORM_SPREAD - follow * at) / loose);
}

} // namespace

// Acklam's rational approximation of the inverse of normal_cdf.
float normal_quantile(float p) {
    static constexpr double A[6] = { -39.69683028665376, 220.9460984245205, -275.9285104469687, 138.3577518672690, -30.66479806614716, 2.506628277459239 };
    static constexpr double B[5] = { -54.47609879822406, 161.5858368580409, -155.6989798598866, 66.80131188771972, -13.28068155288572 };
    static constexpr double C[6] = { -0.007784894002430293, -0.3223964580411365, -2.400758277161838, -2.549732539343734, 4.374664141464968, 2.938163982698783 };
    static constexpr double D[4] = { 0.007784695709041462, 0.3224671290700398, 2.445134137142996, 3.754408661907416 };
    const double q = std::min(p, 1.f - p);
    double x;
    if (q < 0.02425) {
        const double r = std::sqrt(-2.0 * std::log(q));
        x = (((((C[0] * r + C[1]) * r + C[2]) * r + C[3]) * r + C[4]) * r + C[5]) / ((((D[0] * r + D[1]) * r + D[2]) * r + D[3]) * r + 1.0);
    } else {
        const double u = q - 0.5, r = u * u;
        x = (((((A[0] * r + A[1]) * r + A[2]) * r + A[3]) * r + A[4]) * r + A[5]) * u / (((((B[0] * r + B[1]) * r + B[2]) * r + B[3]) * r + B[4]) * r + 1.0);
    }
    return static_cast<float>(p < 0.5f ? x : -x);
}

float Planet::macro_height(double x, double z) const {
    const double u = x / PIXEL_M - 0.5, v = z / PIXEL_M - 0.5;
    const double fu = fast_floor(u), fv = fast_floor(v);
    const int ix = static_cast<int>(fu), iy = static_cast<int>(fv);
    const float tx = static_cast<float>(u - fu), ty = static_cast<float>(v - fv);
    float rows[4];
    for (int j = 0; j < 4; ++j) {
        const int yy = std::clamp(iy - 1 + j, 0, H_ - 1);
        float c[4];
        for (int i = 0; i < 4; ++i) c[i] = dem_[pix(wrap_px(ix - 1 + i), yy)];
        rows[j] = catmull(c[0], c[1], c[2], c[3], tx);
    }
    return catmull(rows[0], rows[1], rows[2], rows[3], ty);
}

float Planet::landform(double x, double z) const {
    const double u = x / PIXEL_M - 0.5, v = z / PIXEL_M - 0.5;
    const double fu = fast_floor(u), fv = fast_floor(v);
    const int ix = static_cast<int>(fu), iy = static_cast<int>(fv);
    const float tx = static_cast<float>(u - fu), ty = static_cast<float>(v - fv);
    auto a = [&](int x0, int y0) { return static_cast<float>(landform_[pix(wrap_px(x0), std::clamp(y0, 0, H_ - 1))]); };
    return lerp(lerp(a(ix, iy), a(ix + 1, iy), tx), lerp(a(ix, iy + 1), a(ix + 1, iy + 1), tx), ty) / LANDFORM_SCALE;
}

float Planet::amplitude(double x, double z) const {
    const double u = x / PIXEL_M - 0.5, v = z / PIXEL_M - 0.5;
    const double fu = fast_floor(u), fv = fast_floor(v);
    const int ix = static_cast<int>(fu), iy = static_cast<int>(fv);
    const float tx = static_cast<float>(u - fu), ty = static_cast<float>(v - fv);
    auto a = [&](int x0, int y0) { return static_cast<float>(amp_[pix(wrap_px(x0), std::clamp(y0, 0, H_ - 1))]) * 8.f; };
    return lerp(lerp(a(ix, iy), a(ix + 1, iy), tx), lerp(a(ix, iy + 1), a(ix + 1, iy + 1), tx), ty);
}

float Planet::coast_distance(double x, double z, double min_wl, float wander) const {
    const double u = x / PIXEL_M - 0.5, v = z / PIXEL_M - 0.5;
    const double fu = fast_floor(u), fv = fast_floor(v);
    const int ix = static_cast<int>(fu), iy = static_cast<int>(fv);
    const float tx = static_cast<float>(u - fu), ty = static_cast<float>(v - fv);
    auto s = [&](int x0, int y0) { return static_cast<float>(sdf_[pix(wrap_px(x0), std::clamp(y0, 0, H_ - 1))]) / 16.f; };
    const float d = lerp(lerp(s(ix, iy), s(ix + 1, iy), tx), lerp(s(ix, iy + 1), s(ix + 1, iy + 1), tx), ty);
    if (std::fabs(d) > wander * 1.6f + 0.2f) return d * static_cast<float>(PIXEL_M);
    float sum = 0.f, amp = 1.f;
    double lambda = COAST_TOP;
    for (int k = 0; k < COAST_OCTAVES && lambda >= min_wl; ++k, lambda *= 0.5, amp *= 0.5f)
        sum += amp * lattice(x, z, lambda, width_m(), SALT_TERRAIN + 40U + static_cast<std::uint32_t>(k), 0.29 * k, 0.53 * k);
    return (d + wander * sum) * static_cast<float>(PIXEL_M);
}

float Planet::water_level_near(double x, double z) const {
    const int ix = wrap_px(static_cast<int>(fast_floor(x / PIXEL_M)));
    const int iz = std::clamp(static_cast<int>(fast_floor(z / PIXEL_M)), 0, H_ - 1);
    return water_levels_[wl_index_[pix(ix, iz)]];
}

float Planet::terrain_detail(double x, double z, float A, double min_wl, const Params& p) const {
    if (A < 0.5f) return 0.f;
    const float mtn = smoothstep(150.f, 600.f, A);
    const float power = 1.f + 2.f * p.ridge_sharpness;
    float fsum = 0.f, rsum = 0.f, weight = 1.f, amp = 1.f;
    double lambda = DETAIL_TOP;
    for (int k = 0; k < DETAIL_OCTAVES && lambda >= min_wl; ++k, lambda *= 0.5, amp *= 0.5f) {
        const float g = detail_octave(x, z, k, width_m());
        fsum += amp * g;
        if (mtn > 0.f) {
            float r = std::pow(std::max(1.f - std::fabs(g), 0.f), power);
            r *= weight;
            rsum += r * amp;
            weight = std::clamp(r * 1.5f, 0.f, 1.f);
        }
    }
    // normalised by the full band, so a coarse page is the fine one without its finest octaves
    constexpr float NORM = 1.9921875f;
    const float F = fsum / NORM, R = rsum / NORM;
    return A * p.detail * ((1.f - mtn) * F * 1.2f + mtn * (R * 2.4f - 0.8f));
}

std::shared_ptr<const Planet::RiverLine> Planet::river_line(int node) const {
    {
        std::lock_guard lock(river_mutex_);
        if (const auto* hit = river_lines_.get(static_cast<std::uint64_t>(node))) return *hit;
    }
    // a Catmull-Rom curve through the node, its main tributary and the nodes below, meandering
    // along its normal by noise of world position, so neighbouring segments meet smoothly
    const RiverNode& a = rivers_[static_cast<std::size_t>(node)];
    const double w = width_m();
    auto unwrap = [&](double x) { return x - a.x > w * 0.5 ? x - w : (a.x - x > w * 0.5 ? x + w : x); };
    double p1x = a.x, p1z = a.z, p2x, p2z, p0x, p0z, p3x, p3z;
    float l1 = a.level, l2, w1 = a.width, w2;
    if (a.down >= 0) {
        const RiverNode& b = rivers_[static_cast<std::size_t>(a.down)];
        p2x = unwrap(b.x);
        p2z = b.z;
        l2 = b.level;
        w2 = b.width;
        if (b.down >= 0) {
            p3x = unwrap(rivers_[static_cast<std::size_t>(b.down)].x);
            p3z = rivers_[static_cast<std::size_t>(b.down)].z;
        } else {
            p3x = unwrap(b.mouth_x);
            p3z = b.mouth_z;
        }
    } else {
        p2x = unwrap(a.mouth_x);
        p2z = a.mouth_z;
        l2 = a.mouth_level;
        w2 = a.width * 1.3f;
        p3x = p2x + (p2x - p1x);
        p3z = p2z + (p2z - p1z);
    }
    if (a.up >= 0) {
        p0x = unwrap(rivers_[static_cast<std::size_t>(a.up)].x);
        p0z = rivers_[static_cast<std::size_t>(a.up)].z;
    } else {
        p0x = p1x - (p2x - p1x);
        p0z = p1z - (p2z - p1z);
    }
    auto line = std::make_shared<RiverLine>();
    const float amp = std::min(0.12f * static_cast<float>(PIXEL_M), 10.f * a.width + 120.f);
    const auto rel = [&](double v, double o) { return static_cast<float>(v - o); };
    // one Catmull-Rom span from q1 to q2 (offsets from the node), skipping its first point when it
    // continues the previous span
    auto span = [&](float q0x, float q0z, float q1x, float q1z, float q2x, float q2z, float q3x, float q3z, float la, float lb, float wa, float wb, bool first) {
        const float len = std::hypot(q2x - q1x, q2z - q1z);
        const int n = std::max(2, static_cast<int>(std::ceil(len / RIVER_STEP)) + 1);
        for (int i = first ? 0 : 1; i < n; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(n - 1);
            const float cx = catmull(q0x, q1x, q2x, q3x, t), cz = catmull(q0z, q1z, q2z, q3z, t);
            const float e = 0.01f;
            const float tx = catmull(q0x, q1x, q2x, q3x, std::min(t + e, 1.f)) - catmull(q0x, q1x, q2x, q3x, std::max(t - e, 0.f));
            const float tz = catmull(q0z, q1z, q2z, q3z, std::min(t + e, 1.f)) - catmull(q0z, q1z, q2z, q3z, std::max(t - e, 0.f));
            const float tl = std::max(1e-4f, std::hypot(tx, tz));
            const double wx = p1x + cx, wz = p1z + cz;
            float m = 0.7f * lattice(wx, wz, 2048.0, w, SALT_WANDER, 0.0, 0.0) + 0.3f * lattice(wx, wz, 512.0, w, SALT_WANDER + 1, 0.0, 0.0);
            // the meander fades into each node, so tributaries and the next segment meet the curve exactly
            m *= amp * smoothstep(0.f, 0.15f, t) * smoothstep(0.f, 0.15f, 1.f - t);
            line->dx.push_back(cx - tz / tl * m);
            line->dz.push_back(cz + tx / tl * m);
            line->level.push_back(lerp(la, lb, t));
            line->width.push_back(lerp(wa, wb, t));
        }
    };
    const float q0x = rel(p0x, p1x), q0z = rel(p0z, p1z), q2x = rel(p2x, p1x), q2z = rel(p2z, p1z), q3x = rel(p3x, p1x), q3z = rel(p3z, p1z);
    if (a.split >= 0) {
        // a distributary's line starts at the river it leaves
        const RiverNode& s = rivers_[static_cast<std::size_t>(a.split)];
        const float sx = rel(unwrap(s.x), p1x), sz = rel(s.z, p1z);
        float bx = 2.f * sx, bz = 2.f * sz; // before the split: the leaving river's own upstream, or straight on
        if (s.up >= 0) {
            bx = rel(unwrap(rivers_[static_cast<std::size_t>(s.up)].x), p1x);
            bz = rel(rivers_[static_cast<std::size_t>(s.up)].z, p1z);
        }
        span(bx, bz, sx, sz, 0.f, 0.f, q2x, q2z, s.level, l1, w1, w1, true);
    }
    span(q0x, q0z, 0.f, 0.f, q2x, q2z, q3x, q3z, l1, l2, w1, w2, a.split < 0);
    const auto [xa, xb] = std::minmax_element(line->dx.begin(), line->dx.end());
    const auto [za, zb] = std::minmax_element(line->dz.begin(), line->dz.end());
    line->x0 = *xa;
    line->x1 = *xb;
    line->z0 = *za;
    line->z1 = *zb;
    stats_.river_polylines.fetch_add(1);
    std::lock_guard lock(river_mutex_);
    river_lines_.put(static_cast<std::uint64_t>(node), line, river_cache_capacity);
    return line;
}

Planet::RiverHit Planet::river_near(double x, double z, double min_wl, const Params& p) const {
    RiverHit best;
    const int cx = static_cast<int>(fast_floor(x / PIXEL_M)), cz = static_cast<int>(fast_floor(z / PIXEL_M));
    const double w = width_m();
    for (int dz = -2; dz <= 2; ++dz) {
        const int yy = cz + dz;
        if (yy < 0 || yy >= H_) continue;
        for (int dx = -2; dx <= 2; ++dx) {
            const int node = river_node(pix(wrap_px(cx + dx), yy));
            if (node < 0) continue;
            const RiverNode& nd = rivers_[static_cast<std::size_t>(node)];
            const float valley = p.valley_width * nd.reach;
            if (valley < min_wl * 0.25 && nd.width < min_wl * 0.25) continue;
            const auto line = river_line(node);
            double ox = x - nd.x;
            if (ox > w * 0.5) ox -= w;
            if (ox < -w * 0.5) ox += w;
            const float px = static_cast<float>(ox), pz = static_cast<float>(z - nd.z);
            // only a river within its valley's reach shapes the ground
            const float bx = std::max({ line->x0 - px, 0.f, px - line->x1 }), bz = std::max({ line->z0 - pz, 0.f, pz - line->z1 });
            if (bx * bx + bz * bz > std::max(valley, nd.width) * std::max(valley, nd.width)) continue;
            const std::size_t n = line->dx.size();
            const std::size_t stride = std::max<std::size_t>(1, static_cast<std::size_t>(min_wl / (2.0 * RIVER_STEP)));
            for (std::size_t i = 0; i + 1 < n; i += stride) {
                const std::size_t j = std::min(i + stride, n - 1);
                const float ax = line->dx[i], az = line->dz[i], bx = line->dx[j], bz = line->dz[j];
                const float ex = bx - ax, ez = bz - az;
                const float t = std::clamp(((px - ax) * ex + (pz - az) * ez) / std::max(ex * ex + ez * ez, 1e-6f), 0.f, 1.f);
                const float qx = px - ax - ex * t, qz = pz - az - ez * t;
                if (qx * qx + qz * qz > best.dist * best.dist * 1.001f) continue; // clearly farther, without the slow hypot
                const float d = std::hypot(qx, qz);
                if (d < best.dist) {
                    best.dist = d;
                    best.level = lerp(line->level[i], line->level[j], t);
                    best.width = lerp(line->width[i], line->width[j], t);
                    best.valley = valley;
                    best.km2 = nd.km2;
                }
            }
        }
    }
    return best;
}

void Planet::ground(double x, double z, double min_wl, const Params& p, float& h, float& wl, RiverHit* river) const {
    x = wrap_x(x);
    z = std::clamp(z, 0.0, depth_m());
    const float m = macro_height(x, z);
    const float c = coast_distance(x, z, min_wl, p.coast_wander);
    const float wl0 = water_level_near(x, z);
    // within a sample's spacing (pages pass twice it as min_wl) of the coast line the depth runs straight
    // through zero, so a shore drawn between samples follows the line rather than stepping from one to the next
    const float shore = static_cast<float>(0.5 * min_wl);
    if (c <= 0.f) {
        const float d = -c;
        const float shelf = wl0 - 0.6f - d * 0.012f;
        h = lerp(shelf, std::min(shelf, std::min(m, wl0 - 2.f)), smoothstep(0.f, 4000.f, d));
        if (d < shore) h = wl0 - (wl0 - h) * d / shore;
        wl = wl0;
        if (river) *river = RiverHit{};
        return;
    }
    const float A = amplitude(x, z);
    const float hl = m + terrain_detail(x, z, A, min_wl, p);
    const float ramp = 1500.f / (1.f + A / 150.f);
    // a shore stands above its water, but only near it: wl0 is the nearest water's level out to
    // several pixels, and inland ground may lie below a high lake there
    const float rim = 1.f - smoothstep(ramp, 3.f * ramp, c);
    const float land = hl + std::max(0.f, wl0 + 0.6f - hl) * rim;
    h = lerp(wl0 + 0.4f + std::min(c, 3000.f) * 0.002f, land, smoothstep(0.f, ramp, c));
    wl = std::min(wl0, h - 0.05f);
    if (c < shore) {
        h = wl0 + std::max(h - wl0, 0.4f) * c / shore;
        wl = wl0;
    }
    const RiverHit r = river_near(x, z, min_wl, p);
    if (river) *river = r;
    if (r.dist < r.valley) {
        const float half = r.width * 0.5f;
        const float floor = r.level + 0.4f + std::max(0.f, r.dist - half) * 0.012f;
        h = lerp(floor, h, smoothstep(half, r.valley, r.dist));
        wl = std::min(wl, h - 0.05f); // a valley cut below a nearby lake's level stays dry
        if (r.dist < half + static_cast<float>(min_wl) * 0.25f) {
            const float k = std::min(r.dist / std::max(half, 1.f), 1.f);
            h = std::min(h, r.level - p.carve_depth * std::max(0.25f, 1.f - k * k));
            wl = r.level;
        }
    }
}

float Planet::height_at(double x, double z) const {
    float h, wl;
    const Params p = params();
    ground(x, z, 24.0, p, h, wl, nullptr);
    return h;
}

std::uint32_t Planet::location_at(double x, double z) const {
    // borders roughened below the map's resolution, so locations don't meet along pixel edges
    const double ux = x / PIXEL_M + 0.3 * lattice(x, z, PIXEL_M, width_m(), SALT_TERRAIN + 70, 0.0, 0.0) + 0.12 * lattice(x, z, PIXEL_M / 4.0, width_m(), SALT_TERRAIN + 71, 0.0, 0.0);
    const double uz = z / PIXEL_M + 0.3 * lattice(x, z, PIXEL_M, width_m(), SALT_TERRAIN + 72, 0.0, 0.0) + 0.12 * lattice(x, z, PIXEL_M / 4.0, width_m(), SALT_TERRAIN + 73, 0.0, 0.0);
    const int ix = wrap_px(static_cast<int>(fast_floor(ux)));
    const int iz = std::clamp(static_cast<int>(fast_floor(uz)), 0, H_ - 1);
    return geo_.pixel_location[pix(ix, iz)];
}

float Planet::farm_classes(const LocationGeo& g) {
    static constexpr float VEG_FARM[VEG_COUNT] = { 0.f, 0.05f, 0.35f, 1.f, 1.f, 0.75f, 0.75f, 0.45f };
    static constexpr float TOPO_FARM[6] = { 1.f, 0.15f, 1.f, 0.85f, 0.6f, 0.4f };
    return VEG_FARM[g.vegetation] * TOPO_FARM[g.topography];
}

float Planet::forest_classes(const LocationGeo& g) {
    static constexpr float VEG_FOREST[VEG_COUNT] = { 0.f, 0.02f, 0.25f, 0.08f, 0.65f, 0.95f, 1.2f, 1.25f };
    static constexpr float SAVANNA = 0.4f; // tropical grassland keeps scattered trees; temperate grassland is open
    return g.vegetation == VEG_GRASSLAND && g.climate == CL_TROPICAL ? SAVANNA : VEG_FOREST[g.vegetation];
}

float Planet::summer_warming(const LocationGeo& g) {
    static constexpr float WARMING[K_COUNT] = { 0.f, 1.f, 3.f, 10.f, 12.f, 9.f, 10.f, 7.f, 13.f, 22.f, 7.f };
    static constexpr float ARCTIC = 9.f; // added to polar summers far from the equator: Arctic tundra swings more than mountain tundra
    return WARMING[g.koppen] + (g.koppen == K_POLAR ? ARCTIC * smoothstep(45.f, 70.f, std::fabs(g.lat)) : 0.f);
}

float Planet::farm_suitability(float slope, float T, float ai, float rock, float classes) const {
    return (1.f - smoothstep(0.08f, 0.35f, slope)) * smoothstep(0.12f, 0.45f, ai) * smoothstep(1.f, 7.f, T) * (1.f - rock) * classes;
}

float Planet::wild_woods(float slope, float summer, float ai, float rock, float classes) const {
    return 0.72f * smoothstep(0.3f, 0.95f, ai) * smoothstep(6.5f, 9.5f, summer) * (1.f - smoothstep(0.9f, 1.5f, slope)) * (1.f - 0.8f * rock) * classes;
}

// Fields are likelier on low ground already (flatter, warmer) and woods on high ground, so settling
// them there would add to both; the shifts that undo this, solved over the location's pixels for a
// typical fields share, with every relief octave unresolved.
void Planet::form_shifts(const std::vector<float>& suit, const std::vector<float>& wild, const std::vector<float>& form, LocationGeo& g) {
    const float edge = std::sqrt(FORM_EDGE * FORM_EDGE + FORM_RELIEF * FORM_RELIEF);
    std::vector<float> fields(suit.size()), woods(suit.size());
    for (std::size_t i = 0; i < suit.size(); ++i) {
        fields[i] = std::min(SHIFT_SHARE * suit[i] / g.suit_mean, 1.f);
        woods[i] = std::min(wild[i], 1.f) * (1.f - fields[i]);
    }
    // the shift at which the settled shares, `side` 1 on low ground and -1 on high, add up as before
    std::vector<float> at;
    auto solve = [&](const std::vector<float>& share, float side) {
        float want = 0.f, full = 0.f;
        at.clear();
        for (std::size_t i = 0; i < share.size(); ++i) {
            want += share[i];
            if (share[i] > 1.f - 1e-3f) full += 1.f;
            else if (share[i] >= 1e-3f) at.push_back(normal_quantile(share[i]) * FORM_SPREAD - side * form[i]);
            else at.push_back(-1e9f);
        }
        if (want <= 0.f) return 0.f;
        float lo = -2.f, hi = 2.f;
        for (int it = 0; it < 16; ++it) {
            const float mid = 0.5f * (lo + hi);
            float got = full;
            for (const float a : at) got += normal_cdf((a - side * mid) / edge);
            ((got > want) == (side > 0.f) ? lo : hi) = mid;
        }
        return 0.5f * (lo + hi);
    };
    g.field_shift = solve(fields, 1.f);
    g.wood_shift = solve(woods, -1.f);
}

std::shared_ptr<const PageData> Planet::page(int level, int px, int pz) {
    px = ((px % pages_x(level)) + pages_x(level)) % pages_x(level);
    const std::uint64_t key = (static_cast<std::uint64_t>(level) << 48) | (static_cast<std::uint64_t>(static_cast<std::uint32_t>(px)) << 24) | static_cast<std::uint32_t>(pz);
    std::uint64_t epoch = 0;
    std::promise<std::shared_ptr<const PageData>> promise;
    std::shared_future<std::shared_ptr<const PageData>> other;
    {
        std::lock_guard lock(page_mutex_);
        if (const auto* hit = pages_.get(key)) {
            stats_.page_hits.fetch_add(1);
            return *hit;
        }
        epoch = invalidations_;
        const auto it = making_.find(key);
        if (it != making_.end() && it->second.first == epoch)
            other = it->second.second;
        else
            making_[key] = { epoch, promise.get_future().share() };
    }
    if (other.valid()) {
        stats_.page_waits.fetch_add(1);
        return other.get();
    }
    std::shared_ptr<const PageData> made = generate_page(level, px, pz);
    {
        std::lock_guard lock(page_mutex_);
        if (invalidations_ == epoch) pages_.put(key, made, page_cache_capacity);
        if (level == PAGE_LEVELS - 1) top_[static_cast<std::size_t>(px * pages_z(level) + pz)] = made;
        const auto it = making_.find(key);
        if (it != making_.end() && it->second.first == epoch) making_.erase(it);
    }
    promise.set_value(made);
    return made;
}

std::shared_ptr<const PageData> Planet::made_page(int level, int px, int pz) {
    px = ((px % pages_x(level)) + pages_x(level)) % pages_x(level);
    {
        std::lock_guard lock(page_mutex_);
        const std::uint64_t key = (static_cast<std::uint64_t>(level) << 48) | (static_cast<std::uint64_t>(static_cast<std::uint32_t>(px)) << 24) | static_cast<std::uint32_t>(pz);
        if (const auto* hit = pages_.get(key)) return *hit;
        if (level == PAGE_LEVELS - 1) {
            const auto& top = top_[static_cast<std::size_t>(px * pages_z(level) + pz)];
            if (top) return top;
        }
    }
    return page(level, px, pz);
}

int Planet::made_level_locked(double x, double z, int level) {
    for (int l = std::clamp(level, 0, PAGE_LEVELS - 1); l < PAGE_LEVELS - 1; ++l) {
        const double ps = page_size(l);
        const int px = ((static_cast<int>(std::floor(x / ps)) % pages_x(l)) + pages_x(l)) % pages_x(l);
        const int pz = std::clamp(static_cast<int>(std::floor(z / ps)), 0, pages_z(l) - 1);
        const std::uint64_t key = (static_cast<std::uint64_t>(l) << 48) | (static_cast<std::uint64_t>(static_cast<std::uint32_t>(px)) << 24) | static_cast<std::uint32_t>(pz);
        if (pages_.index.find(key) != pages_.index.end()) return l;
    }
    return PAGE_LEVELS - 1;
}

int Planet::made_level(double x, double z, int level) {
    std::lock_guard lock(page_mutex_);
    return made_level_locked(x, z, level);
}

// A page reads the places in its window, and a place stands on its location's pixels give or take a border's wander.
double Planet::page_reach(int level) const { return BORDER_WANDER + PLACE_WINDOW + 2.0 * texel_size(level); }

void Planet::invalidate(const std::vector<std::array<double, 4>>& rects, bool ground) {
    std::lock_guard lock(page_mutex_);
    ++invalidations_;
    if (ground) ++ground_invalidations_;
    auto drop_from = [&](auto& lru) {
        std::vector<std::uint64_t> drop;
        for (const auto& kv : lru.order) {
            const int level = static_cast<int>(kv.first >> 48);
            const double s = page_size(level), m = page_reach(level);
            const double x0 = static_cast<double>((kv.first >> 24) & 0xFFFFFF) * s - m, z0 = static_cast<double>(kv.first & 0xFFFFFF) * s - m;
            const double x1 = x0 + s + 2.0 * m, z1 = z0 + s + 2.0 * m;
            // a rectangle may run past either edge of the map; test its wrapped copies too
            bool hit = false;
            for (const auto& r : rects)
                for (int k = -1; k <= 1 && !hit; ++k) {
                    const double ox = k * width_m();
                    hit = r[0] + ox < x1 && r[2] + ox > x0 && r[1] < z1 && r[3] > z0;
                }
            if (hit) drop.push_back(kv.first);
        }
        for (const std::uint64_t k : drop) {
            lru.order.erase(lru.index[k]);
            lru.index.erase(k);
        }
    };
    drop_from(pages_);
    if (ground) drop_from(grounds_);
}

std::size_t Planet::page_cache_count() const {
    std::lock_guard lock(page_mutex_);
    return pages_.order.size();
}

std::size_t Planet::page_cache_bytes() const {
    return page_cache_count() * static_cast<std::size_t>(PAGE_TEXELS) * (8 + 12);
}

std::size_t Planet::ground_cache_count() const {
    std::lock_guard lock(page_mutex_);
    return grounds_.order.size();
}

std::size_t Planet::ground_cache_bytes() const {
    return ground_cache_count() * static_cast<std::size_t>((PAGE_SIDE + 2) * (PAGE_SIDE + 2) * 2 + PAGE_TEXELS) * sizeof(float);
}

std::size_t Planet::route_cache_count() const {
    std::lock_guard lock(route_mutex_);
    return routes_.order.size();
}

std::size_t Planet::river_cache_count() const {
    std::lock_guard lock(river_mutex_);
    return river_lines_.order.size();
}

std::shared_ptr<const Planet::GroundPage> Planet::ground_page(int level, int px, int pz, const Params& p) {
    const std::uint64_t key = (static_cast<std::uint64_t>(level) << 48) | (static_cast<std::uint64_t>(px) << 24) | static_cast<std::uint64_t>(pz);
    std::uint64_t epoch = 0;
    {
        std::lock_guard lock(page_mutex_);
        if (const auto* hit = grounds_.get(key)) {
            stats_.ground_hits.fetch_add(1);
            return *hit;
        }
        epoch = ground_invalidations_;
    }
    const double t = texel_size(level);
    const double min_wl = 2.0 * t;
    // data texel j is centred at (j + 0.5) texels from the page corner; the gutter starts at texel -PAGE_GUTTER
    const double ox = px * page_size(level) - (PAGE_GUTTER + 0.5) * t, oz = pz * page_size(level) - (PAGE_GUTTER + 0.5) * t; // centre of the ring outside the gutter
    constexpr int G = PAGE_SIDE + 2;
    auto out = std::make_shared<GroundPage>();
    out->h.resize(static_cast<std::size_t>(G * G));
    out->wl.resize(out->h.size());
    out->river_wet.resize(static_cast<std::size_t>(PAGE_TEXELS));
    RiverHit rh;
    for (int j = 0; j < G; ++j)
        for (int i = 0; i < G; ++i) {
            const std::size_t k = static_cast<std::size_t>(j * G + i);
            ground(ox + i * t, oz + j * t, min_wl, p, out->h[k], out->wl[k], &rh);
            if (i < 1 || j < 1 || i > PAGE_SIDE || j > PAGE_SIDE) continue;
            out->river_wet[static_cast<std::size_t>((j - 1) * PAGE_SIDE + i - 1)] =
                rh.dist < rh.valley ? (1.f - smoothstep(rh.width * 0.5f, rh.valley, rh.dist)) * (0.5f + 0.5f * smoothstep(2500.f, 40000.f, rh.km2)) : 0.f;
        }
    std::lock_guard lock(page_mutex_);
    if (ground_invalidations_ == epoch) grounds_.put(key, out, ground_cache_capacity);
    return out;
}

std::shared_ptr<PageData> Planet::generate_page(int level, int px, int pz) {
    const auto t0 = Clock::now();
    const Params p = params();
    const float era_now = era();
    auto out = std::make_shared<PageData>();
    out->level = level;
    out->px = px;
    out->pz = pz;
    const double t = texel_size(level);
    const double ox = px * page_size(level) - (PAGE_GUTTER + 0.5) * t, oz = pz * page_size(level) - (PAGE_GUTTER + 0.5) * t;
    constexpr int G = PAGE_SIDE + 2;
    const std::shared_ptr<const GroundPage> gp = ground_page(level, px, pz, p);
    const std::vector<float>& H = gp->h;
    const std::vector<float>& WL = gp->wl;
    // fields take their crops and the lie of their strips from the coarsest level that draws strips, so zooming in
    // never changes them
    constexpr int CROP_LEVEL = POINT_LEVELS - 1;
    const std::shared_ptr<const PageData> crops = level < CROP_LEVEL ? page(CROP_LEVEL, px >> (CROP_LEVEL - level), pz >> (CROP_LEVEL - level)) : nullptr;

    // settlements near the page shape fields and built-up ground; at coarse levels only seats count
    std::vector<Place> places;
    const double reach = PLACE_WINDOW + 2.0 * t;
    const double x0 = ox - reach, z0 = oz - reach, x1 = ox + G * t + reach, z1 = oz + G * t + reach;
    if (level < VILLAGE_LEVELS) villages_in(x0, z0, x1, z1, p, places);
    seats_in(x0, z0, x1, z1, places);
    std::vector<float> catchment(places.size()); // how far each place's fields reach
    for (std::size_t k = 0; k < places.size(); ++k)
        catchment[k] = CATCHMENT * (places[k].radius + std::sqrt(std::max(places[k].population, 30.f) * p.human.hectares_per_person * 1e4f / (PI * 0.45f)));
    // each cell lists the places that reach into it, by their fields, built-up ground or access
    const int cells_x = static_cast<int>(std::ceil((x1 - x0) / PLACE_CELL)), cells_z = static_cast<int>(std::ceil((z1 - z0) / PLACE_CELL));
    std::vector<std::vector<std::uint32_t>> cells(static_cast<std::size_t>(cells_x * cells_z));
    for (std::size_t k = 0; k < places.size(); ++k) {
        const double r = std::max(2.f * catchment[k], ACCESS_REACH + places[k].radius * 0.5f) + t;
        const int i0 = std::max(0, static_cast<int>((places[k].x - r - x0) / PLACE_CELL)), i1 = std::min(cells_x - 1, static_cast<int>((places[k].x + r - x0) / PLACE_CELL));
        const int j0 = std::max(0, static_cast<int>((places[k].z - r - z0) / PLACE_CELL)), j1 = std::min(cells_z - 1, static_cast<int>((places[k].z + r - z0) / PLACE_CELL));
        for (int j = j0; j <= j1; ++j)
            for (int i = i0; i <= i1; ++i) cells[static_cast<std::size_t>(j * cells_x + i)].push_back(static_cast<std::uint32_t>(k));
    }
    std::vector<std::size_t> close;

    out->hw.resize(static_cast<std::size_t>(PAGE_TEXELS) * 2);
    out->a.resize(static_cast<std::size_t>(PAGE_TEXELS) * 4);
    out->b.resize(static_cast<std::size_t>(PAGE_TEXELS) * 4);
    out->c.resize(static_cast<std::size_t>(PAGE_TEXELS) * 4);
    std::shared_lock lock(state_mutex_);
    for (int j = 0; j < PAGE_SIDE; ++j) {
        for (int i = 0; i < PAGE_SIDE; ++i) {
            const std::size_t g = static_cast<std::size_t>((j + 1) * G + i + 1);
            const std::size_t o = static_cast<std::size_t>(j * PAGE_SIDE + i);
            const double x = ox + (i + 1) * t, z = oz + (j + 1) * t;
            const float h = H[g], wl = WL[g];
            out->hw[o * 2] = h;
            out->hw[o * 2 + 1] = wl;
            const float gx = (H[g + 1] - H[g - 1]) / static_cast<float>(2.0 * t);
            const float gz = (H[g + G] - H[g - G]) / static_cast<float>(2.0 * t);
            const float slope = std::sqrt(gx * gx + gz * gz);
            const double xw = wrap_x(x);
            const double u = xw / PIXEL_M - 0.5, v = std::clamp(z, 0.0, depth_m()) / PIXEL_M - 0.5;
            const int ix = static_cast<int>(fast_floor(u)), iz = static_cast<int>(fast_floor(v));
            const float tx = static_cast<float>(u - ix), tz = static_cast<float>(v - iz);
            auto bil = [&](const std::vector<std::uint8_t>& f) {
                auto at = [&](int a, int b) { return static_cast<float>(f[pix(wrap_px(a), std::clamp(b, 0, H_ - 1))]); };
                return lerp(lerp(at(ix, iz), at(ix + 1, iz), tx), lerp(at(ix, iz + 1), at(ix + 1, iz + 1), tx), tz);
            };
            const float T = bil(tsea_) / 4.f - 30.f - 0.0065f * std::max(h, 0.f);
            const std::uint32_t owner = location_at(xw, z);
            const float dx = static_cast<float>(std::fmod(xw, DETAIL_PERIOD)), dz = static_cast<float>(std::fmod(z, DETAIL_PERIOD));
            // vegetation and topography classes belong to locations; across a border they blend over a
            // map pixel along a wandering line, so they never meet at a straight pixel edge
            float farm_c = 0.f, forest_c = 0.f, warming = 0.f, wetland = 0.f;
            {
                const double cu = (xw + CLASS_WANDER * noise::fbm(dx / 7000.f, dz / 7000.f, 2, 94)) / PIXEL_M - 0.5;
                const double cv = std::clamp(z + CLASS_WANDER * noise::fbm(dx / 7000.f + 31.7f, dz / 7000.f, 2, 95), 0.0, depth_m()) / PIXEL_M - 0.5;
                const int ci = static_cast<int>(fast_floor(cu)), cj = static_cast<int>(fast_floor(cv));
                const float fu = static_cast<float>(cu - ci), fv = static_cast<float>(cv - cj);
                for (int k = 0; k < 4; ++k) {
                    const std::uint32_t l = geo_.pixel_location[pix(wrap_px(ci + (k & 1)), std::clamp(cj + (k >> 1), 0, H_ - 1))];
                    const LocationGeo& lg = locs_[geo_.kind[l] != map::LocationKind::Sea ? l : owner];
                    const float w = ((k & 1) ? fu : 1.f - fu) * ((k >> 1) ? fv : 1.f - fv);
                    farm_c += w * farm_classes(lg);
                    forest_c += w * forest_classes(lg);
                    warming += w * summer_warming(lg);
                    wetland += lg.topography == TOPO_WETLANDS ? w : 0.f;
                }
            }
            float wet = gp->river_wet[o];
            if (wetland > 0.f) wet = std::max(wet, wetland * (0.55f + 0.35f * noise::fbm(dx / 900.f, dz / 900.f, 2, 77)));
            const float ai = bil(moist_) / 100.f * (0.9f + 0.2f * noise::fbm(dx / 30000.f, dz / 30000.f, 2, 91)) + 0.6f * wet;
            const float summer = T + warming;
            const float alpine = 1.f - smoothstep(5.f, 9.f, summer);
            const float rock_noise = 0.15f * noise::fbm(dx / 700.f, dz / 700.f, 3, 92);
            auto rock_at = [&](float sl) {
                return saturate(std::max(smoothstep(0.6f, 1.2f, sl), alpine * smoothstep(0.15f, 0.55f, sl)) + rock_noise * smoothstep(0.3f, 0.6f, sl));
            };
            // the page's slope lacks the relief octaves finer than its texels, which steepen the ground
            // underneath; land use averages over the slopes they would add
            const int missing = std::min(level, DETAIL_OCTAVES);
            const float A = amplitude(xw, z);
            const float spread_r = OCTAVE_SLOPE * A * p.detail * std::sqrt(0.5f * static_cast<float>(missing));
            const int n_slopes = missing > 0 ? 3 : 1;
            float slopes[3] = { slope, slope, slope };
            for (int k = 0; k < n_slopes && missing > 0; ++k) slopes[k] = std::sqrt(slope * slope + spread_r * spread_r * MISSING_SLOPE[k] * MISSING_SLOPE[k]);
            float rocks[3] = {}, rock = 0.f;
            for (int k = 0; k < n_slopes; ++k) {
                rocks[k] = rock_at(slopes[k]);
                rock += rocks[k] / static_cast<float>(n_slopes);
            }
            const bool water = wl > h;

            // land use: the owner's people, spread by how good the ground is and how near a village;
            // impassable land has no people and keeps its wild woods
            float cult = 0.f, past = 0.f, forest = 0.f, urban = 0.f, access_m = 30000.f;
            if (!water && geo_.kind[owner] != map::LocationKind::Sea) {
                const WorldState::Location& s = state_[owner];
                const LocationGeo& lg = locs_[owner];
                const float rural = s.population * (1.f - urban_share(s)) / std::max(lg.land_km2, 1.f);
                const float need = rural * p.human.hectares_per_person * 0.01f * (1.25f - 0.5f * s.agriculture);
                // woods only keep to the high ground where fields and pasture want the low, so wild land isn't
                // cleared along every valley; by the whole location's need, so every level agrees
                const float follow = smoothstep(0.f, CLAIMED, need + rural * p.human.pasture_per_person * 0.01f * 2.5f);
                // what the ground allows at each slope: fields, grazing and woods
                float suit[3], psuit[3], wood[3];
                for (int k = 0; k < n_slopes; ++k) {
                    const float sl = slopes[k], rk = rocks[k];
                    suit[k] = need / lg.suit_mean * farm_suitability(sl, T, ai, rk, farm_c);
                    psuit[k] = rural * p.human.pasture_per_person * 0.01f * 2.5f * (1.f - smoothstep(0.35f, 0.6f, sl)) * smoothstep(0.08f, 0.3f, ai) * (1.f - rk);
                    wood[k] = saturate(wild_woods(sl, summer, ai, rk, forest_c) * p.forest_cover + 0.25f * wet * smoothstep(4.f, 9.f, T) * std::min(forest_c, 1.f));
                }
                // one sample of the land use, on slope k with a village this near
                auto use = [&](int k, float near, float urb) {
                    const float spread = 0.3f + 1.2f * near;
                    const float c = saturate(suit[k] * spread) * (1.f - urb);
                    const float pa = saturate(psuit[k] * spread) * (1.f - c) * (1.f - urb);
                    const float keep = std::max(lerp(1.f, s.forestry, saturate(near * 0.9f + rural / 150.f)), 0.12f * rocks[k]);
                    cult += c;
                    past += pa;
                    forest += wood[k] * (1.f - c) * (1.f - 0.75f * pa) * (1.f - urb) * keep;
                    urban += urb;
                };
                // a place's reach at a point: its fields and its built-up ground; returns the distance
                auto from_place = [&](std::size_t k, double sx, double sz, float& near, float& urb) {
                    const Place& pl = places[k];
                    double ddx = sx - pl.x;
                    if (ddx > width_m() * 0.5) ddx -= width_m();
                    if (ddx < -width_m() * 0.5) ddx += width_m();
                    const double ddz = sz - pl.z;
                    const float d = static_cast<float>(std::sqrt(ddx * ddx + ddz * ddz));
                    const float rc = catchment[k];
                    if (d < rc * 2.f) {
                        near = std::max(near, std::exp(-(d * d) / (rc * rc)));
                        urb = std::max(urb, smoothstep(pl.radius, pl.radius * 0.55f, d));
                    }
                    return d;
                };
                int samples = 0;
                const std::vector<std::uint32_t>& reach_here = cells[static_cast<std::size_t>(static_cast<int>((z - z0) / PLACE_CELL) * cells_x + static_cast<int>((x - x0) / PLACE_CELL))];
                if (level < POINT_LEVELS) {
                    float near = 0.f, urb = 0.f;
                    for (const std::uint32_t k : reach_here) access_m = std::min(access_m, from_place(k, x, z, near, urb) - places[k].radius * 0.5f);
                    for (int k = 0; k < n_slopes; ++k) use(k, near, urb);
                    samples = n_slopes;
                } else {
                    // places are sampled across the texel; villages finer than the texels are expected
                    // instead: their nearness spreads as max(near) over Poisson sites does,
                    // P(near <= y) = y^(density * pi * reach^2), and their built-up ground by its expected share
                    float lambda = 0.f, a = 0.f, urban_v = 0.f;
                    if (level >= VILLAGE_LEVELS && lg.has_seat) {
                        const double cell = width_m() / village_columns(p) * p.human.village_spacing;
                        const float expected = rural * static_cast<float>(cell * 1e-6) * farm_suitability(A / 1500.f, T, bil(moist_) / 100.f, 0.f, farm_classes(lg)) / lg.suit_mean; // site_suitability from what the texel knows
                        lambda = saturate(expected / p.human.people_per_village) / static_cast<float>(cell);
                        const float pop = std::max(expected, p.human.people_per_village);
                        const float r = settlement_radius(pop, p.human, era_now);
                        const float rc = CATCHMENT * (r + std::sqrt(std::max(pop, 30.f) * p.human.hectares_per_person * 1e4f / (PI * 0.45f)));
                        a = lambda * PI * rc * rc;
                        urban_v = std::min(1.f, lambda * VILLAGE_BUILT * r * r);
                        if (lambda > 0.f) access_m = std::min(access_m, 0.5f / std::sqrt(lambda));
                    }
                    close.clear();
                    for (const std::uint32_t k : reach_here) {
                        float n0 = 0.f, u0 = 0.f;
                        const float d = from_place(k, x, z, n0, u0);
                        access_m = std::min(access_m, d - places[k].radius * 0.5f);
                        if (d < 2.f * catchment[k] + static_cast<float>(t)) close.push_back(k);
                    }
                    const float inv_a = a > 1e-4f ? 1.f / a : 0.f;
                    for (int i = 0; i < COARSE_SAMPLES; ++i) {
                        const double sx = x + ((i % 3 + 0.5) / 3.0 - 0.5) * t, sz = z + ((i / 3 + 0.5) / 2.0 - 0.5) * t;
                        float near = inv_a > 0.f ? std::exp(std::log((i + 0.5f) / COARSE_SAMPLES) * inv_a) : 0.f, urb = 0.f;
                        for (const std::size_t k : close) from_place(k, sx, sz, near, urb);
                        use(i % n_slopes, near, 1.f - (1.f - urb) * (1.f - urban_v));
                    }
                    samples = COARSE_SAMPLES;
                }
                cult /= static_cast<float>(samples);
                past /= static_cast<float>(samples);
                forest /= static_cast<float>(samples);
                urban /= static_cast<float>(samples);

                // fields settle on the lowest ground and woods on the highest; relief finer than the page's
                // texels loosens the edge by what it would have moved it, so every level keeps the same shares
                const float lf = landform(xw, z);
                float form = -FORM_RIVER * gp->river_wet[o];
                float relief = 0.f, lost = 0.f, all = 0.f, amp = 1.f;
                double lambda = DETAIL_TOP;
                for (int k = 0; k < FORM_OCTAVES; ++k, lambda *= 0.5, amp *= 0.5f) {
                    if (lambda >= 2.0 * t) relief += amp * detail_octave(xw, z, k, width_m());
                    else lost += amp * amp;
                    all += amp * amp;
                }
                form += FORM_RELIEF * relief / (OCTAVE_SD * std::sqrt(all));
                const float edge = std::sqrt(FORM_EDGE * FORM_EDGE + FORM_RELIEF * FORM_RELIEF * lost / all);
                // pasture lies between the fields and the woods; the woods yield to it where they overlap, as in the shader
                const float open = 1.f - urban;
                if (open > 1e-3f) {
                    const float c = cult / open, cp = std::min(c + past / open, 1.f);
                    const float low = form + lf + lg.field_shift, high = form + lf + lg.wood_shift;
                    const float fields = settle(c, low, edge);
                    cult = fields * open;
                    past = (settle(cp, low, edge) - fields) * open;
                    forest = settle(std::min(forest / open, 1.f - cp), -high, edge, follow) * open;
                }
            }
            const std::size_t o4 = o * 4;
            out->a[o4] = q8(cult);
            out->a[o4 + 1] = q8(forest);
            out->a[o4 + 2] = q8(urban);
            out->a[o4 + 3] = q8(past);
            out->b[o4] = q8((T + 25.f) / 60.f);
            out->b[o4 + 1] = q8(ai * 0.5f);
            out->b[o4 + 2] = q8(wet);
            out->b[o4 + 3] = q8(rock);
            const float hours = std::max(access_m, 0.f) / 4000.f;
            if (crops) {
                const double tc = texel_size(CROP_LEVEL), sc = page_size(CROP_LEVEL);
                const int ci = static_cast<int>(std::floor((x - crops->px * sc) / tc)) + PAGE_GUTTER, cj = static_cast<int>(std::floor((z - crops->pz * sc) / tc)) + PAGE_GUTTER;
                const std::size_t c4 = static_cast<std::size_t>(cj * PAGE_SIDE + ci) * 4;
                out->c[o4] = crops->c[c4];
                out->c[o4 + 1] = crops->c[c4 + 1];
            } else {
                out->c[o4] = crop_pair(T, ai, wet, slope, hours, era_now);
                float ang;
                if (slope > 0.035f) {
                    ang = std::atan2(gz, gx) + PI * 0.5f; // along the contour: terraces
                } else {
                    ang = PI * noise::fbm(dx / 9000.f, dz / 9000.f, 2, 301);
                }
                ang = std::fmod(ang, PI);
                if (ang < 0.f) ang += PI;
                out->c[o4 + 1] = static_cast<std::uint8_t>(std::min(255.f, ang / PI * 256.f));
            }
            out->c[o4 + 2] = geo_.is_land(owner) ? static_cast<std::uint8_t>(1 + (hash_u32(owner) % 254U)) : 0;
            out->c[o4 + 3] = q8(warming / SWING_MAX);
        }
    }
    out->ms = ms_since(t0);
    stats_.pages_generated.fetch_add(1);
    stats_.page_ms_x1000.fetch_add(static_cast<std::uint64_t>(out->ms * 1000.0));
    return out;
}

std::vector<std::pair<std::string, std::string>> Planet::inspect(double x, double z) {
    std::vector<std::pair<std::string, std::string>> rows;
    x = wrap_x(x);
    float h, wl;
    RiverHit r;
    const Params p = params();
    ground(x, z, 24.0, p, h, wl, &r);
    const std::uint32_t l = location_at(x, z);
    const LocationGeo& g = locs_[l];
    static const char* KOPPEN[K_COUNT] = { "ocean", "tropical wet", "savanna", "desert", "steppe", "mediterranean", "humid subtropical", "oceanic", "continental", "subarctic", "polar" };
    static const char* CLIMATE[6] = { "-", "tropical", "arid", "temperate", "continental", "polar" };
    static const char* VEG[VEG_COUNT] = { "-", "barren", "sparse", "grassland", "lush", "woods", "forested", "jungle" };
    static const char* TOPO[6] = { "-", "dunes", "flatland", "hills", "mountains", "wetlands" };
    auto f = [](double v, int d) {
        char buf[64];
        std::snprintf(buf, sizeof buf, "%.*f", d, v);
        return std::string(buf);
    };
    rows.emplace_back("location", g.name + " (" + std::to_string(l) + ")");
    rows.emplace_back("world", f(x / 1000.0, 2) + ", " + f(z / 1000.0, 2) + " km; sim pixel " + std::to_string(static_cast<int>(x / PIXEL_M)) + ", " + std::to_string(static_cast<int>(z / PIXEL_M)));
    rows.emplace_back("lat / lon", f(g.lat, 2) + ", " + f(g.lon, 2));
    rows.emplace_back("height", f(h, 1) + " m (map " + f(macro_height(x, z), 0) + " m, water " + f(wl, 1) + ")");
    rows.emplace_back("climate", std::string(CLIMATE[g.climate]) + " (" + KOPPEN[g.koppen] + ")");
    rows.emplace_back("vegetation / topography", std::string(VEG[g.vegetation]) + " / " + TOPO[g.topography]);
    rows.emplace_back("relief below the map", f(amplitude(x, z), 0) + " m");
    rows.emplace_back("coast distance", f(coast_distance(x, z, 24.0, p.coast_wander), 0) + " m");
    if (r.dist < 1e29f) rows.emplace_back("river", f(r.dist, 0) + " m away, " + f(r.width, 0) + " m wide, " + f(r.km2, 0) + " km2");
    if (geo_.is_land(l)) {
        const WorldState::Location s = state(l);
        rows.emplace_back("population", f(s.population, 0) + " on " + f(g.land_km2, 0) + " km2");
        rows.emplace_back("agriculture / forestry", f(s.agriculture, 2) + " / " + f(s.forestry, 2));
        rows.emplace_back("infrastructure / wealth", f(s.infrastructure, 2) + " / " + f(s.wealth, 2));
    }
    return rows;
}

}
