package com.nfsu2.androidevolved;

import android.content.Context;
import android.content.SharedPreferences;

/**
 * Launcher options. GameActivity reads them when the game process starts and hands them to the native
 * runtime before the guest boots; changing one takes effect on the next JUGAR.
 */
final class GameOptions {
    static final class Option {
        final String key, title, defaultValue;
        final String[] values, labels;
        Option(String key, String title, String defaultValue, String[] values, String[] labels) {
            this.key = key; this.title = title; this.defaultValue = defaultValue; this.values = values; this.labels = labels;
        }
        String label(String value) {
            for (int i = 0; i < values.length; i++) if (values[i].equals(value)) return labels[i];
            return value;
        }
    }

    static final String RESOLUTION = "resolution", FPS = "fps", WIDESCREEN = "widescreen", LATENCY = "latency",
            TEXTURES = "textures", MINIMAP = "minimap", LANGUAGE = "language";

    static final Option[] ALL = {
            new Option(RESOLUTION, "Internal resolution", "75",
                    new String[] {"100", "75", "50", "720"},
                    new String[] {"Native · best quality", "75% · balanced", "50% · best performance",
                            "1280×720 · 16:9"}),
            new Option(FPS, "FPS limit", "60",
                    new String[] {"30", "60", "90", "120", "0"},
                    new String[] {"30 FPS · saves battery", "60 FPS", "90 FPS", "120 FPS", "Unlimited"}),
            new Option(WIDESCREEN, "Widescreen", "on",
                    new String[] {"on", "off"},
                    new String[] {"HUD and camera corrected", "Original 4:3 stretched"}),
            new Option(MINIMAP, "Minimap", "top",
                    new String[] {"top", "bottom"},
                    new String[] {"Top left", "Bottom left (original)"}),
            new Option(LATENCY, "CPU/GPU sync", "2",
                    new String[] {"2", "1"},
                    new String[] {"Performance · CPU and GPU in parallel", "Low latency · fewer FPS"}),
            new Option(TEXTURES, "Compressed textures", "auto",
                    new String[] {"auto", "cpu"},
                    new String[] {"Automatic · GPU if supported", "Convert on CPU · compatibility"}),
    };

    private static final String PREFS = "nfsu2_game";

    private GameOptions() {}

    static SharedPreferences prefs(Context context) {
        return context.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
    }

    static Option find(String key) {
        for (Option o : ALL) if (o.key.equals(key)) return o;
        throw new IllegalArgumentException(key);
    }

    static String get(Context context, String key) {
        Option o = find(key);
        String value = prefs(context).getString(key, defaultValue(o));
        for (String allowed : o.values) if (allowed.equals(value)) return value;
        return defaultValue(o);
    }

    // SoCs whose GPU cannot run the game at 75-100% resolution: PowerVR BXM/GE83xx,
    // Mali-G52/G57 MC1-2, Adreno 610/613/619. Moto g54 reports (MT6855) showed lag and
    // audio cuts at native resolution; a Galaxy A22 (MT6769, Mali-G52 MC2) holds 43-44 FPS in an
    // MW race at 75% and reaches 60 only at 50%.
    static final String[] WEAK_GPU_SOCS = {"MT6855", "MT6765", "MT6762", "MT6768", "MT6769", "MT6785",
            "MT6789", "MT6833", "MT6835", "T606", "T612", "T616", "T618", "UMS9230", "SC9863", "SM6225", "SM4350",
            "SM4450", "SM6115"};

    static boolean weakGpu() {
        if (android.os.Build.VERSION.SDK_INT < 31) return false;
        String soc = android.os.Build.SOC_MODEL == null ? "" : android.os.Build.SOC_MODEL.toUpperCase(java.util.Locale.ROOT);
        for (String model : WEAK_GPU_SOCS) if (soc.contains(model)) return true;
        return false;
    }

    /** The value an option has until the player picks one. The private builds start straight in the
     *  game, without the launcher that offers lighter settings, so a weak GPU starts at 50% here. */
    static String defaultValue(Option o) {
        return o.key.equals(RESOLUTION) && weakGpu() ? "50" : o.defaultValue;
    }

    static void set(Context context, String key, String value) {
        prefs(context).edit().putString(key, value).apply();
    }

    static final String ONLINE_SERVER = "online_server", DEFAULT_ONLINE_SERVER = "nfsu2.xyz";

    /** EA Nation replacement server: the game's *.ea.com hosts resolve to this name or IPv4 address. */
    static String onlineServer(Context context) {
        String value = prefs(context).getString(ONLINE_SERVER, DEFAULT_ONLINE_SERVER);
        // eahub.eu was the default before nfsu2.xyz (its online and free roam lobbies stood empty, 2026-12-06)
        return validServer(value) && !value.equalsIgnoreCase("eahub.eu") ? value : DEFAULT_ONLINE_SERVER;
    }

    static boolean validServer(String value) {
        return value != null && value.length() <= 253 && value.matches("[A-Za-z0-9]([A-Za-z0-9-]*[A-Za-z0-9])?(\\.[A-Za-z0-9]([A-Za-z0-9-]*[A-Za-z0-9])?)*");
    }

    /** {label, guest language name, LANGUAGES/<file>.bin, ISO 639-1 code}. */
    static final String[][] LANGUAGES = {
        {"English", "English UK", "English", "en"}, {"Español", "Spanish", "Spanish", "es"},
        {"Français", "French", "French", "fr"}, {"Deutsch", "German", "German", "de"},
        {"Italiano", "Italian", "Italian", "it"}, {"Nederlands", "Dutch", "Dutch", "nl"},
        {"Svenska", "Swedish", "Swedish", "sv"}, {"Dansk", "Danish", "Danish", "da"},
        {"日本語", "Japanese", "Japanese", "ja"}, {"한국어", "Korean", "Korean", "ko"},
        {"繁體中文", "Chinese (Traditional)", "Chinese", "zh"}, {"ไทย", "Thai", "Thailand", "th"}
    };

    /** The languages whose text bank is in root/LANGUAGES, labelled. The Polish release ships its
     *  text in the English slot (English.bin), so that one is named and coded after what it holds. */
    static java.util.List<String[]> languages(java.io.File root) {
        java.util.List<String[]> found = new java.util.ArrayList<>();
        for (String[] language : LANGUAGES) {
            java.io.File bank = new java.io.File(root, "LANGUAGES/" + language[2] + ".bin");
            if (!bank.isFile()) continue;
            if (language[2].equals("English") && contains(bank, "Serwerem EA".getBytes(java.nio.charset.StandardCharsets.US_ASCII)))
                found.add(new String[] {"Polski", language[1], language[2], "pl"});
            else found.add(language);
        }
        return found;
    }

    /** The game language that follows the phone's: the text bank in that language when the game has
     *  one, English (the English.bin slot) otherwise. */
    static String systemLanguage(java.io.File root) {
        String code = java.util.Locale.getDefault().getLanguage();
        for (String[] language : languages(root)) if (language[3].equals(code)) return language[1];
        return "English UK";
    }

    /** The language baked in by the builder (R.string.nfs_game_language) when root has it, the phone's otherwise. */
    static String chosenLanguage(Context context, java.io.File root) {
        String chosen = context.getString(R.string.nfs_game_language);
        if (!chosen.isEmpty()) for (String[] language : languages(root)) if (language[1].equals(chosen)) return chosen;
        return systemLanguage(root);
    }

    private static boolean contains(java.io.File file, byte[] needle) {
        try {
            byte[] data = java.nio.file.Files.readAllBytes(file.toPath());
            outer:
            for (int i = 0; i + needle.length <= data.length; i++) {
                for (int j = 0; j < needle.length; j++) if (data[i + j] != needle[j]) continue outer;
                return true;
            }
        } catch (java.io.IOException ignored) {}
        return false;
    }

    /** The game's language folder name (LANGUAGES/<file>.bin) chosen in the launcher. */
    static String language(Context context) {
        return prefs(context).getString(LANGUAGE, "Spanish");
    }

    /** Render size for the selected resolution on a display of width × height (landscape). */
    static int[] renderSize(Context context, int width, int height) {
        String value = get(context, RESOLUTION);
        if (value.equals("720")) return new int[] {1280, 720};
        float scale = Integer.parseInt(value) / 100f;
        return new int[] {Math.round(width * scale / 2f) * 2, Math.round(height * scale / 2f) * 2};
    }
}
