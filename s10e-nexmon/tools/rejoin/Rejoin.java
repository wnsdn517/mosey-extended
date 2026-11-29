import android.content.AttributionSource;
import android.os.Bundle;
import android.os.IBinder;
import android.system.Os;

import java.lang.reflect.Method;
import java.util.List;

/**
 * Connects to a saved network without waiting for a scan.
 *
 * After a share session the framework joins again only once a full scan has finished (S10e: about
 * 3 s). Asking for the network the phone was on starts the connection at once, as choosing it in
 * Settings does. moseynex remembers its name and runs this as root with app_process.
 *
 * Arguments: [-n] SSID. With -n the matching network is only printed.
 * Exit status: 0 asked to connect (or -n found it), 1 nothing to do, 2 failed.
 */
public class Rejoin {
    private static final String PACKAGE = "com.android.shell";
    private static final int SHELL_UID = 2000;

    /** Calls a method of IWifiManager, whose caller arguments differ between Android versions. */
    private static Object call(Object target, String name, Object... values) throws Exception {
        for (Method m : target.getClass().getMethods()) {
            if (!m.getName().equals(name)) {
                continue;
            }
            Class<?>[] types = m.getParameterTypes();
            Object[] args = new Object[types.length];
            int next = 0;
            for (int i = 0; i < types.length; i++) {
                if (types[i] == String.class) {
                    args[i] = PACKAGE;        // the package name; a feature id may be any text
                } else if (types[i] == Bundle.class) {
                    Bundle extras = new Bundle();     // who asks: required by the framework
                    extras.putParcelable("EXTRA_PARAM_KEY_ATTRIBUTION_SOURCE",
                            new AttributionSource.Builder(SHELL_UID).setPackageName(PACKAGE).build());
                    args[i] = extras;
                } else {
                    args[i] = values[next++];
                }
            }
            return m.invoke(target, args);
        }
        throw new NoSuchMethodException(name);
    }

    public static void main(String[] argv) {
        boolean dryRun = argv.length == 2 && argv[0].equals("-n");
        if (argv.length != 1 && !dryRun) {
            System.out.println("usage: Rejoin [-n] SSID");
            System.exit(2);
        }
        String quoted = "\"" + argv[argv.length - 1] + "\"";
        try {
            Os.setuid(SHELL_UID);              // the identity the package name belongs to
            IBinder binder = (IBinder) Class.forName("android.os.ServiceManager")
                    .getMethod("getService", String.class).invoke(null, "wifi");
            Object wifi = Class.forName("android.net.wifi.IWifiManager$Stub")
                    .getMethod("asInterface", IBinder.class).invoke(null, binder);
            if ((Integer) call(wifi, "getWifiEnabledState") != 3) {      // WIFI_STATE_ENABLED
                System.out.println("Wi-Fi is off");
                System.exit(1);
            }
            Object slice = call(wifi, "getPrivilegedConfiguredNetworks");
            if (slice == null) {
                System.out.println("failed: no network list");
                System.exit(2);
            }
            List<?> networks = (List<?>) slice.getClass().getMethod("getList").invoke(slice);
            for (Object config : networks) {
                Class<?> c = config.getClass();
                if (!quoted.equals(c.getField("SSID").get(config))) {
                    continue;
                }
                int id = c.getField("networkId").getInt(config);
                if (dryRun) {
                    System.out.println("network id " + id);
                    System.exit(0);
                }
                boolean ok = (Boolean) call(wifi, "enableNetwork", id, true);
                System.out.println("connect to network " + id + ": " + ok);
                System.exit(ok ? 0 : 2);
            }
            System.out.println("not a saved network (" + networks.size() + " saved)");
            System.exit(1);
        } catch (Throwable e) {
            Throwable cause = e.getCause() != null ? e.getCause() : e;
            System.out.println("failed: " + cause);
            System.exit(2);
        }
    }
}
