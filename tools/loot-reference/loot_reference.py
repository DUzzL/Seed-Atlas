#!/usr/bin/env python3
"""Reference data for the loot analysis, produced by a real vanilla server.

Two kinds of data, both from the official Mojang server jar:

  contents  The items vanilla puts into a container for a loot table and a
            loot table seed. Barrels with LootTable and LootTableSeed are
            placed with /setblock, unpacked with 'execute if items' (vanilla
            fills the container the moment a slot is read) and read back from
            the region files.
            Lines:  T <table> <seed> <n>          (n = filled slots)
            Tables of chests/ and barrels/ in barrels, dispensers/ in
            dispensers (9 slots), pots/ in decorated pots (1 slot).
                    I <slot> <item> <count> <components as JSON>

  chests    The loot table seeds that world generation gives the containers
            of structures. Structures are found with /locate, all chunks of
            the structure's bounding box are force-loaded, and every block
            entity with a LootTable is read from the region files (never
            opened, so the seed is still there).
            Lines:  S <structure> <startChunkX> <startChunkZ> <x0 y0 z0 x1 y1 z1>
                    C <x> <y> <z> <block> <table> <seed>
                    E <x> <y> <z> <entity> <table> <seed>   (chest minecarts)
                    P <piece id> <x0 y0 z0 x1 y1 z1> <orientation> <depth>
                    Q <element> <x> <y> <z> <rotation>   (jigsaw pieces: template
                      id, feature:<id>, list:<first template> or empty)

  items     (26.1+ only, unobfuscated jars) The item properties the game keeps
            in code: maximum stack size, enchantability, maximum damage, as
            the running server reports them (ItemDump.java). Input of
            gen_lootitems.py, which writes src/loot/lootitems.cpp.
            Lines:  ITEMDUMP <id> <stack size> <enchantable> <max damage>

Starting a server requires accepting Mojang's EULA (--accept-eula).
Uses the helpers of tools/portal-reference (server control, region reader).
"""

import argparse
import json
import os
import random
import re
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "portal-reference"))

from mcserver import Server, write_properties, remove_world, require_eula  # noqa: E402
import mcworld  # noqa: E402
from portal_reference import obtain_jar, prepare_server_dir, sha1_of, version_label  # noqa: E402

LEVEL = "lootworld"
MARK_RE = re.compile(r"\[(?:Server|Rcon|@)\] LOOTMARK (\d+)")
LOCATE_RE = re.compile(r"nearest (?:minecraft:)?([a-z_]+) is at \[(-?\d+), [^,]+, (-?\d+)\]")
LOADED_RE = re.compile(r"Test (passed|failed)|(not loaded)")
CONTAINERS = ("minecraft:chest", "minecraft:trapped_chest", "minecraft:barrel", "minecraft:shulker_box",
              "minecraft:dispenser", "minecraft:dropper", "minecraft:hopper", "minecraft:decorated_pot")


def log(*a):
    print(time.strftime("%H:%M:%S"), *a, flush=True)


class Sync:
    """Waits until the server has run all commands sent so far."""

    def __init__(self, srv):
        self.srv = srv
        self.n = 0

    def __call__(self, timeout=600):
        self.n += 1
        self.srv.command("say LOOTMARK %d" % self.n, re.compile(r"LOOTMARK %d\b" % self.n), timeout)


def dim_prefix(dim):
    return "" if dim == "minecraft:overworld" else "execute in %s run " % dim


def region_dir(server_dir, dim):
    name = dim.split(":")[1]
    old = {"overworld": "region", "the_end": os.path.join("DIM1", "region"),
           "the_nether": os.path.join("DIM-1", "region")}[name]
    for p in (os.path.join(server_dir, LEVEL, "dimensions", "minecraft", name, "region"),
              os.path.join(server_dir, LEVEL, old)):
        if os.path.isdir(p):
            return p
    raise RuntimeError("no region dir for %s" % dim)


def wait_loaded(srv, dim, chunks, timeout=1800):
    end = time.time() + timeout
    pending = list(chunks)
    while pending:
        if time.time() > end:
            raise TimeoutError("chunks not loaded: %s" % pending[:5])
        still = []
        for cx, cz in pending:
            m = srv.command("%sexecute unless block %d 64 %d minecraft:structure_void"
                            % (dim_prefix(dim), cx * 16, cz * 16), LOADED_RE, 300)
            if m.group(1) != "passed":
                still.append((cx, cz))
        pending = still
        if pending:
            time.sleep(2)


def forceload(srv, dim, chunks, add=True):
    for cx, cz in chunks:
        srv.send("%sforceload %s %d %d" % (dim_prefix(dim), "add" if add else "remove", cx * 16, cz * 16))
    if add:
        wait_loaded(srv, dim, chunks)


def server_for(args):
    work = os.path.abspath(args.work)
    os.makedirs(work, exist_ok=True)
    jar = obtain_jar(args.mc, work, args.jar)
    sdir, cmd, _ = prepare_server_dir(args.mc, work, jar, args.java, args.heap, name="loot-%s" % args.mc)
    return sdir, cmd, sha1_of(jar)


def components_json(item):
    comp = item.get("components")
    if not comp:
        # 1.20.5+ stores components; tag only for safety
        comp = item.get("tag", {})
    return json.dumps(comp, sort_keys=True, separators=(",", ":"), default=str)


# ----------------------------------------------------------------- contents

def table_list(sdir):
    """All loot tables of structure containers of the server's own data."""
    import zipfile
    names = []
    for root, _, files in os.walk(os.path.join(sdir, "versions")):
        for f in files:
            if f.endswith(".jar"):
                with zipfile.ZipFile(os.path.join(root, f)) as z:
                    for n in z.namelist():
                        m = re.match(r"data/minecraft/loot_tables?/((?:chests|dispensers|pots|barrels)/.+)\.json$", n)
                        if m:
                            names.append("minecraft:" + m.group(1))
    return sorted(set(names))


def container_block(table):
    """The container a table is tested in: its own kind of container (the
    number of slots changes how LootTable.fill spreads the items)."""
    if "dispensers/" in table:
        return "minecraft:dispenser"
    if "pots/" in table:
        return "minecraft:decorated_pot"
    return "minecraft:barrel"


def loot_seeds(table, n):
    """Deterministic loot table seeds for a table: a few fixed ones, then
    pseudo-random 64-bit values (never 0, which means 'random')."""
    fixed = [1, -1, 470243928805, 2 ** 47, -(2 ** 63)]
    rng = random.Random("seed-atlas-loot:" + table)
    out = fixed[:min(n, len(fixed))]
    while len(out) < n:
        v = rng.getrandbits(64) - 2 ** 63
        if v != 0:
            out.append(v)
    return out


def run_contents(args):
    sdir, cmd, jsha = server_for(args)
    tables = args.tables.split(",") if args.tables else table_list(sdir)
    jobs = [(t, s) for t in tables for s in loot_seeds(t, args.per_table)]
    log("contents: %d tables, %d containers" % (len(tables), len(jobs)))
    remove_world(sdir, LEVEL)
    write_properties(sdir, 1, LEVEL, args.port, "minecraft:flat")
    # barrels on a grid two blocks apart, 8x8 chunks around the origin
    span = 128
    positions = [(x, y, z) for y in range(100, 300, 2) for z in range(0, span, 2) for x in range(0, span, 2)]
    if len(jobs) > len(positions):
        raise SystemExit("too many containers for one world (%d > %d)" % (len(jobs), len(positions)))
    chunks = [(cx, cz) for cx in range(span // 16) for cz in range(span // 16)]
    placed = {}
    logf = open(os.path.join(args.work, "server-loot-%s.log" % args.mc), "a")
    with Server(sdir, cmd, logf) as srv:
        sync = Sync(srv)
        forceload(srv, "minecraft:overworld", chunks)
        for i, (t, s) in enumerate(jobs):
            x, y, z = positions[i]
            srv.send('setblock %d %d %d %s{LootTable:"%s",LootTableSeed:%dL} replace'
                     % (x, y, z, container_block(t), t, s))
            srv.send("execute if items block %d %d %d container.* *" % (x, y, z))
            placed[(x, y, z)] = (t, s)
            if i % 500 == 499:
                sync()
        sync()
        srv.save_flush()
    world = mcworld.World(region_dir(sdir, "minecraft:overworld"))
    found = {}
    for cx, cz in chunks:
        ch = world.chunk(cx, cz)
        for be in ch.get("block_entities", []):
            p = (be["x"], be["y"], be["z"])
            if p in placed:
                if "LootTable" in be:
                    raise RuntimeError("container at %s was not unpacked" % (p,))
                items = be.get("Items", [])
                if "item" in be:    # decorated pot: one item
                    items = [dict(be["item"], Slot=0)]
                found[p] = items
    out = os.path.join(args.out, "contents_%s.txt" % args.mc)
    with open(out, "w") as f:
        f.write("# loot table contents from the official %s server jar (sha1 %s)\n" % (version_label(args.mc), jsha))
        f.write("# T <table> <seed> <filled slots>; I <slot> <item> <count> <components>\n")
        for p, (t, s) in placed.items():
            items = found.get(p)
            if items is None:
                raise RuntimeError("container at %s missing" % (p,))
            items = sorted(items, key=lambda it: it["Slot"])
            f.write("T %s %d %d\n" % (t, s, len(items)))
            for it in items:
                f.write("I %d %s %d %s\n" % (it["Slot"], it["id"], it.get("count", it.get("Count", 1)),
                                             components_json(it)))
    log("wrote", out)


# ------------------------------------------------------------------- chests

OVERWORLD_ORIGINS = [(0, 0), (3000, 0), (-3000, 0), (0, 3000), (0, -3000)]
NETHER_ORIGINS = [(0, 0), (400, 0), (-400, 0), (0, 400), (0, -400)]
END_ORIGINS = [(1500, 0), (-1500, 0), (0, 1500), (0, -1500), (2500, 2500)]

STRUCTURES = {
    # id: (dimension, locate origins)
    "stronghold": ("minecraft:overworld", OVERWORLD_ORIGINS),
    "end_city": ("minecraft:the_end", END_ORIGINS),
}
for _s in ("desert_pyramid", "jungle_pyramid", "igloo", "shipwreck", "shipwreck_beached", "ocean_ruin_cold",
           "ocean_ruin_warm", "buried_treasure", "ruined_portal", "ruined_portal_desert", "ruined_portal_jungle",
           "ruined_portal_swamp", "ruined_portal_mountain", "ruined_portal_ocean", "pillager_outpost", "mansion",
           "village_plains", "village_desert", "village_savanna", "village_snowy", "village_taiga", "mineshaft",
           "mineshaft_mesa", "trial_chambers", "ancient_city"):
    STRUCTURES[_s] = ("minecraft:overworld", OVERWORLD_ORIGINS)
for _s in ("forest", "birch_forest", "taiga", "savanna", "swamp", "meadow", "flower_forest", "snowy_taiga"):
    STRUCTURES["abandoned_camp_" + _s] = ("minecraft:overworld", OVERWORLD_ORIGINS)
for _s in ("fortress", "bastion_remnant", "ruined_portal_nether"):
    STRUCTURES[_s] = ("minecraft:the_nether", NETHER_ORIGINS)
GROUPS = {
    "all": [s for s in STRUCTURES if s not in ("stronghold", "end_city") and not s.startswith("abandoned_camp")],
    "abandoned_camps": [s for s in STRUCTURES if s.startswith("abandoned_camp")],    # 26.3+
}


def read_start(world, sid, cx, cz):
    ch = world.chunk(cx, cz)
    st = mcworld.structure_starts(ch).get("minecraft:" + sid)
    if not st or st.get("id") == "INVALID":
        return None
    return st


def bbox_of(st):
    bbs = [c["BB"] for c in st["Children"]]
    return [min(b[0] for b in bbs), min(b[1] for b in bbs), min(b[2] for b in bbs),
            max(b[3] for b in bbs), max(b[4] for b in bbs), max(b[5] for b in bbs)]


def entity_dir(region):
    return os.path.join(os.path.dirname(region), "entities")


def piece_line(c):
    """The pool element, position and rotation of a jigsaw piece of the start
    NBT ("<element> <x> <y> <z> <rotation>"), None for other pieces. The
    element is the template id, or feature:<id>, list:<first template>,
    empty."""
    if c.get("id") != "minecraft:jigsaw":
        return None
    pe = c.get("pool_element", {})
    kind = pe.get("element_type", "")
    if "single" in kind:
        el = pe.get("location", "")
    elif "feature" in kind:
        el = "feature:" + str(pe.get("feature", ""))
    elif "list" in kind:
        first = (pe.get("elements") or [{}])[0]
        el = "list:" + str(first.get("location", ""))
    else:
        el = "empty"
    return "%s %d %d %d %s" % (el, c.get("PosX", 0), c.get("PosY", 0), c.get("PosZ", 0), str(c.get("rotation", "")).lower())


def locate(srv, dim, sid, origins, timeout=900):
    starts = []
    for ox, oz in origins:
        m = srv.command("%sexecute positioned %d 0 %d run locate structure minecraft:%s"
                        % (dim_prefix(dim), ox, oz, sid),
                        re.compile(r"nearest|Could not find"), timeout)
        m2 = LOCATE_RE.search(m.string)
        if not m2:
            continue
        c = (int(m2.group(2)) >> 4, int(m2.group(3)) >> 4)
        if c not in starts:
            starts.append(c)
    return starts


def run_chests(args):
    sdir, cmd, jsha = server_for(args)
    names = []
    for s in args.structure.split(","):
        names += GROUPS.get(s, [s])
    for s in names:
        if s not in STRUCTURES:
            raise SystemExit("unknown structure %s" % s)
    seeds = [int(s) for s in args.seeds.split(",")]
    logf = open(os.path.join(args.work, "server-loot-%s.log" % args.mc), "a")
    files = {}
    for s in names:
        f = open(os.path.join(args.out, "chests_%s_%s.txt" % (s, args.mc)), "w")
        f.write("# structure containers from the official %s server jar (sha1 %s)\n" % (version_label(args.mc), jsha))
        f.write("# W <world seed>; S <structure> <start chunk x z> <bbox>; P <piece> <bbox> <O> <GD>; "
                "Q <element> <x y z> <rotation> (jigsaw pieces); C <x y z> <block> <table> <loot seed>; "
                "E <x y z> <entity> <table> <loot seed>\n")
        files[s] = f
    for seed in seeds:
        log("seed", seed)
        remove_world(sdir, LEVEL)
        write_properties(sdir, seed, LEVEL, args.port)
        with Server(sdir, cmd, logf) as srv:
            for sid in names:
                dim, origins = STRUCTURES[sid]
                f = files[sid]
                f.write("W %d\n" % seed)
                starts = locate(srv, dim, sid, origins[:args.per_seed])
                for cx, cz in starts:
                    forceload(srv, dim, [(cx, cz)])
                srv.save_flush()
                world = mcworld.World(region_dir(sdir, dim))
                found = []
                for cx, cz in starts:
                    st = read_start(world, sid, cx, cz)
                    if st is None:
                        log("  no %s start at" % sid, cx, cz)
                        continue
                    bb = bbox_of(st)
                    chunks = [(x, z) for x in range(bb[0] >> 4, (bb[3] >> 4) + 1)
                              for z in range(bb[2] >> 4, (bb[5] >> 4) + 1)]
                    forceload(srv, dim, chunks)
                    found.append((cx, cz, st, bb, chunks))
                srv.save_flush()
                reg = region_dir(sdir, dim)
                world = mcworld.World(reg)
                ents = mcworld.World(entity_dir(reg))
                for cx, cz, st, bb, chunks in found:
                    f.write("S %s %d %d %s\n" % (sid, cx, cz, " ".join(map(str, bb))))
                    for c in st["Children"]:
                        f.write("P %s %s %d %d\n" % (c["id"], " ".join(map(str, c["BB"])), c.get("O", -1),
                                                     c.get("GD", -1)))
                        q = piece_line(c)
                        if q:
                            f.write("Q %s\n" % q)
                    n = 0
                    for x, z in chunks:
                        ch = world.chunk(x, z)
                        if mcworld.chunk_status(ch) not in ("minecraft:full", "full"):
                            raise RuntimeError("chunk %d %d not full" % (x, z))
                        for be in ch.get("block_entities", []):
                            if "LootTable" in be:
                                f.write("C %d %d %d %s %s %d\n" % (be["x"], be["y"], be["z"], be["id"],
                                                                  be["LootTable"], be.get("LootTableSeed", 0)))
                                n += 1
                        ech = ents.chunk(x, z)
                        for e in (ech or {}).get("Entities", []):
                            if "LootTable" in e:
                                p = e["Pos"]
                                f.write("E %d %d %d %s %s %d\n" % (int(p[0] // 1), int(p[1] // 1), int(p[2] // 1),
                                                                  e["id"], e["LootTable"], e.get("LootTableSeed", 0)))
                                n += 1
                    log("  %s at chunk %d %d: %d pieces, %d containers"
                        % (sid, cx, cz, len(st["Children"]), n))
                    forceload(srv, dim, chunks, add=False)
                f.flush()
    for f in files.values():
        f.close()
    log("done")


def run_items(args):
    import subprocess
    import zipfile
    sdir, cmd, jsha = server_for(args)
    with zipfile.ZipFile(os.path.join(sdir, "server.jar")) as z:
        cp = z.read("META-INF/classpath-joined").decode().strip().split(";")
    full_cp = ":".join(os.path.join(sdir, c) for c in cp)
    out_dir = os.path.join(os.path.abspath(args.work), "itemdump-%s" % args.mc)
    os.makedirs(out_dir, exist_ok=True)
    subprocess.run(["javac", "-d", out_dir, "-cp", full_cp, os.path.join(HERE, "ItemDump.java")], check=True)
    remove_world(sdir, LEVEL)
    write_properties(sdir, 1, LEVEL, args.port, "minecraft:flat")
    res = subprocess.run([args.java, "--add-opens", "java.base/java.lang=ALL-UNNAMED", "-cp",
                          out_dir + ":" + full_cp, "ItemDump", "--nogui"], cwd=sdir,
                         stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=1800)
    lines = [l for l in res.stdout.splitlines() if l.startswith("ITEMDUMP ")]
    if not lines or lines[-1] != "ITEMDUMP END":
        raise SystemExit("ItemDump failed, see %s" % sdir)
    out = os.path.join(args.out, "items_%s.txt" % args.mc)
    with open(out, "w") as f:
        f.write("# item properties from the official %s server jar (sha1 %s)\n" % (version_label(args.mc), jsha))
        f.write("\n".join(lines[:-1]) + "\n")
    log("wrote", out)


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="mode", required=True)
    for name in ("contents", "chests", "items"):
        p = sub.add_parser(name)
        p.add_argument("--mc", required=True)
        p.add_argument("--work", required=True, help="scratch dir for jars, server and worlds")
        p.add_argument("--jar", help="official server jar (verified by sha1)")
        p.add_argument("--java", default="java")
        p.add_argument("--heap", default="6G")
        p.add_argument("--port", type=int, default=25781)
        p.add_argument("--out", default=os.path.join(HERE, "data"))
        p.add_argument("--accept-eula", action="store_true",
                       help="you accept Mojang's EULA (https://aka.ms/MinecraftEULA)")
        if name == "contents":
            p.add_argument("--tables", help="comma separated ids (default: every chests/ table)")
            p.add_argument("--per-table", type=int, default=40)
        elif name == "chests":
            p.add_argument("--structure", required=True, help="comma separated ids or groups (all)")
            p.add_argument("--seeds", required=True, help="comma separated world seeds")
            p.add_argument("--per-seed", type=int, default=3, help="structures per seed")
    args = ap.parse_args()
    require_eula(args.accept_eula)
    os.makedirs(args.out, exist_ok=True)
    if args.mode == "contents":
        run_contents(args)
    elif args.mode == "chests":
        run_chests(args)
    else:
        run_items(args)


if __name__ == "__main__":
    main()
