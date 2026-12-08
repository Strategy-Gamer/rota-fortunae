"""Writes the sim's map from an EU5 install: provinces.png, provinces_locations.txt, provinces_straits.txt and
provinces_terrain.txt.

python tools/eu5_import/import_eu5_map.py "<EU5 install>/game" [project/MapData]

The map is EU5's location map at half size; each block of four pixels takes its commonest location. Lakes count
as sea and wastelands as impassable. EU5 describes a location by topography, vegetation and climate:
provinces_terrain.txt gives them in the game's own classes (the planet renderer reads it), and the sim reads one
EU4-style terrain chosen from them. Metres per pixel come from the projection (eu5_projection.py).
"""
import os, re, sys
import numpy as np
from PIL import Image
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from eu5_projection import metres_per_pixel  # noqa: E402

Image.MAX_IMAGE_PIXELS = None
GAME = sys.argv[1]
OUT = sys.argv[2] if len(sys.argv) > 2 else os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), "project", "MapData")
MAP = os.path.join(GAME, "in_game", "map_data")
NAMES = os.path.join(GAME, "main_menu", "localization", "english", "location_names")

SEA = {"coastal_ocean", "ocean", "inland_sea", "deep_ocean", "narrows", "lakes", "high_lakes", "ocean_wasteland"}
ARID = {"arid", "cold_arid", "hot_semi_arid", "cold_semi_arid"}
# EU5's classes -> the game's
CLIMATE = {"tropical": "tropical", "subtropical": "temperate", "oceanic": "temperate", "mediterranean": "temperate",
           "continental": "continental", "subpolar": "polar", "arctic": "polar", **{c: "arid" for c in ARID}}
VEGETATION = {"desert": "barren", "sparse": "sparse", "grasslands": "grassland", "farmland": "lush", "woods": "woods",
              "forest": "forested", "jungle": "jungle"}
TOPOGRAPHY = {"flatland": "flatland", "salt_pans": "flatland", "atoll": "flatland", "hills": "hills", "plateau": "hills",
              "mesa": "hills", "mountains": "mountains", "mountain": "mountains", "wetlands": "wetlands", "dune": "dunes", "ocean": "ocean",
              "deep_ocean": "deep_ocean", **{s: "sea" for s in ("coastal_ocean", "inland_sea", "narrows", "lakes", "high_lakes")}}


def terrain(topo, veg, climate):
    """The sim's terrain for an EU5 location's topography, vegetation and climate."""
    if topo == "mountains":
        return "glacier" if climate == "arctic" else "mountain"
    if topo == "hills":
        return "hills"
    if topo == "plateau":
        return "highlands"
    if topo == "wetlands":
        return "marsh"
    if veg in ("jungle", "forest", "woods"):
        return veg
    if veg == "farmland":
        return "farmlands"
    if climate == "arctic" and veg in ("sparse", "desert"):
        return "glacier"
    if veg == "desert":
        return "desert"
    tropical = climate in ("tropical", "hot_semi_arid")
    if veg == "sparse" or climate in ARID:
        return "savannah" if tropical else "steppe" if climate.startswith("cold") or climate == "subpolar" else "drylands"
    return "grasslands"


def read_names():
    names = {}
    for f in ("location_names_l_english.yml", "wasteland_names_l_english.yml"):
        for line in open(os.path.join(NAMES, f), encoding="utf-8-sig"):
            m = re.match(r'\s*(\w+):\d*\s*"([^"]*)"', line)
            if m:
                names.setdefault(m.group(1), m.group(2))
    return names


colour = {}
for line in open(os.path.join(MAP, "named_locations", "00_default.txt"), encoding="utf-8-sig"):
    m = re.match(r"\s*(\w+)\s*=\s*([0-9a-fA-F]{1,6})\b", line)  # leading zeros are often left out
    if m:
        colour[m.group(1)] = int(m.group(2), 16)
template = {}
for m in re.finditer(r"^(\w+)\s*=\s*\{([^}]*)\}", open(os.path.join(MAP, "location_templates.txt"), encoding="utf-8-sig").read(), re.M):
    template[m.group(1)] = dict(re.findall(r"(\w+)\s*=\s*(\w+)", m.group(2)))
names = read_names()

px = np.asarray(Image.open(os.path.join(MAP, "locations.png")).convert("RGB"))
full = (px[..., 0].astype(np.int32) << 16) | (px[..., 1].astype(np.int32) << 8) | px[..., 2]
del px
quad = [full[0::2, 0::2], full[0::2, 1::2], full[1::2, 0::2], full[1::2, 1::2]]
votes = [sum((q == c).astype(np.int8) for q in quad) for c in quad]
best = np.argmax(np.stack(votes), axis=0)  # ties go to the earlier pixel
key = np.choose(best, quad)
H, W = key.shape
Image.fromarray(np.dstack([(key >> 16) & 255, (key >> 8) & 255, key & 255]).astype(np.uint8), "RGB").save(os.path.join(OUT, "provinces.png"), optimize=True)

present, inverse = np.unique(key.ravel(), return_inverse=True)
rows_y = np.bincount(inverse, weights=np.repeat(np.arange(H), W)) / np.bincount(inverse)
by_colour = {c: n for n, c in colour.items()}
missing = [f"#{int(c):06x}" for c in present if int(c) not in by_colour]
if missing:
    sys.exit(f"{len(missing)} map colours have no location, e.g. {missing[:5]}")
lost = sorted(n for n, c in colour.items() if n in template and c not in set(present.tolist()))
mx, my = metres_per_pixel(rows_y, W, H)

with open(os.path.join(OUT, "provinces_terrain.txt"), "w", encoding="utf-8", newline="\n") as f:
    f.write("color;climate;vegetation;topography\n")
    for c in present.tolist():
        t = template[by_colour[c]]
        topo = TOPOGRAPHY[t["topography"].removesuffix("_wasteland")]
        veg = "" if topo in ("sea", "ocean", "deep_ocean") else VEGETATION[t.get("vegetation", "desert")]
        f.write(f"#{c:06x};{CLIMATE[t['climate']]};{veg};{topo}\n")

kinds = {}
with open(os.path.join(OUT, "provinces_locations.txt"), "w", encoding="utf-8", newline="\n") as f:
    f.write("color;name;kind;terrain;metres_per_pixel_x;metres_per_pixel_y\n")
    for i, c in enumerate(present.tolist()):
        n = by_colour[c]
        t = template[n]
        topo = t["topography"]
        kind = "sea" if topo in SEA else "impassable" if topo.endswith("_wasteland") else "land"
        kinds[n] = kind
        ter = terrain(topo, t.get("vegetation", "desert"), t["climate"]) if kind == "land" else ""  # salt pans have no vegetation
        f.write(f"#{c:06x};{names.get(n, n.replace('_', ' ').title())};{kind};{ter};{int(round(mx[i]))};{int(round(my[i]))}\n")

straits = 0
with open(os.path.join(OUT, "provinces_straits.txt"), "w", encoding="utf-8", newline="\n") as f:
    f.write("from;to;name\n")
    for line in open(os.path.join(MAP, "adjacencies.csv"), encoding="utf-8-sig").readlines()[1:]:
        r = line.strip().split(";")
        if len(r) < 4 or r[2] != "sea" or r[0] not in kinds or r[1] not in kinds:
            continue
        f.write(f"#{colour[r[0]]:06x};#{colour[r[1]]:06x};{names.get(r[3], r[3].replace('_', ' ').title())}\n")
        straits += 1

counts = {k: sum(1 for v in kinds.values() if v == k) for k in ("land", "sea", "impassable")}
print(f"map {W}x{H}: {counts['land']} land, {counts['sea']} sea, {counts['impassable']} impassable locations, {straits} straits")
print(f"{len(lost)} locations too small to survive halving: {', '.join(lost[:12])}{' ...' if len(lost) > 12 else ''}")
