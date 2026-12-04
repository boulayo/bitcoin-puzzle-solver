/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* kangaroo_priv.h - internals of the symmetric Gaudry-Schost kangaroo shared
 * by the CPU workers, the GPU workers and the self-test.
 *
 * Algorithm (see docs/ALGORITHMS.md, sections 4.1, 8.8 and 8.10):
 *   Exponents are relative to base = start: the unknown x = key - base lies in [0, W). Walkers move on equivalence classes
 *   {P, -P} (canonical representative = even y). Every walker is E = c*x + u with c = 0 (tame), 1 (wild on Q) or 3 (wild on 3Q),
 *   its start u in a fixed residue class mod 12 and every jump a multiple of 12, so the residue of a walker never changes. The
 *   species (c, residue, zone, share: kang_species) are chosen so that the pairs that can meet are the ones whose equation
 *   (c1 - c2) x = u2 - u1 has a whole solution for many x. Every walker carries its exact exponent d and a sign sigma, so a
 *   collision of E1 = s1 c1 x + d1 and E2 = s2 c2 x + d2 (s = sign of the walker) gives (s1 c1 - s2 c2) x = d2 - d1: ANY two
 *   distinct-kind distinguished points on the same class reveal x.
 *
 *   Every start zone is split into bands with their own shares, and the mean jump is W^(3/4)/16: without drift a walker stays
 *   within about sqrt(n) jumps of its start, and with long walks short jumps leave too few pairs of walks that can cross
 *   (puzzle 135 on one machine: 1.35 instead of 1.02). */
#ifndef PZ_KANGAROO_PRIV_H
#define PZ_KANGAROO_PRIV_H

#include "common.h"
#include "kangaroo.h"
#include "kernels/pz_kang.h"   /* KANG_NESC, KANG_CK_PERIOD, KANG_NOTAG: shared with the GPU kernel */
#include <pzcore/ec.h>

#define KANG_R 256               /* jump table size */
#define KANG_KSHIFT 3            /* bits of the kind code at the bottom of tagk */
#define KANG_K_THREAD_MAX 4096   /* walkers per CPU thread: one field inversion per round of the herd (measured optimum) */
#define KANG_LOG_BUF_INIT 32768  /* records in each of the two buffers of the log of distinguished points (1 MiB) */
/* Steps, in units of sqrt(W), whose distinguished points the table must hold at 80 % load when memory sets dp_bits; the table starts with
 * room for them too. The search costs 1.06 sqrt(W) on average and goes beyond 1.3 sqrt(W) about once in three: then the table thins
 * itself (table_thin) and a collision is seen with the delay of dp_bits + 1, the one a margin twice as large would have had from the start.
 * Each bit less halves the delay of the distinguished points (about 1 to 2 K 2^dp / sqrt(W) steps, docs/RESEARCH.md 8.7): a margin
 * of 4 would cost one or two bits wherever memory decides, up to 29 % more steps on puzzles 135 and 140 with 2^20 to 2^22 walkers (GPUs)
 * and 8 to 64 GiB of RAM. */
#define KANG_DP_MEM_MARGIN 1.3L
/* The overhead rule of dp_bits: the largest dp with K 2^dp / sqrt(W) at most this (so between half of it and it). After the collision that
 * solves, the walker that arrived second still has to reach a distinguished point, 2^dp steps on average while the whole herd walks: the
 * search costs about 0.95 K 2^dp more steps (docs/RESEARCH.md 8.13), 0.35 % of sqrt(W) on average with 0.005. Each halving costs twice
 * the table and twice dp.bin; where memory sets dp_bits the rule changes nothing. */
#define KANG_DP_OVERHEAD 0.005L

/* signed 192-bit integer (two's complement) */
typedef struct { u64 w[3]; } i192;

static inline i192 i192_zero(void) { i192 r = {{0, 0, 0}}; return r; }
static inline void i192_add_u128(i192 *a, u128 v)
{
    u128 t = (u128)a->w[0] + (u64)v;
    a->w[0] = (u64)t;
    t = (t >> 64) + a->w[1] + (u64)(v >> 64);
    a->w[1] = (u64)t;
    a->w[2] += (u64)(t >> 64);
}
static inline void i192_neg(i192 *a)
{
    u128 t = (u128)(~a->w[0]) + 1;
    a->w[0] = (u64)t;
    t = (t >> 64) + (u128)(~a->w[1]);
    a->w[1] = (u64)t;
    a->w[2] = ~a->w[2] + (u64)(t >> 64);
}
static inline bool i192_is_neg(const i192 *a) { return a->w[2] >> 63; }
static inline void i192_add(i192 *r, const i192 *a, const i192 *b)
{
    u128 t = (u128)a->w[0] + b->w[0];
    r->w[0] = (u64)t;
    t = (t >> 64) + a->w[1] + b->w[1];
    r->w[1] = (u64)t;
    r->w[2] = a->w[2] + b->w[2] + (u64)(t >> 64);
}
static inline void i192_sub(i192 *r, const i192 *a, const i192 *b)
{
    i192 nb = *b;
    i192_neg(&nb);
    i192_add(r, a, &nb);
}
static inline i192 i192_from_signed(bool neg, const pz_u256 *mag)
{
    i192 r = {{mag->w[0], mag->w[1], mag->w[2]}};
    if (neg) i192_neg(&r);
    return r;
}

/* a walker of the herd across stops: its distance, its group of species, its sign */
typedef struct kang_hrec { i192 d; u8 grp; int8_t sigma; } kang_hrec;

/* distinguished-point record: 32 bytes. tagk = (x.n[2] & ~7) | kind. The steps write (x.n[2] & ~3) | the code tame / wild with its sign
 * (0 to 2); kang_dp_recode turns that into the code of the species (0 to 4) and clears bit 2. */
typedef struct { u64 tagk; i192 d; } dp_rec;
/* An entry of the table: 16 bytes, the tag and where the whole record is. A match of two tags of the same kind needs nothing more (the walker is
 * restarted); a match of two kinds, once a campaign plus a few false matches of the 61 bits of the tag, reads the distance back. ref is 1 + the
 * index of the record in the log (kang_log_get: from the file, or from the buffers not written yet), or KANG_REF_SPILL | the index of its copy in
 * ks->spill, for the points that are in no log (no file, or the disk refused them beyond KANG_LOG_BUF_MAX); 0 is an empty slot. Half the 32 bytes of
 * a record: where memory sets dp_bits, one bit less, and half the delay of the distinguished points. */
typedef struct { u64 tagk, ref; } dp_ent;
#define KANG_REF_SPILL ((u64)1 << 63)
#define KANG_AT_NEW (~(u64)0)    /* kang_table_insert: a new point, to be logged (otherwise the index of the record in the log) */
#define KIND_TAME 0
#define KIND_WILD_P 1            /* wild, sigma = +1 */
#define KIND_WILD_M 2            /* wild, sigma = -1 */
#define KIND_WILD3_P 3           /* wild on 3Q, sigma = +1 */
#define KIND_WILD3_M 4           /* wild on 3Q, sigma = -1 */
#define KANG_MOD 12              /* jumps are multiples of it, every walker keeps its start residue */

/* A species of walkers: E = coef*x + u, u = res (mod KANG_MOD) uniform in [lo, hi] thousandths of W,
 * share w millionths of the herd (each zone is split into bands with their own shares). */
typedef struct { u8 coef, res; int16_t lo, hi; uint32_t w; } kang_species;
#define KANG_SPEC_MAX 1024       /* bands in a table of species (net-06 has 864) */
#define KANG_GRP_MAX 64          /* groups of bands with the same coefficient and residue (at most 3 coefficients x 12 residues) */

typedef struct {
    unsigned R;
    pz_fe jx[KANG_R + KANG_NESC], jy[KANG_R + KANG_NESC];
    u128 jv[KANG_R + KANG_NESC];
    u64 dp_mask;                 /* applied to x.n[1] */
    unsigned dp_bits;
    u64 cap_since;               /* watchdog: steps without a DP before a restart (about 24 * 2^dp_bits: 64 bits); only
                                  * tested at the checkpoint steps */
} kang_params_t;

typedef struct kang_state {
    run_ctx *r;
    pz_u256 W;                      /* interval width */
    u8 jump_tag[4];              /* first 4 bytes of the SHA-256 of the jump table, equal on all computers of a campaign: in the header of the log,
                                  * and in hex (pz_hex_encode) the id the messages show */
    pz_u256 base;                   /* key = base + x */
    pz_ge Qp;                       /* pubkey - base*G */
    pz_ge Q3;                       /* 3*Qp */
    long double sqrtW;
    kang_params_t P;
    int K_thread;                /* walkers per CPU thread */
    int K_total;
    /* DP table */
    dp_ent *tab;
    u64 cap;                     /* entries: any number (slot_of) */
    u64 count;
    dp_rec *spill;               /* the records of the entries that are in no log (KANG_REF_SPILL), under mu; they count against the memory limit */
    u64 nspill, capspill;
    u64 thin_mask;               /* only DPs whose (tag>>KANG_KSHIFT)&thin_mask == 0 are stored once the table is full */
    unsigned thin_level;
    pthread_mutex_t mu;
    /* Append-only log for resume (kang_log.c). The distinguished points that enter the table are collected in logbuf under mu. A full
     * logbuf is exchanged for the empty wbuf, still under mu, which takes microseconds, and the thread that did it writes the block
     * after it let go of mu: a slow disk does not hold up the others. wmu serializes everything that touches the file and the fields
     * marked (w); a thread takes mu before wmu, never the reverse. wbuf holds the records that came out of logbuf and are not in the
     * file yet (being written, or kept for another try after a failure); they come before those in logbuf. */
    pthread_mutex_t wmu;
    FILE *log;                   /* (w) */
    dp_rec *logbuf;
    size_t nlog, caplog;
    dp_rec *wbuf;                /* (w) */
    size_t nw, capw;             /* (w) */
    bool log_ready;              /* a block was taken out of logbuf and waits for its writer: the one that unlocks mu writes it */
    bool log_refs;               /* the log is open (kang_load_log): new entries refer to their records in it instead of a copy in spill */
    u64 log_next;                /* index in the log of the next record that enters logbuf: the records are the file's log_recs, then wbuf, then
                                  * logbuf, so the last nlog are in logbuf and the nw before them in wbuf. Under mu */
    u64 log_recs;                /* (w) whole records known to be in the file (loaded + flushed) */
    bool log_broken;             /* (w) the last write failed: the file is cut back to whole records and reopened before the next one */
    unsigned log_hdr;            /* (w) length of the header of the open log: KANG_LOG_HDR, or KANG_LOG_HDR4 for a log of version 4 */
    _Atomic bool log_warned;     /* the full-disk warning was given (until a write succeeds again) */
    char log_path[620];
    /* statistics */
    _Atomic u64 dups, restarts, rejected, dropped;
    u64 loaded;
    u64 epoch;
    /* The table of species (schema 3, or net-06 for a network campaign, docs/NETWORK.md 6) and its groups: the bands with the same
     * coefficient and residue form a group, numbered in the order of their first band. A walker belongs to a group for life, and each start
     * draws a band of its group by the shares: grp_band lists the bands of group g from grp_first[g] (grp_n[g] of them), grp_cum their shares
     * summed up to and including each one. */
    bool net;                    /* a campaign of the shared network: public jump seed, secret starts, every point logged */
    const kang_species *spec;
    int nspec, ngrp;
    u8 grp_coef[KANG_GRP_MAX];
    uint16_t grp_first[KANG_GRP_MAX], grp_n[KANG_GRP_MAX], grp_band[KANG_SPEC_MAX];
    u64 grp_w[KANG_GRP_MAX], grp_cum[KANG_SPEC_MAX];
    _Atomic u64 net_starts;      /* starts drawn so far in this session (network campaigns: the number in the HMAC of a start) */
    long double expected_steps;
    /* The size of the table as the progress line shows it. The plain fields above are written under mu, and a rebuild of the table (growth,
     * thinning) holds mu for as long as it takes (seconds, for a table of GiB): the reporter reads these copies instead, so that it does not
     * wait for the lock (a pause of 15 s in its loop reads as a suspension of the system). Written under mu, read without. */
    _Atomic u64 count_mirror, cap_mirror;
    _Atomic unsigned thin_mirror;
    /* The herd across stops (herd.bin): the walkers of the last run, taken by the workers that start, and those of this run, put by the
     * workers into a snapshot or as they end. Under hmu; herd_epoch is written under it and read without. */
    pthread_mutex_t hmu;
    struct kang_hrec *hin, *hout;  /* hin: by group, gn[g] of group g from gfirst[g], of which gnext[g] are taken */
    size_t nhin, nhout, caphout, gfirst[KANG_GRP_MAX], gn[KANG_GRP_MAX], gnext[KANG_GRP_MAX];
    unsigned herd_ckpts;           /* checkpoints of the running search so far */
    bool herd_snap;                /* a snapshot is open: hout holds the walkers of the workers that put them into it */
    _Atomic unsigned herd_epoch;   /* the number of the last snapshot opened */
} kang_state;

/* per-worker (CPU or host-side GPU) kangaroo herd */
typedef struct kang_worker {
    int K;
    pz_fe *x, *y;
    i192 *d;
    u8 *kind;                    /* 0 tame, 1 wild (wild on 3Q: 3; the steps only test kind != 0) */
    u8 *spec;                    /* group of species of each walker (index in ks->grp_*: one coefficient and one residue) */
    int8_t *sigma;
    u32 *prev, *prev2;           /* tags of the points one and two steps back */
    u64 *lastdp;                 /* value of `round` at the last distinguished point (or restart) of each walker */
    u32 *ck, *ckprev, *mn;       /* fruitless cycles: the checkpoint (key of its point, tag of the point before), least tag since */
    u8 *esc;                     /* back on the checkpoint: leaving the cycle from its point of least tag */
    u64 round;                   /* steps taken by every walker of the herd (the step number of the next round) */
    pz_fe *dx, *tmp;
    u32 *jidx;
    dp_rec *dpbuf;
    int *dpidx;
    int ndp, dpcap;
    int *restart;                /* indices needing a new random start */
    int nrestart;
    const kang_params_t *P;
    u64 rng[4];
    /* lane-parallel rounds (kang_vec_impl.inc): the coordinates in vector form, allocated by the first such round */
    void *vx, *vy, *vdx, *vtmp;
    void *vaux;                  /* distances, tags, counters and signs in vector form */
    u64 *vjt;                    /* jump points as limbs, then the jump distances */
    u8 *vstale;                  /* x[i] / y[i] written by scalar code: reload the lane */
    void (*vsync)(struct kang_worker *);   /* copies the vector coordinates back to x / y */
} kang_worker;

/* The herd across stops (docs/ALGORITHMS.md 4.7): every walker's distance, sign and group go to herd.bin in the campaign folder every
 * KANG_HERD_EVERY checkpoints (30 minutes) and when the run stops, and the next run takes them back: its point is d*G + sigma*c*Q', and it
 * walks on from there. Without it the end of a run throws away every walker's steps since its last distinguished point, K * 2^dp steps on
 * average, which with many walkers and many zero bits is most of the work; with it an end without a stop (a crash, a kill, a power cut)
 * loses the steps since the last snapshot. The file tells the jump table it was made with and the --node of its computer: with a file of
 * another table or another computer the walkers start from new points. */
#define KANG_HERD_EVERY 30
void kang_herd_load(kang_state *ks);
void kang_herd_start(kang_state *ks, kang_worker *w, int nthreads, u64 stream);   /* the saved walkers first, new starts for the rest */
/* The walkers of w, to be saved. Between two rounds, with *snap the number of the last snapshot the worker put them into: into the open
 * snapshot when it is another one (otherwise nothing). As the worker ends, with snap NULL: the first such put drops an open snapshot. */
void kang_herd_put(kang_state *ks, kang_worker *w, unsigned *snap);
/* Whether a snapshot opened since snapshot `snap`: one load, for the loop of the workers. */
static inline bool kang_herd_due(kang_state *ks, unsigned snap) { return atomic_load_explicit(&ks->herd_epoch, memory_order_relaxed) != snap; }
void kang_herd_checkpoint(kang_state *ks);   /* at a checkpoint of the running search, once dp.bin is on the disk: the snapshots */
void kang_herd_save(kang_state *ks);         /* at the end of the run: herd.bin (removed once solved) */

/* Fruitless cycles. The walk on classes {P, -P} falls into short cycles that never reach a distinguished point:
 * 2-cycles (about 1 step in 2R) are avoided by the prev2 rule, but 4-, 6-, ... cycles remain, about one every 4 R^2
 * steps (2.6e5 with R = 256): with dp_bits around 45 every walker would be trapped within minutes. At every checkpoint
 * step (step number a multiple of KANG_CK_PERIOD) each walker takes its state as its checkpoint and keeps the least tag
 * seen since; coming back to the checkpoint state means a cycle, and the walker leaves it from the point of least tag
 * with an escape jump (a table of its own, so that the walk cannot fall back into the same cycle through the regular
 * jumps).
 *
 * Walkers that met must keep walking together: that is what makes their collision visible at the next distinguished
 * point. They do not share a step number (another thread, GPU or computer, or one that arrived later on the same
 * trail), so their checkpoints are on different points of the trail, and no decision may depend on where the
 * checkpoint is. The jump depends on the point and on the 2-cycle rule, so on the state (point before, point, whether
 * the point is the one of two steps before): the point alone comes back after the 2-cycle rule (P, Q, P, then another
 * jump) without any cycle, and a walker whose checkpoint was that P would leave by the escape jump where the others
 * take the 2-cycle rule (about once in 33 000 steps for two walkers: half the meetings were lost at 15 zero bits, nearly all at 20).
 * So the checkpoint is the whole state, and the test compares it whole: the key of the point (its tag with the top bit
 * flipped when the 2-cycle rule applies there) and the tag of the point before. Coming back to that state is a true
 * cycle of the walk, whichever state of the cycle the checkpoint was, and every walker in it leaves from the same
 * point, the one of least tag, by the same escape jump. A false match needs two tags of 32 bits to agree (2^-64 a
 * step); with the point tag alone it was 2^-32, and one in about 16 of them made an escape jump (once in 2^36 steps).
 *
 * A tag is the low 32 bits of x.n[2]. Jump index of a walker at a point with low word x0 and tag t, the tags of the
 * points one and two steps back being prev and prev2 (pure function of the state). */
static inline u32 kang_tag(u64 n2) { return (u32)n2; }
static inline u32 kang_key(u32 t, u32 prev2) { return t ^ ((u32)(t == prev2) << 31); }   /* the tag, top bit flipped by the 2-cycle rule */
static inline u32 kang_jump_index(u32 R, u64 x0, u32 t, u32 prev, u32 prev2, u32 ck, u32 ckprev, u32 mn, u8 esc)
{
    if ((esc || (kang_key(t, prev2) == ck && prev == ckprev)) && t == mn) return R + (u32)((x0 >> 16) & (KANG_NESC - 1));
    u32 j = (u32)x0 & (R - 1);
    if (t == prev2) j = (j + 1) & (R - 1);   /* deterministic 2-cycle escape */
    return j;
}

/* State update of the cycle detection as the walker leaves the point of tag t (prev, prev2: the tags one and two steps before it, as for
 * its jump); bnd: this is a checkpoint step. The checkpoint is ck (the key of the point) and ckprev (the tag of the point before). */
static inline void kang_cycle_update(bool bnd, u32 t, u32 prev, u32 prev2, u32 *ck, u32 *ckprev, u32 *mn, u8 *esc)
{
    const u32 key = kang_key(t, prev2);
    if (*esc || (key == *ck && prev == *ckprev)) {
        if (t == *mn) { *esc = 0; *ck = *ckprev = *mn = KANG_NOTAG; }      /* leaves now */
        else if (*esc && bnd) { *esc = 0; *ck = key; *ckprev = prev; *mn = t; }   /* not found within a period: start over */
        else *esc = 1;
    } else if (bnd) {
        *ck = key;
        *ckprev = prev;
        *mn = t;
    } else if (t < *mn) {
        *mn = t;
    }
}

/* Room for one more distinguished point in w->dpbuf (it grows when a caller accumulates several rounds, as the GPU
 * self-test does; a worker that empties it every round never exceeds K). */
static inline void kang_dp_reserve(kang_worker *w)
{
    if (w->ndp < w->dpcap) return;
    w->dpcap *= 2;
    w->dpbuf = pz_xrealloc(w->dpbuf, sizeof(dp_rec) * (size_t)w->dpcap);
    w->dpidx = pz_xrealloc(w->dpidx, sizeof(int) * (size_t)w->dpcap);
}

/* The kind code of a distinguished point of walker i, written by a step (tame / wild with its sign), becomes the code of its
 * species (three bits). */
static inline void kang_dp_recode(const kang_worker *w, dp_rec *r, int i)
{
    unsigned k = (unsigned)(r->tagk & 3);
    if (k && w->kind[i] == 3) k += 2;
    r->tagk = (r->tagk & ~7ULL) | k;
}

kang_state *kang_create(run_ctx *r);
int kang_configure(kang_state *ks, int k_gpu_total);
void kang_destroy(kang_state *ks);
int kang_load_log(kang_state *ks);
int kang_flush_log(kang_state *ks);                                                      /* no lock held: every point collected so far to the file and the disk; 0, or -1 when they refuse */
void kang_table_unlock(kang_state *ks);                                                  /* mu held: lets go of it, then writes the block this thread took out of the log, if any */
typedef struct { u64 read, added, dups, skipped; bool solved; char jump_id[9]; } kang_merge_stats;   /* jump_id: that of the file, when it differs */
int kang_merge_file(kang_state *ks, const char *path, kang_merge_stats *st);                /* a KANG_HDR_* value (KANG_HDR_OK: merged) */

/* The file of distinguished points (kang_log.c) and the table it feeds (kangaroo.c). Header of the logs of this campaign: the magic, the
 * fingerprint of the campaign (kang_log_fp) and the first 4 bytes of the hash of the jump table (jump_tag): a log written with another
 * jump table (another seed) holds points the walks of this one never meet. Logs of version 4 ("PZDP4", versions 1.9.1 to 1.11.0) have the
 * same records and no jump table in their header: they are loaded, appended to and merged as they are. Logs of other layouts of the
 * walkers ("PZDP1" to "PZDP3", written by versions up to 1.9.0) have other kind codes and another base: they are refused as any file
 * that is not a log of the campaign. */
#define KANG_LOG_MAGIC "PZDP5\n"
#define KANG_LOG_MAGIC4 "PZDP4\n"
#define KANG_LOG_HDR 42          /* magic, fingerprint, jump table */
#define KANG_LOG_HDR4 38         /* magic, fingerprint */
void kang_log_fp(const kang_state *ks, u8 fp[32]);                                       /* fingerprint of the campaign in a log header */
/* What the first six bytes of a file say: not a log this program reads, the current layout, version 4 (no jump table in the header), or
 * one that only a newer version of the program writes. */
enum { KANG_LOG_FOREIGN, KANG_LOG_CURRENT, KANG_LOG_V4, KANG_LOG_NEWER };
int kang_log_class(const u8 magic[6]);
/* What the header of a log says, for loading and for merging it: one of this campaign (version 4 included), shorter than its header but the
 * beginning of one of ours, another campaign's or not a log, a newer version, this campaign's with another jump table, or a read error. */
enum { KANG_HDR_OK, KANG_HDR_SHORT, KANG_HDR_FOREIGN, KANG_HDR_NEWER, KANG_HDR_OTHER_JUMPS, KANG_HDR_READ_ERR };
FILE *kang_log_create(kang_state *ks, const char *path, const u8 fp[32]);               /* a log with the current header; sets log_hdr */
bool kang_log_push(kang_state *ks, const dp_rec *rec, u64 *idx);                         /* mu held: false when there was no room; *idx: its index in the log */
bool kang_log_get(kang_state *ks, u64 idx, dp_rec *out);                                 /* mu held: the record at index idx of the log, from the buffers or the file */
long long kang_log_read(kang_state *ks, FILE *f);                                        /* the records of an open log into the table: their number, -1 on a read error */
int kang_table_insert(kang_state *ks, const dp_rec *rec, u64 at);                        /* mu held: 1 inserted, 0 duplicate, 2 solved, -1 skipped. at: KANG_AT_NEW
                                                                                          * or the index of the record in the log it comes from */
int kang_kind_coef(unsigned k);                                                          /* coefficient of x in the exponent of a point of kind k */

kang_worker *kang_worker_new(kang_state *ks, int K, u64 stream);
void kang_worker_free(kang_worker *w);
void kang_restart_one(kang_state *ks, kang_worker *w, int i);
void kang_init_herd(kang_state *ks, kang_worker *w);

/* Inserts DPs into the shared table. dup_out[k] is set for records that
 * duplicate an entry of the same kind (the walker should be restarted).
 * Returns true when the key has been found. */
bool kang_insert_dps(kang_state *ks, const dp_rec *recs, int n, bool *dup_out);

/* ISA variants of one batch round over the herd. */
void kang_round_base(kang_worker *w);
void kang_round_x86(kang_worker *w);
void kang_round_avx2v(kang_worker *w);
void kang_round_avx512v(kang_worker *w);
void kang_round_avx512i(kang_worker *w);
void kang_round_avx512i2(kang_worker *w);     /* the same, two vectors at a time in the second half of the step (see kv_bwd_step) */
typedef void (*kang_round_fn)(kang_worker *);
/* The step variants this build has, the portable one first (kangaroo.c); `supported` tells whether this CPU can run one. */
typedef struct { const char *id, *name; bool (*supported)(void); kang_round_fn fn; } kang_round_variant;
const kang_round_variant *kang_round_variants(int *n);
/* The fastest round on this CPU among those that pass kang_round_check (measured once per process); kangaroo.h has its name. */
kang_round_fn kang_pick_round(void);
/* Makes w->x / w->y current (after lane-parallel rounds). */
void kang_worker_sync(kang_worker *w);
/* Runs `fn` and the portable scalar round side by side on identical herds (distinguished points, restarts, a walker
 * forced onto its jump point) and compares everything; false at the first difference. */
bool kang_round_check(kang_round_fn fn, int K, int rounds);
/* PZ_KANG_MIX: whether the threads after the first of a core run the scalar step. env 0 or 1 decides; -1: the rates of whole cores
 * with the chosen step on every thread (uniform) and in the mixed layout (mixed) do, with a 3 % margin. */
bool kang_mix_wanted(int env, double uniform, double mixed);
/* Whether thread `slot` (pinned by sysinfo_pin_thread) is on a CPU that is not the first of its physical core. */
bool kang_slot_is_sibling(const sysinfo_t *s, int slot);

/* Runs the CPU herd until stop. */
void kang_cpu_worker_main(kang_state *ks, int widx, int slot, u64 stream);

#endif
