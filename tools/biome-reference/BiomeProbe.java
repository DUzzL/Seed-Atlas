// Launcher for an unobfuscated (26.1+) vanilla dedicated server that, once the
// server is ready, prints the overworld noise biomes (the 4x4x4 cells that the
// biome search of strongholds and structures reads) of a square of cells, in
// the order of BiomeSource.findBiomeHorizontal() (z, then x), and the
// stronghold positions of the world (as RingDump.java) and the world spawn
// ("PROBE SPAWN <x> <z>"), then stops it.
//
// Environment: PROBE="<block x>,<block y>,<block z>,<radius in blocks>";
// PROBE_LEVEL=nether reads the cells of the Nether (then without spawn and rings)
// Output lines: "PROBE <quart x> <quart z> <biome>", "PROBE RING <index> <chunk x>
// <chunk z>" and "PROBE END".
// Needs: --add-opens java.base/java.lang=ALL-UNNAMED

import java.lang.reflect.Field;
import java.util.List;
import java.util.concurrent.atomic.AtomicReference;

import net.minecraft.core.Holder;
import net.minecraft.core.QuartPos;
import net.minecraft.server.MinecraftServer;
import net.minecraft.server.level.ServerLevel;
import net.minecraft.world.level.ChunkPos;
import net.minecraft.world.level.biome.Biome;
import net.minecraft.world.level.biome.BiomeSource;
import net.minecraft.world.level.chunk.ChunkGeneratorStructureState;
import net.minecraft.world.level.levelgen.structure.StructureSet;
import net.minecraft.world.level.levelgen.structure.placement.ConcentricRingsStructurePlacement;
import net.minecraft.world.level.levelgen.structure.placement.StructurePlacement;

public class BiomeProbe {
    public static void main(String[] args) throws Exception {
        Thread watcher = new Thread(BiomeProbe::watch, "BiomeProbe");
        watcher.setDaemon(true);
        watcher.start();
        net.minecraft.server.Main.main(args);
    }

    private static MinecraftServer serverOf(Thread t) throws Exception {
        Field holderF = Thread.class.getDeclaredField("holder");
        holderF.setAccessible(true);
        Object holder = holderF.get(t);
        Field taskF = holder.getClass().getDeclaredField("task");
        taskF.setAccessible(true);
        Object task = taskF.get(holder);
        for (Field f : task.getClass().getDeclaredFields()) {
            f.setAccessible(true);
            if (f.get(task) instanceof AtomicReference<?> ref && ref.get() instanceof MinecraftServer ms)
                return ms;
        }
        return null;
    }

    private static void watch() {
        try {
            MinecraftServer server = null;
            while (server == null) {
                for (Thread t : Thread.getAllStackTraces().keySet())
                    if ("Server thread".equals(t.getName())) server = serverOf(t);
                if (server == null) Thread.sleep(200);
            }
            Field ready = MinecraftServer.class.getDeclaredField("isReady");
            ready.setAccessible(true);
            while (!ready.getBoolean(server)) Thread.sleep(200);

            // PROBE_LEVEL=nether: the cells of the Nether instead (no spawn, no rings)
            boolean nether = "nether".equals(System.getenv("PROBE_LEVEL"));
            ServerLevel level = nether ? server.getLevel(net.minecraft.world.level.Level.NETHER) : server.overworld();
            String[] p = System.getenv("PROBE").split(",");
            int x = Integer.parseInt(p[0]), y = Integer.parseInt(p[1]), z = Integer.parseInt(p[2]);
            int r = Integer.parseInt(p[3]);
            BiomeSource src = level.getChunkSource().getGenerator().getBiomeSource();
            // the resolver of findBiomeHorizontal() itself
            var resolver = src.createCachingResolver(level.getChunkSource().randomState());
            int qx = QuartPos.fromBlock(x), qy = QuartPos.fromBlock(y), qz = QuartPos.fromBlock(z);
            int qr = QuartPos.fromBlock(r);
            StringBuilder out = new StringBuilder();
            for (int dz = -qr; dz <= qr; dz++)
                for (int dx = -qr; dx <= qr; dx++) {
                    Holder<Biome> b = resolver.getNoiseBiome(qx + dx, qy, qz + dz);
                    out.append("PROBE ").append(qx + dx).append(' ').append(qz + dz).append(' ')
                       .append(b.unwrapKey().map(k -> k.identifier().getPath()).orElse("?")).append('\n');
                }
            // PROBE_CLIMATE="qx,qz;qx,qz;...": the climate of single cells, from the
            // sampler inside the resolver ("PROBE CLIMATE qx qy qz t h c e d w")
            String cells = System.getenv("PROBE_CLIMATE");
            if (cells != null && !cells.isEmpty()) {
                Object sampler = null;
                for (Class<?> k = resolver.getClass(); k != null && sampler == null; k = k.getSuperclass())
                    for (Field f : k.getDeclaredFields()) {
                        f.setAccessible(true);
                        Object v = f.get(resolver);
                        if (v instanceof net.minecraft.world.level.biome.Climate.Sampler) sampler = v;
                    }
                if (sampler == null)
                    out.append("PROBE CLIMATE none in ").append(resolver.getClass().getName()).append('\n');
                for (String c : cells.split(";")) {
                    if (sampler == null) break;
                    String[] q = c.split(",");
                    int cx = Integer.parseInt(q[0]), cz = Integer.parseInt(q[1]);
                    var t = ((net.minecraft.world.level.biome.Climate.Sampler) sampler).sample(cx, qy, cz);
                    // the biome of a search without history: in a thread of its own (the
                    // R-tree keeps the last result per thread)
                    final int fx = cx, fz = cz;
                    final String[] fresh = new String[1];
                    Thread th = new Thread(() -> fresh[0] = resolver.getNoiseBiome(fx, qy, fz)
                        .unwrapKey().map(k -> k.identifier().getPath()).orElse("?"));
                    th.start();
                    th.join();
                    out.append("PROBE FRESH ").append(cx).append(' ').append(cz).append(' ').append(fresh[0]).append('\n');
                    out.append("PROBE CLIMATE ").append(cx).append(' ').append(qy).append(' ').append(cz)
                       .append(' ').append(t.temperature()).append(' ').append(t.humidity())
                       .append(' ').append(t.continentalness()).append(' ').append(t.erosion())
                       .append(' ').append(t.depth()).append(' ').append(t.weirdness()).append('\n');
                }
            }
            if (nether) {
                out.append("PROBE END\n");
                System.out.print(out);
                System.out.flush();
                server.halt(false);
                return;
            }
            var spawn = level.getRespawnData().globalPos().pos();
            out.append("PROBE SPAWN ").append(spawn.getX()).append(' ').append(spawn.getZ()).append('\n');
            ChunkGeneratorStructureState state = level.getChunkSource().getGeneratorState();
            for (Holder<StructureSet> set : state.possibleStructureSets()) {
                StructurePlacement pl = set.value().placement();
                if (!(pl instanceof ConcentricRingsStructurePlacement rings)) continue;
                List<ChunkPos> list = state.getRingPositionsFor(rings);
                for (int i = 0; list != null && i < list.size() && i < 12; i++)
                    out.append("PROBE RING ").append(i).append(' ').append(list.get(i).x()).append(' ')
                       .append(list.get(i).z()).append('\n');
            }
            out.append("PROBE END\n");
            System.out.print(out);
            System.out.flush();
            server.halt(false);
        } catch (Throwable e) {
            System.out.println("PROBE ERROR " + e);
            e.printStackTrace(System.out);
            System.out.flush();
        }
    }
}
