#ifndef LOOTSEARCH_H
#define LOOTSEARCH_H

// The seed search of the loot tool: seeds with a structure whose containers
// hold at least N of an item (or an item with the most enchantments).
//
// Most structures are placed and laid out by randoms that take only the
// lower 48 bits of the seed (java.util.Random), while the loot seeds come
// from the decoration random, which takes all 64 bits. The 65536 seeds that
// share their lower 48 bits (a "family") therefore share positions and
// layouts. For the kinds where that holds, the search works family by
// family: positions, layouts and which random number of which chunk each
// container's loot seed is, once per family ("plan"); then per seed only
// what depends on all 64 bits: the overworld biomes (Nether and End biomes
// take 48 bits too) and the loot. The results are the same as seed by seed.

#include "loot.h"

#include <QString>

#include <atomic>
#include <functional>
#include <memory>
#include <cstdint>
#include <vector>

namespace loot
{

struct SearchSpec
{
    int mc = 0;
    uint32_t genFlags = 0;      // LARGE_BIOMES, AMPLIFIED
    int kind = STRUCT_END_CITY;
    int item = -1;              // GameData item; -1: most enchantments on one item
    int minCount = 1;
    bool wholeStructure = false;    // count over all containers of a structure
    int radius = 1000;          // distance of the structure from (0, 0)
    int strongholdCount = 3;    // strongholds: the first ones
    // overworld kinds by families: 0 the faster order (measured), 1 the
    // biome test first, 2 the loot first (tests)
    int order = 0;
    // tests: evaluate every table (also those that cannot give the item)
    bool noSkip = false;
};

struct SearchHit
{
    uint64_t seed = 0;
    int kind = 0;
    int x = 0, z = 0;
    int value = 0;
    bool exact = true;
};

// The terrain of a seed for the kinds that follow it (villages, outposts,
// camps, mineshafts): @exact whether it is the game's, @solid the fill.
using TerrainSource = std::function<TerrainFn(uint64_t seed, bool *exact, SolidFn *solid)>;

// The order of the search: index i is seed ((i mod 65536) << 48) + i / 65536,
// so 65536 consecutive indices are one family. A bijection on 64 bits:
// searchIndexOf(searchSeedAt(i)) == i.
inline uint64_t searchSeedAt(uint64_t index) { return (index << 48) | (index >> 16); }
inline uint64_t searchIndexOf(uint64_t seed) { return (seed << 16) | (seed >> 48); }
enum { SEARCH_FAMILY = 65536 };

// One search: the settings and the plans the threads share.
class SeedSearch
{
public:
    SeedSearch(std::shared_ptr<const GameData> gd, const SearchSpec& spec, TerrainSource terrain = TerrainSource());
    ~SeedSearch();
    SeedSearch(const SeedSearch&) = delete;
    SeedSearch& operator=(const SeedSearch&) = delete;

    const SearchSpec& spec() const;
    const GameData& data() const;
    // Whether the kind is searched by families (else seed by seed; the
    // order of the indices is the same).
    bool byFamily() const;
    // Whether the biome test of the kind starts with a test of the depth
    // (ancient cities: a bound proved from the biome parameters).
    bool depthPrefilter() const;

    struct Private;
    Private *priv() const { return d.get(); }

private:
    std::unique_ptr<Private> d;
};

// The work of one thread.
class SeedChecker
{
public:
    explicit SeedChecker(SeedSearch& search);
    ~SeedChecker();

    // While *quit is set, the checks return early (nullable).
    void setQuit(const std::atomic_bool *quit);
    // The seeds of the indices [first, first + count) (searchSeedAt()).
    // Returns how many were checked: fewer if stopped (the hits of a seed
    // are given out only when it is complete).
    int checkIndices(uint64_t first, int count, std::vector<SearchHit> *hits);
    // One seed, the direct way: positions, layouts and loot of this seed
    // alone. The reference of the family search (tests). False if stopped.
    bool checkSeed(uint64_t seed, std::vector<SearchHit> *hits);

    // Tests: the family plan of @seed against the analysis of the seed
    // (structureLoot()): which structures generate, and per container the
    // loot table, loot seed and exact flag. Returns the differences.
    long verifyFamily(uint64_t seed, QString *report);
    long containersChecked = 0;     // structures compared by verifyFamily()

    // Tests: the depth of the prefilter must be the one of the biome
    // lookup. Counts the candidates of family searches whose depth differed
    // (with checkDepth set before).
    bool checkDepth = false;
    long depthDifferent = 0, depthChecked = 0;

private:
    struct State;
    std::unique_ptr<State> st;
};

// The search on threads. Each thread takes batches of indices (of about
// 100 ms); a stop ends them at the next seed, and the unfinished parts are
// searched first when the search goes on, so no seed is left out or
// searched twice.
class SearchRunner
{
public:
    explicit SearchRunner(SeedSearch& search);
    ~SearchRunner();

    // Starts at @firstIndex; @keep: the hits kept between takeHits() (the
    // best ones by value, 0: all); @endIndex: where to stop (tests).
    void start(uint64_t firstIndex, int threads, size_t keep, uint64_t endIndex = UINT64_MAX);
    // Goes on after stop().
    void resume(int threads);
    void stop();
    bool running() const;
    bool finished() const;          // up to endIndex
    uint64_t resumeIndex() const;   // the first index not searched yet
    uint64_t checked() const;       // seeds checked since start() or resume()
    // the hits since the last call; @found: how many there were
    std::vector<SearchHit> takeHits(uint64_t *found);

private:
    struct Private;
    std::unique_ptr<Private> d;
};

} // namespace loot

#endif // LOOTSEARCH_H
