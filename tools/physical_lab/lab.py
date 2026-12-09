"""Builds and runs the planet lab: the renderer's backend without Godot.

    py tools/physical_lab/lab.py planet <out_dir> [path=NAME@MPP,...] [era=E] [change=FACTOR] [consistency=NAME,... box=M]

It compiles tools/physical_lab/planet_lab.cpp with every source in src/physical (g++ from MSYS2) and
runs it on the whole sim map (project/MapData) and project/World/Planet: it follows a camera path of
location names and metres per pixel and reports what each view generates.
"""
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
GPP = Path("C:/msys64/mingw64/bin/g++.exe")


def planet_inputs(dst: Path) -> None:
    import numpy as np
    from PIL import Image

    dst.mkdir(parents=True, exist_ok=True)
    rgb = np.asarray(Image.open(ROOT / "project/MapData/provinces.png").convert("RGB"))
    rgb.tofile(dst / "provinces.rgb")
    np.asarray(Image.open(ROOT / "project/World/Planet/height.png").convert("RGB")).tofile(dst / "height.rgb")
    (dst / "planet_meta.txt").write_text(f"{rgb.shape[1]} {rgb.shape[0]}\n")
    for name in ("provinces_locations.txt", "provinces_straits.txt"):
        (dst / name).write_bytes((ROOT / "project/MapData" / name).read_bytes())
    (dst / "locations.csv").write_bytes((ROOT / "project/World/Planet/locations.csv").read_bytes())


def build(binary: Path, main: str) -> None:
    sources = sorted((ROOT / "src/physical").rglob("*.cpp"))
    sources = [p for p in sources if "godot" not in p.parts]
    # the planet reads the sim's own map loader
    sources += [ROOT / "src/map/geography.cpp", ROOT / "src/map/map_builder.cpp", ROOT / "src/utility/FixedMath.cpp"]
    newest = max(p.stat().st_mtime for p in [*sources, *(ROOT / "src/physical").rglob("*.h"), ROOT / "tools/physical_lab" / main])
    if binary.exists() and binary.stat().st_mtime > newest:
        return
    cmd = [str(GPP), "-std=c++17", "-O2", "-Wall", "-Wextra", "-I", str(ROOT / "src"), "-I", str(ROOT / "src/physical"),
           str(ROOT / "tools/physical_lab" / main), *map(str, sources), "-o", str(binary), "-pthread"]
    env = dict(os.environ, PATH=str(GPP.parent) + os.pathsep + os.environ["PATH"])
    subprocess.run(cmd, check=True, env=env)


def main() -> None:
    if len(sys.argv) < 3 or sys.argv[1] != "planet":
        sys.exit(__doc__)
    out = Path(sys.argv[2])
    out.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, PATH=str(GPP.parent) + os.pathsep + os.environ["PATH"])
    binary = out / "planet_lab.exe"
    build(binary, "planet_lab.cpp")
    planet_inputs(out / "input")
    subprocess.run([str(binary), str(out / "input"), str(out), *sys.argv[3:]], check=True, env=env)


if __name__ == "__main__":
    main()
