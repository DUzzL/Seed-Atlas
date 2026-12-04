#!/usr/bin/env python3
"""Writes src/loot/lootitems.cpp from an items_<mc>.txt of loot_reference.py items.

Usage: gen_lootitems.py data/items_26.3.txt > ../../src/loot/lootitems.cpp
"""
import sys

rows = []
version = "?"
for line in open(sys.argv[1]):
    if line.startswith("# item properties from the official "):
        version = line.split()[6]
    p = line.split()
    if len(p) != 5 or p[0] != "ITEMDUMP":
        continue
    i, s, e, d = p[1], int(p[2]), int(p[3]), int(p[4])
    if s != 64 or e or d:
        rows.append((i.split(":")[1], s, e, d))
rows.sort()
print("""// Item properties that loot generation depends on but that the game keeps in
// code, not in its data files: the maximum stack size, the enchantability
// (enchantable component) and the maximum damage. Only items that differ from
// the default (stack size 64, not enchantable, no damage) are listed.
//
// Generated from the %s server with tools/loot-reference (loot_reference.py
// items, gen_lootitems.py); older versions use the same values (checked
// against their servers with loot_reference.py contents, see
// tools/loot-reference/README.md).

#include "lootinternal.h"

#include <cstring>

namespace loot
{

namespace
{
struct Row { const char *id; unsigned char stack, enchantable; unsigned short damage; };

// sorted by id (without namespace)
const Row rows[] = {""" % version)
for r in rows:
    print('    {"%s", %d, %d, %d},' % r)
print("""};
} // namespace

ItemProps codeItemProps(const QString& id)
{
    ItemProps p;
    if (!id.startsWith(QLatin1String("minecraft:")))
        return p;
    const QByteArray key = id.mid(10).toLatin1();
    size_t lo = 0, hi = sizeof(rows) / sizeof(rows[0]);
    while (lo < hi)
    {
        size_t mid = (lo + hi) / 2;
        int c = std::strcmp(rows[mid].id, key.constData());
        if (c == 0)
        {
            p.stack = rows[mid].stack;
            p.enchantable = rows[mid].enchantable;
            p.maxDamage = rows[mid].damage;
            break;
        }
        if (c < 0)
            lo = mid + 1;
        else
            hi = mid;
    }
    return p;
}

} // namespace loot""")
