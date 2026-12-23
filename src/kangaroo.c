/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* kangaroo.c - symmetric Gaudry-Schost kangaroo: setup, DP table, solving, herds. The CPU workers are in kang_cpu.c, the file of
 * distinguished points in kang_log.c, the self-tests in kang_selftest.c. */
#include "kangaroo_priv.h"
#include <pzcore/hash.h>
#include "platform.h"
#include "envopts.h"
#include "outfmt.h"
#include <math.h>

/* ---------------- RNG ---------------- */

static inline u64 rotl64(u64 x, int k) { return (x << k) | (x >> (64 - k)); }

/* Pseudo-random generator (xoshiro256**) seeded from the campaign seed. */
static u64 krng_next(u64 s[4])
{
    const u64 result = rotl64(s[1] * 5, 7) * 9;
    const u64 t = s[1] << 17;
    s[2] ^= s[0]; s[3] ^= s[1]; s[1] ^= s[2]; s[0] ^= s[3];
    s[2] ^= t;
    s[3] = rotl64(s[3], 45);
    return result;
}

static void krng_seed(u64 s[4], const u8 seed[32], const char *tag, u64 a, u64 b)
{
    u8 buf[32 + 16 + 16 + 16];
    memcpy(buf, seed, 32);
    memset(buf + 32, 0, 16);
    strncpy((char *)buf + 32, tag, 15);
    memcpy(buf + 48, &a, 8);
    memcpy(buf + 56, &b, 8);
    u8 h[32];
    pz_sha256(buf, 64, h);
    memcpy(s, h, 32);
    pz_secure_zero(buf, sizeof buf), pz_secure_zero(h, sizeof h);   /* the seed: the start key in a shared walk */
    if (!(s[0] | s[1] | s[2] | s[3])) s[0] = 1;
    for (int i = 0; i < 8; i++) krng_next(s);
}

/* uniform in [0, bound) */
static pz_u256 krng_below(u64 s[4], const pz_u256 *bound)
{
    unsigned bits = pz_u256_bits(bound);
    if (bits == 0) return pz_u256_zero();
    pz_u256 mask = pz_u256_pow2(bits), one = pz_u256_from_u64(1);
    pz_u256_sub(&mask, &mask, &one);
    for (;;) {
        pz_u256 v;
        for (int i = 0; i < 4; i++) v.w[i] = krng_next(s) & mask.w[i];
        if (pz_u256_cmp(&v, bound) < 0) return v;
    }
}

/* ---------------- DP table ---------------- */

static bool dp_empty(const dp_ent *e) { return e->ref == 0; }
/* The first probe of a tag: its hash times cap, the high half, so that the table can have any size; the probes go on from slot to slot,
 * past the last one to the first. */
static inline u64 slot_of(const kang_state *ks, u64 tagk) { return (u64)((u128)((tagk >> KANG_KSHIFT) * 0x9E3779B97F4A7C15ULL) * ks->cap >> 64); }
static inline u64 slot_next(const kang_state *ks, u64 s) { return s + 1 == ks->cap ? 0 : s + 1; }
static inline u64 kind_of(const kang_state *ks, u64 tagk) { return tagk & (((u64)1 << KANG_KSHIFT) - 1); }

/* coefficient of x in the exponent E = coef*x + d of a point of kind k */
int kang_kind_coef(unsigned k)
{
    static const int c[5] = {0, 1, -1, 3, -3};
    return k < 5 ? c[k] : 0;
}

/* Two points on the same class: c_a x + d_a = c_b x + d_b, so x = (d_b - d_a) / (c_a - c_b), which must be whole. */
static bool solve_pair(kang_state *ks, const dp_rec *a, const dp_rec *b)
{
    const int ca = kang_kind_coef((unsigned)kind_of(ks, a->tagk)), cb = kang_kind_coef((unsigned)kind_of(ks, b->tagk));
    int den = ca - cb;
    if (den == 0 || (ks->r->cfg.test_herd == 'w' && ca && cb)) return false;   /* PZ_TEST_HERD=wild: two wild points must not find the key alone */
    i192 x;
    i192_sub(&x, &b->d, &a->d);
    if (den < 0) { den = -den; i192_neg(&x); }
    bool neg = i192_is_neg(&x);
    if (neg) i192_neg(&x);
    pz_u256 mag = {{x.w[0], x.w[1], x.w[2], 0}}, key;
    if (den > 1) {
        u32 rem;
        mag = pz_u256_divmod_u32(&mag, (u32)den, &rem);
        if (rem) return false;
    }
    if (neg) {
        if (pz_u256_cmp(&ks->base, &mag) <= 0) return false;
        pz_u256_sub(&key, &ks->base, &mag);
    } else {
        pz_u256_add(&key, &ks->base, &mag);
    }
    return run_submit_key(ks->r, &key, "kangaroo");
}

/* mu held. The whole record of an entry: its copy in spill, or its record in the log, which must have the tag of the entry. */
static bool entry_record(kang_state *ks, const dp_ent *e, dp_rec *out)
{
    if (e->ref & KANG_REF_SPILL) {
        *out = ks->spill[e->ref & ~KANG_REF_SPILL];
        return true;
    }
    if (kang_log_get(ks, e->ref - 1, out) && out->tagk == e->tagk) return true;
    pz_log(PZ_LOG_ERR, "cannot read distinguished point %llu back from %s: a collision with it could not be checked (was the file moved or cut?)",
           (unsigned long long)(e->ref - 1), ks->log_path);
    return false;
}

/* mu held. Keeps a copy of a record that is in no log; returns the ref of its entry. */
static u64 spill_add(kang_state *ks, const dp_rec *rec)
{
    if (ks->nspill == ks->capspill) {
        ks->capspill = ks->capspill ? ks->capspill * 2 : 4096;
        ks->spill = pz_xrealloc(ks->spill, ks->capspill * sizeof(dp_rec));
    }
    ks->spill[ks->nspill] = *rec;
    return KANG_REF_SPILL | ks->nspill++;
}

/* The table moved into one of ncap entries; false (nothing changed) when the memory for it is not there. */
static bool table_grow(kang_state *ks, u64 ncap)
{
    dp_ent *nt = calloc(ncap, sizeof(dp_ent));
    if (!nt) return false;
    dp_ent *old = ks->tab;
    const u64 ocap = ks->cap;
    ks->tab = nt;
    ks->cap = ncap;
    for (u64 i = 0; i < ocap; i++) {
        if (dp_empty(&old[i])) continue;
        u64 s = slot_of(ks, old[i].tagk);
        while (!dp_empty(&nt[s])) s = slot_next(ks, s);
        nt[s] = old[i];
    }
    free(old);
    atomic_store_explicit(&ks->cap_mirror, ncap, memory_order_relaxed);
    return true;
}

/* Halves the table load when the RAM budget is exhausted: from now on only DPs whose tag has one more zero bit are kept (stored
 * entries that do not satisfy the stricter rule are dropped). It is done in place, so the table never exists twice in memory.
 *
 * Why the entries that stay are still found: a lookup goes from the first probe h of a tag to the first empty slot, so an entry at
 * slot p is found when the slots h .. p-1 are all taken. The sweep starts after an empty slot, which no probe crosses, and visits the
 * slots in order. The entry at slot p is lifted out and, if it stays, put back by the same rule: from h to the first empty slot,
 * with p counting as empty (so at p at the latest). The slots before p hold only entries put by that rule and the entries not visited
 * yet are after p, so the slots h .. p-1 are taken when it is put, and later steps empty only slots after p. */
static void table_thin(kang_state *ks)
{
    ks->thin_mask = ks->thin_mask << 1 | 1;
    ks->thin_level++;
    const dp_ent none = {0, 0};
    u64 start = 0;
    while (!dp_empty(&ks->tab[start])) start++;       /* there is one: the last slot is never filled */
    u64 kept = 0;
    for (u64 i = 0, p = start; i < ks->cap; i++) {
        p = slot_next(ks, p);
        const dp_ent e = ks->tab[p];
        if (dp_empty(&e)) continue;
        if ((e.tagk >> KANG_KSHIFT) & ks->thin_mask) { ks->tab[p] = none; continue; }
        u64 s = slot_of(ks, e.tagk);
        while (s != p && !dp_empty(&ks->tab[s])) s = slot_next(ks, s);
        if (s != p) { ks->tab[s] = e; ks->tab[p] = none; }
        kept++;
    }
    ks->count = kept;
    if (ks->nspill) {                                   /* the copies of the entries that stay, in a smaller array */
        u64 n = 0;
        for (u64 p = 0; p < ks->cap; p++) n += !dp_empty(&ks->tab[p]) && (ks->tab[p].ref & KANG_REF_SPILL);
        dp_rec *sp = n ? pz_xmalloc(n * sizeof(dp_rec)) : NULL;
        n = 0;
        for (u64 p = 0; p < ks->cap; p++) {
            dp_ent *e = &ks->tab[p];
            if (dp_empty(e) || !(e->ref & KANG_REF_SPILL)) continue;
            sp[n] = ks->spill[e->ref & ~KANG_REF_SPILL];
            e->ref = KANG_REF_SPILL | n++;
        }
        free(ks->spill);
        ks->spill = sp;
        ks->nspill = ks->capspill = n;
    }
    atomic_store_explicit(&ks->count_mirror, kept, memory_order_relaxed);
    atomic_store_explicit(&ks->thin_mirror, ks->thin_level, memory_order_relaxed);
    /* by design where memory sets dp_bits (KANG_DP_MEM_MARGIN, docs/ALGORITHMS.md 4.4): not a warning */
    pz_log(PZ_LOG_INFO, "distinguished-point table full (RAM limit): halving the density of stored points (level %u); the search continues",
           ks->thin_level);
}

/* A point the table leaves out: counted, and in a network campaign still written to the log, which pzpeer publishes from (a point the
 * network never sees is a coincidence lost for someone; the table here only serves the coincidences of this home). */
static int table_skip(kang_state *ks, const dp_rec *rec, u64 at)
{
    atomic_fetch_add(&ks->dropped, 1);
    u64 idx;
    if (ks->net && at == KANG_AT_NEW) (void)kang_log_push(ks, rec, &idx);
    return -1;
}

/* mu held. Returns 1 inserted, 0 duplicate of same kind, 2 solved, -1 skipped (thinned out). at: KANG_AT_NEW for a new point (it goes to the log),
 * or the index of the record in the log it was read from. */
int kang_table_insert(kang_state *ks, const dp_rec *rec, u64 at)
{
    if (ks->thin_mask && ((rec->tagk >> KANG_KSHIFT) & ks->thin_mask)) return table_skip(ks, rec, at);
    const u64 spilled = ks->nspill * sizeof(dp_rec), lim = ks->r->mem_limit;
    if (ks->count * 10 >= ks->cap * 8 || spilled > lim / 2) {
        const u64 max_entries = (lim > spilled ? lim - spilled : 0) / sizeof(dp_ent);
        /* the old table and the larger one exist together while the entries move: both must fit in the limit, with the copies of spill, so
         * the larger one has twice the entries or what the limit leaves. The copies are thinned with the table when they take half of the
         * limit (points in no log: no file, or a disk that refuses) */
        const u64 room = max_entries > ks->cap ? max_entries - ks->cap : 0, ncap = room < 2 * ks->cap ? room : 2 * ks->cap;
        const bool grown = ks->count * 10 >= ks->cap * 8 && ncap > ks->cap && table_grow(ks, ncap);
        if (!grown && (ks->count * 100 >= ks->cap * 93 || spilled > lim / 2)) {
            table_thin(ks);
            if ((rec->tagk >> KANG_KSHIFT) & ks->thin_mask) return table_skip(ks, rec, at);
        }
    }
    if (ks->count + 1 >= ks->cap) return table_skip(ks, rec, at);                         /* never fill the last slot: the probe below must end */
    u64 s = slot_of(ks, rec->tagk);
    for (;;) {
        dp_ent *e = &ks->tab[s];
        if (dp_empty(e)) {
            u64 ref = at + 1, idx;
            if (at == KANG_AT_NEW) ref = kang_log_push(ks, rec, &idx) && ks->log_refs ? idx + 1 : spill_add(ks, rec);
            e->tagk = rec->tagk;
            e->ref = ref;
            ks->count++;
            atomic_store_explicit(&ks->count_mirror, ks->count, memory_order_relaxed);
            return 1;
        }
        if ((e->tagk >> KANG_KSHIFT) == (rec->tagk >> KANG_KSHIFT)) {
            if (kind_of(ks, e->tagk) == kind_of(ks, rec->tagk)) return 0;
            dp_rec old;
            u64 idx;
            if (entry_record(ks, e, &old) && solve_pair(ks, &old, rec)) {
                /* in the log too: when the key could not be saved, the next run meets the pair there (the walker that came second stays on
                 * this point, and a walker reports a point only when it lands on it) */
                if (at == KANG_AT_NEW) (void)kang_log_push(ks, rec, &idx);
                return 2;
            }
            atomic_fetch_add(&ks->rejected, 1);
            return 0;
        }
        s = slot_next(ks, s);
    }
}

bool kang_insert_dps(kang_state *ks, const dp_rec *recs, int n, bool *dup_out)
{
    bool solved = false;
    pthread_mutex_lock(&ks->mu);
    for (int i = 0; i < n; i++) {
        int rc = kang_table_insert(ks, &recs[i], KANG_AT_NEW);
        if (dup_out) dup_out[i] = (rc == 0);
        if (rc == 2) { solved = true; break; }
        if (ks->log_ready && i + 1 < n) {                /* a full block of the log (a big batch of a GPU): written without the lock, */
            kang_table_unlock(ks);                       /* not by the next full buffer under it */
            pthread_mutex_lock(&ks->mu);
        }
    }
    kang_table_unlock(ks);
    return solved;
}

/* ---------------- setup ---------------- */

/* The species of walkers (docs/ALGORITHMS.md, sections 8.8 and 8.10): tame walkers near 0 in the four residues mod 12 that are
 * multiples of 3, wild ones on Q in three residues 4 apart, wild ones on 3Q in one residue, every zone split into bands with their own
 * shares, optimized in the exact coverage model (tools/research/kbands.py), from tools/research/kang_schema3.txt by tools/research/kspec_table.py. */
static const kang_species KSPEC3[] = {
#include "kang_spec3.inc"
};
/* The species of a network campaign, net-06 (docs/NETWORK.md 6): tame walkers on all twelve residues in
 * [-0.6, 0.6] W, wild ones on Q on all twelve residues in [-1.1, 0.1] W, no wild ones on 3Q. Wider zones cost about 11 % more steps than
 * schema 3, and in exchange a partner who meets one of these walkers learns too little about its start to steal its share cheaply. From
 * tools/research/kang_net6.txt by tools/research/kspec_table.py. */
static const kang_species KSPEC_NET6[] = {
#include "kang_spec_net6.inc"
};

_Static_assert(sizeof KSPEC3 / sizeof *KSPEC3 <= KANG_SPEC_MAX && sizeof KSPEC_NET6 / sizeof *KSPEC_NET6 <= KANG_SPEC_MAX, "a table of species too large");

/* Picks the table of the campaign and groups its bands (kang_state, grp_*): the walkers belong to a group, the group of a walker is a
 * byte. */
static void spec_groups(kang_state *ks)
{
    ks->spec = ks->net ? KSPEC_NET6 : KSPEC3;
    ks->nspec = ks->net ? (int)(sizeof KSPEC_NET6 / sizeof *KSPEC_NET6) : (int)(sizeof KSPEC3 / sizeof *KSPEC3);
    ks->ngrp = 0;
    int ng = 0, nb = 0;
    const char herd = ks->r->cfg.test_herd;        /* PZ_TEST_HERD: 't' leaves the wild species out, 'w' the tame ones */
    for (int g0 = 0; g0 < ks->nspec; g0++) {
        const kang_species *a = &ks->spec[g0];
        bool seen = herd && (herd == 't') != (a->coef == 0);
        for (int g = 0; g < ng && !seen; g++) seen = ks->grp_coef[g] == a->coef && ks->spec[ks->grp_band[ks->grp_first[g]]].res == a->res;
        if (seen) continue;
        if (ng == KANG_GRP_MAX) pz_die("internal error: too many groups of species");
        ks->grp_coef[ng] = a->coef;
        ks->grp_first[ng] = (uint16_t)nb;
        u64 cum = 0;
        for (int b = g0; b < ks->nspec; b++)
            if (ks->spec[b].coef == a->coef && ks->spec[b].res == a->res) {
                cum += ks->spec[b].w;
                ks->grp_band[nb] = (uint16_t)b;
                ks->grp_cum[nb++] = cum;
            }
        ks->grp_n[ng] = (uint16_t)(nb - ks->grp_first[ng]);
        ks->grp_w[ng++] = cum;
    }
    ks->ngrp = ng;
}

/* floor(sqrt(n)) with integers only: the jump table must come out the same on every architecture (long double is
 * 80 bits on x86, 64 on Apple arm64 and 128 on Linux arm64, so a table computed with it could differ between computers). */
static pz_u256 u256_isqrt(const pz_u256 *n)
{
    pz_u256 x = *n, res = pz_u256_zero();
    const unsigned b = pz_u256_bits(n);
    pz_u256 bit = pz_u256_pow2(b ? (b - 1) & ~1u : 0);
    while (!pz_u256_is_zero(&bit)) {
        pz_u256 t;
        pz_u256_add(&t, &res, &bit);
        res = pz_u256_shr(&res, 1);
        if (pz_u256_cmp(&x, &t) >= 0) {
            pz_u256_sub(&x, &x, &t);
            pz_u256_add(&res, &res, &bit);
        }
        bit = pz_u256_shr(&bit, 2);
    }
    return res;
}

/* a * q for q < 2^64 */
static pz_u256 u256_mul_u64(const pz_u256 *a, u64 q)
{
    pz_u256 lo = pz_u256_mul_u32(a, (u32)q), hi = pz_u256_mul_u32(a, (u32)(q >> 32));
    hi = pz_u256_shl(&hi, 32);
    pz_u256_add(&lo, &lo, &hi);
    return lo;
}

#define STR_(x) #x
#define STR(x) STR_(x)

const char *kang_range_error(const pz_u256 *W)
{
    if (pz_u256_bits(W) < 17) return "range too small for the kangaroo (at least 2^16 keys needed): use --mode linear";
    const pz_u256 max = pz_u256_pow2(KANG_MAX_W_LOG2);
    if (pz_u256_cmp(W, &max) > 0) return "range too large for the kangaroo (maximum 2^" STR(KANG_MAX_W_LOG2) " keys)";
    return NULL;
}

kang_state *kang_create(run_ctx *r)
{
    pz_ec_init();
    kang_state *ks = pz_xcalloc(1, sizeof *ks);
    ks->r = r;
    pthread_mutex_init(&ks->mu, NULL);
    pthread_mutex_init(&ks->hmu, NULL);
    pthread_mutex_init(&ks->wmu, NULL);
    ks->W = cfg_range_size(&r->cfg);
    const char *rerr = kang_range_error(&ks->W);
    if (rerr) pz_die("%s", rerr);
    ks->sqrtW = sqrtl(pz_u256_to_ld(&ks->W));
    ks->epoch = (u64)r->sessions | (u64)r->node << 32;   /* node 0 keeps the streams of the single-computer campaigns */
    ks->net = r->cfg.net;
    spec_groups(ks);

    int nthr = r->use_cpu ? r->nthreads : 0;
    int k_gpu = 0;
    ks->K_thread = 0;
    if (nthr) {
        long double k = ks->sqrtW / (256.0L * nthr);
        ks->K_thread = k < 16 ? 16 : (k > KANG_K_THREAD_MAX ? KANG_K_THREAD_MAX : (int)k);
        ks->K_thread = (ks->K_thread + 15) & ~15;          /* whole vectors for the lane-parallel rounds */
    }
    ks->K_total = ks->K_thread * nthr + k_gpu;
    return ks;
}

/* What depends on the interval and on the walkers: base (the walkers are E = c*x + u with x = key - base in [0, W)), Q' = pubkey - base*G and 3Q'. */
static void kang_setup(kang_state *ks)
{
    run_ctx *r = ks->r;
    pz_ge q;                                       /* the public key, or with --step the point whose key is the index (campaign.h) */
    if (!cfg_search_pubkey(&r->cfg, &q)) pz_die("the public key is not that of a key of the steps");
    ks->base = r->cfg.range_start;
    if (pz_u256_is_zero(&ks->base)) {
        ks->Qp = q;
    } else {
        pz_ge bg;
        if (!pz_ec_mul_g(&bg, &ks->base)) pz_die("invalid base");
        if (!pz_ge_sub(&ks->Qp, &q, &bg)) {
            /* the public key is exactly base*G */
            run_submit_key(r, &ks->base, "kangaroo (base)");
            ks->Qp = bg;   /* unused */
        }
    }
    pz_ge q2;
    if (!pz_ge_add(&q2, &ks->Qp, &ks->Qp) || !pz_ge_add(&ks->Q3, &q2, &ks->Qp)) ks->Q3 = ks->Qp;   /* only if Qp is not a point: the key was found above */
    ks->expected_steps = (ks->net ? KANG_C_NET : KANG_C_MEAN) * ks->sqrtW;
}

/* dp_bits: the larger of what the overhead of the walkers allows (KANG_DP_OVERHEAD) and what memory requires (the table must hold the points
 * of KANG_DP_MEM_MARGIN sqrt(W) steps), or --dp-bits as far as the number of walkers allows. */
static int pick_dp_bits(kang_state *ks, u64 max_entries)
{
    run_ctx *r = ks->r;
    int dp_ov = 0;
    long double ov = KANG_DP_OVERHEAD * ks->sqrtW / ks->K_total;
    if (ov >= 1.0L) dp_ov = (int)floorl(log2l(ov));
    int dp_mem = 0;
    long double need = KANG_DP_MEM_MARGIN * ks->sqrtW / (0.8L * (long double)max_entries);
    if (need > 1.0L) dp_mem = (int)ceill(log2l(need));
    int dp = dp_ov > dp_mem ? dp_ov : dp_mem;
    if (dp < 2) dp = 2;
    if (dp > 60) dp = 60;
    /* the value pzpeer gives, whatever this home's walkers and memory would pick: the points of dp.bin are the records of the network. It
     * may change from one run to the next (pzpeer's dpbits.txt says from which record of dp.bin, docs/NETWORK.md 6) */
    if (ks->net) return (int)r->cfg.dp_bits;
    if (r->cfg.dp_bits) {
        /* a walker reaches a distinguished point every 2^dp steps: after the collision every walker still has to get
         * there, so K * 2^dp must stay well below sqrt(W), otherwise the search costs many times its expected effort */
        long double room = ks->sqrtW / ks->K_total;
        int dmax = room >= 4.0L ? (int)floorl(log2l(room)) - 1 : 1;
        if (dmax < dp) dmax = dp;   /* never below what memory requires */
        if ((int)r->cfg.dp_bits > dmax) {
            if (!r->silent_setup)
                pz_log(PZ_LOG_WARN, "--dp-bits %u is too high for this range with %d walkers: using %d", r->cfg.dp_bits, ks->K_total, dmax);
            dp = dmax;
        } else dp = (int)r->cfg.dp_bits;
    }
    return dp;
}

/* The jump table (the walk on classes is a symmetric random walk: no drift to tune): uniform in [2/3, 4/3] of the mean, rounded up
 * to a multiple of KANG_MOD, in integer arithmetic (identical on every architecture). Without drift a walker stays within about
 * sqrt(n) jumps of its start (n ~ sqrt(W)/K steps each), so two walks can cross only if their starts are that close: the number
 * of such pairs is about (mean / W^(3/4)) * K^1.5, hence the mean of W^(3/4)/16: K^1.5/16 pairs, and each walk covers a
 * fraction 1/(16 sqrt(K)) of W (docs/ALGORITHMS.md 8.10). Sets jump_tag; returns the mean jump, for the log. */
static long double make_jump_table(kang_state *ks)
{
    run_ctx *r = ks->r;
    ks->P.R = KANG_R;
    u128 mean3;
    {
        const pz_u256 rw = u256_isqrt(&ks->W), qw = u256_isqrt(&rw);          /* sqrt(W) and W^(1/4), rounded down */
        pz_u256 m = u256_mul_u64(&rw, qw.w[0]);                         /* W^(3/4); W^(1/4) < 2^48 */
        m = pz_u256_shr(&m, 4);                                            /* the mean jump is W^(3/4) / 16 */
        if (pz_u256_bits(&m) > 120) m = pz_u256_pow2(120);                        /* jump distances are 128-bit (W above 2^165) */
        mean3 = (u128)m.w[1] << 64 | m.w[0];
        if (mean3 < 2 * KANG_MOD) mean3 = 2 * KANG_MOD;
    }
    u64 rg[4];
    krng_seed(rg, r->cfg.net ? r->cfg.net_jumpseed : r->cfg.seed, "jumps4", 0, 0);   /* a network walks the graph of its public seed */
    pz_u256 bound = pz_u256_from_u128(mean3 / 3 * 2 + 1);
    const pz_u256 low = pz_u256_from_u128(mean3 / 3 * 2);
    pz_ge pts[KANG_R + KANG_NESC];
    for (unsigned j = 0; j < KANG_R + KANG_NESC; j++) {   /* the escape jumps after the regular ones, same distribution */
        pz_u256 v = krng_below(rg, &bound);
        u32 rem;
        pz_u256_add(&v, &v, &low);
        v = pz_u256_divmod_u32(&v, KANG_MOD, &rem);
        pz_u256_add_u64(&v, &v, 1);
        v = pz_u256_mul_u32(&v, KANG_MOD);
        ks->P.jv[j] = (u128)v.w[1] << 64 | v.w[0];
        if (!pz_ec_mul_g(&pts[j], &v)) pz_die("invalid jump");
        ks->P.jx[j] = pts[j].x;
        ks->P.jy[j] = pts[j].y;
    }

    {   /* identifies the jump table: computers of one campaign must show the same id */
        u8 jb[(KANG_R + KANG_NESC) * 16], jh[32];
        for (unsigned j = 0; j < KANG_R + KANG_NESC; j++) {
            memcpy(jb + 16 * j, &(u64){(u64)ks->P.jv[j]}, 8);
            memcpy(jb + 16 * j + 8, &(u64){(u64)(ks->P.jv[j] >> 64)}, 8);
        }
        pz_sha256(jb, sizeof jb, jh);
        memcpy(ks->jump_tag, jh, sizeof ks->jump_tag);
    }
    return (long double)mean3;
}

/* The table of distinguished points and the buffers of its log. The table starts with room for the points expected at 60 % load, as far as
 * the memory limit allows. With a small --dp-bits on a large interval that is more than a u64 holds (2^69 points on puzzle 140 with
 * --dp-bits 2), and the conversion of such a number is undefined: the number is cut at 2^62, far above any table that memory can hold,
 * and the limit decides. */
static void alloc_table(kang_state *ks, int dp, u64 max_entries)
{
    const long double n_target = KANG_DP_MEM_MARGIN * ks->sqrtW / ldexpl(1.0L, dp);
    const long double want_max = ldexpl(1.0L, 62);
    const long double want_f = n_target / 0.6L;
    const u64 want = (want_f < want_max ? (u64)want_f : (u64)1 << 62) + 4096;
    u64 cap = want < max_entries ? want : max_entries;
    if (g_env.test_dp_cap >= 0) cap = (u64)g_env.test_dp_cap;                    /* tests: force a tiny table to exercise growth */
    if (cap < 64) cap = 64;
    ks->cap = cap;
    atomic_store_explicit(&ks->cap_mirror, cap, memory_order_relaxed);
    ks->tab = calloc(cap, sizeof(dp_ent));
    if (!ks->tab) pz_die("not enough memory for the distinguished-point table (%llu entries)", (unsigned long long)cap);
    ks->log_hdr = KANG_LOG_HDR;
    ks->caplog = ks->capw = KANG_LOG_BUF_INIT;
    ks->logbuf = pz_xmalloc(ks->caplog * sizeof(dp_rec));
    ks->wbuf = pz_xmalloc(ks->capw * sizeof(dp_rec));
    snprintf(ks->log_path, sizeof ks->log_path, "%s/dp.bin", ks->r->cfg.dir);
}

/* Called once the total number of walkers (CPU + GPU) is known. */
int kang_configure(kang_state *ks, int k_gpu_total)
{
    run_ctx *r = ks->r;
    int nthr = r->use_cpu ? r->nthreads : 0;
    ks->K_total = ks->K_thread * nthr + k_gpu_total;
    if (ks->K_total <= 0) return -1;
    kang_setup(ks);
    if (r->mem_limit == 0) {
        u64 lim = (u64)((double)r->sys.mem_avail * 0.4);
        if (lim > (64ULL << 30)) lim = 64ULL << 30;
        if (lim < (256ULL << 20)) lim = 256ULL << 20;
        r->mem_limit = lim;
    }
    const u64 max_entries = r->mem_limit / sizeof(dp_ent);
    const int dp = pick_dp_bits(ks, max_entries);
    ks->P.dp_bits = (unsigned)dp;
    ks->P.dp_mask = ((u64)1 << dp) - 1;
    /* a walker without a DP for 24 times the mean distance between DPs is in a cycle (false alarm ~e^-24); the counter
     * is 64-bit: with large dp_bits (45 on puzzle 140) a 32-bit cap would restart every walker long before its next DP */
    ks->P.cap_since = dp >= 58 ? ~0ULL : 24ULL * ((u64)1 << dp) + 16;
    const long double mean = make_jump_table(ks);
    alloc_table(ks, dp, max_entries);

    if (r->silent_setup) return 0;
    /* two lines for the terminal, the internals for -v; the digits grouped as in the panel, and no "GPU 0" when no GPU walks */
    char kt[32], kc[32], kg[32], cpu[64] = "", gpu[48] = "", table_text[32], limit_text[32], steps_text[32], dps_text[32], jid[9];
    if (nthr) snprintf(cpu, sizeof cpu, "CPU %d x %s", nthr, pz_fmt_u64((u64)ks->K_thread, kc, sizeof kc));
    if (k_gpu_total) snprintf(gpu, sizeof gpu, "%sGPU %s", nthr ? ", " : "", pz_fmt_u64((u64)k_gpu_total, kg, sizeof kg));
    pz_log(PZ_LOG_INFO, "kangaroo: %s walkers (%s%s), dp-bits %d, table %s (max %s)", pz_fmt_u64((u64)ks->K_total, kt, sizeof kt), cpu, gpu, dp,
           pz_fmt_bytes((double)ks->cap * sizeof(dp_ent), table_text, sizeof table_text), pz_fmt_bytes((double)r->mem_limit, limit_text, sizeof limit_text));
    pz_log(PZ_LOG_INFO, "kangaroo: expected ~%s steps, ~%s distinguished points", pz_fmt_count((double)ks->expected_steps, steps_text, sizeof steps_text),
           pz_fmt_count((double)(ks->expected_steps / ldexpl(1.0L, dp)), dps_text, sizeof dps_text));
    pz_log(PZ_LOG_DEBUG, "kangaroo: W = 2^%.1Lf, mean jump %.3Le, expected effort %.2Lf x sqrt(W)", log2l(pz_u256_to_ld(&ks->W)), mean, ks->expected_steps / ks->sqrtW);
    /* every computer of a shared campaign compares it, node 0 (the one that usually receives the merges) too; log.txt always has it */
    pz_hex_encode(ks->jump_tag, 4, jid);
    pz_log(r->node_given ? PZ_LOG_INFO : PZ_LOG_DEBUG, "kangaroo: jump table id %s (computers working on the same campaign must show the same id)", jid);
    return 0;
}

void kang_destroy(kang_state *ks)
{
    if (!ks) return;
    kang_flush_log(ks);
    if (ks->log) fclose(ks->log);
    free(ks->tab);
    free(ks->spill);
    free(ks->logbuf);
    free(ks->wbuf);
    pthread_mutex_destroy(&ks->mu);
    pthread_mutex_destroy(&ks->hmu);
    if (ks->hin) pz_secure_zero(ks->hin, ks->nhin * sizeof *ks->hin);
    if (ks->hout) pz_secure_zero(ks->hout, ks->caphout * sizeof *ks->hout);   /* a dropped snapshot may have held more */
    free(ks->hin), free(ks->hout);
    pthread_mutex_destroy(&ks->wmu);
    free(ks);
}

/* ---------------- herds ---------------- */

kang_worker *kang_worker_new(kang_state *ks, int K, u64 stream)
{
    kang_worker *w = pz_xcalloc(1, sizeof *w);
    w->K = K;
    w->P = &ks->P;
    w->x = pz_xaligned(64, sizeof(pz_fe) * (size_t)K);
    w->y = pz_xaligned(64, sizeof(pz_fe) * (size_t)K);
    w->d = pz_xcalloc((size_t)K, sizeof(i192));
    w->kind = pz_xcalloc((size_t)K, 1);
    w->sigma = pz_xcalloc((size_t)K, 1);
    w->prev = pz_xcalloc((size_t)K, sizeof(u32));
    w->prev2 = pz_xcalloc((size_t)K, sizeof(u32));
    w->lastdp = pz_xcalloc((size_t)K, sizeof(u64));
    w->ck = pz_xcalloc((size_t)K, sizeof(u32));
    w->ckprev = pz_xcalloc((size_t)K, sizeof(u32));
    w->mn = pz_xcalloc((size_t)K, sizeof(u32));
    w->esc = pz_xcalloc((size_t)K, 1);
    /* dx / tmp: allocated by the first scalar round (the GPU mirrors and the lane-parallel rounds normally never need them) */
    w->jidx = pz_xcalloc((size_t)K, 4);
    w->dpcap = K;                /* a round yields at most one distinguished point per kangaroo */
    w->dpbuf = pz_xcalloc((size_t)w->dpcap, sizeof(dp_rec));
    w->dpidx = pz_xcalloc((size_t)w->dpcap, sizeof(int));
    w->restart = pz_xcalloc((size_t)K, sizeof(int));
    w->vstale = pz_xcalloc((size_t)K, 1);
    w->spec = pz_xcalloc((size_t)K, 1);
    krng_seed(w->rng, ks->r->cfg.seed, "herd", ks->epoch, stream);
    /* the shares of the groups of species, as exact as K allows: walker i takes the group at (i + 1/2) / K of the cumulated shares, and
     * every start draws the band of its group at random by the shares: with a few dozen walkers and 50 bands, a fixed band per walker
     * would leave some residues without walkers, and the keys that only those could reach without a solution */
    u64 tot = 0;
    for (int g = 0; g < ks->ngrp; g++) tot += ks->grp_w[g];
    for (int i = 0; i < K; i++) {
        const u64 pos = ((u64)(2 * i + 1) * tot) / (2 * (u64)K);
        u64 acc = 0;
        int g = 0;
        while (g < ks->ngrp - 1 && pos >= acc + ks->grp_w[g]) acc += ks->grp_w[g++];
        w->spec[i] = (u8)g;
        w->kind[i] = ks->grp_coef[g];
    }
    return w;
}

void kang_worker_free(kang_worker *w)
{
    if (!w) return;
    pz_afree(w->x); pz_afree(w->y); free(w->d); free(w->kind); free(w->spec); free(w->sigma); free(w->prev); free(w->prev2);
    free(w->lastdp); free(w->ck); free(w->ckprev); free(w->mn); free(w->esc); pz_afree(w->dx); pz_afree(w->tmp); free(w->jidx); free(w->dpbuf); free(w->dpidx); free(w->restart);
    pz_afree(w->vx); pz_afree(w->vy); pz_afree(w->vdx); pz_afree(w->vtmp); pz_afree(w->vjt); pz_afree(w->vaux); free(w->vstale);
    free(w);
}

void kang_worker_sync(kang_worker *w)
{
    if (w->vsync) w->vsync(w);
}

/* Residue of a mod m, in [0, m). */
static u32 i192_mod_u32(const i192 *a, u32 m)
{
    const bool neg = i192_is_neg(a);
    i192 t = *a;
    if (neg) i192_neg(&t);
    pz_u256 mag = {{t.w[0], t.w[1], t.w[2], 0}};
    u32 rem;
    pz_u256_divmod_u32(&mag, m, &rem);
    return neg && rem ? m - rem : rem;
}

/* The point d*G + cq of a walker in Jacobian form, cq its c*Q' with its sign (NULL for a tame walker). False when it is the point at
 * infinity because d = 0 on a tame walker; the other one, d*G = -cq, is left to pz_gej_to_ge to find. */
static bool walker_point(const i192 *d, const pz_ge *cq, pz_gej *p)
{
    const bool neg = i192_is_neg(d);
    i192 m = *d;
    if (neg) i192_neg(&m);
    const pz_u256 mag = {{m.w[0], m.w[1], m.w[2], 0}};
    if (pz_u256_is_zero(&mag)) {
        if (!cq) return false;
        pz_gej_set_ge(p, cq);
        return true;
    }
    pz_ec_mul_g_j(p, &mag);                               /* 0 < mag < 2^192: never the point at infinity */
    if (neg) pz_fe_neg(&p->y, &p->y);
    if (cq) pz_gej_add_ge(p, p, cq);
    return true;
}

/* A start of species sp, E = c*x + u: the point c*Qp + u*G, in Jacobian form, and u. False when it cannot be used (u = 0 on a
 * tame walker). The point is at infinity when c*x + u = 0: start_at_infinity handles that. */
static bool start_species(kang_state *ks, const kang_species *sp, u64 rng[4], pz_gej *p, i192 *d)
{
    pz_u256 lo = pz_u256_mul_u32(&ks->W, (u32)(sp->lo < 0 ? -sp->lo : sp->lo)), span = pz_u256_mul_u32(&ks->W, (u32)(sp->hi - sp->lo));
    u32 rem;
    lo = pz_u256_divmod_u32(&lo, 1000, &rem);
    span = pz_u256_divmod_u32(&span, 1000, &rem);
    pz_u256_add_u64(&span, &span, 1);
    const pz_u256 v = krng_below(rng, &span);
    /* u = lo + v, lo negative or not */
    i192 u = i192_from_signed(false, &v), l = i192_from_signed(sp->lo < 0, &lo);
    i192_add(&u, &u, &l);
    const pz_u256 back = pz_u256_from_u64((i192_mod_u32(&u, KANG_MOD) + KANG_MOD - sp->res) % KANG_MOD);
    const i192 b = i192_from_signed(false, &back);
    i192_sub(&u, &u, &b);                                 /* down to the residue of the species */
    *d = u;
    return walker_point(&u, sp->coef ? (sp->coef == 3 ? &ks->Q3 : &ks->Qp) : NULL, p);
}

/* A start c*Qp + u*G at infinity: c*x + u = 0, so x = -u / c, which is the key when it is a whole number in the interval. */
static void start_at_infinity(kang_state *ks, const kang_species *sp, const i192 *u)
{
    if (!i192_is_neg(u)) return;                          /* x would be negative */
    i192 m = *u;
    i192_neg(&m);
    const pz_u256 mag = {{m.w[0], m.w[1], m.w[2], 0}};
    u32 rem = 0;
    const pz_u256 x = sp->coef == 3 ? pz_u256_divmod_u32(&mag, 3, &rem) : mag;
    if (sp->coef == 3 && rem) return;
    pz_u256 key;
    pz_u256_add(&key, &ks->base, &x);
    run_submit_key(ks->r, &key, "kangaroo (start)");
}

/* The band of a new start of walker i: one of the bands of its group, by their shares (the first whose cumulated share is above the
 * draw: the bands in the order of the table, as a scan subtracting the shares one by one would find it). */
static const kang_species *start_band(const kang_state *ks, const kang_worker *w, int i, u64 rng[4])
{
    const int g = w->spec[i];
    const u64 *cum = ks->grp_cum + ks->grp_first[g];
    const u64 pick = krng_next(rng) % ks->grp_w[g];
    int lo = 0, hi = ks->grp_n[g] - 1;
    while (lo < hi) {
        const int mid = (lo + hi) / 2;
        if (pick < cum[mid]) hi = mid; else lo = mid + 1;
    }
    return &ks->spec[ks->grp_band[ks->grp_first[g] + lo]];
}

/* The generator of one start of a network campaign. Its starts are the secret shares of the home (docs/NETWORK.md 6), and the
 * outputs of xoshiro would give its state away: so every start draws from a generator of its own, seeded with HMAC-SHA256 of the start key
 * (the campaign seed, never written anywhere) with the session and the number of the start. Knowing one start tells nothing about another. */
static void net_start_rng(kang_state *ks, u64 rng[4])
{
    const u64 n = atomic_fetch_add_explicit(&ks->net_starts, 1, memory_order_relaxed);
    u8 msg[24] = {'p', 'z', 'n', 'e', 't', '1', '/', 's'}, h[32];
    for (int b = 0; b < 8; b++) msg[8 + b] = (u8)(ks->epoch >> (56 - 8 * b)), msg[16 + b] = (u8)(n >> (56 - 8 * b));
    pz_hmac_sha256_oneshot(ks->r->cfg.seed, 32, msg, sizeof msg, h);
    memcpy(rng, h, 32);
    pz_secure_zero(h, sizeof h);
    if (!(rng[0] | rng[1] | rng[2] | rng[3])) rng[0] = 1;
}

/* Walker i starts at the affine point p (normalized) with distance d and sign sg: p = d*G + sg*c*Q'. */
static void start_set(kang_worker *w, int i, pz_ge *p, i192 d, int8_t sg)
{
    if (pz_fe_is_odd(&p->y)) {   /* canonical representative: even y */
        pz_ge_neg(p, p);
        i192_neg(&d);
        sg = (int8_t)-sg;
    }
    w->x[i] = p->x;
    w->y[i] = p->y;
    w->vstale[i] = 1;
    w->d[i] = d;
    w->sigma[i] = w->kind[i] == 0 ? 1 : sg;
    w->prev[i] = w->prev2[i] = KANG_NOTAG;
    w->ck[i] = w->ckprev[i] = w->mn[i] = KANG_NOTAG;
    w->esc[i] = 0;
    w->lastdp[i] = w->round;
}

static void kang_restart_rng(kang_state *ks, kang_worker *w, int i, u64 rng[4])
{
    u64 own[4];
    if (ks->net) {
        net_start_rng(ks, own);
        rng = own;
    }
    for (;;) {
        const kang_species *band = start_band(ks, w, i, rng);
        pz_gej pj;
        pz_ge p;
        i192 d;
        if (!start_species(ks, band, rng, &pj, &d)) continue;
        if (!pz_gej_to_ge(&p, &pj)) {
            start_at_infinity(ks, band, &d);
            continue;
        }
        start_set(w, i, &p, d, 1);
        pz_secure_zero(own, sizeof own);
        return;
    }
}

/* Starts walkers [from, to) as kang_restart_rng does one after the other, with the same draws and the same points, but brought to
 * affine form KANG_START_BATCH at a time with one inversion. A batch with a start at infinity (practically never) is drawn again
 * one walker at a time from the same state of the generator. */
#define KANG_START_BATCH 64
static void kang_start_range(kang_state *ks, kang_worker *w, int from, int to, u64 rng[4])
{
    pz_gej pj[KANG_START_BATCH];
    pz_ge p[KANG_START_BATCH];
    i192 d[KANG_START_BATCH];
    for (int i0 = from; i0 < to; i0 += KANG_START_BATCH) {
        const int n = to - i0 < KANG_START_BATCH ? to - i0 : KANG_START_BATCH;
        u64 saved[4];
        memcpy(saved, rng, sizeof saved);
        for (int k = 0; k < n; k++) {
            u64 own[4], *g = rng;
            if (ks->net) net_start_rng(ks, g = own);              /* a generator of its own for each start (net_start_rng) */
            while (!start_species(ks, start_band(ks, w, i0 + k, g), g, &pj[k], &d[k])) {}
            pz_secure_zero(own, sizeof own);
        }
        if (pz_gej_to_ge_batch(p, pj, (size_t)n)) {
            for (int k = 0; k < n; k++) start_set(w, i0 + k, &p[k], d[k], 1);
        } else {                                                  /* a start at infinity (practically never): one walker at a time, */
            memcpy(rng, saved, sizeof saved);                     /* each with a new draw (a network start takes a new number) */
            for (int k = 0; k < n; k++) kang_restart_rng(ks, w, i0 + k, rng);
        }
    }
}

void kang_restart_one(kang_state *ks, kang_worker *w, int i) { kang_restart_rng(ks, w, i, w->rng); }

void kang_init_herd(kang_state *ks, kang_worker *w) { kang_start_range(ks, w, 0, w->K, w->rng); }

/* ---------------- the herd across stops ---------------- */

#define HERD_MAGIC "PZHERD3\n"
#define HERD_HDR 28              /* the magic, the tag of the jump table, the number of groups, 3 zero bytes, the tag of the groups, the node */
#define HERD_REC 26              /* d (24 bytes, little-endian), the group, the sign (1: negative) */

static void herd_path(const kang_state *ks, char *out, size_t cap) { snprintf(out, cap, "%s/herd.bin", ks->r->cfg.dir); }

/* the residue mod KANG_MOD of the walkers of group g */
static u32 grp_res(const kang_state *ks, int g) { return ks->spec[ks->grp_band[ks->grp_first[g]]].res; }

/* the header: the jump table, the groups (their coefficients and residues) and the --node of the computer that wrote it */
static void herd_header(const kang_state *ks, u8 h[HERD_HDR])
{
    u8 gs[2 * KANG_GRP_MAX], t[32];
    memset(h, 0, HERD_HDR);
    memcpy(h, HERD_MAGIC, 8), memcpy(h + 8, ks->jump_tag, 4), h[12] = (u8)ks->ngrp;
    for (int g = 0; g < ks->ngrp; g++) gs[2 * g] = ks->grp_coef[g], gs[2 * g + 1] = (u8)grp_res(ks, g);
    pz_sha256(gs, (size_t)(2 * ks->ngrp), t);
    memcpy(h + 16, t, 4);
    for (int b = 0; b < 8; b++) h[20 + b] = (u8)((u64)ks->r->node >> (8 * b));
}

/* The walkers of herd.bin, when it was written for this walk (the same jump table and groups) by this computer (the same --node). The file
 * stays while they walk, and the snapshots and the stop replace it. After an end without a stop (a kill, a crash) the next run takes them
 * again from the last snapshot: each one walks its path again only up to its next distinguished point, which dp.bin has already, a
 * duplicate of its own kind that starts it from a new point (kang_table_insert). A run that ends before its walkers move (no compute
 * device, a log it cannot use) leaves the file as it was. A copy of the folder on another computer takes the walkers only with the same
 * --node, which would repeat everything anyway. Each kept by group, so that every worker gets back the mix of kang_worker_new. */
void kang_herd_load(kang_state *ks)
{
    char path[640];
    u8 h[HERD_HDR], want[HERD_HDR], e[HERD_REC];
    herd_path(ks, path, sizeof path);
    FILE *f = fopen(path, "rb");
    if (!f) return;
    herd_header(ks, want);
    const bool head = fread(h, 1, HERD_HDR, f) == HERD_HDR, ok = head && !memcmp(h, want, HERD_HDR), other_node = head && !ok && !memcmp(h, want, 20);
    size_t cap = 0;
    const size_t most = 2 * (size_t)ks->K_total + 4096;          /* a run keeps its own walkers: more are no file of this run */
    while (ok && fread(e, 1, HERD_REC, f) == HERD_REC) {
        if (ks->nhin >= most) {
            pz_log(PZ_LOG_WARN, "kangaroo: %s holds more walkers than this run has: the rest of them are left out", path);
            break;
        }
        kang_hrec r = {{{0, 0, 0}}, e[24], e[25] ? -1 : 1};
        for (int j = 0; j < 3; j++)
            for (int b = 0; b < 8; b++) r.d.w[j] |= (u64)e[8 * j + b] << (8 * b);
        i192 m = r.d;
        if (i192_is_neg(&m)) i192_neg(&m);
        const u32 res = r.grp < ks->ngrp ? grp_res(ks, r.grp) : KANG_MOD, got = i192_mod_u32(&r.d, KANG_MOD);
        /* |d| < 2^190: the walkers on 3Q start down to -3W, beyond 2^189 above W = 2^187.4 (KANG_MAX_W_LOG2 is 188) */
        if (res == KANG_MOD || m.w[2] >> 62 || (got != res && got != (KANG_MOD - res) % KANG_MOD)) continue;   /* no walker of this table */
        if (ks->nhin == cap) ks->hin = pz_xrealloc(ks->hin, (cap = cap ? 2 * cap : 4096) * sizeof *ks->hin);
        ks->hin[ks->nhin++] = r;
    }
    fclose(f);
    pz_secure_zero(e, sizeof e);
    char n[32];
    if (ks->nhin) pz_log(PZ_LOG_INFO, "kangaroo: %s walkers of the last run continue from where they stopped (%s)", pz_fmt_u64(ks->nhin, n, sizeof n), path);
    else if (other_node) {                                        /* a forgotten --node: this run repeats the starts of another computer */
        unsigned long long node = 0;
        for (int b = 0; b < 8; b++) node |= (unsigned long long)h[20 + b] << (8 * b);
        pz_log(PZ_LOG_WARN, "kangaroo: %s holds the walkers of --node %llu, and this run is --node %u: they start again from new points (if this computer is "
               "node %llu, stop and resume with --node %llu)", path, node, ks->r->node, node, node);
    } else if (!ok) pz_log(PZ_LOG_INFO, "kangaroo: %s belongs to another walk (another jump table or other kinds of walkers): its walkers start again from new points", path);
    /* by group: a counting sort */
    kang_hrec *by = ks->nhin ? pz_xmalloc(ks->nhin * sizeof *by) : NULL;
    size_t at = 0;
    for (int g = 0; g < ks->ngrp; g++) {
        ks->gfirst[g] = at;
        for (size_t i = 0; i < ks->nhin; i++)
            if (ks->hin[i].grp == g) by[at++] = ks->hin[i];
        ks->gn[g] = at - ks->gfirst[g], ks->gnext[g] = 0;
    }
    if (ks->hin) pz_secure_zero(ks->hin, ks->nhin * sizeof *ks->hin);
    free(ks->hin);
    ks->hin = by;
}

/* The point of a saved walker, d*G + sigma*c*Q'; false when it is at infinity (d = 0 on a tame walker) */
static bool herd_point(const kang_state *ks, const kang_hrec *h, pz_gej *p)
{
    const u8 c = ks->grp_coef[h->grp];
    pz_ge cq = c == 3 ? ks->Q3 : ks->Qp;
    if (h->sigma < 0) pz_ge_neg(&cq, &cq);
    return walker_point(&h->d, c ? &cq : NULL, p);
}

typedef struct { kang_state *ks; kang_worker *w; const kang_hrec *slot; const u8 *has; int from, to; u64 rng[4]; } herd_task;

/* the saved walkers of slots idx[0..n), with one inversion; one that cannot be used starts from a new point */
static void herd_batch(herd_task *t, const int *idx, int n)
{
    pz_gej pj[KANG_START_BATCH];
    pz_ge p[KANG_START_BATCH];
    bool ok = true;
    memset(pj, 0, sizeof pj);
    for (int k = 0; k < n; k++) ok &= herd_point(t->ks, &t->slot[idx[k]], &pj[k]);
    if (ok && pz_gej_to_ge_batch(p, pj, (size_t)n)) {
        for (int k = 0; k < n; k++) start_set(t->w, idx[k], &p[k], t->slot[idx[k]].d, t->slot[idx[k]].sigma);
        return;
    }
    for (int k = 0; k < n; k++) {                                 /* one at infinity (practically never): one at a time */
        const kang_hrec *r = &t->slot[idx[k]];
        if (herd_point(t->ks, r, &pj[0]) && pz_gej_to_ge(&p[0], &pj[0])) start_set(t->w, idx[k], &p[0], r->d, r->sigma);
        else kang_restart_rng(t->ks, t->w, idx[k], t->rng);
    }
}

/* slots [from, to): the saved walkers back, KANG_START_BATCH at a time, and the runs of the others started from new points, as kang_start_range does */
static void *herd_thread(void *p)
{
    herd_task *t = p;
    int idx[KANG_START_BATCH], nb = 0;
    for (int i = t->from, fresh = t->from; i <= t->to; i++) {
        const bool saved = i < t->to && t->has && t->has[i];
        if (i == t->to || saved) {
            if (fresh < i) kang_start_range(t->ks, t->w, fresh, i, t->rng);
            fresh = i + 1;
        }
        if (saved && (idx[nb++] = i, nb == KANG_START_BATCH)) herd_batch(t, idx, nb), nb = 0;
    }
    if (nb) herd_batch(t, idx, nb);
    return NULL;
}

void kang_herd_start(kang_state *ks, kang_worker *w, int nthreads, u64 stream)
{
    kang_hrec *slot = NULL;
    u8 *has = NULL;
    pthread_mutex_lock(&ks->hmu);                                 /* each slot takes a saved walker of its own group, when one is left */
    for (int i = 0; i < w->K && ks->nhin; i++) {
        const int g = w->spec[i];
        if (ks->gnext[g] == ks->gn[g]) continue;
        if (!slot) slot = pz_xmalloc((size_t)w->K * sizeof *slot), has = pz_xcalloc((size_t)w->K, 1);
        slot[i] = ks->hin[ks->gfirst[g] + ks->gnext[g]++], has[i] = 1;
    }
    bool left = false;
    for (int g = 0; g < ks->ngrp; g++) left |= ks->gnext[g] < ks->gn[g];
    if (ks->hin && !left) pz_secure_zero(ks->hin, ks->nhin * sizeof *ks->hin), free(ks->hin), ks->hin = NULL, ks->nhin = 0;   /* all taken */
    pthread_mutex_unlock(&ks->hmu);
    if (nthreads <= 1) {                                          /* one thread: the new starts from the generator of the worker */
        herd_task t = {ks, w, slot, has, 0, w->K, {0}};
        memcpy(t.rng, w->rng, sizeof t.rng);
        herd_thread(&t);
        memcpy(w->rng, t.rng, sizeof t.rng);
    } else {
        if (nthreads > 32) nthreads = 32;
        pthread_t th[32];
        herd_task tk[32];
        const int per = (w->K + nthreads - 1) / nthreads;
        for (int t = 0; t < nthreads; t++) {
            tk[t] = (herd_task){ks, w, slot, has, t * per < w->K ? t * per : w->K, (t + 1) * per < w->K ? (t + 1) * per : w->K, {0}};
            krng_seed(tk[t].rng, ks->r->cfg.seed, "init", ks->epoch, stream * 64 + (u64)t);
            pthread_create(&th[t], NULL, herd_thread, &tk[t]);
        }
        for (int t = 0; t < nthreads; t++) pthread_join(th[t], NULL);
    }
    if (slot) pz_secure_zero(slot, (size_t)w->K * sizeof *slot);
    free(slot), free(has);
}

void kang_herd_put(kang_state *ks, kang_worker *w, unsigned *snap)
{
    kang_worker_sync(w);
    pthread_mutex_lock(&ks->hmu);
    const unsigned epoch = atomic_load_explicit(&ks->herd_epoch, memory_order_relaxed);
    bool put = true;
    if (snap) {                                                   /* once into each snapshot */
        put = ks->herd_snap && *snap != epoch;
        *snap = epoch;
    } else if (ks->herd_snap) {                                   /* a stop: every worker puts its walkers again as it ends */
        ks->herd_snap = false;
        ks->nhout = 0;
    }
    if (put && ks->nhout + (size_t)w->K > ks->caphout) {
        ks->caphout = ks->nhout + (size_t)w->K;
        ks->hout = pz_xrealloc(ks->hout, ks->caphout * sizeof *ks->hout);
    }
    for (int i = 0; put && i < w->K; i++) ks->hout[ks->nhout++] = (kang_hrec){w->d[i], w->spec[i], w->sigma[i] < 0 && w->kind[i] ? -1 : 1};
    pthread_mutex_unlock(&ks->hmu);
}

static bool herd_write(FILE *f, const kang_hrec *r, u8 e[HERD_REC])
{
    for (int j = 0; j < 3; j++)
        for (int b = 0; b < 8; b++) e[8 * j + b] = (u8)(r->d.w[j] >> (8 * b));
    e[24] = r->grp, e[25] = r->sigma < 0;
    return fwrite(e, 1, HERD_REC, f) == HERD_REC;
}

/* hmu held. herd.bin: the walkers of hout and the saved ones no worker took (for a later run with more), synced to the disk before the file
 * replaces the last one, which stays when the write fails; none once the key is found and saved. */
static void herd_file(kang_state *ks)
{
    char path[640], tmp[660];
    herd_path(ks, path, sizeof path);
    if (run_key_saved(ks->r)) {   /* solved: nothing to continue */
        remove(path);
        return;
    }
    const double t0 = pz_mono();
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = pz_fopen_private(tmp, false);                       /* the distances lead to the key, as those of dp.bin */
    u8 h[HERD_HDR], e[HERD_REC];
    herd_header(ks, h);
    bool ok = f && fwrite(h, 1, HERD_HDR, f) == HERD_HDR;
    u64 n = 0;
    for (size_t i = 0; ok && i < ks->nhout; i++, n++) ok = herd_write(f, &ks->hout[i], e);
    for (int g = 0; ok && ks->hin && g < ks->ngrp; g++)
        for (size_t i = ks->gfirst[g] + ks->gnext[g]; ok && i < ks->gfirst[g] + ks->gn[g]; i++, n++) ok = herd_write(f, &ks->hin[i], e);
    pz_secure_zero(e, sizeof e);
    if (f) ok = fflush(f) == 0 && pz_fd_sync(fileno(f)) == 0 && ok, ok = fclose(f) == 0 && ok;
    char nw[32];
    if (ok && pz_rename_replace(tmp, path) == 0) {
        pz_log(PZ_LOG_DEBUG, "kangaroo: %s walkers saved to %s in %.2f s", pz_fmt_u64(n, nw, sizeof nw), path, pz_mono() - t0);
    } else {
        remove(tmp);
        pz_log(PZ_LOG_WARN, "kangaroo: the walkers could not be saved to %s: the next run takes those of the last save, if any", path);
    }
}

void kang_herd_save(kang_state *ks)
{
    pthread_mutex_lock(&ks->hmu);
    herd_file(ks);
    pthread_mutex_unlock(&ks->hmu);
}

/* A snapshot opens every KANG_HERD_EVERY checkpoints, and the workers put their walkers into it between two rounds or launches. The next
 * checkpoint writes it, once the points the walkers passed are on the disk; a worker that did not put them by then (a GPU being reset) is
 * not in it. A stop drops an open snapshot, and opens none: the workers put their walkers as they end (kang_herd_put). */
void kang_herd_checkpoint(kang_state *ks)
{
    pthread_mutex_lock(&ks->hmu);
    if (ks->herd_snap) {
        herd_file(ks);
        ks->herd_snap = false;
        pz_secure_zero(ks->hout, ks->caphout * sizeof *ks->hout), free(ks->hout), ks->hout = NULL, ks->nhout = ks->caphout = 0;
    }
    if (++ks->herd_ckpts % KANG_HERD_EVERY == 0 && !atomic_load(&ks->r->stop)) {
        ks->herd_snap = true;
        atomic_fetch_add_explicit(&ks->herd_epoch, 1, memory_order_relaxed);
    }
    pthread_mutex_unlock(&ks->hmu);
}
