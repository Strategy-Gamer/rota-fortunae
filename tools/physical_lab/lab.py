"""Builds and runs the physical-world lab: the renderer's backend without Godot.

    py tools/physical_lab/lab.py <region|procedural:SEED> <out_dir> [key=value ...]

<region> is a folder under project/World/Regions. The lab converts its height.png and region.json
into plain files in <out_dir>/input, compiles tools/physical_lab/lab.cpp with every source in
src/physical (g++ from MSYS2), runs it, and turns its PPM previews into PNGs in <out_dir>.
Parameters are the backend's own keys (PhysicalWorld::params), e.g. stream_density=0.8.
"""
import json
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
GPP = Path("C:/msys64/mingw64/bin/g++.exe")


def region_inputs(region: Path, dst: Path) -> None:
    import numpy as np
    from PIL import Image

    meta = json.loads((region / "region.json").read_text())
    rgb = np.asarray(Image.open(region / "height.png").convert("RGB")).astype(np.float32)
    heights = (rgb[..., 0] * 256 + rgb[..., 1]) / meta["height_scale"] - meta["height_offset"]
    h, w = heights.shape
    s = meta["metres_per_sample"]
    dst.mkdir(parents=True, exist_ok=True)
    heights.astype("<f4").tofile(dst / "lab_height.f32")
    (dst / "lab_meta.txt").write_text(f"{w} {h} {s}\n")

    lon0, lon1 = meta["lon"]
    lat0, lat1 = meta["lat"]

    def to_xz(lon, lat):
        return (lon - lon0) / (lon1 - lon0) * w * s, (lat1 - lat) / (lat1 - lat0) * h * s

    lines = []
    for f in meta.get("inflows", []):
        x, z = to_xz(f["lon"], f["lat"])
        lines.append(f"{x:.1f} {z:.1f} {f['area_km2']} {f['name'].replace(' ', '_')}")
    (dst / "lab_inflows.txt").write_text("\n".join(lines) + "\n")
    lines = []
    for p in meta.get("places", []):
        x, z = to_xz(p["lon"], p["lat"])
        lines.append(f"{x:.1f} {z:.1f} {p['population']} {int(p['port'])} {int(p['fortified'])} {int(p['capital'])} {p['name'].replace(' ', '_')}")
    (dst / "lab_places.txt").write_text("\n".join(lines) + "\n")


def build(binary: Path) -> None:
    sources = sorted((ROOT / "src/physical").rglob("*.cpp"))
    sources = [p for p in sources if "godot" not in p.parts]
    newest = max(p.stat().st_mtime for p in [*sources, *(ROOT / "src/physical").rglob("*.h"), ROOT / "tools/physical_lab/lab.cpp"])
    if binary.exists() and binary.stat().st_mtime > newest:
        return
    cmd = [str(GPP), "-std=c++17", "-O2", "-Wall", "-Wextra", "-I", str(ROOT / "src"), "-I", str(ROOT / "src/physical"),
           str(ROOT / "tools/physical_lab/lab.cpp"), *map(str, sources), "-o", str(binary), "-pthread"]
    env = dict(os.environ, PATH=str(GPP.parent) + os.pathsep + os.environ["PATH"])
    subprocess.run(cmd, check=True, env=env)


def main() -> None:
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    src, out = sys.argv[1], Path(sys.argv[2])
    out.mkdir(parents=True, exist_ok=True)
    binary = out / "lab.exe"
    build(binary)
    if src.startswith("procedural:"):
        arg = src
    else:
        inputs = out / "input"
        region_inputs(ROOT / "project/World/Regions" / src, inputs)
        arg = str(inputs)
    env = dict(os.environ, PATH=str(GPP.parent) + os.pathsep + os.environ["PATH"])
    subprocess.run([str(binary), arg, str(out), *sys.argv[3:]], check=True, env=env)

    from PIL import Image
    for ppm in out.glob("*.ppm"):
        Image.open(ppm).save(ppm.with_suffix(".png"))
        ppm.unlink()


if __name__ == "__main__":
    main()
