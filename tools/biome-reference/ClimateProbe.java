// Launcher for an unobfuscated (26.4+) vanilla dedicated server that, once the
// server is ready, samples the climate of whole chunks as the game does when
// it fills their biomes (ChunkGenerator.doCreateNoiseBiomes(): the climate
// sampler of a sampler context with caches, sampleVolume() over the chunk's
// quart cells, 4 x height/4 x 4 at steps of 4 blocks) and prints the six
// values as the bits of the floats, then stops the server.
//
// Environment: PROBE_CHUNKS="<chunk x>,<chunk z>;..."; PROBE_LEVEL=nether or
// end for another dimension (default: the overworld)
// Output lines: "CLIMATE <block x> <block y> <block z> <t> <h> <c> <e> <d> <w>"
// (hexadecimal bits of the floats) and "CLIMATE END".
// Needs: --add-opens java.base/java.lang=ALL-UNNAMED

import java.lang.reflect.Field;
import java.util.concurrent.atomic.AtomicReference;

import net.minecraft.server.MinecraftServer;
import net.minecraft.server.level.ServerLevel;
import net.minecraft.world.level.Level;
import net.minecraft.world.level.biome.Climate;
import net.minecraft.world.level.levelgen.RandomState;
import net.minecraft.world.level.levelgen.densityfunction.DensityBuffer;
import net.minecraft.world.level.levelgen.densityfunction.DensityVolume;
import net.minecraft.world.level.levelgen.densityfunction.SamplerContext;

public class ClimateProbe {
    public static void main(String[] args) throws Exception {
        Thread watcher = new Thread(ClimateProbe::watch, "ClimateProbe");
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

            String which = System.getenv("PROBE_LEVEL");
            ServerLevel level = "nether".equals(which) ? server.getLevel(Level.NETHER)
                : "end".equals(which) ? server.getLevel(Level.END) : server.overworld();
            RandomState random = level.getChunkSource().randomState();
            // as doCreateNoiseBiomes(): a context with caches (its buffer pool
            // does not change the values)
            Climate.Sampler sampler = random.createClimateSampler(SamplerContext.builder().enableCaches().build());
            int minY = level.getMinY(), height = level.getHeight();
            StringBuilder out = new StringBuilder();
            for (String c : System.getenv("PROBE_CHUNKS").split(";")) {
                String[] p = c.split(",");
                int cx = Integer.parseInt(p[0].trim()), cz = Integer.parseInt(p[1].trim());
                DensityVolume volume = new DensityVolume(4, height / 4, 4, cx * 16, minY, cz * 16, 4, 4, 4);
                DensityBuffer[] b = new DensityBuffer[6];
                for (int k = 0; k < 6; k++)
                    b[k] = DensityBuffer.createUnpooled(volume.size());
                sampler.temperature().sampleVolume(b[0], volume);
                sampler.humidity().sampleVolume(b[1], volume);
                sampler.continentalness().sampleVolume(b[2], volume);
                sampler.erosion().sampleVolume(b[3], volume);
                sampler.depth().sampleVolume(b[4], volume);
                sampler.weirdness().sampleVolume(b[5], volume);
                for (int x = 0; x < 4; x++)
                    for (int z = 0; z < 4; z++)
                        for (int y = 0; y < height / 4; y++) {
                            int i = volume.indexUnchecked(x, y, z);
                            out.append("CLIMATE ").append(volume.blockX(x)).append(' ').append(volume.blockY(y))
                               .append(' ').append(volume.blockZ(z));
                            for (int k = 0; k < 6; k++)
                                out.append(' ').append(Integer.toHexString(Float.floatToRawIntBits(b[k].get(i))));
                            out.append('\n');
                        }
            }
            out.append("CLIMATE END\n");
            System.out.print(out);
            System.out.flush();
            server.halt(false);
        } catch (Throwable e) {
            System.out.println("CLIMATE ERROR " + e);
            e.printStackTrace(System.out);
            System.out.flush();
        }
    }
}
