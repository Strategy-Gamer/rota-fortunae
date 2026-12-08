"""Builds the planet renderer's macro data from the sim map (project/MapData).

python tools/world_import/build_planet.py [--out project/World/Planet] [--cache <dir>]

Georeferences every sim pixel with a local fit to known places (tools/eu4_import/known_places.py),
moved so the elevation data's coastline lies on the sim map's, samples AWS Terrain Tiles (Terrarium,
zoom 5) there and writes:

- height.png: the macro elevation on the sim pixel grid, 16 bits in R and G (git-ignored, derived).
  metres = value / HEIGHT_SCALE - HEIGHT_OFFSET. Sim sea is kept below sea level and sim land above.
- locations.csv: per-location geography the renderer reads as mock sim data (see docs/WORLD_RENDERER.md):
  latitude, longitude, Koppen class and climate group, vegetation, topography, mean height, relief
  and the water level of lakes.
"""
import argparse, io, math, os, sys, urllib.request
import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "tools", "eu4_import"))
from eu4_projection import PX_PER_DEG, wrap180  # noqa: E402
from known_places import KNOWN  # noqa: E402

TILE_URL = "https://s3.amazonaws.com/elevation-tiles-prod/terrarium/{z}/{x}/{y}.png"
ZOOM = 5
HEIGHT_OFFSET = 12000.0
HEIGHT_SCALE = 2.0
SIGMA = 400      # pixels, as tools/eu4_import/import_eu4_map.py
CURVE_RIDGE = 0.1  # anchor weight the fit's curvature needs; where anchors are sparser it falls back to affine
FIT_STEP = 16    # the fit is evaluated on this pixel lattice and interpolated
SUPERSAMPLE = 3  # elevation samples per pixel side
REGISTER_BLOCK = 64   # pixels: a stretch of coast matched as one
REGISTER_REACH = 12   # the largest shift a block tries, in pixels
REGISTER_SMOOTH = 96  # how far a block's shift carries, in pixels
REGISTER_PASSES = 2

# koppen_geiger_climates.tif classes -> (name, climate group of the design doc)
KOPPEN = {1: ("tropical_wet", "tropical"), 3: ("savanna", "tropical"), 4: ("desert", "arid"),
          7: ("steppe", "arid"), 8: ("mediterranean", "temperate"), 14: ("humid_subtropical", "temperate"),
          16: ("oceanic", "temperate"), 26: ("continental", "continental"), 28: ("subarctic", "polar"),
          30: ("polar", "polar")}


def read_locations():
    rows = [l.rstrip("\n").split(";") for l in open(os.path.join(ROOT, "project/MapData/provinces_locations.txt"), encoding="utf-8")]
    return [r for r in rows[1:] if len(r) >= 6]


def location_raster(rows):
    rgb = np.asarray(Image.open(os.path.join(ROOT, "project/MapData/provinces.png")).convert("RGB")).astype(np.uint32)
    key = (rgb[..., 0] << 16) | (rgb[..., 1] << 8) | rgb[..., 2]
    index = {int(r[0].lstrip("#"), 16): i for i, r in enumerate(rows)}
    lut_keys = np.array(sorted(index), dtype=np.uint32)
    lut_vals = np.array([index[k] for k in lut_keys], dtype=np.int32)
    pos = np.clip(np.searchsorted(lut_keys, key), 0, len(lut_keys) - 1)
    loc = np.where(lut_keys[pos] == key, lut_vals[pos], -1)
    return loc


def anchors(loc, rows):
    """Pixel centroids of the locations named in KNOWN, and their (lat, lon)."""
    names = {r[1]: i for i, r in enumerate(rows)}
    P, LL = [], []
    for name, (lat, lon) in KNOWN.items():
        i = names.get(name)
        if i is None:
            continue
        ys, xs = np.nonzero(loc == i)
        if len(xs) == 0:
            continue
        P.append((xs.mean(), ys.mean()))
        LL.append((lat, lon))
    return np.array(P), np.array(LL)


def lattice(P, LL, W, H, shift=None):
    """(lat, lon) on the FIT_STEP lattice, each point first moved by shift (pixels): a Gaussian-weighted quadratic fit to
    the anchors, as the map's latitude scale curves. Longitude stays unwrapped so it interpolates across the date line."""
    gx = np.arange(0, W + FIT_STEP, FIT_STEP)
    gy = np.arange(0, H + FIT_STEP, FIT_STEP)
    lat = np.zeros((len(gy), len(gx)))
    lon = np.zeros((len(gy), len(gx)))
    ridge = np.hstack([np.zeros((3, 3)), np.eye(3) * math.sqrt(CURVE_RIDGE) * SIGMA])
    for j, y in enumerate(gy):
        for i, x in enumerate(gx):
            qx, qy = (x + shift[0, j, i], y + shift[1, j, i]) if shift is not None else (x, y)
            dx = (P[:, 0] - qx + W / 2) % W - W / 2
            dy = P[:, 1] - qy
            w = np.sqrt(np.exp(-(dx ** 2 + dy ** 2) / SIGMA ** 2) + 1e-12)
            guess = (qx - W / 2) / PX_PER_DEG
            A = np.column_stack([np.ones_like(dx), dx, dy, dx * dx / SIGMA, dx * dy / SIGMA, dy * dy / SIGMA]) * w[:, None]
            b = np.column_stack([LL[:, 0], wrap180(LL[:, 1] - guess)]) * w[:, None]
            sol = np.linalg.lstsq(np.vstack([A, ridge]), np.vstack([b, np.zeros((3, 2))]), rcond=None)[0]
            lat[j, i], lon[j, i] = sol[0, 0], sol[0, 1] + guess
    return gx, gy, lat, lon


def register_to_coast(P, LL, land, mosaic, y0):
    """The shift (pixels, on the lattice) that moves the DEM's coastline onto the sim map's authoritative one: each stretch
    of coast takes its best-matching shift, smoothed, and far from any coast the fit stands."""
    H, W = land.shape
    B, R = REGISTER_BLOCK, REGISTER_REACH
    coast = (land ^ np.roll(land, 1, 1)) | (land ^ np.roll(land, 1, 0))
    ys, xs = np.mgrid[0:H, 0:W].astype(np.float64)
    gx = np.arange(0, W + FIT_STEP, FIT_STEP)
    gy = np.arange(0, H + FIT_STEP, FIT_STEP)
    gxx, gyy = np.meshgrid(gx, gy)
    shift = np.zeros((2, len(gy), len(gx)))
    for _ in range(REGISTER_PASSES):
        _, _, glat, glon = lattice(P, LL, W, H, shift)
        dem_land = sample_dem(interp_grid(gx, gy, glat, xs + 0.5, ys + 0.5), interp_grid(gx, gy, glon, xs + 0.5, ys + 0.5),
                              mosaic, y0) > 0
        num = np.zeros_like(shift)
        den = np.ones(gxx.shape)  # the weight of no shift
        for by in range(0, H - B + 1, B // 2):
            for bx in range(0, W, B // 2):
                cols = np.arange(bx, bx + B) % W
                if coast[by:by + B][:, cols].sum() < B // 2:
                    continue
                sim = land[by:by + B][:, cols]
                score = {}
                for dy in range(max(-R, -by), min(R, H - B - by) + 1):
                    rows_ = dem_land[by + dy:by + dy + B]
                    for dx in range(-R, R + 1):
                        score[(dx, dy)] = int((rows_[:, (cols + dx) % W] == sim).sum())
                (dx, dy), best = max(score.items(), key=lambda kv: (kv[1], -abs(kv[0][0]) - abs(kv[0][1])))
                d2 = ((gxx - bx - B / 2 + W / 2) % W - W / 2) ** 2 + (gyy - by - B / 2) ** 2
                w = np.exp(-d2 / REGISTER_SMOOTH ** 2) * (1 + best - score[(0, 0)])
                num[0] += w * dx
                num[1] += w * dy
                den += w
        shift += num / den
    return shift


def interp_grid(gx, gy, g, x, y):
    fx = np.clip(x / FIT_STEP, 0, len(gx) - 1.001)
    fy = np.clip(y / FIT_STEP, 0, len(gy) - 1.001)
    ix, iy = fx.astype(int), fy.astype(int)
    tx, ty = fx - ix, fy - iy
    return ((g[iy, ix] * (1 - tx) + g[iy, ix + 1] * tx) * (1 - ty) +
            (g[iy + 1, ix] * (1 - tx) + g[iy + 1, ix + 1] * tx) * ty)


def fetch_tile(z, x, y, cache):
    path = os.path.join(cache, f"{z}_{x}_{y}.png")
    if not os.path.exists(path):
        with urllib.request.urlopen(TILE_URL.format(z=z, x=x, y=y), timeout=60) as r:
            data = r.read()
        with open(path, "wb") as f:
            f.write(data)
    a = np.asarray(Image.open(path).convert("RGB")).astype(np.float32)
    return a[..., 0] * 256.0 + a[..., 1] + a[..., 2] / 256.0 - 32768.0


def mercator_y(lat):
    lat = np.clip(lat, -85.05, 85.05)
    return (1.0 - np.log(np.tan(np.radians(lat)) + 1.0 / np.cos(np.radians(lat))) / math.pi) / 2.0


def dem_mosaic(lat, cache):
    """Every Terrarium tile between the map's extreme latitudes, as one array, and its first tile row."""
    n = 1 << ZOOM
    y0 = int(np.floor(mercator_y(lat.max()) * n))
    y1 = int(np.floor(mercator_y(lat.min()) * n))
    rows = [np.concatenate([fetch_tile(ZOOM, tx, ty, cache) for tx in range(n)], axis=1) for ty in range(y0, y1 + 1)]
    return np.concatenate(rows, axis=0), y0


def sample_dem(lat, lon, mosaic, y0):
    n = 1 << ZOOM
    px = (wrap180(lon) + 180.0) / 360.0 * n * 256.0 - 0.5
    py = mercator_y(lat) * n * 256.0 - y0 * 256.0 - 0.5
    ix = np.floor(px).astype(np.int64)
    iy = np.clip(np.floor(py).astype(np.int64), 0, mosaic.shape[0] - 2)
    tx, ty = px - ix, np.clip(py - iy, 0, 1)
    w = mosaic.shape[1]
    a = mosaic[iy, ix % w]
    b = mosaic[iy, (ix + 1) % w]
    c = mosaic[iy + 1, ix % w]
    d = mosaic[iy + 1, (ix + 1) % w]
    return (a * (1 - tx) + b * tx) * (1 - ty) + (c * (1 - tx) + d * tx) * ty


def sea_bodies(loc, sea_loc):
    """Joins sea locations that touch (east-west wrapping) into water bodies; returns a body per location."""
    parent = list(range(len(sea_loc)))
    def find(a):
        while parent[a] != a:
            parent[a] = parent[parent[a]]
            a = parent[a]
        return a
    for other in (np.roll(loc, -1, axis=1), np.vstack([loc[1:], loc[-1:]])):
        m = (loc != other) & (loc >= 0) & (other >= 0)
        a, b = loc[m], other[m]
        both = sea_loc[a] & sea_loc[b]
        for x, y in set(zip(a[both].tolist(), b[both].tolist())):
            rx, ry = find(x), find(y)
            if rx != ry:
                parent[max(rx, ry)] = min(rx, ry)
    return np.array([find(i) for i in range(len(sea_loc))])


def box3(a):
    """Mean over the 3x3 neighbourhood, wrapping east-west and clamping north-south."""
    p = np.vstack([a[:1], a, a[-1:]])
    s = sum(np.roll(p, dx, axis=1) for dx in (-1, 0, 1))
    return (s[:-2] + s[1:-1] + s[2:]) / 9.0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=os.path.join(ROOT, "project/World/Planet"))
    ap.add_argument("--cache", default=None)
    a = ap.parse_args()
    cache = a.cache or os.path.join(a.out, ".tile_cache")
    os.makedirs(cache, exist_ok=True)

    rows = read_locations()
    loc = location_raster(rows)
    H, W = loc.shape
    kind = np.array([r[2] for r in rows])
    print(f"map {W}x{H}, {len(rows)} locations")

    pk = kind[np.maximum(loc, 0)]
    sea = pk == "sea"
    P, LL = anchors(loc, rows)
    gx, gy, glat, glon = lattice(P, LL, W, H)
    mosaic, y0 = dem_mosaic(glat, cache)
    shift = register_to_coast(P, LL, ~sea, mosaic, y0)
    gx, gy, glat, glon = lattice(P, LL, W, H, shift)
    moved = np.hypot(shift[0], shift[1])
    print(f"georeferenced from {len(P)} anchors, then moved onto the sim's coast: median {np.median(moved):.1f} px, max {moved.max():.1f} px")

    # elevation: mean of a few samples spread over each pixel's footprint
    total = np.zeros((H, W), np.float64)
    ys, xs = np.mgrid[0:H, 0:W].astype(np.float64)
    for sj in range(SUPERSAMPLE):
        for si in range(SUPERSAMPLE):
            ox, oy = (si + 0.5) / SUPERSAMPLE, (sj + 0.5) / SUPERSAMPLE
            lat = interp_grid(gx, gy, glat, xs + ox, ys + oy)
            lon = interp_grid(gx, gy, glon, xs + ox, ys + oy)
            total += sample_dem(lat, lon, mosaic, y0)
    dem = (total / SUPERSAMPLE ** 2).astype(np.float32)
    lat = interp_grid(gx, gy, glat, xs + 0.5, ys + 0.5)
    lon = wrap180(interp_grid(gx, gy, glon, xs + 0.5, ys + 0.5))

    land_ok = (dem[~sea] > 0).mean()
    sea_ok = (dem[sea] <= 0).mean()
    print(f"DEM agrees with the sim: land {land_ok:.1%}, sea {sea_ok:.1%}")

    # water bodies: sea that doesn't touch the largest body is a lake with its own level
    sea_loc = kind == "sea"
    body = sea_bodies(loc, sea_loc)
    body_px = np.where(sea, body[np.maximum(loc, 0)], -1)
    sizes = np.bincount(body_px[sea], minlength=len(rows))
    ocean = int(np.argmax(sizes))
    water_level = np.zeros(len(rows), np.float32)
    for b in np.unique(body[sea_loc]):
        if b == ocean:
            continue
        m = body_px == b
        level = float(np.median(dem[m]))
        if level < -50:  # a sea arm the raster splits off (e.g. a strait narrower than a pixel)
            level = 0.0
        water_level[(body == b) & sea_loc] = level
    lake_px = water_level[np.maximum(loc, 0)]
    # sim land stays above its water, sim sea below: the sim's coastline is authoritative
    dem = np.where(sea, np.minimum(dem, lake_px - 3.0), np.maximum(dem, 2.0))

    enc = np.clip(np.round((dem + HEIGHT_OFFSET) * HEIGHT_SCALE), 0, 65535).astype(np.uint16)
    img = np.zeros((H, W, 3), np.uint8)
    img[..., 0] = enc >> 8
    img[..., 1] = enc & 255
    Image.fromarray(img, "RGB").save(os.path.join(a.out, "height.png"), optimize=True)

    # per-location geography
    kop = np.asarray(Image.open(os.path.join(ROOT, "project/MapData/koppen_geiger_climates.tif")))
    kx = np.clip(((lon + 180.0) / 360.0 * kop.shape[1]).astype(int), 0, kop.shape[1] - 1)
    ky = np.clip(((90.0 - lat) / 180.0 * kop.shape[0]).astype(int), 0, kop.shape[0] - 1)
    kpx = kop[ky, kx]
    # relief: standard deviation of height over a 3x3 neighbourhood
    m1 = box3(dem.astype(np.float64))
    m2 = box3(dem.astype(np.float64) ** 2)
    relief = np.sqrt(np.maximum(m2 - m1 * m1, 0.0))

    n = len(rows)
    flat = loc.ravel()
    valid = flat >= 0
    idx = flat[valid]
    count = np.bincount(idx, minlength=n).astype(np.float64)
    def mean_of(v):
        return np.bincount(idx, weights=v.ravel()[valid], minlength=n) / np.maximum(count, 1)
    mean_h = mean_of(dem)
    mean_relief = mean_of(relief)
    lat_c = mean_of(lat)
    # longitude averaged as a vector so the date line doesn't split it
    lon_s = mean_of(np.sin(np.radians(lon)))
    lon_c = mean_of(np.cos(np.radians(lon)))
    lon_m = np.degrees(np.arctan2(lon_s, lon_c))
    kop_votes = np.zeros((n, 31))
    np.add.at(kop_votes, (idx, kpx.ravel()[valid]), 1)
    kop_votes[:, 0] = 0
    kclass = kop_votes.argmax(1)
    coastal = np.zeros(n, bool)
    near_sea = (np.roll(sea, 1, 1) | np.roll(sea, -1, 1) | np.vstack([sea[1:], sea[-1:]]) | np.vstack([sea[:1], sea[:-1]])) & ~sea
    coastal[np.unique(loc[near_sea & (loc >= 0)])] = True

    out_rows = []
    for i, r in enumerate(rows):
        k = r[2]
        terrain = r[3]
        kc = int(kclass[i]) if k != "sea" else 0
        kname, group = KOPPEN.get(kc, ("ocean", "")) if kc else ("ocean" if k == "sea" else "polar", "" if k == "sea" else "polar")
        veg, topo = "", ""
        if k != "sea":
            rel = mean_relief[i]
            if terrain in ("mountain", "glacier") or rel > 420:
                topo = "mountains"
            elif terrain in ("hills", "highlands") or rel > 160:
                topo = "hills"
            elif terrain == "marsh":
                topo = "wetlands"
            elif terrain in ("desert", "coastal_desert") and group == "arid" and rel < 60:
                topo = "dunes"
            else:
                topo = "flatland"
            if terrain == "jungle" or (group == "tropical" and kname == "tropical_wet" and terrain in ("woods", "forest")):
                veg = "jungle"
            elif terrain in ("woods", "forest"):
                veg = "forested"
            elif terrain in ("desert", "coastal_desert", "glacier") or kname == "polar" or (kname == "desert" and terrain not in ("farmlands", "grasslands")):
                veg = "barren"
            elif terrain in ("steppe", "drylands", "savannah") or group == "arid" or (kname == "subarctic" and terrain == "mountain"):
                veg = "sparse"
            elif terrain == "mountain":
                veg = "sparse" if group in ("arid", "polar") else "forested"
            else:
                veg = "lush"
        out_rows.append((r[0], round(float(lat_c[i]), 3), round(float(lon_m[i]), 3), kname, group, veg, topo,
                         round(float(mean_h[i]), 1), round(float(mean_relief[i]), 1), round(float(water_level[i]), 1), int(coastal[i])))
    with open(os.path.join(a.out, "locations.csv"), "w", encoding="utf-8", newline="\n") as f:
        f.write("color;lat;lon;koppen;climate;vegetation;topography;mean_height;relief;water_level;coastal\n")
        for o in out_rows:
            f.write(";".join(str(v) for v in o) + "\n")
    print(f"wrote {a.out}/height.png and locations.csv")


if __name__ == "__main__":
    main()
