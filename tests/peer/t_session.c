/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* SPDX-FileCopyrightText: 2026 Leonardo Boulay */
/* t_session.c - two homes run the session of a coincidence against each other, in two threads, with the real pzsign, over a channel in
 * memory and a chain in memory that checks every input of every transaction it is given (a standard P2PKH spend of an unspent output) and
 * mines a block every 200 ms, or a bitcoind in regtest (PZ_REGTEST). Each case says what it checks; the counts of the limits are checked in
 * every one. Needs PZSIGN; without it it says it was skipped. */
#include "peertest.h"
#include "chain_rpc.h"
#include "session.h"
#include <pzcore/address.h>
#include <pzcore/hash.h>
#include <pthread.h>
#include <stdatomic.h>
#include <signal.h>
#include <secp256k1_extrakeys.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static secp256k1_context *ctx;

/* ---- the chain ---- */

typedef struct {
    uint8_t txid[32], spk[BTC_SPK_MAX];
    uint32_t vout;
    uint64_t value, height;            /* 0: in the mempool */
    size_t spk_len;
    bool spent;
    uint8_t by[32];                    /* the txid of the transaction that spent it */
    uint64_t rate;                     /* the fee rate of the transaction that made it (sat/kvB; 0: given by the test) */
} utxo;

static struct {
    pthread_mutex_t mu;
    utxo u[1024];
    int n;
    struct { uint8_t txid[32], raw[BTC_TX_MAX_SIZE]; size_t len; } tx[256];   /* the transactions it took, whole (ch_spender) */
    int ntx;
    uint64_t tip;
    uint64_t mine_from;                /* the miner leaves the transactions below this rate in the mempool */
    bool stop;
} chain = {.mu = PTHREAD_MUTEX_INITIALIZER, .tip = 1000};   /* as high as a real chain: above the waits of a session, in blocks */

static utxo *find(const uint8_t txid[32], uint32_t vout)
{
    for (int i = 0; i < chain.n; i++)
        if (!memcmp(chain.u[i].txid, txid, 32) && chain.u[i].vout == vout) return &chain.u[i];
    return NULL;
}

static void add_utxo(const uint8_t txid[32], uint32_t vout, uint64_t value, const uint8_t *spk, size_t len, uint64_t height)
{
    if (chain.n == (int)(sizeof chain.u / sizeof *chain.u)) fprintf(stderr, "t_session: FAIL: the chain in memory is full\n"), exit(1);
    utxo *u = &chain.u[chain.n++];
    memcpy(u->txid, txid, 32), memcpy(u->spk, spk, len);
    u->vout = vout, u->value = value, u->spk_len = len, u->height = height, u->spent = false, u->rate = 0;
}

/* the coin of the case "an old copy of the first is mined": the transaction that spends it is renamed as soon as it is taken, as an old
 * copy of it (the same outputs, other signatures, so another txid) would be mined in its place */
static const uint8_t *g_copy;

static bool ch_take(const btc_tx *tx)
{
    uint8_t txid[32];
    btc_tx_txid(tx, txid);
    pthread_mutex_lock(&chain.mu);
    bool ok = find(txid, 0) != NULL;                            /* already there: sent by the partner */
    if (!ok) {
        uint64_t in = 0, out = 0;
        ok = true;
        for (size_t i = 0; i < tx->n_in && ok; i++) {
            const utxo *u = find(tx->in[i].prev_txid, tx->in[i].prev_vout);
            ok = u && btc_verify_p2pkh(tx, i, u->spk, u->spk_len);
            if (ok) in += u->value;
        }
        for (size_t i = 0; i < tx->n_out; i++) out += tx->out[i].value;
        ok = ok && out <= in;
        for (size_t i = 0; i < tx->n_in && ok; i++) {
            const utxo *u = find(tx->in[i].prev_txid, tx->in[i].prev_vout);
            ok = u && !u->spent;
        }
        for (size_t i = 0; i < tx->n_in && ok; i++) {
            utxo *u = find(tx->in[i].prev_txid, tx->in[i].prev_vout);
            u->spent = true, memcpy(u->by, txid, 32);
        }
        for (size_t i = 0; i < tx->n_out && ok; i++) {
            uint8_t raw[BTC_TX_MAX_SIZE];
            add_utxo(txid, (uint32_t)i, tx->out[i].value, tx->out[i].script, tx->out[i].script_len, 0);
            chain.u[chain.n - 1].rate = (in - out) * 1000 / btc_tx_serialize(tx, raw, sizeof raw);
        }
        if (ok && chain.ntx < (int)(sizeof chain.tx / sizeof *chain.tx)) {
            memcpy(chain.tx[chain.ntx].txid, txid, 32);
            chain.tx[chain.ntx].len = btc_tx_serialize(tx, chain.tx[chain.ntx].raw, BTC_TX_MAX_SIZE), chain.ntx++;
        }
        if (ok && g_copy && !memcmp(tx->in[0].prev_txid, g_copy, 32)) {
            static const uint8_t copy[32] = {0xc0, 0x9e};
            for (size_t i = 0; i < tx->n_out; i++) memcpy(find(txid, (uint32_t)i)->txid, copy, 32);
            memcpy(find(tx->in[0].prev_txid, tx->in[0].prev_vout)->by, copy, 32), g_copy = NULL;
        }
    }
    pthread_mutex_unlock(&chain.mu);
    return ok;
}

static bool ch_broadcast(void *c, const uint8_t *raw, size_t n)
{
    btc_tx tx;
    return btc_tx_parse(&tx, raw, n) && ch_take(&tx);
}

static int ch_scan(void *c, const uint8_t spk[BTC_P2PKH_LEN], payout_coin *out, int max)
{
    (void)c;
    int n = 0;
    pthread_mutex_lock(&chain.mu);
    for (int i = 0; i < chain.n && n < max; i++) {
        const utxo *u = &chain.u[i];
        if (u->spent || !u->height || u->spk_len != BTC_P2PKH_LEN || memcmp(u->spk, spk, BTC_P2PKH_LEN)) continue;
        memcpy(out[n].txid, u->txid, 32), out[n].vout = u->vout, out[n].value = u->value, n++;
    }
    pthread_mutex_unlock(&chain.mu);
    return n;
}

static int ch_conf(void *c, const uint8_t txid[32], uint32_t vout)
{
    (void)c;
    pthread_mutex_lock(&chain.mu);
    const utxo *u = find(txid, vout), *by = u && u->spent ? find(u->by, 0) : NULL;
    const int k = !u || (by && by->height) ? -1 : u->height ? (int)(chain.tip - u->height + 1) : 0;   /* spent once the spend is mined */
    pthread_mutex_unlock(&chain.mu);
    return k;
}

static uint64_t ch_height(void *c)
{
    (void)c;
    pthread_mutex_lock(&chain.mu);
    const uint64_t h = chain.tip;
    pthread_mutex_unlock(&chain.mu);
    return h;
}

/* an output looked up alone (a prize of the network file): a spend in the mempool is none, as for a node and a light chain */
static int ch_coin(void *c, const uint8_t txid[32], uint32_t vout, const uint8_t spk[BTC_P2PKH_LEN], payout_coin *out)
{
    (void)c;
    pthread_mutex_lock(&chain.mu);
    const utxo *u = find(txid, vout), *by = u && u->spent ? find(u->by, 0) : NULL;
    const bool ok = u && (!u->spent || (by && !by->height)) && u->height && u->spk_len == BTC_P2PKH_LEN && !memcmp(u->spk, spk, BTC_P2PKH_LEN);
    if (ok) memcpy(out->txid, txid, 32), out->vout = vout, out->value = u->value;
    pthread_mutex_unlock(&chain.mu);
    return ok;
}

/* the transaction, in a block, that spent an output: what a light chain proves a spend by (a node has no such call) */
static int ch_spender(void *c, const uint8_t txid[32], uint32_t vout, uint8_t *raw, size_t cap, size_t *len)
{
    (void)c;
    int got = -1;
    pthread_mutex_lock(&chain.mu);
    const utxo *u = find(txid, vout), *by = u && u->spent ? find(u->by, 0) : NULL;
    for (int i = 0; by && by->height && i < chain.ntx && got < 0; i++)
        if (!memcmp(chain.tx[i].txid, u->by, 32) && chain.tx[i].len <= cap) memcpy(raw, chain.tx[i].raw, *len = chain.tx[i].len), got = 1;
    pthread_mutex_unlock(&chain.mu);
    return got;
}

static const uint64_t g_fee[2] = {2000, 3000};               /* the two homes propose different rates: the higher is taken */
static uint64_t ch_feerate(void *c) { return g_fee[c != NULL]; }
static int ch_ready(void *c, char *why, size_t cap) { return snprintf(why, cap, "ready"), 1; }

/* a chain whose first answers about the height are lost (0): a wait must not count its blocks from there; whose scan of an address
 * fails (the answer of a node to an address with thousands of coins of dust is too long); or that stops (the height stays, and nothing
 * gets confirmed) */
typedef struct {
    session_chain in;
    int lost, slow_ms;                 /* slow_ms: the scan of the coins takes this long, and so do the answers "ready" and the fee rate */
    const uint8_t *hidden;             /* a script whose spent coins it shows unspent: servers that hide a spend */
    bool scan_fails, frozen;
    int refuse;                        /* the next sends of a second transaction it refuses (a node that is down for a moment) */
    bool stop_at_second;               /* it stops once a second transaction is sent: the home is stopped before its block */
    uint64_t fee;                      /* the rate it estimates, whatever the chain says */
    uint64_t at;
    const uint8_t *behind;             /* the txid of a coin its scan does not list yet (a chain a block behind) */
} flaky;

static int fl_scan(void *c, const uint8_t spk[BTC_P2PKH_LEN], payout_coin *out, int max)
{
    flaky *f = c;
    if (f->slow_ms) usleep((useconds_t)f->slow_ms * 1000);
    int n = f->scan_fails ? -1 : f->in.scan(f->in.ctx, spk, out, max);
    for (int i = 0; i < n; i++)
        if (f->behind && !memcmp(out[i].txid, f->behind, 32)) out[i--] = out[--n];
    return n;
}
static bool fl_broadcast(void *c, const uint8_t *raw, size_t n)
{
    flaky *f = c;
    btc_tx tx;
    const bool second = btc_tx_parse(&tx, raw, n) && tx.n_in == 2 && tx.n_out == 3;
    if (second && f->refuse > 0) return f->refuse--, false;
    if (second && f->stop_at_second) f->frozen = true;
    return f->in.broadcast(f->in.ctx, raw, n);
}
static int fl_conf(void *c, const uint8_t txid[32], uint32_t vout)
{
    flaky *f = c;
    const int k = f->in.confirmations(f->in.ctx, txid, vout);
    pthread_mutex_lock(&chain.mu);
    const utxo *u = f->hidden ? find(txid, vout) : NULL;
    const bool hide = k == -1 && u && u->spk_len == BTC_P2PKH_LEN && !memcmp(u->spk, f->hidden, BTC_P2PKH_LEN);
    pthread_mutex_unlock(&chain.mu);
    return hide ? 1 : f->frozen && k > 0 ? 0 : k;
}
static uint64_t fl_feerate(void *c)
{
    flaky *f = c;
    if (f->slow_ms) usleep((useconds_t)f->slow_ms * 1000);
    return f->fee;
}
static int fl_ready(void *c, char *why, size_t cap)
{
    flaky *f = c;
    if (f->slow_ms) usleep((useconds_t)f->slow_ms * 1000);
    return snprintf(why, cap, "ready"), 1;
}
static int fl_spender(void *c, const uint8_t txid[32], uint32_t vout, uint8_t *raw, size_t cap, size_t *len)
{
    return ((flaky *)c)->in.spender(((flaky *)c)->in.ctx, txid, vout, raw, cap, len);
}
static uint64_t fl_height(void *c)
{
    flaky *f = c;
    if (f->lost > 0) return f->lost--, 0;
    const uint64_t h = f->in.height(f->in.ctx);
    if (f->frozen && !f->at) f->at = h;
    return f->frozen ? f->at : h;
}
static int fl_coin(void *c, const uint8_t txid[32], uint32_t vout, const uint8_t spk[BTC_P2PKH_LEN], payout_coin *out)
{
    return ((flaky *)c)->in.coin(((flaky *)c)->in.ctx, txid, vout, spk, out);
}

/* ---- or a bitcoind on regtest (PZ_REGTEST=host:port:user:password): the same cases on a real node, through chain_rpc ---- */

static bool regtest;
static struct {
    char host[64], user[64], pass[64];
    unsigned port;
} node;
static char mine_addr[100];

static bool rpc_client(btc_rpc *c)
{
    return btc_rpc_init(c, node.host, node.port, node.user, node.pass) && (c->timeout_ms = 60000, true);
}

static void addr_of(const uint8_t spk[BTC_P2PKH_LEN], char *out, size_t cap)
{
    uint8_t payload[21] = {0x6f};
    CHECK(btc_script_is_p2pkh(spk, BTC_P2PKH_LEN, payload + 1) && pz_base58check_encode(payload, 21, out, cap) > 0);
}

/* a call of the test to the node, its parameters as the JSON text of an array; a result that is a string goes to out (cap bytes) */
static bool node_call(btc_rpc *c, const char *method, const char *params, char *out, size_t cap)
{
    json_w w;
    json_doc d;
    const json_val *res;
    jw_init(&w), jw_raw(&w, params, strlen(params));
    if (!btc_rpc_call(c, method, &w, &d, &res)) return false;
    if (out) snprintf(out, cap, "%s", json_str(res) ? json_str(res) : "");
    json_free(&d);
    return true;
}

static void mine(btc_rpc *c, unsigned blocks)
{
    char params[160];
    snprintf(params, sizeof params, "[%u,\"%s\"]", blocks, mine_addr);
    CHECK(node_call(c, "generatetoaddress", params, NULL, 0));
}

/* the confirmed value at a P2PKH script */
static uint64_t balance(const uint8_t spk[BTC_P2PKH_LEN])
{
    uint64_t v = 0;
    if (regtest) {
        btc_rpc c;
        chain_rpc cr = {.rpc = &c, .chain = BTC_REGTEST};
        payout_coin coins[64];
        CHECK(rpc_client(&c));
        mine(&c, 1);                                            /* what is in the mempool, confirmed first */
        const session_chain ch = chain_rpc_iface(&cr);
        const int n = ch.scan(ch.ctx, spk, coins, 64);
        for (int i = 0; i < n; i++) v += coins[i].value;
        btc_rpc_done(&c);
        return v;
    }
    pthread_mutex_lock(&chain.mu);
    for (int j = 0; j < chain.n; j++)
        if (!chain.u[j].spent && chain.u[j].spk_len == BTC_P2PKH_LEN && !memcmp(chain.u[j].spk, spk, BTC_P2PKH_LEN)) v += chain.u[j].value;
    pthread_mutex_unlock(&chain.mu);
    return v;
}

static void fund(const uint8_t spk[BTC_P2PKH_LEN], const uint8_t txid_seed[32])
{
    if (regtest) {
        btc_rpc c;
        char addr[64], params[100];
        CHECK(rpc_client(&c) && strcpy(c.wallet, "/wallet/pz"));
        addr_of(spk, addr, sizeof addr);
        snprintf(params, sizeof params, "[\"%s\",1.00000000]", addr);
        CHECK(node_call(&c, "sendtoaddress", params, NULL, 0));
        /* until the coin is in a block: the block of the miner of this test, made before the transaction came, can take the place of
         * the one mined here, and the coin then waits for the next (the session would find the address empty) */
        chain_rpc cr = {.rpc = &c, .chain = BTC_REGTEST};
        const session_chain ch = chain_rpc_iface(&cr);
        payout_coin pc[2];
        int there = 0;
        for (int k = 0; k < 20 && there < 1; k++) mine(&c, 1), there = ch.scan(ch.ctx, spk, pc, 2);
        CHECK(there == 1);
        btc_rpc_done(&c);
        return;
    }
    pthread_mutex_lock(&chain.mu);
    add_utxo(txid_seed, 0, 100000000, spk, BTC_P2PKH_LEN, chain.tip);
    pthread_mutex_unlock(&chain.mu);
}

static void *miner(void *arg)
{
    (void)arg;
    btc_rpc c;
    if (regtest) CHECK(rpc_client(&c));
    for (;;) {
        usleep(regtest ? 1000000 : 200000);
        if (regtest) {
            pthread_mutex_lock(&chain.mu);
            const bool stop = chain.stop;
            pthread_mutex_unlock(&chain.mu);
            if (stop) return NULL;
            mine(&c, 1);
            continue;
        }
        pthread_mutex_lock(&chain.mu);
        const bool stop = chain.stop;
        chain.tip++;
        for (int i = 0; i < chain.n; i++)
            if (!chain.u[i].height && chain.u[i].rate >= chain.mine_from) chain.u[i].height = chain.tip;
        pthread_mutex_unlock(&chain.mu);
        if (stop) return NULL;
    }
}

/* ---- the channel: two queues ---- */

typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    uint8_t *msg[4096];
    size_t len[4096];
    int head, tail;
    bool pump;                         /* the sender keeps the channel alive and says nothing else: an S_ALIVE every 100 ms when it is empty */
} queue;

/* what an end does to its own messages of the second signing (the counts of the first tell which one is the last): sends it, drops it (and
 * its S_SIGNED), drops it and keeps the channel alive forever, aborts instead, damages it, or sends it and then garbage and an abort */
enum { LAST_SENT, LAST_DROPPED, LAST_PUMP, LAST_ABORT, LAST_DAMAGED, LAST_JUNK };

typedef struct {
    queue *in, *out;
    int last_b;                        /* LAST_*: the last signing message of the second transaction */
    bool hold_a;                       /* S keeps the signatures of the first transaction to itself: its last signing message and its
                                        * S_SIGNED are not sent (the count of the first signing, g_msgs_a, tells which is the last) */
    int plans, msgs_a, msgs, alives;
} end;

static int g_msgs_a;                   /* the signing messages S sends in a signing, as counted in a case that ran both signings */

static void q_put(queue *q, const uint8_t *m, size_t len)
{
    pthread_mutex_lock(&q->mu);
    q->msg[q->tail % 4096] = malloc(len), memcpy(q->msg[q->tail % 4096], m, len), q->len[q->tail % 4096] = len, q->tail++;
    pthread_cond_signal(&q->cv);
    pthread_mutex_unlock(&q->mu);
}

static bool q_send(void *c, const uint8_t *m, size_t len)
{
    end *e = c;
    if (len >= 1 && m[0] == S_ALIVE) e->alives++;
    if (len >= 1 && (m[0] == S_PLAN || m[0] == S_SIGNER)) q_put(e->out, (const uint8_t[]){S_ALIVE}, 1);   /* the reader must skip it */
    bool last = false;                                          /* the last signing message of a signing: the count of the first tells */
    if (len >= 1 && m[0] == S_PLAN) {
        if (++e->plans == 2) e->msgs_a = e->msgs;              /* the second plan: the first signing is over, its messages counted */
        e->msgs = 0;
    } else if (len >= 2 && m[0] == S_SIGNER && m[1] == 0) last = ++e->msgs == (e->plans == 2 ? e->msgs_a : g_msgs_a);
    if (e->hold_a && e->plans == 1 && len >= 1 && ((m[0] == S_SIGNER && last) || m[0] == S_SIGNED)) return true;   /* kept to itself */
    if (e->last_b != LAST_SENT && len >= 1) {
        if (m[0] == S_SIGNER && len >= 2 && m[1] == 0) {
            if (last && e->plans == 2) {                        /* the same count as the first signing: the last one */
                if (e->last_b == LAST_DROPPED) return true;
                if (e->last_b == LAST_PUMP) {
                    pthread_mutex_lock(&e->out->mu);
                    e->out->pump = true;
                    pthread_cond_signal(&e->out->cv);
                    pthread_mutex_unlock(&e->out->mu);
                    return true;
                }
                if (e->last_b == LAST_ABORT) return q_put(e->out, (const uint8_t[]){S_ABORT, 'n', 'o'}, 3), true;
                if (e->last_b == LAST_JUNK)
                    return q_put(e->out, m, len), q_put(e->out, (const uint8_t[]){0xee, 0xde, 0xad}, 3),   /* of no type */
                           q_put(e->out, (const uint8_t[]){S_ABORT, 'n', 'o'}, 3), true;
                uint8_t *bad = malloc(len);
                memcpy(bad, m, len), bad[len - 1] ^= 1;
                q_put(e->out, bad, len);
                return free(bad), true;
            }
        } else if (m[0] == S_SIGNED && e->plans == 2 && (e->last_b == LAST_DROPPED || e->last_b == LAST_PUMP)) return true;
    }
    q_put(e->out, m, len);
    return true;
}

static bool q_recv(void *c, uint8_t *m, size_t cap, size_t *len, int timeout_ms)
{
    queue *q = ((end *)c)->in;
    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += timeout_ms / 1000, until.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
    if (until.tv_nsec >= 1000000000L) until.tv_sec++, until.tv_nsec -= 1000000000L;
    pthread_mutex_lock(&q->mu);
    while (q->head == q->tail) {
        if (q->pump) {
            pthread_mutex_unlock(&q->mu);
            usleep(100000);
            return m[0] = S_ALIVE, *len = 1, true;
        }
        if (pthread_cond_timedwait(&q->cv, &q->mu, &until) != 0) {
            pthread_mutex_unlock(&q->mu);
            return false;
        }
    }
    uint8_t *p = q->msg[q->head % 4096];
    const size_t n = q->len[q->head % 4096];
    q->head++;
    pthread_mutex_unlock(&q->mu);
    const bool ok = n <= cap;
    if (ok) memcpy(m, p, n), *len = n;
    free(p);
    return ok;
}

/* the messages nobody read (the end of a session that stopped early) */
static void q_drain(queue *q)
{
    for (; q->head != q->tail; q->head++) free(q->msg[q->head % 4096]);
}

/* ---- the files of a case: a folder of its own ---- */

static char g_dir[64];
static const char *g_case = "";                               /* the running case, for the watchdog */

/* a case that hangs fails with its name, instead of holding the run until the CI stops it */
static void watchdog(int sig)
{
    static const char m[] = "t_session: FAIL: still running after 5 minutes: ";
    (void)sig;
    (void)!write(2, m, sizeof m - 1), (void)!write(2, g_case, strlen(g_case)), (void)!write(2, "\n", 1);
    _exit(1);
}

static void watch(const char *name) { g_case = name, alarm(300); }

static const char *in_dir(const char *name, char *out, size_t cap)
{
    snprintf(out, cap, "%s/%s", g_dir, name);
    return out;
}

static void write_script(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    CHECK(f && fputs(text, f) >= 0);
    if (f) fclose(f);
    CHECK(chmod(path, 0700) == 0);
}

/* a line of a file of the limit: key, its count, and the time of its first failure (0: none) */
static void add_line(const char *path, const uint8_t key[32], unsigned count, long long since)
{
    char hex[65];
    FILE *f = fopen(path, "a");
    pt_hex(key, 32, hex);
    CHECK(f && (since ? fprintf(f, "%s %u %lld\n", hex, count, since) : fprintf(f, "%s %u\n", hex, count)) > 0);
    if (f) fclose(f);
}

/* the failures that a file of the limit counts for key (0 when it has no line for it) */
static unsigned fails_of(const char *path, const uint8_t key[32])
{
    char want[65], hex[80], line[200];
    unsigned v, n = 0;
    pt_hex(key, 32, want);
    FILE *f = fopen(path, "r");
    while (f && fgets(line, sizeof line, f))
        if (sscanf(line, "%79s %u", hex, &v) == 2 && !strcmp(hex, want)) n = v;
    if (f) fclose(f);
    return n;
}

/* ---- the two homes ---- */

static void hashed(const char *s, uint8_t out[32]) { pz_sha256((const uint8_t *)s, strlen(s), out); }

typedef struct {
    session_cfg cfg;
    secp256k1_keypair id;
    session_result res;
    char why[300];
} home;

/* the partner of a home proved its distance */
static bool on_proved(void *user) { return *(bool *)user = true; }

static void *run_home(void *arg)
{
    home *h = arg;
    h->res = session_run(&h->cfg, h->why, sizeof h->why);
    return NULL;
}

static void p2pkh_of(const uint8_t sec[32], uint8_t spk[BTC_P2PKH_LEN])
{
    secp256k1_pubkey p;
    uint8_t pub[33], h[20];
    size_t n = 33;
    CHECK(secp256k1_ec_pubkey_create(ctx, &p, sec) && secp256k1_ec_pubkey_serialize(ctx, pub, &n, &p, SECP256K1_EC_COMPRESSED));
    pz_hash160(pub, 33, h);
    btc_script_p2pkh(h, spk);
}

enum { PAYOUT, CANCEL, NOTHING, FIRST, TAKEN, OTHER, COINS, TWICE, REORG };   /* what the chain must show at the end (FIRST: the first
                                                  * transaction alone; TAKEN: the prize spent by someone else before; COINS: the payout, and
                                                  * the coin that came after it at the address, F's cancel having voided the second of its
                                                  * payout; TWICE: the payout, and the payout of a coin that came after it; REORG: neither
                                                  * transaction of the pair, which a reorganization left out) */

typedef struct {
    const char *name;
    int expect;
    int s_last, f_last;               /* LAST_*: what S and F do to their last message of the second signing */
    uint64_t fee;                     /* the fee rate the chains of both homes estimate (0: the usual) */
    uint64_t fee_far;                 /* the fee rate the chain of home 1 estimates, home 0's the usual */
    bool unproved;                    /* the session ends before the proofs */
    int lost_heights;                 /* answers about the height each chain loses at first */
    unsigned limit[2];                /* failures already counted on the network by home 0, and for the pair by home 1 */
    bool limit_old;                   /* those on the network, and the payouts, were counted from 31 days ago: they are forgotten */
    unsigned limit_ever;              /* failures already counted by home 0 on the network in all, which are never forgotten */
    unsigned pays;                    /* payouts that did not pay already counted by home 0 on the network in 30 days */
    unsigned fails_F, fails_S;        /* the failed signings F and S count in the case (F, which plays P2, counts none: session.c) */
    const char *bin[2];               /* the pzsign of each home (NULL: the real one) */
    const char *why;                  /* in the reason of both homes, when not NULL */
    bool scan_fails;                  /* the scan of the puzzle address fails: the prize of the network file is given */
    bool frozen;                      /* the chain stops, and a wait gives up after a while of block_ms per block */
    int slow_ms;                      /* F's scans take this long, more than the partner waits for a message (6 s) */
    bool silent0;                     /* the pzsign of home 0 sends nothing: home 1, which never heard it, counts no failure */
    int block_ms;
    bool taken;                       /* the prize was taken before the session: the address is empty */
    bool dust_left;                   /* but for three coins of dust, which no payout takes */
    bool solved;                      /* the key of the puzzle is public: an address with nothing to pay is only that */
    bool foreign;                     /* F gives, as the second of an earlier payout of the pair, that of another pair */
    bool hidden;                      /* the chains show F's tiny coin unspent once it is spent: servers that hide a spend */
    bool reorg;                       /* once the second waits in the mempool a reorganization leaves the first out for good */
    bool other;                       /* another pair's first transaction takes the prize output of this pair's first */
    bool copy;                        /* an old copy of the first transaction, with other signatures, is mined in its place */
    bool node;                        /* a chain of a node of its own (an empty scan is the truth), not of servers */
    int refuse_s;                     /* the sends of the second transaction S's chain refuses */
    int cancel_blocks;                /* the blocks F waits before its cancel (0: 3) */
    bool restart_s;                   /* S's chain stops once S sends the second: then a later session, the chain back, settles it */
    bool again;                       /* then a later session of the pair */
    bool f_forgets;                   /* F loses its record of the payout before it */
    bool f_moves;                     /* and has another payout address in it */
    bool spend_payouts;               /* both homes spend their payout before it */
    bool spend_author;                /* and the output of the author is spent too */
    bool coin_again;                  /* a coin of 1 BTC comes to the puzzle address before it, which pays it out */
    bool hold_again;                  /* and S keeps the second of that payout and its last message */
    bool held_first;                  /* S keeps the signatures of the first transaction to itself and sends it alone: F's signing failed, and
                                       * F watches the coin; the later session (again) finds it spent, counts the try, and pays out */
    bool dust;                        /* twelve coins too small for any payout come to the puzzle address before it */
    bool behind;                      /* a coin of half a BTC came to the puzzle address that home 0's chain does not show yet */
    bool tiny_dust;                   /* F's coin key holds a tiny coin of an earlier try and 15 coins of dust, each output 1 of a
                                       * transaction whose output 0 is spent in a block */
    bool rise;                        /* the chain takes no rate below 50 sat/vB once the first is in a block, until the later session:
                                       * the second waits */
    bool memory;                      /* only on the chain in memory, not on a node */
} tcase;

/* another pair of the same puzzle, whose key the test knows: once this pair's first transaction is in a block, its own first transaction
 * spends the prize output back to the puzzle address, before this pair's second gets there; or (rise) the chain takes no rate below 50
 * sat/vB from then on, and the second waits in the mempool */
typedef struct { const uint8_t *coin, *spk, *k; atomic_bool done; bool rise, reorg; } other_arg;
static void *other_pair(void *arg)
{
    other_arg *a = arg;
    uint8_t first[32];
    for (bool in = false; !in; usleep(2000)) {
        if (atomic_load(&a->done)) return NULL;                 /* the sessions ended before this pair's first was in a block */
        pthread_mutex_lock(&chain.mu);
        const utxo *c = find(a->coin, 0), *f = c && c->spent ? find(c->by, 0) : NULL;
        if ((in = f && f->height)) memcpy(first, c->by, 32), chain.mine_from = a->rise || a->reorg ? 50000 : 0;
        pthread_mutex_unlock(&chain.mu);
    }
    if (a->rise) return NULL;
    /* reorg: the second waits in the mempool, then the block of the first loses to one in which another transaction has the coin of the
     * puzzle: the chain knows neither the first nor the second any more, as a node after such a reorganization */
    for (bool out = false; a->reorg && !out; usleep(2000)) {
        if (atomic_load(&a->done)) return NULL;
        pthread_mutex_lock(&chain.mu);
        const utxo *p = find(first, 0);
        if ((out = p && p->spent)) {
            uint8_t second[32];
            memcpy(second, p->by, 32);
            for (int i = 0; i < chain.n; i++)
                if (!memcmp(chain.u[i].txid, first, 32) || !memcmp(chain.u[i].txid, second, 32)) chain.u[i--] = chain.u[--chain.n];
            utxo *c = find(a->coin, 0);
            memset(c->by, 0x9e, 32), add_utxo(c->by, 0, 1, (const uint8_t[]){0x6a}, 1, chain.tip);
            chain.mine_from = 0;
        }
        pthread_mutex_unlock(&chain.mu);
    }
    if (a->reorg) return NULL;
    pthread_mutex_lock(&chain.mu);
    const uint64_t v = find(first, 0)->value;
    pthread_mutex_unlock(&chain.mu);
    btc_tx t;
    btc_tx_init(&t);
    CHECK(btc_tx_add_in(&t, first, 0, BTC_SEQUENCE_FINAL) && btc_tx_add_out(&t, v - 2000, a->spk, BTC_P2PKH_LEN) && btc_sign_p2pkh(&t, 0, a->k));
    CHECK(ch_take(&t));
    return NULL;
}

/* each home spends its output of the second transaction (to its own address again), mined at the next block; with author, the output of
 * the author is spent too, by a transaction of its own */
static void spend_payouts(const session_paid *p, const home h[2], const char *label, bool author)
{
    btc_tx b, t;
    uint8_t bid[32];
    CHECK(btc_tx_parse(&b, p->second, p->second_len) && btc_tx_txid(&b, bid));
    for (uint32_t v = 0; v < 2; v++) {
        const int i = !memcmp(b.out[v].script, h[0].cfg.pay_spk, BTC_P2PKH_LEN) ? 0 : 1;
        uint8_t ps[32];
        char l[160];
        snprintf(l, sizeof l, "%s pay %d", label, i), hashed(l, ps);
        btc_tx_init(&t);
        CHECK(btc_tx_add_in(&t, bid, v, BTC_SEQUENCE_FINAL) && btc_tx_add_out(&t, b.out[v].value - 1000, h[i].cfg.pay_spk, BTC_P2PKH_LEN) &&
              btc_sign_p2pkh(&t, 0, ps) && ch_take(&t));
    }
    pthread_mutex_lock(&chain.mu);
    utxo *u = find(bid, 2);
    if (author) u->spent = true, memset(u->by, 0xa7, 32), add_utxo(u->by, 0, 1, (const uint8_t[]){0x6a}, 1, chain.tip);
    pthread_mutex_unlock(&chain.mu);
    usleep(500000);                                             /* mined */
}

/* a puzzle, its coin on the chain, two homes whose records meet on the same point; then the session of both */
static void run_case(const tcase *tc, const char *bin)
{
    /* on a node that keeps its chain the keys are new at every run: coins left by an earlier run would change the first transaction (and
     * the count of messages some cases rely on) */
    char label[96];
    snprintf(label, sizeof label, "%s %ld", tc->name, regtest ? (long)time(NULL) : 0L);
    static record_net net;
    uint8_t base[32] = {0}, k[32], x[32] = {0}, hb[32], p33[33];
    base[23] = 0x80;
    hashed(label, hb);
    memcpy(x + 16, hb, 16);
    memcpy(k, x, 32);
    CHECK(secp256k1_ec_seckey_tweak_add(ctx, k, base));
    secp256k1_pubkey P;
    size_t n = 33;
    CHECK(secp256k1_ec_pubkey_create(ctx, &P, k) && secp256k1_ec_pubkey_serialize(ctx, p33, &n, &P, SECP256K1_EC_COMPRESSED));
    const uint8_t fp[32] = {0x5e};
    CHECK(record_net_init(ctx, &net, fp, 0, p33, base));
    uint8_t puzzle_spk[BTC_P2PKH_LEN], coin_txid[32];
    p2pkh_of(k, puzzle_spk);
    hashed(label, coin_txid);
    fund(puzzle_spk, coin_txid);                                /* 1 BTC on the puzzle address */
    if (tc->taken) {                                            /* spent in a block by someone else, before the session */
        pthread_mutex_lock(&chain.mu);
        utxo *u = find(coin_txid, 0);
        if (u) u->spent = true, memset(u->by, 0x99, 32), add_utxo(u->by, 0, 1, (const uint8_t[]){0x6a}, 1, chain.tip);
        for (uint32_t j = 1; tc->dust_left && j <= 3; j++) add_utxo(coin_txid, j, 600, puzzle_spk, BTC_P2PKH_LEN, chain.tip);
        pthread_mutex_unlock(&chain.mu);
    }
    /* the pair: a tame point d_a*G and a wild one Q' + d_b*G, with d_a = x + d_b */
    uint8_t d[2][32], c[33];
    hashed("wild distance", d[1]), d[1][0] = 0;
    memcpy(d[0], d[1], 32);
    CHECK(secp256k1_ec_seckey_tweak_add(ctx, d[0], x));
    record r[2] = {{.t = 0}, {.t = 1}};
    secp256k1_pubkey R;
    n = 33;
    CHECK(secp256k1_ec_pubkey_create(ctx, &R, d[0]) && secp256k1_ec_pubkey_serialize(ctx, c, &n, &R, SECP256K1_EC_COMPRESSED));
    if (c[0] == 3) {
        r[0].t = 0, r[1].t = -1;
        CHECK(secp256k1_ec_seckey_negate(ctx, d[0]) && secp256k1_ec_seckey_negate(ctx, d[1]));
    }
    home h[2];
    queue q[2] = {{.mu = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER}, {.mu = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER}};
    end e[2] = {{.in = &q[0], .out = &q[1]}, {.in = &q[1], .out = &q[0]}};
    session_chan chan[2];
    flaky chn[2];
    btc_rpc rpcs[2];
    chain_rpc crpc[2];
    session_limit lim[2];
    session_paid paid[2];
    memset(paid, 0, sizeof paid);
    bool proved[2] = {false, false};
    char limpath[2][96];
    uint8_t xo[2][32];
    for (int i = 0; i < 2; i++) {
        uint8_t sec[32];
        char l[128];
        secp256k1_xonly_pubkey xpk;
        snprintf(l, sizeof l, "%s home %d", label, i), hashed(l, sec);
        CHECK(secp256k1_keypair_create(ctx, &h[i].id, sec) && secp256k1_keypair_xonly_pub(ctx, &xpk, NULL, &h[i].id));
        CHECK(secp256k1_xonly_pubkey_serialize(ctx, xo[i], &xpk));
        memcpy(r[i].x, c + 1, 32), memcpy(r[i].owner, xo[i], 32), r[i].dp = net.dpbits;
    }
    record pair[2];
    CHECK(pieces_order(&r[0], &r[1], pair));
    uint8_t fm[11 + 64], own[32], paid_key[32], ever[2][32], pays[2][32];   /* the keys of the pair in the files of the limit: its point, the same for both; */
    memcpy(fm, "pznet1/fail", 11), memcpy(fm + 11, net.fp, 32), memcpy(fm + 43, r[0].x, 32);
    pz_sha256(fm, sizeof fm, own);
    memcpy(fm, "pznet1/paid", 11);
    pz_sha256(fm, sizeof fm, paid_key);
    for (int i = 0; i < 2; i++) {                               /* and each home on the network, in total */
        memcpy(fm, "pznet1/ever", 11), memcpy(fm + 43, xo[i], 32);
        pz_sha256(fm, sizeof fm, ever[i]);
        memcpy(fm, "pznet1/pays", 11);
        pz_sha256(fm, sizeof fm, pays[i]);
    }
    const int F_home = !memcmp(pair[pieces_party_f(&net, pair)].owner, xo[0], 32) ? 0 : 1, S_home = 1 - F_home;
    for (int i = 0; i < 2; i++) {
        session_cfg *g = &h[i].cfg;
        memset(g, 0, sizeof *g);
        g->ctx = ctx, g->net = &net, g->identity = &h[i].id;
        memcpy(g->base, base, 32), memcpy(g->pubkey33, p33, 33), g->solved = tc->solved;
        g->mine = r[i], g->theirs = r[1 - i];
        memcpy(g->d, d[i], 32);
        char l[128];
        snprintf(l, sizeof l, "%s coin %d", label, i), hashed(l, g->coin_sec);
        snprintf(l, sizeof l, "%s pay %d", label, i);
        uint8_t ps[32];
        hashed(l, ps);
        p2pkh_of(ps, g->pay_spk), g->pay_len = BTC_P2PKH_LEN;
        g->max_feerate = 200000, g->pzsign = tc->bin[i] ? tc->bin[i] : bin;
        g->min_feerate = tc->dust || tc->tiny_dust ? 20000 : 0;   /* the lowest rate of pzpeer (else that of the chain) */
        chan[i] = (session_chan){&e[i], q_send, q_recv};
        if (regtest) {                                          /* each home its own client of the node */
            CHECK(rpc_client(&rpcs[i]));
            crpc[i] = (chain_rpc){.rpc = &rpcs[i], .chain = BTC_REGTEST};
            chn[i].in = chain_rpc_iface(&crpc[i]);
        } else chn[i].in = (session_chain){i ? (void *)1 : NULL, ch_scan, ch_broadcast, ch_conf, ch_height, ch_feerate, ch_coin, ch_ready, true,
                                           tc->node ? NULL : ch_spender};   /* a node has no call for the spender of an output */
        chn[i].lost = tc->lost_heights, chn[i].frozen = tc->frozen, chn[i].scan_fails = tc->scan_fails, chn[i].at = 0, chn[i].behind = NULL;
        chn[i].refuse = i == S_home ? tc->refuse_s : 0, chn[i].stop_at_second = i == S_home && tc->restart_s;
        chn[i].fee = i && tc->fee_far ? tc->fee_far : tc->fee ? tc->fee : g_fee[i];   /* the rates of the case, also on a node */
        chn[i].slow_ms = i == F_home ? tc->slow_ms : 0, chn[i].hidden = NULL;
        g->paid = &paid[i];
        g->block_ms = i == S_home && tc->restart_s ? 10 : tc->block_ms;   /* a stopped chain ends S's waits soon */
        if (!tc->taken) {                                       /* the prize, as a line of the network file gives it */
            payout_coin pc[64];
            CHECK(chn[i].in.scan(chn[i].in.ctx, puzzle_spk, pc, 64) == 1);
            g->prize_coins[0] = pc[0], g->nprize_coins = 1;
        }
        g->chan = &chan[i];
        g->timeout_ms = 6000, g->poll_ms = 50, g->cancel_blocks = tc->cancel_blocks ? tc->cancel_blocks : 3, g->alive_ms = 1;
        /* each home its limit, in a file of the case */
        snprintf(l, sizeof l, "limit%d", i);
        in_dir(l, limpath[i], sizeof limpath[i]);
        remove(limpath[i]);
        lim[i] = (session_limit){.path = limpath[i], .max = 10, .point_max = 3, .ever_max = 64, .pay_max = 5, .pay_ever_max = 10};
        pthread_mutex_init(&lim[i].mu, NULL);
        g->limit = &lim[i], g->on_proved = on_proved, g->user = &proved[i];
        /* the network with the time of its first failure; the others without one */
        if (!i && tc->limit[0]) add_line(limpath[0], net.fp, tc->limit[0], (long long)time(NULL) - (tc->limit_old ? 31 * 86400LL : 0));
        if (i && tc->limit[1]) add_line(limpath[1], own, tc->limit[1], 0);
        if (!i && tc->limit_ever) add_line(limpath[0], ever[0], tc->limit_ever, 0);
        if (!i && tc->pays) add_line(limpath[0], pays[0], tc->pays, (long long)time(NULL) - (tc->limit_old ? 31 * 86400LL : 0));
    }
    uint8_t behind[32];
    char bl[128];
    snprintf(bl, sizeof bl, "%s behind", label), hashed(bl, behind);
    pthread_mutex_lock(&chain.mu);
    if (tc->behind) add_utxo(behind, 0, 50000000, puzzle_spk, BTC_P2PKH_LEN, chain.tip), chn[0].behind = behind;
    if (tc->tiny_dust) {                                        /* their outputs 0 spent by one transaction, in a block */
        uint8_t coin_spk[BTC_P2PKH_LEN], by[32];
        p2pkh_of(h[F_home].cfg.coin_sec, coin_spk);
        snprintf(bl, sizeof bl, "%s spends the dust", label), hashed(bl, by);
        add_utxo(by, 0, 1, (const uint8_t[]){0x6a}, 1, chain.tip);
        for (int j = 0; j < 16; j++) {
            uint8_t id[32];
            snprintf(bl, sizeof bl, "%s dust %d", label, j), hashed(bl, id);
            add_utxo(id, 0, 1000, (const uint8_t[]){0x6a}, 1, chain.tip);
            chain.u[chain.n - 1].spent = true, memcpy(chain.u[chain.n - 1].by, by, 32);
            add_utxo(id, 1, j ? BTC_DUST : 10000, coin_spk, BTC_P2PKH_LEN, chain.tip);
        }
    }
    pthread_mutex_unlock(&chain.mu);
    uint8_t f_coin[BTC_P2PKH_LEN];
    p2pkh_of(h[F_home].cfg.coin_sec, f_coin);
    if (tc->foreign) {                                          /* signed by the key of the puzzle, as the second of every pair is */
        uint8_t other_first[32], sec[32], spk[BTC_P2PKH_LEN];
        btc_tx t;
        hashed("the first of another pair", other_first), hashed("a home of another pair", sec), p2pkh_of(sec, spk);
        btc_tx_init(&t);
        CHECK(btc_tx_add_in(&t, other_first, 0, BTC_SEQUENCE_FINAL) && btc_tx_add_in(&t, other_first, 1, BTC_SEQUENCE_FINAL));
        for (int o = 0; o < 3; o++) CHECK(btc_tx_add_out(&t, 30000000, spk, BTC_P2PKH_LEN));
        CHECK(btc_sign_p2pkh(&t, 0, k) && btc_sign_p2pkh(&t, 1, h[F_home].cfg.coin_sec));
        paid[F_home].second_len = btc_tx_serialize(&t, paid[F_home].second, sizeof paid[F_home].second);
        memcpy(paid[F_home].first, other_first, 32);
    }
    session_chain ifc[2];
    for (int i = 0; i < 2; i++) {
        if (tc->hidden) chn[i].hidden = f_coin;
        ifc[i] = (session_chain){&chn[i], fl_scan, fl_broadcast, fl_conf, fl_height, fl_feerate, fl_coin, fl_ready, !tc->node,
                                 chn[i].in.spender ? fl_spender : NULL};
        h[i].cfg.chain = &ifc[i];
    }
    e[S_home].last_b = tc->s_last, e[F_home].last_b = tc->f_last, e[S_home].hold_a = tc->held_first;
    if (tc->held_first) CHECK(g_msgs_a > 0);                    /* a case that ran both signings came first */
    pthread_t th[2], ot;
    other_arg oa = {coin_txid, puzzle_spk, k, false, tc->rise, tc->reorg};
    if (tc->other || tc->rise || tc->reorg) pthread_create(&ot, NULL, other_pair, &oa);
    if (tc->copy) g_copy = coin_txid;
    for (int i = 0; i < 2; i++) pthread_create(&th[i], NULL, run_home, &h[i]);
    for (int i = 0; i < 2; i++) pthread_join(th[i], NULL);
    if (tc->other || tc->rise || tc->reorg) atomic_store(&oa.done, true), pthread_join(ot, NULL);
    g_copy = NULL;
    q_drain(&q[0]), q_drain(&q[1]);
    static const char *const RES[] = {"paid", "cancelled", "failed", "nothing to pay"};
    printf("  %s: F %s (%s), S %s (%s)\n", tc->name, RES[h[F_home].res], h[F_home].why, RES[h[S_home].res], h[S_home].why);
    if (tc->other) {                                            /* nothing was paid: no payout is recorded */
        for (int i = 0; i < 2; i++) CHECK(h[i].res == SESSION_FAILED && !paid[i].paid_at && strstr(h[i].why, "not by the second"));
    } else if (tc->taken) {                                     /* taken for gone only on a node: servers may hide the coins */
        const char *w = tc->solved ? "nothing is paid" : tc->node ? "it has been taken" : "may be hiding it";
        for (int i = 0; i < 2; i++) {
            if (tc->foreign && i == F_home) continue;           /* the home that gave the second of another pair: its record is its own doing */
            CHECK(h[i].res == (tc->node || tc->solved ? SESSION_EMPTY : SESSION_FAILED) && !paid[i].paid_at && !paid[i].second_len);
            CHECK(strstr(h[i].why, w) != NULL);
        }
    } else if (tc->reorg) {                                     /* neither home takes the pair for paid */
        for (int i = 0; i < 2; i++) CHECK(h[i].res == SESSION_FAILED && !paid[i].paid_at && strstr(h[i].why, "not by the second"));
    }
    if (tc->held_first) {                                       /* F got no signatures and watches the coin; S holds the first, sent */
        CHECK(h[F_home].res == SESSION_FAILED && h[S_home].res == SESSION_FAILED && strstr(h[F_home].why, "signature of the first"));
        CHECK(paid[F_home].watching && !paid[S_home].watching && !memcmp(paid[F_home].watch, coin_txid, 32));
        CHECK(fails_of(limpath[F_home], paid_key) == 0 && fails_of(limpath[S_home], paid_key) == 1);   /* not counted by F yet */
        e[S_home].hold_a = false;
        for (int i = 0; i < 2; i++) e[i].plans = e[i].msgs = 0;
    }
    if (e[S_home].plans == 2 && e[S_home].msgs_a > 0) g_msgs_a = e[S_home].msgs_a;
    if (tc->again) {                                            /* a later session of the pair */
        chn[S_home].frozen = chn[S_home].stop_at_second = false, chn[S_home].at = 0, h[S_home].cfg.block_ms = tc->block_ms;
        if (tc->f_forgets) memset(&paid[F_home], 0, sizeof paid[F_home]);
        uint8_t was[BTC_P2PKH_LEN], ps[32], after[32];
        memcpy(was, h[F_home].cfg.pay_spk, sizeof was);
        if (tc->f_moves) hashed("another payout address", ps), p2pkh_of(ps, h[F_home].cfg.pay_spk);
        if (tc->spend_payouts) spend_payouts(&paid[0], h, label, tc->spend_author);
        char al[128];
        snprintf(al, sizeof al, "%s after", label), hashed(al, after);
        if (tc->coin_again) fund(puzzle_spk, after);
        pthread_mutex_lock(&chain.mu);                          /* 108 000 satoshis in all, none worth an input of a payout */
        for (uint32_t j = 0; tc->dust && j < 12; j++) add_utxo(after, j, 9000, puzzle_spk, BTC_P2PKH_LEN, chain.tip);
        pthread_mutex_unlock(&chain.mu);
        if (tc->hold_again) e[S_home].last_b = LAST_DROPPED, e[S_home].plans = e[S_home].msgs = 0, chn[S_home].refuse = 1000;
        if (tc->rise) pthread_mutex_lock(&chain.mu), chain.mine_from = 0, pthread_mutex_unlock(&chain.mu);   /* the rates fall */
        for (int i = 0; i < 2; i++) pthread_create(&th[i], NULL, run_home, &h[i]);
        for (int i = 0; i < 2; i++) pthread_join(th[i], NULL);
        q_drain(&q[0]), q_drain(&q[1]);
        printf("  %s, again: F %s (%s), S %s (%s)\n", tc->name, RES[h[F_home].res], h[F_home].why, RES[h[S_home].res], h[S_home].why);
        if (tc->hold_again) CHECK(!paid[S_home].paid_at && paid[S_home].second_len);   /* S's record: that second, in no block */
        else for (int i = 0; i < 2; i++) CHECK(h[i].res == SESSION_PAID && paid[i].paid_at);
        if (tc->held_first) CHECK(!paid[F_home].watching);     /* the coin was found spent, and the try counted (below) */
        memcpy(h[F_home].cfg.pay_spk, was, sizeof was);
    }
    pthread_mutex_lock(&chain.mu);
    chain.mine_from = 0;                                        /* every rate mined again: a case may end before its reorganization */
    pthread_mutex_unlock(&chain.mu);
    /* what the chain holds now */
    uint64_t pay[2], at_puzzle = balance(puzzle_spk);
    uint64_t coin_left[2];                                                          /* the satoshis of its tiny coin still unspent */
    for (int i = 0; i < 2; i++) {
        uint8_t coin_spk[BTC_P2PKH_LEN];
        p2pkh_of(h[i].cfg.coin_sec, coin_spk);
        pay[i] = balance(h[i].cfg.pay_spk);
        coin_left[i] = balance(coin_spk);
        if (regtest) btc_rpc_done(&rpcs[i]);
    }
    printf("    paid: F %llu, S %llu sat; left on the puzzle address %llu sat; tiny coins left: F %llu, S %llu sat\n", (unsigned long long)pay[F_home],
           (unsigned long long)pay[S_home], (unsigned long long)at_puzzle, (unsigned long long)coin_left[F_home], (unsigned long long)coin_left[S_home]);
    if (tc->expect == PAYOUT) {
        CHECK(h[0].res == SESSION_PAID && h[1].res == SESSION_PAID && paid[0].paid_at && paid[1].paid_at);
        /* 45% each of 1 BTC less two fees, 10% to the author */
        CHECK(at_puzzle == (tc->dust ? 12 * 9000u : 0) + (tc->behind ? 50000000u : 0) && pay[S_home] > 44900000 && pay[S_home] < 45000000);
        /* half each of the rest of the prize and of F's tiny coin, which came from it: no tiny coin is left (the odd satoshi goes to S); F
         * swept the tiny coin of its earlier try, less the fee of one input and one output at 20 sat/vB, and left the dust */
        const uint64_t f = pay[F_home] - (tc->tiny_dust ? 10000 - btc_fee(192, 20000) : 0);
        if (tc->held_first)                                     /* F also swept the tiny coin of the first try (the first transaction S
                                                                 * sent alone made it), less the fee of one input and one output at the
                                                                 * rate of the session, twice the higher estimate */
            CHECK(pay[F_home] > pay[S_home] && pay[F_home] - pay[S_home] <= 10000 &&
                  pay[F_home] - pay[S_home] + 2 >= 10000 - btc_fee(192, 2 * g_fee[1]) && !coin_left[F_home] && !coin_left[S_home]);
        else CHECK(pay[S_home] >= f && pay[S_home] - f <= 1 && coin_left[F_home] == (tc->tiny_dust ? 15 * 546u : 0) && !coin_left[S_home]);
    } else if (tc->expect == CANCEL) {
        CHECK(h[F_home].res == SESSION_CANCELLED && h[S_home].res == SESSION_FAILED);
        CHECK(at_puzzle > 99800000 && pay[S_home] == 0);                           /* the prize is still under the joint key */
        CHECK(pay[F_home] > 0 && pay[F_home] < 100000 && !coin_left[F_home]);      /* F spent its tiny coin: the held transaction is void */
    } else if (tc->expect == FIRST) {
        CHECK(h[0].res == SESSION_FAILED && h[1].res == SESSION_FAILED);
        CHECK(at_puzzle > 99900000 && at_puzzle < 100000000 && pay[0] == 0 && pay[1] == 0 && coin_left[F_home] && !coin_left[S_home]);
    } else if (tc->expect == OTHER) {
        CHECK(at_puzzle > 99900000 && pay[0] == 0 && pay[1] == 0 && coin_left[F_home]);   /* the prize is back at the address */
    } else if (tc->expect == COINS) {                           /* the first payout, and the coin that came later under the joint key */
        CHECK(h[F_home].res == SESSION_CANCELLED && h[S_home].res == SESSION_FAILED && !coin_left[F_home]);
        CHECK(at_puzzle > 99800000 && at_puzzle < 100000000 && pay[S_home] > 44900000 && pay[S_home] < 45000000);
    } else if (tc->expect == TWICE) {                           /* 45% each of both coins */
        CHECK(h[0].res == SESSION_PAID && h[1].res == SESSION_PAID && at_puzzle == 0 && !coin_left[0] && !coin_left[1]);
        CHECK(pay[0] > 89800000 && pay[0] < 90000000 && pay[1] > 89800000 && pay[1] < 90000000);
    } else if (tc->expect == NOTHING) {
        CHECK(h[0].res == SESSION_FAILED && h[1].res == SESSION_FAILED);
        CHECK(at_puzzle == 100000000 && pay[0] == 0 && pay[1] == 0 && !coin_left[0] && !coin_left[1]);   /* nothing was signed */
    } else if (tc->expect == REORG) {
        CHECK(pay[0] == 0 && pay[1] == 0);
    } else CHECK(at_puzzle == (tc->dust_left ? 1800u : 0) && pay[0] == 0 && pay[1] == 0);
    if (tc->why) CHECK(strstr(h[0].why, tc->why) || strstr(h[1].why, tc->why));
    if (tc->expect == CANCEL) CHECK(e[F_home].alives > 0);      /* sent while F waited its blocks */
    CHECK(tc->unproved || (proved[0] && proved[1]));
    /* the limits: a failed signing counts for the network and the pair, a good one nothing, a refused one nothing */
    for (int i = 0; i < 2; i++) {
        const unsigned failed = tc->silent0 && i == 1 ? 0 : i == F_home ? tc->fails_F : tc->fails_S;
        CHECK(fails_of(limpath[i], net.fp) == (i || tc->limit_old ? 0 : tc->limit[0]) + failed);
        CHECK(fails_of(limpath[i], own) == (i ? tc->limit[1] : 0) + failed);
        CHECK(fails_of(limpath[i], ever[i]) == (i ? 0 : tc->limit_ever) + failed);
        /* a payout counts from a signed first transaction until it pays, for the point and the home */
        const unsigned tries = tc->expect == CANCEL || tc->expect == FIRST || tc->expect == OTHER || tc->expect == COINS || tc->expect == REORG ||
                               tc->held_first;                  /* held_first: the first transaction S sent alone, counted by F once in a block */
        CHECK(fails_of(limpath[i], paid_key) == tries && fails_of(limpath[i], pays[i]) == (i || tc->limit_old ? 0 : tc->pays) + tries);
        pthread_mutex_destroy(&lim[i].mu);
        remove(limpath[i]);
    }
}

/* A partner that copied the x of home 0's record into a record of its own type, under its own identity, and cannot prove it: home 0 runs
 * no pzsign for it (the one it would run leaves a mark). With terms 0 its hello names no version of the terms of the payout. */
static void run_copied(const char *bin, unsigned terms)
{
    static record_net net;
    uint8_t base[32] = {0}, k[32] = {0}, p33[33], d0[32], c[33];
    char mark[96];
    base[23] = 0x80, k[20] = 1, k[31] = 7;
    secp256k1_pubkey P, R;
    size_t n = 33;
    CHECK(secp256k1_ec_pubkey_create(ctx, &P, k) && secp256k1_ec_pubkey_serialize(ctx, p33, &n, &P, SECP256K1_EC_COMPRESSED));
    const uint8_t fp[32] = {0x5f};
    CHECK(record_net_init(ctx, &net, fp, 0, p33, base));
    hashed("copied distance", d0);
    n = 33;
    CHECK(secp256k1_ec_pubkey_create(ctx, &R, d0) && secp256k1_ec_pubkey_serialize(ctx, c, &n, &R, SECP256K1_EC_COMPRESSED));
    if (c[0] == 3) CHECK(secp256k1_ec_seckey_negate(ctx, d0));
    home h;
    secp256k1_keypair thief;
    uint8_t sec[32], xo[2][32];
    secp256k1_xonly_pubkey xpk;
    hashed("copied home", sec);
    CHECK(secp256k1_keypair_create(ctx, &h.id, sec) && secp256k1_keypair_xonly_pub(ctx, &xpk, NULL, &h.id) && secp256k1_xonly_pubkey_serialize(ctx, xo[0], &xpk));
    hashed("copied thief", sec);
    CHECK(secp256k1_keypair_create(ctx, &thief, sec) && secp256k1_keypair_xonly_pub(ctx, &xpk, NULL, &thief) && secp256k1_xonly_pubkey_serialize(ctx, xo[1], &xpk));
    record mine = {.t = 0, .dp = net.dpbits}, theirs = {.t = 1, .dp = net.dpbits};
    memcpy(mine.x, c + 1, 32), memcpy(theirs.x, c + 1, 32), memcpy(mine.owner, xo[0], 32), memcpy(theirs.owner, xo[1], 32);
    CHECK(record_check(ctx, &net, &mine) && record_check(ctx, &net, &theirs));
    queue q[2] = {{.mu = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER}, {.mu = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER}};
    end e[2] = {{.in = &q[0], .out = &q[1]}, {.in = &q[1], .out = &q[0]}};
    session_chan chan = {&e[0], q_send, q_recv};
    session_chain chn = {NULL, ch_scan, ch_broadcast, ch_conf, ch_height, ch_feerate, ch_coin, ch_ready, true, ch_spender};
    session_cfg *g = &h.cfg;
    memset(g, 0, sizeof *g);
    g->ctx = ctx, g->net = &net, g->identity = &h.id, g->mine = mine, g->theirs = theirs;
    memcpy(g->base, base, 32), memcpy(g->pubkey33, p33, 33), memcpy(g->d, d0, 32);
    hashed("copied coin", g->coin_sec);
    p2pkh_of(g->coin_sec, g->pay_spk), g->pay_len = BTC_P2PKH_LEN;
    g->max_feerate = 200000, g->pzsign = bin;
    remove(in_dir("copied-mark", mark, sizeof mark));
    g->chan = &chan, g->chain = &chn, g->timeout_ms = 20000, g->poll_ms = 50, g->cancel_blocks = 3;
    bool proved = false;
    g->on_proved = on_proved, g->user = &proved;
    pthread_t th;
    pthread_create(&th, NULL, run_home, &h);
    /* the thief: its hello, then a proof it could not make */
    uint8_t m[1 + 2 * RECORD_LEN + 32 + BTC_P2PKH_LEN + 2 + BTC_P2PKH_LEN] = {S_HELLO}, proof[1 + 64] = {S_PROOF};
    record_encode(&theirs, m + 1), record_encode(&mine, m + 1 + RECORD_LEN);
    p2pkh_of(sec, m + 1 + 2 * RECORD_LEN + 32);
    m[1 + 2 * RECORD_LEN + 32 + BTC_P2PKH_LEN] = (uint8_t)terms, m[1 + 2 * RECORD_LEN + 33 + BTC_P2PKH_LEN] = BTC_P2PKH_LEN;
    p2pkh_of(sec, m + 1 + 2 * RECORD_LEN + 34 + BTC_P2PKH_LEN);
    hashed("not a proof", proof + 1), hashed("really not", proof + 33);
    CHECK(q_send(&e[1], m, sizeof m) && q_send(&e[1], proof, sizeof proof));
    pthread_join(th, NULL);
    q_drain(&q[0]), q_drain(&q[1]);
    printf("  %s: %s (%s)\n", terms ? "copied x" : "no terms of the payout", h.res == SESSION_FAILED ? "failed" : "not failed", h.why);
    CHECK(h.res == SESSION_FAILED && strstr(h.why, terms ? "did not prove" : "does not know") && !proved);
    CHECK(access(mark, F_OK) != 0);
}

int main(void)
{
    const char *bin = getenv("PZSIGN");
    if (!bin) {
        printf("t_session: skipped (set PZSIGN)\n");
        return 0;
    }
    setvbuf(stdout, NULL, _IOLBF, 0);                           /* each case shows when it ends, also through a pipe */
    signal(SIGALRM, watchdog);
    ctx = secp256k1_context_create(SECP256K1_CONTEXT_NONE);
    snprintf(g_dir, sizeof g_dir, "/tmp/t_session.XXXXXX");
    CHECK(mkdtemp(g_dir) != NULL);
    const char *rt = getenv("PZ_REGTEST");
    if (rt && *rt) {                                            /* host:port:user:password */
        regtest = sscanf(rt, "%63[^:]:%u:%63[^:]:%63s", node.host, &node.port, node.user, node.pass) == 4;
        btc_rpc c;
        CHECK(regtest && rpc_client(&c));
        /* the wallet of the tests: made, or there already, loaded or to load after a restart of the node */
        if (!node_call(&c, "createwallet", "[\"pz\"]", NULL, 0)) (void)node_call(&c, "loadwallet", "[\"pz\"]", NULL, 0);
        CHECK(strcpy(c.wallet, "/wallet/pz") && node_call(&c, "getnewaddress", "[\"\",\"legacy\"]", mine_addr, sizeof mine_addr) && mine_addr[0]);
        c.wallet[0] = 0;
        mine(&c, 101);                                          /* coinbase coins mature after 100 blocks */
        btc_rpc_done(&c);
        printf("  on the regtest node %s:%u\n", node.host, node.port);
    }
    /* the programs of some cases: a pzsign that leaves a mark when it runs, one that hangs and reads nothing, one that floods */
    char marker[96], hang[96], flood[96], text[1200], mark[96];
    snprintf(text, sizeof text, "#!/bin/sh\ntouch '%s'\nexec '%s' \"$@\"\n", in_dir("copied-mark", mark, sizeof mark), bin);
    write_script(in_dir("marker", marker, sizeof marker), text);
    write_script(in_dir("hang", hang, sizeof hang), "#!/bin/sh\nexec sleep 600\n");
    write_script(in_dir("flood", flood, sizeof flood),
                 "#!/bin/sh\ni=0\nwhile [ $i -lt 5 ]; do printf '\\000\\000\\352\\141\\201'; head -c 60000 /dev/zero; i=$((i+1)); done\nexec sleep 600\n");
    pthread_t m;
    pthread_create(&m, NULL, miner, NULL);
    const tcase cases[] = {
        {.name = "payout", .expect = PAYOUT, .lost_heights = 1},
        /* S keeps the second transaction (the chain never has it) and its last message: F cancels, and S stops waiting at once */
        {.name = "held back", .expect = CANCEL, .s_last = LAST_DROPPED, .refuse_s = 1000, .why = "cancelled the payout"},
        /* S holds back and keeps the channel alive: F stops waiting anyway */
        {.name = "held back, the channel kept alive", .expect = CANCEL, .s_last = LAST_PUMP, .refuse_s = 1000},
        /* S keeps the signatures of the first transaction and sends it alone: F's signing fails and F watches the coin; the next session
         * finds it spent, counts the try as a payout that did not pay, and pays out what the first transaction left at the address */
        {.name = "the first held by S and sent", .expect = PAYOUT, .held_first = true, .again = true, .memory = true},
        /* F sends garbage after its last message: S keeps the signatures it has */
        {.name = "F sends garbage after its last message", .expect = PAYOUT, .f_last = LAST_JUNK},
        /* F stops, or sends garbage, instead of its last message: S's last one must not come back, as F would have the signature */
        {.name = "F stops at its last message", .expect = CANCEL, .f_last = LAST_ABORT, .fails_S = 1},
        {.name = "F damages its last message", .expect = CANCEL, .f_last = LAST_DAMAGED, .fails_S = 1},
        /* a partner whose rate is far above this home's: refused before anything (it would pay it from the prize at every try) */
        {.name = "a fee rate far above this home's", .expect = NOTHING, .fee_far = 60000, .unproved = true, .why = "more than twice"},
        /* one home at its limit (on the network, or for the pair): it stops before the plan, and the other counts no failure */
        {.name = "limit of the network reached", .expect = NOTHING, .limit = {10, 0}, .why = "failed signings on this network"},
        {.name = "limit of the point reached", .expect = NOTHING, .limit = {0, 3}, .why = "failed signings for this point"},
        /* the failures on the network are forgotten 30 days after the first of them; those of a point never are */
        {.name = "limit of the network, 31 days later", .expect = PAYOUT, .limit = {10, 0}, .limit_old = true},
        /* the failures of a home on a network are also counted in total, under its identity: at 64 only a new home seed signs again */
        {.name = "limit of the home on the network reached", .expect = NOTHING, .limit_ever = 64, .why = "failed signings of this home on this network"},
        /* and its payouts that did not pay: at 10 in 30 days no more, and those of 31 days ago are forgotten */
        {.name = "limit of the payouts of the home reached", .expect = NOTHING, .pays = 10, .why = "payouts of this home on this network"},
        {.name = "limit of the payouts of the home, 31 days later", .expect = PAYOUT, .pays = 10, .limit_old = true},
        /* a coin came to the address in a block that one home's chain does not have yet: both pay the coins they both see */
        {.name = "a chain a block behind the other", .expect = PAYOUT, .behind = true, .memory = true},
        /* dust at F's coin key, as output 1 of transactions whose output 0 is spent: F still takes back its tiny coin of an earlier try */
        {.name = "dust at the coin key of F", .expect = PAYOUT, .tiny_dust = true, .fee = 10000, .memory = true},
        /* the one that hangs was sent messages and counts a failure; the other never got one and counts none (a partner that is gone) */
        /* only P1 (S) counts its failed signings: what a failed run can leak is a bit of P1's piece */
        {.name = "a pzsign that hangs", .expect = NOTHING, .bin = {hang, flood}, .fails_F = 0, .fails_S = 1, .silent0 = true},
        /* F's chain takes longer than the partner waits for a message to say it is ready, to estimate the fee, and to list F's coins, its
         * tiny coins and then the puzzle's: its S_ALIVE keeps the partner there */
        {.name = "F's chain slower than the partner's wait", .expect = PAYOUT, .slow_ms = 9000},
        /* the scan fails (dust): the prize of the network file is paid anyway */
        {.name = "the scan fails", .expect = PAYOUT, .scan_fails = true},
        /* the chain stops after the first transaction: the wait for its block ends */
        {.name = "the chain stops", .expect = FIRST, .frozen = true, .block_ms = 10, .why = "not confirmed"},
        /* the prize was taken before: the session says so, and the home stops searching (home.c) */
        {.name = "the prize already taken", .expect = TAKEN, .taken = true, .node = true},
        /* the same through servers: an empty answer proves nothing (they may hide the coins), and the home keeps trying */
        {.name = "the prize already taken, seen through servers", .expect = TAKEN, .taken = true},
        /* taken, and coins of dust left at the address, as a puzzle address collects them: taken anyway, and through servers not */
        {.name = "the prize already taken, dust left", .expect = TAKEN, .taken = true, .dust_left = true, .node = true},
        {.name = "the prize already taken, dust left, seen through servers", .expect = TAKEN, .taken = true, .dust_left = true},
        /* a solved puzzle has no prize that servers could hide: nothing at its address, or dust alone, is nothing to pay */
        {.name = "a solved puzzle, nothing at its address", .expect = TAKEN, .taken = true, .solved = true},
        {.name = "a solved puzzle, dust at its address, on a node", .expect = TAKEN, .taken = true, .dust_left = true, .solved = true, .node = true},
        /* F gives the second of another pair as that of an earlier payout of this one (the key of the puzzle signs for every pair): the
         * home does not take it, so that pair's coins, once spent, are no payout of this one */
        {.name = "the second of another pair, given as this pair's", .expect = TAKEN, .taken = true, .foreign = true, .memory = true},
        /* the servers prove the spend of the prize output and hide that of F's tiny coin: paid anyway, by the transaction that spent
         * the prize */
        {.name = "servers that hide the spend of F's tiny coin", .expect = PAYOUT, .hidden = true, .memory = true},
        /* on a node, a reorganization leaves the first transaction out for good while the second waits: the node knows neither any more,
         * which is no payout */
        {.name = "a reorganization leaves the first out", .expect = REORG, .reorg = true, .node = true, .memory = true},
        /* another pair's first transaction takes the prize output, back to the address: this pair is not paid */
        {.name = "another pair takes the prize output", .expect = OTHER, .other = true},
        /* an old copy of the first transaction is mined instead of the new one: the pair gives up two blocks later */
        {.name = "an old copy of the first is mined", .expect = OTHER, .copy = true, .why = "spent by another transaction"},
        /* a send of the second refused once: it goes to the chain again at the next block (F waits long enough not to cancel first) */
        {.name = "the second refused once", .expect = PAYOUT, .s_last = LAST_DROPPED, .refuse_s = 1, .cancel_blocks = 8, .memory = true},
        /* S stops before the block of its second (its chain stops then): it kept the second, and a later session settles the payout */
        {.name = "S stops before the block of its second", .expect = PAYOUT, .restart_s = true, .again = true, .memory = true},
        /* and every output of it is spent before that session, which S's chain cannot show: S settles it by F's tiny coin, which only the
         * second spends with the prize */
        {.name = "S stops before the block of its second, whose outputs are all spent", .expect = PAYOUT, .restart_s = true, .again = true,
         .spend_payouts = true, .spend_author = true, .block_ms = 400, .memory = true},
        /* the chain takes no rate as low as that of the second any more: it waits in the mempool, the session ends unpaid on both sides,
         * and a later one, once the rates fell, settles it */
        {.name = "a second at a fee rate the chain no longer takes", .expect = PAYOUT, .rise = true, .again = true, .memory = true},
        /* F loses its record of the payout: S gives the second again in a later session, which F settles */
        {.name = "F forgets the payout", .expect = PAYOUT, .again = true, .f_forgets = true, .memory = true},
        /* and has another payout address since: the second S gives is still the pair's, by its signatures */
        {.name = "F forgets the payout and changes its payout address", .expect = PAYOUT, .again = true, .f_forgets = true, .f_moves = true,
         .memory = true},
        /* a coin comes to the puzzle address after the payout: a later session of the pair pays it out */
        {.name = "a coin that came after the payout", .expect = TWICE, .again = true, .coin_again = true},
        /* and S holds that payout back: F cancels, and S's record is of that payout, in no block */
        {.name = "a coin that came after the payout, held back", .expect = COINS, .again = true, .coin_again = true, .hold_again = true,
         .block_ms = 400, .memory = true},
        /* coins that no payout of the session takes come to the address after the payout, 108 000 satoshis of 9000 each, worth an input at
         * 20 sat/vB but not at the 24 of the session: a later session pays nothing, and ends paid */
        {.name = "dust at the address after the payout", .expect = PAYOUT, .again = true, .dust = true, .fee = 12000, .memory = true},
        /* a pzsign that does not start: nothing could be signed, so neither home counts a failed signing or a try of the payout */
        {.name = "a pzsign that does not start", .expect = NOTHING, .bin = {"/nonexistent/pzsign", "/nonexistent/pzsign"}, .why = "did not start"},
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++)
        if (!regtest || (!cases[i].taken && !cases[i].other && !cases[i].copy && !cases[i].memory))   /* a node cannot be changed behind the test's back */
            watch(cases[i].name), run_case(&cases[i], bin);
    watch("copied x"), run_copied(marker, PAYOUT_TERMS);
    watch("no terms of the payout"), run_copied(marker, 0);     /* a hello whose terms no version knows */
    alarm(0);
    pthread_mutex_lock(&chain.mu);
    chain.stop = true;
    pthread_mutex_unlock(&chain.mu);
    pthread_join(m, NULL);
    char p[96];
    const char *const files[] = {"marker", "hang", "flood", "copied-mark"};
    for (int i = 0; i < 4; i++) remove(in_dir(files[i], p, sizeof p));
    CHECK(rmdir(g_dir) == 0);
    secp256k1_context_destroy(ctx);
    TEST_DONE("t_session");
}
