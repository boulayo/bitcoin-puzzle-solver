/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* SPDX-FileCopyrightText: 2026 Leonardo Boulay */
/* session.c - the session of a coincidence (see session.h). The steps, each a message both sides send and then read:
 *   hello   the pair, a nonce, the tiny-coin script, the version of the terms and the payout script;
 *   proof   the proof of possession of this home's record, over the partner's nonce (it shows the distance, hence the piece);
 *   second  the second transaction of an earlier payout of the pair, if either side has one;
 *   fee     the fee rate proposed, once the chain was found up to date: neither is asked before the partner proved its point; then that
 *           earlier payout is settled, before anything else;
 *   coins   the outpoints of the coins of the puzzle each side sees: both take those both see;
 *   plan    the hash of the first transaction each side built on its own; then the two-party signing, the broadcast, one confirmation;
 *   plan    the hash of the second; F gives the signature of its tiny coin, then the two-party signing in which S gets the whole signature
 *           first (it plays the party of pzsign that gets the signatures and gives them to the other); then S broadcasts, and F waits
 *           cancel_blocks blocks for the prize to move and else cancels.
 * Party 0 owns the smaller identity; F (the party whose tiny coin goes into the second transaction) comes from the point and the types
 * (pieces_party_f): no identity changes it, but once two walks met every later point of both is a coincidence too, so a home that
 * looks them up can open the session on the one that makes it F, or S. It gains little by it: S gets the signatures first (sign_jointly)
 * and the odd satoshi, F the tiny coin and the cancel, and the limits of the payouts bound what either part can cost the other. */
#include "dbg.h"
#include "session.h"
#include "signer.h"
#include "sys.h"
#include <pzcore/hash.h>
#include <pzcore/seal.h>
#include <errno.h>
#include <secp256k1_extrakeys.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define HELLO_FIXED (2 * RECORD_LEN + 32 + BTC_P2PKH_LEN + 2)
#define CHUNK 65000                         /* a piece of a pzsign message in one S_SIGNER */
_Static_assert(1 + HELLO_FIXED + BTC_SPK_MAX <= SESSION_HELLO_MAX, "a hello fits in SESSION_HELLO_MAX");
#define HELLO_MS 30000                      /* the longest wait for the hello and the proof of the partner, which it makes at once */
#define LIMIT_LINES 1024                    /* lines of the file of the limit: of a network 3, of own points no more than the failed
                                             * signings of the home (64 in home.c), and those of the payouts of 30 days (limit_add) */
#define LIMIT_WINDOW_S (30 * 86400)         /* the failures on a network and the payouts count for 30 days from the first (limit_add) */
#define ALIVE_MS 60000                      /* S_ALIVE while waiting for blocks: an idle channel is cut by NATs and relays */
#define ASK_MS 60000                        /* a chain that did not answer about an output is asked again after this, while a wait lasts */
#define BLOCK_MS (20 * 60000)               /* twice the mean time of a block: the measure of a wait when the chain stops */
#define SIGN_MS (15 * 60000)                /* the longest relay of a signing (one takes seconds) */

typedef struct {
    const session_cfg *c;
    record pair[2];
    int me, F;
    uint8_t eid[32], my_x[32];
    uint8_t nonce[2][32];                   /* of party 0 and party 1: fresh in every session */
    int wait_ms;                            /* the wait for a message of the partner now */
    bool proved;                            /* the partner proved its distance */
    payout_terms t;
    char *why;
    size_t whylen;
    char tag[9];                            /* the first digits of the id of the pair, as the terminal names it */
} sess;

/* the measure of a wait for blocks when the chain stops */
static int64_t block_ms(const sess *s) { return s->c->block_ms > 0 ? s->c->block_ms : BLOCK_MS; }

/* The session stops: the reason for the caller, and for the partner, which then does not wait. Always false. */
static bool stop(sess *s, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s->why, s->whylen, fmt, ap);
    va_end(ap);
    dbg("session %s stops: %s", s->tag, s->why);
    uint8_t m[1 + 200] = {S_ABORT};
    const size_t n = strlen(s->why) < 200 ? strlen(s->why) : 200;
    memcpy(m + 1, s->why, n);
    (void)s->c->chan->send(s->c->chan->ctx, m, 1 + n);         /* best effort: the partner stops at once instead of waiting */
    return false;
}

/* a step that matters to the owner, for the terminal */
static void note(const sess *s, const char *fmt, ...)
{
    char line[300];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    dbg("session %s: %s", s->tag, line);
    if (s->c->say) s->c->say(s->c->user, line);
}

static bool send_msg(sess *s, uint8_t type, const uint8_t *p, size_t len)
{
    uint8_t m[SESSION_MSG_MAX];
    if (len + 1 > sizeof m) return false;
    m[0] = type;
    if (len) memcpy(m + 1, p, len);
    if (type != S_ALIVE) dbg("session %s > type %u len %zu", s->tag, type, len);
    return s->c->chan->send(s->c->chan->ctx, m, len + 1);
}

/* the next message, which must be of the given type; an abort of the partner gives its reason */
static bool recv_msg(sess *s, uint8_t type, uint8_t *p, size_t cap, size_t *len)
{
    uint8_t m[SESSION_MSG_MAX];
    size_t n;
    /* S_ALIVE, sent while the partner waits for blocks (its chain may be behind ours), gives another wait only once the partner proved
     * its distance, and for 2 hours at most: else anyone could hold a session with it. Each recv waits wait_ms, the same as for the
     * relay of a signing (the timeout of the connection is not changed while two threads use it). */
    const int64_t last = sys_now_ms() + (s->proved ? 6 * block_ms(s) : s->wait_ms);
    int64_t until = sys_now_ms() + s->wait_ms;
    do {
        if (sys_now_ms() > until || !s->c->chan->recv(s->c->chan->ctx, m, sizeof m, &n, s->wait_ms) || n == 0)
            return stop(s, "the partner did not answer");
        const int64_t next = sys_now_ms() + s->wait_ms, more = next < last ? next : last;
        if (m[0] == S_ALIVE && more > until) until = more;       /* never shorter */
    } while (m[0] == S_ALIVE);
    if (m[0] == S_ABORT) {                                      /* its words go into our log: printable characters only */
        char r[201];
        size_t k = 0;
        for (size_t i = 1; i < n && k < 200; i++) r[k++] = m[i] >= 0x20 && m[i] < 0x7f ? (char)m[i] : '?';
        r[k] = 0;
        snprintf(s->why, s->whylen, "the partner stopped: %s", r);
        dbg("session %s < abort: %s", s->tag, r);
        return false;
    }
    if (m[0] != type || n - 1 > cap) return stop(s, "the partner sent an unexpected message (type %d)", m[0]);
    memcpy(p, m + 1, n - 1), *len = n - 1;
    dbg("session %s < type %u len %zu", s->tag, type, n - 1);
    return true;
}

/* ---- the channel kept alive ---- */

static int alive_every(const sess *s) { return s->c->alive_ms > 0 ? s->c->alive_ms : ALIVE_MS; }

/* an S_ALIVE when it is time, while this side waits for blocks: an idle channel is cut by NATs and relays (the partner may have closed it:
 * that is no error) */
static void beat(sess *s, int64_t *next)
{
    if (sys_now_ms() >= *next) (void)send_msg(s, S_ALIVE, NULL, 0), *next = sys_now_ms() + alive_every(s);
}

/* S_ALIVE goes to the partner, which may wait for a message, from alive_start to alive_stop: while this side asks its chain something
 * that can take longer than the partner waits (a scan of bitcoind's whole set half an hour, slow servers minutes). The partner would
 * give up, and this side, reading its next message later, start a signing nobody answers. */
typedef struct {
    sess *s;
    atomic_bool stop;
    pthread_t t;
    bool on;
} alive;

static void *alive_main(void *arg)
{
    alive *a = arg;
    for (int64_t next = sys_now_ms() + alive_every(a->s); !atomic_load(&a->stop); sys_sleep_ms(200)) beat(a->s, &next);
    return NULL;
}

static void alive_start(alive *a, sess *s)
{
    a->s = s, atomic_init(&a->stop, false);
    a->on = pthread_create(&a->t, NULL, alive_main, a) == 0;
}

static void alive_stop(alive *a)
{
    atomic_store(&a->stop, true);
    if (a->on) pthread_join(a->t, NULL);
}

/* ---- the hello and the proofs ---- */

static uint64_t be64(const uint8_t *p)
{
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v = v << 8 | p[i];
    return v;
}

static bool hello(sess *s)
{
    const session_cfg *c = s->c;
    secp256k1_xonly_pubkey xo;
    if (!secp256k1_keypair_xonly_pub(c->ctx, &xo, NULL, c->identity) || !secp256k1_xonly_pubkey_serialize(c->ctx, s->my_x, &xo))
        return stop(s, "no identity");
    if (memcmp(c->mine.owner, s->my_x, 32)) return stop(s, "the point given as this home's has another owner");
    if (!record_check(c->ctx, c->net, &c->mine) || !record_check(c->ctx, c->net, &c->theirs) || !pieces_order(&c->mine, &c->theirs, s->pair))
        return stop(s, "this pair gives no key (an invalid point, two different points, two of the same kind or of the same home)");
    s->me = memcmp(s->pair[0].owner, s->my_x, 32) == 0 ? 0 : 1;
    pieces_eid(c->net, s->pair, s->eid);
    s->F = pieces_party_f(c->net, s->pair);
    const int you = 1 - s->me;
    uint8_t m[HELLO_FIXED + BTC_SPK_MAX], in[sizeof m], coin_spk[BTC_P2PKH_LEN];
    size_t n;
    /* the nonce: the partner's proof is made over it, and with the partner's it makes the ids of the signings of this session, which
     * must never repeat (a signing id names the parties of pzsign, and a pair can have more than one session) */
    if (!sys_random(s->nonce[s->me], 32)) return stop(s, "no randomness from the system");
    if (!btc_key_script(c->coin_sec, coin_spk)) return stop(s, "invalid coin key");
    record_encode(&c->mine, m);
    record_encode(&c->theirs, m + RECORD_LEN);
    memcpy(m + 2 * RECORD_LEN, s->nonce[s->me], 32);
    memcpy(m + 2 * RECORD_LEN + 32, coin_spk, BTC_P2PKH_LEN);
    m[HELLO_FIXED - 2] = PAYOUT_TERMS;
    m[HELLO_FIXED - 1] = (uint8_t)c->pay_len;
    memcpy(m + HELLO_FIXED, c->pay_spk, c->pay_len);
    if (!send_msg(s, S_HELLO, m, HELLO_FIXED + c->pay_len) || !recv_msg(s, S_HELLO, in, sizeof in, &n)) return false;
    if (n < HELLO_FIXED || n != (size_t)HELLO_FIXED + in[HELLO_FIXED - 1] || !record_same(in, m + RECORD_LEN) || !record_same(in + RECORD_LEN, m))
        return stop(s, "the hello of the partner is not about the same pair");
    memcpy(s->nonce[you], in + 2 * RECORD_LEN, 32);
    /* the terms: both sides fill them the same way from the two hellos */
    payout_terms *t = &s->t;
    uint8_t h160[20];
    pz_hash160(c->pubkey33, 33, h160);
    btc_script_p2pkh(h160, t->puzzle_spk);
    memcpy(t->coin_spk[s->me], coin_spk, BTC_P2PKH_LEN);
    memcpy(t->coin_spk[you], in + 2 * RECORD_LEN + 32, BTC_P2PKH_LEN);
    if (!btc_script_is_p2pkh(t->coin_spk[you], BTC_P2PKH_LEN, NULL)) return stop(s, "the tiny coin of the partner is not P2PKH");
    memcpy(t->pay_spk[s->me], c->pay_spk, c->pay_len), t->pay_len[s->me] = c->pay_len;
    memcpy(t->pay_spk[you], in + HELLO_FIXED, in[HELLO_FIXED - 1]), t->pay_len[you] = in[HELLO_FIXED - 1];
    /* anything but the script of a standard address would make the transaction non-standard */
    if (!btc_script_standard(t->pay_spk[you], t->pay_len[you]) || !btc_script_standard(c->pay_spk, c->pay_len))
        return stop(s, "a payout address is not standard");
    t->f = s->F;
    const unsigned v = in[HELLO_FIXED - 2] < PAYOUT_TERMS ? in[HELLO_FIXED - 2] : PAYOUT_TERMS;   /* the older of the two versions */
    if (!payout_author(v, t)) return stop(s, "the partner proposes payout terms that this home does not know (version %u)", v);
    /* the proofs of possession: each over the nonce of the other */
    uint8_t proof[64], their_proof[64];
    if (!record_prove(c->ctx, c->net, &c->mine, c->d, c->theirs.owner, s->nonce[you], proof)) return stop(s, "the distance does not fit the record");
    if (!send_msg(s, S_PROOF, proof, 64) || !recv_msg(s, S_PROOF, their_proof, 64, &n)) return false;
    if (n != 64 || !record_proof_ok(c->ctx, c->net, &c->theirs, s->my_x, s->nonce[s->me], their_proof)) return stop(s, "the partner did not prove its piece of the key");
    s->proved = true;
    note(s, "the partner proved it holds the other piece of the key");
    return !c->on_proved || c->on_proved(c->user) || stop(s, "this point already has a pair");
}

/* The fee rate of the payout, after the proofs: the chain is asked only then, so a stranger's hello costs this home nothing of it.
 * Twice what the chain estimates, and never little: these transactions move a prize, and no fee is large beside it. The higher of the
 * two homes, but not one far above this home's: every try of the payout pays it from the prize. The lower sizes the tiny coin
 * (payout_tiny), which F keeps whole when a try fails: a partner F that proposes a high rate gets little more for it. */
static bool fees(sess *s)
{
    const session_cfg *c = s->c;
    uint8_t m[8], in[8];
    size_t n;
    alive al;
    alive_start(&al, s);                                        /* servers can be slow to estimate */
    uint64_t fr = 2 * c->chain->feerate(c->chain->ctx);
    alive_stop(&al);
    if (fr < c->min_feerate) fr = c->min_feerate;
    if (fr > c->max_feerate) fr = c->max_feerate;
    for (int b = 0; b < 8; b++) m[b] = (uint8_t)(fr >> (56 - 8 * b));
    if (!send_msg(s, S_FEE, m, 8) || !recv_msg(s, S_FEE, in, 8, &n)) return false;
    const uint64_t theirs = n == 8 ? be64(in) : 0;
    if (n != 8 || theirs > 2 * fr) return stop(s, "the partner's fee rate of %.1f sat/vB is more than twice this home's %.1f", theirs / 1000.0, fr / 1000.0);
    s->t.feerate = fr > theirs ? fr : theirs, s->t.low_feerate = fr > theirs ? theirs : fr;
    dbg("session %s terms: party %d, F is party %d, fee rate mine %llu theirs %llu sat/kvB, tiny coin %llu sat", s->tag, s->me, s->F,
        (unsigned long long)fr, (unsigned long long)theirs, (unsigned long long)payout_tiny(&s->t));
    return s->t.feerate <= c->max_feerate ||
           stop(s, "a fee rate of %.1f sat/vB, above the limit of %.1f", s->t.feerate / 1000.0, c->max_feerate / 1000.0);
}

/* ---- the plan of a transaction: both build it, both compare its hash ---- */

/* a transaction in the debug log, whole: it is public as soon as it is sent */
static void dbg_tx(const sess *s, const char *what, const btc_tx *tx)
{
    uint8_t raw[BTC_TX_MAX_SIZE];
    static _Thread_local char hex[2 * BTC_TX_MAX_SIZE + 1];
    const size_t n = btc_tx_serialize(tx, raw, sizeof raw);
    pz_hex_encode(raw, n, hex);
    dbg("session %s tx %s: %s", s->tag, what, hex);
}

static bool plan(sess *s, const btc_tx *tx)
{
    uint8_t raw[BTC_TX_MAX_SIZE], m[11 + BTC_TX_MAX_SIZE], h[32], theirs[32];
    const size_t n = btc_tx_serialize(tx, raw, sizeof raw);
    size_t got;
    memcpy(m, "pznet1/plan", 11);
    memcpy(m + 11, raw, n);
    pz_sha256(m, 11 + n, h);
    dbg_tx(s, "plan", tx);
    if (!n || !send_msg(s, S_PLAN, h, 32) || !recv_msg(s, S_PLAN, theirs, 32, &got)) return false;
    return got == 32 && !memcmp(h, theirs, 32) ? true : stop(s, "the two homes built different transactions");
}

/* ---- the limit of failed signings (session_limit) ---- */

/* the lines of the file, but those whose window is over (they count nothing); false when it is there but cannot be read whole (no
 * signing then: the count is not known) */
static bool limit_read(const char *path, uint8_t (*key)[32], unsigned *count, int64_t *since, int *n, int64_t now)
{
    *n = 0;
    FILE *f = sys_fopen(path, "r");
    if (!f) return errno == ENOENT;
    char line[128], hex[65];
    bool ok = true;
    while (ok && fgets(line, sizeof line, f)) {
        unsigned v;
        long long t = 0;
        ok = sscanf(line, "%64s %u %lld", hex, &v, &t) >= 2 && *n < LIMIT_LINES && strlen(hex) == 64 && pz_unhex(hex, 64, key[*n]);
        if (ok && (!t || now - t < LIMIT_WINDOW_S)) since[*n] = t, count[(*n)++] = v;
    }
    ok = ok && !ferror(f);
    fclose(f);
    return ok;
}

/* written whole or not at all (a crash leaves either). Lines at 0 are left out */
static bool limit_write(const char *path, uint8_t (*key)[32], const unsigned *count, const int64_t *since, int n)
{
    char hex[65];
    FILE *f = sys_new_file(path, false);
    bool ok = f != NULL;
    for (int i = 0; ok && i < n; i++) {
        pz_hex_encode(key[i], 32, hex);
        ok = !count[i] || (since[i] ? fprintf(f, "%s %u %lld\n", hex, count[i], (long long)since[i]) : fprintf(f, "%s %u\n", hex, count[i])) > 0;
    }
    return sys_new_file_done(f, path, ok);
}

/* d (+1 or -1) to the failed signings of this home's point, of the home and of the network, or (payout) to the payouts that did not pay
 * of the point and of the home; +1 is refused at a limit, and 0 only checks. The failures on the network and the payouts count from the
 * first of them for LIMIT_WINDOW_S, and then start again: a partner that spoils its messages, or makes the payouts fail, can stop this
 * home on the network for that long, not forever (a payout risks no secret, only a fee and a tiny coin of the prize). The failures of a
 * point never expire: its piece is what a bug of the signer would leak. Nor do those of the home on the network, by its identity: the
 * points a walk finds after it met another have pieces that differ by sums of public jumps, so each new one would give the partner new
 * failures on the same secret, a few every 30 days without end; at that limit only a new home seed, with new walks, signs again. A line
 * of failures of a point is above 0 only while that of the home is, and one of payouts lasts 30 days, so the lines of a network stay
 * few. False with the reason in why (mu held) */
static bool limit_add(const sess *s, int d, bool payout, char *why, size_t whylen)
{
    const session_limit *l = s->c->limit;
    uint8_t key[LIMIT_LINES][32];
    unsigned count[LIMIT_LINES];
    int64_t since[LIMIT_LINES];
    const int64_t now = (int64_t)time(NULL);
    int n;
    if (!limit_read(l->path, key, count, since, &n, now)) return snprintf(why, whylen, "the count of failed signings cannot be read"), false;   /* no path: the partner is told */
    /* the pair by this home's point, on this network: the piece of this home is that of its point, and the partner can change any byte of
     * its own record (a new session id each time) */
    uint8_t m[11 + 64], pair[32], ever[32];
    memcpy(m, payout ? "pznet1/paid" : "pznet1/fail", 11), memcpy(m + 11, s->c->net->fp, 32), memcpy(m + 43, s->c->mine.x, 32);
    pz_sha256(m, sizeof m, pair);
    memcpy(m, payout ? "pznet1/pays" : "pznet1/ever", 11), memcpy(m + 43, s->my_x, 32);
    pz_sha256(m, sizeof m, ever);
    const uint8_t *which[3] = {pair, ever, s->c->net->fp};
    const unsigned max[3] = {payout ? l->pay_max : l->point_max, payout ? l->pay_ever_max : l->ever_max, l->max};
    static const char *const what[2][3] = {{"failed signings for this point", "failed signings of this home on this network",
                                            "failed signings on this network in 30 days"},
                                           {"unpaid payouts for this point in 30 days",
                                            "unpaid payouts of this home on this network in 30 days"}};
    const int lines = payout ? 2 : 3;
    int at[3];
    bool refused = false;
    for (int w = 0; w < lines && !refused; w++) {
        for (at[w] = 0; at[w] < n && memcmp(key[at[w]], which[w], 32); at[w]++) {}
        if (at[w] == n) {
            if (n == LIMIT_LINES) return snprintf(why, whylen, "the count of failed signings is full"), false;
            memcpy(key[n], which[w], 32), count[n] = 0, since[n++] = 0;
        }
        unsigned *k = &count[at[w]];
        int64_t *t = &since[at[w]];
        if ((w == 2 || payout) && (!*k || now - *t >= LIMIT_WINDOW_S)) *k = 0, *t = now;   /* a window: new, or over */
        if ((refused = d >= 0 && *k >= max[w]))
            snprintf(why, whylen, "%u %s: the limit is reached (docs/NETWORK.md 7.5)%s", *k, what[payout][w],
                     w == 1 && !payout ? ". To continue, move home.seed away and start again, with new walks and new pieces" : "");
    }
    for (int w = 0; w < lines && d && !refused; w++) count[at[w]] = d > 0 ? count[at[w]] + 1 : count[at[w]] ? count[at[w]] - 1 : 0;
    if (d && !refused)
        if (!limit_write(l->path, key, count, since, n)) return snprintf(why, whylen, "cannot write the count of failed signings"), false;
    return !refused;
}

/* limit_add under the lock, the reason into the session's (no limit: always). A count taken off (d < 0) that cannot be written stops
 * nothing: what it counted went well */
static bool limit_try(sess *s, int d, bool payout)
{
    session_limit *l = s->c->limit;
    char why[300];
    if (!l) return true;
    pthread_mutex_lock(&l->mu);
    const bool ok = limit_add(s, d, payout, why, sizeof why);
    pthread_mutex_unlock(&l->mu);
    if (!ok && d < 0) dbg("session %s: %s", s->tag, why);
    return ok || (d >= 0 && stop(s, "%s", why));
}

/* whether this home may still sign for the pair: asked before the plan, so that a home at its limit stops before the partner's pzsign
 * starts, which would then count a failure of its own */
static bool limit_ok(sess *s) { return limit_try(s, 0, false) && limit_try(s, 0, true); }

/* d to the payouts of the pair that did not pay (+1 before the signing of a first transaction, -1 once paid or when this home did not
 * get that transaction signed): every try spends a fee and a tiny coin of the prize (a partner that holds the second transaction back,
 * an old copy of the first sent before the new one). A first transaction that S alone holds signed (it gets the signatures first) is a
 * try of F only once it is in a block (watch_check): S that keeps it and sends nothing could otherwise use up the tries of F at no
 * cost, and S that sends it takes a fee off the prize each time, which a mining S collects, so the tries bound that too */
static bool limit_payout(sess *s, int d) { return limit_try(s, d, true); }

/* The coin that the first transaction of an earlier try would spend, kept by F when its signing of that transaction failed (the partner,
 * S, gets the signatures first and may hold it, to send it when it likes): once it is spent in a block, that transaction, or another one
 * that took the prize, went through, and the try counts as one of F's payouts that did not pay, as it would have had F got the
 * signatures; so a partner that holds and sends the first transaction, taking a fee off the prize each time, does it 5 times on a point
 * and 10 in 30 days at most, and no more. A coin still unspent stays watched; one the chain does not answer about ends the session.
 * The caller keeps the record (on_paid). */
static bool watch_check(sess *s)
{
    session_paid *p = s->c->paid;
    if (!p || !p->watching) return true;
    uint32_t vout = 0;
    for (int b = 0; b < 4; b++) vout |= (uint32_t)p->watch[32 + b] << (8 * b);
    const int k = s->c->chain->confirmations(s->c->chain->ctx, p->watch, vout);
    if (k == -2) return stop(s, "the chain did not say whether the first transaction of an earlier try, which the partner may hold, went through");
    if (k != -1) return true;                                     /* unspent, or in the mempool, where it could still be left: watched still */
    p->watching = false;
    if (s->c->on_paid) s->c->on_paid(s->c->user, p);
    note(s, "the coin of an earlier try is spent: the first transaction of that try, which the partner alone held signed, or another one, "
            "took it. The try counts as a payout that did not pay");
    return limit_payout(s, +1);
}

/* F keeps the coin of a first transaction whose signing failed on its side, or forgets the one it kept (the caller keeps the record) */
static void watch_set(sess *s, const btc_tx *a)
{
    session_paid *p = s->c->paid;
    if (!p || (!a && !p->watching)) return;
    if (a) {
        memcpy(p->watch, a->in[0].prev_txid, 32);
        for (int b = 0; b < 4; b++) p->watch[32 + b] = (uint8_t)(a->in[0].prev_vout >> (8 * b));
    }
    p->watching = a != NULL;
    if (s->c->on_paid) s->c->on_paid(s->c->user, p);
}

/* ---- the two-party signing: pzsign here, its messages relayed to the partner's ---- */

typedef struct {
    sess *s;
    signer sg;
    bool heard;                             /* a whole message of the partner's pzsign came */
    uint8_t *result;                        /* the answer of pzsign (0x82), when it gave one */
    bool no_signatures;                     /* it ended as P2 that gave all its messages, without the signatures of P1 (0x84) */
    atomic_bool in_done;                    /* the partner's messages are all given to pzsign, whose input is closed */
    size_t result_len;
} relay;

/* pzsign to the partner: its messages, in pieces of at most CHUNK; then the end of this side's messages, which says whether pzsign gave
 * its answer. An error of pzsign is not relayed: its reason would tell the partner which check failed, and a failure must say nothing
 * of where it happened. */
static bool send_chunks(relay *r, const uint8_t *p, size_t len)
{
    uint8_t m[1 + CHUNK];
    do {
        const size_t n = len < CHUNK ? len : CHUNK;
        m[0] = len > CHUNK;
        memcpy(m + 1, p, n);
        if (!send_msg(r->s, S_SIGNER, m, 1 + n)) return false;
        p += n, len -= n;
    } while (len);
    return true;
}

static void *relay_out(void *arg)
{
    relay *r = arg;
    uint8_t *p = NULL, type = 0;
    size_t len;
    bool up = true;                                             /* pzsign is read to its end even when the partner is gone: its answer is ours */
    while (signer_recv(&r->sg, &type, &p, &len, r->s->wait_ms) && type == SIGNER_OUT) up = up && send_chunks(r, p, len), free(p), p = NULL;
    /* no answer yet: pzsign waits for messages of the partner, whose relay may last one wait more (keep-alives); once its input is
     * closed it answers at once */
    for (const int64_t until = sys_now_ms() + 2LL * r->s->wait_ms; !p && !atomic_load(&r->in_done) && sys_now_ms() < until;) sys_sleep_ms(50);
    if (!p && atomic_load(&r->in_done) && signer_recv(&r->sg, &type, &p, &len, 5000) && type == SIGNER_OUT) free(p), p = NULL;
    if (p && type == SIGNER_RESULT) r->result = p, r->result_len = len, p = NULL;
    r->no_signatures = p && type == SIGNER_NO_SIGNATURES;
    free(p);
    const uint8_t st = r->result != NULL;
    (void)send_msg(r->s, S_SIGNED, &st, 1);
    return NULL;
}

/* the partner to pzsign: pieces joined into whole messages. Only a whole message is progress: keep-alives or pieces that never end a
 * message cannot hold this side here (the partner would keep the other side from its cancel, or from its signatures), and a signing
 * ends within SIGN_MS whatever comes (each bound checked when a message comes, or at the end of a wait: one more wait at most). */
static void *relay_in(void *arg)
{
    relay *r = arg;
    uint8_t *msg = NULL, m[SESSION_MSG_MAX];
    size_t len = 0;
    const int64_t start = sys_now_ms();
    int64_t progress = start;
    for (;;) {
        size_t n;
        const bool got = r->s->c->chan->recv(r->s->c->chan->ctx, m, sizeof m, &n, r->s->wait_ms);
        const int64_t now = sys_now_ms();
        if (!got || n < 1 || now - progress > r->s->wait_ms || now - start > SIGN_MS) break;
        if (m[0] == S_ALIVE) continue;
        if (m[0] != S_SIGNER || n < 2 || len + n - 2 > SIGNER_FRAME_MAX) break;   /* S_SIGNED, S_ABORT, or anything else */
        uint8_t *grown = realloc(msg, len + n - 2 + 1);
        if (!grown) break;
        msg = grown;
        memcpy(msg + len, m + 2, n - 2);
        len += n - 2;
        if (m[1]) continue;                                     /* more pieces follow */
        const bool ok = signer_send(&r->sg, SIGNER_IN, msg, len);
        len = 0, progress = now, r->heard = true;
        if (!ok) break;
    }
    free(msg);
    signer_end_input(&r->sg);                                   /* nothing more for pzsign: at the end of its input it gives its answer */
    atomic_store(&r->in_done, true);
    return NULL;
}

/* signs the first n inputs of tx (which spend the puzzle address) with the partner: 1 when every one of them is a valid spend, 0 when the
 * signing failed after the partner's messages (the partner may have the signatures), -1 when nothing could be signed (the limit refused
 * it, pzsign did not start, no message of the partner's pzsign came). The run counts as failed until it gives valid signatures. */
static int sign_jointly(sess *s, btc_tx *tx, size_t n, char tag)
{
    const session_cfg *c = s->c;
    uint8_t digests[PAYOUT_MAX_COINS][32], piece[32], pub[2][33], run[12 + 32 + 64];
    if (n > PAYOUT_MAX_COINS || !payout_digests(tx, s->t.puzzle_spk, n, digests)) return stop(s, "no digests"), -1;
    for (int i = 0; i < 2; i++) {
        secp256k1_pubkey X;
        size_t l = 33;
        if (!pieces_public(c->ctx, c->net, c->base, s->pair, i, &X) || !secp256k1_ec_pubkey_serialize(c->ctx, pub[i], &l, &X, SECP256K1_EC_COMPRESSED))
            return stop(s, "no public piece"), -1;
    }
    /* each signing has an id of its own, new in every session: the pair, the transaction, the nonces of both */
    memcpy(run, "pznet1/run/", 11), run[11] = (uint8_t)tag;
    memcpy(run + 12, s->eid, 32);
    memcpy(run + 44, s->nonce, 64);
    uint8_t eid[32];
    pz_sha256(run, sizeof run, eid);
    if (!pieces_secret(c->ctx, c->net, c->base, s->pair, s->me, c->d, piece)) return stop(s, "no piece"), -1;
    /* the count of failed signings bounds what a partner can learn of this home's piece from the answers to its messages, one bit of P1's
     * piece at most for each run that fails (signer/README.md): P2's answers tell nothing of P2's piece, so only P1 counts, and a partner
     * that spoils the runs of a home that plays P2 (F) stops nothing with it */
    const bool p1 = s->me != s->F;
    if (p1 && !limit_try(s, +1, false)) return pz_secure_zero(piece, sizeof piece), -1;
    /* S gets the signatures first: in the second transaction this is what matters, F (whose tiny coin is in it) holding the cancel; in the
     * first, which only gives the prize back to the puzzle, it does not, and both signings run alike */
    uint8_t job[SIGNER_JOB_MAX];
    const size_t jl = signer_job(job, s->me, 1 - s->F, eid, piece, (const uint8_t(*)[33])pub, c->pubkey33, (const uint8_t(*)[32])digests, (int)n);
    pz_secure_zero(piece, sizeof piece);
    relay r = {.s = s};
    const bool started = signer_start(&r.sg, c->pzsign, c->pzsign_log);
    bool ok = started && signer_send(&r.sg, SIGNER_JOB, job, jl);
    if (!started) dbg("session %s: %s did not start", s->tag, c->pzsign), stop(s, "pzsign did not start");   /* where it is: not for the partner */
    pz_secure_zero(job, sizeof job);
    if (ok) {
        pthread_t a, b;
        const bool ta = pthread_create(&a, NULL, relay_out, &r) == 0, tb = pthread_create(&b, NULL, relay_in, &r) == 0;
        if (ta) pthread_join(a, NULL);
        signer_kill(&r.sg);                                     /* it has nothing more to say: a write to it that waits (it stopped reading) ends */
        if (tb) pthread_join(b, NULL);
        ok = ta && tb;
    }
    signer_stop(&r.sg);
    /* signatures that verify are kept whatever the partner sent after them */
    ok = ok && r.result && r.result_len == 64 * n;
    for (size_t i = 0; ok && i < n; i++)
        ok = btc_put_sig_p2pkh(tx, i, r.result + 64 * i, r.result + 64 * i + 32, c->pubkey33) && btc_verify_p2pkh(tx, i, s->t.puzzle_spk, BTC_P2PKH_LEN);
    free(r.result);
    /* a pzsign that did not start told nothing, and one that got no message of the partner answered none: a partner that is late, or
     * gone, costs no count (the leak the limit bounds is in the answers to its messages). Nor does a P2 that gave all its answers and
     * only lacks the signatures of P1: a partner that keeps them learns nothing from it, and could otherwise use up this home's count */
    if (p1 && (ok || !started || !r.heard || r.no_signatures)) (void)limit_try(s, -1, false);
    if (!ok && !s->why[0]) stop(s, "the joint signature of the %s transaction failed", tag == 'A' ? "first" : "second");
    return ok ? 1 : !started || !r.heard ? -1 : 0;
}

/* ---- the chain ---- */

/* a transaction to the chain: true when the chain has it */
static bool send_tx(const sess *s, const btc_tx *tx)
{
    uint8_t raw[BTC_TX_MAX_SIZE];
    const size_t n = btc_tx_serialize(tx, raw, sizeof raw);
    return n && s->c->chain->broadcast(s->c->chain->ctx, raw, n);
}

typedef struct { const uint8_t *txid; uint32_t vout; } outpoint;
enum { WAIT_NO, WAIT_YES, WAIT_GONE };

/* Waits until output vout of txid has at least `conf` confirmations (or, conf < 0, until it is spent in a block): WAIT_YES. For at most
 * `blocks` new blocks counted from the first height the chain gives (0 is no answer: a wait counted from it would end at once), and at
 * most (blocks + 6) times block_ms, as a bitcoind that stops would keep the session forever: WAIT_NO. The chain is asked once per block,
 * and again every ASK_MS while it does not answer (Electrum servers answer so for a transaction none of them has: the cancel while the
 * second waits in the mempools, and each question costs them many calls). With resend, that transaction goes to the chain again at every
 * block (a bitcoind or a server may refuse it for a while, or drop it). With gone, WAIT_GONE when that outpoint is spent in a block and
 * two more blocks came without the awaited end: the coins went another way (an old copy of the first transaction, which the partner kept
 * and sent, the payout of another pair, F's cancel), and waiting a day for what can no longer come would only hold the pair. */
static int wait_for(sess *s, const uint8_t txid[32], uint32_t vout, int conf, uint64_t blocks, const outpoint *gone, const btc_tx *resend)
{
    const session_chain *ch = s->c->chain;
    const int64_t end = sys_now_ms() + (int64_t)(blocks + 6) * block_ms(s);
    int64_t beat_at = sys_now_ms() + alive_every(s), again = 0;
    uint64_t until = 0, last = 0, spent_at = 0;
    for (int k = -2;; sys_sleep_ms(s->c->poll_ms)) {
        const uint64_t h = ch->height(ch->ctx);
        if (h && (h != last || (k == -2 && sys_now_ms() >= again))) {
            again = sys_now_ms() + ASK_MS;
            if (!until) until = h + blocks;
            if (resend && last && h != last) (void)send_tx(s, resend);
            k = ch->confirmations(ch->ctx, txid, vout);         /* -2: the chain did not answer, which says nothing */
            dbg("session %s wait: height %llu, output %s...:%u is %d (wanted %d)", s->tag, (unsigned long long)h, dbg_hex(txid, 32), vout, k, conf);
            if (k != -2 && (conf < 0 ? k == -1 : k >= conf)) return WAIT_YES;
            if (gone && ch->confirmations(ch->ctx, gone->txid, gone->vout) != -1) spent_at = 0;
            else if (gone && !spent_at) spent_at = h;
            else if (gone && h >= spent_at + 2) return WAIT_GONE;
            last = h;
        }
        if ((until && h >= until) || sys_now_ms() >= end) return WAIT_NO;
        beat(s, &beat_at);
    }
}

int session_coins(const session_chain *ch, const uint8_t spk[BTC_P2PKH_LEN], const payout_coin *prize_coins, int nprize_coins, payout_coin *out,
                  int max, int *unseen)
{
    const int scanned = ch->scan(ch->ctx, spk, out, max - SESSION_PRIZE_MAX);
    int n = scanned < 0 ? 0 : scanned;
    *unseen = scanned < 0;
    for (int i = 0; i < nprize_coins && i < SESSION_PRIZE_MAX; i++) {
        bool have = false;
        for (int j = 0; j < n && !have; j++) have = !memcmp(out[j].txid, prize_coins[i].txid, 32) && out[j].vout == prize_coins[i].vout;
        const int k = have ? 0 : ch->coin(ch->ctx, prize_coins[i].txid, prize_coins[i].vout, spk, &out[n]);
        n += k > 0, *unseen += k < 0;
    }
    return n;
}

/* the coins of a script (session_coins), the partner kept waiting meanwhile */
static int coins_of(sess *s, const uint8_t spk[BTC_P2PKH_LEN], const payout_coin *prize_coins, int nprize_coins, payout_coin *out, int *unseen)
{
    alive al;
    alive_start(&al, s);
    const int n = session_coins(s->c->chain, spk, prize_coins, nprize_coins, out, SESSION_COINS_MAX, unseen);
    alive_stop(&al);
    return n;
}

/* Of n coins of the puzzle, those the partner sees too (S_COINS: the outpoints of each side's), first in coins: how many, or -1. Two chains
 * a block apart, or a coin that came to the address during the session, would otherwise give two first transactions. */
static int coins_both(sess *s, payout_coin *coins, int n)
{
    uint8_t m[SESSION_COINS_MAX * 36], in[sizeof m];
    size_t got;
    int k = 0;
    for (int i = 0; i < n; i++) {
        memcpy(m + 36 * i, coins[i].txid, 32);
        for (int b = 0; b < 4; b++) m[36 * i + 32 + b] = (uint8_t)(coins[i].vout >> (24 - 8 * b));
    }
    if (!send_msg(s, S_COINS, m, 36 * (size_t)n) || !recv_msg(s, S_COINS, in, sizeof in, &got)) return -1;
    for (int i = 0; i < n; i++) {
        bool both = false;
        for (size_t j = 0; j + 36 <= got && !both; j += 36) both = !memcmp(in + j, m + 36 * i, 36);
        if (both) coins[k++] = coins[i];
    }
    return k;
}

/* F's tiny coins of earlier sessions of this pair that did not end in a payout or a cancel (a failure or a restart after their first
 * transaction) to its payout address: those whose first transaction's prize output is spent in a block, which no second transaction
 * can take any more. The coin key is the same in every session of a pair (keys_coin). */
static void reclaim_tiny(sess *s)
{
    const session_chain *ch = s->c->chain;
    payout_coin coins[SESSION_COINS_MAX];
    btc_tx x;
    int k = 0, unseen;
    const int n = s->me == s->F ? coins_of(s, s->t.coin_spk[s->me], NULL, 0, coins, &unseen) : 0;
    /* the largest first, and only those worth more than their input: dust sent to the coin key would cost more than it gives */
    const size_t worth = payout_largest(coins, (size_t)n, (size_t)n, btc_fee(BTC_P2PKH_IN_SIZE, s->t.feerate) + 1);
    for (size_t i = 0; i < worth && k < BTC_MAX_IN; i++)
        if (coins[i].vout == 1 && ch->confirmations(ch->ctx, coins[i].txid, 0) == -1) coins[k++] = coins[i];
    bool ok = k && payout_reclaim(&s->t, coins, (size_t)k, &x);
    for (int i = 0; ok && i < k; i++) ok = btc_sign_p2pkh(&x, (size_t)i, s->c->coin_sec);
    if (ok && send_tx(s, &x)) note(s, "%d tiny coins of earlier tries of this pair sent to the payout address of this home", k);
}

/* ---- a payout of an earlier session, and the end of this one ---- */

/* A second transaction of this pair, given by the partner: it spends the prize output and the tiny coin of one first transaction, and
 * both its inputs are validly signed, which only the two homes together can do for the first input. That signature covers every output,
 * so they are those this home signed for then: they are not compared with the payout addresses of today, which a home may have changed
 * since. The joint signature is by the key of the puzzle, the same for every pair of the network: so it is of this pair only when it
 * spends the first transaction this side recorded, or, without a record, when its tiny coin is this side's own (F: the key of that coin
 * signs for this pair alone). S without a record signed no second of this pair (it keeps the second before it sends it, sign_second), so
 * a second it does not know is not its own: that it pays this home's address says nothing, as a home pays every pair to one address, and
 * the partner could give the second of another pair of this home, whose coins once spent would look like a payout of this one. */
static bool second_ok(const sess *s, const uint8_t *raw, size_t n, btc_tx *b)
{
    const payout_terms *t = &s->t;
    const session_cfg *c = s->c;
    const session_paid *p = c->paid;
    if (!btc_tx_parse(b, raw, n) || b->n_in != 2 || b->n_out != 3) return false;
    const uint8_t *first = b->in[0].prev_txid;
    const bool ours = p && (p->paid_at || p->second_len) ? !memcmp(first, p->first, 32) : s->me == t->f;
    return ours && b->in[0].prev_vout == 0 && !memcmp(b->in[1].prev_txid, first, 32) && b->in[1].prev_vout == 1 &&
           btc_verify_p2pkh(b, 0, t->puzzle_spk, BTC_P2PKH_LEN) && btc_verify_p2pkh(b, 1, t->coin_spk[t->f], BTC_P2PKH_LEN);
}

/* the second transaction of this pair, signed, kept by the caller (on disk) before it goes to the chain: a restart then finds it */
static void keep_second(sess *s, const uint8_t first[32], const uint8_t *raw, size_t n)
{
    session_paid *p = s->c->paid;
    if (!p) return;
    memcpy(p->first, first, 32), memcpy(p->second, raw, n), p->second_len = n;
    if (s->c->on_paid) s->c->on_paid(s->c->user, p);
}

/* The second transaction b: its plan, F's signature of its tiny coin, then the joint signature, which S gets first. Signed whole it is
 * kept, then sent (S, and F when S sent its last message: either may send it): 1. 0 when this side does not have it whole, -1 when the
 * session ends before the joint signing. */
static int sign_second(sess *s, btc_tx *b)
{
    uint8_t m[1 + BTC_SCRIPTSIG_MAX], raw[PAID_TX_MAX];
    size_t n;
    if (!plan(s, b)) return -1;
    if (s->me == s->F) {
        if (!btc_sign_p2pkh(b, 1, s->c->coin_sec) || !send_msg(s, S_TINYSIG, b->in[1].script, b->in[1].script_len)) return -1;
    } else {
        if (!recv_msg(s, S_TINYSIG, m, BTC_SCRIPTSIG_MAX, &n)) return -1;
        memcpy(b->in[1].script, m, n), b->in[1].script_len = (uint8_t)n;
        if (!btc_verify_p2pkh(b, 1, s->t.coin_spk[s->F], BTC_P2PKH_LEN)) return stop(s, "the tiny coin of the partner is not signed"), -1;
    }
    if (sign_jointly(s, b, 1, 'B') < 1) return 0;
    /* a new second, in no block yet: the record is of this payout now (after coins that came later it was of the one before) */
    if (s->c->paid) s->c->paid->paid_at = 0;
    keep_second(s, b->in[0].prev_txid, raw, btc_tx_serialize(b, raw, sizeof raw));
    dbg_tx(s, "second, signed", b);
    dbg("session %s broadcast of the second: %s", s->tag, send_tx(s, b) ? "taken" : "not taken");
    return 1;
}

/* What each side has of the payout of this pair, first in every session: its second transaction, empty when it has none. A side without
 * one takes the partner's, checked: a second signed in an earlier session (paid, or not in a block yet when that session ended) is then
 * known to both, also when one side stopped before it kept it. */
static bool swap_second(sess *s)
{
    session_paid *p = s->c->paid;
    uint8_t m[PAID_TX_MAX];
    size_t n = 0;
    btc_tx b;
    const size_t mine = p ? p->second_len : 0;
    if (!send_msg(s, S_SECOND, mine ? p->second : NULL, mine) || !recv_msg(s, S_SECOND, m, sizeof m, &n)) return false;
    if (p && !mine && n && second_ok(s, m, n, &b)) keep_second(s, b.in[0].prev_txid, m, n);
    return true;
}

/* Whether the prize output of the first transaction `first`, spent in a block, went to the second transaction of the pair (whole: the
 * one this side holds with its signatures, NULL when the partner kept them): 1 paid; 0 not (another pair's first transaction took the
 * prize back to the address, or a reorganization left the first transaction out); -1 the chain does not say. By what the chain shows,
 * the surest first:
 * - the transaction that spent the prize output or the tiny coin, where the chain gives it (spender): the second is the one that spends
 *   both (F's cancel spends the tiny coin alone);
 * - an output of `whole` in a block: a bitcoind lists it while it is unspent, and a light chain also proves its spend;
 * - F's tiny coin, output 1. Unspent, nothing was paid; but servers may hide its spend, so through them it says nothing. Spent, it is the
 *   payout for F without the second, which signed no other spend of it. A side that holds the second and sees no output of it takes it
 *   for not paid: on a bitcoind that is also a second whose outputs are all spent since, which nothing tells from one that was never
 *   mined. */
static int by_second(const sess *s, const uint8_t first[32], const btc_tx *whole)
{
    const session_chain *ch = s->c->chain;
    uint8_t raw[BTC_TX_MAX_SIZE], id[32];
    size_t n;
    btc_tx by;
    for (uint32_t v = 0; ch->spender && v < 2; v++)
        if (ch->spender(ch->ctx, first, v, raw, sizeof raw, &n) == 1 && btc_tx_parse(&by, raw, n))
            return by.n_in == 2 && !memcmp(by.in[0].prev_txid, first, 32) && by.in[0].prev_vout == 0 && !memcmp(by.in[1].prev_txid, first, 32) &&
                   by.in[1].prev_vout == 1;
    for (uint32_t i = 0; whole && btc_tx_txid(whole, id) && i < whole->n_out; i++) {
        const int k = ch->confirmations(ch->ctx, id, i);
        if (k >= 1 || (k == -1 && ch->light)) return 1;
    }
    const int k = ch->confirmations(ch->ctx, first, 1);
    return k == -2 || (k >= 0 && ch->light) ? -1 : k >= 0 || whole ? 0 : 1;
}

/* A second transaction of this pair that an earlier session signed and did not see in a block (the chain did not accept it, or a home
 * stopped first), settled before anything else, so that both sides continue from the same state: sent at every block until the prize
 * output of its first is spent in a block, paid (by_second) or taken by another pair, or F's tiny coin is spent alone, the cancel. One at
 * a fee rate the chain no longer takes waits so, session after session, until the fees fall. A second that can no longer go through is
 * forgotten, and the prize is paid again. False when the session ends with it unsettled: a later one continues. */
static bool settle(sess *s)
{
    session_paid *p = s->c->paid;
    btc_tx b;
    char v[32];
    if (!p || p->paid_at || !p->second_len) return true;
    if (!btc_tx_parse(&b, p->second, p->second_len)) return stop(s, "the second transaction kept here cannot be read");
    note(s, "the second transaction of an earlier try is in no block yet: sent again");
    (void)send_tx(s, &b);
    const int w = wait_for(s, p->first, 0, -1, 144, &(outpoint){p->first, 1}, &b), k = w == WAIT_YES ? by_second(s, p->first, &b) : 0;
    if (w == WAIT_NO) return stop(s, "the second transaction of an earlier try is not in a block yet");
    if (k < 0) return stop(s, "the chain did not say whether the second transaction of an earlier try is in a block");
    if (k) {
        p->paid_at = s->c->chain->height(s->c->chain->ctx), (void)limit_payout(s, -1);
        note(s, "paid: %s BTC to the payout address of this home", btc_amount(b.out[s->me].value, v));
    } else p->second_len = 0;
    if (s->c->on_paid) s->c->on_paid(s->c->user, p);
    return true;
}

/* The prize output of the first transaction is spent in a block: this pair's payout when it went to the second transaction (by_second).
 * F without the whole signature (the partner kept it, and sent it later) keeps no second: the partner gives it in a later session. */
static session_result paid(sess *s, const uint8_t aid[32], const btc_tx *b, bool whole)
{
    session_paid *p = s->c->paid;
    char v[32];
    const int k = by_second(s, aid, whole ? b : NULL);
    if (k < 1)
        return snprintf(s->why, s->whylen, k ? "the chain did not say whether the second transaction is in a block: a later try will find out"
                                             : "the first transaction was spent, but not by the second: nothing was paid"), SESSION_FAILED;
    (void)limit_payout(s, -1);
    reclaim_tiny(s);                                              /* the tiny coins of the tries before this one */
    snprintf(s->why, s->whylen, "paid: %s BTC to the payout address of this home", btc_amount(b->out[s->me].value, v));
    dbg("session %s: %s", s->tag, s->why);
    if (!p) return SESSION_PAID;
    p->paid_at = s->c->chain->height(s->c->chain->ctx);         /* the spend is in a block at or below it */
    memcpy(p->first, aid, 32);
    p->second_len = whole ? btc_tx_serialize(b, p->second, sizeof p->second) : 0;
    if (s->c->on_paid) s->c->on_paid(s->c->user, p);
    return SESSION_PAID;
}

session_result session_run(const session_cfg *c, char *why, size_t whylen)
{
    sess s = {.c = c, .why = why, .whylen = whylen, .wait_ms = c->timeout_ms < HELLO_MS ? c->timeout_ms : HELLO_MS};
    record pair[2];
    uint8_t eid[32];
    why[0] = 0;
    /* the id of the pair names the session in the debug log, as on the terminal (the x of this home's point if the records are no pair) */
    if (pieces_order(&c->mine, &c->theirs, pair)) pieces_eid(c->net, pair, eid), pz_hex_encode(eid, 4, s.tag);
    else snprintf(s.tag, sizeof s.tag, "%s", dbg_hex(c->mine.x, 32));
    if (!hello(&s)) return SESSION_FAILED;
    s.wait_ms = c->timeout_ms;
    char cw[300];                                               /* the chain, once the partner proved its point */
    alive al;
    alive_start(&al, &s);                                       /* a light chain may have headers to fetch first */
    const int ready = c->chain->ready(c->chain->ctx, cw, sizeof cw);
    alive_stop(&al);
    if (ready != 1)                                             /* what it says of bitcoind or the servers: not for the partner */
        return stop(&s, "the chain of this home is not ready"), snprintf(why, whylen, "the chain of this home is not ready: %s", cw), SESSION_FAILED;
    /* a payout of this pair signed before, on either side, settled first; then what is at the address, also after a payout: coins that
     * came since */
    if (!swap_second(&s) || !fees(&s) || !settle(&s) || !watch_check(&s)) return SESSION_FAILED;
    const bool was_paid = c->paid && c->paid->paid_at;
    reclaim_tiny(&s);
    /* the first transaction: the coins of the puzzle back to its address, and the tiny coins */
    payout_coin coins[SESSION_COINS_MAX];
    btc_tx a, b, x;
    int unseen, nc = coins_of(&s, s.t.puzzle_spk, c->prize_coins, c->nprize_coins, coins, &unseen);   /* a scan of its address, and its prize coins */
    if (!payout_first(&s.t, coins, (size_t)nc, &a)) {           /* no coin, or only dust: nothing a payout takes */
        if (unseen) return stop(&s, "the chain does not answer about the coins of the puzzle address"), SESSION_FAILED;
        if (was_paid) return stop(&s, "paid before: nothing new is at the puzzle address"), SESSION_PAID;
        if (c->solved) return stop(&s, "the puzzle address holds no coin worth a payout: nothing is paid"), SESSION_EMPTY;
        if (c->chain->light)                                    /* servers that hide the prize show none either */
            return stop(&s, "the servers show no prize at the puzzle address. They may be hiding it: a later try asks again"), SESSION_FAILED;
        return stop(&s, "the prize is no longer at the puzzle address: it has been taken"), SESSION_EMPTY;   /* by another pair, or the owner of the key */
    }
    if ((nc = coins_both(&s, coins, nc)) < 0) return SESSION_FAILED;
    if (!payout_first(&s.t, coins, (size_t)nc, &a))
        return stop(&s, "the two homes do not see the same coins at the puzzle address: a later try asks again"), SESSION_FAILED;
    if (!limit_ok(&s) || !plan(&s, &a) || !limit_payout(&s, +1)) return SESSION_FAILED;
    const int signed_a = sign_jointly(&s, &a, a.n_in, 'A');
    if (signed_a < 1) {                                         /* no first transaction here: no try of the payout, unless S holds it and
                                                                 * sends it (watch_check, at the next session) */
        if (s.me == s.F) watch_set(&s, &a);
        return (void)limit_payout(&s, -1), SESSION_FAILED;
    }
    watch_set(&s, NULL);                                        /* this try is the one counted: a coin kept from an earlier one goes */
    uint8_t aid[32];
    char hex[65], v[32];
    btc_tx_txid(&a, aid);
    dbg_tx(&s, "first, signed", &a);
    dbg("session %s broadcast of the first: %s", s.tag, send_tx(&s, &a) ? "taken" : "not taken");   /* both send it: the second to arrive is a duplicate */
    btc_hash_to_hex(aid, hex);
    note(&s, "first transaction sent, the prize back to the puzzle address: %s", hex);
    const int wa = wait_for(&s, aid, 0, 1, 144, &(outpoint){a.in[0].prev_txid, a.in[0].prev_vout}, &a);
    if (wa != WAIT_YES)
        return stop(&s, wa == WAIT_GONE ? "the coins of the puzzle were spent by another transaction" : "the first transaction was not confirmed"), SESSION_FAILED;
    note(&s, "first transaction confirmed");
    /* the second, which S gets first */
    const int signed_b = payout_second(&s.t, &a, &b) ? sign_second(&s, &b) : -1;
    if (signed_b < 0) return SESSION_FAILED;
    if (signed_b) {
        uint8_t bid[32];
        btc_tx_txid(&b, bid), btc_hash_to_hex(bid, hex);
        char va[32];
        note(&s, "second transaction sent: %s BTC to each home, %s BTC (%u%%) to the author of pzpeer: %s",
             btc_amount(b.out[s.me].value, v), btc_amount(b.out[2].value, va), s.t.author_pct, hex);
        /* until the prize output is spent; F's tiny coin spent alone, the cancel, voids the second */
        const int wb = wait_for(&s, aid, 0, -1, 144, &(outpoint){aid, 1}, &b);
        if (wb == WAIT_YES) return paid(&s, aid, &b, true);
        snprintf(why, whylen, wb == WAIT_GONE ? "the partner cancelled the payout: the second transaction can no longer go through"
                                              : "the second transaction did not go through");
        return SESSION_FAILED;
    }
    if (s.me != s.F) return SESSION_FAILED;
    /* F without the whole signature: S may hold it. F waits for the prize to move, and else spends its tiny coin, which makes it worthless */
    note(&s, "the partner holds the signed second transaction: this home cancels it unless it is in a block within %d blocks", c->cancel_blocks);
    if (wait_for(&s, aid, 0, -1, (uint64_t)c->cancel_blocks, NULL, NULL) == WAIT_YES) return paid(&s, aid, &b, false);
    if (!payout_cancel(&s.t, &a, &x) || !btc_sign_p2pkh(&x, 0, c->coin_sec)) return stop(&s, "no cancel"), SESSION_FAILED;
    uint8_t xid[32];
    btc_tx_txid(&x, xid);
    note(&s, "the second transaction did not come: this home cancels it, and the prize stays at the puzzle address");
    dbg("session %s broadcast of the cancel: %s", s.tag, send_tx(&s, &x) ? "taken" : "not taken");
    /* sent again at every block until it confirms, or the prize moves (the second went through after all) */
    const int wx = wait_for(&s, xid, 0, 1, 144, &(outpoint){aid, 0}, &x);
    if (wx == WAIT_GONE) return paid(&s, aid, &b, false);
    snprintf(why, whylen, wx == WAIT_YES ? "the partner held the second transaction back"
                                         : "the cancel transaction was not confirmed within 144 blocks");
    return wx == WAIT_YES ? SESSION_CANCELLED : SESSION_FAILED;
}
