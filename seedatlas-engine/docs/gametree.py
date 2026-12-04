"""Writes the climate R-tree of the game for a biome parameter list as a C table.

    python3 docs/gametree.py NAME LIST > tables/gtreeNAME.h

LIST is the overworld parameter list of OverworldBiomeBuilder in list order, as
tools/biome-reference/BiomeDump.java prints it from a server jar:
"<index> <biome> t0 t1 h0 h1 c0 c1 e0 e1 d0 d1 w0 w1 offset".

The tree is built as Climate.RTree.create() does (19 children per node from
26.3 on): the port of src/datapack/dpclimate.cpp (checked against the game's
bytecode), so that the search of the engine (biomenoise.c, gt_search()) visits
the leaves in the game's order and resolves exact ties as the game does. The
nodes are stored breadth first, the children of a node contiguous; a leaf
holds the engine's biome id instead of a first child.

26.4 changed Climate.Parameter.distance() to half-open ranges: a value at the
upper bound is 1 outside (target - max + 1), also for the boxes of the inner
nodes, which use the same function. The table stores the upper bounds that
way (max - 1), so that the search can compare closed ranges. (The tree is
built from the ranges as they are, like the game.)

The table also lists the leaf of every entry in list order (gtreeNAME_order),
for the datapack generator, which builds its own tree from the list in the
game's order (src/datapack/dpnative.cpp).
"""
HALF_OPEN = True
import math
import sys

sys.path.insert(0, __import__("os").path.dirname(__file__))
ARITY = 19
DIMS = 7  # six parameters and the offset

# engine biome ids (biomes.h) of the names in the list
IDS = {}


def biome_ids():
    import re
    src = open(__import__("os").path.join(__import__("os").path.dirname(__file__), "..", "biomes.h")).read()
    body = src[src.index("enum BiomeID"):]
    body = body[:body.index("};")]
    val = {}
    cur = -1
    for line in body.splitlines():
        line = line.split("//")[0].strip().rstrip(",")
        if not line or line.startswith("enum") or line == "{":
            continue
        for part in line.split(","):
            part = part.strip()
            if not part:
                continue
            if "=" in part:
                k, v = [x.strip() for x in part.split("=")]
                # a number or an expression of earlier names ("plains+128")
                cur = int(v, 0) if re.match(r"^-?(0x)?[0-9a-fA-F]+$", v) else \
                    eval(v, {"__builtins__": {}}, dict(val))
            else:
                k = part
                cur += 1
            val[k] = cur
    return val


class Node:
    __slots__ = ("lo", "hi", "children", "biome")

    def __init__(self, lo, hi, children=None, biome=-1):
        self.lo, self.hi, self.children, self.biome = lo, hi, children or [], biome


def centre(n, d, absolute):
    c = n.lo[d] + n.hi[d]
    c = int(c / 2)  # truncating, like Java
    return abs(c) if absolute else c


def sort_nodes(nodes, dim, absolute):
    nodes.sort(key=lambda n: tuple(centre(n, (dim + i) % DIMS, absolute) for i in range(DIMS)))


def subtree(children):
    lo = [min(c.lo[d] for c in children) for d in range(DIMS)]
    hi = [max(c.hi[d] for c in children) for d in range(DIMS)]
    return Node(lo, hi, list(children))


def bucketize(nodes):
    e = math.floor(math.log(len(nodes) - 0.01) / math.log(ARITY))
    n = ARITY ** int(e)
    buckets, cur = [], []
    for node in nodes:
        cur.append(node)
        if len(cur) >= n:
            buckets.append(subtree(cur))
            cur = []
    if cur:
        buckets.append(subtree(cur))
    return buckets


def cost(n):
    return sum(abs(n.hi[d] - n.lo[d]) for d in range(DIMS))


def build(nodes):
    if len(nodes) == 1:
        return nodes[0]
    if len(nodes) <= ARITY:
        nodes.sort(key=lambda n: sum(centre(n, d, True) for d in range(DIMS)))
        return subtree(nodes)
    best, best_dim, best_buckets = None, -1, None
    for d in range(DIMS):
        sort_nodes(nodes, d, False)  # each sort starts from the order before
        buckets = bucketize(nodes)
        c = sum(cost(b) for b in buckets)
        if best is None or best > c:
            best, best_dim, best_buckets = c, d, buckets
    sort_nodes(best_buckets, best_dim, True)
    return subtree([build(b.children) for b in best_buckets])


def main():
    name, path = sys.argv[1], sys.argv[2]
    ids = biome_ids()
    leaves = []
    for line in open(path):
        p = line.split()
        if len(p) != 15:
            continue
        v = [int(x) for x in p[2:]]
        lo = [v[0], v[2], v[4], v[6], v[8], v[10], v[12]]
        hi = [v[1], v[3], v[5], v[7], v[9], v[11], v[12]]
        if p[1] not in ids:
            raise SystemExit("unknown biome %s" % p[1])
        leaves.append(Node(lo, hi, biome=ids[p[1]]))
    assert all(n.lo[6] == 0 and n.hi[6] == 0 for n in leaves), "offsets other than 0"
    listed = list(leaves)   # (build() sorts the list it gets)
    root = build(leaves)
    flat, i = [root], 0
    out = []
    while i < len(flat):
        n = flat[i]
        i += 1
        if n.children:
            first = len(flat)
            flat.extend(n.children)
            out.append((n, first, len(n.children)))
        else:
            out.append((n, n.biome, 0))
    print("// Generated by docs/gametree.py from the parameter list of OverworldBiomeBuilder:")
    print("// the climate R-tree of the game (%d children per node), breadth first. A row is" % ARITY)
    print("// the box (t, h, c, e, d, w as lo, hi; hi is the game's upper bound - 1: 26.4")
    print("// measures half-open ranges) and for an inner node its first child and")
    print("// the number of children, for a leaf its biome id and 0.")
    print("#include <inttypes.h>")
    print()
    print("static const int16_t gtree%s_box[][12] =\n{" % name)
    for n, _, _ in out:
        print("    {%s}," % ",".join("%d,%d" % (n.lo[d], n.hi[d] - (1 if HALF_OPEN else 0))
                                     for d in range(6)))
    print("};\n")
    print("static const uint16_t gtree%s_link[][2] =\n{" % name)
    for k in range(0, len(out), 8):
        print("    " + "".join("{%d,%d}," % (f, c) for _, f, c in out[k:k + 8]))
    print("};")
    # the leaf (row) of every entry of the list, in list order
    row = {id(n): k for k, (n, _, _) in enumerate(out)}
    order = [row[id(n)] for n in listed]
    print("\nstatic const uint16_t gtree%s_order[%d] =\n{" % (name, len(order)))
    for k in range(0, len(order), 16):
        print("    " + ", ".join("%d" % v for v in order[k:k + 16]) + ",")
    print("};")


main()
