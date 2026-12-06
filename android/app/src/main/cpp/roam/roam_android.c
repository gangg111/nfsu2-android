/* roam_android.c: free-roam multiplayer, the Android port's platform layer under the upstream core (roam_plat.h).
 *
 * The session (roam_core.c) talks UDP datagrams between IPv4 addresses. Here there is no LAN: the datagrams go over
 * nfsu2.xyz's virtual LAN switch (the upstream web port's server), switched on and off in the in-game overlay while
 * the game runs. A WebSocket (RoamLink.java, TLS needs Java) carries frames [kind 1, 0, 0, 0, src u32, dst u32,
 * sport u16, dport u16, datagram], big-endian; the switch gives us a virtual address 10.77.x.y in its welcome.
 * Friends come from the server's free-roam hub at 10.77.0.253 (rc_config.hub_ip), one car state per SNAP as the web
 * port sends (the WebSocket loses nothing).
 *
 * Threads: the network thread runs rc_tick every 10 ms; RoamLink's reader thread hands nfsu2.xyz frames in
 * (nativeXyzFrame) and its writer thread takes ours out (nativeXyzTake). Every touch of the session is under
 * roam_plat_lock(), which a fault in the game thread's frame step can release (fault_unlock).
 */
#include "roam_plat.h"
#include <jni.h>
#include <android/log.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define TAG "NFSU2-roam"
enum { NFS_ROAM_OFF = 0, NFS_ROAM_XYZ = 1 };
#define XYZ_HUB        0x0A4D00FDu        /* 10.77.0.253: nfsu2.xyz's free-roam hub */
#define XYZ_HDR        16
#define XYZ_MAX        1472               /* a frame's payload at most: net_proto.h NET_MAX_PAYLOAD */

int nfsRuntimeLog(int priority, const char *tag, const char *format, ...);   /* game_log.h: logcat and game.log */
void roam_log(const char *fmt, ...){
    char line[1024];
    va_list ap; va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    size_t n = strlen(line);
    if (n && line[n - 1] == '\n') line[n - 1] = 0;   /* the log adds its own */
    nfsRuntimeLog(ANDROID_LOG_INFO, TAG, "%s", line);
}

/* ---- options: set by RoamLink before the first frame (and after), read by roam_game.c ------------------------ */
static pthread_mutex_t g_opt_mu = PTHREAD_MUTEX_INITIALIZER;
static struct { char key[48]; char value[96]; } g_opt[48];
static int g_nopt;
const char *roam_opt(const char *name){
    const char *r = 0;
    pthread_mutex_lock(&g_opt_mu);
    for (int i = 0; i < g_nopt; i++) if (!strcmp(g_opt[i].key, name)){ r = g_opt[i].value; break; }
    pthread_mutex_unlock(&g_opt_mu);
    return r;   /* (an entry is never removed or moved: the pointer stays valid) */
}
static void opt_set(const char *k, const char *v){
    pthread_mutex_lock(&g_opt_mu);
    int i = 0;
    while (i < g_nopt && strcmp(g_opt[i].key, k)) i++;
    if (i == g_nopt && g_nopt < (int)(sizeof g_opt / sizeof g_opt[0])){ snprintf(g_opt[i].key, sizeof g_opt[i].key, "%s", k); g_nopt++; }
    if (i < g_nopt) snprintf(g_opt[i].value, sizeof g_opt[i].value, "%s", v);
    pthread_mutex_unlock(&g_opt_mu);
}

/* ---- clocks, random, misc ------------------------------------------------------------------------------------ */
int64_t roam_plat_now_us(void){
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}
uint64_t roam_win_ns(void){
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}
static long g_frame;
long roam_win_frame_no(void){ return g_frame; }
uint32_t roam_plat_random(void){ uint32_t r; do arc4random_buf(&r, sizeof r); while (!r); return r; }
const char *roam_ip_str(uint32_t ip, char *b){
    snprintf(b, 16, "%u.%u.%u.%u", ip >> 24, (ip >> 16) & 255u, (ip >> 8) & 255u, ip & 255u); return b; }
int roam_plat_test_mode(void){ return 0; }
int roam_plat_guard(int test_mode, uint32_t ip, int is_bcast){ (void)test_mode; (void)ip; (void)is_bcast; return 1; }
/* the port has no mod packs: another player's mod part is shown as itself (it is the stock part's key anyway) */
uint32_t modpacks_for_others(uint32_t key){ return key; }

/* ---- the session lock: recursive, and releasable after a fault in the frame step ---------------------------- */
static pthread_mutex_t g_mu;
static pthread_once_t  g_mu_once = PTHREAD_ONCE_INIT;
static __thread int    g_mu_depth;
static void mu_init(void){
    pthread_mutexattr_t a; pthread_mutexattr_init(&a); pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&g_mu, &a); pthread_mutexattr_destroy(&a);
}
void roam_plat_lock(void){
    pthread_once(&g_mu_once, mu_init);
    pthread_mutex_lock(&g_mu);
    g_mu_depth++;
}
void roam_plat_unlock(void){ g_mu_depth--; pthread_mutex_unlock(&g_mu); }
void nfs_roam_fault_unlock(void){ while (g_mu_depth > 0){ g_mu_depth--; pthread_mutex_unlock(&g_mu); } }

static rc_session     *g_s;
static roam_plat_cfg   g_cfg;
static roam_plat_stats g_st;          /* under g_mu */
void roam_plat_get_stats(roam_plat_stats *o){ roam_plat_lock(); *o = g_st; roam_plat_unlock(); }

static atomic_int g_want = NFS_ROAM_OFF;   /* the overlay's choice */
static int        g_mode = NFS_ROAM_OFF;   /* the relay the network thread runs (network thread only) */

/* ---- nfsu2.xyz: frames to and from RoamLink ------------------------------------------------------------------- */
static atomic_uint g_xyz_vip;              /* our virtual address (0: not on the switch) */
static atomic_uint g_xyz_mask;
#define XQ_N 512
static pthread_mutex_t g_xq_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  g_xq_cv = PTHREAD_COND_INITIALIZER;
static struct { uint16_t len; uint8_t b[XYZ_HDR + XYZ_MAX]; } g_xq[XQ_N];
static unsigned g_xq_head, g_xq_tail;     /* under g_xq_mu */
static uint64_t g_xyz_offline, g_xyz_full, g_xyz_in;
static void put32(uint8_t *p, uint32_t v){ p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static uint32_t get32(const uint8_t *p){ return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static void xyz_send(uint32_t ip, uint16_t port, const uint8_t *buf, int len){
    uint32_t vip = atomic_load(&g_xyz_vip);
    if (!vip){ g_xyz_offline++; return; }
    if (len <= 0 || len > RC_MAX_DGRAM){ g_st.send_err++; return; }
    pthread_mutex_lock(&g_xq_mu);
    if (g_xq_head - g_xq_tail >= XQ_N){ pthread_mutex_unlock(&g_xq_mu); g_xyz_full++; g_st.send_err++; return; }
    uint8_t *f = g_xq[g_xq_head % XQ_N].b;
    f[0] = 1; f[1] = f[2] = f[3] = 0;
    put32(f + 4, vip); put32(f + 8, ip);
    f[12] = (uint8_t)(g_cfg.port >> 8); f[13] = (uint8_t)g_cfg.port; f[14] = (uint8_t)(port >> 8); f[15] = (uint8_t)port;
    memcpy(f + XYZ_HDR, buf, (size_t)len);
    g_xq[g_xq_head % XQ_N].len = (uint16_t)(XYZ_HDR + len);
    g_xq_head++;
    pthread_cond_signal(&g_xq_cv);
    pthread_mutex_unlock(&g_xq_mu);
    g_st.sent++; g_st.sent_bytes += (uint64_t)len;
}
static void xyz_flush(void){ pthread_mutex_lock(&g_xq_mu); g_xq_tail = g_xq_head; pthread_mutex_unlock(&g_xq_mu); }

/* ---- the game's online mode on the same switch (guest_network.inc's virtual sockets) -------------------------------
 * The game's Winsock, while its online server is nfsu2.xyz, sends whole frames here (kinds 3 UDP, 4 TCP, 5 ICMP) and
 * gets the switch's frames of those kinds back (nfs_vnet_frame). The link is RoamLink's: it is up while free roam or
 * the online mode wants it (nfs_xyz_online_want, polled by RoamLink). */
void nfs_vnet_frame(const uint8_t *frame, int len);   /* guest_network.inc */
void nfs_vnet_link(uint32_t vip);
static atomic_int g_online_want;
void nfs_xyz_online_want(int on){ atomic_store(&g_online_want, on); }
uint32_t nfs_xyz_vip(void){ return atomic_load(&g_xyz_vip); }
uint32_t nfs_xyz_mask(void){ return atomic_load(&g_xyz_mask); }
/* one frame (header and payload; the source address is filled in here): 1 queued, 0 the queue is full, -1 offline */
int nfs_xyz_send_frame(uint8_t *f, int len){
    uint32_t vip = atomic_load(&g_xyz_vip);
    if (!vip) return -1;
    if (len < XYZ_HDR || len > XYZ_HDR + XYZ_MAX) return 0;
    put32(f + 4, vip);
    pthread_mutex_lock(&g_xq_mu);
    if (g_xq_head - g_xq_tail >= XQ_N){ pthread_mutex_unlock(&g_xq_mu); return 0; }
    memcpy(g_xq[g_xq_head % XQ_N].b, f, (size_t)len);
    g_xq[g_xq_head % XQ_N].len = (uint16_t)len;
    g_xq_head++;
    pthread_cond_signal(&g_xq_cv);
    pthread_mutex_unlock(&g_xq_mu);
    return 1;
}

/* ---- the session's I/O ------------------------------------------------------------------------------------------- */
static atomic_int g_io_mode;               /* the relay io_send uses (set by the network thread) */
static void io_send(void *u, uint32_t ip, uint16_t port, const uint8_t *buf, int len){
    (void)u;
    int m = atomic_load(&g_io_mode);
    if (m == NFS_ROAM_XYZ) xyz_send(ip, port, buf, len);
}
static void io_broadcast(void *u, uint16_t port, const uint8_t *buf, int len){
    (void)u;
    int m = atomic_load(&g_io_mode);
    if (m == NFS_ROAM_XYZ) xyz_send(0xFFFFFFFFu, port, buf, len);
}
void roam_game_event(int ev, int peer, const char *text);
static void io_event(void *u, int ev, int peer, const char *text){ (void)u; roam_game_event(ev, peer, text); }

/* ---- the network thread -------------------------------------------------------------------------------------------- */
static pthread_t  g_thr;
static int        g_thr_on;
static atomic_int g_stop;
static void relay_switch(int want){
    if (g_mode == NFS_ROAM_XYZ) xyz_flush();
    g_mode = want;
    atomic_store(&g_io_mode, want);
    roam_plat_lock();
    /* nfsu2.xyz's hub tells us the players near us */
    g_s->conf.hub_ip = want == NFS_ROAM_XYZ ? XYZ_HUB : 0;
    g_s->conf.hub_port = want == NFS_ROAM_XYZ ? g_cfg.port : 0;
    g_s->conf.snap_states = want == NFS_ROAM_XYZ ? 1 : RC_SNAP_STATES;
    roam_plat_unlock();
    roam_log("[roam] relay: %s\n", want == NFS_ROAM_XYZ ? "nfsu2.xyz" : "off");
}
static void *net_main(void *u){
    (void)u;
    int64_t next_tick = 0;
    while (!atomic_load(&g_stop)){
        int want = atomic_load(&g_want);
        if (want != g_mode) relay_switch(want);
        usleep(5000);
        int64_t now = roam_plat_now_us();
        if (now >= next_tick){ roam_plat_lock(); rc_tick(g_s, now); roam_plat_unlock(); next_tick = now + 10000; }
    }
    return 0;
}

int roam_plat_start(const roam_plat_cfg *cfg, rc_session *s){
    g_cfg = *cfg; g_s = s;
    memset(&g_st, 0, sizeof g_st);
    pthread_once(&g_mu_once, mu_init);
    rc_io io = { 0, io_send, io_broadcast, io_event };
    roam_plat_lock(); s->io = io; roam_plat_unlock();
    atomic_store(&g_stop, 0);
    if (pthread_create(&g_thr, 0, net_main, 0) != 0){ roam_log("[roam] no network thread\n"); return -1; }
    g_thr_on = 1;
    roam_log("[roam] platform up: port %u\n", g_cfg.port);
    return 0;
}
void roam_plat_stop(uint8_t reason){
    if (!g_thr_on) return;
    roam_plat_lock(); rc_shutdown(g_s, reason); roam_plat_unlock();
    atomic_store(&g_stop, 1);
    pthread_join(g_thr, 0); g_thr_on = 0;
    g_mode = NFS_ROAM_OFF; atomic_store(&g_io_mode, NFS_ROAM_OFF);
}

/* a.b.c.d[:port] list (NFSU2_ROAM_PEERS) */
int roam_plat_parse_peers(const char *list, int test_mode, uint16_t defport, uint32_t *ip, uint16_t *port, int max){
    (void)test_mode;
    int n = 0;
    if (!list) return 0;
    const char *p = list;
    while (*p && n < max){
        while (*p == ' ' || *p == ',' || *p == ';') p++;
        if (!*p) break;
        unsigned a, b, c, d, pt = defport; int used = 0;
        if (sscanf(p, "%u.%u.%u.%u%n", &a, &b, &c, &d, &used) == 4 && a < 256 && b < 256 && c < 256 && d < 256){
            p += used;
            if (*p == ':'){ p++; pt = (unsigned)strtoul(p, (char **)&p, 10); }
            if (pt && pt < 65536){ ip[n] = a << 24 | b << 16 | c << 8 | d; port[n] = (uint16_t)pt; n++; }
        } else while (*p && *p != ',' && *p != ';' && *p != ' ') p++;
    }
    return n;
}

/* ---- the game thread's side (guest_runtime.cpp's frame hook) ------------------------------------------------------- */
int nfs_roam_wanted(void){ return atomic_load(&g_want) != NFS_ROAM_OFF; }
void nfs_roam_count_frame(void){ g_frame++; }

/* ---- RoamLink.java -------------------------------------------------------------------------------------------------- */
#define JFN(name) Java_com_nfsu2_androidevolved_RoamLink_##name
JNIEXPORT void JNICALL JFN(nativeOption)(JNIEnv *env, jclass cls, jstring key, jstring value){
    (void)cls;
    const char *k = (*env)->GetStringUTFChars(env, key, 0), *v = (*env)->GetStringUTFChars(env, value, 0);
    if (k && v) opt_set(k, v);
    if (v) (*env)->ReleaseStringUTFChars(env, value, v);
    if (k) (*env)->ReleaseStringUTFChars(env, key, k);
}
JNIEXPORT void JNICALL JFN(nativeRelay)(JNIEnv *env, jclass cls, jint relay){
    (void)env; (void)cls;
    atomic_store(&g_want, relay == NFS_ROAM_XYZ ? relay : NFS_ROAM_OFF);
}
JNIEXPORT void JNICALL JFN(nativeXyzLink)(JNIEnv *env, jclass cls, jint vip, jint mask){
    (void)env; (void)cls;
    char a[16];
    if (vip) roam_log("[roam] nfsu2.xyz: on the switch as %s\n", roam_ip_str((uint32_t)vip, a));
    else if (atomic_load(&g_xyz_vip)) roam_log("[roam] nfsu2.xyz: off the switch\n");
    atomic_store(&g_xyz_mask, (uint32_t)mask);
    atomic_store(&g_xyz_vip, (uint32_t)vip);
    if (!vip) xyz_flush();
    nfs_vnet_link((uint32_t)vip);
}
JNIEXPORT jboolean JNICALL JFN(nativeOnlineWanted)(JNIEnv *env, jclass cls){
    (void)env; (void)cls;
    return atomic_load(&g_online_want) ? JNI_TRUE : JNI_FALSE;
}
/* a binary frame from the switch: a UDP datagram to us (or to everybody) goes to the session */
JNIEXPORT void JNICALL JFN(nativeXyzFrame)(JNIEnv *env, jclass cls, jbyteArray frame, jint len){
    (void)cls;
    uint8_t b[XYZ_HDR + XYZ_MAX];
    if (len < XYZ_HDR || len > (jint)sizeof b) return;
    (*env)->GetByteArrayRegion(env, frame, 0, len, (jbyte *)b);
    if (b[0] >= 3 && b[0] <= 5){ nfs_vnet_frame(b, len); return; }   /* the game's online mode */
    if (len > XYZ_HDR + RC_MAX_DGRAM || !g_s || atomic_load(&g_io_mode) != NFS_ROAM_XYZ) return;
    uint32_t vip = atomic_load(&g_xyz_vip), src = get32(b + 4), dst = get32(b + 8);
    if (b[0] != 1 || !vip || (dst != vip && dst != 0xFFFFFFFFu) || src == vip) return;
    uint16_t sport = (uint16_t)(b[12] << 8 | b[13]);
    int n = len - XYZ_HDR;
    int64_t now = roam_plat_now_us();
    roam_plat_lock();
    g_st.recv++; g_st.recv_bytes += (uint64_t)n; g_xyz_in++;
    rc_receive(g_s, src, sport, b + XYZ_HDR, n, now);
    roam_plat_unlock();
}
/* the next frame for the switch, waiting up to timeoutMs; null when none */
JNIEXPORT jbyteArray JNICALL JFN(nativeXyzTake)(JNIEnv *env, jclass cls, jint timeoutMs){
    (void)cls;
    uint8_t f[XYZ_HDR + XYZ_MAX]; int n = 0;
    pthread_mutex_lock(&g_xq_mu);
    if (g_xq_head == g_xq_tail && timeoutMs > 0){
        struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += (long)(timeoutMs % 1000) * 1000000L; ts.tv_sec += timeoutMs / 1000 + ts.tv_nsec / 1000000000L;
        ts.tv_nsec %= 1000000000L;
        pthread_cond_timedwait(&g_xq_cv, &g_xq_mu, &ts);
    }
    if (g_xq_head != g_xq_tail){
        n = g_xq[g_xq_tail % XQ_N].len; memcpy(f, g_xq[g_xq_tail % XQ_N].b, (size_t)n); g_xq_tail++;
    }
    pthread_mutex_unlock(&g_xq_mu);
    if (!n) return 0;
    jbyteArray a = (*env)->NewByteArray(env, n);
    if (a) (*env)->SetByteArrayRegion(env, a, 0, n, (const jbyte *)f);
    return a;
}
/* for the overlay: how many friends the session has now (-1: not running) */
JNIEXPORT jint JNICALL JFN(nativeFriends)(JNIEnv *env, jclass cls){
    (void)env; (void)cls;
    if (!g_thr_on) return -1;
    roam_plat_lock(); int n = rc_established(g_s); roam_plat_unlock();
    return n;
}
