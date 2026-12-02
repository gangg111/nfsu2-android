package com.nfsu2.androidevolved;

import android.content.Context;
import java.io.BufferedReader;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;

/**
 * Private full build: the game files travel inside the APK (assets/game, listed in
 * assets/game/manifest.txt as "size TAB path") and are copied once to the game root,
 * which the runtime reads. Files already there with the right size are kept, and an
 * existing memcard (save progress) is never overwritten.
 */
final class BundledData {
    interface Progress { void update(long done, long total); }

    private static final String MANIFEST = "game/manifest.txt";

    private BundledData() {}

    static boolean present(Context context) {
        try (InputStream in = context.getAssets().open(MANIFEST)) { return true; }
        catch (IOException e) { return false; }
    }

    private static File marker(Context context, File root) {
        long version;
        try { version = context.getPackageManager().getPackageInfo(context.getPackageName(), 0).getLongVersionCode(); }
        catch (Exception e) { version = 0; }
        return new File(root, ".bundled_data_" + version);
    }

    static boolean installed(Context context, File root) { return marker(context, root).isFile(); }

    /** Runs on a worker thread. */
    static void install(Context context, File root, Progress progress) throws IOException {
        List<String[]> entries = new ArrayList<>();
        long total = 0;
        try (BufferedReader reader = new BufferedReader(new InputStreamReader(context.getAssets().open(MANIFEST), StandardCharsets.UTF_8))) {
            for (String line; (line = reader.readLine()) != null;) {
                int tab = line.indexOf('\t');
                if (tab <= 0) continue;
                entries.add(new String[] {line.substring(0, tab), line.substring(tab + 1)});
                total += Long.parseLong(line.substring(0, tab));
            }
        }
        if (!root.isDirectory() && !root.mkdirs()) throw new IOException("Cannot create " + root);
        byte[] buffer = new byte[1 << 20];
        long done = 0;
        for (String[] entry : entries) {
            long size = Long.parseLong(entry[0]);
            File target = new File(root, entry[1]);
            boolean keep = target.isFile() && (target.length() == size || entry[1].toLowerCase(java.util.Locale.ROOT).startsWith("memcard/"));
            if (!keep) {
                File parent = target.getParentFile();
                if (parent != null && !parent.isDirectory() && !parent.mkdirs()) throw new IOException("Cannot create " + parent);
                File partial = new File(target.getPath() + ".part");
                try (InputStream in = context.getAssets().open("game/" + entry[1]); OutputStream out = new FileOutputStream(partial)) {
                    for (int n; (n = in.read(buffer)) > 0;) {
                        out.write(buffer, 0, n);
                        done += n;
                        progress.update(done, total);
                    }
                }
                if (partial.length() != size) throw new IOException("Short copy: " + entry[1]);
                if (target.exists() && !target.delete()) throw new IOException("Cannot replace " + target);
                if (!partial.renameTo(target)) throw new IOException("Cannot rename " + partial);
            } else {
                done += size;
                progress.update(done, total);
            }
        }
        if (!marker(context, root).createNewFile() && !installed(context, root)) throw new IOException("Cannot write marker");
    }
}
