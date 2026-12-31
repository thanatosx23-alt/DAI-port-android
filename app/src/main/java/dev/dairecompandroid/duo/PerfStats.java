package dev.dairecompandroid.duo;

import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.app.ActivityManager;
import android.os.BatteryManager;
import android.os.PowerManager;

import java.io.BufferedReader;
import java.io.FileReader;
import java.util.Arrays;
import java.util.Locale;
import java.util.Map;

/**
 * The performance numbers, the same for the deck's Perf tab and the overlay on the main
 * screen (the "Performance tab/overlay" option): the game's frames a second and the
 * screen's, the frame time, the 1% low, the power drawn, the battery and the GPU.
 *
 * <p>Fed the frame counts the native side keeps ({now ns, the game's swaps, the panel's
 * presents, then the game's last frame intervals in ns, oldest first - up to 1,000):
 * the rates over at least half a second; the frame time the average of the last second's
 * intervals; the 1% low the rate of the 99th-percentile interval over all the intervals
 * kept (about 16 s at 60). The power is the battery's: its current times its voltage
 * (BatteryManager), read at most once a second - on the charger the charger feeds the
 * device and the battery's own draw says nothing, so it says so.
 */
final class PerfStats {

    /** Not yet known. */
    static final double NONE = -1;

    double gameFps = NONE;
    double screenFps = NONE;
    /** The average of the last second's frame times, ms. */
    double frameMs = NONE;
    /** The slowest frame kept, ms. */
    double slowestMs = NONE;
    /** The rate of the 99th-percentile frame time over the frames kept. */
    double onePercentLow = NONE;
    /** The same for the 99.9th percentile (with 1,000 frames kept, about the slowest). */
    double pointOnePercentLow = NONE;
    /** The app's CPU use over the last read, in % of one core (all its threads). */
    double cpuPercent = NONE;
    int cpuCores = Runtime.getRuntime().availableProcessors();
    /** The fastest core's clock now, MHz, where it can be read. */
    long cpuMhz = -1;
    /** The app's resident memory and the phone's used and total memory, bytes. */
    long appBytes = -1;
    long usedBytes = -1;
    long totalBytes = -1;
    /** Android's thermal status (PowerManager.THERMAL_STATUS_*), or -1. */
    int thermalStatus = -1;
    /** Android's thermal headroom forecast (1.0 = throttling starts), or NONE. */
    double thermalHeadroom = NONE;
    /** The hottest CPU and GPU sensor, °C, where the system lets an app read them. */
    double cpuCelsius = NONE;
    double gpuCelsius = NONE;
    /** Watts drawn from the battery, or NONE (on the charger, or unknown). */
    double watts = NONE;
    boolean charging;
    int batteryPercent = -1;
    double batteryCelsius = NONE;
    /** The GPU's busy percentage and clock, where the system lets an app read them. */
    String gpuBusy;
    long gpuMhz = -1;
    /** The intervals kept, ns, oldest first. */
    long[] intervals = new long[0];
    /** What the frames go through as the game runs (NativeBridge.deckRender). */
    String frameGeneration;
    String upscaler;
    String renderSize;
    String outputSize;

    private long lastNow;
    private long lastSwaps;
    private long lastPresents;
    private long lastSlowRead;

    /** New frame counts (DeckSource.frames / NativeBridge.deckFrames). */
    void update(Context context, long[] frames) {
        if (frames == null || frames.length < 3) {
            return;
        }
        long now = frames[0];
        // A first look, or the first after a while unseen (the tab hidden, the overlay
        // off): the rates start again rather than average over the time away.
        if (lastNow == 0 || now - lastNow > 3_000_000_000L) {
            gameFps = NONE;
            screenFps = NONE;
            lastNow = now;
            lastSwaps = frames[1];
            lastPresents = frames[2];
        } else if (now - lastNow >= 500_000_000L) {
            double seconds = (now - lastNow) / 1e9;
            gameFps = (frames[1] - lastSwaps) / seconds;
            screenFps = (frames[2] - lastPresents) / seconds;
            lastNow = now;
            lastSwaps = frames[1];
            lastPresents = frames[2];
        }
        intervals = Arrays.copyOfRange(frames, 3, frames.length);
        if (intervals.length > 0) {
            // The last second's frames, newest first.
            double sum = 0;
            int count = 0;
            for (int i = intervals.length - 1; i >= 0 && sum < 1e9; i--) {
                sum += intervals[i];
                count++;
            }
            frameMs = sum / count / 1e6;
            long[] sorted = intervals.clone();
            Arrays.sort(sorted);
            slowestMs = sorted[sorted.length - 1] / 1e6;
            // The 1% low wants at least a hundred frames to have a 1%.
            if (sorted.length >= 100) {
                long p99 = sorted[(int) Math.floor(sorted.length * 0.99) - 1];
                onePercentLow = p99 > 0 ? 1e9 / p99 : NONE;
            }
            if (sorted.length >= 1000) {
                long p999 = sorted[(int) Math.floor(sorted.length * 0.999) - 1];
                pointOnePercentLow = p999 > 0 ? 1e9 / p999 : NONE;
            }
        }
        if (now - lastSlowRead > 1_000_000_000L) {
            lastSlowRead = now;
            readDevice(context);
        }
    }

    private void readDevice(Context context) {
        Intent battery = context.registerReceiver(null,
                new IntentFilter(Intent.ACTION_BATTERY_CHANGED));
        int millivolts = 0;
        if (battery != null) {
            int level = battery.getIntExtra(BatteryManager.EXTRA_LEVEL, -1);
            int scale = battery.getIntExtra(BatteryManager.EXTRA_SCALE, 100);
            batteryPercent = level < 0 ? -1 : level * 100 / Math.max(scale, 1);
            batteryCelsius = battery.getIntExtra(BatteryManager.EXTRA_TEMPERATURE, 0) / 10.0;
            charging = battery.getIntExtra(BatteryManager.EXTRA_PLUGGED, 0) != 0;
            millivolts = battery.getIntExtra(BatteryManager.EXTRA_VOLTAGE, 0);
        }
        watts = NONE;
        BatteryManager manager = context.getSystemService(BatteryManager.class);
        if (manager != null && !charging && millivolts > 0) {
            int microamps = manager.getIntProperty(BatteryManager.BATTERY_PROPERTY_CURRENT_NOW);
            if (microamps != Integer.MIN_VALUE && microamps != 0) {
                watts = Math.abs(microamps) / 1e6 * millivolts / 1e3;
            }
        }
        readSystem(context);
        String busy = readLine("/sys/class/kgsl/kgsl-3d0/gpu_busy_percentage");
        gpuBusy = busy != null ? busy.replace(" ", "") : null;
        String clock = readLine("/sys/class/kgsl/kgsl-3d0/gpuclk");
        gpuMhz = -1;
        if (clock != null) {
            try {
                gpuMhz = Long.parseLong(clock.trim()) / 1_000_000;
            } catch (NumberFormatException e) {
                gpuMhz = -1;
            }
        }
    }

    /** The thermal zones found for the CPU and the GPU (looked for once). */
    private String[] cpuZones;
    private String[] gpuZones;
    private long lastCpuTicks = -1;
    private long lastCpuNanos;

    /** The app's CPU time, the cores' clocks, memory and Android's thermal state. */
    private void readSystem(Context context) {
        // /proc/self/stat: fields 14 and 15 are the process's user and system time in
        // clock ticks (100 a second on Android). The text after the name's ')' is split.
        String stat = readLine("/proc/self/stat");
        long nanos = System.nanoTime();
        if (stat != null && stat.lastIndexOf(')') > 0) {
            String[] fields = stat.substring(stat.lastIndexOf(')') + 2).split(" ");
            try {
                long ticks = Long.parseLong(fields[11]) + Long.parseLong(fields[12]);
                if (lastCpuTicks >= 0 && nanos > lastCpuNanos) {
                    cpuPercent = (ticks - lastCpuTicks) * 10_000_000.0 * 100
                            / (nanos - lastCpuNanos);
                }
                lastCpuTicks = ticks;
                lastCpuNanos = nanos;
            } catch (RuntimeException e) {
                cpuPercent = NONE;
            }
        }
        cpuMhz = -1;
        for (int core = 0; core < cpuCores; core++) {
            String clock = readLine("/sys/devices/system/cpu/cpu" + core
                    + "/cpufreq/scaling_cur_freq");
            if (clock != null) {
                try {
                    cpuMhz = Math.max(cpuMhz, Long.parseLong(clock.trim()) / 1000);
                } catch (NumberFormatException e) {
                    // Left as it is.
                }
            }
        }
        appBytes = -1;
        String status = null;
        try (BufferedReader reader = new BufferedReader(new FileReader("/proc/self/status"))) {
            for (String line = reader.readLine(); line != null; line = reader.readLine()) {
                if (line.startsWith("VmRSS:")) {
                    status = line;
                    break;
                }
            }
        } catch (Exception e) {
            status = null;
        }
        if (status != null) {
            try {
                appBytes = Long.parseLong(status.replaceAll("[^0-9]", "")) * 1024;
            } catch (NumberFormatException e) {
                appBytes = -1;
            }
        }
        if (cpuZones == null) {
            findZones();
        }
        cpuCelsius = hottest(cpuZones);
        gpuCelsius = hottest(gpuZones);
        ActivityManager activities = context.getSystemService(ActivityManager.class);
        if (activities != null) {
            ActivityManager.MemoryInfo memory = new ActivityManager.MemoryInfo();
            activities.getMemoryInfo(memory);
            totalBytes = memory.totalMem;
            usedBytes = memory.totalMem - memory.availMem;
        }
        PowerManager power = context.getSystemService(PowerManager.class);
        if (power != null) {
            thermalStatus = power.getCurrentThermalStatus();
            float headroom = power.getThermalHeadroom(10);
            thermalHeadroom = Float.isNaN(headroom) ? NONE : headroom;
        }
    }

    /** The "Render.*" lines (NativeBridge.deckRender, in the deck's snapshot too). */
    void render(Map<String, String> values) {
        frameGeneration = values.get("Render.FrameGeneration");
        upscaler = values.get("Render.Upscaler");
        renderSize = values.get("Render.Size");
        outputSize = values.get("Render.Output");
    }

    /** Whether frames are being generated: the screen's rate is then the total. */
    boolean generating() {
        return frameGeneration != null && !frameGeneration.startsWith("Off");
    }

    // ---- the words, the same on the deck and the overlay ----

    /** Frame generation, the upscaler and its quality, one line. */
    String pipeline() {
        return "Frame generation " + (frameGeneration != null ? frameGeneration : "–")
                + "   ·   Upscaling " + (upscaler != null ? upscaler : "–");
    }

    /** The rendered size and the size shown, one line. */
    String sizes() {
        return "Rendered at " + (renderSize != null ? renderSize : "–")
                + ", upscaled to " + (outputSize != null ? outputSize : "–");
    }

    static String rate(double fps) {
        return fps == NONE ? "–" : String.format(Locale.ROOT, "%.1f", fps);
    }

    String frameTime() {
        return frameMs == NONE ? "–" : String.format(Locale.ROOT, "%.1f ms", frameMs);
    }

    String low() {
        return onePercentLow == NONE ? "–" : String.format(Locale.ROOT, "%.1f", onePercentLow);
    }

    String pointOneLow() {
        return pointOnePercentLow == NONE ? "–"
                : String.format(Locale.ROOT, "%.1f", pointOnePercentLow);
    }

    /** The CPU, the memory and Android's thermal state, one line. */
    String system() {
        StringBuilder out = new StringBuilder();
        if (cpuPercent != NONE) {
            out.append(String.format(Locale.ROOT, "CPU %.0f%% of %d cores",
                    cpuPercent / cpuCores, cpuCores));
            if (cpuMhz > 0) {
                out.append(String.format(Locale.ROOT, ", up to %d MHz", cpuMhz));
            }
            if (cpuCelsius != NONE) {
                out.append(String.format(Locale.ROOT, ", %.0f °C", cpuCelsius));
            }
        }
        if (totalBytes > 0) {
            if (out.length() > 0) {
                out.append("   ·   ");
            }
            out.append(String.format(Locale.ROOT, "RAM %.1f of %.1f GB", usedBytes / 1e9,
                    totalBytes / 1e9));
            if (appBytes > 0) {
                out.append(String.format(Locale.ROOT, " (game %.1f)", appBytes / 1e9));
            }
        }
        if (thermalStatus >= 0) {
            if (out.length() > 0) {
                out.append("   ·   ");
            }
            out.append("Heat ").append(thermal(thermalStatus));
            if (thermalHeadroom != NONE) {
                out.append(String.format(Locale.ROOT, " (%.0f%% to throttling)",
                        Math.min(999, thermalHeadroom * 100)));
            }
        }
        return out.toString();
    }

    private void findZones() {
        java.util.List<String> cpu = new java.util.ArrayList<>();
        java.util.List<String> gpu = new java.util.ArrayList<>();
        java.io.File[] zones = new java.io.File("/sys/class/thermal").listFiles();
        if (zones != null) {
            for (java.io.File zone : zones) {
                if (!zone.getName().startsWith("thermal_zone")) {
                    continue;
                }
                String type = readLine(zone.getPath() + "/type");
                if (type == null || readLine(zone.getPath() + "/temp") == null) {
                    continue;
                }
                type = type.toLowerCase(Locale.ROOT);
                // Only the cores' and the GPU's own sensors (cpu-1-0, cpuss-0, gpuss-3):
                // a looser match took a CPU limit zone on a Realme Neo 8 that always read
                // 95 °C while its cores were at 52-61 (issue #5).
                if (type.matches("cpu-\\d+(-\\d+)*|cpuss-\\d+(-\\d+)*")) {
                    cpu.add(zone.getPath() + "/temp");
                } else if (type.matches("gpuss-\\d+(-\\d+)*|gpu\\d*(-\\d+)*")) {
                    gpu.add(zone.getPath() + "/temp");
                }
            }
        }
        cpuZones = cpu.toArray(new String[0]);
        gpuZones = gpu.toArray(new String[0]);
        android.util.Log.i("Warden", "perf overlay: " + cpuZones.length + " CPU and "
                + gpuZones.length + " GPU temperature sensors readable");
    }

    /** The hottest of the zones, °C (they read millidegrees), or NONE. */
    private static double hottest(String[] zones) {
        double best = NONE;
        for (String zone : zones) {
            String value = readLine(zone);
            if (value == null) {
                continue;
            }
            try {
                double celsius = Long.parseLong(value.trim()) / 1000.0;
                if (celsius > 0 && celsius < 150) {
                    best = Math.max(best, celsius);
                }
            } catch (NumberFormatException e) {
                // Skipped.
            }
        }
        return best;
    }

    // ---- short forms for the overlay's layouts ----

    String cpuShort() {
        StringBuilder out = new StringBuilder();
        if (cpuPercent != NONE) {
            out.append(String.format(Locale.ROOT, "%.0f%%", cpuPercent / cpuCores));
        }
        if (cpuCelsius != NONE) {
            out.append(out.length() > 0 ? " " : "").append(String.format(Locale.ROOT,
                    "%.0f°C", cpuCelsius));
        }
        if (cpuMhz > 0) {
            out.append(out.length() > 0 ? " " : "").append(cpuMhz).append(" MHz");
        }
        return out.length() > 0 ? out.toString() : "–";
    }

    String gpuShort() {
        StringBuilder out = new StringBuilder();
        if (gpuBusy != null) {
            out.append(gpuBusy);
        }
        if (gpuCelsius != NONE) {
            out.append(out.length() > 0 ? " " : "").append(String.format(Locale.ROOT,
                    "%.0f°C", gpuCelsius));
        }
        if (gpuMhz > 0) {
            out.append(out.length() > 0 ? " " : "").append(gpuMhz).append(" MHz");
        }
        return out.length() > 0 ? out.toString() : "–";
    }

    String ramShort() {
        if (totalBytes <= 0) {
            return "–";
        }
        return String.format(Locale.ROOT, "%.1f/%.0f GB", usedBytes / 1e9, totalBytes / 1e9)
                + (appBytes > 0 ? String.format(Locale.ROOT, " (%.1f)", appBytes / 1e9) : "");
    }

    String batteryShort() {
        if (batteryPercent < 0) {
            return "–";
        }
        return String.format(Locale.ROOT, "%d%% %.0f°C", batteryPercent, batteryCelsius)
                + (charging ? " +" : watts != NONE
                        ? String.format(Locale.ROOT, " %.1f W", watts) : "");
    }

    String heatShort() {
        return thermalStatus < 0 ? "–" : thermal(thermalStatus);
    }

    private static String thermal(int status) {
        switch (status) {
            case 0: return "none";
            case 1: return "light";
            case 2: return "moderate";
            case 3: return "severe";
            case 4: return "critical";
            case 5: return "emergency";
            case 6: return "shutdown";
            default: return "?";
        }
    }

    String power() {
        if (charging) {
            return "on the charger";
        }
        return watts == NONE ? "–" : String.format(Locale.ROOT, "%.1f W", watts);
    }

    /** The battery and the GPU, one line. */
    String device() {
        StringBuilder out = new StringBuilder();
        if (batteryPercent >= 0) {
            out.append(String.format(Locale.ROOT, "Battery %d%%, %.1f °C", batteryPercent,
                    batteryCelsius));
        }
        if (gpuBusy != null) {
            if (out.length() > 0) {
                out.append("   ·   ");
            }
            out.append("GPU ").append(gpuBusy).append(" busy");
            if (gpuMhz > 0) {
                out.append(" at ").append(gpuMhz).append(" MHz");
            }
            if (gpuCelsius != NONE) {
                out.append(String.format(Locale.ROOT, ", %.0f °C", gpuCelsius));
            }
        }
        return out.toString();
    }

    private static String readLine(String path) {
        try (BufferedReader reader = new BufferedReader(new FileReader(path))) {
            return reader.readLine();
        } catch (Exception e) {
            return null;
        }
    }
}
