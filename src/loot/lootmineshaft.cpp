// Mineshafts: the pieces of MineshaftPieces (rooms, corridors, crossings,
// stairs) and the chest minecarts of the corridors.
//
// The layout follows from the seed. The loot seeds do not: while a corridor
// is placed, many of its draws depend on the blocks around it (liquids skip
// the whole piece, supports need a solid roof, cobwebs and rails need solid
// neighbours, a chest needs a floor). This model assumes solid stone around
// every corridor, no caves and no water, so every chest is an estimate.

#include "lootworld.h"

#include "biomes.h"

namespace loot
{
namespace detail
{

namespace
{

// directions: 0 north, 1 east, 2 south, 3 west (as pieceWorld)
enum { N = 0, E = 1, S = 2, W = 3 };

struct BB
{
    int x0, y0, z0, x1, y1, z1;
    bool intersects(const BB& o) const
    {
        return x1 >= o.x0 && x0 <= o.x1 && z1 >= o.z0 && z0 <= o.z1 && y1 >= o.y0 && y0 <= o.y1;
    }
};

struct MPiece
{
    enum Type { ROOM, CORRIDOR, CROSSING, STAIRS } type;
    BB box;
    int dir = -1;           // orientation (corridor, stairs) or direction (crossing)
    int depth = 0;
    bool rails = false, spider = false, twoFloors = false;
    int sections = 0;
};

class Builder
{
public:
    Builder(LegacyRng& r) : r(r) {}

    std::vector<MPiece> pieces;

    bool collides(const BB& b) const
    {
        for (const MPiece& p : pieces)
            if (p.box.intersects(b))
                return true;
        return false;
    }

    // MineshaftPieces.generateAndAddPiece
    int add(int x, int y, int z, int dir, int depth)
    {
        if (depth > 8)
            return -1;
        const BB& start = pieces[0].box;
        if (std::abs(x - start.x0) > 80 || std::abs(z - start.z0) > 80)
            return -1;
        MPiece p;
        if (!create(x, y, z, dir, depth + 1, &p))
            return -1;
        pieces.push_back(p);
        const int i = (int) pieces.size() - 1;
        children(i);
        return i;
    }

    void children(int i)
    {
        const MPiece p = pieces[(size_t) i];
        switch (p.type)
        {
        case MPiece::ROOM: roomChildren(p); break;
        case MPiece::CORRIDOR: corridorChildren(p); break;
        case MPiece::CROSSING: crossingChildren(p); break;
        case MPiece::STAIRS: stairsChildren(p); break;
        }
    }

private:
    // createRandomShaftPiece
    bool create(int x, int y, int z, int dir, int depth, MPiece *out)
    {
        const int sel = r.nextInt(100);
        if (sel >= 80)
        {
            const int y1 = r.nextInt(4) == 0 ? 6 : 2;
            BB b;
            switch (dir)
            {
            case S: b = BB{-1, 0, 0, 3, y1, 4}; break;
            case W: b = BB{-4, 0, -1, 0, y1, 3}; break;
            case E: b = BB{0, 0, -1, 4, y1, 3}; break;
            default: b = BB{-1, 0, -4, 3, y1, 0}; break;
            }
            b = moved(b, x, y, z);
            if (collides(b))
                return false;
            *out = MPiece{MPiece::CROSSING, b, dir, depth};
            out->twoFloors = b.y1 - b.y0 + 1 > 3;
            return true;
        }
        if (sel >= 70)
        {
            BB b;
            switch (dir)
            {
            case S: b = BB{0, -5, 0, 2, 2, 8}; break;
            case W: b = BB{-8, -5, 0, 0, 2, 2}; break;
            case E: b = BB{0, -5, 0, 8, 2, 2}; break;
            default: b = BB{0, -5, -8, 2, 2, 0}; break;
            }
            b = moved(b, x, y, z);
            if (collides(b))
                return false;
            *out = MPiece{MPiece::STAIRS, b, dir, depth};
            return true;
        }
        for (int len = r.nextInt(3) + 2; len > 0; len--)
        {
            const int bl = len * 5;
            BB b;
            switch (dir)
            {
            case S: b = BB{0, 0, 0, 2, 2, bl - 1}; break;
            case W: b = BB{-(bl - 1), 0, 0, 0, 2, 2}; break;
            case E: b = BB{0, 0, 0, bl - 1, 2, 2}; break;
            default: b = BB{0, 0, -(bl - 1), 2, 2, 0}; break;
            }
            b = moved(b, x, y, z);
            if (collides(b))
                continue;
            *out = MPiece{MPiece::CORRIDOR, b, dir, depth};
            out->rails = r.nextInt(3) == 0;
            out->spider = !out->rails && r.nextInt(23) == 0;
            out->sections = (dir == N || dir == S) ? (b.z1 - b.z0 + 1) / 5 : (b.x1 - b.x0 + 1) / 5;
            return true;
        }
        return false;
    }

    static BB moved(BB b, int x, int y, int z)
    {
        return BB{b.x0 + x, b.y0 + y, b.z0 + z, b.x1 + x, b.y1 + y, b.z1 + z};
    }

    void roomChildren(const MPiece& p)
    {
        const BB& b = p.box;
        int heightSpace = (b.y1 - b.y0 + 1) - 3 - 1;
        if (heightSpace <= 0)
            heightSpace = 1;
        const int xs = b.x1 - b.x0 + 1, zs = b.z1 - b.z0 + 1;
        for (int side = 0; side < 4; side++)
        {
            const int span = side < 2 ? xs : zs;
            int pos = 0;
            while (pos < span)
            {
                pos += r.nextInt(span);
                if (pos + 3 > span)
                    break;
                const int y = b.y0 + r.nextInt(heightSpace) + 1;
                int child;
                switch (side)
                {
                case 0: child = add(b.x0 + pos, y, b.z0 - 1, N, p.depth); break;
                case 1: child = add(b.x0 + pos, y, b.z1 + 1, S, p.depth); break;
                case 2: child = add(b.x0 - 1, y, b.z0 + pos, W, p.depth); break;
                default: child = add(b.x1 + 1, y, b.z0 + pos, E, p.depth); break;
                }
                if (child >= 0)
                    pos += 4;
            }
        }
    }

    void corridorChildren(const MPiece& p)
    {
        const BB& b = p.box;
        const int d = p.depth;
        const int end = r.nextInt(4);
        const int y = b.y0 - 1 + r.nextInt(3);
        switch (p.dir)
        {
        case S:
            if (end <= 1) add(b.x0, y, b.z1 + 1, S, d);
            else if (end == 2) add(b.x0 - 1, y, b.z1 - 3, W, d);
            else add(b.x1 + 1, y, b.z1 - 3, E, d);
            break;
        case W:
            if (end <= 1) add(b.x0 - 1, y, b.z0, W, d);
            else if (end == 2) add(b.x0, y, b.z0 - 1, N, d);
            else add(b.x0, y, b.z1 + 1, S, d);
            break;
        case E:
            if (end <= 1) add(b.x1 + 1, y, b.z0, E, d);
            else if (end == 2) add(b.x1 - 3, y, b.z0 - 1, N, d);
            else add(b.x1 - 3, y, b.z1 + 1, S, d);
            break;
        default:
            if (end <= 1) add(b.x0, y, b.z0 - 1, N, d);
            else if (end == 2) add(b.x0 - 1, y, b.z0, W, d);
            else add(b.x1 + 1, y, b.z0, E, d);
            break;
        }
        if (d < 8)
        {
            if (p.dir != N && p.dir != S)
            {
                for (int x = b.x0 + 3; x + 3 <= b.x1; x += 5)
                {
                    const int sel = r.nextInt(5);
                    if (sel == 0)
                        add(x, b.y0, b.z0 - 1, N, d + 1);
                    else if (sel == 1)
                        add(x, b.y0, b.z1 + 1, S, d + 1);
                }
            }
            else
            {
                for (int z = b.z0 + 3; z + 3 <= b.z1; z += 5)
                {
                    const int sel = r.nextInt(5);
                    if (sel == 0)
                        add(b.x0 - 1, b.y0, z, W, d + 1);
                    else if (sel == 1)
                        add(b.x1 + 1, b.y0, z, E, d + 1);
                }
            }
        }
    }

    void crossingChildren(const MPiece& p)
    {
        const BB& b = p.box;
        const int d = p.depth;
        switch (p.dir)
        {
        case S:
            add(b.x0 + 1, b.y0, b.z1 + 1, S, d);
            add(b.x0 - 1, b.y0, b.z0 + 1, W, d);
            add(b.x1 + 1, b.y0, b.z0 + 1, E, d);
            break;
        case W:
            add(b.x0 + 1, b.y0, b.z0 - 1, N, d);
            add(b.x0 + 1, b.y0, b.z1 + 1, S, d);
            add(b.x0 - 1, b.y0, b.z0 + 1, W, d);
            break;
        case E:
            add(b.x0 + 1, b.y0, b.z0 - 1, N, d);
            add(b.x0 + 1, b.y0, b.z1 + 1, S, d);
            add(b.x1 + 1, b.y0, b.z0 + 1, E, d);
            break;
        default:
            add(b.x0 + 1, b.y0, b.z0 - 1, N, d);
            add(b.x0 - 1, b.y0, b.z0 + 1, W, d);
            add(b.x1 + 1, b.y0, b.z0 + 1, E, d);
            break;
        }
        if (p.twoFloors)
        {
            if (r.nextBoolean()) add(b.x0 + 1, b.y0 + 4, b.z0 - 1, N, d);
            if (r.nextBoolean()) add(b.x0 - 1, b.y0 + 4, b.z0 + 1, W, d);
            if (r.nextBoolean()) add(b.x1 + 1, b.y0 + 4, b.z0 + 1, E, d);
            if (r.nextBoolean()) add(b.x0 + 1, b.y0 + 4, b.z1 + 1, S, d);
        }
    }

    void stairsChildren(const MPiece& p)
    {
        const BB& b = p.box;
        switch (p.dir)
        {
        case S: add(b.x0, b.y0, b.z1 + 1, S, p.depth); break;
        case W: add(b.x0 - 1, b.y0, b.z0, W, p.depth); break;
        case E: add(b.x1 + 1, b.y0, b.z0, E, p.depth); break;
        default: add(b.x0, b.y0, b.z0 - 1, N, p.depth); break;
        }
    }

    LegacyRng& r;
};

// StructurePiece.getWorldX/getWorldZ with the piece's orientation
inline void worldXZ(const MPiece& p, int x, int z, int *wx, int *wz)
{
    const Box b{p.box.x0, p.box.y0, p.box.z0, p.box.x1, p.box.y1, p.box.z1};
    pieceWorld(p.dir, b, x, z, wx, wz);
}

inline bool inChunk(int wx, int wz, int cx, int cz)
{
    return (wx >> 4) == cx && (wz >> 4) == cz;
}

} // namespace

bool mineshaftChests(const GameData& gd, const Decoration& deco, int cx, int cz, bool mesa, const TerrainFn& heights,
    const SolidFn& solid, std::vector<Chest> *chests, QString *error)
{
    (void) gd;
    LegacyRng r = largeFeatureRng(deco.seed, cx, cz);
    r.nextDouble();     // MineshaftStructure.findGenerationPoint
    Builder b(r);
    MPiece room;
    room.type = MPiece::ROOM;
    const int west = cx * 16 + 2, north = cz * 16 + 2;
    const int x1 = west + 7 + r.nextInt(6);
    const int y1 = 54 + r.nextInt(6);
    const int z1 = north + 7 + r.nextInt(6);
    room.box = BB{west, 50, north, x1, y1, z1};
    b.pieces.push_back(room);
    b.children(0);
    if (b.pieces.empty())
    {
        *error = QStringLiteral("The mineshaft layout could not be generated.");
        return false;
    }
    // MineshaftStructure.generatePiecesAndAdjust: the height of the whole
    BB all = b.pieces[0].box;
    for (const MPiece& p : b.pieces)
    {
        all.x0 = std::min(all.x0, p.box.x0); all.y0 = std::min(all.y0, p.box.y0); all.z0 = std::min(all.z0, p.box.z0);
        all.x1 = std::max(all.x1, p.box.x1); all.y1 = std::max(all.y1, p.box.y1); all.z1 = std::max(all.z1, p.box.z1);
    }
    const int seaLevel = 63, minY = gd.mc() >= MC_1_18 ? -64 : 0;
    int dy;
    if (mesa)
    {   // the center at a random height between the sea level and the surface
        const int mx = all.x0 + (all.x1 - all.x0 + 1) / 2, my = all.y0 + (all.y1 - all.y0 + 1) / 2,
            mz = all.z0 + (all.z1 - all.z0 + 1) / 2;
        const int surface = heights ? heights(mx, mz) : seaLevel;
        const int target = surface <= seaLevel ? seaLevel : seaLevel + r.nextInt(surface - seaLevel + 1);
        dy = target - my;

    }
    else
    {   // StructurePiecesBuilder.moveBelowSeaLevel(seaLevel, minY, random, 10)
        const int maxY = seaLevel - 10;
        int y1Pos = (all.y1 - all.y0 + 1) + minY + 1;
        if (y1Pos < maxY)
            y1Pos += r.nextInt(maxY - y1Pos);
        dy = y1Pos - all.y1;
    }
    for (MPiece& p : b.pieces)
    {
        p.box.y0 += dy;
        p.box.y1 += dy;
    }
    // In some rare paths of the layout this port draws differently from the
    // game (the pieces stay the same, the height afterwards does not: 9 of
    // 15 reference mineshafts have the game's height). The terrain only helps
    // where the height is right: it is used for mesa mineshafts, which start
    // at the surface; others assume solid stone (41 of 52 reference chests
    // the same, against 32 with the terrain).
    const TerrainFn noHeights;
    const SolidFn noSolid;
    const TerrainFn& heightsUsed = mesa ? heights : noHeights;
    const SolidFn& solidUsed = mesa ? solid : noSolid;
    std::vector<Box> boxes;
    for (const MPiece& p : b.pieces)
        boxes.push_back(Box{p.box.x0, p.box.y0, p.box.z0, p.box.x1, p.box.y1, p.box.z1});
    const QString note = QStringLiteral("Mineshafts draw their random numbers depending on the blocks around them "
        "(caves, water, the roof over supports); this assumes solid stone everywhere.");
    for (const auto& ch : chunksOf(boxes))
    {
        const int ccx = ch.first, ccz = ch.second;
        DecoRng dr = deco.at(ccx, ccz);
        bool unsure = false;    // a spider corridor came first: its spawner is not modelled
        for (size_t i = 0; i < b.pieces.size(); i++)
        {
            const MPiece& p = b.pieces[i];
            if (p.type != MPiece::CORRIDOR || !boxes[i].inChunk(ccx, ccz))
                continue;
            const int length = p.sections * 5 - 1;
            // generateMaybeBox of the ceiling: a float per block, wherever it is
            for (int k = 0; k < 3 * (length + 1); k++)
                dr.nextFloat();
            if (p.spider)
                for (int k = 0; k < 6 * (length + 1); k++)
                    dr.nextFloat();
            // isInterior(x, y, z): (x, y + 1, z) in the chunk and below the
            // surface (OCEAN_FLOOR_WG)
            auto interior = [&](int x, int y, int z) {
                int wx, wz;
                worldXZ(p, x, z, &wx, &wz);
                if (!inChunk(wx, wz, ccx, ccz))
                    return false;
                return !heightsUsed || p.box.y0 + y + 1 < heightsUsed(wx, wz);
            };
            auto solidAt = [&](int x, int y, int z) {
                int wx, wz;
                worldXZ(p, x, z, &wx, &wz);
                return !solidUsed || solidUsed(wx, p.box.y0 + y, wz);
            };
            for (int s = 0; s < p.sections; s++)
            {
                const int z = 2 + s * 5;
                // placeSupport: the roof over x 0..2 in the chunk and solid
                auto roof = [&](int x) {
                    int wx, wz;
                    worldXZ(p, x, z, &wx, &wz);
                    return inChunk(wx, wz, ccx, ccz) && solidAt(x, 3, z);
                };
                if (roof(0) && roof(1) && roof(2))
                {
                    if (dr.nextInt(4) != 0)
                    {
                        dr.nextFloat();
                        dr.nextFloat();
                    }
                }
                // maybePlaceCobWeb: a draw where the block is interior
                static const int webs[8][2] = {{0, -1}, {2, -1}, {0, 1}, {2, 1}, {0, -2}, {2, -2}, {0, 2}, {2, 2}};
                for (const auto& w : webs)
                    if (interior(w[0], 2, z + w[1]))
                        dr.nextFloat();
                for (int c = 0; c < 2; c++)
                {
                    if (dr.nextInt(100) != 0)
                        continue;
                    const int x = c == 0 ? 2 : 0, zz = c == 0 ? z - 1 : z + 1;
                    int wx, wz;
                    worldXZ(p, x, zz, &wx, &wz);
                    // createChest: in the chunk, air there (the corridor), a block below
                    if (!inChunk(wx, wz, ccx, ccz) || !solidAt(x, -1, zz))
                        continue;
                    dr.nextBoolean();   // the rail's shape
                    Chest chest;
                    chest.table = QStringLiteral("minecraft:chests/abandoned_mineshaft");
                    chest.container = QStringLiteral("minecraft:chest_minecart");
                    chest.x = wx;
                    chest.y = p.box.y0;
                    chest.z = wz;
                    chest.yExact = false;
                    chest.exact = false;
                    chest.note = unsure ? note + QStringLiteral(" A spider corridor comes first in the chunk.") : note;
                    chest.lootSeed = dr.nextLong();
                    chests->push_back(chest);
                }
                if (p.spider)
                {
                    dr.nextInt(3);
                    unsure = true;
                }
            }
            // rails: a float per floor block in the chunk
            // (planks fill the floor where it is interior, so it is solid then)
            if (p.rails)
                for (int z = 0; z <= length; z++)
                {
                    int wx, wz;
                    worldXZ(p, 1, z, &wx, &wz);
                    if (inChunk(wx, wz, ccx, ccz) && (interior(1, -1, z) || solidAt(1, -1, z)))
                        dr.nextFloat();
                }
        }
    }
    return true;
}

} // namespace detail
} // namespace loot
