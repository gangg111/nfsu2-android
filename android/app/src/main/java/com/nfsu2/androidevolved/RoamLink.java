package com.nfsu2.androidevolved;

import android.content.Context;
import android.content.SharedPreferences;
import android.util.Base64;
import android.util.Log;

import org.json.JSONObject;

import java.io.BufferedInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.InetSocketAddress;
import java.nio.charset.StandardCharsets;
import java.security.SecureRandom;

import javax.net.ssl.HttpsURLConnection;
import javax.net.ssl.SSLSocket;
import javax.net.ssl.SSLSocketFactory;

/**
 * Free-roam multiplayer (cpp/roam): the relay the player picked in the overlay, and the nfsu2.xyz link.
 *
 * Off: the game runs as the original (the mod's frame step does nothing). nfsu2.xyz: the upstream web port's
 * server, a WebSocket to its virtual LAN switch (wss://nfsu2.xyz/lan); this class holds it, the native side frames
 * the datagrams (roam_android.c).
 * The choice takes effect at once and is kept for the next start.
 */
final class RoamLink {
    static final int OFF = 0, XYZ = 1;
    private static final String TAG = "NFSU2-roam";
    private static final String PREF_RELAY = "roam_relay", PREF_MAC = "roam_mac", PREF_SOLID = "roam_solid", PREF_PLAYERS = "roam_players";
    private static final String XYZ_HOST = "nfsu2.xyz";
    private static final int CLOSE_KICKED = 4001, CLOSE_BANNED = 4003, CLOSE_RENAME = 4004;

    private static native void nativeOption(String key, String value);
    private static native void nativeRelay(int relay);
    private static native void nativeXyzLink(int vip, int mask);
    private static native void nativeXyzFrame(byte[] frame, int length);
    private static native byte[] nativeXyzTake(int timeoutMs);
    private static native int nativeFriends();
    private static native boolean nativeOnlineWanted();

    private static Context app;
    private static int relay = OFF;
    // the game's online mode on nfsu2.xyz uses the same link (guest_network.inc): wanted while its Winsock is started
    private static volatile boolean online;
    private static volatile Ws current;
    private static Thread onlineWatch;
    private static Thread xyzThread;
    private static volatile boolean xyzRun, xyzRemoved;
    // what the switch said last that the overlay shows: 0 nothing, QUEUED (queuePos of queueOf), REMOVED, RENAMED
    private static final int QUEUED = 1, REMOVED = 2, RENAMED = 3;
    private static volatile int said, queuePos, queueOf;

    private RoamLink() {}

    static void start(Context context) {
        app = context.getApplicationContext();
        SharedPreferences p = GameOptions.prefs(app);
        String mac = p.getString(PREF_MAC, null);
        if (mac == null) {
            byte[] m = new byte[6];
            new SecureRandom().nextBytes(m);
            m[0] = (byte) ((m[0] & 0xFC) | 0x02);   // locally administered, unicast
            mac = String.format("%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
            p.edit().putString(PREF_MAC, mac).apply();
        }
        nativeOption("NFSU2_ROAM", "1");
        nativeOption("NFSU2_ROAM_MAC", mac);
        nativeOption("NFSU2_ROAM_DISCOVERY", "1");
        nativeOption("NFSU2_ROAM_COLLIDE", p.getBoolean(PREF_SOLID, false) ? "1" : "0");
        nativeOption("NFSU2_ROAM_SESSION", Integer.toString(players()));
        setRelay(p.getInt(PREF_RELAY, OFF), false);
        startOnlineWatch();
    }

    /** Opens the link when the game's online mode starts its Winsock and closes it 30 s after it stops. */
    private static synchronized void startOnlineWatch() {
        if (onlineWatch != null) return;
        onlineWatch = new Thread(() -> {
            long idleSince = 0;
            while (true) {
                boolean want = nativeOnlineWanted();
                long now = System.currentTimeMillis();
                if (want) idleSince = 0; else if (online && idleSince == 0) idleSince = now;
                boolean next = want || (online && now - idleSince < 30000);
                if (next != online) {
                    online = next;
                    Log.i(TAG, "nfsu2.xyz: the online mode " + (next ? "starts" : "ended") + ", link " + (next || relay == XYZ ? "up" : "down"));
                    Ws ws = current;
                    if (ws != null) ws.lanPlay(next);
                    link();
                }
                try { Thread.sleep(250); } catch (InterruptedException e) { return; }
            }
        }, "roam-online");
        onlineWatch.setDaemon(true);
        onlineWatch.start();
    }

    private static synchronized void link() {
        if (relay == XYZ || online) xyzStart(); else xyzStop();
    }

    static int relay() { return relay; }
    static boolean solid() { return app != null && GameOptions.prefs(app).getBoolean(PREF_SOLID, false); }

    static final int PLAYERS_MIN = 2, PLAYERS_MAX = 64, PLAYERS_DEFAULT = 8;

    /** The players drawn into the session from the whole map (an even number, 2 to 64). */
    static int players() {
        int n = app == null ? PLAYERS_DEFAULT : GameOptions.prefs(app).getInt(PREF_PLAYERS, PLAYERS_DEFAULT);
        return Math.max(PLAYERS_MIN, Math.min(PLAYERS_MAX, n & ~1));
    }

    /** Takes effect at once: the session grows from the next list of the map, or the last ones drawn leave it. */
    static void setPlayers(int n) {
        n = Math.max(PLAYERS_MIN, Math.min(PLAYERS_MAX, (n + 1) & ~1));
        if (app == null || n == players()) return;
        GameOptions.prefs(app).edit().putInt(PREF_PLAYERS, n).apply();
        nativeOption("NFSU2_ROAM_SESSION", Integer.toString(n));
    }

    /** Solid or ghost friends' cars: read when free roam starts, so it applies from the next start. */
    static void setSolid(boolean solid) {
        if (app == null) return;
        GameOptions.prefs(app).edit().putBoolean(PREF_SOLID, solid).apply();
        nativeOption("NFSU2_ROAM_COLLIDE", solid ? "1" : "0");
    }

    static synchronized void setRelay(int r, boolean keep) {
        if (r == 2) r = XYZ;       // 2 was a second relay, removed 2026-12-06: its old setting means nfsu2.xyz
        if (r != XYZ) r = OFF;
        if (keep && app != null) GameOptions.prefs(app).edit().putInt(PREF_RELAY, r).apply();
        relay = r;
        nativeRelay(r);
        link();
        said = 0;
    }

    /** A line for the overlay: friends now, or why there are none. */
    static String status(Context c) {
        if (relay == OFF) return "";
        int s = said;
        if (s == QUEUED) return c.getString(R.string.roam_queued, queuePos, queueOf);
        if (s == REMOVED) return c.getString(R.string.roam_removed);
        if (s == RENAMED) return c.getString(R.string.roam_renamed);
        int n = nativeFriends();
        return n < 0 ? c.getString(R.string.roam_waiting) : n == 0 ? c.getString(R.string.roam_nobody) : c.getString(R.string.roam_players, n);
    }

    // ---- nfsu2.xyz ---------------------------------------------------------------------------------------------

    private static synchronized void xyzStart() {
        if (xyzThread != null || xyzRemoved) return;
        xyzRun = true;
        xyzThread = new Thread(RoamLink::xyzMain, "roam-xyz");
        xyzThread.setDaemon(true);
        xyzThread.start();
    }

    private static synchronized void xyzStop() {
        xyzRun = false;
        Thread t = xyzThread;
        xyzThread = null;
        if (t != null) t.interrupt();
        nativeXyzLink(0, 0);
    }

    /** One WebSocket after another until the relay changes; the address comes back with its token after a drop. */
    private static void xyzMain() {
        long backoff = 1000;
        String[] resume = { null, null };   // our address and its token, kept by the switch for a minute
        while (xyzRun) {
            Ws ws = null;
            try {
                ws = new Ws(XYZ_HOST, resume[0] != null);
                int code = ws.run(resume);
                if (code == CLOSE_KICKED || code == CLOSE_BANNED || code == CLOSE_RENAME) {
                    xyzRemoved = true;
                    said = code == CLOSE_RENAME ? RENAMED : REMOVED;
                    Log.w(TAG, "nfsu2.xyz removed this player (close " + code + "): no link for the rest of this game");
                    break;
                }
                backoff = 1000;
            } catch (IOException | RuntimeException e) {
                if (xyzRun) Log.i(TAG, "nfsu2.xyz: " + e.getMessage() + "; again in " + backoff / 1000 + " s");
            } finally {
                current = null;
                if (ws != null) ws.close();
                nativeXyzLink(0, 0);
            }
            if (!xyzRun) break;
            try { Thread.sleep(backoff); } catch (InterruptedException e) { break; }
            backoff = Math.min(backoff * 2, 5000);
        }
    }

    /** A minimal RFC 6455 client over TLS: text frames are the switch's JSON, binary frames its datagrams. */
    private static final class Ws {
        private final java.net.Socket raw;
        private final SSLSocket socket;
        private final InputStream in;
        private final OutputStream out;
        private final SecureRandom random = new SecureRandom();
        private volatile boolean open = true;

        Ws(String host, boolean resume) throws IOException {
            raw = new java.net.Socket();
            try {
                raw.connect(new InetSocketAddress(host, 443), 8000);
                raw.setTcpNoDelay(true);
                // TLS over the connected socket, with the host's name for SNI and the certificate check
                socket = (SSLSocket) ((SSLSocketFactory) SSLSocketFactory.getDefault()).createSocket(raw, host, 443, true);
                socket.startHandshake();
                if (!HttpsURLConnection.getDefaultHostnameVerifier().verify(host, socket.getSession()))
                    throw new IOException("certificate is not " + host + "'s");
                socket.setSoTimeout(30000);
                in = new BufferedInputStream(socket.getInputStream());
                out = socket.getOutputStream();
            } catch (IOException | RuntimeException e) {
                try { raw.close(); } catch (IOException ignored) {}
                throw e;
            }
            byte[] k = new byte[16];
            random.nextBytes(k);
            String request = "GET /lan?queue" + (resume ? "&resume" : "") + " HTTP/1.1\r\nHost: " + host +
                "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: " +
                Base64.encodeToString(k, Base64.NO_WRAP) + "\r\nUser-Agent: NFSU2-Android\r\n\r\n";
            out.write(request.getBytes(StandardCharsets.US_ASCII));
            out.flush();
            String status = line();
            if (!status.startsWith("HTTP/1.1 101")) { close(); throw new IOException("handshake answered " + status); }
            while (!line().isEmpty()) { /* headers */ }
        }

        private String line() throws IOException {
            StringBuilder b = new StringBuilder();
            for (int c; (c = in.read()) != -1; ) {
                if (c == '\n') return b.toString().trim();
                if (b.length() > 4096) throw new IOException("handshake line too long");
                b.append((char) c);
            }
            throw new IOException("closed during the handshake");
        }

        void close() {
            open = false;
            try { socket.close(); } catch (IOException ignored) {}
            try { raw.close(); } catch (IOException ignored) {}
        }

        private synchronized void send(int opcode, byte[] data, int length) throws IOException {
            byte[] h = new byte[14];
            int n = 0;
            h[n++] = (byte) (0x80 | opcode);
            if (length < 126) h[n++] = (byte) (0x80 | length);
            else { h[n++] = (byte) (0x80 | 126); h[n++] = (byte) (length >> 8); h[n++] = (byte) length; }
            byte[] mask = new byte[4];
            random.nextBytes(mask);
            System.arraycopy(mask, 0, h, n, 4);
            n += 4;
            byte[] body = new byte[length];
            for (int i = 0; i < length; i++) body[i] = (byte) (data[i] ^ mask[i & 3]);
            out.write(h, 0, n);
            out.write(body);
            out.flush();
        }

        /** LAN play open or shut: the other players' addresses and broadcasts come only while it is open. */
        void lanPlay(boolean on) {
            byte[] m = ("{\"t\":\"lan\",\"on\":" + (on ? 1 : 0) + "}").getBytes(StandardCharsets.UTF_8);
            try { send(1, m, m.length); } catch (IOException e) { close(); }
        }

        private byte[] readFully(int n) throws IOException {
            byte[] b = new byte[n];
            for (int got = 0; got < n; ) {
                int r = in.read(b, got, n - got);
                if (r < 0) throw new IOException("the switch closed the connection");
                got += r;
            }
            return b;
        }

        /** Runs the link until it ends; the close code (0 when it just dropped). */
        int run(String[] resume) throws IOException {
            JSONObject hello = new JSONObject();
            try {
                hello.put("t", "hello").put("name", "Android").put("lan", online ? 1 : 0);
                if (resume[0] != null && resume[1] != null) hello.put("vip", resume[0]).put("token", resume[1]);
            } catch (org.json.JSONException ignored) {}
            byte[] hb = hello.toString().getBytes(StandardCharsets.UTF_8);
            send(1, hb, hb.length);
            current = this;   // after the hello: {"t":"lan"} only follows it
            Thread writer = new Thread(() -> {
                long ping = System.currentTimeMillis() + 20000;
                try {
                    while (open && xyzRun) {
                        byte[] f = nativeXyzTake(50);
                        if (f != null) send(2, f, f.length);
                        if (System.currentTimeMillis() > ping) { send(9, new byte[0], 0); ping = System.currentTimeMillis() + 20000; }
                    }
                } catch (IOException e) {
                    close();
                }
            }, "roam-xyz-out");
            writer.setDaemon(true);
            writer.start();
            java.io.ByteArrayOutputStream message = new java.io.ByteArrayOutputStream();
            int messageOp = 0;
            try {
                while (open && xyzRun) {
                    byte[] h = readFully(2);
                    boolean fin = (h[0] & 0x80) != 0;
                    int op = h[0] & 0x0F;
                    long len = h[1] & 0x7F;
                    if (len == 126) { byte[] e = readFully(2); len = ((e[0] & 0xFF) << 8) | (e[1] & 0xFF); }
                    else if (len == 127) { byte[] e = readFully(8); len = 0; for (byte x : e) len = (len << 8) | (x & 0xFF); }
                    if (len > (1 << 20)) throw new IOException("a frame of " + len + " bytes");
                    byte[] mask = (h[1] & 0x80) != 0 ? readFully(4) : null;
                    byte[] data = readFully((int) len);
                    if (mask != null) for (int i = 0; i < data.length; i++) data[i] ^= mask[i & 3];
                    if (op == 8) {
                        int code = data.length >= 2 ? ((data[0] & 0xFF) << 8) | (data[1] & 0xFF) : 0;
                        Log.i(TAG, "nfsu2.xyz closed the link (" + code + ")");
                        return code;
                    }
                    if (op == 9) { send(10, data, data.length); continue; }
                    if (op == 10) continue;
                    if (op != 0) { message.reset(); messageOp = op; }
                    message.write(data, 0, data.length);
                    if (!fin) continue;
                    byte[] m = message.toByteArray();
                    message.reset();
                    if (messageOp == 2) nativeXyzFrame(m, m.length);
                    else if (messageOp == 1) control(new String(m, StandardCharsets.UTF_8), resume);
                }
                return 0;
            } finally {
                open = false;
                writer.interrupt();
            }
        }

        private void control(String text, String[] resume) {
            try {
                JSONObject m = new JSONObject(text);
                String t = m.optString("t");
                if (t.equals("welcome") && m.has("vip")) {
                    long vip = m.getLong("vip") & 0xFFFFFFFFL;
                    int mask = ipNum(m.optString("mask", "255.255.255.0"));
                    resume[0] = (vip >>> 24) + "." + ((vip >>> 16) & 255) + "." + ((vip >>> 8) & 255) + "." + (vip & 255);
                    resume[1] = m.optString("token", null);
                    said = 0;
                    nativeXyzLink((int) vip, mask);
                } else if (t.equals("queue")) {
                    queuePos = m.optInt("pos"); queueOf = m.optInt("of"); said = QUEUED;
                } else if (t.equals("kick") || t.equals("ban") || t.equals("rename")) {
                    Log.w(TAG, "nfsu2.xyz: " + text);
                }
            } catch (Exception e) {
                Log.i(TAG, "nfsu2.xyz: a message not understood: " + text);
            }
        }

        private static int ipNum(String s) {
            String[] p = s.split("\\.");
            if (p.length != 4) return 0xFFFFFF00;
            int v = 0;
            for (String x : p) v = (v << 8) | (Integer.parseInt(x) & 255);
            return v;
        }
    }
}
