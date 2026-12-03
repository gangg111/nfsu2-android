package com.nfsu2.androidevolved;

import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.os.BatteryManager;
import android.os.PowerManager;
import android.view.View;

import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.List;

/**
 * FPS and temperatures in a corner of the screen chosen in the menu, in the game's menu look (black
 * box, lime figure, condensed italic). FPS counts the frames the game presented, and "1%" is the
 * frame rate of the slowest 1% of recent frames (how smooth it feels). Temperatures come from the
 * battery (always there) and the CPU and GPU thermal zones where the phone lets an app read them (many
 * keep them closed: those just do not appear); they turn orange, then red, as Android reports
 * throttling. The full level adds the GPU clock and load (where readable), the battery charge and the
 * power the phone draws, and the time of each of the last frames as bars: a flat line is smooth play,
 * a tall bar a frame that took longer (a stutter); bars well above the usual height are orange, then red.
 */
final class TelemetryView extends View {
    private static final int LIME = 0xFFCCF08C, WHITE = 0xFFFCFCFC, WARM = 0xFFFFB347, HOT = 0xFFFF5A4A;
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG), text = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final List<File> cpuZones = new ArrayList<>(), gpuZones = new ArrayList<>();
    private final PowerManager power;
    private int lastFrames = -1; private long lastTime;
    private float fps = -1, shownFps = -1, cpu = Float.NaN, gpu = Float.NaN, battery = Float.NaN;
    private int thermalStatus;
    static final int OFF = 0, FPS = 1, TEMPERATURES = 2, FULL = 3;   // how much is shown
    private int level = FULL;
    void setLevel(int value) { level = value; invalidate(); }
    private static final int GRAPH = 120;                 // frames in the graph
    private final int[] intervals = new int[256];         // microseconds, oldest first
    private int intervalCount;
    static final int TOP_LEFT = 0, TOP_RIGHT = 1, BOTTOM_LEFT = 2, BOTTOM_RIGHT = 3;
    private int corner = TOP_LEFT;
    void setCorner(int value) { corner = value; invalidate(); }
    private boolean stacked = true;   // one figure group under another; false: all in one line
    void setStacked(boolean value) { stacked = value; invalidate(); }
    // GPU clock (Hz) and load: Adreno's KGSL files where this phone lets an app read them.
    private File gpuClock, gpuBusy;
    private float gpuMhz = Float.NaN, gpuLoad = Float.NaN, batteryPercent = Float.NaN, watts = Float.NaN;
    private boolean charging;

    TelemetryView(Context context) {
        super(context);
        power = (PowerManager) context.getSystemService(Context.POWER_SERVICE);
        text.setTypeface(GameMenu.font(context, true));
        // Zone names differ per chip: Qualcomm cpu-0-0-usr, cpuss-0, gpuss-0; MediaTek mtktscpu, soc_max...
        File[] zones = new File("/sys/class/thermal").listFiles();
        if (zones != null) for (File zone : zones) {
            String type = read(new File(zone, "type"));
            if (type == null || read(new File(zone, "temp")) == null) continue;   // closed to apps on this phone
            type = type.toLowerCase(java.util.Locale.ROOT);
            if (type.contains("gpu")) gpuZones.add(new File(zone, "temp"));
            else if (type.contains("cpu")) cpuZones.add(new File(zone, "temp"));
        }
        File kgsl = new File("/sys/class/kgsl/kgsl-3d0/temp");
        if (gpuZones.isEmpty() && read(kgsl) != null) gpuZones.add(kgsl);
        for (String name : new String[] {"/sys/class/kgsl/kgsl-3d0/gpuclk", "/sys/class/kgsl/kgsl-3d0/devfreq/cur_freq"})
            if (gpuClock == null && number(read(new File(name))) > 0) gpuClock = new File(name);
        for (String name : new String[] {"/sys/class/kgsl/kgsl-3d0/gpu_busy_percentage", "/sys/class/kgsl/kgsl-3d0/gpubusy"})
            if (gpuBusy == null && read(new File(name)) != null) gpuBusy = new File(name);
    }
    /** The first number in a sysfs value ("87 %" -> 87), -1 when there is none. */
    private static float number(String value) {
        if (value == null) return -1;
        java.util.regex.Matcher m = java.util.regex.Pattern.compile("\\d+(\\.\\d+)?").matcher(value);
        return m.find() ? Float.parseFloat(m.group()) : -1;
    }

    private static String read(File file) {
        try { return new String(Files.readAllBytes(file.toPath()), StandardCharsets.US_ASCII).trim(); }
        catch (Exception e) { return null; }
    }
    /** The hottest readable zone in degrees (zones report millidegrees, a few whole degrees). */
    private static float hottest(List<File> zones) {
        float best = Float.NaN;
        for (File zone : zones) {
            String value = read(zone);
            if (value == null) continue;
            try {
                float t = Float.parseFloat(value); if (Math.abs(t) > 1000) t /= 1000;
                if (t > -40 && t < 150 && !(t <= best)) best = t;
            } catch (NumberFormatException ignored) {}
        }
        return best;
    }

    interface Intervals { int fill(int[] out); }
    private int lastShown = -1;
    /** Called about every 250 ms with the game's presented-frame count, the frames the frame generator
     *  put on the screen (its own and generated, 0 while it is off) and the game's latest frame intervals. */
    void sample(int presentedFrames, int shownFrames, Intervals source) {
        long now = android.os.SystemClock.elapsedRealtime();
        intervalCount = source.fill(intervals);
        if (lastFrames >= 0 && now - lastTime < 500) { invalidate(); return; }   // the rest every half second
        if (lastFrames >= 0 && now > lastTime) {
            fps = (presentedFrames - lastFrames) * 1000f / (now - lastTime);
            shownFps = lastShown >= 0 ? (shownFrames - lastShown) * 1000f / (now - lastTime) : -1;
        }
        lastFrames = presentedFrames; lastShown = shownFrames; lastTime = now;
        if (level < TEMPERATURES) { invalidate(); return; }   // FPS only: no sensors to read
        cpu = hottest(cpuZones); gpu = hottest(gpuZones);
        Intent state = getContext().registerReceiver(null, new IntentFilter(Intent.ACTION_BATTERY_CHANGED));
        int tenths = state == null ? Integer.MIN_VALUE : state.getIntExtra(BatteryManager.EXTRA_TEMPERATURE, Integer.MIN_VALUE);
        battery = tenths == Integer.MIN_VALUE ? Float.NaN : tenths / 10f;
        thermalStatus = power == null ? 0 : power.getCurrentThermalStatus();
        if (level >= FULL) {
            float hz = gpuClock == null ? -1 : number(read(gpuClock));
            gpuMhz = hz <= 0 ? Float.NaN : hz > 100000 ? hz / 1e6f : hz;   // gpuclk is in Hz, some phones give MHz
            String busy = gpuBusy == null ? null : read(gpuBusy);
            if (busy != null && busy.trim().split("\\s+").length == 2 && !busy.contains("%")) {   // gpubusy: "busy total"
                String[] pair = busy.trim().split("\\s+");
                float b = Float.parseFloat(pair[0]), t = Float.parseFloat(pair[1]);
                gpuLoad = t > 0 ? 100 * b / t : Float.NaN;
            } else { float v = number(busy); gpuLoad = v < 0 ? Float.NaN : v; }
            BatteryManager manager = (BatteryManager) getContext().getSystemService(Context.BATTERY_SERVICE);
            int percent = manager == null ? -1 : manager.getIntProperty(BatteryManager.BATTERY_PROPERTY_CAPACITY);
            batteryPercent = percent < 0 || percent > 100 ? Float.NaN : percent;
            // CURRENT_NOW is in microamperes by the spec; several Samsung phones give milliamperes.
            long current = manager == null ? Long.MIN_VALUE : manager.getLongProperty(BatteryManager.BATTERY_PROPERTY_CURRENT_NOW);
            int millivolts = state == null ? -1 : state.getIntExtra(BatteryManager.EXTRA_VOLTAGE, -1);
            float amps = current == Long.MIN_VALUE || current == 0 ? Float.NaN : Math.abs(current) > 20000 ? Math.abs(current) / 1e6f : Math.abs(current) / 1e3f;
            watts = Float.isNaN(amps) || millivolts <= 0 ? Float.NaN : amps * millivolts / 1000f;
            charging = state != null && state.getIntExtra(BatteryManager.EXTRA_PLUGGED, 0) != 0;
        }
        invalidate();
    }
    /** Frame rate of the slowest 1% of the recent frames (up to the last 256), -1 without enough of them. */
    private float onePercentLow() {
        if (intervalCount < 30) return -1;
        int[] sorted = java.util.Arrays.copyOf(intervals, intervalCount); java.util.Arrays.sort(sorted);
        int slow = sorted[Math.min(intervalCount - 1, (int) Math.ceil(intervalCount * .99) - 1)];
        return slow > 0 ? 1e6f / slow : -1;
    }

    /** One line of the box: its pieces and their colours. */
    private static final class Line {
        final List<String> parts = new ArrayList<>(); final List<Integer> colors = new ArrayList<>();
        Line add(String part, int color) { parts.add(part); colors.add(color); return this; }
    }

    @Override protected void onDraw(Canvas canvas) {
        float d = getResources().getDisplayMetrics().density, margin = 10 * d, top = 8 * d;
        int temperature = thermalStatus >= PowerManager.THERMAL_STATUS_SEVERE ? HOT
                : thermalStatus >= PowerManager.THERMAL_STATUS_MODERATE ? WARM : WHITE;
        // A narrow box of short lines (one long line covered half the screen): frame rate first, then
        // the temperatures, the GPU's clock and load, and the battery.
        List<Line> lines = new ArrayList<>();
        // With frame generation on: what reaches the screen first, then the game's own frames and the
        // generated ones (shown only while the generator really adds frames).
        boolean generating = fps > 0 && shownFps > fps * 1.2f;
        Line rate = new Line().add(fps < 0 ? "-- FPS" : Math.round(generating ? shownFps : fps) + " FPS", LIME);
        if (generating) rate.add("real " + Math.round(fps), WHITE).add("FG +" + Math.round(shownFps - fps), WHITE);
        float low = onePercentLow();
        if (low > 0) rate.add("1% " + Math.round(low), fps > 0 && low < fps * .6f ? WARM : WHITE);
        float worst = worstFrameMs();
        if (level >= FULL && worst > 0) rate.add("max " + Math.round(worst) + " ms", worstColor(worst));
        lines.add(rate);
        if (level >= TEMPERATURES) {
            Line heat = new Line();
            if (!Float.isNaN(cpu)) heat.add("CPU " + Math.round(cpu) + "°C", temperature);
            if (!Float.isNaN(gpu)) heat.add("GPU " + Math.round(gpu) + "°C", temperature);
            if (!heat.parts.isEmpty()) lines.add(heat);
        }
        if (level >= FULL && (!Float.isNaN(gpuMhz) || !Float.isNaN(gpuLoad))) {
            Line clock = new Line().add("GPU", WHITE);
            if (!Float.isNaN(gpuMhz)) clock.add(Math.round(gpuMhz) + " MHz", WHITE);
            if (!Float.isNaN(gpuLoad)) clock.add(Math.round(gpuLoad) + "%", WHITE);
            lines.add(clock);
        }
        if (level >= TEMPERATURES && !Float.isNaN(battery)) {
            Line cell = new Line().add(getContext().getString(R.string.telemetry_battery) + " " + Math.round(battery) + "°C", temperature);
            if (level >= FULL && !Float.isNaN(batteryPercent)) cell.add(Math.round(batteryPercent) + "%", WHITE);
            if (level >= FULL && !Float.isNaN(watts)) cell.add((charging ? "+" : "") + String.format(java.util.Locale.ROOT, "%.1f W", watts), WHITE);
            lines.add(cell);
        }
        if (!stacked && lines.size() > 1) {   // all in one line, as wide as it needs
            Line one = new Line();
            for (Line line : lines) { one.parts.addAll(line.parts); one.colors.addAll(line.colors); }
            lines.clear(); lines.add(one);
        }
        text.setTextSize(14 * d);
        Paint.FontMetrics m = text.getFontMetrics();
        float gap = 9 * d, pad = 7 * d, lineH = m.descent - m.ascent, width = 0;
        for (Line line : lines) {
            float w = -gap;
            for (String part : line.parts) w += text.measureText(part) + gap;
            width = Math.max(width, w);
        }
        boolean graph = level >= FULL, right = corner == TOP_RIGHT || corner == BOTTOM_RIGHT, bottom = corner >= BOTTOM_LEFT;
        // In one line the graph closes that line, as tall as the text; stacked it sits under (or over) the box.
        boolean inline = graph && !stacked;
        float graphH = 30 * d, graphW = 130 * d;
        float boxW = width + 2 * pad + (inline ? gap + graphW : 0), boxH = lines.size() * lineH + pad;
        if (inline) graph = false;
        float block = Math.max(boxW, graph ? graphW : 0), total = boxH + (graph ? 4 * d + graphH : 0);
        // Clear of a camera cutout on the side it is on.
        float safeLeft = 0, safeRight = 0, safeTop = 0, safeBottom = 0;
        android.view.WindowInsets insets = getRootWindowInsets();
        if (insets != null && insets.getDisplayCutout() != null) {
            android.view.DisplayCutout cut = insets.getDisplayCutout();
            safeLeft = cut.getSafeInsetLeft(); safeRight = cut.getSafeInsetRight(); safeTop = cut.getSafeInsetTop(); safeBottom = cut.getSafeInsetBottom();
        }
        float x0 = right ? getWidth() - margin - safeRight - block : margin + safeLeft;
        float y0 = bottom ? getHeight() - top - safeBottom - total : top + safeTop;
        // The figures nearest the corner, the graph on the inner side (under them at the top, above at the bottom).
        float boxTop = bottom && graph ? y0 + graphH + 4 * d : y0, boxLeft = right ? x0 + block - boxW : x0;
        fill.setColor(0xC8040404);
        canvas.drawRoundRect(new RectF(boxLeft, boxTop, boxLeft + boxW, boxTop + boxH), 6 * d, 6 * d, fill);
        for (int l = 0; l < lines.size(); l++) {
            Line line = lines.get(l);
            float x = boxLeft + pad, baseline = boxTop + pad / 2 + l * lineH - m.ascent;
            for (int i = 0; i < line.parts.size(); i++) {
                text.setColor(line.colors.get(i));
                canvas.drawText(line.parts.get(i), x, baseline, text);
                x += text.measureText(line.parts.get(i)) + gap;
            }
        }
        if (graph) drawFrameGraph(canvas, right ? x0 + block - graphW : x0, bottom ? y0 : y0 + boxH + 4 * d, graphW, graphH, d);
        if (inline) drawFrameGraph(canvas, boxLeft + pad + width + gap, boxTop + pad / 2, graphW, lineH, d);
    }

    /** The longest of the frames in the graph, in ms (0 without frames). */
    private float worstFrameMs() {
        int count = Math.min(GRAPH, intervalCount), worst = 0;
        for (int i = intervalCount - count; i < intervalCount; i++) worst = Math.max(worst, intervals[i]);
        return worst / 1000f;
    }
    private int worstColor(float worst) {
        int count = Math.min(GRAPH, intervalCount);
        if (count < 2) return WHITE;
        int[] sorted = java.util.Arrays.copyOfRange(intervals, intervalCount - count, intervalCount); java.util.Arrays.sort(sorted);
        float median = sorted[count / 2] / 1000f;
        return worst > Math.max(median * 2.5f, 50) ? HOT : worst > median * 1.5f ? WARM : WHITE;
    }

    /** Frame times as bars, newest on the right, with guides at 60 and 30 FPS (16.7 and 33.3 ms). */
    private void drawFrameGraph(Canvas canvas, float left, float top, float width, float height, float d) {
        int count = Math.min(GRAPH, intervalCount);
        fill.setColor(0xC8040404);
        canvas.drawRoundRect(new RectF(left, top, left + width, top + height), 6 * d, 6 * d, fill);
        if (count < 2) return;
        int[] recent = new int[count];
        System.arraycopy(intervals, intervalCount - count, recent, 0, count);
        int[] sorted = recent.clone(); java.util.Arrays.sort(sorted);
        float median = sorted[count / 2] / 1000f, worst = sorted[count - 1] / 1000f;
        float scaleMs = Math.min(200, Math.max(50, worst * 1.1f));   // the graph's top, in ms
        float pad = 4 * d, plotTop = top + pad, plotBottom = top + height - pad, plotH = plotBottom - plotTop;
        float plotLeft = left + pad, plotW = width - 2 * pad;
        fill.setColor(0x40FCFCFC);
        for (float guide : new float[] {1000f / 60, 1000f / 30}) {
            float y = plotBottom - plotH * guide / scaleMs;
            canvas.drawRect(plotLeft, y - .5f * d, plotLeft + plotW, y + .5f * d, fill);
        }
        float step = plotW / GRAPH, bar = step < 3 * d ? step : step - 1 * d;   // narrow bars touch
        for (int i = 0; i < count; i++) {
            float ms = recent[i] / 1000f;
            fill.setColor(ms > Math.max(median * 2.5f, 50) ? HOT : ms > median * 1.5f ? WARM : 0xFF68BA28);
            float x = plotLeft + (GRAPH - count + i) * step;
            canvas.drawRect(x, plotBottom - plotH * Math.min(ms, scaleMs) / scaleMs, x + bar, plotBottom, fill);
        }
    }
}
