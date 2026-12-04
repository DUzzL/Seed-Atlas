// Woodland mansions: the pieces of WoodlandMansionPieces (the room grid of
// MansionGrid and the templates MansionPiecePlacer places, in its order)
// and their chests ("Chest..." data markers of the room templates).

#include "lootworld.h"

#include <array>

namespace loot
{
namespace detail
{

namespace
{

// Directions as in lootinternal.h (DIR_*)
const int stepX[6] = {0, 0, 0, 0, -1, 1};
const int stepZ[6] = {0, 0, -1, 1, 0, 0};

int clockWise(int d)
{
    static const int cw[6] = {DIR_DOWN, DIR_UP, DIR_EAST, DIR_WEST, DIR_NORTH, DIR_SOUTH};
    return cw[d];
}
int counterClockWise(int d) { return clockWise(clockWise(clockWise(d))); }
int oppositeDir(int d)
{
    static const int o[6] = {DIR_UP, DIR_DOWN, DIR_SOUTH, DIR_NORTH, DIR_EAST, DIR_WEST};
    return o[d];
}
// Rotation.rotate(Direction)
int rotDir(int rot, int d)
{
    if (d == DIR_UP || d == DIR_DOWN)
        return d;
    for (int i = 0; i < (rot & 3); i++)
        d = clockWise(d);
    return d;
}
// Direction.from2DDataValue
int from2D(int i)
{
    static const int v[4] = {DIR_SOUTH, DIR_WEST, DIR_NORTH, DIR_EAST};
    return v[i & 3];
}
// Plane.HORIZONTAL
const int horizontal[4] = {DIR_NORTH, DIR_EAST, DIR_SOUTH, DIR_WEST};

enum { NONE = 0, CW90 = 1, CW180 = 2, CCW90 = 3 };
enum { MIRROR_NONE = 0, LEFT_RIGHT = 1, FRONT_BACK = 2 };
int rotated(int a, int b) { return (a + b) & 3; }

struct Pos
{
    int x, y, z;
    Pos relative(int d, int n) const { return Pos{x + stepX[d] * n, y, z + stepZ[d] * n}; }
    Pos above(int n) const { return Pos{x, y + n, z}; }
};

class SimpleGrid
{
public:
    SimpleGrid(int w, int h, int outside) : width(w), height(h), outside(outside), v((size_t)(w * h), 0) {}
    void set(int x, int y, int value)
    {
        if (x >= 0 && x < width && y >= 0 && y < height)
            v[(size_t)(x * height + y)] = value;
    }
    void set(int x0, int y0, int x1, int y1, int value)
    {
        for (int y = y0; y <= y1; y++)
            for (int x = x0; x <= x1; x++)
                set(x, y, value);
    }
    int get(int x, int y) const
    {
        return x >= 0 && x < width && y >= 0 && y < height ? v[(size_t)(x * height + y)] : outside;
    }
    void setif(int x, int y, int ifValue, int value)
    {
        if (get(x, y) == ifValue)
            set(x, y, value);
    }
    bool edgesTo(int x, int y, int value) const
    {
        return get(x - 1, y) == value || get(x + 1, y) == value || get(x, y + 1) == value || get(x, y - 1) == value;
    }
    int width, height, outside;
private:
    std::vector<int> v;
};

bool isHouse(const SimpleGrid& g, int x, int y)
{
    const int v = g.get(x, y);
    return v == 1 || v == 2 || v == 3 || v == 4;
}

class MansionGrid
{
public:
    explicit MansionGrid(LegacyRng& random)
        : random(random), baseGrid(11, 11, 5), thirdFloorGrid(11, 11, 5),
          floorRooms{SimpleGrid(11, 11, 5), SimpleGrid(11, 11, 5), SimpleGrid(11, 11, 5)}
    {
        const int ex = entranceX, ey = entranceY;
        baseGrid.set(ex, ey, ex + 1, ey + 1, 3);
        baseGrid.set(ex - 1, ey, ex - 1, ey + 1, 2);
        baseGrid.set(ex + 2, ey - 2, ex + 3, ey + 3, 5);
        baseGrid.set(ex + 1, ey - 2, ex + 1, ey - 1, 1);
        baseGrid.set(ex + 1, ey + 2, ex + 1, ey + 3, 1);
        baseGrid.set(ex - 1, ey - 1, 1);
        baseGrid.set(ex - 1, ey + 2, 1);
        baseGrid.set(0, 0, 11, 1, 5);
        baseGrid.set(0, 9, 11, 11, 5);
        recursiveCorridor(baseGrid, ex, ey - 2, DIR_WEST, 6);
        recursiveCorridor(baseGrid, ex, ey + 3, DIR_WEST, 6);
        recursiveCorridor(baseGrid, ex - 2, ey - 1, DIR_WEST, 3);
        recursiveCorridor(baseGrid, ex - 2, ey + 2, DIR_WEST, 3);
        while (cleanEdges(baseGrid))
        {
        }
        identifyRooms(baseGrid, floorRooms[0]);
        identifyRooms(baseGrid, floorRooms[1]);
        floorRooms[0].set(ex + 1, ey, ex + 1, ey + 1, 8388608);
        floorRooms[1].set(ex + 1, ey, ex + 1, ey + 1, 8388608);
        setupThirdFloor();
        identifyRooms(thirdFloorGrid, floorRooms[2]);
    }

    bool isRoomId(int x, int y, int floor, int roomId) const
    {
        return (floorRooms[floor].get(x, y) & 65535) == roomId;
    }

    int get1x2RoomDirection(int x, int y, int floor, int roomId) const
    {
        for (int d : horizontal)
            if (isRoomId(x + stepX[d], y + stepZ[d], floor, roomId))
                return d;
        return -1;
    }

    LegacyRng& random;
    const int entranceX = 7, entranceY = 4;
    SimpleGrid baseGrid, thirdFloorGrid;
    std::array<SimpleGrid, 3> floorRooms;

private:
    void recursiveCorridor(SimpleGrid& grid, int x, int y, int heading, int depth)
    {
        if (depth <= 0)
            return;
        grid.set(x, y, 1);
        grid.setif(x + stepX[heading], y + stepZ[heading], 0, 1);
        for (int attempts = 0; attempts < 8; attempts++)
        {
            const int nextDir = from2D(random.nextInt(4));
            if (nextDir != oppositeDir(heading) && (nextDir != DIR_EAST || !random.nextBoolean()))
            {
                const int nx = x + stepX[heading], ny = y + stepZ[heading];
                if (grid.get(nx + stepX[nextDir], ny + stepZ[nextDir]) == 0 &&
                    grid.get(nx + stepX[nextDir] * 2, ny + stepZ[nextDir] * 2) == 0)
                {
                    recursiveCorridor(grid, x + stepX[heading] + stepX[nextDir], y + stepZ[heading] + stepZ[nextDir],
                        nextDir, depth - 1);
                    break;
                }
            }
        }
        const int cw = clockWise(heading), ccw = counterClockWise(heading);
        grid.setif(x + stepX[cw], y + stepZ[cw], 0, 2);
        grid.setif(x + stepX[ccw], y + stepZ[ccw], 0, 2);
        grid.setif(x + stepX[heading] + stepX[cw], y + stepZ[heading] + stepZ[cw], 0, 2);
        grid.setif(x + stepX[heading] + stepX[ccw], y + stepZ[heading] + stepZ[ccw], 0, 2);
        grid.setif(x + stepX[heading] * 2, y + stepZ[heading] * 2, 0, 2);
        grid.setif(x + stepX[cw] * 2, y + stepZ[cw] * 2, 0, 2);
        grid.setif(x + stepX[ccw] * 2, y + stepZ[ccw] * 2, 0, 2);
    }

    bool cleanEdges(SimpleGrid& grid)
    {
        bool touched = false;
        for (int y = 0; y < grid.height; y++)
        {
            for (int x = 0; x < grid.width; x++)
            {
                if (grid.get(x, y) != 0)
                    continue;
                int direct = isHouse(grid, x + 1, y) + isHouse(grid, x - 1, y) + isHouse(grid, x, y + 1) + isHouse(grid, x, y - 1);
                if (direct >= 3)
                {
                    grid.set(x, y, 2);
                    touched = true;
                }
                else if (direct == 2)
                {
                    int diag = isHouse(grid, x + 1, y + 1) + isHouse(grid, x - 1, y + 1) + isHouse(grid, x + 1, y - 1) +
                        isHouse(grid, x - 1, y - 1);
                    if (diag <= 1)
                    {
                        grid.set(x, y, 2);
                        touched = true;
                    }
                }
            }
        }
        return touched;
    }

    void setupThirdFloor()
    {
        std::vector<std::pair<int, int>> potentialRooms;
        SimpleGrid& floor = floorRooms[1];
        for (int y = 0; y < thirdFloorGrid.height; y++)
            for (int x = 0; x < thirdFloorGrid.width; x++)
            {
                const int roomData = floor.get(x, y);
                if ((roomData & 983040) == 131072 && (roomData & 2097152) == 2097152)
                    potentialRooms.push_back({x, y});
            }
        if (potentialRooms.empty())
        {
            thirdFloorGrid.set(0, 0, thirdFloorGrid.width, thirdFloorGrid.height, 5);
            return;
        }
        const auto roomPos = potentialRooms[(size_t) random.nextInt((int) potentialRooms.size())];
        const int roomData = floor.get(roomPos.first, roomPos.second);
        floor.set(roomPos.first, roomPos.second, roomData | 4194304);
        const int roomDir = get1x2RoomDirection(roomPos.first, roomPos.second, 1, roomData & 65535);
        const int roomEndX = roomPos.first + (roomDir >= 0 ? stepX[roomDir] : 0);
        const int roomEndY = roomPos.second + (roomDir >= 0 ? stepZ[roomDir] : 0);
        for (int y = 0; y < thirdFloorGrid.height; y++)
            for (int x = 0; x < thirdFloorGrid.width; x++)
            {
                if (!isHouse(baseGrid, x, y))
                    thirdFloorGrid.set(x, y, 5);
                else if (x == roomPos.first && y == roomPos.second)
                    thirdFloorGrid.set(x, y, 3);
                else if (x == roomEndX && y == roomEndY)
                {
                    thirdFloorGrid.set(x, y, 3);
                    floorRooms[2].set(x, y, 8388608);
                }
            }
        std::vector<int> potentialCorridors;
        for (int d : horizontal)
            if (thirdFloorGrid.get(roomEndX + stepX[d], roomEndY + stepZ[d]) == 0)
                potentialCorridors.push_back(d);
        if (potentialCorridors.empty())
        {
            thirdFloorGrid.set(0, 0, thirdFloorGrid.width, thirdFloorGrid.height, 5);
            floor.set(roomPos.first, roomPos.second, roomData);
            return;
        }
        const int corridorDir = potentialCorridors[(size_t) random.nextInt((int) potentialCorridors.size())];
        recursiveCorridor(thirdFloorGrid, roomEndX + stepX[corridorDir], roomEndY + stepZ[corridorDir], corridorDir, 4);
        while (cleanEdges(thirdFloorGrid))
        {
        }
    }

    void identifyRooms(const SimpleGrid& from, SimpleGrid& rooms)
    {
        std::vector<std::pair<int, int>> roomPos;
        for (int y = 0; y < from.height; y++)
            for (int x = 0; x < from.width; x++)
                if (from.get(x, y) == 2)
                    roomPos.push_back({x, y});
        for (int i = (int) roomPos.size(); i > 1; i--)     // Util.shuffle
            std::swap(roomPos[(size_t) i - 1], roomPos[(size_t) random.nextInt(i)]);
        int roomId = 10;
        for (const auto& pos : roomPos)
        {
            const int x = pos.first, y = pos.second;
            if (rooms.get(x, y) != 0)
                continue;
            int x0 = x, x1 = x, y0 = y, y1 = y, type = 65536;
            if (rooms.get(x + 1, y) == 0 && rooms.get(x, y + 1) == 0 && rooms.get(x + 1, y + 1) == 0 &&
                from.get(x + 1, y) == 2 && from.get(x, y + 1) == 2 && from.get(x + 1, y + 1) == 2)
            {
                x1++; y1++; type = 262144;
            }
            else if (rooms.get(x - 1, y) == 0 && rooms.get(x, y + 1) == 0 && rooms.get(x - 1, y + 1) == 0 &&
                from.get(x - 1, y) == 2 && from.get(x, y + 1) == 2 && from.get(x - 1, y + 1) == 2)
            {
                x0--; y1++; type = 262144;
            }
            else if (rooms.get(x - 1, y) == 0 && rooms.get(x, y - 1) == 0 && rooms.get(x - 1, y - 1) == 0 &&
                from.get(x - 1, y) == 2 && from.get(x, y - 1) == 2 && from.get(x - 1, y - 1) == 2)
            {
                x0--; y0--; type = 262144;
            }
            else if (rooms.get(x + 1, y) == 0 && from.get(x + 1, y) == 2)
            {
                x1++; type = 131072;
            }
            else if (rooms.get(x, y + 1) == 0 && from.get(x, y + 1) == 2)
            {
                y1++; type = 131072;
            }
            else if (rooms.get(x - 1, y) == 0 && from.get(x - 1, y) == 2)
            {
                x0--; type = 131072;
            }
            else if (rooms.get(x, y - 1) == 0 && from.get(x, y - 1) == 2)
            {
                y0--; type = 131072;
            }
            int doorX = random.nextBoolean() ? x0 : x1;
            int doorY = random.nextBoolean() ? y0 : y1;
            int doorFlag = 2097152;
            if (!from.edgesTo(doorX, doorY, 1))
            {
                doorX = doorX == x0 ? x1 : x0;
                doorY = doorY == y0 ? y1 : y0;
                if (!from.edgesTo(doorX, doorY, 1))
                {
                    doorY = doorY == y0 ? y1 : y0;
                    if (!from.edgesTo(doorX, doorY, 1))
                    {
                        doorX = doorX == x0 ? x1 : x0;
                        doorY = doorY == y0 ? y1 : y0;
                        if (!from.edgesTo(doorX, doorY, 1))
                        {
                            doorFlag = 0;
                            doorX = x0;
                            doorY = y0;
                        }
                    }
                }
            }
            for (int ry = y0; ry <= y1; ry++)
                for (int rx = x0; rx <= x1; rx++)
                    rooms.set(rx, ry, rx == doorX && ry == doorY ? (1048576 | doorFlag | type | roomId) : (type | roomId));
            roomId++;
        }
    }
};

struct MansionPiece
{
    QString name;
    Pos pos;
    int rot, mirror;
};

// FloorRoomCollection: floor 0 first floor, 1 and 2 the second floor's
struct Rooms
{
    int floor;
    QString get1x1(LegacyRng& r) const { return floor == 0 ? QStringLiteral("1x1_a%1").arg(r.nextInt(5) + 1) : QStringLiteral("1x1_b%1").arg(r.nextInt(5) + 1); }
    QString get1x1Secret(LegacyRng& r) const { return QStringLiteral("1x1_as%1").arg(r.nextInt(4) + 1); }
    QString get1x2SideEntrance(LegacyRng& r, bool stairs) const
    {
        if (floor == 0)
            return QStringLiteral("1x2_a%1").arg(r.nextInt(9) + 1);
        return stairs ? QStringLiteral("1x2_c_stairs") : QStringLiteral("1x2_c%1").arg(r.nextInt(4) + 1);
    }
    QString get1x2FrontEntrance(LegacyRng& r, bool stairs) const
    {
        if (floor == 0)
            return QStringLiteral("1x2_b%1").arg(r.nextInt(5) + 1);
        return stairs ? QStringLiteral("1x2_d_stairs") : QStringLiteral("1x2_d%1").arg(r.nextInt(5) + 1);
    }
    QString get1x2Secret(LegacyRng& r) const
    {
        return floor == 0 ? QStringLiteral("1x2_s%1").arg(r.nextInt(2) + 1) : QStringLiteral("1x2_se%1").arg(r.nextInt(1) + 1);
    }
    QString get2x2(LegacyRng& r) const
    {
        return floor == 0 ? QStringLiteral("2x2_a%1").arg(r.nextInt(4) + 1) : QStringLiteral("2x2_b%1").arg(r.nextInt(5) + 1);
    }
    QString get2x2Secret() const { return QStringLiteral("2x2_s1"); }
};

class Placer
{
public:
    Placer(LegacyRng& random, std::vector<MansionPiece>& pieces) : random(random), pieces(pieces) {}

    void createMansion(Pos origin, int rotation, const MansionGrid& mansion)
    {
        Data data{rotation, origin, QStringLiteral("wall_flat")};
        Data second;
        entrance(data);
        second.position = data.position.above(8);
        second.rotation = data.rotation;
        second.wallType = QStringLiteral("wall_window");
        const SimpleGrid& baseGrid = mansion.baseGrid;
        const SimpleGrid& thirdGrid = mansion.thirdFloorGrid;
        startX = mansion.entranceX + 1;
        startY = mansion.entranceY + 1;
        const int endX = mansion.entranceX + 1, endY = mansion.entranceY;
        traverseOuterWalls(data, baseGrid, DIR_SOUTH, startX, startY, endX, endY);
        traverseOuterWalls(second, baseGrid, DIR_SOUTH, startX, startY, endX, endY);
        Data third{data.rotation, data.position.above(19), QStringLiteral("wall_window")};
        bool done = false;
        for (int y = 0; y < thirdGrid.height && !done; y++)
            for (int x = thirdGrid.width - 1; x >= 0 && !done; x--)
                if (isHouse(thirdGrid, x, y))
                {
                    third.position = third.position.relative(rotDir(rotation, DIR_SOUTH), 8 + (y - startY) * 8);
                    third.position = third.position.relative(rotDir(rotation, DIR_EAST), (x - startX) * 8);
                    traverseWallPiece(third);
                    traverseOuterWalls(third, thirdGrid, DIR_SOUTH, x, y, x, y);
                    done = true;
                }
        createRoof(origin.above(16), rotation, baseGrid, &thirdGrid);
        createRoof(origin.above(27), rotation, thirdGrid, nullptr);
        const Rooms collections[3] = {{0}, {1}, {2}};
        for (int floorNum = 0; floorNum < 3; floorNum++)
        {
            const Pos floorOrigin = origin.above(8 * floorNum + (floorNum == 2 ? 3 : 0));
            const SimpleGrid& rooms = mansion.floorRooms[(size_t) floorNum];
            const SimpleGrid& grid = floorNum == 2 ? thirdGrid : baseGrid;
            const QString southPiece = floorNum == 0 ? QStringLiteral("carpet_south_1") : QStringLiteral("carpet_south_2");
            const QString westPiece = floorNum == 0 ? QStringLiteral("carpet_west_1") : QStringLiteral("carpet_west_2");
            for (int y = 0; y < grid.height; y++)
                for (int x = 0; x < grid.width; x++)
                {
                    if (grid.get(x, y) != 1)
                        continue;
                    Pos pos = floorOrigin.relative(rotDir(rotation, DIR_SOUTH), 8 + (y - startY) * 8);
                    pos = pos.relative(rotDir(rotation, DIR_EAST), (x - startX) * 8);
                    add(QStringLiteral("corridor_floor"), pos, rotation);
                    if (grid.get(x, y - 1) == 1 || (rooms.get(x, y - 1) & 8388608) == 8388608)
                        add(QStringLiteral("carpet_north"), pos.relative(rotDir(rotation, DIR_EAST), 1).above(1), rotation);
                    if (grid.get(x + 1, y) == 1 || (rooms.get(x + 1, y) & 8388608) == 8388608)
                        add(QStringLiteral("carpet_east"),
                            pos.relative(rotDir(rotation, DIR_SOUTH), 1).relative(rotDir(rotation, DIR_EAST), 5).above(1), rotation);
                    if (grid.get(x, y + 1) == 1 || (rooms.get(x, y + 1) & 8388608) == 8388608)
                        add(southPiece, pos.relative(rotDir(rotation, DIR_SOUTH), 5).relative(rotDir(rotation, DIR_WEST), 1), rotation);
                    if (grid.get(x - 1, y) == 1 || (rooms.get(x - 1, y) & 8388608) == 8388608)
                        add(westPiece, pos.relative(rotDir(rotation, DIR_WEST), 1).relative(rotDir(rotation, DIR_NORTH), 1), rotation);
                }
            const QString wallPiece = floorNum == 0 ? QStringLiteral("indoors_wall_1") : QStringLiteral("indoors_wall_2");
            const QString doorPiece = floorNum == 0 ? QStringLiteral("indoors_door_1") : QStringLiteral("indoors_door_2");
            std::vector<int> doorDirs;
            for (int y = 0; y < grid.height; y++)
                for (int x = 0; x < grid.width; x++)
                {
                    bool thirdStart = floorNum == 2 && grid.get(x, y) == 3;
                    if (!(grid.get(x, y) == 2 || thirdStart))
                        continue;
                    const int roomData = rooms.get(x, y);
                    const int roomType = roomData & 983040;
                    const int roomId = roomData & 65535;
                    thirdStart = thirdStart && (roomData & 8388608) == 8388608;
                    doorDirs.clear();
                    if ((roomData & 2097152) == 2097152)
                        for (int d : horizontal)
                            if (grid.get(x + stepX[d], y + stepZ[d]) == 1)
                                doorDirs.push_back(d);
                    int doorDir = -1;
                    if (!doorDirs.empty())
                        doorDir = doorDirs[(size_t) random.nextInt((int) doorDirs.size())];
                    else if ((roomData & 1048576) == 1048576)
                        doorDir = DIR_UP;
                    Pos roomPos = floorOrigin.relative(rotDir(rotation, DIR_SOUTH), 8 + (y - startY) * 8);
                    roomPos = roomPos.relative(rotDir(rotation, DIR_EAST), -1 + (x - startX) * 8);
                    if (isHouse(grid, x - 1, y) && !mansion.isRoomId(x - 1, y, floorNum, roomId))
                        add(doorDir == DIR_WEST ? doorPiece : wallPiece, roomPos, rotation);
                    if (grid.get(x + 1, y) == 1 && !thirdStart)
                        add(doorDir == DIR_EAST ? doorPiece : wallPiece, roomPos.relative(rotDir(rotation, DIR_EAST), 8), rotation);
                    if (isHouse(grid, x, y + 1) && !mansion.isRoomId(x, y + 1, floorNum, roomId))
                    {
                        Pos pos = roomPos.relative(rotDir(rotation, DIR_SOUTH), 7).relative(rotDir(rotation, DIR_EAST), 7);
                        add(doorDir == DIR_SOUTH ? doorPiece : wallPiece, pos, rotated(rotation, CW90));
                    }
                    if (grid.get(x, y - 1) == 1 && !thirdStart)
                    {
                        Pos pos = roomPos.relative(rotDir(rotation, DIR_NORTH), 1).relative(rotDir(rotation, DIR_EAST), 7);
                        add(doorDir == DIR_NORTH ? doorPiece : wallPiece, pos, rotated(rotation, CW90));
                    }
                    if (roomType == 65536)
                        addRoom1x1(roomPos, rotation, doorDir, collections[floorNum]);
                    else if (roomType == 131072 && doorDir >= 0)
                    {
                        const int roomDir = mansion.get1x2RoomDirection(x, y, floorNum, roomId);
                        const bool stairs = (roomData & 4194304) == 4194304;
                        addRoom1x2(roomPos, rotation, roomDir, doorDir, collections[floorNum], stairs);
                    }
                    else if (roomType == 262144 && doorDir >= 0 && doorDir != DIR_UP)
                    {
                        int roomDir = clockWise(doorDir);
                        if (!mansion.isRoomId(x + stepX[roomDir], y + stepZ[roomDir], floorNum, roomId))
                            roomDir = oppositeDir(roomDir);
                        addRoom2x2(roomPos, rotation, roomDir, doorDir, collections[floorNum]);
                    }
                    else if (roomType == 262144 && doorDir == DIR_UP)
                        add(collections[floorNum].get2x2Secret(), roomPos.relative(rotDir(rotation, DIR_EAST), 1), rotation);
                }
        }
    }

private:
    struct Data { int rotation = 0; Pos position{0, 0, 0}; QString wallType; };

    void add(const QString& name, Pos pos, int rot, int mirror = MIRROR_NONE)
    {
        pieces.push_back(MansionPiece{name, pos, rot, mirror});
    }

    void traverseOuterWalls(Data& data, const SimpleGrid& grid, int dir, int sx, int sy, int endX, int endY)
    {
        int gx = sx, gy = sy;
        const int startDir = dir;
        do
        {
            if (!isHouse(grid, gx + stepX[dir], gy + stepZ[dir]))
            {
                traverseTurn(data);
                dir = clockWise(dir);
                if (gx != endX || gy != endY || startDir != dir)
                    traverseWallPiece(data);
            }
            else if (isHouse(grid, gx + stepX[dir], gy + stepZ[dir]) &&
                isHouse(grid, gx + stepX[dir] + stepX[counterClockWise(dir)], gy + stepZ[dir] + stepZ[counterClockWise(dir)]))
            {
                traverseInnerTurn(data);
                gx += stepX[dir];
                gy += stepZ[dir];
                dir = counterClockWise(dir);
            }
            else
            {
                gx += stepX[dir];
                gy += stepZ[dir];
                if (gx != endX || gy != endY || startDir != dir)
                    traverseWallPiece(data);
            }
        } while (gx != endX || gy != endY || startDir != dir);
    }

    void createRoof(Pos roofOrigin, int rotation, const SimpleGrid& grid, const SimpleGrid *aboveGrid)
    {
        auto at = [&](int x, int y) {
            return roofOrigin.relative(rotDir(rotation, DIR_SOUTH), 8 + (y - startY) * 8)
                .relative(rotDir(rotation, DIR_EAST), (x - startX) * 8);
        };
        const int E = rotDir(rotation, DIR_EAST), S = rotDir(rotation, DIR_SOUTH), W = rotDir(rotation, DIR_WEST),
            N = rotDir(rotation, DIR_NORTH);
        for (int y = 0; y < grid.height; y++)
            for (int x = 0; x < grid.width; x++)
            {
                const Pos position = at(x, y);
                const bool isAbove = aboveGrid && isHouse(*aboveGrid, x, y);
                if (!(isHouse(grid, x, y) && !isAbove))
                    continue;
                add(QStringLiteral("roof"), position.above(3), rotation);
                if (!isHouse(grid, x + 1, y))
                    add(QStringLiteral("roof_front"), position.relative(E, 6), rotation);
                if (!isHouse(grid, x - 1, y))
                    add(QStringLiteral("roof_front"), position.relative(E, 0).relative(S, 7), rotated(rotation, CW180));
                if (!isHouse(grid, x, y - 1))
                    add(QStringLiteral("roof_front"), position.relative(W, 1), rotated(rotation, CCW90));
                if (!isHouse(grid, x, y + 1))
                    add(QStringLiteral("roof_front"), position.relative(E, 6).relative(S, 6), rotated(rotation, CW90));
            }
        if (aboveGrid)
        {
            for (int y = 0; y < grid.height; y++)
                for (int x = 0; x < grid.width; x++)
                {
                    const Pos position = at(x, y);
                    if (!(isHouse(grid, x, y) && isHouse(*aboveGrid, x, y)))
                        continue;
                    if (!isHouse(grid, x + 1, y))
                        add(QStringLiteral("small_wall"), position.relative(E, 7), rotation);
                    if (!isHouse(grid, x - 1, y))
                        add(QStringLiteral("small_wall"), position.relative(W, 1).relative(S, 6), rotated(rotation, CW180));
                    if (!isHouse(grid, x, y - 1))
                        add(QStringLiteral("small_wall"), position.relative(W, 0).relative(N, 1), rotated(rotation, CCW90));
                    if (!isHouse(grid, x, y + 1))
                        add(QStringLiteral("small_wall"), position.relative(E, 6).relative(S, 7), rotated(rotation, CW90));
                    if (!isHouse(grid, x + 1, y))
                    {
                        if (!isHouse(grid, x, y - 1))
                            add(QStringLiteral("small_wall_corner"), position.relative(E, 7).relative(N, 2), rotation);
                        if (!isHouse(grid, x, y + 1))
                            add(QStringLiteral("small_wall_corner"), position.relative(E, 8).relative(S, 7), rotated(rotation, CW90));
                    }
                    if (!isHouse(grid, x - 1, y))
                    {
                        if (!isHouse(grid, x, y - 1))
                            add(QStringLiteral("small_wall_corner"), position.relative(W, 2).relative(N, 1), rotated(rotation, CCW90));
                        if (!isHouse(grid, x, y + 1))
                            add(QStringLiteral("small_wall_corner"), position.relative(W, 1).relative(S, 8), rotated(rotation, CW180));
                    }
                }
        }
        for (int y = 0; y < grid.height; y++)
            for (int x = 0; x < grid.width; x++)
            {
                const Pos position = at(x, y);
                const bool isAbove = aboveGrid && isHouse(*aboveGrid, x, y);
                if (!(isHouse(grid, x, y) && !isAbove))
                    continue;
                if (!isHouse(grid, x + 1, y))
                {
                    const Pos p2 = position.relative(E, 6);
                    if (!isHouse(grid, x, y + 1))
                        add(QStringLiteral("roof_corner"), p2.relative(S, 6), rotation);
                    else if (isHouse(grid, x + 1, y + 1))
                        add(QStringLiteral("roof_inner_corner"), p2.relative(S, 5), rotation);
                    if (!isHouse(grid, x, y - 1))
                        add(QStringLiteral("roof_corner"), p2, rotated(rotation, CCW90));
                    else if (isHouse(grid, x + 1, y - 1))
                        add(QStringLiteral("roof_inner_corner"), position.relative(E, 9).relative(N, 2), rotated(rotation, CW90));
                }
                if (!isHouse(grid, x - 1, y))
                {
                    const Pos p2 = position.relative(E, 0).relative(S, 0);
                    if (!isHouse(grid, x, y + 1))
                        add(QStringLiteral("roof_corner"), p2.relative(S, 6), rotated(rotation, CW90));
                    else if (isHouse(grid, x - 1, y + 1))
                        add(QStringLiteral("roof_inner_corner"), p2.relative(S, 8).relative(W, 3), rotated(rotation, CCW90));
                    if (!isHouse(grid, x, y - 1))
                        add(QStringLiteral("roof_corner"), p2, rotated(rotation, CW180));
                    else if (isHouse(grid, x - 1, y - 1))
                        add(QStringLiteral("roof_inner_corner"), p2.relative(S, 1), rotated(rotation, CW180));
                }
            }
    }

    void entrance(Data& data)
    {
        add(QStringLiteral("entrance"), data.position.relative(rotDir(data.rotation, DIR_WEST), 9), data.rotation);
        data.position = data.position.relative(rotDir(data.rotation, DIR_SOUTH), 16);
    }
    void traverseWallPiece(Data& data)
    {
        add(data.wallType, data.position.relative(rotDir(data.rotation, DIR_EAST), 7), data.rotation);
        data.position = data.position.relative(rotDir(data.rotation, DIR_SOUTH), 8);
    }
    void traverseTurn(Data& data)
    {
        data.position = data.position.relative(rotDir(data.rotation, DIR_SOUTH), -1);
        add(QStringLiteral("wall_corner"), data.position, data.rotation);
        data.position = data.position.relative(rotDir(data.rotation, DIR_SOUTH), -7);
        data.position = data.position.relative(rotDir(data.rotation, DIR_WEST), -6);
        data.rotation = rotated(data.rotation, CW90);
    }
    void traverseInnerTurn(Data& data)
    {
        data.position = data.position.relative(rotDir(data.rotation, DIR_SOUTH), 6);
        data.position = data.position.relative(rotDir(data.rotation, DIR_EAST), 8);
        data.rotation = rotated(data.rotation, CCW90);
    }

    void addRoom1x1(Pos roomPos, int rotation, int doorDir, const Rooms& rooms)
    {
        int pieceRot = NONE;
        QString roomType = rooms.get1x1(random);
        if (doorDir != DIR_EAST)
        {
            if (doorDir == DIR_NORTH)
                pieceRot = rotated(pieceRot, CCW90);
            else if (doorDir == DIR_WEST)
                pieceRot = rotated(pieceRot, CW180);
            else if (doorDir == DIR_SOUTH)
                pieceRot = rotated(pieceRot, CW90);
            else
                roomType = rooms.get1x1Secret(random);
        }
        // StructureTemplate.getZeroPositionWithTransform((1, 0, 0), NONE, pieceRot, 7, 7)
        int ox = 1, oz = 0;
        switch (pieceRot)
        {
        case CCW90: oz += 6; break;
        case CW90: ox += 6; break;
        case CW180: ox += 6; oz += 6; break;
        default: break;
        }
        pieceRot = rotated(pieceRot, rotation);
        // BlockPos.rotate(rotation)
        int rx = ox, rz = oz;
        switch (rotation)
        {
        case CW90: rx = -oz; rz = ox; break;
        case CW180: rx = -ox; rz = -oz; break;
        case CCW90: rx = oz; rz = -ox; break;
        default: break;
        }
        add(roomType, Pos{roomPos.x + rx, roomPos.y, roomPos.z + rz}, pieceRot);
    }

    void addRoom1x2(Pos roomPos, int rotation, int roomDir, int doorDir, const Rooms& rooms, bool stairs)
    {
        const int E = rotDir(rotation, DIR_EAST), S = rotDir(rotation, DIR_SOUTH), W = rotDir(rotation, DIR_WEST),
            N = rotDir(rotation, DIR_NORTH);
        if (doorDir == DIR_EAST && roomDir == DIR_SOUTH)
            add(rooms.get1x2SideEntrance(random, stairs), roomPos.relative(E, 1), rotation);
        else if (doorDir == DIR_EAST && roomDir == DIR_NORTH)
            add(rooms.get1x2SideEntrance(random, stairs), roomPos.relative(E, 1).relative(S, 6), rotation, LEFT_RIGHT);
        else if (doorDir == DIR_WEST && roomDir == DIR_NORTH)
            add(rooms.get1x2SideEntrance(random, stairs), roomPos.relative(E, 7).relative(S, 6), rotated(rotation, CW180));
        else if (doorDir == DIR_WEST && roomDir == DIR_SOUTH)
            add(rooms.get1x2SideEntrance(random, stairs), roomPos.relative(E, 7), rotation, FRONT_BACK);
        else if (doorDir == DIR_SOUTH && roomDir == DIR_EAST)
            add(rooms.get1x2SideEntrance(random, stairs), roomPos.relative(E, 1), rotated(rotation, CW90), LEFT_RIGHT);
        else if (doorDir == DIR_SOUTH && roomDir == DIR_WEST)
            add(rooms.get1x2SideEntrance(random, stairs), roomPos.relative(E, 7), rotated(rotation, CW90));
        else if (doorDir == DIR_NORTH && roomDir == DIR_WEST)
            add(rooms.get1x2SideEntrance(random, stairs), roomPos.relative(E, 7).relative(S, 6), rotated(rotation, CW90), FRONT_BACK);
        else if (doorDir == DIR_NORTH && roomDir == DIR_EAST)
            add(rooms.get1x2SideEntrance(random, stairs), roomPos.relative(E, 1).relative(S, 6), rotated(rotation, CCW90));
        else if (doorDir == DIR_SOUTH && roomDir == DIR_NORTH)
            add(rooms.get1x2FrontEntrance(random, stairs), roomPos.relative(E, 1).relative(N, 8), rotation);
        else if (doorDir == DIR_NORTH && roomDir == DIR_SOUTH)
            add(rooms.get1x2FrontEntrance(random, stairs), roomPos.relative(E, 7).relative(S, 14), rotated(rotation, CW180));
        else if (doorDir == DIR_WEST && roomDir == DIR_EAST)
            add(rooms.get1x2FrontEntrance(random, stairs), roomPos.relative(E, 15), rotated(rotation, CW90));
        else if (doorDir == DIR_EAST && roomDir == DIR_WEST)
            add(rooms.get1x2FrontEntrance(random, stairs), roomPos.relative(W, 7).relative(S, 6), rotated(rotation, CCW90));
        else if (doorDir == DIR_UP && roomDir == DIR_EAST)
            add(rooms.get1x2Secret(random), roomPos.relative(E, 15), rotated(rotation, CW90));
        else if (doorDir == DIR_UP && roomDir == DIR_SOUTH)
            add(rooms.get1x2Secret(random), roomPos.relative(E, 1).relative(N, 0), rotation);
    }

    void addRoom2x2(Pos roomPos, int rotation, int roomDir, int doorDir, const Rooms& rooms)
    {
        int east = 0, south = 0, rot = rotation, mirror = MIRROR_NONE;
        if (doorDir == DIR_EAST && roomDir == DIR_SOUTH)
            east = -7;
        else if (doorDir == DIR_EAST && roomDir == DIR_NORTH)
        {
            east = -7; south = 6; mirror = LEFT_RIGHT;
        }
        else if (doorDir == DIR_NORTH && roomDir == DIR_EAST)
        {
            east = 1; south = 14; rot = rotated(rotation, CCW90);
        }
        else if (doorDir == DIR_NORTH && roomDir == DIR_WEST)
        {
            east = 7; south = 14; rot = rotated(rotation, CCW90); mirror = LEFT_RIGHT;
        }
        else if (doorDir == DIR_SOUTH && roomDir == DIR_WEST)
        {
            east = 7; south = -8; rot = rotated(rotation, CW90);
        }
        else if (doorDir == DIR_SOUTH && roomDir == DIR_EAST)
        {
            east = 1; south = -8; rot = rotated(rotation, CW90); mirror = LEFT_RIGHT;
        }
        else if (doorDir == DIR_WEST && roomDir == DIR_NORTH)
        {
            east = 15; south = 6; rot = rotated(rotation, CW180);
        }
        else if (doorDir == DIR_WEST && roomDir == DIR_SOUTH)
        {
            east = 15; mirror = FRONT_BACK;
        }
        const Pos pos = roomPos.relative(rotDir(rotation, DIR_EAST), east).relative(rotDir(rotation, DIR_SOUTH), south);
        add(rooms.get2x2(random), pos, rot, mirror);
    }

    LegacyRng& random;
    std::vector<MansionPiece>& pieces;
    int startX = 0, startY = 0;
};

} // namespace

bool mansionChests(const GameData& gd, const Decoration& deco, int cx, int cz, std::vector<Chest> *chests, QString *error)
{
    LegacyRng r = largeFeatureRng(deco.seed, cx, cz);
    const int rotation = r.nextInt(4);
    const Pos origin{cx * 16 + 7, 64, cz * 16 + 7};
    MansionGrid grid(r);
    std::vector<MansionPiece> list;
    Placer placer(r, list);
    placer.createMansion(origin, rotation, grid);
    std::vector<Placed> placed;
    std::vector<Box> boxes;
    for (const MansionPiece& mp : list)
    {
        Placed p;
        p.t = gd.priv()->templ(QStringLiteral("woodland_mansion/") + mp.name);
        if (!p.t)
            p.t = std::make_shared<Template>();     // the game uses an empty template
        p.x = mp.pos.x;
        p.y = mp.pos.y;
        p.z = mp.pos.z;
        p.rot = mp.rot;
        p.mirror = mp.mirror;
        placed.push_back(p);
        boxes.push_back(p.t->sx > 0 ? p.box() : Box{p.x, p.y, p.z, p.x, p.y, p.z});
    }
    if (list.empty())
    {
        *error = QStringLiteral("The mansion layout could not be generated.");
        return false;
    }
    for (const auto& ch : chunksOf(boxes))
    {
        DecoRng dr = deco.at(ch.first, ch.second);
        for (size_t i = 0; i < placed.size(); i++)
        {
            if (!boxes[i].inChunk(ch.first, ch.second) || placed[i].t->palettes.empty())
                continue;
            placeTemplate(placed[i], ch.first, ch.second, dr, chests, [&](const TemplateBlock& b, int wx, int wy, int wz) {
                if (!b.marker.startsWith(QLatin1String("Chest")))
                    return;
                // createChest: not where a chest already stands
                for (const Chest& c : *chests)
                    if (c.x == wx && c.y == wy && c.z == wz)
                        return;
                Chest c;
                c.table = QStringLiteral("minecraft:chests/woodland_mansion");
                c.x = wx;
                c.y = wy;
                c.z = wz;
                drawLootSeed(dr, &c);
                chests->push_back(c);
            });
        }
    }
    // the mansion stands on the lowest terrain of a 5 x 5 area: heights relative to y 64
    for (Chest& c : *chests)
        c.yExact = false;
    return true;
}

} // namespace detail
} // namespace loot
