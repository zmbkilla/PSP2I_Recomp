/* Ad hoc play's link (psprecomp/adhoc.h) on Windows: one TCP connection per
 * player, IPv4 or IPv6. See port/ADHOC.md.
 *
 * When the game starts an ad hoc session, a small window asks Host or Join.
 * The host listens (on every address, IPv6 and IPv4, port adhoc_port); a
 * joiner connects to the address it types. Every message goes over that one
 * connection; the host passes messages between joiners on. The link is this
 * project's own design:
 *
 *   frame:   u32 length (of what follows, little-endian), u8 kind, body
 *   HELLO 1: the joiner's address (6) and nickname (32)
 *   PEERS 2: u8 count, then address (6) + nickname (32) per player (the host
 *            sends the whole list -- itself included -- on every change)
 *   MSG   3: from (6), to (6; FF..FF everyone), the game's message
 *   AUTH  4: (host, when its room has a password, after a HELLO) u8 0 = the
 *            room needs a password / 1 = the last answer was wrong, then a
 *            16-byte random challenge
 *   PROOF 5: (joiner, when its game picks this host to join) SHA-256 of the
 *            challenge followed by the password (32); the password itself is
 *            never sent. Wrong: AUTH 1 with a new challenge, and the
 *            connection is dropped after AUTH_TRIES wrong answers.
 *   OK    6: (host) the password was right.
 *   PLUGINS 7: (host, right after a HELLO) u8 count, then per plugin its
 *            name (32), version (16) and the SHA-256 of its file (32).
 * A joiner in a password room sees the room (the host's HELLOs and PEERS
 * with the host in it) but is not in the session -- not in anyone's player
 * list, its messages dropped -- until its password is right. Its game's JOIN
 * waits for that (adhoc_link_join_gate, psp_adhoc_set_join_gate).
 *
 * Plugins: a joiner whose host runs plugins is shown the host's list when its
 * game picks the room, before the JOIN goes out, and joins or backs out.
 * While it plays in that session only its plugins with the same file as one
 * of the host's run; the rest are off until the session ends.
 *
 * Addresses are made up at start (02:50:32:69:xx:yy, locally administered),
 * so two copies of the game on one PC never clash. */

#include "adhoc_link.h"
#include "plugins.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "bcrypt.lib")

enum { K_HELLO = 1, K_PEERS = 2, K_MSG = 3, K_AUTH = 4, K_PROOF = 5, K_OK = 6, K_PLUGINS = 7 };
#define NICK 32
#define NONCE 16
#define PROOF 32
#define AUTH_TRIES 5
#define PASS_MAX 32
#define MAX_CONN 15                       /* joiners a host takes */
#define FRAME_MAX (64 * 1024)
#define PLUGIN_WIRE (PLUGIN_NAME_LEN + PLUGIN_VER_LEN + 32)

static const uint8_t BCAST[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

static CRITICAL_SECTION g_lock;
static volatile LONG g_state = PSP_ADHOC_LINK_IDLE;
static int g_is_host;
static uint8_t g_mac[6];
static char g_nick[NICK] = "PLAYER";
static char g_addr[256] = "";
static int g_port = 27321;
static HWND g_owner;
static void (*g_save)(const char *addr, int port);
static void (*g_log)(const char *fmt, ...);
static void tune(SOCKET s);

typedef struct {
    SOCKET s;
    uint8_t mac[6];
    char nick[NICK];
    int known;                            /* its HELLO arrived: it sees the room */
    int authed;                           /* host: in the session (no password, or the right one) */
    int asked;                            /* host: AUTH sent, the password not right yet */
    int tries;                            /* host: wrong answers so far */
    uint8_t nonce[NONCE];                 /* host: the challenge it was sent */
    uint8_t *in;
    uint32_t in_len, in_cap;
} conn;
static conn g_conn[MAX_CONN + 1];        /* host: joiners; joiner: [0] the host */
static SOCKET g_listen = INVALID_SOCKET;
static HANDLE g_thread;
static volatile LONG g_stop;

static psp_adhoc_peer g_peers[16];       /* the session, this player not included */
static int g_npeers;

/* The room password: the host's (empty: an open room); a joiner's request
 * for one (main thread answers through adhoc_link_password_answer). */
static char g_room_pass[PASS_MAX];
static uint8_t g_join_nonce[NONCE];
static volatile LONG g_pw_want, g_pw_wrong, g_pw_cancel;
static volatile LONG g_room_locked;      /* joiner: the host's room has a password */
static volatile LONG g_pw_ok;            /* joiner: the host took our password */
static volatile LONG g_pw_asking;        /* joiner: the game's JOIN waits on the prompt / the host */

/* Joiner: the host's plugins (its PLUGINS frame) and the player's answer to
 * the list (main thread, adhoc_link_plugins_answer). */
static plugin_id *g_hp;                  /* any number (the PLUGINS frame: a 2-byte count) */
static int g_nhp, g_chp;
static volatile LONG g_pl_want, g_pl_ok, g_pl_cancel, g_pl_asking;
static volatile LONG g_pl_restricted;     /* joiner: its plugins cut to the host's for this session */

/* SHA-256(challenge || password) with Windows' CNG; 0 on success. */
static int proof_of(const uint8_t nonce[NONCE], const char *pass, uint8_t out[PROOF]) {
    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_HASH_HANDLE h = NULL;
    int rc = -1;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0) != 0) return -1;
    if (BCryptCreateHash(alg, &h, NULL, 0, NULL, 0, 0) == 0 &&
        BCryptHashData(h, (PUCHAR)nonce, NONCE, 0) == 0 &&
        BCryptHashData(h, (PUCHAR)pass, (ULONG)strlen(pass), 0) == 0 &&
        BCryptFinishHash(h, out, PROOF, 0) == 0) rc = 0;
    if (h) BCryptDestroyHash(h);
    BCryptCloseAlgorithmProvider(alg, 0);
    return rc;
}

static void new_nonce(uint8_t n[NONCE]) { BCryptGenRandom(NULL, n, NONCE, BCRYPT_USE_SYSTEM_PREFERRED_RNG); }

/* messages for this player */
typedef struct msg { struct msg *next; uint8_t from[6]; uint32_t len; uint8_t data[]; } msg;
static msg *g_qhead, *g_qtail;

static void lg(const char *fmt, ...) {
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    fprintf(stderr, "adhoc link: %s\n", line);
    if (g_log) g_log("[adhoc] %s", line);
}

/* ---- framing ---------------------------------------------------------------------------- */

static int send_all(SOCKET s, const uint8_t *p, int n) {
    while (n > 0) {
        const int k = send(s, (const char *)p, n, 0);
        if (k <= 0) return -1;
        p += k;
        n -= k;
    }
    return 0;
}

static int send_frame(SOCKET s, int kind, const uint8_t *a, uint32_t alen, const uint8_t *b, uint32_t blen) {
    uint8_t hdr[5];
    const uint32_t len = 1 + alen + blen;
    hdr[0] = (uint8_t)len; hdr[1] = (uint8_t)(len >> 8); hdr[2] = (uint8_t)(len >> 16); hdr[3] = (uint8_t)(len >> 24);
    hdr[4] = (uint8_t)kind;
    if (send_all(s, hdr, 5) || (alen && send_all(s, a, (int)alen)) || (blen && send_all(s, b, (int)blen))) return -1;
    return 0;
}

static void queue_local(const uint8_t from[6], const uint8_t *data, uint32_t len) {
    msg *m = (msg *)malloc(sizeof *m + len);
    if (!m) return;
    m->next = NULL;
    memcpy(m->from, from, 6);
    m->len = len;
    memcpy(m->data, data, len);
    if (g_qtail) g_qtail->next = m; else g_qhead = m;
    g_qtail = m;
}

/* host: the player list (itself first) to every joiner, and as its own peers */
static void host_peers_changed(void) {
    uint8_t buf[1 + 16 * (6 + NICK)];
    int n = 0;
    memcpy(buf + 1, g_mac, 6);
    memcpy(buf + 1 + 6, g_nick, NICK);
    n = 1;
    g_npeers = 0;
    for (int i = 0; i < MAX_CONN && n < 16; i++) {
        if (g_conn[i].s == INVALID_SOCKET || !g_conn[i].authed) continue;   /* in the session only */
        memcpy(buf + 1 + n * (6 + NICK), g_conn[i].mac, 6);
        memcpy(buf + 1 + n * (6 + NICK) + 6, g_conn[i].nick, NICK);
        memcpy(g_peers[g_npeers].mac, g_conn[i].mac, 6);
        snprintf(g_peers[g_npeers].nickname, sizeof g_peers[g_npeers].nickname, "%.*s", NICK, g_conn[i].nick);
        g_npeers++;
        n++;
    }
    buf[0] = (uint8_t)n;
    for (int i = 0; i < MAX_CONN; i++)
        if (g_conn[i].s != INVALID_SOCKET && g_conn[i].known)
            send_frame(g_conn[i].s, K_PEERS, buf, (uint32_t)(1 + n * (6 + NICK)), NULL, 0);
}

static void drop_conn(conn *c) {
    if (c->s == INVALID_SOCKET) return;
    closesocket(c->s);
    c->s = INVALID_SOCKET;
    free(c->in);
    c->in = NULL;
    c->in_len = c->in_cap = 0;
    if (g_is_host) {
        char m[18];
        snprintf(m, sizeof m, "%02X:%02X:%02X:%02X:%02X:%02X", c->mac[0], c->mac[1], c->mac[2], c->mac[3], c->mac[4], c->mac[5]);
        if (c->authed) lg("%s (%s) left", c->nick, m);
        c->known = 0;
        c->authed = 0;
        c->asked = 0;
        c->tries = 0;
        host_peers_changed();
    } else {
        lg("the connection to the host is gone");
        g_npeers = 0;
        InterlockedExchange(&g_state, PSP_ADHOC_LINK_FAILED);
    }
}

/* one whole frame from conn c (under the lock) */
static void on_frame(conn *c, const uint8_t *f, uint32_t len) {
    if (!len) return;
    const int kind = f[0];
    f++; len--;
    if (kind == K_HELLO && g_is_host && len >= 6 + NICK && !c->known) {
        memcpy(c->mac, f, 6);
        memcpy(c->nick, f + 6, NICK);
        c->nick[NICK - 1] = 0;
        c->known = 1;                         /* it sees the room (HELLOs, PEERS) */
        {                                     /* this host's plugins, before anything else */
            int n = plugins_list(NULL, 0);
            if (n > 0xFFFF) n = 0xFFFF;
            plugin_id *ids = (plugin_id *)calloc((size_t)(n ? n : 1), sizeof *ids);
            uint8_t *b = (uint8_t *)malloc(2 + (size_t)n * PLUGIN_WIRE);
            if (ids && b) {
                n = plugins_list(ids, n);
                b[0] = (uint8_t)(n & 0xFF); b[1] = (uint8_t)(n >> 8);
                for (int i = 0; i < n; i++) {
                    uint8_t *e = b + 2 + (size_t)i * PLUGIN_WIRE;
                    memcpy(e, ids[i].name, PLUGIN_NAME_LEN);
                    memcpy(e + PLUGIN_NAME_LEN, ids[i].version, PLUGIN_VER_LEN);
                    memcpy(e + PLUGIN_NAME_LEN + PLUGIN_VER_LEN, ids[i].sha256, 32);
                }
                send_frame(c->s, K_PLUGINS, b, (uint32_t)(2 + (size_t)n * PLUGIN_WIRE), NULL, 0);
            }
            free(ids); free(b);
        }
        if (g_room_pass[0]) {                 /* the room has a password: asked when its game joins */
            uint8_t a[1 + NONCE] = { 0 };
            new_nonce(c->nonce);
            memcpy(a + 1, c->nonce, NONCE);
            c->asked = 1;
            lg("%s sees the room (its password is asked when it joins)", c->nick);
            send_frame(c->s, K_AUTH, a, sizeof a, NULL, 0);
        } else {
            c->authed = 1;
            lg("%s joined", c->nick);
        }
        host_peers_changed();
    } else if (kind == K_PROOF && g_is_host && c->asked && !c->authed && len >= PROOF) {
        uint8_t want[PROOF];
        if (proof_of(c->nonce, g_room_pass, want) == 0 && !memcmp(want, f, PROOF)) {
            c->asked = 0;
            c->authed = 1;
            lg("%s joined (password right)", c->nick);
            send_frame(c->s, K_OK, NULL, 0, NULL, 0);
            host_peers_changed();
        } else if (++c->tries >= AUTH_TRIES) {
            lg("%s gave a wrong password %d times: dropped", c->nick, c->tries);
            drop_conn(c);
        } else {
            uint8_t a[1 + NONCE] = { 1 };
            new_nonce(c->nonce);
            memcpy(a + 1, c->nonce, NONCE);
            lg("%s gave a wrong password (%d of %d)", c->nick, c->tries, AUTH_TRIES);
            send_frame(c->s, K_AUTH, a, sizeof a, NULL, 0);
        }
    } else if (kind == K_AUTH && !g_is_host && len >= 1 + NONCE) {
        memcpy(g_join_nonce, f + 1, NONCE);
        InterlockedExchange(&g_room_locked, 1);
        if (f[0] && g_pw_asking) {                /* wrong: ask the player again */
            lg("the host refused the password: asking again");
            InterlockedExchange(&g_pw_wrong, 1);
            InterlockedExchange(&g_pw_want, 1);
        } else if (!f[0]) lg("the host's room has a password (asked when joining)");
    } else if (kind == K_PLUGINS && !g_is_host && len >= 2) {
        const int cnt = f[0] | f[1] << 8;
        g_nhp = 0;
        for (int i = 0; i < cnt && (uint64_t)2 + (uint64_t)(i + 1) * PLUGIN_WIRE <= len; i++) {
            const uint8_t *e = f + 2 + (size_t)i * PLUGIN_WIRE;
            if (g_nhp >= g_chp) {
                const int c2 = g_chp ? g_chp * 2 : 16;
                plugin_id *q = (plugin_id *)realloc(g_hp, (size_t)c2 * sizeof *q);
                if (!q) break;
                g_hp = q; g_chp = c2;
            }
            plugin_id *d = &g_hp[g_nhp++];
            memcpy(d->name, e, PLUGIN_NAME_LEN); d->name[PLUGIN_NAME_LEN - 1] = 0;
            memcpy(d->version, e + PLUGIN_NAME_LEN, PLUGIN_VER_LEN); d->version[PLUGIN_VER_LEN - 1] = 0;
            memcpy(d->sha256, e + PLUGIN_NAME_LEN + PLUGIN_VER_LEN, 32);
        }
        if (g_nhp) {
            lg("the host runs %d plugin(s):", g_nhp);
            for (int i = 0; i < g_nhp; i++) lg("  %s %s", g_hp[i].name, g_hp[i].version);
        } else lg("the host runs no plugins");
    } else if (kind == K_OK && !g_is_host) {
        lg("the host took the password");
        InterlockedExchange(&g_pw_ok, 1);
    } else if (kind == K_PEERS && !g_is_host && len >= 1) {
        const int n = f[0];
        g_npeers = 0;
        for (int i = 0; i < n && (uint32_t)(1 + (i + 1) * (6 + NICK)) <= len && g_npeers < 16; i++) {
            const uint8_t *e = f + 1 + i * (6 + NICK);
            if (!memcmp(e, g_mac, 6)) continue;
            memcpy(g_peers[g_npeers].mac, e, 6);
            snprintf(g_peers[g_npeers].nickname, sizeof g_peers[g_npeers].nickname, "%.*s", NICK, (const char *)e + 6);
            g_npeers++;
        }
        if (g_state == PSP_ADHOC_LINK_ASKING) { lg("in the host's session (%d other player(s))", g_npeers); InterlockedExchange(&g_state, PSP_ADHOC_LINK_UP); }
    } else if (kind == K_MSG && len >= 12 && (!g_is_host || c->authed)) {
        const uint8_t *from = f, *to = f + 6, *data = f + 12;
        const uint32_t dlen = len - 12;
        const int all = !memcmp(to, BCAST, 6);
        if (all || !memcmp(to, g_mac, 6)) queue_local(from, data, dlen);
        if (g_is_host)                       /* pass it on, to players in the session */
            for (int i = 0; i < MAX_CONN; i++) {
                conn *o = &g_conn[i];
                if (o == c || o->s == INVALID_SOCKET || !o->authed) continue;
                if (all || !memcmp(to, o->mac, 6)) send_frame(o->s, K_MSG, f, 12, data, dlen);
            }
    }
}

static void on_readable(conn *c) {
    if (c->in_cap - c->in_len < 4096) {
        uint32_t cap = c->in_cap ? c->in_cap * 2 : 16384;
        uint8_t *n = (uint8_t *)realloc(c->in, cap);
        if (!n) { drop_conn(c); return; }
        c->in = n;
        c->in_cap = cap;
    }
    const int k = recv(c->s, (char *)c->in + c->in_len, (int)(c->in_cap - c->in_len), 0);
    if (k <= 0) { drop_conn(c); return; }
    c->in_len += (uint32_t)k;
    uint32_t pos = 0;
    while (c->in_len - pos >= 4) {
        const uint8_t *p = c->in + pos;
        const uint32_t len = (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
        if (len > FRAME_MAX) { drop_conn(c); return; }
        if (c->in_len - pos - 4 < len) break;
        on_frame(c, p + 4, len);
        if (c->s == INVALID_SOCKET) return;
        pos += 4 + len;
    }
    memmove(c->in, c->in + pos, c->in_len - pos);
    c->in_len -= pos;
}

static DWORD WINAPI net_thread(LPVOID arg) {
    (void)arg;
    while (!g_stop) {
        fd_set rd;
        FD_ZERO(&rd);
        EnterCriticalSection(&g_lock);
        if (g_listen != INVALID_SOCKET) FD_SET(g_listen, &rd);
        for (int i = 0; i <= MAX_CONN; i++) if (g_conn[i].s != INVALID_SOCKET) FD_SET(g_conn[i].s, &rd);
        LeaveCriticalSection(&g_lock);
        struct timeval tv = { 0, 100000 };
        if (rd.fd_count == 0) { Sleep(100); continue; }
        if (select(0, &rd, NULL, NULL, &tv) <= 0) continue;
        EnterCriticalSection(&g_lock);
        if (g_listen != INVALID_SOCKET && FD_ISSET(g_listen, &rd)) {
            SOCKET s = accept(g_listen, NULL, NULL);
            if (s != INVALID_SOCKET) {
                int slot = -1;
                for (int i = 0; i < MAX_CONN && slot < 0; i++) if (g_conn[i].s == INVALID_SOCKET) slot = i;
                if (slot < 0) closesocket(s);
                else {
                    tune(s);
                    memset(&g_conn[slot], 0, sizeof g_conn[slot]);
                    g_conn[slot].s = s;
                }
            }
        }
        for (int i = 0; i <= MAX_CONN; i++)
            if (g_conn[i].s != INVALID_SOCKET && FD_ISSET(g_conn[i].s, &rd)) on_readable(&g_conn[i]);
        LeaveCriticalSection(&g_lock);
    }
    return 0;
}

/* ---- host / join ------------------------------------------------------------------------- */

static int start_host(void) {
    SOCKET s = socket(AF_INET6, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) { lg("cannot open a socket (%d)", WSAGetLastError()); return -1; }
    const DWORD off = 0;
    setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, (const char *)&off, sizeof off);   /* IPv4 too */
    struct sockaddr_in6 a;
    memset(&a, 0, sizeof a);
    a.sin6_family = AF_INET6;
    a.sin6_port = htons((u_short)g_port);
    a.sin6_addr = in6addr_any;
    if (bind(s, (struct sockaddr *)&a, sizeof a) != 0 || listen(s, 8) != 0) {
        lg("cannot listen on port %d (%d): is another copy hosting?", g_port, WSAGetLastError());
        closesocket(s);
        return -1;
    }
    g_listen = s;
    g_is_host = 1;
    g_npeers = 0;
    lg("hosting on port %d", g_port);
    {
        int n = plugins_list(NULL, 0);
        plugin_id *ids = n ? (plugin_id *)calloc((size_t)n, sizeof *ids) : NULL;
        if (ids) {
            n = plugins_list(ids, n);
            lg("this host's plugins (joiners are shown them):");
            for (int i = 0; i < n; i++) lg("  %s %s", ids[i].name, ids[i].version);
        }
        free(ids);
    }
    return 0;
}

static int start_join(const char *host) {
    char port[16];
    snprintf(port, sizeof port, "%d", g_port);
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, port, &hints, &res) != 0 || !res) { lg("cannot find %s", host); return -1; }
    SOCKET s = INVALID_SOCKET;
    for (struct addrinfo *r = res; r && s == INVALID_SOCKET; r = r->ai_next) {
        s = socket(r->ai_family, r->ai_socktype, r->ai_protocol);
        if (s == INVALID_SOCKET) continue;
        if (connect(s, r->ai_addr, (int)r->ai_addrlen) != 0) { closesocket(s); s = INVALID_SOCKET; }
    }
    freeaddrinfo(res);
    if (s == INVALID_SOCKET) { lg("cannot connect to %s port %d", host, g_port); return -1; }
    tune(s);
    g_is_host = 0;
    memset(&g_conn[0], 0, sizeof g_conn[0]);
    g_conn[0].s = s;
    send_frame(s, K_HELLO, g_mac, 6, (const uint8_t *)g_nick, NICK);
    lg("connected to %s port %d, waiting for the host", host, g_port);
    return 0;
}

/* No time limits of the link's own on a slow connection; keep-alive only
 * notices one that is really gone (a closed laptop, a lost route). */
static void tune(SOCKET s) {
    const BOOL one = TRUE;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one);
    setsockopt(s, SOL_SOCKET, SO_KEEPALIVE, (const char *)&one, sizeof one);
}

static void start_thread(void) {
    g_stop = 0;
    if (!g_thread) g_thread = CreateThread(NULL, 0, net_thread, NULL, 0, NULL);
}

static void l_end(void);

/* ---- the Host / Join window ---------------------------------------------------------------- */

enum { ID_HOST = 101, ID_JOIN, ID_ADDR, ID_PORT, ID_OK, ID_CANCEL, ID_PROMPT };
static HWND g_dlg;
static int g_dlg_result;                 /* 0 open, 1 ok, -1 cancelled */
static int g_role;                       /* PSP_ADHOC_ROLE_* of this begin(), for ask_thread */

static void my_addresses(char *out, size_t cap) {
    char name[256];
    out[0] = 0;
    if (gethostname(name, sizeof name) != 0) return;
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    if (getaddrinfo(name, NULL, &hints, &res) != 0) return;
    size_t n = 0;
    for (struct addrinfo *r = res; r && n + 64 < cap; r = r->ai_next) {
        char ip[64];
        if (getnameinfo(r->ai_addr, (socklen_t)r->ai_addrlen, ip, sizeof ip, NULL, 0, NI_NUMERICHOST) != 0) continue;
        if (strchr(ip, '%')) continue;                           /* link-local IPv6 */
        n += (size_t)snprintf(out + n, cap - n, "%s%s", n ? ", " : "", ip);
    }
    freeaddrinfo(res);
}

/* The window's answer, taken when OK is pressed. */
static int g_ans_host, g_ans_port;
static char g_ans_addr[256];

/* ---- the controller in the window ----
 * The main thread hands over the buttons it polls (adhoc_link_pad); the
 * window reads them on a timer. The address: D-pad left / right moves along
 * it, up / down changes the character there, Square deletes it; L / R picks
 * Host / Join (when asked); Circle OK, Cross Cancel. */
#define PAD_UP       0x0010u
#define PAD_RIGHT    0x0020u
#define PAD_DOWN     0x0040u
#define PAD_LEFT     0x0080u
#define PAD_L        0x0100u
#define PAD_R        0x0200u
#define PAD_CIRCLE   0x2000u
#define PAD_CROSS    0x4000u
#define PAD_SQUARE   0x8000u
static volatile LONG g_pad_now;
static uint32_t g_pad_prev;
static int g_caret;

int adhoc_link_pad(uint32_t buttons) {
    InterlockedExchange(&g_pad_now, (LONG)buttons);
    return g_dlg != NULL && IsWindowVisible(g_dlg);
}

static void pad_step(HWND h) {
    static const char CHARS[] = "0123456789.:abcdef";
    const uint32_t now = (uint32_t)g_pad_now, hit = now & ~g_pad_prev;
    g_pad_prev = now;
    if (!hit) return;
    if (hit & PAD_CIRCLE) { SendMessageA(h, WM_COMMAND, ID_OK, 0); return; }
    if (hit & PAD_CROSS) { SendMessageA(h, WM_COMMAND, ID_CANCEL, 0); return; }
    if (hit & (PAD_L | PAD_R)) {
        CheckRadioButton(h, ID_HOST, ID_JOIN, (hit & PAD_L) ? ID_HOST : ID_JOIN);
        EnableWindow(GetDlgItem(h, ID_ADDR), !(hit & PAD_L));
    }
    if (IsDlgButtonChecked(h, ID_HOST) == BST_CHECKED) return;
    char a[256];
    GetDlgItemTextA(h, ID_ADDR, a, sizeof a);
    int n = (int)strlen(a);
    if (g_caret > n) g_caret = n;
    if (hit & PAD_LEFT && g_caret > 0) g_caret--;
    if (hit & PAD_RIGHT && g_caret < n) g_caret++;
    if (hit & (PAD_UP | PAD_DOWN)) {
        if (g_caret == n && n + 1 < (int)sizeof a) { a[n++] = (hit & PAD_UP) ? CHARS[0] : CHARS[sizeof CHARS - 2]; a[n] = 0; }
        else {
            const char *p = strchr(CHARS, a[g_caret]);
            const int k = p && *p ? (int)(p - CHARS) : 0, m = (int)sizeof CHARS - 1;
            a[g_caret] = CHARS[(k + ((hit & PAD_UP) ? 1 : m - 1)) % m];
        }
    }
    if (hit & PAD_SQUARE && n) {
        const int at = g_caret < n ? g_caret : n - 1;
        memmove(a + at, a + at + 1, (size_t)(n - at));
        n--;
        if (g_caret > n) g_caret = n;
    }
    SetDlgItemTextA(h, ID_ADDR, a);
    SendDlgItemMessageA(h, ID_ADDR, EM_SETSEL, (WPARAM)g_caret, (LPARAM)(g_caret < n ? g_caret + 1 : g_caret));
}

static LRESULT CALLBACK dlg_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_TIMER:
        pad_step(h);
        return 0;
    case WM_COMMAND:
        if (LOWORD(wp) == ID_OK) {
            g_ans_host = IsDlgButtonChecked(h, ID_HOST) == BST_CHECKED;
            GetDlgItemTextA(h, ID_ADDR, g_ans_addr, sizeof g_ans_addr);
            char pt[16];
            GetDlgItemTextA(h, ID_PORT, pt, sizeof pt);
            g_ans_port = atoi(pt);
            g_dlg_result = 1;
            DestroyWindow(h);
            return 0;
        }
        if (LOWORD(wp) == ID_CANCEL) { g_dlg_result = -1; DestroyWindow(h); return 0; }
        if (LOWORD(wp) == ID_HOST || LOWORD(wp) == ID_JOIN)
            EnableWindow(GetDlgItem(h, ID_ADDR), IsDlgButtonChecked(h, ID_JOIN) == BST_CHECKED);
        break;
    case WM_CLOSE:
        g_dlg_result = -1;
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        g_dlg = NULL;
        return 0;
    }
    return DefWindowProcA(h, m, wp, lp);
}

static HWND add(HWND p, const char *cls, const char *text, DWORD style, int x, int y, int w, int hgt, int id, HFONT f) {
    HWND c = CreateWindowExA(!strcmp(cls, "EDIT") ? WS_EX_CLIENTEDGE : 0, cls, text, WS_CHILD | WS_VISIBLE | style,
                             x, y, w, hgt, p, (HMENU)(INT_PTR)id, GetModuleHandleA(NULL), NULL);
    SendMessageA(c, WM_SETFONT, (WPARAM)f, TRUE);
    return c;
}

/* The ad hoc prompt in the game window (join_prompt.c, main.c): when on,
 * hosting asks the port and joining the host's address and port there
 * instead of this window -- a controller answers it like the settings menu. */
static int g_use_prompt;
static volatile LONG g_prompt_want, g_prompt_answer;   /* answer: 0 waiting, 1 answered, -1 cancelled */
static char g_prompt_addr[256];
static int g_prompt_port;

void adhoc_link_use_prompt(int on) { g_use_prompt = on; }

int adhoc_link_prompt_wanted(int *host, char *addr, size_t cap, int *port) {
    if (!InterlockedExchange(&g_prompt_want, 0)) return 0;
    *host = g_role == PSP_ADHOC_ROLE_HOST;
    snprintf(addr, cap, "%s", g_addr);
    *port = g_port;
    return 1;
}

void adhoc_link_prompt_answer(int ok, const char *addr, int port, const char *password) {
    if (ok) {
        snprintf(g_prompt_addr, sizeof g_prompt_addr, "%s", addr ? addr : "");
        g_prompt_port = port;
        if (g_role == PSP_ADHOC_ROLE_HOST) snprintf(g_room_pass, sizeof g_room_pass, "%s", password ? password : "");
    }
    InterlockedExchange(&g_prompt_answer, ok ? 1 : -1);
}

int adhoc_link_password_wanted(int *wrong) {
    if (!InterlockedExchange(&g_pw_want, 0)) return 0;
    *wrong = (int)g_pw_wrong;
    return 1;
}

/* The join gate (psp_adhoc_set_join_gate), on the game thread: an open
 * room, or the password taken: join; otherwise ask the player (once per
 * try) and hold the JOIN until the host's OK, or turn it down on cancel. */
/* The joiner's plugins, cut to the host's for the session it now joins. */
static void join_restrict(void) {
    if (InterlockedExchange(&g_pl_restricted, 1)) return;
    const int on = plugins_restrict(g_hp, g_nhp);
    const int n = plugins_list(NULL, 0);
    if (n) lg("joining: %d of this player's %d plugin(s) stay on (the ones the host also has)", on, n);
}

int adhoc_link_join_gate(const uint8_t host[6]) {
    (void)host;
    if (g_is_host) return 1;
    if (g_nhp && !g_pl_ok) {                  /* the host's plugins: shown first */
        if (InterlockedExchange(&g_pl_cancel, 0)) { InterlockedExchange(&g_pl_asking, 0); return -1; }
        if (!InterlockedExchange(&g_pl_asking, 1)) {
            lg("joining a room whose host runs plugins: showing the list");
            InterlockedExchange(&g_pl_want, 1);
        }
        return 0;
    }
    InterlockedExchange(&g_pl_asking, 0);
    if (!g_room_locked || g_pw_ok) { InterlockedExchange(&g_pw_asking, 0); join_restrict(); return 1; }
    if (InterlockedExchange(&g_pw_cancel, 0)) { InterlockedExchange(&g_pw_asking, 0); return -1; }
    if (!InterlockedExchange(&g_pw_asking, 1)) {
        lg("joining a room with a password: asking for it");
        InterlockedExchange(&g_pw_wrong, 0);
        InterlockedExchange(&g_pw_want, 1);
    }
    return 0;
}

int adhoc_link_plugins_wanted(char lines[][48], int max) {
    if (!InterlockedExchange(&g_pl_want, 0)) return 0;
    int n = 0;
    for (int i = 0; i < g_nhp && n < max; i++, n++) {
        snprintf(lines[n], 48, "%s %s", g_hp[i].name, g_hp[i].version);
        for (char *c = lines[n]; *c; c++) if (*c >= 'a' && *c <= 'z') *c = (char)(*c - 'a' + 'A');
    }
    return n;
}

void adhoc_link_plugins_answer(int ok) {
    if (ok) { lg("joining despite the host's plugins"); InterlockedExchange(&g_pl_ok, 1); }
    else { lg("the host's plugins were declined: not joining"); InterlockedExchange(&g_pl_cancel, 1); }
}

void adhoc_link_password_answer(int ok, const char *password) {
    if (!ok) { InterlockedExchange(&g_pw_cancel, 1); lg("the room password was not given: not joining"); return; }
    uint8_t p[PROOF];
    EnterCriticalSection(&g_lock);
    if (g_conn[0].s != INVALID_SOCKET && proof_of(g_join_nonce, password ? password : "", p) == 0)
        send_frame(g_conn[0].s, K_PROOF, p, PROOF, NULL, 0);
    LeaveCriticalSection(&g_lock);
}

static DWORD WINAPI ask_thread(LPVOID arg) {
    (void)arg;
    int host = 0, auto_typed = 0;             /* auto_typed: answered without the window */
    char typed[256] = "";
    int tport = g_port;
    const char *auto_pick = getenv("PSP2I_ADHOC");
    const int auto_ok = auto_pick && (!strcmp(auto_pick, "host") || !strncmp(auto_pick, "join:", 5));
    if ((g_role == PSP_ADHOC_ROLE_JOIN || g_role == PSP_ADHOC_ROLE_HOST) && g_use_prompt && !auto_ok) {
        InterlockedExchange(&g_prompt_answer, 0);
        InterlockedExchange(&g_prompt_want, 1);
        lg(g_role == PSP_ADHOC_ROLE_HOST ? "asking for the port (in the game window)"
                                         : "asking for the host's address and port (in the game window)");
        while (g_prompt_answer == 0) Sleep(20);
        g_dlg_result = g_prompt_answer == 1 ? 1 : -1;
        if (g_dlg_result == 1) {
            host = g_role == PSP_ADHOC_ROLE_HOST;
            if (!host) snprintf(typed, sizeof typed, "%s", g_prompt_addr);
            tport = g_prompt_port;
        }
        auto_typed = 1;
        goto answered;
    }
    static int registered;
    if (!registered) {
        WNDCLASSA wc;
        memset(&wc, 0, sizeof wc);
        wc.lpfnWndProc = dlg_proc;
        wc.hInstance = GetModuleHandleA(NULL);
        wc.lpszClassName = "psp2i_adhoc";
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        RegisterClassA(&wc);
        registered = 1;
    }
    const int W = 380, H = 274;
    RECT o = { 0, 0, 800, 600 };
    if (g_owner) GetWindowRect(g_owner, &o);
    g_dlg_result = 0;
    g_dlg = CreateWindowExA(WS_EX_TOPMOST | WS_EX_DLGMODALFRAME, "psp2i_adhoc", "Ad hoc play",
                            WS_POPUP | WS_CAPTION | WS_SYSMENU | (g_role == PSP_ADHOC_ROLE_HOST ? 0 : WS_VISIBLE),
                            (o.left + o.right - W) / 2, (o.top + o.bottom - H) / 2, W, H, g_owner, NULL,
                            GetModuleHandleA(NULL), NULL);
    HFONT f = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    char ips[512], info[600], port[16];
    my_addresses(ips, sizeof ips);
    snprintf(info, sizeof info, "This PC: %s", ips[0] ? ips : "(no address found)");
    snprintf(port, sizeof port, "%d", g_port);
    add(g_dlg, "STATIC", "Host a session, or join one by the host's address:", 0, 12, 10, 350, 18, ID_PROMPT, f);
    add(g_dlg, "BUTTON", "Host", BS_AUTORADIOBUTTON | WS_GROUP | WS_TABSTOP, 12, 34, 80, 20, ID_HOST, f);
    add(g_dlg, "BUTTON", "Join", BS_AUTORADIOBUTTON, 100, 34, 80, 20, ID_JOIN, f);
    add(g_dlg, "STATIC", "Host address:", 0, 12, 66, 90, 18, 0, f);
    HWND addr = add(g_dlg, "EDIT", g_addr, ES_AUTOHSCROLL | ES_NOHIDESEL | WS_TABSTOP | WS_GROUP, 104, 63, 250, 22, ID_ADDR, f);
    add(g_dlg, "STATIC", "Port:", 0, 12, 96, 90, 18, 0, f);
    add(g_dlg, "EDIT", port, ES_NUMBER | WS_TABSTOP, 104, 93, 70, 22, ID_PORT, f);
    add(g_dlg, "STATIC", info, SS_LEFT, 12, 124, 350, 34, 0, f);
    add(g_dlg, "BUTTON", "OK", BS_DEFPUSHBUTTON | WS_TABSTOP, 180, 166, 84, 26, ID_OK, f);
    add(g_dlg, "BUTTON", "Cancel", WS_TABSTOP, 272, 166, 84, 26, ID_CANCEL, f);
    add(g_dlg, "STATIC", "Controller: D-pad left/right move, up/down change, Square delete, "
        "L/R Host/Join, Circle OK, Cross cancel.", SS_LEFT, 12, 200, 350, 32, 0, f);
    g_pad_prev = (uint32_t)g_pad_now;          /* a button already held opens nothing */
    g_caret = (int)strlen(g_addr);
    SetTimer(g_dlg, 1, 50, NULL);
    CheckRadioButton(g_dlg, ID_HOST, ID_JOIN, g_addr[0] ? ID_JOIN : ID_HOST);
    EnableWindow(addr, g_addr[0] != 0);
    SetForegroundWindow(g_dlg);
    SetFocus(GetDlgItem(g_dlg, g_addr[0] ? ID_ADDR : ID_OK));

    /* The game said which (its matching mode): host asks nothing; join asks
     * only the host's address. */
    if (g_role == PSP_ADHOC_ROLE_JOIN) {
        SetDlgItemTextA(g_dlg, ID_PROMPT, "Join a session by the host's address:");
        ShowWindow(GetDlgItem(g_dlg, ID_HOST), SW_HIDE);
        ShowWindow(GetDlgItem(g_dlg, ID_JOIN), SW_HIDE);
        CheckRadioButton(g_dlg, ID_HOST, ID_JOIN, ID_JOIN);
        EnableWindow(addr, TRUE);
        SetFocus(addr);
    }
    if (g_role == PSP_ADHOC_ROLE_HOST) {
        host = 1;
        auto_typed = 1;
        lg("hosting (the game's choice)");
        g_dlg_result = 1;
        DestroyWindow(g_dlg);
    }
    /* PSP2I_ADHOC=host or join:<address>: answered without the player (tests). */
    if (g_dlg_result == 0 && auto_ok) {
        host = !strcmp(auto_pick, "host");
        if (!host) snprintf(typed, sizeof typed, "%s", auto_pick + 5);
        auto_typed = 1;
        lg("PSP2I_ADHOC=%s: %s without asking", auto_pick, host ? "hosting" : "joining");
        g_dlg_result = 1;
        DestroyWindow(g_dlg);
    }
    MSG m;
    while (g_dlg_result == 0 && GetMessageA(&m, NULL, 0, 0) > 0) {
        if (m.message == WM_KEYDOWN && m.wParam == VK_ESCAPE) { g_dlg_result = -1; DestroyWindow(g_dlg); break; }
        if (m.message == WM_KEYDOWN && m.wParam == VK_RETURN) { SendMessageA(g_dlg, WM_COMMAND, ID_OK, 0); continue; }
        if (g_dlg && IsDialogMessageA(g_dlg, &m)) continue;
        TranslateMessage(&m);
        DispatchMessageA(&m);
    }
answered:
    if (g_dlg_result == 1 && !host && !auto_typed) {          /* the window's answer */
        host = g_ans_host;
        snprintf(typed, sizeof typed, "%s", g_ans_addr);
        tport = g_ans_port;
    }
    if (g_dlg_result != 1) { lg("cancelled"); InterlockedExchange(&g_state, PSP_ADHOC_LINK_FAILED); return 0; }
    if (tport > 0 && tport < 65536) g_port = tport;
    EnterCriticalSection(&g_lock);
    int rc;
    if (host) rc = start_host();
    else {
        snprintf(g_addr, sizeof g_addr, "%s", typed);
        rc = g_addr[0] ? start_join(g_addr) : -1;
    }
    LeaveCriticalSection(&g_lock);
    if (g_save) g_save(g_addr, g_port);
    if (rc != 0) { InterlockedExchange(&g_state, PSP_ADHOC_LINK_FAILED); return 0; }
    start_thread();
    if (host) { InterlockedExchange(&g_state, PSP_ADHOC_LINK_UP); return 0; }
    for (int i = 0; i < 600 && g_state == PSP_ADHOC_LINK_ASKING; i++) Sleep(100);   /* the host's player list: up to 60 s (far-away players) */
    if (g_state == PSP_ADHOC_LINK_ASKING) {
        lg("the host did not answer");
        l_end();
        InterlockedExchange(&g_state, PSP_ADHOC_LINK_FAILED);
    }
    return 0;
}

/* ---- psp_adhoc_link ---------------------------------------------------------------------- */


static void l_begin(int role) {
    if (g_state == PSP_ADHOC_LINK_ASKING) return;
    l_end();
    g_role = role;
    g_room_pass[0] = '\0';                    /* set by the host's prompt answer */
    InterlockedExchange(&g_pw_want, 0);
    InterlockedExchange(&g_pw_wrong, 0);
    InterlockedExchange(&g_pw_cancel, 0);
    InterlockedExchange(&g_room_locked, 0);
    InterlockedExchange(&g_pw_ok, 0);
    InterlockedExchange(&g_pw_asking, 0);
    g_nhp = 0;
    InterlockedExchange(&g_pl_want, 0);
    InterlockedExchange(&g_pl_ok, 0);
    InterlockedExchange(&g_pl_cancel, 0);
    InterlockedExchange(&g_pl_asking, 0);
    InterlockedExchange(&g_state, PSP_ADHOC_LINK_ASKING);
    HANDLE t = CreateThread(NULL, 0, ask_thread, NULL, 0, NULL);
    if (t) CloseHandle(t);
    else InterlockedExchange(&g_state, PSP_ADHOC_LINK_FAILED);
}

static int l_state(void) { return (int)g_state; }

static void l_end(void) {
    if (g_thread) {
        g_stop = 1;
        WaitForSingleObject(g_thread, 2000);
        CloseHandle(g_thread);
        g_thread = NULL;
    }
    EnterCriticalSection(&g_lock);
    if (g_listen != INVALID_SOCKET) { closesocket(g_listen); g_listen = INVALID_SOCKET; }
    for (int i = 0; i <= MAX_CONN; i++)
        if (g_conn[i].s != INVALID_SOCKET) { closesocket(g_conn[i].s); g_conn[i].s = INVALID_SOCKET; free(g_conn[i].in); g_conn[i].in = NULL; }
    while (g_qhead) { msg *n = g_qhead->next; free(g_qhead); g_qhead = n; }
    g_qtail = NULL;
    g_npeers = 0;
    if (g_state != PSP_ADHOC_LINK_IDLE) lg("session ended");
    if (InterlockedExchange(&g_pl_restricted, 0)) plugins_restrict(NULL, -1);   /* all back on */
    InterlockedExchange(&g_state, PSP_ADHOC_LINK_IDLE);
    LeaveCriticalSection(&g_lock);
}

static void l_self(uint8_t mac[6], char nickname[128]) {
    memcpy(mac, g_mac, 6);
    snprintf(nickname, 128, "%s", g_nick);
}

static int l_peers(psp_adhoc_peer *out, int max) {
    EnterCriticalSection(&g_lock);
    const int n = g_npeers < max ? g_npeers : max;
    memcpy(out, g_peers, sizeof *out * (size_t)n);
    LeaveCriticalSection(&g_lock);
    return n;
}

static int l_send(const uint8_t to[6], const uint8_t *data, uint32_t len) {
    if (g_state != PSP_ADHOC_LINK_UP) return -1;
    uint8_t hdr[12];
    memcpy(hdr, g_mac, 6);
    memcpy(hdr + 6, to, 6);
    const int all = !memcmp(to, BCAST, 6);
    int rc = -1;
    EnterCriticalSection(&g_lock);
    if (g_is_host) {
        for (int i = 0; i < MAX_CONN; i++) {
            conn *c = &g_conn[i];
            if (c->s == INVALID_SOCKET || !c->known || (!all && memcmp(to, c->mac, 6))) continue;
            if (send_frame(c->s, K_MSG, hdr, 12, data, len) == 0) rc = 0;
        }
        if (all) rc = 0;
    } else if (g_conn[0].s != INVALID_SOCKET) {
        rc = send_frame(g_conn[0].s, K_MSG, hdr, 12, data, len);
    }
    LeaveCriticalSection(&g_lock);
    return rc;
}

static int l_recv(uint8_t from[6], uint8_t *buf, uint32_t cap) {
    EnterCriticalSection(&g_lock);
    msg *m = g_qhead;
    if (!m) { LeaveCriticalSection(&g_lock); return 0; }
    g_qhead = m->next;
    if (!g_qhead) g_qtail = NULL;
    LeaveCriticalSection(&g_lock);
    int n = -1;
    if (m->len <= cap) { memcpy(from, m->from, 6); memcpy(buf, m->data, m->len); n = (int)m->len; }
    free(m);
    return n;
}

static const psp_adhoc_link LINK = { l_begin, l_state, l_end, l_self, l_peers, l_send, l_recv };

const psp_adhoc_link *adhoc_link_init(HWND owner, const char *addr, int port, const char *nick,
                                      void (*save)(const char *addr, int port), void (*log)(const char *fmt, ...)) {
    static int ready;
    if (!ready) {
        WSADATA w;
        if (WSAStartup(MAKEWORD(2, 2), &w) != 0) return NULL;
        InitializeCriticalSection(&g_lock);
        for (int i = 0; i <= MAX_CONN; i++) g_conn[i].s = INVALID_SOCKET;
        uint8_t r[2] = { 0, 0 };
        BCryptGenRandom(NULL, r, 2, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
        const uint8_t mac[6] = { 0x02, 0x50, 0x32, 0x69, r[0], r[1] };
        memcpy(g_mac, mac, 6);
        ready = 1;
    }
    g_owner = owner;
    if (addr) snprintf(g_addr, sizeof g_addr, "%s", addr);
    if (port > 0 && port < 65536) g_port = port;
    if (nick && nick[0]) snprintf(g_nick, sizeof g_nick, "%s", nick);
    g_save = save;
    g_log = log;
    return &LINK;
}
