// Prints the keys of every built-in registry of an unobfuscated (26.1+) server jar:
// "<registry> <key>", sorted, for diffs between versions.
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import net.minecraft.SharedConstants;
import net.minecraft.core.Registry;
import net.minecraft.core.registries.BuiltInRegistries;
import net.minecraft.server.Bootstrap;

public class RegistryDump {
    public static void main(String[] args) {
        SharedConstants.tryDetectVersion();
        Bootstrap.bootStrap();
        List<String> out = new ArrayList<>();
        for (Registry<?> r : BuiltInRegistries.REGISTRY)
            for (Object k : r.keySet())
                out.add(r.key().identifier() + " " + k);
        Collections.sort(out);
        out.forEach(System.out::println);
    }
}
