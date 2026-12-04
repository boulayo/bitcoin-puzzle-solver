/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* SPDX-FileCopyrightText: 2026 Leonardo Boulay */
/* linear.c - see linear.h. The folder of the home: home.seed (its identity), block (the block being scanned: a restart resumes it),
 * own_claims.bin (the blocks it scanned, with their claims: claims.h), campaigns/b<block> (pzsolve on that block), node/ (the table and
 * the claims it keeps for others), headers.bin (the light chain, on a network with prize coins). */
#include "linear.h"
#include "block.h"
#include "btc.h"
#include "claims.h"
#include "dht.h"
#include "keys.h"
#include "sys.h"
#include <pzcore/address.h>
#include <pzcore/seal.h>
#include <pzcore/u256.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define PICK_TRIES 64              /* blocks looked at for one nobody claimed; then a claimed one is scanned again */
#define STATUS_S 600               /* the status lines, and the look whether the next block is still nobody's */
#define REPUBLISH_FIRST_S 120      /* the claims of this home go to their custodians again two minutes after a start */
#define REPUBLISH_S 604800         /* then they go again every week, one per turn of the loop (their custodians pass them on meanwhile) */
#define CONTACT_WAIT_S 120         /* a home without contacts waits this long for one before it picks a block */
#define PRIZE_S 86400              /* the prize coins are looked at on the chain this often (on regtest, a test, every 10 seconds) */
#define CANARY_LOG_P (-20.723265836946411)   /* ln 1e-9: the line of the canary of pzsolve (src/canary.h) */
#define NO_BLOCK UINT64_MAX        /* past every block: a range has fewer than 2^64 (netfile.c) */

static volatile sig_atomic_t g_stop;
static void on_signal(int sig) { (void)sig, g_stop = 1; }

typedef struct {
    const home_cfg *cfg;
    const netfile *nf;
    block_net bn;
    const char *dir;
    const node_identity *id;
    dht *d;
    uint64_t nblocks;
    char addr[64];                 /* the target as pzsolve takes it: the mainnet form of its hash160 */
    claims *own;                   /* the blocks this home scanned, with their claims (own_claims.bin) */
    uint64_t repub;                /* the next of them to send again */
    unsigned repub_sent, repub_held;   /* in this round: those sent again, those the network holds */
    block_claim pend;              /* the claim of the block that ended, sent once pzsolve scans the next */
    bool pending;
    uint64_t seen;                 /* the canary across blocks: the near misses of the blocks this run scanned whole, */
    double expected;               /*   those expected, */
    bool warned;                   /*   and whether it said they are too few */
    payout_coin prize[SESSION_PRIZE_MAX];   /* the prize coins (prize= lines): once they are spent, nothing is left to search */
    int nprize;
    btc_chain chain;
    chain_spv spv;                 /* the light chain, without --rpc */
    uint8_t spk[BTC_P2PKH_LEN];    /* the script of the address */
} lin;

static bool scanned(const lin *l, uint64_t i)
{
    block_claim c;
    return claims_get(l->own, i, &c, 1) > 0;
}

/* The next block: one nobody claimed, picked at random (with many homes two seldom pick the same). When PICK_TRIES of them are all
 * claimed, the second pass: of those, the one whose claims show the fewest proof keys, so that a false claim, which shows few, delays
 * the key and does not hide it. Never skip (the block under way, not the only one; or NO_BLOCK), nor one this home scanned, unless it
 * scanned every other block. False when the system gives no random numbers. */
static bool pick(lin *l, uint64_t skip, uint64_t *block, bool *again)
{
    int fewest = BLOCK_PROOFS_MAX * CLAIMS_PER_BLOCK + 1;
    const bool all = claims_count(l->own) + (skip != NO_BLOCK && !scanned(l, skip)) >= l->nblocks;
    *again = true;
    for (int t = 0; t < PICK_TRIES && !g_stop;) {
        uint8_t r[8];
        uint64_t i = 0;
        block_claim c[CLAIMS_PER_BLOCK];
        if (!sys_random(r, sizeof r)) return false;
        for (int k = 0; k < 8; k++) i = i << 8 | r[k];
        i %= l->nblocks;
        if (i == skip || (scanned(l, i) && !all)) continue;    /* not one of the tries */
        t++;
        const int n = dht_claims_of(l->d, i, c, CLAIMS_PER_BLOCK);
        if (n <= 0) return *again = false, *block = i, true;   /* none, or no custodian to ask (alone): scanned here */
        const int keys = block_claims_keys(c, n);
        if (keys < fewest) *block = i, fewest = keys;
    }
    return true;
}

/* The next of this home's claims to its custodians again; at the end of a round, how many the network holds */
static void republish(lin *l, int64_t *next)
{
    block_claim c;
    while (claims_at(l->own, l->repub++, &c))
        if (c.n >= block_min_proofs(l->bn.bits)) {            /* a block with too few proof keys is kept, not claimed */
            l->repub_sent++, l->repub_held += dht_claim_publish(l->d, &c) > 0;
            return;
        }
    if (l->repub_sent) home_say("the claims of this home sent again: %u of %u held by the network", l->repub_held, l->repub_sent);
    l->repub = l->repub_sent = l->repub_held = 0, *next = sys_now_s() + REPUBLISH_S;
}

static bool state_read(const lin *l, uint64_t *i)
{
    char path[1200];
    unsigned long long v;
    snprintf(path, sizeof path, "%s/block", l->dir);
    FILE *f = sys_fopen(path, "r");
    const bool ok = f && fscanf(f, "%llu", &v) == 1 && v < l->nblocks;
    if (f) fclose(f);
    if (ok) *i = v;
    return ok;
}

static void state_write(const lin *l, const uint64_t *i)
{
    char path[1200];
    snprintf(path, sizeof path, "%s/block", l->dir);
    if (!i) {
        remove(path);
        return;
    }
    FILE *f = sys_new_file(path, false);
    if (!sys_new_file_done(f, path, f && fprintf(f, "%llu\n", (unsigned long long)*i) > 0))
        home_say("cannot write %s: after a restart this home will pick another block", path);
}

/* pzsolve on block i: the near misses go to near.txt of its campaign, the end of its input stops it */
static sys_proc start(const lin *l, uint64_t i, int *in)
{
    char range[2 * PZ_U256_HEX_BUF + 2], a[PZ_U256_HEX_BUF], b[PZ_U256_HEX_BUF], name[32], camp[1100], log[1100];
    pz_u256 first, last;
    if (!block_range(&l->bn, i, &first, &last)) return 0;
    snprintf(range, sizeof range, "%s:%s", pz_u256_to_hex(&first, a), pz_u256_to_hex(&last, b));
    snprintf(name, sizeof name, "b%llu", (unsigned long long)i);
    snprintf(camp, sizeof camp, "%s/campaigns", l->dir);
    snprintf(log, sizeof log, "%s/pzsolve.out", l->dir);
    const char *argv[64] = {l->cfg->pzsolve, "hunt", "-r", range, "-a", l->addr, "--near", "-c", name, "-d", camp, "--ui", "log", "--stop-with-input"};
    int n = 14;
    for (int k = 0; k < l->cfg->npzsolve_args && n < 62; k++) argv[n++] = l->cfg->pzsolve_args[k];
    argv[n] = NULL;
    return sys_spawn(argv, log, in, NULL);
}

static int key_cmp(const void *a, const void *b) { return memcmp(a, b, 32); }

/* The canary across blocks. That of pzsolve starts again with each block, whose 2^(bits - 32) near misses are too few to show a device
 * that misses a few percent of its keys; the near misses of all the blocks of this run can, below the same line: a count whose
 * probability is below 1e-9 by the Chernoff bound (src/canary.h). keys: the n lines of near.txt of block i, sorted here; those in the
 * block count, each once. */
static void canary(lin *l, uint64_t i, uint8_t (*keys)[32], size_t n)
{
    pz_u256 first, last;
    uint8_t lo[32], hi[32];
    if (!block_range(&l->bn, i, &first, &last)) return;
    pz_u256_to_be(&first, lo), pz_u256_to_be(&last, hi);
    if (n) qsort(keys, n, 32, key_cmp);
    for (size_t k = 0; k < n; k++)
        l->seen += (!k || memcmp(keys[k], keys[k - 1], 32)) && memcmp(keys[k], lo, 32) >= 0 && memcmp(keys[k], hi, 32) <= 0;
    pz_u256_sub(&last, &last, &first);
    l->expected += ldexp((double)last.w[0] + 1, -32);
    const double a = (double)l->seen / l->expected;
    if (l->warned || a >= 1 || -l->expected * (1 - a + (l->seen ? a * log(a) : 0)) >= CANARY_LOG_P) return;
    l->warned = true;
    home_say("the search misses keys: %llu near misses in the blocks of this run, %.0f expected. Run pzsolve selftest",
             (unsigned long long)l->seen, l->expected);
}

/* The end of a block pzsolve scanned whole: its near misses to the canary, and its claim from them, kept here (this home does not scan
 * the block again) and, when it has enough proof keys, to be sent to the network once pzsolve scans the next block (publish). */
static void claim(lin *l, uint64_t i, const char *campdir)
{
    char path[1400], line[128];
    snprintf(path, sizeof path, "%s/near.txt", campdir);
    FILE *f = sys_fopen(path, "r");
    uint8_t (*keys)[32] = NULL;
    size_t n = 0, cap = 0;
    while (f && fgets(line, sizeof line, f)) {
        pz_u256 k;
        line[strcspn(line, "\r\n")] = 0;
        if (!pz_u256_from_hex(&k, line)) continue;
        if (n == cap) {
            uint8_t (*g)[32] = realloc(keys, (cap = cap ? 2 * cap : 256) * 32);
            if (!g) break;
            keys = g;
        }
        pz_u256_to_be(&k, keys[n++]);
    }
    if (f) fclose(f);
    canary(l, i, keys, n);
    const int min = block_min_proofs(l->bn.bits);
    const bool made = block_claim_make(keys_ctx(), &l->bn, &l->id->kp, i, (const uint8_t(*)[32])keys, n, &l->pend);
    free(keys);
    if (!made) return;                                         /* never: i is a block of the range */
    const int put = claims_put(l->own, &l->pend);
    claims_sync(l->own);                                       /* on the disk before the campaign, which holds the same, is deleted */
    if (put == CLAIM_FAILED) home_say("cannot write %s/own_claims.bin: a restart may scan block %llu again", l->dir, (unsigned long long)i);
    if (l->pend.n < min)
        home_say("block %llu scanned, but not claimed: %d of its near misses prove the scan and a claim needs %d", (unsigned long long)i,
                 l->pend.n, min);
    else l->pending = true;
}

/* The claim of the block that ended, to its custodians: after pzsolve started on the next block, which does not wait for the network */
static void publish(lin *l)
{
    if (!l->pending) return;
    l->pending = false;
    home_say("block %llu scanned and claimed with %d near misses as proof: %d custodians hold the claim", (unsigned long long)l->pend.index,
             l->pend.n, dht_claim_publish(l->d, &l->pend));
}

static void status(const lin *l, bool scanning, uint64_t i, int64_t since)
{
    const double nodes = dht_nodes_estimate(l->d), held = (double)dht_claims_held(l->d);
    home_say("linear search: %llu blocks scanned by this home, %d contacts", (unsigned long long)claims_count(l->own), dht_contact_count(l->d));
    if (scanning) home_say("block %llu: scanning for %lld minutes", (unsigned long long)i, (long long)((sys_now_s() - since) / 60));
    const double all = held * nodes / (nodes < DHT_KSTORE ? nodes : DHT_KSTORE);   /* a claim goes to DHT_KSTORE custodians, or to all */
    if (held > 0 && nodes > 0)                                 /* a block has one claim, seldom more */
        home_say("the network holds about %.0f claims for %llu blocks (%.4f%%)", all, (unsigned long long)l->nblocks, 100 * all / (double)l->nblocks);
}

int linear_run(const home_cfg *cfg, const netfile *nf, const char *dir)
{
    char err[400], path[1200], nodedir[1100], entry[NETFILE_LINE_MAX];
    uint8_t seed[32];
    node_identity id;
    lin l = {.cfg = cfg, .nf = nf, .dir = dir, .id = &id};
    netfile_blocks(nf, &l.bn);
    l.nblocks = block_count(&l.bn);
    if (!pz_hash160_to_address(nf->h160, l.addr, sizeof l.addr)) return home_err("network %s: no address", nf->net), 1;
    if (!home_seed(dir, seed, err, sizeof err)) return home_err("%s", err), 1;
    const bool have_id = keys_identity(keys_ctx(), seed, nf->fp, cfg->id_bits, &id);
    pz_secure_zero(seed, sizeof seed);
    if (!have_id) return home_err("no identity from this home seed"), 1;
    snprintf(path, sizeof path, "%s/own_claims.bin", dir);
    if (!(l.own = claims_open(path, nf->fp, err, sizeof err))) return home_err("%s", err), 1;
    record_net rn = {.dpbits = RECORD_DP_MAX};                 /* a linear network has no records: its nodes accept none (dht.c, answer) */
    memcpy(rn.fp, nf->fp, 32);
    snprintf(nodedir, sizeof nodedir, "%s/node", dir);
    dht_config dc = home_node_config(cfg, nf, &rn, &id, nodedir);
    dc.blocks = &l.bn;
    if (!(l.d = dht_create(&dc, err, sizeof err))) return home_err("%s", err), claims_close(l.own), 1;
    sys_on_stop(on_signal);
    const int nc = dht_start(l.d, err, sizeof err);
    if (nc < 0) return home_err("%s", err), dht_stop(l.d), claims_close(l.own), 1;
    home_say("home on network %s: a linear search for %s", nf->net, nf->address);
    home_say("%llu blocks of 2^%u keys, %llu scanned by this home; %d contact%s", (unsigned long long)l.nblocks, nf->blockbits,
             (unsigned long long)claims_count(l.own), nc, nc == 1 ? "" : "s");
    /* the prize coins, looked at on the chain at the start and then every day: once they are spent nothing is left to search. A network
     * without any (a test) has no chain */
    l.nprize = home_prize_coins(nf, l.prize);
    (void)btc_chain_parse(nf->chain, &l.chain);
    btc_script_p2pkh(nf->h160, l.spk);
    const int chain_rc = l.nprize ? home_chain_open(cfg, nf, l.chain, &l.spv, "the look at the prize") : 0;
    if (chain_rc) return dht_stop(l.d), claims_close(l.own), chain_rc;
    uint64_t i = 0, spare = 0;                                 /* the block under way (have), and the next one (has_spare, again) */
    /* scanned: stopped between its claim and its end */
    bool have = state_read(&l, &i) && !scanned(&l, i), has_spare = false, again = false, found = false;
    sys_proc ps = 0;
    int in = -1, rc = 0, fails = 0;
    bool search = true;                                        /* false once the prize is gone, or pzsolve failed for good: a custodian only */
    const bool meets = !cfg->no_bt || cfg->npeers || netfile_opt(nf, "entry", 0, entry, sizeof entry);   /* it has where to look for contacts */
    int64_t since = sys_now_s(), next_status = sys_now_s() + STATUS_S, next_repub = sys_now_s() + REPUBLISH_FIRST_S, next_prize = 0, retry_at = 0;
    while (!g_stop && !found && !rc) {
        if (l.nprize && search && sys_now_s() >= next_prize) {
            next_prize = sys_now_s() + (l.chain == BTC_REGTEST ? 10 : PRIZE_S);
            if (home_prize_gone(cfg, l.chain, &l.spv, l.spk, l.prize, l.nprize)) {
                home_say("the prize has been taken: the search stops, and this home keeps the claims of others");
                if (ps) (void)sys_proc_stop(ps, &in, PZSOLVE_STOP_MS), ps = 0;
                search = false;
            }
        }
        if (!ps && search && sys_now_s() >= retry_at) {
            if (!have) {
                /* a block picked without contacts is picked blind: a home that can meet some waits for the first */
                for (int64_t t = sys_now_s() + CONTACT_WAIT_S; !has_spare && meets && !dht_contact_count(l.d) && sys_now_s() < t && !g_stop;)
                    sys_sleep_ms(500);
                if (!has_spare && !pick(&l, NO_BLOCK, &spare, &again)) rc = 1, home_err("the system gives no random numbers");
                if (g_stop || rc) break;
                i = spare, have = true, has_spare = false, state_write(&l, &i);
                if (again)
                    home_say("every block tried is already claimed: scanning block %llu again, the one whose claims show the least proof",
                             (unsigned long long)i);
            }
            if (!(ps = start(&l, i, &in))) {
                home_say("cannot start %s", cfg->pzsolve);
                rc = 1;
                break;
            }
            home_say("block %llu: pzsolve scans it; its output is in %s/pzsolve.out", (unsigned long long)i, dir);
            since = sys_now_s();
        }
        publish(&l);
        sys_sleep_ms(500);
        int st;
        if (ps && sys_proc_ended(ps, false, &st)) {
            char camp[1300], fpath[1400], state[16];
            snprintf(camp, sizeof camp, "%s/campaigns/b%llu", dir, (unsigned long long)i);
            snprintf(fpath, sizeof fpath, "%s/FOUND.txt", camp);
            sys_pipe_close(in), in = -1, ps = 0;
            if (st == 0 && access(fpath, F_OK) == 0) {
                home_say("THE KEY OF THE PUZZLE IS IN %s", fpath);
                home_say("Do not spend it with a wallet: whoever sees that transaction can take the coins first");
                home_say("To move the coins: pzpeer sweep --to ADDRESS --private, with the key on standard input");
                found = true;
            } else if (st == 1 && home_status(camp, "state", state, sizeof state) && !strcmp(state, "COMPLETED")) {
                claim(&l, i, camp);                            /* the status alone could be that of a wrapper, or of a kill on Windows */
                (void)sys_remove_dir(camp);
                state_write(&l, NULL), have = false;
                if (cfg->exit_when_done) break;
            } else if (fails < PZSOLVE_RETRIES) {
                home_say("pzsolve ended with status %d: it starts again in %d minutes (%d of %d)", st, PZSOLVE_RETRY_S / 60, ++fails,
                         PZSOLVE_RETRIES);
                retry_at = sys_now_s() + PZSOLVE_RETRY_S;
            } else {
                home_say("pzsolve ended with status %d (see %s/pzsolve.out): this home stops searching and keeps the claims of others", st, dir);
                search = false;
            }
        }
        /* the next block, picked while this one is scanned (not without contacts while it can meet some: it would be picked blind) */
        if (ps && !has_spare && l.nblocks > 1 && (dht_contact_count(l.d) || !meets) && !(has_spare = pick(&l, i, &spare, &again)))
            rc = 1, home_err("the system gives no random numbers");
        if (sys_now_s() >= next_status) {
            block_claim c[CLAIMS_PER_BLOCK];
            status(&l, ps != 0, i, since), next_status = sys_now_s() + STATUS_S;
            if (has_spare && !again && dht_claims_of(l.d, spare, c, CLAIMS_PER_BLOCK) > 0) has_spare = false;   /* claimed since: another */
        }
        if (sys_now_s() >= next_repub) republish(&l, &next_repub);
    }
    if (ps) (void)sys_proc_stop(ps, &in, PZSOLVE_STOP_MS);    /* it saves where it is in the block, and ends */
    publish(&l);
    home_say("home stopped: %llu blocks scanned by this home%s", (unsigned long long)claims_count(l.own), found ? ", and the key found" : "");
    dht_stop(l.d);
    claims_close(l.own);
    if (l.nprize && !cfg->rpc) chain_spv_free(&l.spv);
    return rc;
}
