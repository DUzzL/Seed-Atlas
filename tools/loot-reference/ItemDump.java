// Launcher for an unobfuscated (26.1+) vanilla dedicated server that, once the
// server is ready, prints the item properties that loot generation depends on
// but that the game keeps in code, not in its data files: maximum stack size,
// the enchantable component and maximum damage. Then it ends the process (the
// world is a throwaway one, see loot_reference.py items).
//
// Output lines: "ITEMDUMP <id> <max stack size> <enchantable or 0> <max damage or 0>"
// and "ITEMDUMP END".
//
// Needs: --add-opens java.base/java.lang=ALL-UNNAMED (to read the server
// thread's Runnable, which holds the only reference to the server instance).

import java.lang.reflect.Field;
import java.util.concurrent.atomic.AtomicReference;

import net.minecraft.core.component.DataComponents;
import net.minecraft.core.registries.BuiltInRegistries;
import net.minecraft.server.MinecraftServer;
import net.minecraft.world.item.Item;
import net.minecraft.world.item.ItemStack;
import net.minecraft.world.item.enchantment.Enchantable;

public class ItemDump {
    public static void main(String[] args) throws Exception {
        Thread watcher = new Thread(ItemDump::watch, "ItemDump");
        watcher.setDaemon(true);
        watcher.start();
        net.minecraft.server.Main.main(args);
    }

    private static MinecraftServer findServer() throws Exception {
        for (Thread t : Thread.getAllStackTraces().keySet()) {
            if (!"Server thread".equals(t.getName())) continue;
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
        }
        return null;
    }

    private static void watch() {
        try {
            MinecraftServer server = null;
            while (server == null) {
                server = findServer();
                if (server == null) Thread.sleep(200);
            }
            Field ready = MinecraftServer.class.getDeclaredField("isReady");
            ready.setAccessible(true);
            while (!ready.getBoolean(server)) Thread.sleep(200);
            StringBuilder out = new StringBuilder();
            for (Item item : BuiltInRegistries.ITEM) {
                ItemStack stack = new ItemStack(item);
                Enchantable e = stack.get(DataComponents.ENCHANTABLE);
                Integer dmg = stack.get(DataComponents.MAX_DAMAGE);
                out.append("ITEMDUMP ").append(BuiltInRegistries.ITEM.getKey(item)).append(' ')
                   .append(stack.getMaxStackSize()).append(' ')
                   .append(e == null ? 0 : e.value()).append(' ')
                   .append(dmg == null ? 0 : dmg).append('\n');
            }
            out.append("ITEMDUMP END\n");
            System.out.print(out);
            System.out.flush();
        } catch (Throwable e) {
            System.out.println("ITEMDUMP ERROR " + e);
            e.printStackTrace(System.out);
        }
        System.out.flush();
        Runtime.getRuntime().halt(0);
    }
}
