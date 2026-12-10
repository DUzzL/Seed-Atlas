# Seed Atlas

Seed Atlas is a desktop app for exploring Minecraft seeds. Type in a seed and you
get the world's map in a second or two: biomes, structures, strongholds, the
terrain. If you don't have a seed yet, it can go looking for one. You describe what
you want ("a jungle right at spawn", "two villages close together", "a portal with
all 12 eyes") and it works through seeds very quickly, often hundreds of
thousands or millions per second, until it finds matches.

Everything runs locally on your computer. There's no account, no server and no
waiting in a queue.

![The Seed Finder next to the biome map](docs/screenshots/finder.png)

## Download

**[Get the latest release](https://github.com/DUzzL/Seed-Atlas/releases)**: Windows
(x64 installer), macOS (Apple silicon and Intel) and Linux (Flatpak).

Please read the notes on the release page before you install. The builds aren't
signed, so Windows SmartScreen or macOS Gatekeeper may ask you to confirm once. The
Windows and Linux packages need an x86-64-v3 processor with AVX2.

Questions, ideas or a bug? [Join the Discord](https://discord.gg/3JWHpKsZsR).

## What you can do with it

### Look at any world

Pick a version, enter a seed, and drag around the map. You can switch between the
Overworld, the Nether and the End, turn structures on and off in the sidebar, and
hover anywhere to see the biome and coordinates. The **Terrain** layer shades the
map like the real landscape, with Minecraft-like surface colours and hills you can
actually read.

The default picker covers Minecraft 1.1 through 26.4, including the new Ice Caves
biome (26.4 was checked against its first Release Candidate). Large Biomes worlds are supported too, and so are Amplified worlds (1.18 and
newer) with their real terrain heights, checked against vanilla servers.

![Terrain view of the Overworld](docs/screenshots/terrain.jpg)

### Find the seed you want

The **Seed Finder** lets you stack up conditions: structures within a certain
distance, biomes in an area, how much of an area a biome covers, slime chunks,
spawn position, and more. You can nest conditions with AND/OR/NOT, or write your own
filter in Lua when the built-in ones aren't enough. A few example searches come with
the app to get you started.

Some things that make longer searches nicer:

- It uses every CPU thread you give it, and for some searches the GPU as well.
- A new search starts at a random seed, so two searches don't find the same seeds
  first. It wraps around at the end, so nothing is skipped.
- Result columns can show the number of matching structures, the distance to the
  nearest one or a biome's coverage, and you can sort by them to see the best
  seeds first.
- Conditions can be measured from the world spawn instead of 0, 0.
- Searches are saved as session files, so you can stop and pick up where you left
  off later. There's also a headless mode for running searches without a window.

### End portals

The **End portals** tab shows which frames of each stronghold's portal already hold
an eye of ender, so you know before you get there. You can also search for seeds
with lots of eyes, all the way up to a portal that's already complete with 12 eyes.
This works for Minecraft 1.18 and newer, and the results have been compared with
real servers. You can choose how many strongholds per seed to look at.

![Eyes of ender in the End portals of a seed](docs/screenshots/portals.jpg)

### Loot

<img align="right" width="340" src="docs/screenshots/loot.png" alt="Chest contents of a desert pyramid">

The **Loot** tool shows what's inside the chests, barrels, pots and dispensers of
structures: desert pyramids, ancient cities, trial chambers, bastions, End cities
and the rest. Right-click a structure on the map and pick **Show loot...**, or go
through every structure in an area at once.

You can also search for seeds the other way round, for example "a seed with at
least 10 enchanted golden apples in one ancient city".

Loot works for Minecraft 1.21.1 through 26.4. For most structures the result is
exact. Strongholds, villages, mineshafts and a few others depend on details the app
can't fully reproduce, so those are clearly marked as estimates.

<br clear="right">

### Datapack worlds

Drop in worldgen datapacks or mod jars (zip, jar or a folder) and Seed Atlas shows
the world they would generate for your seed: the packs' own biomes with their
names and colours, their structures and the terrain height. You can run seed
searches and the biome and structure analysis on these worlds too. All of it is
computed on your own machine.

How much works depends on the version:

| Minecraft version | Biomes and search | Structures | Heights, Nether and End |
|---|---|---|---|
| 1.18.2 | yes | no | yes |
| 1.19.2, 1.19.4, 1.20.6 | yes | yes | yes |
| 1.21.1 to 1.21.11, 26.1, 26.2 | yes | yes | yes |
| 26.3, 26.4 | yes | no | no |

The **Check packs** button writes a short report about what loaded, what didn't,
and why.

### Analysis tools

Next to the map there are tools for the world you're looking at: count biomes and
structures in an area (or across a whole list of seeds), locate biomes, find
areas packed with slime chunks, and export the results.

### A note on game data

Datapack worlds and the Loot tool need Minecraft's own game data. Seed Atlas doesn't
ship it and never goes looking through other programs' folders. You either pick a
Minecraft file yourself, or you agree to let the app download the official client
from Mojang (the download is checked before it's used). The map, the Seed Finder
and End portals work without any of this.

## Make it yours

The settings window has colour themes for light and dark mode, a contrast slider,
font choices and options for how many threads the app may use. Changes apply right
away.

## Seed Atlas for AI assistants (MCP)

Seed Atlas can also run as an [MCP](https://modelcontextprotocol.io) server, so an
AI assistant like Claude Desktop or Claude Code can look at worlds and run seed
searches for you. Started as `seed-atlas --mcp`, it opens no window and talks MCP
over standard input and output. In the app, **Settings → MCP** shows the exact
command for your installation and copies a ready-made configuration entry.

Claude Code:

    claude mcp add seed-atlas -- /path/to/seed-atlas --mcp

Claude Desktop (`claude_desktop_config.json`):

    {
      "mcpServers": {
        "seed-atlas": {
          "command": "/Applications/Seed Atlas.app/Contents/MacOS/seed-atlas",
          "args": ["--mcp"]
        }
      }
    }

Seeds are passed and returned as decimal strings, coordinates are block
coordinates. The tools:

- `server_info`: versions, world types, structure types, biomes, rights and limits
- `biome_at`, `surface_height`: the biome or terrain height at positions
- `biome_map`: the biomes of an area as a compact character grid with a legend
- `structures_in_area`, `nearest_structure`: structures with positions and details
- `spawn`, `strongholds`, `end_portals`: spawn, strongholds and the eyes of their
  End portals
- `biome_stats`, `structure_stats`: the Biomes and Structures analyses for one or
  more seeds
- `start_search`, `search_status`, `search_results`, `stop_search`: Seed Finder
  searches in the background (structure, biome, spawn and stronghold conditions, or
  any condition of the app as a `#Cond:` line), optionally from a random start,
  around the spawn and with value columns
- `load_datapacks`, `datapack_info`, `unload_datapacks`: datapack worlds from local
  packs; the returned handle works with the tools above. The game data is the file
  chosen or downloaded in the app; the server never downloads anything itself.
- `export_search`: writes search results to a file (only with the write right)

**Settings → MCP** decides what an assistant is allowed to do. "Read and compute"
(the default) allows queries, analyses and searches, but no files are written and
the app's settings are never changed. "Also write files" additionally allows
exporting to paths the assistant names. You can also limit the search threads and
how long a search may run. The server reads these settings when it starts.

## Building from source

The source of every release is attached to it as `Seed-Atlas-<version>-Source.zip`;
see [SOURCE_CODE.md](SOURCE_CODE.md). Seed Atlas is a Qt 6 application. In a build
folder outside the repository:

    qmake6 /path/to/Seed-Atlas/seed-atlas.pro CONFIG+=release
    make -j8

## License

Seed Atlas is licensed under the [GNU GPLv3](LICENSE). Attribution and bundled
component licenses are documented in [LEGAL_NOTICE.md](LEGAL_NOTICE.md) and
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

Seed Atlas is based on cubiomes-viewer by Cubitect.

Seed Atlas is not an official Minecraft product and is not associated with
Mojang or Microsoft.
