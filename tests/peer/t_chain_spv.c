/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* SPDX-FileCopyrightText: 2026 Leonardo Boulay */
/* t_chain_spv.c - the chain of a session on Electrum servers, against servers written here that speak the protocol over a small chain made
 * in the test (blocks mined at the difficulty of regtest, transactions signed with btc.c). One server is honest; the others lie, each in
 * one way: they hide a coin, list one that is spent, give a proof that proves nothing, announce blocks without work, say a coin is spent
 * with a transaction that is not signed, keep a transaction to themselves, quote an absurd fee, list in the mempool a transaction they do
 * not have, answer slowly. With an honest server next to them the answers are the true ones; alone, a liar gets a delay and nothing else. */
#include "peertest.h"
#include "chain_spv.h"
#include "sweep.h"
#include "json.h"
#include "sys.h"
#include <pzcore/hash.h>
#include <secp256k1.h>
#include <stdatomic.h>
#include <time.h>

/* ---- the world: a chain and a mempool ---- */

typedef struct {
    uint8_t raw[800], txid[32];
    size_t len;
    int height;                    /* 0: in the mempool */
} wtx;

static struct {
    pthread_mutex_t mu;
    uint8_t hdr[64][80];
    int nb;
    wtx t[400];
    int nt;
    uint32_t t0;
} W = {.mu = PTHREAD_MUTEX_INITIALIZER};

static secp256k1_context *ctx;

static void spk_of(const char *label, uint8_t sec[32], uint8_t spk[BTC_P2PKH_LEN])
{
    secp256k1_pubkey p;
    uint8_t pub[33], h[20];
    size_t n = 33;
    pz_sha256((const uint8_t *)label, strlen(label), sec);
    CHECK(secp256k1_ec_pubkey_create(ctx, &p, sec) && secp256k1_ec_pubkey_serialize(ctx, pub, &n, &p, SECP256K1_EC_COMPRESSED));
    pz_hash160(pub, 33, h);
    btc_script_p2pkh(h, spk);
}

/* a transaction of the world, in the mempool; its index */
static int add_tx(const btc_tx *tx)
{
    wtx *t = &W.t[W.nt];
    t->len = btc_tx_serialize(tx, t->raw, sizeof t->raw);
    CHECK(t->len && btc_tx_txid(tx, t->txid));
    t->height = 0;
    return W.nt++;
}

/* A transaction of 17 inputs, more than a btc_tx holds, in the mempool: the first spends txid:vout, and it pays 1000 satoshis to spk.
 * Unsigned: the servers of the test check no signature. */
static void add_big(const uint8_t txid[32], uint32_t vout, const uint8_t spk[BTC_P2PKH_LEN])
{
    wtx *t = &W.t[W.nt++];
    uint8_t *p = t->raw;
    memcpy(p, "\x02\0\0\0\x11", 5), p += 5;
    for (int k = 0; k < 17; k++, p += 41) {
        memset(p, 0, 41);
        if (k) pz_sha256((const uint8_t *)&k, sizeof k, p);
        else memcpy(p, txid, 32), p[32] = (uint8_t)vout;
        memset(p + 37, 0xff, 4);
    }
    memcpy(p, "\x01\xe8\x03\0\0\0\0\0\0\x19", 10), memcpy(p + 10, spk, BTC_P2PKH_LEN), memset(p + 35, 0, 4);
    t->len = (size_t)(p + 39 - t->raw), t->height = 0;
    CHECK(btc_txid(t->raw, t->len, t->txid));
}

static void merkle_root(uint8_t (*ids)[32], size_t n, size_t pos, uint8_t root[32], uint8_t (*branch)[32], size_t *depth)
{
    uint8_t cat[64];
    *depth = 0;
    while (n > 1) {
        if (n & 1) memcpy(ids[n], ids[n - 1], 32), n++;
        if (branch) memcpy(branch[(*depth)++], ids[pos ^ 1], 32);
        for (size_t i = 0; i < n; i += 2) {
            memcpy(cat, ids[i], 32), memcpy(cat + 32, ids[i + 1], 32);
            pz_sha256d(cat, 64, ids[i / 2]);
        }
        n /= 2, pos /= 2;
    }
    memcpy(root, ids[0], 32);
}

/* the ids of the transactions of a block, in their order; their number */
static size_t block_ids(int height, uint8_t (*ids)[32])
{
    size_t n = 0;
    for (int i = 0; i < W.nt; i++)
        if (W.t[i].height == height) memcpy(ids[n++], W.t[i].txid, 32);
    return n;
}

static void mine_header(uint8_t h[80])
{
    uint8_t target[32], hash[32], rev[32];
    CHECK(spv_target(0x207fffffu, target));
    for (uint32_t nonce = 0;; nonce++) {
        for (int b = 0; b < 4; b++) h[76 + b] = (uint8_t)(nonce >> (8 * b));
        pz_sha256d(h, 80, hash);
        for (int b = 0; b < 32; b++) rev[b] = hash[31 - b];
        if (memcmp(rev, target, 32) <= 0) return;
    }
}

/* a new block with the transactions of the mempool (and one of its own, so that it is never empty) */
static void mine_block(void)
{
    pthread_mutex_lock(&W.mu);
    btc_tx filler;
    uint8_t prev[32], ids[66][32], spk[BTC_P2PKH_LEN], sec[32], *h = W.hdr[W.nb];
    size_t depth;
    const int height = W.nb;
    btc_tx_init(&filler);
    pz_sha256((const uint8_t *)&height, sizeof height, prev);
    spk_of("filler", sec, spk);
    CHECK(btc_tx_add_in(&filler, prev, 0, BTC_SEQUENCE_FINAL) && btc_tx_add_out(&filler, 1000, spk, BTC_P2PKH_LEN));
    add_tx(&filler);
    if (height > 0)
        for (int i = 0; i < W.nt; i++)
            if (W.t[i].height == 0) W.t[i].height = height;
    if (height == 0) W.t[W.nt - 1].height = -1;                /* the first block: its transactions are never asked for */
    memset(h, 0, 80);
    h[0] = 2;
    if (height > 0) pz_sha256d(W.hdr[height - 1], 80, h + 4);
    merkle_root(ids, block_ids(height ? height : -1, ids), 0, h + 36, NULL, &depth);
    const uint32_t t = W.t0 + 600u * (uint32_t)height, bits = 0x207fffffu;
    for (int b = 0; b < 4; b++) h[68 + b] = (uint8_t)(t >> (8 * b)), h[72 + b] = (uint8_t)(bits >> (8 * b));
    mine_header(h);
    W.nb++;
    pthread_mutex_unlock(&W.mu);
}

/* n headers of a chain of its own from block 0 of the world, a second apart: no transaction of it is ever asked for */
static void long_chain(uint8_t (*h)[80], int n, uint8_t salt)
{
    memcpy(h[0], W.hdr[0], 80);
    for (int i = 1; i < n; i++) {
        const uint32_t t = W.t0 + (uint32_t)i, bits = 0x207fffffu;
        memset(h[i], 0, 80);
        h[i][0] = 2, h[i][36] = salt;
        pz_sha256d(h[i - 1], 80, h[i] + 4);
        for (int b = 0; b < 4; b++) h[i][68 + b] = (uint8_t)(t >> (8 * b)), h[i][72 + b] = (uint8_t)(bits >> (8 * b));
        mine_header(h[i]);
    }
}

/* ---- a server ---- */

typedef struct {
    bool hide_unspent;             /* lists no coin */
    bool list_spent;               /* lists the coins that are spent too, and shows no transaction that spends */
    bool bad_proof;                /* its Merkle branches lead nowhere */
    bool no_work;                  /* announces five blocks more, linked but without proof of work */
    bool drop_broadcast;           /* says it took a transaction and keeps it to itself */
    bool blind_mempool;            /* does not show the mempool */
    int slow_ms;                   /* answers every call this late */
    int slow_scan_ms;              /* answers its histories and proofs this late: each in time, and as many as it is asked */
    int chunk;                     /* gives at most this many headers per call, as a server may (0: what is asked) */
    uint64_t fee;                  /* its estimate, satoshis per 1000 bytes */
    const uint8_t (*chain)[80];    /* the headers it serves in place of those of the world (NULL: the world's), nchain of them */
    int nchain;
} lies;

typedef struct {
    lies l;
    int lfd;
    uint16_t port;
    pthread_t th;
    atomic_bool stop;
    char addr[32];
    int broadcasts, gets;          /* the transactions it was sent, and asked for */
    int header_calls;              /* the times it was asked for headers */
} server;

static bool tx_script(const wtx *t, size_t out, const uint8_t **spk, size_t *len)
{
    uint64_t v;
    return btc_prevout(t->raw, t->len, t->txid, (uint32_t)out, &v, spk, len);
}

static void sh_of(const uint8_t *spk, size_t len, char hex[65])
{
    uint8_t sh[32];
    pz_sha256(spk, len, sh);
    btc_hash_to_hex(sh, hex);
}

/* whether transaction i pays to, or spends from, the script hash; *spent_by: for output o of i, the transaction that spends it */
static bool touches(const server *s, int i, const char *sh, int spent_by[16])
{
    btc_tx tx;
    bool hit = false;
    size_t n_in = 0;
    uint8_t *in = btc_tx_outpoints(W.t[i].raw, W.t[i].len, &n_in);   /* every input, also of a transaction no btc_tx holds */
    if (!btc_tx_parse(&tx, W.t[i].raw, W.t[i].len)) tx.n_out = 0;    /* whose outputs the test does not need */
    for (size_t o = 0; o < tx.n_out; o++) {
        char hex[65];
        sh_of(tx.out[o].script, tx.out[o].script_len, hex);
        hit |= !strcmp(hex, sh);
    }
    for (size_t k = 0; in && k < n_in; k++)
        for (int j = 0; j < W.nt; j++) {
            const uint8_t *spk;
            size_t len;
            char hex[65];
            if (memcmp(in + 36 * k, W.t[j].txid, 32) || !tx_script(&W.t[j], in[36 * k + 32], &spk, &len)) continue;
            sh_of(spk, len, hex);
            hit |= !strcmp(hex, sh);
        }
    free(in);
    for (size_t o = 0; hit && spent_by && o < tx.n_out; o++) {
        spent_by[o] = -1;
        for (int j = 0; j < W.nt; j++) {
            btc_tx sp;
            if (j == i || W.t[j].height < 0 || (s->l.blind_mempool && W.t[j].height == 0) || !btc_tx_parse(&sp, W.t[j].raw, W.t[j].len)) continue;   /* gone: spends nothing */
            for (size_t k = 0; k < sp.n_in; k++)
                if (!memcmp(sp.in[k].prev_txid, W.t[i].txid, 32) && sp.in[k].prev_vout == o) spent_by[o] = j;
        }
    }
    return hit;
}

static int find_tx(const char *hex)
{
    uint8_t id[32];
    if (!btc_hash_from_hex(hex, id)) return -1;
    for (int i = 0; i < W.nt; i++)
        if (!memcmp(W.t[i].txid, id, 32)) return i;
    return -1;
}

static void hexcat(char *out, const uint8_t *p, size_t n) { pz_hex_encode(p, n, out + strlen(out)); }

/* the result of a call, as JSON text in out; false: an error */
static bool answer(server *s, const char *method, const json_val *p, char *out, size_t cap)
{
    const char *a0 = json_str(json_at(p, 0));
    uint64_t u0 = 0, u1 = 0;
    (void)json_u64(json_at(p, 0), &u0), (void)json_u64(json_at(p, 1), &u1);
    const uint8_t (*hdr)[80] = s->l.chain ? s->l.chain : (const uint8_t (*)[80])W.hdr;
    const int nb = s->l.chain ? s->l.nchain : W.nb, top = nb - 1 + (s->l.no_work ? 5 : 0);
    out[0] = 0;
    if (!strcmp(method, "server.version")) return snprintf(out, cap, "[\"test\", \"1.4\"]"), true;
    if (!strcmp(method, "blockchain.headers.subscribe")) {
        snprintf(out, cap, "{\"height\": %d, \"hex\": \"", top);
        hexcat(out, hdr[nb - 1], 80);
        return strcat(out, "\"}"), true;
    }
    if (!strcmp(method, "blockchain.block.headers")) {
        int n = 0;
        char *o = out + snprintf(out, cap, "{\"hex\": \"");
        s->header_calls++;
        for (uint64_t h = u0; h < u0 + u1 && (int)h <= top && (!s->l.chunk || n < s->l.chunk); h++, n++, o += 160) {
            uint8_t fake[80] = {2};
            if ((int)h < nb) pz_hex_encode(hdr[h], 80, o);
            else {                                             /* linked to the real tip, with its time and target, and no work */
                pz_sha256d(hdr[nb - 1], 80, fake + 4);
                memcpy(fake + 68, hdr[nb - 1] + 68, 8);
                fake[68] += (uint8_t)(h - (uint64_t)nb + 1);
                for (uint8_t hash[32];; fake[76]++) {          /* at this difficulty one hash in two would do: one that does not */
                    pz_sha256d(fake, 80, hash);
                    if (hash[31] >= 0x80) break;
                }
                pz_hex_encode(fake, 80, o);
            }
        }
        return snprintf(o, cap - (size_t)(o - out), "\", \"count\": %d, \"max\": 2016}", n), n > 0;
    }
    if (!strcmp(method, "blockchain.transaction.get")) {
        const int i = a0 ? find_tx(a0) : -1;
        s->gets++;
        if (i < 0 || (s->l.blind_mempool && W.t[i].height == 0)) return false;
        strcat(out, "\""), hexcat(out, W.t[i].raw, W.t[i].len), strcat(out, "\"");
        return true;
    }
    if (!strcmp(method, "blockchain.transaction.get_merkle")) {
        const int i = a0 ? find_tx(a0) : -1;
        uint8_t ids[66][32], root[32], branch[8][32];
        size_t depth, pos = 0;
        if (i < 0 || W.t[i].height <= 0 || (uint64_t)W.t[i].height != u1) return false;
        const size_t n = block_ids(W.t[i].height, ids);
        while (memcmp(ids[pos], W.t[i].txid, 32)) pos++;
        merkle_root(ids, n, pos, root, branch, &depth);
        snprintf(out, cap, "{\"block_height\": %d, \"pos\": %zu, \"merkle\": [", W.t[i].height, pos);
        for (size_t k = 0; k < depth; k++) {
            char hex[65];
            if (s->l.bad_proof) branch[k][3] ^= 1;
            btc_hash_to_hex(branch[k], hex);
            snprintf(out + strlen(out), cap - strlen(out), "%s\"%s\"", k ? ", " : "", hex);
        }
        return strcat(out, "]}"), true;
    }
    if (!strcmp(method, "blockchain.scripthash.listunspent") || !strcmp(method, "blockchain.scripthash.get_history")) {
        const bool unspent = method[22] == 'l';
        int n = 0;
        strcat(out, "[");
        for (int pass = 0; a0 && pass < 2; pass++)             /* the confirmed ones, then the mempool */
            for (int i = 0; i < W.nt; i++) {
                int by[16];
                char hex[65];
                btc_tx tx;
                if ((W.t[i].height > 0) == (pass == 1) || W.t[i].height < 0 || (s->l.blind_mempool && W.t[i].height == 0)) continue;
                if (!touches(s, i, a0, by)) continue;
                if (!btc_tx_parse(&tx, W.t[i].raw, W.t[i].len)) tx.n_in = tx.n_out = 0;   /* too large: in a history by its id alone */
                btc_hash_to_hex(W.t[i].txid, hex);
                if (!unspent) {
                    bool spends = false;                       /* a liar that lists spent coins shows no transaction that spends */
                    for (size_t k = 0; k < tx.n_in; k++)
                        for (int j = 0; j < W.nt; j++) spends |= !memcmp(tx.in[k].prev_txid, W.t[j].txid, 32);
                    if (s->l.list_spent && spends) continue;
                    snprintf(out + strlen(out), cap - strlen(out), "%s{\"tx_hash\": \"%s\", \"height\": %d}", n++ ? ", " : "", hex, W.t[i].height);
                    continue;
                }
                if (s->l.hide_unspent) continue;
                for (size_t o = 0; o < tx.n_out; o++) {
                    char sh[65];
                    sh_of(tx.out[o].script, tx.out[o].script_len, sh);
                    if (strcmp(sh, a0) || (by[o] >= 0 && !s->l.list_spent)) continue;
                    snprintf(out + strlen(out), cap - strlen(out), "%s{\"tx_hash\": \"%s\", \"tx_pos\": %zu, \"height\": %d, \"value\": %llu}",
                             n++ ? ", " : "", hex, o, W.t[i].height, (unsigned long long)tx.out[o].value);
                }
            }
        return strcat(out, "]"), true;
    }
    if (!strcmp(method, "blockchain.transaction.broadcast")) {
        btc_tx tx;
        uint8_t raw[600], id[32];
        char hex[65];
        const size_t hl = a0 ? strlen(a0) : 0;
        if (!hl || hl / 2 > sizeof raw || !pz_unhex(a0, hl, raw) || !btc_tx_parse(&tx, raw, hl / 2) || !btc_tx_txid(&tx, id)) return false;
        s->broadcasts++;
        btc_hash_to_hex(id, hex);
        if (!s->l.drop_broadcast && find_tx(hex) < 0) add_tx(&tx);
        return snprintf(out, cap, "\"%s\"", hex), true;
    }
    if (!strcmp(method, "blockchain.estimatefee")) return snprintf(out, cap, "%.8f", (double)s->l.fee / 1e8), true;
    return false;
}

static void *serve(void *arg)
{
    server *s = arg;
    static const size_t CAP = 1 << 20;
    char *in = malloc(CAP), *out = malloc(CAP), *msg = malloc(CAP + 200);
    while (!atomic_load(&s->stop)) {                           /* every wait in slices: the stop is looked at */
        const int fd = sys_wait(s->lfd, false, sys_now_ms() + 100) > 0 ? sys_accept(s->lfd, NULL, NULL) : -1;
        if (fd < 0) continue;
        size_t len = 0;
        while (!atomic_load(&s->stop)) {
            char *nl = memchr(in, '\n', len);
            if (!nl) {
                const long r = len < CAP ? sys_recv(fd, in + len, CAP - len, sys_now_ms() + 100) : 0;
                if (r == SYS_AGAIN) continue;
                if (r <= 0) break;
                len += (size_t)r;
                continue;
            }
            json_doc d;
            uint64_t id = 0;
            const bool parsed = json_parse(&d, in, (size_t)(nl - in));
            memmove(in, nl + 1, len - (size_t)(nl + 1 - in));
            len -= (size_t)(nl + 1 - in);
            if (!parsed) break;
            (void)json_u64(json_get(d.v, "id"), &id);
            const char *m = json_str(json_get(d.v, "method"));
            if (s->l.slow_ms || (s->l.slow_scan_ms && m && (strstr(m, "get_history") || strstr(m, "get_merkle"))))
                sys_sleep_ms(s->l.slow_ms ? s->l.slow_ms : s->l.slow_scan_ms);
            pthread_mutex_lock(&W.mu);
            const bool ok = answer(s, json_str(json_get(d.v, "method")), json_get(d.v, "params"), out, CAP);
            pthread_mutex_unlock(&W.mu);
            if (ok) snprintf(msg, CAP + 200, "{\"jsonrpc\": \"2.0\", \"id\": %llu, \"result\": %s}\n", (unsigned long long)id, out);
            else snprintf(msg, CAP + 200, "{\"jsonrpc\": \"2.0\", \"id\": %llu, \"error\": {\"code\": 1, \"message\": \"no\"}}\n", (unsigned long long)id);
            json_free(&d);
            if (!sys_send_all(fd, msg, strlen(msg), sys_now_ms() + 5000)) break;
        }
        sys_close(fd);
    }
    free(in), free(out), free(msg);
    return NULL;
}

static void start(server *s, lies l)
{
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t al = sizeof a;
    memset(s, 0, sizeof *s);
    s->l = l;
    s->lfd = sys_socket(AF_INET, SOCK_STREAM);
    CHECK(s->lfd >= 0 && bind(s->lfd, (struct sockaddr *)&a, sizeof a) == 0 && listen(s->lfd, 8) == 0 &&
          getsockname(s->lfd, (struct sockaddr *)&a, &al) == 0);
    s->port = ntohs(a.sin_port);
    snprintf(s->addr, sizeof s->addr, "127.0.0.1:%u", s->port);
    pthread_create(&s->th, NULL, serve, s);
}

static void stop(server *s)
{
    atomic_store(&s->stop, true);
    pthread_join(s->th, NULL);
    sys_close(s->lfd);
}

/* a node whose scan fails: it gives a prize coin, of 1 BTC */
static int scan_fails(void *node, const uint8_t spk[BTC_P2PKH_LEN], payout_coin *out, int max) { return -1; }
static int prize_there(void *node, const uint8_t txid[32], uint32_t vout, const uint8_t spk[BTC_P2PKH_LEN], payout_coin *out)
{
    memcpy(out->txid, txid, 32), out->vout = vout, out->value = 100000000;
    return 1;
}
static uint64_t a_rate(void *node) { return 1000; }

/* the chain of a session on the given servers (at most 3) */
static void view(chain_spv *c, session_chain *ch, server *a, server *b, server *d)
{
    const char *srv[3];
    uint8_t cp[32];
    int n = 0;
    if (a) srv[n++] = a->addr;
    if (b) srv[n++] = b->addr;
    if (d) srv[n++] = d->addr;
    pz_sha256d(W.hdr[0], 80, cp);
    CHECK(chain_spv_init(c, BTC_REGTEST, 0, cp, srv, n, NULL));
    c->timeout_ms = 3000;
    *ch = chain_spv_iface(c);
}

int main(void)
{
    ctx = secp256k1_context_create(SECP256K1_CONTEXT_NONE);
    W.t0 = (uint32_t)time(NULL) - 200000;
    uint8_t psec[32], pspk[BTC_P2PKH_LEN], asec[32], aspk[BTC_P2PKH_LEN], other[32];
    spk_of("puzzle", psec, pspk), spk_of("someone", asec, aspk);
    mine_block();                                              /* block 0, the checkpoint */
    /* the prize: 1 BTC to the puzzle script in block 1; a second coin in block 2, spent in block 3 */
    btc_tx fund, fund2, spend2;
    pz_sha256((const uint8_t *)"elsewhere", 9, other);
    btc_tx_init(&fund), btc_tx_init(&fund2), btc_tx_init(&spend2);
    CHECK(btc_tx_add_in(&fund, other, 0, BTC_SEQUENCE_FINAL) && btc_tx_add_out(&fund, 100000000, pspk, BTC_P2PKH_LEN));
    const int ifund = add_tx(&fund);
    mine_block();
    CHECK(btc_tx_add_in(&fund2, other, 1, BTC_SEQUENCE_FINAL) && btc_tx_add_out(&fund2, 5000000, pspk, BTC_P2PKH_LEN));
    const int ifund2 = add_tx(&fund2);
    mine_block();
    CHECK(btc_tx_add_in(&spend2, W.t[ifund2].txid, 0, BTC_SEQUENCE_FINAL) && btc_tx_add_out(&spend2, 4990000, aspk, BTC_P2PKH_LEN) &&
          btc_sign_p2pkh(&spend2, 0, psec));
    add_tx(&spend2);
    mine_block();
    mine_block();                                              /* the tip is block 4 */

    server honest, hider, stale, noproof, nowork, keeper, blind;
    start(&honest, (lies){.fee = 3000});
    start(&hider, (lies){.hide_unspent = true, .fee = 2000});
    start(&stale, (lies){.list_spent = true, .fee = 900000000});
    start(&noproof, (lies){.bad_proof = true});
    start(&nowork, (lies){.no_work = true, .fee = 4000});
    start(&keeper, (lies){.drop_broadcast = true});
    start(&blind, (lies){.blind_mempool = true});

    chain_spv c;
    session_chain ch;
    payout_coin coins[8];
    char why[200];
    uint8_t fid[32], f2id[32];
    memcpy(fid, W.t[ifund].txid, 32), memcpy(f2id, W.t[ifund2].txid, 32);

    /* an honest server: the prize with its value, not the spent coin; the height; the fee */
    view(&c, &ch, &honest, NULL, NULL);
    CHECK(chain_spv_ready(&c, why, sizeof why) == 1 && ch.height(ch.ctx) == 4);
    CHECK(ch.scan(ch.ctx, pspk, coins, 8) == 1 && coins[0].value == 100000000 && !memcmp(coins[0].txid, fid, 32) && coins[0].vout == 0);
    CHECK(ch.confirmations(ch.ctx, fid, 0) == 4 && ch.confirmations(ch.ctx, f2id, 0) == -1 && ch.confirmations(ch.ctx, other, 0) == -2);
    {   /* the transaction that spent a coin, whole, by the same proof; none for a coin that is unspent, unknown, or too long to give */
        uint8_t by[BTC_TX_MAX_SIZE];
        size_t bl = 0;
        btc_tx sp;
        bool spends = false;
        CHECK(ch.spender(ch.ctx, f2id, 0, by, sizeof by, &bl) == 1 && btc_tx_parse(&sp, by, bl));
        for (size_t i = 0; i < sp.n_in; i++) spends |= !memcmp(sp.in[i].prev_txid, f2id, 32) && sp.in[i].prev_vout == 0;
        CHECK(spends);
        CHECK(ch.spender(ch.ctx, fid, 0, by, sizeof by, &bl) == -1 && ch.spender(ch.ctx, other, 0, by, sizeof by, &bl) == -1 &&
              ch.spender(ch.ctx, f2id, 0, by, 10, &bl) == -1);
    }
    CHECK(ch.feerate(ch.ctx) == 3000);
    c.max_tip_age = 3600;                                      /* the last block is two days old */
    CHECK(chain_spv_ready(&c, why, sizeof why) == 0);
    chain_spv_free(&c);
    /* Headers a liar gave first do not keep a home out. The chain must hold min_work (the main chain has it from its built-in checkpoint:
     * a liar mines one of its own from a block of 2015 in days, and anyone on the path of a plain connection can be the first server).
     * Here 2^11 hashes: the forged chain, 1010 blocks from the checkpoint, further back than the look for a branch goes, holds 2022; the
     * real one, 1100 blocks, 2202. Below that work a chain gives way to a server's own from the checkpoint that holds more, and the
     * file follows; with it, it is the chain, and ready */
    {
        enum { FORGED = 1011, REAL = 1101 };
        static uint8_t forged[FORGED][80], real[REAL][80];
        const char *path = PZ_TEST_DIR "/t_chain_spv_headers.bin", *both[2];
        uint8_t cp[32];
        uint64_t tip = 0;
        server liar, truth, behind;
        spv_chain kept;
        long_chain(forged, FORGED, 1), long_chain(real, REAL, 2);
        start(&liar, (lies){.chain = forged, .nchain = FORGED});
        start(&truth, (lies){.chain = real, .nchain = REAL});
        start(&behind, (lies){.chain = real, .nchain = 600});
        pz_sha256d(W.hdr[0], 80, cp);
        remove(path);
        both[0] = liar.addr, both[1] = truth.addr;           /* the liar first: the real chain takes the place of its own */
        CHECK(chain_spv_init(&c, BTC_REGTEST, 0, cp, both, 2, path) && !c.min_work);
        c.timeout_ms = 3000, c.min_work = 11;
        CHECK(chain_spv_ready(&c, why, sizeof why) == 1 && spv_tip(&c.headers, &tip) && tip == REAL - 1 && !memcmp(spv_header(&c.headers, 1), real[1], 80));
        chain_spv_free(&c);
        CHECK(spv_init(&kept, BTC_REGTEST, 0, cp) && spv_load(&kept, path, (uint64_t)time(NULL)) && kept.n == REAL && !memcmp(kept.hdr + 80, real[1], 80));
        spv_free(&kept);
        remove(path);
        view(&c, &ch, &truth, &liar, NULL);                    /* the real chain first: it stays */
        c.min_work = 11;
        CHECK(chain_spv_ready(&c, why, sizeof why) == 1 && spv_tip(&c.headers, &tip) && tip == REAL - 1 && !memcmp(spv_header(&c.headers, 1), real[1], 80));
        chain_spv_free(&c);
        /* a first sync in progress, the real chain still below the work: the liar's own, with less, does not take its place, and the liar
         * is left alone; a server that is merely behind, its last block one of ours, is asked for no header */
        view(&c, &ch, &truth, &liar, &behind);
        c.min_work = 12;
        CHECK(chain_spv_ready(&c, why, sizeof why) == 0 && strstr(why, "too little work") && spv_tip(&c.headers, &tip) && tip == REAL - 1 &&
              !memcmp(spv_header(&c.headers, 1), real[1], 80) && c.conn[1].fd < 0 && c.conn[2].fd >= 0 && !behind.header_calls);
        chain_spv_free(&c);
        view(&c, &ch, &liar, NULL, NULL);                      /* the liar alone: its chain is kept, and is not the chain */
        c.min_work = 11;
        CHECK(chain_spv_ready(&c, why, sizeof why) == 0 && strstr(why, "too little work") && spv_tip(&c.headers, &tip) && tip == FORGED - 1);
        chain_spv_free(&c);
        stop(&liar), stop(&truth), stop(&behind);
    }
    /* headers from block 2 on: the prize of block 1 is below, and no scan of the address shows it (no header proves its block), but as a
     * prize= coin, named by its txid, it is the chain's: its value from its transaction, unspent as no server proves a spend. The coin of
     * block 2, spent in block 3, is spent by proof; one that no server has is not known */
    {
        const char *one[1] = {honest.addr};
        uint8_t cp2[32];
        payout_coin pc;
        pz_sha256d(W.hdr[2], 80, cp2);
        CHECK(chain_spv_init(&c, BTC_REGTEST, 2, cp2, one, 1, NULL));
        c.timeout_ms = 3000, ch = chain_spv_iface(&c);
        CHECK(ch.scan(ch.ctx, pspk, coins, 8) == 0 && ch.coin(ch.ctx, fid, 0, pspk, &pc) == 1 && pc.value == 100000000 && !memcmp(pc.txid, fid, 32));
        CHECK(ch.coin(ch.ctx, fid, 0, aspk, &pc) == 0 && ch.coin(ch.ctx, f2id, 0, pspk, &pc) == 0 && ch.coin(ch.ctx, other, 0, pspk, &pc) == -1);
        /* A sweep of the key of the address (a key found alone: pzpeer sweep, the solo payout of a home). Given the prize coins of the
         * address, it takes the prize, which no scan proves, and finds the other one spent. A prize coin no server gives, and it refuses: the
         * transaction would show the public key and leave the rest of the coins to whoever is first. So does a sweep that takes a coin
         * only with its proof (must_prove, pzpeer sweep) when a server lists one that none proves, here the prize below the checkpoint, given
         * or not: it names that server, as a coin left behind would go to whoever reads the public key */
        payout_coin prize_coins[3] = {{.vout = 0}, {.vout = 0}, {.vout = 0}};
        memcpy(prize_coins[0].txid, fid, 32), memcpy(prize_coins[1].txid, f2id, 32), memcpy(prize_coins[2].txid, other, 32);
        sweep_info si = {.rate = 50000};
        btc_tx sw;
        const char *no = sweep_tx(&ch, psec, prize_coins, 2, aspk, BTC_P2PKH_LEN, NULL, &si);
        CHECK(!no && si.listed == 1 && si.taken == 1 && btc_tx_parse(&sw, si.raw, si.len) && !memcmp(sw.in[0].prev_txid, fid, 32) &&
              sw.n_out == 1 && sw.out[0].value > 99980000 && btc_verify_p2pkh(&sw, 0, pspk, BTC_P2PKH_LEN));
        free(si.raw);
        no = sweep_tx(&ch, psec, prize_coins, 3, aspk, BTC_P2PKH_LEN, NULL, &si);
        CHECK(no && strstr(no, "did not answer") && !si.raw);
        c.must_prove = 1;
        no = sweep_tx(&ch, psec, prize_coins, 2, aspk, BTC_P2PKH_LEN, NULL, &si);
        CHECK(no && !si.raw && strstr(c.unproven, honest.addr) && strstr(c.unproven, "block 1)"));
        chain_spv_free(&c);
        /* a server that lists no coin hides no prize coin: its transaction is asked for by its id */
        const char *hides[1] = {hider.addr};
        CHECK(chain_spv_init(&c, BTC_REGTEST, 2, cp2, hides, 1, NULL));
        c.timeout_ms = 3000, ch = chain_spv_iface(&c);
        CHECK(!sweep_tx(&ch, psec, prize_coins, 2, aspk, BTC_P2PKH_LEN, NULL, &si) && btc_tx_parse(&sw, si.raw, si.len) && sw.n_in == 1 &&
              !memcmp(sw.in[0].prev_txid, fid, 32));
        free(si.raw);
        chain_spv_free(&c);
        /* From the checkpoint of the chain every coin is proven: a sweep needs no prize coin. A
         * server whose proofs prove nothing is asked in vain, and the sweep refuses; next to an honest one, which proves what it lists,
         * the sweep continues, whichever comes first */
        view(&c, &ch, &honest, NULL, NULL);
        c.must_prove = 1;
        CHECK(!sweep_tx(&ch, psec, NULL, 0, aspk, BTC_P2PKH_LEN, NULL, &si) && si.taken == 1 && btc_tx_parse(&sw, si.raw, si.len) &&
              !memcmp(sw.in[0].prev_txid, fid, 32));
        free(si.raw);
        chain_spv_free(&c);
        view(&c, &ch, &noproof, NULL, NULL);
        c.must_prove = 1;
        CHECK(sweep_tx(&ch, psec, NULL, 0, aspk, BTC_P2PKH_LEN, NULL, &si) && strstr(c.unproven, noproof.addr));
        c.must_prove = 100000001;                                  /* a coin worth less than a sweep takes: left, as it would be anyway */
        CHECK((no = sweep_tx(&ch, psec, NULL, 0, aspk, BTC_P2PKH_LEN, NULL, &si)) && strstr(no, "no confirmed coin") && !c.unproven[0]);
        chain_spv_free(&c);
        view(&c, &ch, &noproof, &honest, NULL);
        c.must_prove = 1;
        CHECK(!sweep_tx(&ch, psec, NULL, 0, aspk, BTC_P2PKH_LEN, NULL, &si) && si.taken == 1 && !c.unproven[0]);
        free(si.raw);
        chain_spv_free(&c);
        /* a node whose scan fails: no sweep, as the prize coins alone would leave the rest */
        session_chain node = {.scan = scan_fails, .coin = prize_there, .feerate = a_rate};
        CHECK((no = sweep_tx(&node, psec, prize_coins, 1, aspk, BTC_P2PKH_LEN, NULL, &si)) && strstr(no, "did not answer") && !si.raw);
    }

    /* a server that hides the coins: alone it gives none (a delay); next to an honest one the prize is there */
    view(&c, &ch, &hider, NULL, NULL);
    CHECK(ch.scan(ch.ctx, pspk, coins, 8) == 0);
    chain_spv_free(&c);
    view(&c, &ch, &hider, &honest, NULL);
    CHECK(ch.scan(ch.ctx, pspk, coins, 8) == 1 && coins[0].value == 100000000);
    CHECK(ch.feerate(ch.ctx) == 2000);                        /* the median of 2000 and 3000 is the lower one: a raise needs a majority */
    chain_spv_free(&c);

    /* a server that lists a spent coin and hides who spent it: alone it is believed (the first transaction would be refused by the
     * network: a delay); the honest one proves the spend, and the coin is dropped. Its absurd fee does not win the median of three */
    view(&c, &ch, &stale, NULL, NULL);
    CHECK(ch.scan(ch.ctx, pspk, coins, 8) == 2);
    chain_spv_free(&c);
    view(&c, &ch, &stale, &honest, &hider);
    CHECK(ch.scan(ch.ctx, pspk, coins, 8) == 1 && !memcmp(coins[0].txid, fid, 32));
    CHECK(ch.feerate(ch.ctx) == 3000);
    CHECK(ch.confirmations(ch.ctx, f2id, 0) == -1);
    chain_spv_free(&c);

    /* proofs that prove nothing: no coin, no confirmation */
    view(&c, &ch, &noproof, NULL, NULL);
    CHECK(ch.scan(ch.ctx, pspk, coins, 8) == 0 && ch.confirmations(ch.ctx, fid, 0) == 0 && ch.confirmations(ch.ctx, f2id, 0) == 0);
    chain_spv_free(&c);

    /* blocks without work: not taken, the chain ends where the work ends, and the server that announced them is left alone, as it could
     * hold every operation for a minute; next to an honest one the answers are the true ones */
    view(&c, &ch, &nowork, NULL, NULL);
    CHECK(ch.height(ch.ctx) == 4 && ch.scan(ch.ctx, pspk, coins, 8) == -1);
    chain_spv_free(&c);
    view(&c, &ch, &nowork, &honest, NULL);
    CHECK(ch.height(ch.ctx) == 4 && ch.scan(ch.ctx, pspk, coins, 8) == 1 && ch.confirmations(ch.ctx, fid, 0) == 4);
    chain_spv_free(&c);

    /* no server at all */
    {
        const char *nobody[1] = {"127.0.0.1:1"};
        uint8_t cp[32];
        pz_sha256d(W.hdr[0], 80, cp);
        CHECK(chain_spv_init(&c, BTC_REGTEST, 0, cp, nobody, 1, NULL));
        c.timeout_ms = 500;
        ch = chain_spv_iface(&c);
        CHECK(chain_spv_ready(&c, why, sizeof why) == 0 && ch.scan(ch.ctx, pspk, coins, 8) == -1 && ch.confirmations(ch.ctx, fid, 0) == -2);
        chain_spv_free(&c);
    }

    /* the payout: a transaction that spends the prize. Sent through a server that keeps it: not sent. Through it and an honest one: sent */
    btc_tx pay, forged;
    btc_tx_init(&pay);
    CHECK(btc_tx_add_in(&pay, fid, 0, BTC_SEQUENCE_FINAL) && btc_tx_add_out(&pay, 99990000, aspk, BTC_P2PKH_LEN));
    forged = pay;
    CHECK(btc_sign_p2pkh(&forged, 0, asec));                   /* signed by the wrong key */
    CHECK(btc_sign_p2pkh(&pay, 0, psec));
    uint8_t praw[BTC_TX_MAX_SIZE];
    const size_t pn = btc_tx_serialize(&pay, praw, sizeof praw);
    view(&c, &ch, &keeper, NULL, NULL);
    CHECK(!ch.broadcast(ch.ctx, praw, pn) && keeper.broadcasts == 1);
    chain_spv_free(&c);
    /* a transaction that spends the prize without a valid signature, shown from a mempool: the prize has not moved */
    pthread_mutex_lock(&W.mu);
    const int iforged = add_tx(&forged);
    pthread_mutex_unlock(&W.mu);
    view(&c, &ch, &honest, NULL, NULL);
    CHECK(ch.confirmations(ch.ctx, fid, 0) == 4);
    pthread_mutex_lock(&W.mu);
    W.t[iforged].height = -1;                                  /* gone from the mempool */
    pthread_mutex_unlock(&W.mu);
    chain_spv_free(&c);
    view(&c, &ch, &keeper, &honest, NULL);
    CHECK(ch.broadcast(ch.ctx, praw, pn) && honest.broadcasts == 1 && ch.broadcast(ch.ctx, praw, pn));   /* and again: known already */
    /* in the mempool, validly signed: not spent yet, for every server. One server could show a transaction that was never sent (the
     * second transaction a partner holds back), and F would not cancel: a spend counts once it is confirmed, by proof */
    CHECK(ch.confirmations(ch.ctx, fid, 0) == 4);
    chain_spv_free(&c);
    view(&c, &ch, &blind, &honest, NULL);
    CHECK(ch.confirmations(ch.ctx, fid, 0) == 4 && ch.scan(ch.ctx, pspk, coins, 8) == 1);
    /* confirmed: spent by proof; what it paid has one confirmation, then two; the headers grew by themselves */
    mine_block();
    uint8_t pid[32];
    CHECK(btc_tx_txid(&pay, pid));
    CHECK(ch.confirmations(ch.ctx, fid, 0) == -1 && ch.confirmations(ch.ctx, pid, 0) == 1);
    mine_block();
    CHECK(ch.height(ch.ctx) == 6 && ch.confirmations(ch.ctx, pid, 0) == 2);
    chain_spv_free(&c);

    /* the height is asked of the servers at most every tip_ms (sessions poll it); any other operation asks it as well */
    view(&c, &ch, &honest, NULL, NULL);
    c.tip_ms = 60000;
    CHECK(ch.height(ch.ctx) == 6);
    mine_block();
    CHECK(ch.height(ch.ctx) == 6 && ch.scan(ch.ctx, pspk, coins, 8) == 0 && ch.height(ch.ctx) == 7);
    chain_spv_free(&c);

    /* dust between a coin and its spend: 260 transactions to its script in the blocks between do not hide the spend. What each spends is
     * kept: the next look asks the server for few of them again */
    uint8_t dsec[32], dspk[BTC_P2PKH_LEN], did[32];
    spk_of("dusted", dsec, dspk);
    btc_tx dcoin, dspend;
    btc_tx_init(&dcoin), btc_tx_init(&dspend);
    CHECK(btc_tx_add_in(&dcoin, other, 7, BTC_SEQUENCE_FINAL) && btc_tx_add_out(&dcoin, 3000000, dspk, BTC_P2PKH_LEN) && btc_tx_txid(&dcoin, did));
    pthread_mutex_lock(&W.mu);
    add_tx(&dcoin);
    pthread_mutex_unlock(&W.mu);
    mine_block();
    for (int b = 0; b < 5; b++) {
        pthread_mutex_lock(&W.mu);
        for (int i = 0; i < 52; i++) {
            const int tag = 1000 + 52 * b + i;
            uint8_t prev[32];
            btc_tx d;
            btc_tx_init(&d);
            pz_sha256((const uint8_t *)&tag, sizeof tag, prev);
            CHECK(btc_tx_add_in(&d, prev, 0, BTC_SEQUENCE_FINAL) && btc_tx_add_out(&d, BTC_DUST, dspk, BTC_P2PKH_LEN));
            add_tx(&d);
        }
        pthread_mutex_unlock(&W.mu);
        mine_block();
    }
    CHECK(btc_tx_add_in(&dspend, did, 0, BTC_SEQUENCE_FINAL) && btc_tx_add_out(&dspend, 2990000, aspk, BTC_P2PKH_LEN) && btc_sign_p2pkh(&dspend, 0, dsec));
    pthread_mutex_lock(&W.mu);
    add_tx(&dspend);
    pthread_mutex_unlock(&W.mu);
    mine_block();
    view(&c, &ch, &honest, NULL, NULL);
    CHECK(ch.confirmations(ch.ctx, did, 0) == -1);
    pthread_mutex_lock(&W.mu);
    const int gets = honest.gets;
    pthread_mutex_unlock(&W.mu);
    CHECK(ch.confirmations(ch.ctx, did, 0) == -1);
    pthread_mutex_lock(&W.mu);
    CHECK(honest.gets - gets < 60);
    pthread_mutex_unlock(&W.mu);
    chain_spv_free(&c);

    /* a server that hides the coins and answers slowly, next to an honest one that lists 256 of them: it has op_ms for the whole
     * operation, not for every coin it did not list (on the main chain, hours) */
    server slow;
    start(&slow, (lies){.hide_unspent = true, .slow_scan_ms = 100});
    view(&c, &ch, &slow, &honest, NULL);
    c.op_ms = 2000;
    const int64_t t1 = sys_now_ms();
    CHECK(ch.scan(ch.ctx, dspk, coins, 8) >= 0 && sys_now_ms() - t1 < 20000);
    chain_spv_free(&c);

    /* a coin spent by a transaction of 17 inputs, more than a btc_tx holds: every input of it is looked at, as a wallet that sweeps many
     * coins at once spends so */
    btc_tx fund4;
    uint8_t f4id[32];
    btc_tx_init(&fund4);
    CHECK(btc_tx_add_in(&fund4, other, 11, BTC_SEQUENCE_FINAL) && btc_tx_add_out(&fund4, 700000, pspk, BTC_P2PKH_LEN) && btc_tx_txid(&fund4, f4id));
    pthread_mutex_lock(&W.mu);
    add_tx(&fund4);
    pthread_mutex_unlock(&W.mu);
    mine_block();
    pthread_mutex_lock(&W.mu);
    add_big(f4id, 0, aspk);
    pthread_mutex_unlock(&W.mu);
    view(&c, &ch, &honest, NULL, NULL);
    CHECK(ch.confirmations(ch.ctx, f4id, 0) == 1);             /* in the mempool: no spend yet */
    mine_block();
    CHECK(ch.confirmations(ch.ctx, f4id, 0) == -1);
    chain_spv_free(&c);

    /* A sweep takes every coin worth its input at once, here 20, and leaves the dust: a second transaction would come after the first
     * showed the public key */
    uint8_t msec[32], mspk[BTC_P2PKH_LEN];
    spk_of("many", msec, mspk);
    pthread_mutex_lock(&W.mu);
    for (int t = 0; t < 3; t++) {
        btc_tx f;
        btc_tx_init(&f);
        CHECK(btc_tx_add_in(&f, other, 20 + (uint32_t)t, BTC_SEQUENCE_FINAL));
        for (int o = 0; o < (t < 2 ? 10 : 2); o++) CHECK(btc_tx_add_out(&f, t < 2 ? 100000 + 10 * (uint64_t)o + (uint64_t)t : BTC_DUST, mspk, BTC_P2PKH_LEN));
        add_tx(&f);
    }
    pthread_mutex_unlock(&W.mu);
    mine_block();
    view(&c, &ch, &honest, NULL, NULL);
    c.must_prove = 1;
    sweep_info si = {.rate = 50000};
    const btc_out to_a = {.script_len = BTC_P2PKH_LEN};
    size_t nop = 0;
    uint8_t *ops = NULL;
    CHECK(!sweep_tx(&ch, msec, NULL, 0, aspk, BTC_P2PKH_LEN, NULL, &si) && si.listed == 22 && si.taken == 20 && si.total == 2000910 &&
          si.fee == btc_fee(btc_vsize_p2pkh(20, &to_a, 1), 50000) && (ops = btc_tx_outpoints(si.raw, si.len, &nop)) && nop == 20);
    free(ops), free(si.raw);
    chain_spv_free(&c);

    /* The first sync, from the checkpoint to the tip, takes several operations (on the main chain some 640 000 headers, a minute of each
     * server an operation): ready continues while they bring headers, so that no session waits for them */
    server drip;
    start(&drip, (lies){.chunk = 1, .slow_ms = 100});          /* some 9 headers an operation: 17 take two at least (wide margins for slow CI) */
    view(&c, &ch, &drip, NULL, NULL);
    c.op_ms = 1000;
    uint64_t synced = 0;
    const int ready = chain_spv_ready(&c, why, sizeof why);
    (void)spv_tip(&c.headers, &synced);
    CHECK(ready == 1 && synced == (uint64_t)W.nb - 1);
    if (ready != 1 || synced != (uint64_t)W.nb - 1) fprintf(stderr, "t_chain_spv: the first sync stopped at block %llu of %d (%d: %s)\n", (unsigned long long)synced, W.nb - 1, ready, why);
    chain_spv_free(&c);

    stop(&honest), stop(&hider), stop(&stale), stop(&noproof), stop(&nowork), stop(&keeper), stop(&blind);
    stop(&slow), stop(&drip);
    secp256k1_context_destroy(ctx);
    TEST_DONE("t_chain_spv");
}
