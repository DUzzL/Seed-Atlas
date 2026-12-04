// Prints the overworld biome parameter points of OverworldBiomeBuilder in list order:
// "<index> <biome> t0 t1 h0 h1 c0 c1 e0 e1 d0 d1 w0 w1 offset"
import java.lang.reflect.Method;
import java.util.function.Consumer;
import com.mojang.datafixers.util.Pair;
import net.minecraft.world.level.biome.Climate;
import net.minecraft.world.level.biome.OverworldBiomeBuilder;

public class BiomeDump {
    public static void main(String[] args) throws Exception {
        OverworldBiomeBuilder b = new OverworldBiomeBuilder();
        Method m = OverworldBiomeBuilder.class.getDeclaredMethod("addBiomes", Consumer.class);
        m.setAccessible(true);
        int[] n = {0};
        Consumer<Pair<Climate.ParameterPoint, Object>> c = p -> {
            Climate.ParameterPoint q = p.getFirst();
            String key = p.getSecond().toString();
            StringBuilder sb = new StringBuilder();
            sb.append(n[0]++).append(' ').append(key.replaceAll(".*minecraft:([a-z_]+).*", "$1"));
            for (Climate.Parameter r : new Climate.Parameter[]{q.temperature(), q.humidity(), q.continentalness(), q.erosion(), q.depth(), q.weirdness()})
                sb.append(' ').append(r.min()).append(' ').append(r.max());
            sb.append(' ').append(q.offset());
            System.out.println(sb);
        };
        m.invoke(b, c);
    }
}
