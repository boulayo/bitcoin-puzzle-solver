/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* SPDX-FileCopyrightText: 2026 Leonardo Boulay */
/* home.c - a home, pzpeer run (see home.h). One thread feeds the table from dp.bin; the node answers the others; every useful coincidence
 * gets a thread of its own that runs the session. The channel of a pair comes from dht_channel (docs/NETWORK.md 7.7): dialled by party 0
 * (the smaller identity) when it finds the partner or by a side that does not listen, the partner's own connection, or a relay.
 *
 * A hello can start a session before this home has the alert of its pair, and anyone can copy the x of a published record into one of
 * its own: such a session costs little until the partner proved its distance (session.c starts pzsign only after that), at
 * most HELLO_SESSIONS of them run at a time, one per partner, and a slot whose partner proved nothing is given back: they never take the
 * slots of the pairs the table alerted. */
#include "home.h"
#include "linear.h"
#include "btc.h"
#include "chain_rpc.h"
#include "dbg.h"
#include "bt.h"
#include "chain_spv.h"
#include "dht.h"
#include "dpfeed.h"
#include "keys.h"
#include "session.h"
#include "sweep.h"
#include "sys.h"
#include "netfile.h"
#include "json.h"
#include <pzcore/hash.h>
#include <pzcore/seal.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define MAX_SESSIONS 64
#define HELLO_SESSIONS 16          /* sessions started by a hello alone, without an alert of the table (the others always have room) */
#define FAILS_MAX 10               /* failed signings of this home on a network in 30 days, with any partner (docs/NETWORK.md 7.5) */
#define FAILS_POINT_MAX 3          /* failed signings on one point of this home, in total */
#define FAILS_EVER_MAX 64          /* failed signings of this home on a network, in total: then only a new home seed signs again */
#define PAYOUTS_MAX 5              /* payouts of one point of this home that reached the signing of their first transaction and did not pay,
                                    * in 30 days */
#define PAYOUTS_EVER_MAX 10        /* such payouts of this home on a network in 30 days: a prize is paid once, and each later point of a walk
                                    * that met another's would give that partner 5 more tries */
#define RETRY_S 600                /* a kept pair whose session did not pay starts again after this many seconds */
#define RETRIES 144                /* the tries of such a pair: about a day (the signings that fail are counted, session.h) */
#define FEERATE_MIN 20000          /* the lowest fee rate of a payout, in satoshis per 1000 virtual bytes: 20 sat/vB */
#define FEERATE_MAX 1000000        /* the highest: 1000 sat/vB */
#define STATUS_S 600               /* the status line of the network, every 10 minutes */
#define PRIZE_S 3600               /* the puzzle address is looked at this often, for a prize that others took */
#define C_MEAN 1.18                /* the mean cost of the walk of net-06 in units of sqrt(W): KANG_C_NET of pzsolve (src/kangaroo.h) */
#define DP_CHANGES 64              /* changes of the zero bits of its points a home remembers (dpbits.txt) */

/* The points of this home: 4 bytes of x and the number of its record in dp.bin, 8 bytes a slot, grown at 70% load: 11 to 23 bytes a
 * point. The distance is read back from the file when it is needed, and the point checked there: x is random, so 4 bytes of it seldom
 * match another point. */
#define OWN_EMPTY UINT32_MAX       /* a free slot: dp.bin has fewer records */
typedef struct {
    uint32_t key, num;
} own_slot;
typedef struct {
    own_slot *s;
    size_t cap, n;
} own_index;

typedef struct session_slot {
    bool used, running, have_conn;
    bool alerted;                   /* the table alerted the pair, or its partner proved its distance in a session: the slot is kept */
    bool proved;                    /* its partner proved its distance, so it holds the other piece of the key: kept in HOME/pairs */
    bool waiting;                   /* its session has no channel yet: a hello of the partner is accepted */
    int64_t retry_at;               /* when its session starts, or starts again (0: never), the seconds of sys_now_s */
    int tries;
    int held;                       /* the sessions in a row after which the partner may hold the first transaction signed (paid.watching):
                                     * each makes the next wait twice as long */
    session_paid paid;              /* its payout, once its prize moved or its second transaction was signed */
    uint8_t eid[32];                /* the id of the pair (pieces_eid) */
    record mine, theirs;
    net_conn *conn;                 /* an incoming channel handed by on_session */
    uint8_t first[SESSION_HELLO_MAX];  /* the hello that came with it; a longer first message is no hello */
    size_t first_len;
} session_slot;

typedef struct {
    const home_cfg *cfg;
    const secp256k1_context *ctx;
    netfile nf;
    record_net net;
    uint8_t base[32], seed[32], pay_spk[BTC_SPK_MAX];
    size_t pay_len;
    btc_chain chain;
    const char *dir;                /* the folder of the home */
    chain_spv spv;                  /* the chain without a bitcoind (no --rpc); its headers are shared by the sessions */
    node_identity id;
    dht *d;
    char dpbin[1200], logpath[1200];
    FILE *dpbin_file;               /* dp.bin, open to read distances back */
    own_index own;
    sys_proc pzsolve;
    int solve_in;                   /* its input, a pipe pzpeer never writes: closed, or with pzpeer gone, pzsolve saves and ends */
    pthread_mutex_t mu;             /* own, dpbin_file, the sessions */
    pthread_cond_t cv;
    session_slot s[MAX_SESSIONS];
    int ended;                      /* sessions that ended, and how: for exit_when_done */
    bool paid;
    session_limit limit;            /* the failed signings, counted in the home folder */
    payout_coin prize_coins[SESSION_PRIZE_MAX];    /* the prize coins: the prize= lines of the network file */
    int nprize_coins;
    char limitpath[1200], pairspath[1200], signlog[1200];
    bool prize_paid;                /* a session of this home paid the prize: pzsolve has nothing more to search */
    bool prize_gone;                /* nothing is at the puzzle address for a pair to pay: the prize was taken by others, this home sent
                                     * it alone, or the puzzle is a solved one */
    bool told_late;                 /* said once that coincidences after the prize start no session */
    bool told_merge;                /* said once that walkers of the same kind met */
    bool told_room;                 /* said once that the custodians cannot keep every point */
    struct { int64_t t; uint64_t held; double weight, own; } samples[7];   /* the status lines of the last hour: when, records held, the
                                                                             * jumps they and the points of this home stand for */
    int nsamples;
    double nodes[6];                /* the last estimates of the nodes that listen (dht_nodes_estimate) */
    int nnodes;
    unsigned dp;                    /* the zero bits of the points of pzsolve now: the network's or more (choose_dp) */
    struct { uint64_t from; unsigned dp; } dp_changes[DP_CHANGES];   /* the zero bits of the records of dp.bin from each index on */
    int ndp_changes;
    char dpbits_path[1200];         /* dpbits.txt, which keeps them */
} home;

bool home_lock_dir(const char *dir)
{
    if (!sys_mkdir(dir) || !sys_dir_is_private(dir))
        return home_err("%s must be a folder that belongs to you and is closed to other users (on Linux and macOS: chmod 700)", dir);
    const int got = sys_lock_dir(dir);
    if (got < 0) home_err("%s: cannot create the lock file", dir);
    else if (!got) home_err("%s is in use by a running pzpeer. For another folder: --dir DIR (run, node, sweep)", dir);
    return got > 0;
}

dht_config home_node_config(const home_cfg *cfg, const netfile *nf, const record_net *net, const node_identity *id, const char *dir)
{
    static char entries[16][NETFILE_LINE_MAX];                 /* static, as the list: one node per process, which keeps it while it runs */
    static const char *boot[16 + 32];
    int nb = 0;
    while (nb < 16 && netfile_opt(nf, "entry", nb, entries[nb], sizeof entries[nb])) boot[nb] = entries[nb], nb++;
    for (int i = 0; i < cfg->npeers && nb < 16 + 32; i++) boot[nb++] = cfg->peers[i];
    const bool main_chain = !strcmp(nf->chain, "main");
    dht_config dc = {.ctx = keys_ctx(), .net = net, .self = id, .id_bits = cfg->id_bits, .listen_host = cfg->listen_host,
                     .listen_port = cfg->listen_port, .dir = dir, .bootstrap = boot, .nbootstrap = nb, .verbose = cfg->verbose,
                     .portmap = cfg->portmap, .say = home_say, .allow_private = !main_chain || cfg->allow_private,
                     .store_max = (uint64_t)cfg->store_gb * 1000000000ull / STORE_ENTRY};
    dc.bt_routers = bt_routers(main_chain, cfg->no_bt, cfg->bt_routers, cfg->nbt_routers, &dc.nbt_routers);
    return dc;
}

static volatile sig_atomic_t g_stop;                            /* 1: stop; 2 (a second signal): do not wait for the sessions */
static void on_signal(int sig) { (void)sig, g_stop = g_stop < 2 ? g_stop + 1 : 2; }

void home_wrap(FILE *f, int hang, const char *text)
{
    static pthread_mutex_t whole = PTHREAD_MUTEX_INITIALIZER;   /* a message of one thread is not cut by another's */
    int col = 0;                                                /* the columns written on the line */
    pthread_mutex_lock(&whole);
    while (*text) {
        if (*text == '\n') {
            fputc('\n', f), col = 0, text++;
            continue;
        }
        const int sp = (int)strspn(text, " "), w = (int)strcspn(text + sp, " \n");   /* a word, and the spaces before it */
        if (!w) break;                                          /* spaces at the end */
        if (col && col + sp + w > HOME_COLS) col = fprintf(f, "\n%*s%.*s", hang, "", w, text + sp) - 1;
        else col += fprintf(f, "%*s%.*s", sp, "", w, text + sp);
        text += sp + w;
    }
    if (col) fputc('\n', f);
    fflush(f);
    pthread_mutex_unlock(&whole);
}

/* a line for the terminal, with the time; secret: not into the debug log */
static void vsay(bool secret, const char *fmt, va_list ap)
{
    char line[700];
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    const int n = snprintf(line, sizeof line, "[%02d:%02d:%02d] ", tm.tm_hour, tm.tm_min, tm.tm_sec);
    vsnprintf(line + n, sizeof line - (size_t)n, fmt, ap);
    if (!secret) dbg("home %s", line + n);
    home_wrap(stdout, n, line);
    pz_secure_zero(line, sizeof line);
}

void home_say(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsay(false, fmt, ap);
    va_end(ap);
}

void home_say_secret(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsay(true, fmt, ap);
    va_end(ap);
}

bool home_err(const char *fmt, ...)
{
    char line[1400];                                            /* room for a path */
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    home_wrap(stderr, 4, line);
    return false;
}

/* ---- files of the home ---- */

bool home_seed(const char *dir, uint8_t seed[32], char *err, size_t errlen)
{
    char path[1100];
    snprintf(path, sizeof path, "%s/home.seed", dir);
    const int got = keys_seed_file(path, seed, err, errlen);
    if (got == 2)
        home_say("new home seed written to %s. Keep a copy: it is the identity of this home, and without it this home loses all it has"
                 " published", path);
    return got > 0;
}

/* ---- the points of this home ---- */

static uint32_t key4(const uint8_t x[32]) { return (uint32_t)x[0] << 24 | (uint32_t)x[1] << 16 | (uint32_t)x[2] << 8 | x[3]; }

static void own_put(own_index *o, own_slot s)
{
    size_t j = s.key & (o->cap - 1);
    while (o->s[j].num != OWN_EMPTY) j = (j + 1) & (o->cap - 1);
    o->s[j] = s, o->n++;
}

/* false when the index cannot grow: no memory, or a record number of 32 bits */
static bool own_add(own_index *o, const uint8_t x[32], uint64_t num)
{
    if (num >= OWN_EMPTY) return false;
    if (10 * (o->n + 1) > 7 * o->cap) {
        own_index g = {.cap = o->cap ? 2 * o->cap : 1u << 16};
        if (!(g.s = malloc(g.cap * sizeof *g.s))) return false;
        memset(g.s, 0xff, g.cap * sizeof *g.s);
        for (size_t j = 0; j < o->cap; j++)
            if (o->s[j].num != OWN_EMPTY) own_put(&g, o->s[j]);
        free(o->s);
        *o = g;
    }
    own_put(o, (own_slot){key4(x), (uint32_t)num});
    return true;
}

/* the distance of a point of this home, read back from dp.bin (mu held): a record of the same key is recomputed when x has its tag */
static bool own_lookup(home *h, const uint8_t x[32], int t, uint8_t d[32])
{
    if (!h->own.cap || !h->dpbin_file) return false;
    const uint32_t k = key4(x);
    for (size_t j = k & (h->own.cap - 1); h->own.s[j].num != OWN_EMPTY; j = (j + 1) & (h->own.cap - 1)) {
        const own_slot s = h->own.s[j];
        uint8_t rec[DPBIN_REC];
        own_point p;
        const bool ok = s.key == k && fseeko(h->dpbin_file, (off_t)(DPBIN_HDR + (uint64_t)s.num * DPBIN_REC), SEEK_SET) == 0 &&
                        fread(rec, 1, sizeof rec, h->dpbin_file) == sizeof rec && dpfeed_tag(rec, x, t) &&
                        dpfeed_point(h->ctx, &h->net, rec, &p) && !memcmp(p.x, x, 32) && p.t == t;
        if (ok) memcpy(d, p.d, 32);
        pz_secure_zero(&p, sizeof p), pz_secure_zero(rec, sizeof rec);
        if (ok) return true;
    }
    return false;
}

static bool own_distance(void *user, const uint8_t x[32], int t, uint8_t d[32])
{
    home *h = user;
    pthread_mutex_lock(&h->mu);
    const bool ok = own_lookup(h, x, t, d);
    pthread_mutex_unlock(&h->mu);
    return ok;
}

/* the i-th point this home published before its start: the feed takes it from own.bin and does not recompute it */
static bool own_known(void *user, uint64_t i, record *r) { return dht_own_record(((home *)user)->d, i, r); }

/* ---- the pairs and their payouts ---- */

/* A line of HOME/pairs: a pair whose partner proved its piece of the key, "<eid> <first txid> <height paid, 0 before the block> <second
 * transaction, or -> <record mine> <record theirs> <coin watched (txid and vout, 72 hex), or ->" (hex; the txid all zeros before a
 * payout; the last field is absent in the lines of 1.24.0 and before). pzpeer piece publishes from it, and a restart settles a payout
 * from it, or looks at the coin watched (session.h). */
typedef struct {
    uint8_t eid[32];
    record mine, theirs;
    session_paid paid;
} kept_pair;

#define PAIR_LINE_MAX (64 + 64 + 20 + 2 * PAID_TX_MAX + 4 * RECORD_LEN + 72 + 10)

/* the next pair of the file that is one of the network (a line that is not one is skipped); false at its end */
static bool pair_read(FILE *f, const record_net *net, kept_pair *k)
{
    char line[PAIR_LINE_MAX], a[80], b[80], r0[2 * RECORD_LEN + 8], r1[2 * RECORD_LEN + 8], sec[2 * PAID_TX_MAX + 8], w[80] = "-";
    unsigned long long at;
    _Static_assert(2 * PAID_TX_MAX + 8 == 1208 && 2 * RECORD_LEN + 8 == 140, "the widths of sscanf");
    while (fgets(line, sizeof line, f)) {
        uint8_t m[RECORD_LEN], t[RECORD_LEN], eid[32];
        record pair[2];
        const int n = sscanf(line, "%79s %79s %llu %1207s %139s %139s %79s", a, b, &at, sec, r0, r1, w);
        if (n != 6 && n != 7) continue;
        if (n == 6) strcpy(w, "-");
        const size_t sl = strcmp(sec, "-") ? strlen(sec) : 0, wl = strcmp(w, "-") ? strlen(w) : 0;
        if (strlen(a) != 64 || strlen(b) != 64 || strlen(r0) != 2 * RECORD_LEN || strlen(r1) != 2 * RECORD_LEN || sl % 2 ||
            sl > 2 * PAID_TX_MAX || (wl && wl != 72) || !pz_unhex(sec, sl, k->paid.second) || !pz_unhex(a, 64, eid) ||
            !pz_unhex(b, 64, k->paid.first) || (wl && !pz_unhex(w, 72, k->paid.watch)) || !pz_unhex(r0, 2 * RECORD_LEN, m) ||
            !pz_unhex(r1, 2 * RECORD_LEN, t) || !record_decode(m, &k->mine) || !record_decode(t, &k->theirs) ||
            !pieces_order(&k->mine, &k->theirs, pair))
            continue;
        pieces_eid(net, pair, k->eid);
        if (memcmp(k->eid, eid, 32)) continue;                  /* of another network */
        k->paid.paid_at = at, k->paid.second_len = sl / 2, k->paid.watching = wl != 0;
        return true;
    }
    return false;
}

/* The pair of s into HOME/pairs, in the place of the line it had: when its partner proved its piece, and at each step of its payout. The
 * file is written whole or not at all (mu held) */
static void pair_save(home *h, const session_slot *s)
{
    char line[PAIR_LINE_MAX], eid[65], first[65], r0[2 * RECORD_LEN + 1], r1[2 * RECORD_LEN + 1], sec[2 * PAID_TX_MAX + 1] = "-", w[73] = "-";
    uint8_t m[RECORD_LEN], t[RECORD_LEN];
    record_encode(&s->mine, m), record_encode(&s->theirs, t);
    pz_hex_encode(s->eid, 32, eid), pz_hex_encode(s->paid.first, 32, first), pz_hex_encode(m, RECORD_LEN, r0), pz_hex_encode(t, RECORD_LEN, r1);
    if (s->paid.second_len) pz_hex_encode(s->paid.second, s->paid.second_len, sec);
    if (s->paid.watching) pz_hex_encode(s->paid.watch, 36, w);
    FILE *old = sys_fopen(h->pairspath, "r"), *f = sys_new_file(h->pairspath, true);
    bool ok = f != NULL;
    while (ok && old && fgets(line, sizeof line, old))          /* the other pairs */
        if (strncmp(line, eid, 64)) ok = fputs(line, f) >= 0;
    if (old) fclose(old);
    ok = ok && fprintf(f, "%s %s %llu %s %s %s %s\n", eid, first, (unsigned long long)s->paid.paid_at, sec, r0, r1, w) > 0;
    if (!sys_new_file_done(f, h->pairspath, ok)) home_say("cannot write %s: after a restart this home will not know this pair", h->pairspath);
}

/* The pairs of HOME/pairs that have a payout, or a coin watched, back in their slots: each has a session soon, which settles its payout
 * and pays out what came to the address since, or looks at the coin. The others start again with the alerts of the table. */
static void pairs_load(home *h)
{
    FILE *f = sys_fopen(h->pairspath, "r");
    kept_pair k;
    for (int n = 0; f && n < MAX_SESSIONS && pair_read(f, &h->net, &k);) {
        if ((!k.paid.paid_at && !k.paid.second_len && !k.paid.watching) || memcmp(k.mine.owner, h->id.xonly, 32)) continue;   /* no payout; another home */
        session_slot *s = &h->s[n++];
        memcpy(s->eid, k.eid, 32), s->mine = k.mine, s->theirs = k.theirs, s->paid = k.paid;
        s->used = s->alerted = s->proved = true;
        s->retry_at = sys_now_s() + 60;                            /* once dp.bin is read back: the distance of this home's point comes from it */
        h->prize_paid |= k.paid.paid_at != 0;                   /* a second transaction not in a block yet is settled first */
    }
    if (f) fclose(f);
}

/* The chain of a home for one task: its bitcoind through its own client (rpc, which the caller wipes with btc_rpc_done), or the light
 * chain spv, which its tasks share. False, with the reason in why, when --rpc cannot be used. */
static bool chain_of(const home_cfg *cfg, btc_chain chain, chain_spv *spv, btc_rpc *rpc, chain_rpc *crpc, session_chain *ch, char *why,
                     size_t cap)
{
    *rpc = (btc_rpc){0};
    *crpc = (chain_rpc){.rpc = rpc, .chain = chain};
    if (cfg->rpc && !btc_rpc_init_arg(rpc, cfg->rpc, cfg->rpc_cookie)) return snprintf(why, cap, "--rpc: %s", rpc->err.msg), false;
    *ch = cfg->rpc ? chain_rpc_iface(crpc) : chain_spv_iface(spv);
    return true;
}

static bool home_chain(home *h, btc_rpc *rpc, chain_rpc *crpc, session_chain *ch, char *why, size_t cap)
{
    return chain_of(h->cfg, h->chain, &h->spv, rpc, crpc, ch, why, cap);
}

/* The second transactions this home keeps that are in no block yet, sent to the chain again while their pair has no session (the main
 * loop calls it every ten minutes): a session sends them at every block, but needs the partner, which may be held by an earlier one (this
 * home was stopped and started again while the partner waits its blocks). */
static void resend_seconds(home *h)
{
    static uint8_t raw[MAX_SESSIONS][PAID_TX_MAX];             /* the main loop only */
    size_t len[MAX_SESSIONS];
    int n = 0;
    pthread_mutex_lock(&h->mu);
    for (int i = 0; i < MAX_SESSIONS; i++) {
        const session_slot *s = &h->s[i];
        if (!s->used || s->running || !s->paid.second_len || s->paid.paid_at) continue;
        memcpy(raw[n], s->paid.second, s->paid.second_len), len[n++] = s->paid.second_len;
    }
    pthread_mutex_unlock(&h->mu);
    btc_rpc rpc;
    chain_rpc crpc;
    session_chain ch;
    char why[300];
    if (!n || !home_chain(h, &rpc, &crpc, &ch, why, sizeof why)) return;
    for (int i = 0; i < n; i++) (void)ch.broadcast(ch.ctx, raw[i], len[i]);
    btc_rpc_done(&rpc);
}

/* Whether a prize coin left the puzzle address for good, by servers that may hide a coin: it is spent in a block, and so is what its
 * spender paid back to the address, 8 times over at most (the first transaction of a pair gives the prize back, and a cancel leaves it
 * there). False when it is there, or when the servers prove neither. */
static bool coin_taken(const session_chain *ch, const uint8_t spk[BTC_P2PKH_LEN], const payout_coin *prize_coin)
{
    static uint8_t raw[BTC_TX_MAX_SIZE];                       /* the main loop only */
    uint8_t id[32];
    uint32_t vout = prize_coin->vout;
    memcpy(id, prize_coin->txid, 32);
    for (int k = 0; k < 8; k++) {
        payout_coin c;
        btc_tx by;
        size_t n;
        int back = 0;
        if (ch->coin(ch->ctx, id, vout, spk, &c) || ch->spender(ch->ctx, id, vout, raw, sizeof raw, &n) != 1 || !btc_tx_parse(&by, raw, n))
            return false;
        for (uint32_t i = 0; i < by.n_out; i++)
            if (by.out[i].script_len == BTC_P2PKH_LEN && !memcmp(by.out[i].script, spk, BTC_P2PKH_LEN)) vout = i, back++;
        if (!back) return true;
        if (back > 1 || !btc_tx_txid(&by, id)) return false;
    }
    return false;
}

/* A bitcoind lists every coin of the address; servers may hide one, so through them each prize coin must be taken for good (coin_taken).
 * The address is scanned only then (a bitcoind takes minutes for it), for what a first transaction gave back or came since. */
bool home_prize_gone(const home_cfg *cfg, btc_chain chain, chain_spv *spv, const uint8_t spk[BTC_P2PKH_LEN], const payout_coin *prize, int n)
{
    payout_coin coins[SESSION_COINS_MAX];
    btc_rpc rpc;
    chain_rpc crpc;
    session_chain ch;
    char why[300];
    if (!chain_of(cfg, chain, spv, &rpc, &crpc, &ch, why, sizeof why)) return false;
    bool gone = ch.ready(ch.ctx, why, sizeof why) == 1;
    for (int i = 0; gone && i < n; i++)
        gone = ch.light ? coin_taken(&ch, spk, &prize[i]) : ch.confirmations(ch.ctx, prize[i].txid, prize[i].vout) == -1;
    if (gone) {
        const int k = ch.scan(ch.ctx, spk, coins, SESSION_COINS_MAX);
        gone = k >= 0 && !payout_largest(coins, (size_t)k, 1, 3 * btc_fee(BTC_P2PKH_IN_SIZE, FEERATE_MIN));
    }
    btc_rpc_done(&rpc);
    return gone;
}

/* The prize, asked of the chain at the start of a home and then every hour (the main loop). A network without prize coins, and a solved
 * puzzle, have no prize to watch. */
static void prize_watch(home *h)
{
    uint8_t h160[20], spk[BTC_P2PKH_LEN];
    if (h->nf.solved || !h->nprize_coins) return;
    pz_hash160(h->nf.pubkey33, 33, h160);
    btc_script_p2pkh(h160, spk);
    const bool gone = home_prize_gone(h->cfg, h->chain, &h->spv, spk, h->prize_coins, h->nprize_coins);
    pthread_mutex_lock(&h->mu);
    h->prize_gone |= gone;
    pthread_mutex_unlock(&h->mu);
}

/* pzsolve found the key on its own (its FOUND.txt names it, unless the campaign encrypts it): the coins of the puzzle to the payout
 * address, less the share of the author (payout.h). The public key of the puzzle is known, so the transaction shows nothing new: it goes
 * to the public mempool. The key is shown on the terminal once the coins are sent, or at the last try. A solved puzzle has no prize: when
 * its address holds no coin worth a payout there is nothing to send, and that is the end of it. False when the caller is to try again:
 * a later try sends the transaction of the first that made one, the same bytes (the main loop only). One built again, at the fee rate
 * of its minute, would conflict with a first that did reach the network, and be refused to the end. */
static bool solo_payout(home *h, const char *found, bool last)
{
    static sweep_info si;
    char line[256], hex[65] = "", why[300] = "FOUND.txt does not have the key of the puzzle in the clear (encrypted?)", va[32], vb[32];
    uint8_t sec[32], k33[33];
    bool have = false, done = false;
    FILE *f = sys_fopen(found, "rb");
    while (f && !have && fgets(line, sizeof line, f)) {
        const size_t n = strncmp(line, "private key hex: 0x", 19) ? 0 : strspn(line + 19, "0123456789abcdefABCDEF");
        if (n >= 1 && n <= 64) memset(hex, '0', 64 - n), memcpy(hex + 64 - n, line + 19, n), have = pz_unhex(hex, 64, sec);
    }
    if (f) fclose(f);
    pz_secure_zero(line, sizeof line), pz_secure_zero(hex, sizeof hex);
    secp256k1_pubkey P;
    size_t kl = 33;
    if (have && !(secp256k1_ec_pubkey_create(h->ctx, &P, sec) && secp256k1_ec_pubkey_serialize(h->ctx, k33, &kl, &P, SECP256K1_EC_COMPRESSED) &&
                  !memcmp(k33, h->nf.pubkey33, 33)))
        have = false, snprintf(why, sizeof why, "the key in FOUND.txt is not the key of the puzzle");
    btc_rpc rpc = {0};
    chain_rpc crpc;
    session_chain ch;
    if (have && home_chain(h, &rpc, &crpc, &ch, why, sizeof why) && ch.ready(ch.ctx, why, sizeof why) == 1) {
        payout_terms t = {0};
        uint8_t txid[32];
        char id[65];
        const char *no;
        const bool terms = payout_author(PAYOUT_TERMS, &t);
        if (!si.raw && (no = terms ? sweep_tx(&ch, sec, h->prize_coins, h->nprize_coins, h->pay_spk, h->pay_len, &t, &si) : "no terms")) {
            if (h->nf.solved && si.nothing) done = true, home_say("the puzzle address holds no coin worth a payout: nothing is sent");
            else snprintf(why, sizeof why, "%s", no);
        }
        /* refused, but there: an earlier try reached the network */
        else if (!btc_txid(si.raw, si.len, txid) || (!ch.broadcast(ch.ctx, si.raw, si.len) && ch.confirmations(ch.ctx, txid, 0) < 0))
            snprintf(why, sizeof why, "the chain did not accept the transaction");
        else {
            btc_hash_to_hex(txid, id);
            home_say("puzzle coins sent: %s BTC to the payout address of this home, %s BTC (%u%%) to the author of pzpeer. Transaction: %s",
                btc_amount(si.total - si.fee - si.cut, va), btc_amount(si.cut, vb), t.author_pct, id);
            if (si.taken == SWEEP_MAX_IN && si.listed > si.taken)
                home_say("the puzzle address has more coins than one standard transaction can spend: the smallest stay there");
            else if (si.listed > si.taken)
                home_say("coins worth less than the fee to spend them stay at the puzzle address: %d", si.listed - si.taken);
            done = true;
        }
    }
    btc_rpc_done(&rpc);
    if (have && (done || last)) {
        pz_hex_encode(sec, 32, hex);
        const char *digits = hex + strspn(hex, "0");             /* as pzsolve shows it: no leading zeros */
        home_say_secret("THE KEY OF THE PUZZLE: 0x%s (also in %s)", *digits ? digits : "0", found);
        pz_secure_zero(hex, sizeof hex);
    }
    pz_secure_zero(sec, sizeof sec);
    if (!done) home_say("puzzle coins not sent: %s. %s", why, last ? "No more tries: move them yourself with the key" : "Next try in a minute");
    pthread_mutex_lock(&h->mu);
    h->prize_gone |= done;                                      /* no pair is signed for it any more */
    pthread_mutex_unlock(&h->mu);
    return done;
}

/* ---- pzsolve ---- */

/* pzsolve saves its state and ends (the end of its input is its Ctrl-C), or is interrupted after PZSOLVE_STOP_MS (sys_proc_stop) */
static void stop_pzsolve(home *h)
{
    (void)sys_proc_stop(h->pzsolve, &h->solve_in, PZSOLVE_STOP_MS);
    h->pzsolve = 0;
}

static bool start_pzsolve(home *h, char *err, size_t errlen)
{
    char key[1100], camp[1100];
    snprintf(key, sizeof key, "%s/start.key", h->dir);
    snprintf(camp, sizeof camp, "%s/campaigns", h->dir);
    uint8_t sk[32];
    keys_start_key(h->seed, h->nf.fp, sk);
    const bool wrote = keys_file_write(key, sk);
    pz_secure_zero(sk, sizeof sk);
    if (!wrote) return snprintf(err, errlen, "cannot write %.300s", key), false;
    /* pzsolve knows nothing of the network: the walk of the network file as plain options of a shared walk */
    char range[2 * PZ_U256_HEX_BUF + 2], a[PZ_U256_HEX_BUF], b[PZ_U256_HEX_BUF], pub[67], js[65], dp[8], name[40];
    snprintf(range, sizeof range, "%s:%s", pz_u256_to_hex(&h->nf.start, a), pz_u256_to_hex(&h->nf.end, b));
    pz_hex_encode(h->nf.pubkey33, 33, pub), pz_hex_encode(h->nf.jumpseed, 32, js);
    snprintf(dp, sizeof dp, "%u", h->dp);
    snprintf(name, sizeof name, "net-%s", h->nf.net);
    const char *argv[64] = {h->cfg->pzsolve, "hunt", "-r", range, "-k", pub, "--dp-bits", dp, "--jump-seed", js, "--start-key", key,
                            "-c", name, "-d", camp, "--ui", "log", "--stop-with-input"};
    int n = 19;
    for (int i = 0; i < h->cfg->npzsolve_args && n < 62; i++) argv[n++] = h->cfg->pzsolve_args[i];
    argv[n] = NULL;
    snprintf(h->logpath, sizeof h->logpath, "%s/pzsolve.out", h->dir);
    if (!(h->pzsolve = sys_spawn(argv, h->logpath, &h->solve_in, NULL))) return snprintf(err, errlen, "cannot start %s", h->cfg->pzsolve), false;
    home_say("pzsolve started; its output is in %s", h->logpath);
    return true;
}

/* ---- the zero bits ---- */

/* The zero bits of the points of this home (docs/NETWORK.md 6), from N, the nodes of the network, and K, the walkers of this home's
 * pzsolve. The search takes about E = 2 sqrt(W) jumps.
 * - The delay: once two walks meet, the walker that came second must still reach a distinguished point, 2^dp of its own jumps, while the
 *   network's walkers, about N K of them, walk too: the search costs about N K 2^dp jumps more, a thirty-second of E when
 *   2^dp = E / (32 N K).
 * - The room: E / 2^dp records, each kept by DHT_KSTORE nodes; N nodes that keep S records each (the default store) are half full at the
 *   end when 2^dp = 10 E / (N S).
 * The fewer of the two (a full custodian still tells the coincidences of what it is given; a delay is lost work), at least the network's, at most RECORD_DP_MORE
 * more. *room: the zero bits the room alone would want. */
static unsigned choose_dp(const home *h, double nodes, double walkers, unsigned *room)
{
    const long double W = pz_u256_to_ld(&h->nf.end) - pz_u256_to_ld(&h->nf.start) + 1, E = 2 * sqrtl(W), n = nodes > 1 ? nodes : 1;
    const long double r = ceill(log2l(10 * E / (n * DHT_STORE_DEFAULT))), d = floorl(log2l(E / (32 * n * (walkers > 1 ? walkers : 1))));
    const unsigned lo = h->nf.dpbits, hi = lo + RECORD_DP_MORE < 60 ? lo + RECORD_DP_MORE : 60;
    const long double want = r < d ? r : d;
    *room = r <= lo ? lo : r >= 64 ? 64 : (unsigned)r;
    return want <= lo ? lo : want >= hi ? hi : (unsigned)want;
}

/* the walkers of this home's pzsolve, from the status.json of its campaign; 0 when not known yet */
bool home_status(const char *campdir, const char *key, char *out, size_t cap)
{
    char path[1400];
    snprintf(path, sizeof path, "%.1300s/status.json", campdir);
    FILE *f = sys_fopen(path, "rb");
    const long size = f && fseek(f, 0, SEEK_END) == 0 ? ftell(f) : 0;   /* one line per worker: a large machine writes a large file */
    char *text = size > 0 && size < (1 << 20) && fseek(f, 0, SEEK_SET) == 0 ? malloc((size_t)size) : NULL;
    const size_t n = text ? fread(text, 1, (size_t)size, f) : 0;
    if (f) fclose(f);
    json_doc d;
    bool ok = false;
    if (n && json_parse(&d, text, n)) {
        const json_val *v = json_get(&d.v[0], key);
        ok = v && (v->type == JSON_STRING || v->type == JSON_NUMBER) && snprintf(out, cap, "%.*s", (int)v->n, v->s) < (int)cap;
        json_free(&d);
    }
    free(text);
    return ok;
}

static double walkers_now(const home *h)
{
    char camp[1300], v[32];
    snprintf(camp, sizeof camp, "%.1100s/campaigns/net-%.31s", h->dir, h->nf.net);
    return home_status(camp, "walkers", v, sizeof v) ? strtod(v, NULL) : 0;
}

/* the whole records of dp.bin */
static uint64_t dpbin_records(const home *h)
{
    FILE *f = sys_fopen(h->dpbin, "rb");
    const off_t end = f && fseeko(f, 0, SEEK_END) == 0 ? ftello(f) : 0;
    if (f) fclose(f);
    return end > DPBIN_HDR ? (uint64_t)(end - DPBIN_HDR) / DPBIN_REC : 0;
}

/* the zero bits of the record of dp.bin at index i: those of pzsolve when it wrote it */
static unsigned dp_at(const home *h, uint64_t i)
{
    int j = h->ndp_changes - 1;
    while (j > 0 && h->dp_changes[j].from > i) j--;
    return h->dp_changes[j].dp;
}

/* dpbits.txt: a line "index zero-bits" for each change, rewritten whole at each (a point that has not the zero bits it would claim claims
 * the network's) */
static void dp_changes_load(home *h)
{
    unsigned long long from;
    unsigned dp;
    FILE *f = sys_fopen(h->dpbits_path, "r");
    h->dp_changes[0].from = 0, h->dp_changes[0].dp = h->nf.dpbits, h->ndp_changes = 1;
    while (f && fscanf(f, "%llu %u", &from, &dp) == 2)
        if (dp >= h->nf.dpbits && dp <= h->nf.dpbits + RECORD_DP_MORE && from >= h->dp_changes[h->ndp_changes - 1].from) {
            if (from == h->dp_changes[h->ndp_changes - 1].from) h->ndp_changes--;                   /* the same index: the later line holds */
            if (h->ndp_changes < DP_CHANGES) h->dp_changes[h->ndp_changes].from = from, h->dp_changes[h->ndp_changes++].dp = dp;
        }
    if (f) fclose(f);
    h->dp = h->dp_changes[h->ndp_changes - 1].dp;
}

/* The zero bits for a network of about this many nodes, when they differ from those of pzsolve by 2 or more (a network or a home 4 times
 * bigger or smaller): each change costs pzsolve a restart. Only once the nodes come from three lookups and the walkers are known. */
static unsigned dp_for(home *h, double nodes)
{
    const double walkers = walkers_now(h);
    unsigned room;
    if (h->nnodes < 3 || walkers <= 0 || h->ndp_changes >= DP_CHANGES) return h->dp;
    const unsigned dp = choose_dp(h, nodes, walkers, &room);
    if (room > dp + 1 && !h->told_room)
        h->told_room = true, home_say("about %.0f nodes cannot keep every point of this search: the nodes need more disk (--store-gb)", nodes);
    return dp >= h->dp + 2 || dp + 2 <= h->dp ? dp : h->dp;
}

/* the zero bits of the next records of dp.bin (pzsolve is not running): those it wrote keep theirs */
static void set_dp(home *h, unsigned dp, double nodes)
{
    FILE *f;
    const uint64_t from = dpbin_records(h);
    while (h->ndp_changes > 1 && h->dp_changes[h->ndp_changes - 1].from >= from) h->ndp_changes--;   /* past the end of dp.bin (made again, or cut) */
    if (h->dp_changes[h->ndp_changes - 1].from == from) h->ndp_changes--;
    h->dp_changes[h->ndp_changes].from = from, h->dp_changes[h->ndp_changes++].dp = dp, h->dp = dp;
    bool ok = (f = sys_new_file(h->dpbits_path, false)) != NULL;
    for (int i = 0; ok && i < h->ndp_changes; i++) ok = fprintf(f, "%llu %u\n", (unsigned long long)h->dp_changes[i].from, h->dp_changes[i].dp) > 0;
    (void)sys_new_file_done(f, h->dpbits_path, ok);
    home_say("about %.0f nodes on the network: from now on the points of pzsolve have %u zero bits", nodes, dp);
}

/* ---- sessions ---- */

typedef struct {
    net_conn *c;
    const uint8_t *first;           /* replayed by the first recv (a session that came to us starts with the partner's hello) */
    size_t first_len;
    int timeout_ms;                 /* the one set on c */
} conn_chan;

static bool chan_send(void *ctx, const uint8_t *m, size_t len) { return net_send(((conn_chan *)ctx)->c, m, len); }

static bool chan_recv(void *ctx, uint8_t *m, size_t cap, size_t *len, int timeout_ms)
{
    conn_chan *ch = ctx;
    if (ch->first) {
        if (ch->first_len > cap) return false;
        memcpy(m, ch->first, ch->first_len), *len = ch->first_len;
        ch->first = NULL;
        return true;
    }
    /* set only when it changes, which is before the relay of a signing: then one thread sends while another receives, and the send
     * reads the timeout of the connection too */
    if (timeout_ms != ch->timeout_ms) net_set_timeout(ch->c, ch->timeout_ms = timeout_ms);
    return net_recv(ch->c, m, cap, len);
}

typedef struct { home *h; session_slot *s; } session_job, chan_wait;

/* the notes of a session, with the id of its pair; and its payout, kept on disk as soon as it is known */
typedef struct { home *h; session_slot *s; const char *tag; } sayer;
static void session_say(void *user, const char *line) { const sayer *w = user; home_say("pair %s: %s", w->tag, line); }
static void session_on_paid(void *user, const session_paid *p)
{
    const sayer *w = user;
    pthread_mutex_lock(&w->h->mu);
    w->s->paid = *p;
    pair_save(w->h, w->s);
    w->h->prize_paid |= p->paid_at != 0;                        /* a second transaction kept before its block is not a payout yet */
    pthread_mutex_unlock(&w->h->mu);
}

/* another used slot on the same point of this home whose partner proved its distance (mu held) */
static bool point_taken(const home *h, const session_slot *s)
{
    for (int i = 0; i < MAX_SESSIONS; i++)
        if (&h->s[i] != s && h->s[i].used && h->s[i].proved && !memcmp(h->s[i].mine.x, s->mine.x, 32)) return true;
    return false;
}

/* The partner of a session proved its distance: the pair has this home's point, unless a pair proved there first, and is kept (the home
 * can publish its piece of it). Whoever knows the other distance can name the point again under as many identities as it likes: only
 * one of them continues, and the others give their slots back when their sessions end (session_main). */
static bool session_on_proved(void *user)
{
    const sayer *w = user;
    pthread_mutex_lock(&w->h->mu);
    const bool ok = !point_taken(w->h, w->s);
    if (ok && !w->s->proved) {
        w->s->proved = w->s->alerted = true;                    /* an alert that comes after it starts no second session */
        pair_save(w->h, w->s);
    }
    pthread_mutex_unlock(&w->h->mu);
    return ok;
}

/* the partner's own connection to this home, which on_session handed to the slot: dht_channel looks for it while it tries the others */
static net_conn *incoming(void *arg, int ms, bool *give_up)
{
    chan_wait *w = arg;
    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += ms / 1000, until.tv_nsec += (long)(ms % 1000) * 1000000L;
    if (until.tv_nsec >= 1000000000L) until.tv_sec++, until.tv_nsec -= 1000000000L;
    pthread_mutex_lock(&w->h->mu);
    while (!w->s->have_conn && !g_stop && pthread_cond_timedwait(&w->h->cv, &w->h->mu, &until) == 0) {}
    net_conn *c = w->s->have_conn ? w->s->conn : NULL;
    pthread_mutex_unlock(&w->h->mu);
    *give_up = g_stop;
    return c;
}

static void *session_main(void *arg)
{
    session_job *job = arg;
    home *h = job->h;
    session_slot *s = job->s;
    free(job);
    const home_cfg *cfg = h->cfg;
    char tag[9], why[300] = "";
    pz_hex_encode(s->eid, 4, tag);
    home_say("pair %s: a coincidence with home %02x%02x%02x%02x: the payout starts", tag, s->theirs.owner[0], s->theirs.owner[1],
        s->theirs.owner[2], s->theirs.owner[3]);
    session_result res = SESSION_FAILED;
    sayer sy = {h, s, tag};
    pthread_mutex_lock(&h->mu);
    session_paid paid = s->paid;                                /* the session writes its copy; the slot gets it back at the end */
    pthread_mutex_unlock(&h->mu);
    const bool was_paid = paid.paid_at != 0;
    /* this home's terms first: once the channel is open the partner's hello comes within seconds (and is waited for no longer); the
     * chain is asked once the partner proved its point (session.c) */
    btc_rpc rpc;
    chain_rpc crpc;
    session_chain chain;
    session_cfg sc = {0};
    net_conn *c = NULL;
    if (!home_chain(h, &rpc, &crpc, &chain, why, sizeof why)) goto done;
    sc = (session_cfg){.ctx = h->ctx, .net = &h->net, .identity = &h->id.kp, .mine = s->mine, .theirs = s->theirs, .pay_len = h->pay_len,
                       .solved = h->nf.solved, .min_feerate = FEERATE_MIN, .max_feerate = FEERATE_MAX,
                       .pzsign = cfg->pzsign, .pzsign_log = h->signlog, .limit = &h->limit, .on_proved = session_on_proved,
                       .chain = &chain, .timeout_ms = 300000, .cancel_blocks = 3, .paid = &paid, .say = session_say, .on_paid = session_on_paid, .user = &sy,
                       /* how often the chain is asked: public servers are not to be hammered */
                       .poll_ms = h->chain == BTC_REGTEST ? 1000 : cfg->rpc ? 2000 : 15000};
    memcpy(sc.base, h->base, 32), memcpy(sc.pubkey33, h->nf.pubkey33, 33);
    memcpy(sc.pay_spk, h->pay_spk, h->pay_len);
    memcpy(sc.prize_coins, h->prize_coins, sizeof sc.prize_coins), sc.nprize_coins = h->nprize_coins;
    const uint32_t n = (uint32_t)s->eid[0] << 24 | (uint32_t)s->eid[1] << 16 | (uint32_t)s->eid[2] << 8 | s->eid[3];
    if (!own_distance(h, s->mine.x, s->mine.t, sc.d) || !keys_coin(h->ctx, h->seed, h->nf.fp, n, sc.coin_sec)) {
        snprintf(why, sizeof why, "the distance of this home's point is not in dp.bin");
        goto done;
    }
    /* the channel (docs/NETWORK.md 7.7): the partner's hello if it came first (dialling as well would lose it); else dialled, the
     * partner's own connection (on_session), or through a relay */
    pthread_mutex_lock(&h->mu);
    c = s->have_conn ? s->conn : NULL;
    pthread_mutex_unlock(&h->mu);
    chan_wait w = {h, s};
    if (!c) c = dht_channel(h->d, s->theirs.owner, s->eid, 600000, incoming, &w);
    pthread_mutex_lock(&h->mu);
    s->waiting = false;
    conn_chan ch = {c, c && c == s->conn ? s->first : NULL, s->first_len, 0};
    pthread_mutex_unlock(&h->mu);
    session_chan chan = {&ch, chan_send, chan_recv};
    sc.chan = &chan;
    if (!c) snprintf(why, sizeof why, "no connection to the partner");
    else res = session_run(&sc, why, sizeof why);
done:
    pz_secure_zero(&sc, sizeof sc);
    btc_rpc_done(&rpc);
    home_say("pair %s: %s%s", tag, res == SESSION_CANCELLED ? "cancelled: " : res == SESSION_FAILED ? "not paid: " : "", why);
    if ((res == SESSION_PAID && !was_paid) || (res == SESSION_EMPTY && h->nf.solved)) {
        char net[1100] = "";
        if (cfg->network) snprintf(net, sizeof net, " --network %s", cfg->network);
        else if (cfg->puzzle) snprintf(net, sizeof net, " --puzzle %d", cfg->puzzle);
        /* without a bitcoind the payout rests on one block, which a partner that mines could fake */
        home_say("pair %s: to publish this home's piece of the key, if you want to%s: pzpeer piece%s --dir %s", tag,
                 res == SESSION_PAID && !cfg->rpc ? ", once your wallet shows the coins" : "", net, h->dir);
    }
    pthread_mutex_lock(&h->mu);
    s->paid = paid;                                             /* a payout was kept, and counted, when the session saw it (session_on_paid) */
    h->prize_gone |= res == SESSION_EMPTY;
    if (c) net_close(c);
    if (s->have_conn && s->conn != c) net_close(s->conn);      /* the partner's connection came too, after another one */
    s->running = false, s->waiting = false, s->have_conn = false, s->conn = NULL;
    /* again in 10 minutes, unless it paid or there is nothing to pay; twice as long after each session that left the partner holding
     * the first transaction, maybe (paid.watching: it got the signatures and F none), up to about 10 hours: each such transaction it
     * sends costs the prize a fee, and the next session counts it (watch_check in session.c) */
    const int64_t wait = paid.watching ? (int64_t)RETRY_S << (s->held < 6 ? s->held : 6) : RETRY_S;
    s->held = paid.watching ? s->held + 1 : 0;
    s->retry_at = s->alerted && res != SESSION_PAID && res != SESSION_EMPTY && ++s->tries < RETRIES ? sys_now_s() + wait : 0;
    /* a pair whose partner never proved anything gives its slot back, and so does one out of tries (an alert that comes again starts it
     * again, within the limits of session.h); a paid pair keeps its slot, so that it is not started again */
    s->used = s->alerted && (res == SESSION_PAID || s->retry_at || paid.paid_at);   /* a paid pair keeps its slot: the partner may come back */
    s->used &= s->proved || !point_taken(h, s);                 /* this home's point has its pair: this one, another identity or a copy, goes */
    h->ended++;
    h->paid |= res == SESSION_PAID;
    pthread_mutex_unlock(&h->mu);
    return NULL;
}

/* the slot of a pair (mu held): found, or (make) made; NULL when there is none, or no room. Once a partner proved its distance on a point
 * of this home, no other pair on that point gets a slot: whoever knows that distance could name the point again under new identities. */
static session_slot *slot_of(home *h, const record *mine, const record *theirs, bool make, bool *fresh)
{
    record pair[2];
    uint8_t eid[32];
    *fresh = false;
    if (!pieces_order(mine, theirs, pair)) return NULL;
    pieces_eid(&h->net, pair, eid);
    for (int i = 0; i < MAX_SESSIONS; i++) {
        if (h->s[i].used && !memcmp(h->s[i].eid, eid, 32)) return &h->s[i];
        make &= !(h->s[i].used && h->s[i].proved && !memcmp(h->s[i].mine.x, mine->x, 32));
    }
    for (int i = 0; make && i < MAX_SESSIONS; i++)
        if (!h->s[i].used) {
            session_slot *s = &h->s[i];
            memset(s, 0, sizeof *s);
            s->used = *fresh = true;
            memcpy(s->eid, eid, 32);
            s->mine = *mine, s->theirs = *theirs;
            return s;
        }
    return NULL;
}

/* the running session of another pair with the same partner, if any (mu held) */
static const session_slot *partner_session(const home *h, const session_slot *s)
{
    for (int i = 0; i < MAX_SESSIONS; i++)
        if (&h->s[i] != s && h->s[i].running && !memcmp(h->s[i].theirs.owner, s->theirs.owner, 32)) return &h->s[i];
    return NULL;
}

static void start_session(home *h, session_slot *s)
{
    session_job *job = malloc(sizeof *job);
    pthread_t t;
    if (!job) return;
    job->h = h, job->s = s;
    s->running = true, s->waiting = true;                      /* until it has a channel the partner's hello is accepted: it may be ready first */
    if (pthread_create(&t, NULL, session_main, job) != 0) {
        s->running = false;
        free(job);
        return;
    }
    pthread_detach(t);
}

static void on_alert(void *user, const record *mine, const record *theirs, bool merge)
{
    home *h = user;
    bool fresh;
    pthread_mutex_lock(&h->mu);
    if (merge) {                                                /* common on a large network: said once (a restart of the walker is to come) */
        if (!h->told_merge) home_say("a walker of this home met a walker of the same kind from another home: this gives no key (shown once)");
        h->told_merge = true;
        pthread_mutex_unlock(&h->mu);
        return;
    }
    const bool late = h->prize_paid || h->prize_gone;          /* only the pairs that paid continue, for what comes to the address later */
    session_slot *s = slot_of(h, mine, theirs, !late, &fresh);
    if (late && !s && !h->told_late) home_say("more coincidences arrive, but the prize is paid or gone: they start no payout"), h->told_late = true;
    if (s) s->alerted = true;                                   /* also a slot that a hello made first */
    /* An alert that comes again (a restart, a mailbox) changes nothing. Two walks that met give a coincidence at every later point of
     * their path: the pairs with one partner have their sessions one at a time (the main loop starts the next), as each would move
     * the same coins */
    if (s && fresh && partner_session(h, s)) s->retry_at = sys_now_s();
    else if (s && fresh) start_session(h, s);
    pthread_mutex_unlock(&h->mu);
}

/* an incoming session: its first message is the hello of the partner, which names the pair */
static void on_session(void *user, net_conn *c, const uint8_t *msg, size_t len)
{
    home *h = user;
    record a, b;
    if (len < 1 + 2 * RECORD_LEN || len > SESSION_HELLO_MAX || msg[0] != S_HELLO || !record_decode(msg + 1, &a) ||
        !record_decode(msg + 1 + RECORD_LEN, &b) ||
        memcmp(a.owner, c->remote, 32) || memcmp(b.owner, h->id.xonly, 32) || !record_check(h->ctx, &h->net, &a) ||
        !record_check(h->ctx, &h->net, &b)) {
        net_close(c);
        return;
    }
    bool fresh;
    pthread_mutex_lock(&h->mu);
    session_slot *s = slot_of(h, &b, &a, false, &fresh);       /* mine is b: the partner's hello lists its record first */
    if (!s && !h->prize_paid && !h->prize_gone) {               /* no alert yet: room for it, one per partner (none after the prize) */
        int open = 0;
        bool busy = false;
        for (int i = 0; i < MAX_SESSIONS; i++) {
            const session_slot *o = &h->s[i];
            if (o->used && !o->alerted) open++, busy |= !memcmp(o->theirs.owner, a.owner, 32);
            busy |= o->used && o->running && !memcmp(o->mine.x, b.x, 32);   /* one session on a point at a time: a partner proving there
                                                                              * cannot open others under new identities meanwhile */
        }
        if (!busy && open < HELLO_SESSIONS) s = slot_of(h, &b, &a, true, &fresh);
    }
    /* A session that runs takes the connection only while it waits for one. While this home has the session of another pair with the
     * partner running, the hello is refused: unless that one still waits for its channel and this pair has the smaller id, when each
     * home started a different pair. Both order them the same way, so one of the two continues */
    const session_slot *o = s ? partner_session(h, s) : NULL;
    if (!s || s->have_conn || (s->running && !s->waiting) || (o && !(o->waiting && memcmp(s->eid, o->eid, 32) < 0))) {
        if (s && fresh) s->used = false;                        /* the slot this hello made */
        pthread_mutex_unlock(&h->mu);
        net_close(c);
        return;
    }
    s->conn = c, s->have_conn = true;
    memcpy(s->first, msg, len), s->first_len = len;
    if (!s->running) start_session(h, s);                      /* no alert here yet, or an earlier try that ended: the hello is enough */
    pthread_cond_broadcast(&h->cv);
    pthread_mutex_unlock(&h->mu);
}

/* ---- the time the network needs ---- */

/* a number with the units of pzsolve (k, M, G, ...), "1234" below a thousand */
static const char *si(double v, char *out, size_t cap)
{
    static const char *const U[] = {"", " k", " M", " G", " T", " P", " E", " Z", " Y"};
    int u = 0;
    for (; v >= 999.5 && u < 8; u++) v /= 1000;
    snprintf(out, cap, u ? "%.3g%s" : "%.0f%s", v, U[u]);
    return out;
}

static const char *span(double s, char *out, size_t cap)
{
    if (!isfinite(s) || s < 0) snprintf(out, cap, "unknown");
    else if (s < 3600) snprintf(out, cap, "%.0f minutes", s / 60);
    else if (s < 2 * 86400) snprintf(out, cap, "%.1f hours", s / 3600);
    else if (s < 2 * 365.25 * 86400) snprintf(out, cap, "%.0f days", s / 86400);
    else snprintf(out, cap, "%.3g years", s / (365.25 * 86400));
    return out;
}

/* The nodes of the network that listen: the average of the last six estimates of dht_nodes_estimate, each a fifth off. */
static double nodes_now(home *h)
{
    const double n = dht_nodes_estimate(h->d);
    if (n > 0) {
        if (h->nnodes == 6) memmove(h->nodes, h->nodes + 1, 5 * sizeof h->nodes[0]), h->nnodes = 5;
        h->nodes[h->nnodes++] = n;
    }
    double nodes = 0;
    for (int i = 0; i < h->nnodes; i++) nodes += h->nodes[i] / h->nnodes;
    return nodes;
}

/* The work of the whole network, from what this home holds as a custodian: a record goes to the DHT_KSTORE nodes closest to its key, so
 * the network holds about held * nodes / DHT_KSTORE of them, each worth 2^(its zero bits) jumps on average; its rate is the growth of
 * their worth over the last hour. With the kangaroo the key comes after n jumps with P = 1 - exp(-(n / c)^2), c = C_MEAN / 0.8862 *
 * sqrt(W) (docs/RESEARCH.md 4.5): given that it has not come after `done`, half the chance is within sqrt(done^2 + c^2 ln 2) - done
 * more jumps, 9 in 10 within sqrt(done^2 + c^2 ln 10) - done. own: the points of this home, own_w the jumps they stand for. */
static void network_status(home *h, int contacts, double nodes, uint64_t own, double own_w)
{
    const uint64_t held = dht_records_held(h->d);
    const double weight = dht_weight_held(h->d);
    const int64_t now = sys_now_s();
    if (h->nsamples == 7) memmove(h->samples, h->samples + 1, 6 * sizeof h->samples[0]), h->nsamples = 6;
    h->samples[h->nsamples].t = now, h->samples[h->nsamples].held = held;
    h->samples[h->nsamples].weight = weight, h->samples[h->nsamples].own = own_w, h->nsamples++;
    const double dt = (double)(now - h->samples[0].t);
    const double share = nodes / (nodes < DHT_KSTORE ? (nodes > 1 ? nodes : 1) : DHT_KSTORE);   /* records in the network per record held */
    const char *why = !h->cfg->listen_port ? " (this home does not listen, so it has no time estimate)"
                    : h->nsamples < 2 || dt <= 0 || nodes <= 0 ? "; the time estimate follows in 10 minutes"
                    : !held ? "; no points are kept here yet, so there is no time estimate" : NULL;
    if (why)
        return home_say("network: %d contact%s; %llu points of this home, %llu points kept for others%s", contacts, contacts == 1 ? "" : "s",
                   (unsigned long long)own, (unsigned long long)held, why);
    const double grew = weight > h->samples[0].weight ? weight - h->samples[0].weight : 0;   /* a restart of the store can only lower it */
    const double rate = grew / dt * share, mine = (own_w - h->samples[0].own) / dt;
    const long double W = pz_u256_to_ld(&h->nf.end) - pz_u256_to_ld(&h->nf.start) + 1, c = C_MEAN / 0.8862269254527580L * sqrtl(W);
    const long double done = (long double)weight * share;
    char a[40], b[40], pts[24], jr[24], sh[16];
    const double t50 = rate > 0 ? (double)((sqrtl(done * done + c * c * logl(2)) - done) / rate) : INFINITY;
    const double t90 = rate > 0 ? (double)((sqrtl(done * done + c * c * logl(10)) - done) / rate) : INFINITY;
    const double pc = rate > 0 ? 100 * mine / rate : 0;
    snprintf(sh, sizeof sh, pc >= 1 || pc == 0 ? "%.0f%%" : "%.2g%%", pc > 100 ? 100 : pc);   /* the estimate can put this home above it */
    /* what this home gets on average when the network finds the key: its share of the work times what the terms leave to the homes
     * (two homes split a prize, and one alone takes it whole: either way the share of the work, on average) */
    payout_terms t;
    char ev[48] = "";
    if (payout_author(PAYOUT_TERMS, &t) && pc > 0) snprintf(ev, sizeof ev, ": %.2g%% of the prize on average", (pc > 100 ? 100 : pc) * (100 - t.author_pct) / 100);
    home_say("network: about %.0f nodes, %s points in all, %s steps/s (this home %s%s); 50%% chance of the key within %s, 90%% within %s", nodes,
        si((double)held * share, pts, sizeof pts), si(rate, jr, sizeof jr), sh, ev, span(t50, a, sizeof a), span(t90, b, sizeof b));
}

/* ---- the run ---- */

/* a line of a file, without its end: the first, or (last) the last that is not blank; "" when there is none */
static void read_line(const char *path, bool last, char *out, size_t cap)
{
    char line[400];
    FILE *f = sys_fopen(path, "r");
    out[0] = 0;
    while (f && fgets(line, sizeof line, f)) {
        if (!last || line[strspn(line, " \t\r\n")]) line[strcspn(line, "\r\n")] = 0, snprintf(out, cap, "%s", line);
        if (!last) break;
    }
    if (f) fclose(f);
}

static bool write_line(const char *path, const char *text)
{
    FILE *f = sys_fopen(path, "w");
    bool ok = f && fprintf(f, "%s\n", text) > 0;
    if (f) ok = fclose(f) == 0 && ok;
    return ok;
}

/* a word typed on the terminal after the prompt, which goes to stderr, the terminal even when the output goes to a file ("" at the end
 * of the input) */
static void ask(const char *prompt, char *out, size_t cap)
{
    fputs(prompt, stderr);
    char line[256];
    if (!fgets(line, sizeof line, stdin)) line[0] = 0;
    for (int c = 0; !strchr(line, '\n') && c != '\n' && c != EOF;) c = getchar();   /* the rest of a long line */
    const char *w = line + strspn(line, " \t");
    snprintf(out, cap, "%.*s", (int)strcspn(w, " \t\r\n"), w);
}

/* The terms of the payout, the same for every home and set by the program (payout.h): a line at every start, and accepted once, at the
 * first start on the terminal or with --accept-terms (HOME/terms keeps the version accepted; a new version asks again). */
static bool terms(home *h)
{
    payout_terms t;
    char path[1100], line[16];
    if (!payout_author(PAYOUT_TERMS, &t)) return false;
    const unsigned a = t.author_pct, pair = (100 - a) / 2;
    snprintf(path, sizeof path, "%s/terms", h->dir);
    read_line(path, false, line, sizeof line);
    if (strtoul(line, NULL, 10) < PAYOUT_TERMS && !h->cfg->accept_terms) {
        if (!isatty(0)) return home_err("the payout terms are not accepted yet: run 'pzpeer run' once on a terminal, or add --accept-terms");
        home_err("The payout terms. They are the same for every home and are set by the program:\n"
                  "  - a prize found by two homes together: %u%% to the payout address of each, %u%% to the author of pzpeer (%s);\n"
                  "  - a key this home finds on its own: %u%% to its payout address, %u%% to the author, sent at once;\n"
                  "  - the coins go straight from the puzzle address to these addresses: nobody holds them in between, not even the author.",
                  pair, a, t.author_address, 100 - a, a);
        ask("Type yes to accept them: ", line, sizeof line);
        if (strcmp(line, "yes")) return home_err("the terms are not accepted: the home does not start");
    }
    snprintf(line, sizeof line, "%u", PAYOUT_TERMS);
    if (!write_line(path, line)) home_err("cannot write %s: the acceptance of the terms is not saved", path);
    home_say("terms: %u%% to each home of a pair and %u%% to the author of pzpeer; %u%% to a home that finds the key on its own", pair, a, 100 - a);
    return true;
}

/* The payout address: --payout, else the one kept in HOME/payout, else asked on the terminal; kept there for the next start. */
static bool payout_address(home *h)
{
    char path[1100], addr[128] = "";
    snprintf(path, sizeof path, "%s/payout", h->dir);
    if (h->cfg->payout) snprintf(addr, sizeof addr, "%s", h->cfg->payout);
    else read_line(path, false, addr, sizeof addr);
    for (int k = 0; !(h->pay_len = addr[0] ? btc_address_script(h->chain, addr, h->pay_spk) : 0); k++) {
        if (addr[0]) home_err("%s: not an address of the %s chain", addr, h->nf.chain);
        if (h->cfg->payout || k == 3 || !isatty(0))
            return home_err(addr[0] ? "give it with --payout ADDRESS" : "--payout ADDRESS is missing (on a terminal pzpeer asks for it)");
        home_err("The payout address of this home is where its share of a prize goes.");
        ask("Address (1..., 3..., bc1q... or bc1p...): ", addr, sizeof addr);
    }
    if (!write_line(path, addr)) home_err("cannot write %s: give the address with --payout next time", path);
    home_say("payout address of this home: %s", addr);
    return true;
}

/* The chain without a bitcoind: the Electrum servers of the network file and of the command line, the headers from the checkpoint of the file
 * (checkpoint=HEIGHT:HASH, the hash as explorers show it); for what they leave out, those of the program on the main chain, and the first
 * block on another (chain_spv_init). As chain_rpc_ready: 1 ready, 0 not yet, -1 never, and into err where it is or why. */
static int light_chain(const home_cfg *cfg, const netfile *nf, btc_chain chain, chain_spv *spv, char *err, size_t cap)
{
    static char servers[CHAIN_SPV_SERVERS][NETFILE_LINE_MAX], hdrpath[4200];   /* spv keeps them: one home in a process */
    const char *list[CHAIN_SPV_SERVERS];
    uint8_t cp[32];
    unsigned long long cph = 0;
    bool has_cp = false;
    int n = 0;
    char line[NETFILE_LINE_MAX], hex[65], why[300];
    for (int i = 0; i < cfg->nelectrum && n < CHAIN_SPV_SERVERS; i++) list[n++] = cfg->electrum[i];
    for (int i = 0; n < CHAIN_SPV_SERVERS && netfile_opt(nf, "electrum", i, servers[n], sizeof servers[n]); i++) list[n] = servers[n], n++;
    for (int i = 0; netfile_opt(nf, "checkpoint", i, line, sizeof line); i++)   /* of several, the last */
        if (sscanf(line, "%llu:%64[0-9a-fA-F]", &cph, hex) == 2 && btc_hash_from_hex(hex, cp)) has_cp = true;
        else home_say("the line checkpoint=%s of the network file is not HEIGHT:HASH: ignored", line);
    if (!n && chain != BTC_MAIN)
        return snprintf(err, cap, "no chain: give --rpc (your own bitcoind) or --electrum HOST:PORT (a public server; its answers are verified)"), -1;
    snprintf(hdrpath, sizeof hdrpath, "%s/headers.bin", cfg->dir);
    if (!chain_spv_init(spv, chain, has_cp ? cph : 0, has_cp ? cp : NULL, list, n, hdrpath))
        return snprintf(err, cap, "the checkpoint in the network file is not a block that this chain can start from"), -1;
    /* the first start fetches some 640 000 headers, minutes: now, so that nothing waits for them later */
    /* a home without its own headers uses those that netcheck or sweep left in their folder, checked as its own are */
    uint64_t from = spv->headers.base;
    if (!spv_tip(&spv->headers, &from)) (void)spv_load(&spv->headers, HEADERS_DIR "/headers.bin", (uint64_t)time(NULL));
    const bool kept = spv_tip(&spv->headers, &from);
    if (spv->max_tip_age && (uint64_t)time(NULL) > spv_tip_time(&spv->headers) + spv->max_tip_age)
        home_say("chain: fetching the block headers since block %llu from the servers%s", (unsigned long long)from,
                 kept ? "" : " (the first time takes minutes)");
    const int ready = chain_spv_ready(spv, why, sizeof why);
    snprintf(err, cap, "chain (Electrum servers): %s", why);
    return ready;
}

int home_chain_open(const home_cfg *cfg, const netfile *nf, btc_chain chain, chain_spv *spv, const char *what)
{
    char err[400];
    int ready = 0;
    if (!cfg->rpc) ready = light_chain(cfg, nf, chain, spv, err, sizeof err);
    else {
        btc_rpc rpc;
        chain_rpc crpc = {.rpc = &rpc, .chain = chain};
        if (btc_rpc_init_arg(&rpc, cfg->rpc, cfg->rpc_cookie)) ready = chain_rpc_ready(&crpc, err, sizeof err);
        else if (rpc.err.kind == BTC_RPC_EPROTO) return home_err("--rpc: %s", rpc.err.msg), 1;
        else snprintf(err, sizeof err, "bitcoind: %s", rpc.err.msg);   /* no cookie yet: bitcoind is not running */
        const bool refused = !ready && !cfg->rpc_cookie && rpc.err.kind == BTC_RPC_EHTTP && rpc.err.code == 401;
        btc_rpc_done(&rpc);
        if (refused) return home_err("--rpc: bitcoind refused the user or the password (HTTP 401)"), 2;   /* a cookie may change */
    }
    if (ready < 0) return home_err("%s", err), 1;
    if (ready) home_say("%s", err);
    else home_say("%s (%s waits until it is ready)", err, what);
    return 0;
}

/* prize=TXID:VOUT:SATOSHIS: the txid as explorers show it; the value is the chain's */
int home_prize_coins(const netfile *nf, payout_coin *out)
{
    char line[NETFILE_LINE_MAX], tx[65];
    int n = 0;
    for (int i = 0; n < SESSION_PRIZE_MAX && netfile_opt(nf, "prize", i, line, sizeof line); i++) {
        payout_coin c = {0};
        unsigned vout;
        unsigned long long sats;
        if (sscanf(line, "%64[0-9a-fA-F]:%u:%llu", tx, &vout, &sats) == 3 && btc_hash_from_hex(tx, c.txid)) c.vout = vout, out[n++] = c;
        else home_say("the line prize=%s of the network file is not TXID:VOUT:SATOSHIS: ignored", line);
    }
    return n;
}

int home_run(const home_cfg *cfg, const netfile *nf)
{
    static home hs;
    home *h = &hs;
    char err[400];
    if (nf->linear) return linear_run(cfg, nf, cfg->dir);       /* a puzzle without a public key: blocks, claims, no payout */
    memset(h, 0, sizeof *h);
    h->cfg = cfg, h->nf = *nf, h->dir = cfg->dir, h->solve_in = -1;
    pthread_mutex_init(&h->mu, NULL);
    pthread_cond_init(&h->cv, NULL);
    h->ctx = keys_ctx();
    snprintf(h->limitpath, sizeof h->limitpath, "%s/failed-signings", h->dir);
    snprintf(h->pairspath, sizeof h->pairspath, "%s/pairs", h->dir);
    snprintf(h->signlog, sizeof h->signlog, "%s/pzsign.out", h->dir);       /* what pzsign says: not for the terminal */
    snprintf(h->dpbin, sizeof h->dpbin, "%.1100s/campaigns/net-%.31s/dp.bin", h->dir, h->nf.net);
    pthread_mutex_init(&h->limit.mu, NULL);
    h->limit.path = h->limitpath, h->limit.max = FAILS_MAX, h->limit.point_max = FAILS_POINT_MAX, h->limit.ever_max = FAILS_EVER_MAX;
    h->limit.pay_max = PAYOUTS_MAX, h->limit.pay_ever_max = PAYOUTS_EVER_MAX;
    pz_u256_to_be(&h->nf.start, h->base);
    if (!record_net_init(h->ctx, &h->net, h->nf.fp, h->nf.dpbits, h->nf.pubkey33, h->base)) return home_err("the start of the range is the key of the puzzle"), 1;
    snprintf(h->dpbits_path, sizeof h->dpbits_path, "%.1100s/dpbits.txt", h->dir);
    dp_changes_load(h);
    if (!btc_chain_parse(h->nf.chain, &h->chain)) return home_err("unknown chain %s", h->nf.chain), 1;
    if (!terms(h) || !payout_address(h)) return 2;
    const char *const sv[] = {cfg->pzsign, "version", NULL};    /* the signer too: a wrong --pzsign now, not after a coincidence */
    const sys_proc sp = sys_spawn(sv, h->signlog, NULL, NULL);
    int sst = -1;
    if (!sp || !sys_proc_ended(sp, true, &sst) || sst) return home_err("cannot run %s. Give the path of pzsign with --pzsign PATH", cfg->pzsign), 1;
    /* the chain before the network starts: a wrong --rpc now, not at the first session, and no session waits for the first headers */
    const int chain_rc = home_chain_open(cfg, &h->nf, h->chain, &h->spv, "a payout");
    if (chain_rc) return chain_rc;
    if (!home_seed(h->dir, h->seed, err, sizeof err)) return home_err("%s", err), 1;
    if (!keys_identity(h->ctx, h->seed, h->nf.fp, cfg->id_bits, &h->id)) return home_err("no identity from this home seed"), 1;
    pairs_load(h);
    /* the prize coins, of the file or of the program for its networks: a session finds them even when no scan of the puzzle address lists
     * them (session_coins) */
    h->nprize_coins = home_prize_coins(&h->nf, h->prize_coins);
    char nodedir[1100];
    snprintf(nodedir, sizeof nodedir, "%s/node", h->dir);
    dht_config dc = home_node_config(cfg, &h->nf, &h->net, &h->id, nodedir);
    dc.on_alert = on_alert, dc.own_distance = own_distance, dc.on_session = on_session, dc.user = h;
    if (!(h->d = dht_create(&dc, err, sizeof err))) return home_err("%s", err), 1;
    sys_on_stop(on_signal);
    const int nc = dht_start(h->d, err, sizeof err);
    char idhex[9];
    pz_hex_encode(h->id.xonly, 4, idhex);
    int rc = nc < 0;
    if (rc) home_err("%s", err);
    if (!rc) home_say("home %s on network %s: %d contact%s, %s", idhex, h->nf.net, nc, nc == 1 ? "" : "s", cfg->listen_port ? "listening" : "not listening");
    if (!rc && h->nf.solved) home_say("puzzle %d is solved: a test, with nothing to win", h->nf.solved);
    if (!rc && !h->prize_paid) prize_watch(h);
    if (!rc && h->prize_paid) home_say("the prize of this network is already paid: pzsolve is not started");
    else if (!rc && h->prize_gone) home_say("no prize is at the puzzle address: pzsolve is not started");
    else if (!rc && !start_pzsolve(h, err, sizeof err)) rc = 1, home_err("%s", err);
    /* the feed: the new points of dp.bin to the table, every half second */
    dpfeed df = {0};
    uint64_t published = 0, found = 0;
    double found_w = 0;                                         /* the jumps the new points of this home stand for */
    const uint64_t first_new = dpbin_records(h);                /* the points of dp.bin before this start were counted before */
    unsigned next_dp = 0;                                       /* other zero bits for pzsolve, from the last status line */
    double dp_nodes = 0;
    bool solved_alone = false, searched = false, met = nc > 0;
    int solo = 0;                                               /* the tries left to send the coins of a key pzsolve found on its own */
    int64_t solo_at = 0;
    int retries = 0;                                            /* the starts again of a pzsolve that failed */
    int64_t retry_at = 0;                                       /* the next of them, 0: none */
    char fpath[1300];
    snprintf(fpath, sizeof fpath, "%.1100s/campaigns/net-%.31s/FOUND.txt", h->dir, h->nf.net);
    int64_t next_status = sys_now_s() + STATUS_S, next_prize = sys_now_s() + PRIZE_S;
    int pause = 500;                                            /* short while dp.bin has more to read */
    while (!rc && !g_stop) {
        sys_sleep_ms(pause);
        const int contacts = dht_contact_count(h->d);               /* what the network is to this home: at the first contact, and every 10 minutes */
        if ((contacts > 0) != met || sys_now_s() >= next_status) {
            const double nodes = contacts ? nodes_now(h) : 0;
            if (contacts) network_status(h, contacts, nodes, found, found_w);
            else home_say("network: no contacts, looking for other nodes; this home has %llu points", (unsigned long long)found);
            if (contacts) next_dp = dp_for(h, nodes), dp_nodes = nodes;
            const uint64_t waiting = h->pzsolve && contacts ? dpfeed_waiting(&df) : 0;
            if (waiting > 1000) home_say("%llu points of this home wait to be published: it finds them faster than it can publish them, so the network"
                                       " sees them late", (unsigned long long)waiting);
            met = contacts > 0, next_status = sys_now_s() + STATUS_S;
            resend_seconds(h);
        }
        if (!df.f && dpfeed_open(&df, h->dpbin)) {
            df.known = own_known, df.user = h;
            pthread_mutex_lock(&h->mu);
            h->dpbin_file = sys_fopen(h->dpbin, "rb");                 /* the distances of the home: not for pzsign, nor in a buffer of stdio */
            if (h->dpbin_file) setvbuf(h->dpbin_file, NULL, _IONBF, 0);
            pthread_mutex_unlock(&h->mu);
        }
        if (h->pzsolve && sys_now_s() >= next_prize) prize_watch(h), next_prize = sys_now_s() + PRIZE_S;
        pthread_mutex_lock(&h->mu);
        const bool paid_now = h->prize_paid, gone = h->prize_gone;
        pthread_mutex_unlock(&h->mu);
        /* the new points of dp.bin, a batch at a time (the lookups of a batch run together), for at most 2 seconds per turn: the loop must
         * still see a stop, the end of pzsolve and its status lines. Once the prize is taken the points are only indexed, for the later
         * sessions of the pairs that paid */
        own_point p[DHT_STORE_MAX];
        record recs[DHT_STORE_MAX];
        pause = 500;
        for (const int64_t t0 = sys_now_ms(); df.f && !g_stop && sys_now_ms() - t0 < 2000;) {
            const int n = dpfeed_read(h->ctx, &h->net, &df, p, DHT_STORE_MAX);
            if (n <= 0) break;
            pause = n == DHT_STORE_MAX ? 10 : 500;              /* more to read: the next turn comes at once */
            bool indexed = true;
            pthread_mutex_lock(&h->mu);
            for (int i = 0; i < n; i++) {
                indexed = indexed && own_add(&h->own, p[i].x, p[i].index);
                memset(&recs[i], 0, sizeof recs[i]);
                const unsigned dp = dp_at(h, p[i].index);
                recs[i].t = p[i].t, recs[i].dp = record_dp_ok(p[i].x, dp) ? dp : h->nf.dpbits;
                if (p[i].index >= first_new) found_w += ldexp(1, (int)recs[i].dp);
                memcpy(recs[i].x, p[i].x, 32);
            }
            pthread_mutex_unlock(&h->mu);
            pz_secure_zero(p, sizeof p);
            if (!indexed) {
                rc = 1, home_err("no memory for the index of the points of this home: it stops, as a coincidence on a point left out"
                                 " could never be paid");
                break;
            }
            found += (uint64_t)n;
            if (!paid_now && !gone) published += (uint64_t)dht_publish(h->d, recs, n);
        }
        int st;
        if (h->pzsolve && (paid_now || gone)) {                 /* nothing is left to search: the home stays on, a custodian */
            home_say("%s: pzsolve stops", paid_now ? "the prize is paid" : h->nf.solved ? "the puzzle address holds no coin worth a payout"
                                                                                        : "the prize has been taken");
            stop_pzsolve(h);
        }
        if (h->pzsolve && sys_proc_ended(h->pzsolve, false, &st)) {
            char why[400];
            solved_alone = st == 0 && access(fpath, F_OK) == 0;  /* pzsolve ends with 0 when it found the key itself */
            /* a walk ends only with the key: any other end is a failure (an error, a crash, a kill), and pzsolve starts again */
            retry_at = st && !cfg->exit_when_done && retries < PZSOLVE_RETRIES ? sys_now_s() + PZSOLVE_RETRY_S : 0;
            read_line(h->logpath, true, why, sizeof why);          /* the reason pzsolve gives when it ends */
            if (solved_alone) home_say("pzsolve found the key on its own: it is in %s", fpath);
            else if (retry_at)
                home_say("pzsolve ended with status %d: it starts again in %d minutes (%d of %d)", st, PZSOLVE_RETRY_S / 60, ++retries, PZSOLVE_RETRIES);
            else home_say("pzsolve ended with status %d: %s. This home keeps running as a custodian, without a search. Output of pzsolve: %s", st,
                     why[0] ? why : "no reason given", h->logpath);
            sys_pipe_close(h->solve_in), h->solve_in = -1, h->pzsolve = 0;   /* ended: its input closed */
            solo = solved_alone, solo_at = sys_now_s() + cfg->solo_wait, searched = !retry_at;
        }
        if (retry_at && sys_now_s() >= retry_at && !paid_now && !gone) {
            retry_at = 0;
            if (!start_pzsolve(h, err, sizeof err)) home_say("%s: this home keeps running as a custodian, without a search", err), searched = true;
        }
        if (h->pzsolve && next_dp && next_dp != h->dp && !paid_now && !gone) {   /* it saves its walkers, and continues with the new zero bits */
            stop_pzsolve(h);
            set_dp(h, next_dp, dp_nodes);
            if (!start_pzsolve(h, err, sizeof err)) home_say("%s: this home keeps running as a custodian, without a search", err), searched = true;
        }
        next_dp = 0;
        /* at once (tests: after solo_wait, unless a session settled the prize first), but after the sessions of this home, which may be
         * paying it */
        if (solo && (paid_now || gone || sys_now_s() >= solo_at)) {
            pthread_mutex_lock(&h->mu);
            bool paying = false;
            for (int i = 0; i < MAX_SESSIONS; i++)              /* also a second signed with a partner, which may pay it yet */
                paying |= h->s[i].running || (h->s[i].used && h->s[i].paid.second_len && !h->s[i].paid.paid_at);
            pthread_mutex_unlock(&h->mu);
            const bool last = solo >= 60 || cfg->exit_when_done;   /* a chain that does not answer is asked again for an hour */
            if (paid_now) solo = 0;                             /* a pair of this home paid it */
            else if (!paying) solo = solo_payout(h, fpath, last) || last ? 0 : solo + 1;
            solo_at = sys_now_s() + 60;
        }
        if (searched && !solo && cfg->exit_when_done) break;
        pthread_mutex_lock(&h->mu);
        /* not before pzsolve is told that nothing is left to search, at the next turn */
        const bool done = cfg->exit_when_done && h->ended > 0 && !solo && !(h->pzsolve && (h->prize_paid || h->prize_gone));
        bool busy = false;
        for (int i = 0; i < MAX_SESSIONS; i++) {
            session_slot *s = &h->s[i];
            const bool waits = s->used && !s->running && s->retry_at;
            /* only the pairs that paid, or signed their second transaction, can still pay: the others give their slots back */
            if (waits && (h->prize_paid || h->prize_gone) && !s->paid.paid_at && !s->paid.second_len) s->used = false;
            else if (waits && sys_now_s() >= s->retry_at && !partner_session(h, s)) s->retry_at = 0, start_session(h, s);
            busy |= s->running;
        }
        pthread_mutex_unlock(&h->mu);
        if (done && !busy) break;
    }
    if (h->pzsolve) stop_pzsolve(h);                            /* it saves its state and ends */
    if (!g_stop) g_stop = 1;                                    /* a session that waits for its channel gives up now */
    bool busy = true, paid = false;
    for (int wait = 0; busy && wait < 600; wait++) {            /* running sessions end on their own: a payout is not cut in half */
        pthread_mutex_lock(&h->mu);
        pthread_cond_broadcast(&h->cv);
        busy = false;
        for (int i = 0; i < MAX_SESSIONS; i++) busy |= h->s[i].running;
        paid = h->paid;
        pthread_mutex_unlock(&h->mu);
        if (busy && g_stop < 2) sys_sleep_ms(1000);
        else break;
    }
    if (h->prize_paid && !paid) home_say("home stopped: the prize is paid");
    else home_say("home stopped: %llu points published, %s", (unsigned long long)published, paid ? "a pair was paid" : solved_alone ? "pzsolve found the key" : "no payout");
    if (!busy) {                                                /* else sessions still use the node, the context and the keys: the exit ends them */
        dht_stop(h->d);
        dpfeed_close(&df);
        if (h->dpbin_file) fclose(h->dpbin_file);
        if (!cfg->rpc) chain_spv_free(&h->spv);
        pz_secure_zero(h->seed, sizeof h->seed);
        pz_secure_zero(&h->id, sizeof h->id);
    }
    return rc ? rc : (paid || solved_alone || h->prize_gone || !cfg->exit_when_done) ? 0 : 3;
}

/* ---- pzpeer piece ---- */

int home_piece(const netfile *nf, const char *dir, bool unpaid)
{
    const secp256k1_context *ctx = keys_ctx();
    char path[1300], dpbin[1300], line[PIECES_LINE_MAX], tag[9];
    record_net net;
    uint8_t base[32];
    kept_pair k;
    int kept = 0, shown = 0;
    pz_u256_to_be(&nf->start, base);
    if (nf->linear || !record_net_init(ctx, &net, nf->fp, nf->dpbits, nf->pubkey33, base))
        return home_err("network %s: a linear search has no pairs, so no pieces", nf->net), 1;
    snprintf(path, sizeof path, "%.1100s/pairs", dir);
    snprintf(dpbin, sizeof dpbin, "%.1100s/campaigns/net-%.31s/dp.bin", dir, nf->net);
    FILE *f = sys_fopen(path, "r");
    for (; f && pair_read(f, &net, &k); kept++) {
        record pair[2];
        uint8_t d[32], piece[32];
        secp256k1_pubkey mine, theirs, sum, key;
        const secp256k1_pubkey *both[2] = {&mine, &theirs};
        pz_hex_encode(k.eid, 4, tag);
        if (!k.paid.paid_at && !nf->solved && !unpaid) {
            home_err("pair %s is not paid: its piece is not shown, because with it the partner could take the whole prize. To show it anyway:"
                     " --unpaid", tag);
            continue;
        }
        (void)pieces_order(&k.mine, &k.theirs, pair);           /* a pair: pair_read saw to it */
        const int me = !memcmp(pair[1].owner, k.mine.owner, 32);
        /* the piece of this home, from the distance of its point, and the public piece of the one the partner proved it holds: together
         * they are the key of the puzzle */
        if (dpfeed_find(ctx, &net, dpbin, k.mine.x, k.mine.t, d) && pieces_secret(ctx, &net, base, pair, me, d, piece) &&
            secp256k1_ec_pubkey_create(ctx, &mine, piece) && pieces_public(ctx, &net, base, pair, 1 - me, &theirs) &&
            secp256k1_ec_pubkey_combine(ctx, &sum, both, 2) && secp256k1_ec_pubkey_parse(ctx, &key, nf->pubkey33, 33) &&
            !secp256k1_ec_pubkey_cmp(ctx, &sum, &key)) {
            pieces_line_write(nf->pubkey33, k.eid, piece, line);
            puts(line), shown++;
        } else home_err("pair %s: the point of this home is not in %s", tag, dpbin);
        pz_secure_zero(d, sizeof d), pz_secure_zero(piece, sizeof piece), pz_secure_zero(line, sizeof line);
    }
    if (f) fclose(f);
    if (!kept) home_err("no pair in %s: no other home has proved a piece of the key to this one. If the home is in another folder, give it"
                        " with --dir DIR", path);
    if (shown)
        home_wrap(stdout, 0, "\nA line is this home's piece of the private key, for one pair. It gives the key to the partner, which holds"
                             " the other piece, and to any home whose walk meets the walk of this one. Once both homes publish their lines of a"
                             " pair, anyone has the key ('pzpeer key LINE LINE'): whoever is first takes what is at the puzzle address,"
                             " and what comes to it later.");
    return shown ? 0 : 1;
}
