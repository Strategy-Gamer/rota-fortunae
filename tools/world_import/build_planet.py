"""Builds the planet renderer's macro data from the sim map (project/MapData).

python tools/world_import/build_planet.py [--out project/World/Planet] [--cache <dir>]

Georeferences every sim pixel by the map's projection (tools/eu5_import/eu5_projection.py), samples
ETOPO 2022 (60 arc-second surface elevation, ice sheets included) there, draws Natural Earth's river
centre lines on the same grid and writes:

- height.png: the macro elevation on the sim pixel grid, 16 bits in R and G (git-ignored, derived).
  metres = value / HEIGHT_SCALE - HEIGHT_OFFSET. Sim sea is kept below sea level and sim land above.
  B marks the pixels a real river runs through: 0 none, else the line's colour, which differs between
  lines that touch, so the planet can tell one river from its neighbour.
- locations.csv: per-location geography the renderer reads as mock sim data (see docs/WORLD_RENDERER.md):
  latitude, longitude, Koppen class, climate group, vegetation and topography (from provinces_terrain.txt),
  mean height, relief and the water level of lakes.
"""
import argparse, json, os, sys, urllib.request
import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "tools", "eu5_import"))
from eu5_projection import lat_lon, pixel_of, wrap180  # noqa: E402

ETOPO_URL = "https://www.ngdc.noaa.gov/mgg/global/relief/ETOPO2022/data/60s/60s_surface_elev_gtif/ETOPO_2022_v1_60s_N90W180_surface.tif"
ETOPO_PER_DEGREE = 60
RIVERS_URL = "https://raw.githubusercontent.com/nvkelso/natural-earth-vector/master/geojson/ne_10m_rivers_lake_centerlines.geojson"
MOUTH_REACH = 12  # pixels a river's lower end may stop short of the sim's water and still reach it
LAKE_SURFACE_PIXELS = 3  # shore pixels at one height that mark a real lake's flat surface
HEIGHT_OFFSET = 12000.0
HEIGHT_SCALE = 2.0
SUPERSAMPLE = 3  # elevation samples per pixel side
BAND = 256       # rows sampled at a time, to bound memory

# koppen_geiger_climates.tif classes -> name
KOPPEN = {1: "tropical_wet", 3: "savanna", 4: "desert", 7: "steppe", 8: "mediterranean", 14: "humid_subtropical",
          16: "oceanic", 26: "continental", 28: "subarctic", 30: "polar"}


def read_locations():
    rows = [l.rstrip("\n").split(";") for l in open(os.path.join(ROOT, "project/MapData/provinces_locations.txt"), encoding="utf-8")]
    return [r for r in rows[1:] if len(r) >= 6]


def read_terrain():
    """provinces_terrain.txt: colour -> (climate, vegetation, topography)."""
    rows = [l.rstrip("\n").split(";") for l in open(os.path.join(ROOT, "project/MapData/provinces_terrain.txt"), encoding="utf-8")]
    return {r[0]: tuple(r[1:4]) for r in rows[1:] if len(r) >= 4}


def location_raster(rows):
    rgb = np.asarray(Image.open(os.path.join(ROOT, "project/MapData/provinces.png")).convert("RGB")).astype(np.uint32)
    key = (rgb[..., 0] << 16) | (rgb[..., 1] << 8) | rgb[..., 2]
    index = {int(r[0].lstrip("#"), 16): i for i, r in enumerate(rows)}
    lut_keys = np.array(sorted(index), dtype=np.uint32)
    lut_vals = np.array([index[k] for k in lut_keys], dtype=np.int32)
    pos = np.clip(np.searchsorted(lut_keys, key), 0, len(lut_keys) - 1)
    loc = np.where(lut_keys[pos] == key, lut_vals[pos], -1)
    return loc


def fetch(url, cache):
    path = os.path.join(cache, url.rsplit("/", 1)[1])
    if not os.path.exists(path):
        print(f"downloading {url}")
        with urllib.request.urlopen(url, timeout=600) as r, open(path + ".part", "wb") as f:
            while chunk := r.read(1 << 20):
                f.write(chunk)
        os.replace(path + ".part", path)
    return path


def load_etopo(cache):
    """The global surface elevation grid in metres, rows from the north, pixel centres on the half minute."""
    Image.MAX_IMAGE_PIXELS = None
    return np.asarray(Image.open(fetch(ETOPO_URL, cache)))


def sample_dem(lat, lon, grid):
    px = (wrap180(lon) + 180.0) * ETOPO_PER_DEGREE - 0.5
    py = (90.0 - lat) * ETOPO_PER_DEGREE - 0.5
    ix = np.floor(px).astype(np.int64)
    iy = np.clip(np.floor(py).astype(np.int64), 0, grid.shape[0] - 2)
    tx, ty = px - ix, np.clip(py - iy, 0, 1)
    w = grid.shape[1]
    a = grid[iy, ix % w]
    b = grid[iy, (ix + 1) % w]
    c = grid[iy + 1, ix % w]
    d = grid[iy + 1, (ix + 1) % w]
    return (a * (1 - tx) + b * tx) * (1 - ty) + (c * (1 - tx) + d * tx) * ty


def bresenham(x0, y0, x1, y1, W):
    """The 8-connected pixels from (x0, y0) to (x1, y1), the shorter way round east-west; x wrapped."""
    dx = x1 - x0
    dx -= W * round(dx / W)
    steps = max(abs(dx), abs(y1 - y0), 1)
    t = np.arange(steps + 1) / steps
    return np.round(x0 + dx * t).astype(np.int64) % W, np.round(y0 + (y1 - y0) * t).astype(np.int64)


def river_lines(cache, W, H, dem, sea):
    """Natural Earth's river and lake centre lines drawn 8-connected on the sim grid: a line index per
    pixel (-1 none), the last line drawn winning. Canals are left out: they don't drain the land. A line
    whose lower end stops short of the sim's water, touching no other line, runs on to it: the two
    maps' coasts differ by a few pixels."""
    features = json.load(open(fetch(RIVERS_URL, cache), encoding="utf-8"))["features"]
    line = np.full((H, W), -1, np.int32)
    parts = []  # (feature, xs, ys) per drawn part
    for k, f in enumerate(features):
        if "Canal" in (f["properties"].get("name") or ""):
            continue
        geom = f["geometry"]
        for part in (geom["coordinates"] if geom["type"] == "MultiLineString" else [geom["coordinates"]]):
            lon, lat = np.array(part, np.float64).T[:2]
            x, y = pixel_of(lat, lon, W, H)
            xi, yi = np.floor(x).astype(np.int64), np.floor(y).astype(np.int64)
            px, py = [], []
            for i in range(len(xi) - 1):
                xs, ys = bresenham(int(xi[i]), int(yi[i]), int(xi[i + 1]), int(yi[i + 1]), W)
                px.append(xs)
                py.append(ys)
            xs, ys = np.concatenate(px), np.concatenate(py)
            ok = (ys >= 0) & (ys < H)
            line[ys[ok], xs[ok]] = k
            parts.append((k, xs[ok], ys[ok]))
    r = MOUTH_REACH
    for k, xs, ys in parts:
        if len(xs) == 0:
            continue
        ends = [(int(xs[0]), int(ys[0])), (int(xs[-1]), int(ys[-1]))]
        ex, ey = min(ends, key=lambda e: dem[e[1], e[0]])
        if sea[ey, ex]:
            continue
        own = set(zip(xs.tolist(), ys.tolist()))
        y0, y1 = max(ey - 1, 0), min(ey + 2, H)
        near = [(x % W, y) for y in range(y0, y1) for x in range(ex - 1, ex + 2)]
        if any(line[y, x] >= 0 and (x, y) not in own for x, y in near) or any(sea[y, x] for x, y in near):
            continue
        wy, wx = np.mgrid[max(ey - r, 0):min(ey + r + 1, H), ex - r:ex + r + 1]
        wet = sea[wy, wx % W]
        if not wet.any():
            continue
        d = (wx - ex) ** 2 + (wy - ey) ** 2
        d[~wet] = 1 << 30
        j = np.argmin(d)
        xs2, ys2 = bresenham(ex, ey, int(wx.flat[j]), int(wy.flat[j]), W)
        dry = ~sea[ys2, xs2]
        line[ys2[dry], xs2[dry]] = k
    return line, len(features)


def colour_lines(line, count):
    """A colour 1..255 per line, different for any two lines whose pixels touch (8-neighbours)."""
    touches = [set() for _ in range(count)]
    for dy, dx in ((0, 1), (1, -1), (1, 0), (1, 1)):
        a = line[:line.shape[0] - dy]
        b = np.roll(line, -dx, axis=1)[dy:]
        m = (a >= 0) & (b >= 0) & (a != b)
        for p, q in set(zip(a[m].tolist(), b[m].tolist())):
            touches[p].add(q)
            touches[q].add(p)
    colour = np.zeros(count + 1, np.uint8)  # index -1 (no line) maps to the last entry, 0
    for k in sorted(range(count), key=lambda k: -len(touches[k])):
        used = {int(colour[q]) for q in touches[k]}
        colour[k] = next(c for c in range(1, 256) if c not in used)
    return colour[line]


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


def lake_levels(body_px, ocean, sea, dem, count):
    """Each lake body's level from the land around it: the lowest height several shore pixels share
    (the elevation data's flat surface of the real lake, where the sim's lake lies beside it), else the
    lowest shore, where the lake would spill. A lone low pixel is a gorge leading away. inf: no shore."""
    H = body_px.shape[0]
    shores = [[] for _ in range(count)]
    for dx in (-1, 0, 1):
        rolled = np.roll(body_px, dx, axis=1)
        for dy in (-1, 0, 1):
            nb = np.vstack([rolled[:1], rolled, rolled[-1:]])[1 + dy:H + 1 + dy]
            m = ~sea & (nb >= 0) & (nb != ocean)
            for b, h, y, x in zip(nb[m].tolist(), np.round(dem[m]).tolist(), *np.nonzero(m)):
                shores[b].append((y, x, h))
    level = np.full(count, np.inf, np.float32)
    for b, s in enumerate(shores):
        if not s:
            continue
        heights = np.array(sorted({(y, x): h for y, x, h in s}.values()))
        values, counts = np.unique(heights, return_counts=True)
        shared = values[counts >= LAKE_SURFACE_PIXELS]
        level[b] = shared[0] if len(shared) else heights[0]
    return level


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
    cache = a.cache or os.path.join(a.out, ".cache")
    os.makedirs(cache, exist_ok=True)

    rows = read_locations()
    loc = location_raster(rows)
    H, W = loc.shape
    kind = np.array([r[2] for r in rows])
    print(f"map {W}x{H}, {len(rows)} locations")

    pk = kind[np.maximum(loc, 0)]
    sea = pk == "sea"
    xs = np.arange(W, dtype=np.float64)
    lat, lon = (np.broadcast_to(a, (H, W)).astype(np.float32) for a in lat_lon(xs[None, :] + 0.5, np.arange(H, dtype=np.float64)[:, None] + 0.5, W, H))
    grid = load_etopo(cache)

    # elevation: mean of a few samples spread over each pixel's footprint
    dem = np.zeros((H, W), np.float32)
    for r0 in range(0, H, BAND):
        ys = np.arange(r0, min(r0 + BAND, H), dtype=np.float64)[:, None]
        total = 0.0
        for sj in range(SUPERSAMPLE):
            for si in range(SUPERSAMPLE):
                total = total + sample_dem(*lat_lon(xs[None, :] + (si + 0.5) / SUPERSAMPLE, ys + (sj + 0.5) / SUPERSAMPLE, W, H), grid)
        dem[r0:r0 + BAND] = total / SUPERSAMPLE ** 2

    land_ok = (dem[~sea] > 0).mean()
    sea_ok = (dem[sea] <= 0).mean()
    print(f"DEM agrees with the sim: land {land_ok:.1%}, sea {sea_ok:.1%}")

    # sim land stays above its water, sim sea below: the sim's coastline is authoritative
    dem = np.where(sea, dem, np.maximum(dem, 2.0))
    # water bodies: sea that doesn't touch the largest body is a lake. The sim's lakes are coarser than
    # the real ones and a little off them, so the ground under them is often the hills beside the real
    # lake; its level is taken from its shore instead (lake_levels)
    sea_loc = kind == "sea"
    body = sea_bodies(loc, sea_loc)
    body_px = np.where(sea, body[np.maximum(loc, 0)], -1)
    sizes = np.bincount(body_px[sea], minlength=len(rows))
    ocean = int(np.argmax(sizes))
    level = lake_levels(body_px, ocean, sea, dem, len(rows))[body]
    water_level = np.where(sea_loc & (body != ocean) & np.isfinite(level), level, 0.0).astype(np.float32)
    lake_px = water_level[np.maximum(loc, 0)]
    dem = np.where(sea, np.minimum(dem, lake_px - 3.0), dem)

    enc = np.clip(np.round((dem + HEIGHT_OFFSET) * HEIGHT_SCALE), 0, 65535).astype(np.uint16)
    img = np.zeros((H, W, 3), np.uint8)
    img[..., 0] = enc >> 8
    img[..., 1] = enc & 255
    line, count = river_lines(cache, W, H, dem, sea)
    img[..., 2] = colour_lines(line, count)
    print(f"river lines: {len(np.unique(line)) - 1}, on {(line >= 0).mean():.2%} of pixels")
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
    kop_votes = np.bincount(idx * 31 + kpx.ravel()[valid].astype(np.int64), minlength=n * 31).reshape(n, 31)
    kop_votes[:, 0] = 0
    kclass = kop_votes.argmax(1)
    coastal = np.zeros(n, bool)
    near_sea = (np.roll(sea, 1, 1) | np.roll(sea, -1, 1) | np.vstack([sea[1:], sea[-1:]]) | np.vstack([sea[:1], sea[:-1]])) & ~sea
    coastal[np.unique(loc[near_sea & (loc >= 0)])] = True

    terrain = read_terrain()
    out_rows = []
    for i, r in enumerate(rows):
        kc = int(kclass[i]) if r[2] != "sea" else 0
        kname = KOPPEN.get(kc, "ocean") if kc else "ocean" if r[2] == "sea" else "polar"
        group, veg, topo = terrain[r[0]] if r[2] != "sea" else ("", "", "")
        out_rows.append((r[0], round(float(lat_c[i]), 3), round(float(lon_m[i]), 3), kname, group, veg, topo,
                         round(float(mean_h[i]), 1), round(float(mean_relief[i]), 1), round(float(water_level[i]), 1), int(coastal[i])))
    with open(os.path.join(a.out, "locations.csv"), "w", encoding="utf-8", newline="\n") as f:
        f.write("color;lat;lon;koppen;climate;vegetation;topography;mean_height;relief;water_level;coastal\n")
        for o in out_rows:
            f.write(";".join(str(v) for v in o) + "\n")
    print(f"wrote {a.out}/height.png and locations.csv")


if __name__ == "__main__":
    main()
