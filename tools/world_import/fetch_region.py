"""Builds a renderer region (heightmap + region.json) from public elevation tiles.

    py tools/world_import/fetch_region.py <out_dir> --name NAME --lon 22.0 23.7 --lat 39.8 40.95 --zoom 11 --bathymetry-zoom 10

Source: the AWS Open Data "Terrain Tiles" (Terrarium PNG encoding), which merge SRTM, GMTED2010,
ETOPO1 (bathymetry), EU-DEM and others; see ATTRIBUTION.md beside this script for the credits the
data requires. Output is resampled to a grid that is uniform in metres (equirectangular around the
region's centre latitude), so the renderer can treat a sample as a square. Heights are a 16-bit
value split over an 8-bit RGB PNG (Godot's PNG loader drops 16-bit precision): value = R * 256 + G,
metres = value / HEIGHT_SCALE - HEIGHT_OFFSET.
"""
import argparse, io, json, math, os, sys, time, urllib.request
import numpy as np
from PIL import Image

TILE_URL = "https://s3.amazonaws.com/elevation-tiles-prod/terrarium/{z}/{x}/{y}.png"
HEIGHT_OFFSET = 12000.0
HEIGHT_SCALE = 2.0  # half-metre steps; covers -12000..20767 m


def lonlat_to_tile(lon, lat, z):
    n = 2 ** z
    x = (lon + 180.0) / 360.0 * n
    y = (1.0 - math.asinh(math.tan(math.radians(lat))) / math.pi) / 2.0 * n
    return x, y


def fetch_tile(z, x, y, cache):
    path = os.path.join(cache, f"{z}_{x}_{y}.png")
    if not os.path.exists(path):
        for attempt in range(4):
            try:
                with urllib.request.urlopen(TILE_URL.format(z=z, x=x, y=y), timeout=30) as r:
                    data = r.read()
                break
            except Exception as e:  # network hiccups: retry, then give up loudly
                if attempt == 3:
                    raise
                time.sleep(1 + attempt)
        with open(path, "wb") as f:
            f.write(data)
    px = np.asarray(Image.open(path).convert("RGB")).astype(np.float64)
    return px[..., 0] * 256.0 + px[..., 1] + px[..., 2] / 256.0 - 32768.0


def resample(z, lon0, lon1, lat0, lat1, clat, W, H, cache):
    """Bilinear resample of the Web-Mercator tile mosaic onto the metric grid (row 0 = north)."""
    fx0, fy1 = lonlat_to_tile(lon0, lat0, z)
    fx1, fy0 = lonlat_to_tile(lon1, lat1, z)
    tx0, tx1 = int(math.floor(fx0)), int(math.floor(fx1))
    ty0, ty1 = int(math.floor(fy0)), int(math.floor(fy1))
    print(f"zoom {z}: tiles x {tx0}..{tx1}, y {ty0}..{ty1} ({(tx1 - tx0 + 1) * (ty1 - ty0 + 1)} tiles)")
    mosaic = np.zeros(((ty1 - ty0 + 1) * 256, (tx1 - tx0 + 1) * 256))
    for ty in range(ty0, ty1 + 1):
        for tx in range(tx0, tx1 + 1):
            mosaic[(ty - ty0) * 256:(ty - ty0 + 1) * 256, (tx - tx0) * 256:(tx - tx0 + 1) * 256] = fetch_tile(z, tx, ty, cache)
    lons = lon0 + (np.arange(W) + 0.5) / W * (lon1 - lon0)
    lats = lat1 - (np.arange(H) + 0.5) / H * (lat1 - lat0)
    px = (np.array([lonlat_to_tile(lo, clat, z)[0] for lo in lons]) - tx0) * 256 - 0.5
    py = (np.array([lonlat_to_tile(lon0, la, z)[1] for la in lats]) - ty0) * 256 - 0.5
    gx, gy = np.meshgrid(px, py)
    x0 = np.clip(np.floor(gx).astype(int), 0, mosaic.shape[1] - 2)
    y0 = np.clip(np.floor(gy).astype(int), 0, mosaic.shape[0] - 2)
    fx, fy = np.clip(gx - x0, 0, 1), np.clip(gy - y0, 0, 1)
    return (mosaic[y0, x0] * (1 - fx) * (1 - fy) + mosaic[y0, x0 + 1] * fx * (1 - fy)
            + mosaic[y0 + 1, x0] * (1 - fx) * fy + mosaic[y0 + 1, x0 + 1] * fx * fy)


def flood_sea(candidate, seeds):
    """Cells of `candidate` 4-connected to a seed; low inland flats stay land."""
    sea = candidate & seeds
    frontier = sea.copy()
    while frontier.any():
        grow = np.zeros_like(sea)
        grow[1:] |= frontier[:-1]; grow[:-1] |= frontier[1:]
        grow[:, 1:] |= frontier[:, :-1]; grow[:, :-1] |= frontier[:, 1:]
        frontier = grow & candidate & ~sea
        sea |= frontier
    return sea


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("--name", required=True)
    ap.add_argument("--lon", type=float, nargs=2, required=True)
    ap.add_argument("--lat", type=float, nargs=2, required=True)
    ap.add_argument("--zoom", type=int, default=10)
    ap.add_argument("--metres", type=float, default=0.0, help="output sample spacing; default = tile resolution")
    ap.add_argument("--bathymetry-zoom", type=int, default=0,
                    help="coarser zoom whose tiles carry sea depth (high zooms report the sea as 0 m)")
    ap.add_argument("--cache", default=None)
    a = ap.parse_args()

    lon0, lon1 = sorted(a.lon)
    lat0, lat1 = sorted(a.lat)
    z = a.zoom
    cache = a.cache or os.path.join(a.out, ".tile_cache")
    os.makedirs(cache, exist_ok=True)

    clat = 0.5 * (lat0 + lat1)
    m_per_deg_lon = 111_195.0 * math.cos(math.radians(clat))
    tile_res = 40_075_016.7 / (256 * 2 ** z) * math.cos(math.radians(clat))
    spacing = a.metres if a.metres > 0 else tile_res
    width_m = (lon1 - lon0) * m_per_deg_lon
    height_m = (lat1 - lat0) * 111_195.0
    W, H = int(round(width_m / spacing)), int(round(height_m / spacing))
    print(f"output {W} x {H} at {spacing:.1f} m ({width_m / 1000:.1f} x {height_m / 1000:.1f} km)")

    h = resample(z, lon0, lon1, lat0, lat1, clat, W, H, cache)
    if a.bathymetry_zoom:
        sea_depth = resample(a.bathymetry_zoom, lon0, lon1, lat0, lat1, clat, W, H, cache)
        sea = flood_sea(h <= 0.0, sea_depth < -1.0)
        h = np.where(sea, np.minimum(sea_depth, -1.0), np.maximum(h, 0.5))

    enc = np.clip(np.round((h + HEIGHT_OFFSET) * HEIGHT_SCALE), 0, 65535).astype(np.uint16)
    os.makedirs(a.out, exist_ok=True)
    rgb = np.zeros(enc.shape + (3,), np.uint8)
    rgb[..., 0], rgb[..., 1] = enc >> 8, enc & 255
    Image.fromarray(rgb).save(os.path.join(a.out, "height.png"), optimize=True)
    meta = {
        "name": a.name,
        "width": W, "height": H,
        "metres_per_sample": spacing,
        "lon": [lon0, lon1], "lat": [lat0, lat1],
        "height_offset": HEIGHT_OFFSET, "height_scale": HEIGHT_SCALE,
        "source": f"AWS Terrain Tiles (Terrarium), zoom {z}"
                  + (f", sea depth from zoom {a.bathymetry_zoom}" if a.bathymetry_zoom else "")
                  + "; see tools/world_import/ATTRIBUTION.md",
    }
    path = os.path.join(a.out, "region.json")
    if os.path.exists(path):  # keep hand-curated keys (places, inflows) when refetching
        with open(path) as f:
            meta = {**json.load(f), **meta}
    with open(path, "w") as f:
        json.dump(meta, f, indent=2)
    print(f"height range {h.min():.0f} .. {h.max():.0f} m")


if __name__ == "__main__":
    main()
