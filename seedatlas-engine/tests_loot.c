/* The structure layouts behind the loot analysis (src/loot) against vanilla
 * reference data (tools/loot-reference/data, see the README there):
 *
 *  - End cities: getEndCityPieces() gives every piece of every reference city
 *    with the bounding box and in the order of the server's structure start.
 *  - Nether fortresses: getFortressPiecesWithChests() gives a chest to exactly
 *    the corridor turns where the server has one (x and z; the height comes
 *    from a later draw of the game).
 *  - Strongholds: getStrongholdChests() finds every stronghold chest of the
 *    server at its position with its loot table; the loot seeds of
 *    getStrongholdChestLootSeed() are estimates (caves make the server skip
 *    draws), so only their share of matches is checked.
 *  - The depth bound of getBiomeDepthFloor() that the loot search uses for
 *    ancient cities (deep dark): 1.05 in every version, none for surface
 *    biomes; and no deep dark below it at random positions (no reference
 *    data needed).
 *
 * Usage: ./test-loot ../tools/loot-reference/data
 */

#include "finders.h"
#include "biomenoise.h"
#include "generator.h"
#include "strongholds.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the app defines this one (STRUCT_CONFIG_OVERRIDE) */
#ifdef STRUCT_CONFIG_OVERRIDE
int getStructureConfig_override(int stype, int mc, StructureConfig *sconf)
{
    return getStructureConfig(stype, mc, sconf);
}
#endif

static int failures = 0;

static int versionOf(const char *file)
{
    const char *p = strrchr(file, '_');
    char v[32];
    if (!p)
        return MC_UNDEF;
    snprintf(v, sizeof(v), "%s", p + 1);
    char *dot = strstr(v, ".txt");
    if (dot)
        *dot = 0;
    return str2mc(v);
}

static void testEndCities(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f)
    {
        printf("FAIL cannot read %s\n", path);
        failures++;
        return;
    }
    static Piece pieces[END_CITY_PIECES_MAX];
    char line[512];
    long long seed = 0;
    int n = 0, k = 0, y0 = 0, have = 0, cities = 0, bad = 0, cx = 0, cz = 0, cityBad = 0;
    while (fgets(line, sizeof(line), f))
    {
        int b[6];
        if (sscanf(line, "W %lld", &seed) == 1)
            continue;
        if (sscanf(line, "S end_city %d %d", &cx, &cz) == 2)
        {
            if (have && (cityBad || k != n))
                bad++;
            n = getEndCityPieces(pieces, (uint64_t) seed, cx, cz);
            k = 0;
            have = 1;
            cityBad = 0;
            cities++;
            continue;
        }
        if (sscanf(line, "P %*s %d %d %d %d %d %d", b, b+1, b+2, b+3, b+4, b+5) == 6)
        {
            if (k == 0)
                y0 = b[1];  /* the base floor starts at the start height */
            if (k >= n)
                cityBad = 1;
            else
            {
                const Piece *p = &pieces[k];
                if (p->bb0.x != b[0] || p->bb0.y + y0 != b[1] || p->bb0.z != b[2] ||
                    p->bb1.x != b[3] || p->bb1.y + y0 != b[4] || p->bb1.z != b[5])
                {
                    if (!cityBad)
                        printf("  seed %lld city %d %d: piece %d (%s) differs\n", seed, cx, cz, k, p->name);
                    cityBad = 1;
                }
            }
            k++;
        }
    }
    if (have && (cityBad || k != n))
        bad++;
    fclose(f);
    printf("%s %s: %d End cities, %d with other pieces\n", bad ? "FAIL" : "ok  ", path, cities, bad);
    if (bad || !cities)
        failures++;
}

static void testStrongholds(const char *path, int mc)
{
    static const char *tables[] = {
        "minecraft:chests/stronghold_corridor",
        "minecraft:chests/stronghold_crossing",
        "minecraft:chests/stronghold_library",
    };
    FILE *f = fopen(path, "r");
    if (!f)
    {
        printf("FAIL cannot read %s\n", path);
        failures++;
        return;
    }
    static Stronghold sh;
    static StrongholdChest chests[256];
    char line[512];
    long long seed = 0;
    int n = 0, cx, cz, total = 0, same = 0, missing = 0, structures = 0;
    while (fgets(line, sizeof(line), f))
    {
        int x, y, z;
        char block[64], table[128];
        long long ls;
        if (sscanf(line, "W %lld", &seed) == 1)
            continue;
        if (sscanf(line, "S stronghold %d %d", &cx, &cz) == 2)
        {
            n = getStrongholdLayout(&sh, mc, (uint64_t) seed, cx, cz) ? getStrongholdChests(&sh, chests, 256) : 0;
            structures++;
            continue;
        }
        if (sscanf(line, "C %d %d %d %63s %127s %lld", &x, &y, &z, block, table, &ls) != 6)
            continue;
        int t = -1, i;
        for (i = 0; i < 3; i++)
            if (!strcmp(table, tables[i]))
                t = i;
        if (t < 0)
            continue;   /* a chest of another structure in the bounding box */
        total++;
        for (i = 0; i < n; i++)
            if (chests[i].pos.x == x && chests[i].pos.y == y && chests[i].pos.z == z && chests[i].table == t)
                break;
        if (i == n)
        {
            printf("  seed %lld: no %s chest at %d %d %d\n", seed, table, x, y, z);
            missing++;
            continue;
        }
        same += getStrongholdChestLootSeed(mc, (uint64_t) seed, &chests[i]) == ls;
    }
    fclose(f);
    /* the share of exact loot seeds was 73% to 82% in the reference worlds */
    int ok = total > 0 && missing == 0 && same * 100 >= total * 65;
    printf("%s %s: %d strongholds, %d chests found, %d missing, loot seed the same for %d (%d%%)\n",
        ok ? "ok  " : "FAIL", path, structures, total - missing, missing, same,
        total ? same * 100 / total : 0);
    if (!ok)
        failures++;
}

/* The x, z of a fortress corridor turn's chest (StructurePiece.getWorldX/Z
 * of (1, 2, 3) right, (3, 2, 3) left), engine facing 0 north .. 3 west. */
static void fortressChestXZ(const Piece *p, int *x, int *z)
{
    int px = p->type == CORRIDOR_TURN_RIGHT ? 1 : 3, pz = 3;
    switch (p->rot)
    {
    case 0: *x = p->bb0.x + px; *z = p->bb1.z - pz; break;
    case 2: *x = p->bb0.x + px; *z = p->bb0.z + pz; break;
    case 3: *x = p->bb1.x - pz; *z = p->bb0.z + px; break;
    default: *x = p->bb0.x + pz; *z = p->bb0.z + px; break;
    }
}

/* Every chest of every reference fortress is a corridor turn with a chest of
 * getFortressPiecesWithChests(), and no such turn is without one. */
static void testFortresses(const char *path, int mc)
{
    FILE *f = fopen(path, "r");
    if (!f)
    {
        printf("FAIL cannot read %s\n", path);
        failures++;
        return;
    }
    static Piece pieces[4096];
    static uint8_t chest[4096];
    static int used[4096];
    char line[512];
    long long seed = 0;
    int n = 0, cx, cz, total = 0, found = 0, structures = 0, unused = 0;
    while (fgets(line, sizeof(line), f))
    {
        int x, y, z;
        char block[64], table[128];
        long long ls;
        if (sscanf(line, "W %lld", &seed) == 1)
            continue;
        if (sscanf(line, "S fortress %d %d", &cx, &cz) == 2)
        {
            for (int i = 0; i < n; i++)
                unused += chest[i] && !used[i];
            n = getFortressPiecesWithChests(pieces, chest, 4096, mc, (uint64_t) seed, cx, cz);
            memset(used, 0, sizeof(used));
            structures++;
            continue;
        }
        if (sscanf(line, "C %d %d %d %63s %127s %lld", &x, &y, &z, block, table, &ls) != 6)
            continue;
        if (strcmp(table, "minecraft:chests/nether_bridge"))
            continue;
        total++;
        for (int i = 0; i < n; i++)
        {
            int px, pz;
            if (!chest[i])
                continue;
            fortressChestXZ(&pieces[i], &px, &pz);
            if (px == x && pz == z)
            {
                used[i] = 1;
                found++;
                break;
            }
        }
    }
    for (int i = 0; i < n; i++)
        unused += chest[i] && !used[i];
    fclose(f);
    int ok = total > 0 && found == total && unused == 0;
    printf("%s %s: %d fortresses, %d of %d chests at a corridor turn with a chest, %d such turns without one\n",
        ok ? "ok  " : "FAIL", path, structures, found, total, unused);
    if (!ok)
        failures++;
}

static void testDepthFloor(void)
{
    static const int mcs[] = {MC_1_19_2, MC_1_20_6, MC_1_21_1, MC_1_21_4, MC_1_21_5, MC_1_21_11,
        MC_26_1, MC_26_2, MC_26_3};
    int i, k;
    for (i = 0; i < (int) (sizeof(mcs) / sizeof(*mcs)); i++)
    {
        const int mc = mcs[i];
        uint64_t deep[4] = {0, 0, 0, 0}, surface[4] = {0, 0, 0, 0};
        deep[deep_dark >> 6] |= 1ULL << (deep_dark & 63);
        surface[plains >> 6] |= 1ULL << (plains & 63);
        int64_t f = 0, g = 0;
        if (!getBiomeDepthFloor(mc, deep, &f) || f != 10500)
        {
            printf("FAIL: depth floor of deep_dark in %s: %lld\n", mc2str(mc), (long long) f);
            failures++;
        }
        if (getBiomeDepthFloor(mc, surface, &g))
        {
            printf("FAIL: plains got a depth floor in %s\n", mc2str(mc));
            failures++;
        }
        // no deep dark below the bound
        Generator gen;
        setupGenerator(&gen, mc, 0);
        int below = 0, deepFound = 0;
        for (k = 0; k < 4000; k++)
        {
            const uint64_t seed = (uint64_t) k * 0x9E3779B97F4A7C15ULL;
            if (k % 200 == 0)
                applySeed(&gen, DIM_OVERWORLD, seed);
            const int x = (int) ((k * 7919) % 20000) - 10000, z = (int) ((k * 104729) % 20000) - 10000;
            int64_t np[6];
            const int id = sampleBiomeNoise(&gen.bn, np, x, -7, z, NULL, 0);
            deepFound += id == deep_dark;
            if (id == deep_dark && np[NP_DEPTH] < f)
                below++;
        }
        if (below)
        {
            printf("FAIL: %d deep dark cells below the depth floor in %s\n", below, mc2str(mc));
            failures++;
        }
        else
            printf("depth floor %s: %lld (deep dark at %d of 4000 random cells, none below)\n",
                mc2str(mc), (long long) f, deepFound);
    }
}

int main(int argc, char **argv)
{
    if (argc != 2)
    {
        fprintf(stderr, "usage: %s <tools/loot-reference/data>\n", argv[0]);
        return 1;
    }
    static const char *versions[] = {"1.21.1", "26.1", "26.3"};
    char path[1024];
    for (int i = 0; i < 3; i++)
    {
        snprintf(path, sizeof(path), "%s/chests_end_city_%s.txt", argv[1], versions[i]);
        testEndCities(path);
        snprintf(path, sizeof(path), "%s/chests_stronghold_%s.txt", argv[1], versions[i]);
        testStrongholds(path, versionOf(path));
        snprintf(path, sizeof(path), "%s/chests_fortress_%s.txt", argv[1], versions[i]);
        testFortresses(path, versionOf(path));
    }
    testDepthFloor();
    printf(failures ? "%d failure(s)\n" : "all loot layout tests passed\n", failures);
    return failures ? 1 : 0;
}
