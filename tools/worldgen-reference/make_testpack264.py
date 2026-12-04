#!/usr/bin/env python3
"""The worldgen test pack in the data format of Minecraft 26.4 (testpack264/).

26.4 replaced "interpolated" by "upscale" (a mode and a cell size per axis),
added "domain_warp" and vertical anchors as the coordinates of a y gradient,
dropped "default_block" from the noise settings and has the pack format
129.0 (Release Candidate 1; the pre-releases had 128.x). This script derives testpack264/ from testpack26/ (make_testpack26.py):

  * the same files, "interpolated" written as a linear "upscale" (what the
    game's own data did), the noise settings without default_block;
  * terms that use what is new in 26.4, added to all six climate functions:
    upscale in every mode with cell sizes that the game samples in each of
    its ways (on the vertex, cells of several samples, block by block when a
    cell size does not fit), linear z with nearest y, an upscale inside an
    upscale, an upscale of a function that does not depend on y, domain_warp
    with constant offsets (an upscale inside) and with varying ones (also of
    a function without y), gradients between vertical anchors of all four
    kinds;
  * the biome list without entries of other biomes that overlap in all
    parameters at the same offset (26.4 does not load such a list): the
    later of two gets an offset larger by 0.0001;
  * pack.mcmeta for 129 with overlays in the new notation (one that applies
    to 26.4, 129.0, and one that must not: its minimum is 129.1).

Nothing in here is copied from the game's data (check_no_vanilla.py checks
the result).

Usage:
  make_testpack264.py            rewrite testpack264/
  make_testpack264.py --check    compare with testpack264/ (exit 1 on a difference)
"""

import argparse
import json
import os
import shutil
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, "testpack26")
DST = os.path.join(HERE, "testpack264")


def op(t, **kw):
    d = {"type": "minecraft:" + t}
    d.update(kw)
    return d


def noise(name, xz, y):
    return op("noise", noise=name, xz_scale=xz, y_scale=y)


def axis(mode, cell):
    return {"mode": mode, "cell_size": cell}


def upscale(inp, x, y, z):
    return op("upscale", input=inp, x=axis(*x), y=axis(*y), z=axis(*z))


def convert(obj):
    """interpolated -> upscale (linear), recursively"""
    if isinstance(obj, dict):
        obj = {k: convert(v) for k, v in obj.items()}
        if obj.get("type") in ("minecraft:interpolated", "interpolated"):
            xz, y = obj["cell_size_xz"], obj["cell_size_y"]
            return upscale(obj["input"], ("interpolate_linear", xz), ("interpolate_linear", y),
                           ("interpolate_linear", xz))
        return obj
    if isinstance(obj, list):
        return [convert(v) for v in obj]
    return obj


# a noise that changes along y and one that does not (testpack:plain and
# testpack:raw come from testpack26)
NY = noise("testpack:plain", 0.31, 0.27)
NFLAT = noise("testpack:raw", 0.23, 0.0)

NEW_FUNCTIONS = {
    # every mode, with cell sizes the game samples on the vertex (1, 2, 4 at
    # a step of 4 blocks), in cells of several samples (8, 12, 16) and block
    # by block (3, 6, and cubic B-splines below 4)
    "new264/modes": op("add",
        left=upscale(NY, ("nearest_neighbor", 16), ("nearest_neighbor", 8), ("nearest_neighbor", 4)),
        right=op("add",
            left=upscale(NY, ("interpolate_linear", 8), ("interpolate_linear", 8), ("interpolate_linear", 16)),
            right=op("add",
                left=upscale(NY, ("interpolate_cosine", 6), ("interpolate_cosine", 4), ("interpolate_cosine", 12)),
                right=op("add",
                    left=upscale(NY, ("interpolate_cubic", 12), ("interpolate_cubic", 16), ("interpolate_cubic", 8)),
                    right=upscale(NY, ("b_spline_cubic", 4), ("b_spline_cubic", 2), ("b_spline_cubic", 8)))))),
    # linear z with nearest y (the game steps through the cell there), a
    # cell of 3 blocks, a cubic B-spline in cells of one block
    "new264/mixed": op("add",
        left=upscale(NY, ("interpolate_cubic", 8), ("nearest_neighbor", 8), ("interpolate_linear", 8)),
        right=op("add",
            left=upscale(NY, ("interpolate_linear", 3), ("interpolate_linear", 4), ("interpolate_linear", 2)),
            right=upscale(NY, ("b_spline_cubic", 1), ("interpolate_linear", 1), ("b_spline_cubic", 1)))),
    # an upscale inside an upscale; an upscale of a function without y
    # (the game samples it at y 0) in a cubic along y
    "new264/nested": op("add",
        left=upscale(op("add", left=NY,
                        right=upscale(NY, ("interpolate_cubic", 8), ("interpolate_linear", 4), ("interpolate_cubic", 8))),
                     ("interpolate_linear", 16), ("interpolate_linear", 8), ("interpolate_linear", 16)),
        right=upscale(NFLAT, ("interpolate_linear", 8), ("interpolate_cubic", 8), ("b_spline_cubic", 4))),
    # domain_warp: constant offsets around an upscale (the game moves the
    # whole volume); varying offsets (truncated to whole blocks) of a
    # function with y and of one without (the game samples that at y 0)
    "new264/warp": op("add",
        left=op("domain_warp",
                input=upscale(NY, ("interpolate_linear", 8), ("interpolate_cubic", 8), ("interpolate_linear", 8)),
                offset_x=37.0, offset_y=-5.0, offset_z=-11.0),
        right=op("add",
            left=op("domain_warp", input=NY,
                    offset_x=op("mul", left=60.0, right=noise("testpack:plain", 0.5, 0.0)),
                    offset_y=op("mul", left=-9.5, right=noise("testpack:raw", 0.7, 0.3)),
                    offset_z=op("mul", left=45.0, right=noise("testpack:raw", 0.4, 0.0))),
            right=op("domain_warp", input=NFLAT,
                     offset_x=op("mul", left=-70.0, right=noise("testpack:plain", 0.2, 0.2)),
                     offset_y=13.0))),
    # slices of an upscale (the game samples a volume of one block at the
    # coordinate: off the grid of the cells here), and an upscale of a noise
    # whose scales and shifts have no y (sampled at y 0) with a cubic y
    "new264/slices": op("add",
        left=op("slice", axis="x", coordinate=777,
                input=upscale(NY, ("interpolate_linear", 8), ("interpolate_linear", 4), ("interpolate_cubic", 8))),
        right=op("add",
            left=op("slice", axis="y", coordinate=63,
                    input=upscale(NY, ("nearest_neighbor", 4), ("interpolate_cubic", 8), ("interpolate_cosine", 8))),
            right=upscale(op("noise", noise="testpack:plain", xz_scale=0.37, y_scale=0.0,
                             shift_x=op("mul", left=30.0, right=NFLAT)),
                          ("interpolate_linear", 8), ("interpolate_cubic", 8), ("b_spline_cubic", 8)))),
    # gradients along y between vertical anchors of every kind; the last one
    # resolves both ends to 64 (the game then takes 64 to 65)
    "new264/anchors": op("add",
        left=op("gradient", axis="y", from_coordinate={"above_bottom": 10}, to_coordinate={"below_top": 20},
                from_value=-1.0, to_value=1.0),
        right=op("add",
            left=op("gradient", axis="y", tiling="repeat", from_coordinate={"relative_to_sea_level": -10},
                    to_coordinate={"absolute": 100}, from_value=0.5, to_value=-0.5),
            right=op("gradient", axis="y", tiling="mirrored_repeat", from_coordinate=64,
                     to_coordinate={"absolute": 64}, from_value=0.2, to_value=-0.2))),
}

# (climate function, new function, weight)
TERMS = [
    ("temperature", "new264/modes", 0.06),
    ("vegetation", "new264/mixed", 0.07),
    ("continents", "new264/nested", 0.05),
    ("erosion", "new264/warp", 0.06),
    ("depth", "new264/anchors", 0.04),
    ("ridges", "new264/modes", -0.05),
    ("vegetation", "new264/slices", 0.05),
]


def quantize(v):
    """Climate.quantizeCoord(): (long) (value * 10000.0F), in float"""
    f = struct.unpack("f", struct.pack("f", v))[0]
    f = struct.unpack("f", struct.pack("f", f * 10000.0))[0]
    return int(f)


def separate_entries(dim):
    """26.4 refuses a biome list in which two entries of other biomes with
    the same offset overlap in all six parameters (Climate.ParameterList.
    validate()); the test pack's list has such entries: the later one gets
    an offset one step (0.0001) larger until it overlaps no earlier one."""
    src = dim.get("generator", {}).get("biome_source", {})
    if src.get("type") not in ("minecraft:multi_noise", "multi_noise") or "biomes" not in src:
        return 0
    keys = ["temperature", "humidity", "continentalness", "erosion", "depth", "weirdness"]

    def rng(v):
        return (quantize(v), quantize(v)) if not isinstance(v, list) else (quantize(v[0]), quantize(v[1]))

    def overlap(a, b):
        return a == b or max(a[0], b[0]) < min(a[1], b[1])

    done, moved = [], 0
    for e in src["biomes"]:
        par = e["parameters"]
        box = [rng(par[k]) for k in keys]
        while any(o == quantize(par.get("offset", 0.0)) and biome != e["biome"] and
                  all(overlap(box[k], other[k]) for k in range(6))
                  for biome, other, o in done):
            par["offset"] = round(par.get("offset", 0.0) + 0.0001, 4)
            moved += 1
        done.append((e["biome"], box, quantize(par.get("offset", 0.0))))
    return moved


def build():
    files = {}

    def put(path, obj):
        files[path] = json.dumps(obj, indent=2, sort_keys=True) + "\n"

    for root, _, names in os.walk(SRC):
        for name in sorted(names):
            full = os.path.join(root, name)
            rel = os.path.relpath(full, SRC).replace(os.sep, "/")
            if rel == "pack.mcmeta":
                continue
            with open(full) as f:
                obj = json.load(f)
            obj = convert(obj)
            if "/worldgen/noise_settings/" in rel:
                obj.pop("default_block", None)
            if "/dimension/" in rel and "/dimension_type/" not in rel:
                separate_entries(obj)
            put(rel, obj)

    put("pack.mcmeta", {
        "pack": {
            "description": "Seed Atlas worldgen test pack in the format of 26.4",
            "min_format": [129, 0],
            "max_format": 129,
        },
        "overlays": {"entries": [
            {"directory": "overlay_26a", "min_format": [129, 0], "max_format": [129, 0]},
            {"directory": "overlay_26b", "min_format": [129, 1], "max_format": 129},
        ]},
    })

    for name, fn in NEW_FUNCTIONS.items():
        put("data/testpack/worldgen/density_function/%s.json" % name, fn)
    for climate, fn, weight in TERMS:
        path = "data/testpack/worldgen/density_function/climate/%s.json" % climate
        if path not in files:
            raise SystemExit("no climate function " + path)
        put(path, op("add", left=json.loads(files[path]),
                     right=op("mul", left=weight, right="testpack:" + fn)))
    return files


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args()
    files = build()
    if args.check:
        bad = 0
        for path, text in files.items():
            p = os.path.join(DST, path)
            if not os.path.isfile(p) or open(p).read() != text:
                print("differs: " + path)
                bad += 1
        for root, _, names in os.walk(DST):
            for name in names:
                rel = os.path.relpath(os.path.join(root, name), DST).replace(os.sep, "/")
                if rel not in files:
                    print("extra: " + rel)
                    bad += 1
        sys.exit(1 if bad else 0)
    if os.path.isdir(DST):
        shutil.rmtree(DST)
    for path, text in files.items():
        p = os.path.join(DST, path)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w") as f:
            f.write(text)
    print("wrote %d files to %s" % (len(files), DST))


if __name__ == "__main__":
    main()
