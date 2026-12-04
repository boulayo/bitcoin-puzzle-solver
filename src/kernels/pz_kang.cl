/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* pz_kang.cl - symmetric kangaroo step kernel (a jump history instead of a distance carried from step to step).
 *
 * Mirrors kang_isa.inc exactly (same arithmetic, same tie-breaking, same events), so the host can verify a device herd
 * against the CPU implementation bit for bit.
 *
 * State per kangaroo = 32 uints:
 *   [0..7] x  [8..15] y  [16..21] d (192-bit two's complement, as of the start of the launch)
 *   [22] kind (0 tame / 1 wild)  [23] sigma flag (1 => sigma = -1)
 *   [24] tag one step back  [25] tag two steps back  [26] cycle checkpoint: key of its point  [27] least tag since
 *   [28] leaving a cycle (0/1)  [29,30] step number of the last distinguished point or restart (64-bit)
 *   [31] cycle checkpoint: tag of the point before its point (kangaroo_priv.h: the checkpoint is the state of the walker)
 * jump table: per jump 20 uints = x[8] y[8] v[4]; R regular jumps, then KANG_NESC escape jumps. In global memory, not __constant:
 * every walker reads its own entry, and the constant cache serializes the reads of a warp at different addresses (NVIDIA)
 * DP record = KANG_DP_WORDS (10) uints: tagk_lo tagk_hi d[6] index pad
 *
 * Why it is built like this. The private arrays of a work-item (tens of KB) live in device memory, and the kernel is
 * limited by that traffic, not by arithmetic. So:
 *  - The distance d is not carried from step to step. Each step appends one 16-bit entry to a history buffer (jump
 *    index, and whether the point was negated); d is rebuilt by replaying the entries, at the end of the launch for all
 *    kangaroos and, for the rare distinguished points, when they occur (from d at the start of the launch).
 *  - One pass per round instead of two. The pass that moves the kangaroos also computes the denominators of the next
 *    round and their running products, so the walker's x is not read again. The running products alternate between
 *    prefix and suffix products from one round to the next (the pass runs downwards, then upwards, ...): Montgomery's
 *    trick works with either, and each pass reads the products the previous one left behind and overwrites them.
 *  - The state a step needs besides x and y is a few 32-bit words (tags, flags, jump index); the cycle words are written only when
 *    they change, the tags one and two steps back at every step (writing the second once per launch moves 7 bytes less per step on the
 *    SASS, but gained at most 1.5 % on an RTX A2000 and lost up to 19 %: RESEARCH.md section 5, after 1.19.2).
 * The history of a launch is rounds * NK * work-items 16-bit entries, laid out so that the work-items of a warp write
 * adjacent addresses. Entry: bits 0-8 jump index, bit 9 negated, 0xFFFF no step (a round skipped for a zero product). */

#ifndef NK
#define NK 64
#endif
#ifndef MC
#define MC 1                       /* kangaroos per block of stored batch products (1: every one) */
#endif
#define KS KANG_STATE_WORDS        /* KANG_* are in pz_kang.h, which the builds put in front of this file (the host reads it too) */
#define JS KANG_JUMP_WORDS
#define H_NOP 0xFFFFu
#define H_FLIP 0x200u
#define H_JMASK 0x1FFu
#define FL_KIND 1u
#define FL_SG 2u
#define FL_ESC 4u
#define FL_TWO 8u                  /* the 2-cycle rule applies at the walker's point (its tag is the one of two steps back) */
#define FL_AT 16u                  /* the walker's state is its checkpoint: it has come round a cycle */
#define FL_JSHIFT 8

/* the distance of jump j: one 16-byte load (an entry is 80 bytes and its distance starts 64 bytes into it, so it is 16-byte aligned) */
inline uint4 jump_dist(__global const uint *jump, const uint j) { return *(__global const uint4 *)(jump + j * JS + 16); }

inline void d_add_jump(uint d[6], const uint4 v)
{
    ulong acc = (ulong)d[0] + v.x;
    d[0] = (uint)acc;
    ulong c = acc >> 32;
    acc = (ulong)d[1] + v.y + c; d[1] = (uint)acc; c = acc >> 32;
    acc = (ulong)d[2] + v.z + c; d[2] = (uint)acc; c = acc >> 32;
    acc = (ulong)d[3] + v.w + c; d[3] = (uint)acc; c = acc >> 32;
    acc = (ulong)d[4] + c; d[4] = (uint)acc; c = acc >> 32;
    d[5] += (uint)c;
}

inline void d_neg(uint d[6])
{
    ulong c = 1;
    for (int i = 0; i < 6; i++) { ulong s = (ulong)(~d[i]) + c; d[i] = (uint)s; c = s >> 32; }
}

/* kang_key: the tag of a point (low 32 bits of x.n[2]), its top bit flipped when it is the tag of two steps back (the 2-cycle rule) */
inline uint kang_key(const uint t, const uint prev2) { return t ^ (t == prev2 ? 0x80000000u : 0u); }

/* jump chosen by a kangaroo (kang_jump_index in kangaroo_priv.h): low bits of x, moved to the next jump when the walk would close a
 * 2-cycle, or an escape jump at the point of least tag of a detected cycle. at: the state of the walker is its checkpoint (the key of the
 * point is ck and the tag of the point before is the one of the checkpoint: the caller reads that tag only when the key matches). Returns
 * the bits of FL: the index, FL_TWO and FL_AT. */
inline uint kang_jflags(const fe *x, uint prev2, uint at, uint mn, uint esc, uint R)
{
    const uint tag = x->v[4], two = tag == prev2;
    uint j;
    if ((esc || at) && tag == mn) j = R + ((x->v[0] >> 16) & (KANG_NESC - 1));
    else j = ((x->v[0] & (R - 1u)) + two) & (R - 1u);
    return (j << FL_JSHIFT) | (two ? FL_TWO : 0u) | (at ? FL_AT : 0u);
}

/* kang_cycle_update as the walker leaves the point of tag t (key: its key, at: FL_AT of its jump): on a checkpoint step (bnd) take the
 * checkpoint, keep the least tag since, leave from it once back on it. Returns 1 when the checkpoint was taken here (the caller keeps the
 * tag of the point before as the other half of it), 2 when it was dropped, 0 otherwise. */
inline uint kang_cycle(int bnd, uint t, uint key, uint at, uint *ck, uint *mn, uint *esc)
{
    if (*esc || at) {
        if (t == *mn) { *esc = 0; *ck = *mn = KANG_NOTAG; return 2u; }
        if (*esc && bnd) { *esc = 0; *ck = key; *mn = t; return 1u; }
        *esc = 1;
    } else if (bnd) {
        *ck = key;
        *mn = t;
        return 1u;
    } else if (t < *mn) {
        *mn = t;
    }
    return 0u;
}

/* one entry of the history: d += the jump it names (whose distance v was loaded before), negated if the point was */
inline void kang_replay_one(uint d[6], const uint h, const uint4 v)
{
    if (h == H_NOP) return;
    d_add_jump(d, v);
    if (h & H_FLIP) d_neg(d);
}
inline uint hist_jump(const uint h) { return h == H_NOP ? 0u : (h & H_JMASK); }   /* a round without a step reads a valid entry */

/* d += the jumps of `nr` rounds of the history of one kangaroo (entries off0, off0 + stride, ...). The history is far larger than the
 * caches: its entries, then their jump distances, are loaded KANG_REPLAY_BATCH at a time before they are used, so that the loads of a
 * batch wait for the memory together instead of one after the other. */
#define KANG_REPLAY_BATCH 8
inline void kang_replay(__global const ushort *hist, const size_t off0, const size_t stride, const uint nr, __global const uint *jump, uint d[6])
{
    uint i = 0;
    for (; i + KANG_REPLAY_BATCH <= nr; i += KANG_REPLAY_BATCH) {
        uint h[KANG_REPLAY_BATCH];
#pragma unroll
        for (int k = 0; k < KANG_REPLAY_BATCH; k++) h[k] = hist[off0 + (size_t)(i + k) * stride];
#pragma unroll
        for (int k = 0; k < KANG_REPLAY_BATCH; k++) kang_replay_one(d, h[k], jump_dist(jump, hist_jump(h[k])));
    }
    for (; i < nr; i++) {
        const uint h = hist[off0 + (size_t)i * stride];
        kang_replay_one(d, h, jump_dist(jump, hist_jump(h)));
    }
}

/* The distance in the state `st` of a walker at the end of a launch: += the jumps of its `nr` rounds. On CUDA a call of its own, like
 * kang_emit_dp: the registers of the batches of the replay then take no part in the allocation of the kernel's main loop. */
PZ_NOINLINE void kang_replay_state(__global uint *st, __global const ushort *hist, const size_t off0, const size_t stride, const uint nr,
                                   __global const uint *jump)
{
    uint d[6];
    for (int i = 0; i < 6; i++) d[i] = st[16 + i];
    kang_replay(hist, off0, stride, nr, jump, d);
    for (int i = 0; i < 6; i++) st[16 + i] = d[i];
}

/* A distinguished point after round `rd` of the launch: d is rebuilt from its value at the start of the launch */
PZ_NOINLINE void kang_emit_dp(__global const uint *st, __global const ushort *hist, const size_t off0, const size_t stride, const uint nr,
                              __global const uint *jump, __global uint *dps, __global uint *dpcount, const uint dps_cap, const uint widx,
                              const uint kindcode, const uint t4, const uint t5)
{
    uint d[6];
    for (int i = 0; i < 6; i++) d[i] = st[16 + i];
    kang_replay(hist, off0, stride, nr, jump, d);
    const uint slot = atomic_inc(dpcount);
    if (slot < dps_cap) {
        __global uint *o = dps + (size_t)slot * KANG_DP_WORDS;
        o[0] = (t4 & ~3u) | kindcode;
        o[1] = t5;
        for (int i = 0; i < 6; i++) o[2 + i] = d[i];
        o[8] = widx;
        o[9] = 0;
    }
}

/* The words of a walker besides x and y, in separate arrays so that the kernels capped at 128 registers read each word where they use it
 * (one word of 16 bytes read at the start of the step kept three more registers live through it and spilled some of them on sm_75): FL[k]
 * the flags (FL_*) and the jump index, PP[k] the tags one and two steps back, written at every step as one 8-byte word, and CM[k] the
 * key of the checkpoint, the least tag since and the tag of the point before the checkpoint (read only when a key matches, written only
 * when the checkpoint changes). KANG_TAGS declares the tag arrays, KANG_TAGS_IN fills them from the state, KANG_TAGS_OUT writes them back
 * and KANG_TAGS_STEP is the part of the step that reads and updates them (needs k, f, tag and bnd declared; leaves ck, mn, esc and prev2
 * declared). */
#define KANG_TAGS uint PP[NK][2], CM[NK][3]
#define KANG_TAGS_IN(k, prev, prev2, ck, mn, ckprev) do { PP[k][0] = prev; PP[k][1] = prev2; CM[k][0] = ck; CM[k][1] = mn; CM[k][2] = ckprev; } while (0)
#define KANG_TAGS_OUT(s, k) do { s[24] = PP[k][0]; s[25] = PP[k][1]; s[26] = CM[k][0]; s[27] = CM[k][1]; s[31] = CM[k][2]; } while (0)
#define KANG_TAGS_STEP \
            uint ck = CM[k][0], mn = CM[k][1], esc = (f >> 2) & 1u; \
            const uint ck0 = ck, mn0 = mn; \
            const uint prev2 = PP[k][0];                   /* the old prev becomes prev2 */ \
            const uint kc = kang_cycle(bnd, tag, tag ^ ((f & FL_TWO) << 28), (f >> 4) & 1u, &ck, &mn, &esc); \
            if (ck != ck0 || mn != mn0) { CM[k][0] = ck; CM[k][1] = mn; } \
            if (kc) CM[k][2] = kc == 1u ? prev2 : KANG_NOTAG; \
            PP[k][0] = tag; \
            PP[k][1] = prev2;

/* the step of one kangaroo once its inverse ik is known; needs k, rd, n, bnd, f (= FL[k]), J, xk, yk, jx, jy, ik, t, lam, x3, y3, J2 declared */
#define KANG_STEP { \
            fe_sub_norm(&t, &yk, &jy);                     /* x, y and the jump points are normalized */ \
            fe_mul(&lam, &t, &ik); \
            fe_sqr(&x3, &lam); \
            fe_sub2(&x3, &x3, &xk, &jx); \
            fe_normalize(&x3); \
            fe_sub_norm(&t, &xk, &x3); \
            fe_mul(&y3, &lam, &t); \
            fe_sub_norm(&y3, &y3, &yk); \
            fe_normalize(&y3); \
            const uint flip = y3.v[0] & 1u; \
            fe_cneg_norm(&y3, flip);                       /* canonical representative: even y */ \
            hist[(size_t)rd * HS + (size_t)k * pz_n + gid] = (ushort)(J | (flip ? H_FLIP : 0u)); \
            /* cycle detection with the tag of the point just left */ \
            const uint tag = xk.v[4]; \
            KANG_TAGS_STEP \
            const uint sg = ((f >> 1) & 1u) ^ flip; \
            const uint at3 = kang_key(x3.v[4], prev2) == ck && tag == CM[k][2];   /* the point before x3 is the one just left */ \
            const uint jf = kang_jflags(&x3, prev2, at3, mn, esc, R); \
            J2 = jf >> FL_JSHIFT; \
            FL[k] = (f & FL_KIND) | (sg << 1) | (esc << 2) | jf; \
            X[k] = x3; \
            Y[k] = y3; \
            if ((x3.v[2] & dp_mask_lo) == 0 && (x3.v[3] & dp_mask_hi) == 0) { \
                const uint kindcode = (f & FL_KIND) == 0 ? 0u : (sg == 0 ? 1u : 2u); \
                kang_emit_dp(state + (size_t)(base + k) * KS, hist, (size_t)k * pz_n + gid, HS, rd + 1, jump, dps, dpcount, dps_cap, base + k, kindcode, \
                             x3.v[4], x3.v[5]); \
                LD[k] = n + 1; \
            } else if (bnd && n + 1 - LD[k] > cap) { \
                const uint slot = atomic_inc(rcount); \
                if (slot < rlist_cap) rlist[slot] = base + k; \
                LD[k] = n + 1; \
            } \
}

/* One launch = `rounds` steps of the NK kangaroos of this work-item; the number of rounds is at most the depth of the
 * history buffer. Step number of the first round: step_hi:step_lo (the same for every kangaroo of the herd). */
__kernel void pz_kang_step(__global uint *state, __global const uint *jump, __global uint *dps, __global uint *dpcount,
                           __global uint *rlist, __global uint *rcount, __global ushort *hist, const uint rounds, const uint dp_mask_lo,
                           const uint dp_mask_hi, const uint cap_lo, const uint cap_hi, const uint dps_cap, const uint rlist_cap, const uint R,
                           const uint step_lo, const uint step_hi, const uint pz_n)
{
    const uint gid = (uint)get_global_id(0);
    PZ_GUARD(gid);
    const uint base = gid * NK;
    const size_t HS = (size_t)NK * pz_n;                  /* history stride between rounds */
    fe X[NK], Y[NK];
#if MC > 1
    fe TP[2][NK / MC];                                    /* products at the block boundaries, two sets used alternately */
#else
    fe TP[NK];
#endif
    uint FL[NK];                                          /* flags and jump index */
    KANG_TAGS;                                            /* the tags (KANG_TAGS_*) */
    ulong LD[NK];
    const ulong cap = (ulong)cap_lo | ((ulong)cap_hi << 32);
    const ulong step0 = (ulong)step_lo | ((ulong)step_hi << 32);
    for (int k = 0; k < NK; k++) {
        __global const uint *s = state + (size_t)(base + k) * KS;
        for (int i = 0; i < 8; i++) { X[k].v[i] = s[i]; Y[k].v[i] = s[8 + i]; }
        const uint prev = s[24], prev2 = s[25], ck = s[26], mn = s[27], esc = s[28], ckprev = s[31];
        KANG_TAGS_IN(k, prev, prev2, ck, mn, ckprev);
        LD[k] = (ulong)s[29] | ((ulong)s[30] << 32);
        const uint at = kang_key(X[k].v[4], prev2) == ck && prev == ckprev;
        FL[k] = (s[22] & 1u) | ((s[23] & 1u) << 1) | ((esc & 1u) << 2) | kang_jflags(&X[k], prev2, at, mn, esc, R);
    }
    /* denominators of the first round and their prefix products */
    fe acc;
    for (int k = 0; k < NK; k++) {
        fe jx, d;
        fe_load_g16(&jx, jump + (FL[k] >> FL_JSHIFT) * JS);
        fe_sub_norm(&d, &X[k], &jx);
#if MC > 1
        if (k % MC == 0) { if (k == 0) fe_set_u32(&TP[0][0], 1); else TP[0][k / MC] = acc; }
#endif
        if (k == 0) acc = d;
        else fe_mul(&acc, &acc, &d);
#if MC == 1
        TP[k] = acc;
#endif
    }
    for (uint rd = 0; rd < rounds; rd++) {
        const ulong n = step0 + rd;
        const int bnd = (n & (KANG_CK_PERIOD - 1)) == 0;   /* checkpoint step: cycle detection, watchdog */
        {
            fe chk = acc;
            fe_normalize(&chk);
            if (fe_is_zero(&chk)) {
                /* a kangaroo sits on its jump point (practically never): all of them restart, no more steps this launch */
                for (int k = 0; k < NK; k++) {
                    const uint slot = atomic_inc(rcount);
                    if (slot < rlist_cap) rlist[slot] = base + k;
                }
                for (uint r2 = rd; r2 < rounds; r2++)
                    for (int k = 0; k < NK; k++) hist[(size_t)r2 * HS + (size_t)k * pz_n + gid] = H_NOP;
                break;
            }
        }
        fe inv;
        fe_inv(&inv, &acc);
        const int dir = rd & 1;                            /* even rounds: down (prefix products), odd rounds: up (suffix) */
        const int more = rd + 1 < rounds;
        fe accn;
#if MC > 1
        for (int b = 0; b < NK / MC; b++) {
            fe BX[MC], BD[MC], BQ[MC];
            /* denominators of this block (kept for the steps, with x) and, from the stored product of all later blocks, the product of
             * the denominators after each walker of the block */
#pragma unroll
            for (int c = 0; c < MC; c++) {
                const int i = b * MC + c, k = dir ? i : NK - 1 - i;
                fe jx0;
                BX[c] = X[k];
                fe_load_g16(&jx0, jump + (FL[k] >> FL_JSHIFT) * JS);
                fe_sub_norm(&BD[c], &BX[c], &jx0);
            }
            BQ[MC - 1] = TP[rd & 1][NK / MC - 1 - b];
#pragma unroll
            for (int c = MC - 2; c >= 0; c--) fe_mul(&BQ[c], &BQ[c + 1], &BD[c + 1]);
            if (more) { if (b == 0) fe_set_u32(&TP[(rd + 1) & 1][0], 1); else TP[(rd + 1) & 1][b] = accn; }
#pragma unroll
            for (int c = 0; c < MC; c++) {
                const int i = b * MC + c, k = dir ? i : NK - 1 - i;
                const uint f = FL[k];
                const uint J = f >> FL_JSHIFT;
                const fe xk = BX[c], yk = Y[k];
                fe jx, jy, ik, lam, t, x3, y3;
                uint J2;
                fe_load_g16(&jx, jump + J * JS);
                fe_load_g16(&jy, jump + J * JS + 8);
                if (i < NK - 1) {
                    fe_mul(&ik, &inv, &BQ[c]);
                    fe_mul(&inv, &inv, &BD[c]);
                } else {
                    ik = inv;
                }
                KANG_STEP
                if (more) {                                /* denominator of the next round, running product */
                    fe jx2, d2;
                    fe_load_g16(&jx2, jump + J2 * JS);
                    fe_sub_norm(&d2, &x3, &jx2);
                    if (i == 0) accn = d2;
                    else fe_mul(&accn, &accn, &d2);
                }
            }
        }
#else
        for (int i = 0; i < NK; i++) {
            const int k = dir ? i : NK - 1 - i;
            const uint f = FL[k];
            const uint J = f >> FL_JSHIFT;
            const fe xk = X[k], yk = Y[k];
            fe jx, jy, ik, lam, t, x3, y3;
            uint J2;
            fe_load_g16(&jx, jump + J * JS);
            fe_load_g16(&jy, jump + J * JS + 8);
            if (i < NK - 1) {
                const fe pk = TP[dir ? k + 1 : k - 1];
                fe d;
                fe_mul(&ik, &inv, &pk);
                fe_sub_norm(&d, &xk, &jx);
                fe_mul(&inv, &inv, &d);
            } else {
                ik = inv;
            }
            KANG_STEP
            if (more) {                                    /* denominator of the next round, running product */
                fe jx2, d2;
                fe_load_g16(&jx2, jump + J2 * JS);
                fe_sub_norm(&d2, &x3, &jx2);
                if (i == 0) accn = d2;
                else fe_mul(&accn, &accn, &d2);
                TP[k] = accn;
            }
        }
#endif
        if (more) acc = accn;
    }
    /* write the herd back; d advances by the jumps of the whole launch */
    for (int k = 0; k < NK; k++) {
        __global uint *s = state + (size_t)(base + k) * KS;
        kang_replay_state(s, hist, (size_t)k * pz_n + gid, HS, rounds, jump);
        for (int i = 0; i < 8; i++) { s[i] = X[k].v[i]; s[8 + i] = Y[k].v[i]; }
        const uint f = FL[k];
        s[22] = f & 1u;
        s[23] = (f >> 1) & 1u;
        KANG_TAGS_OUT(s, k);
        s[28] = (f >> 2) & 1u;
        s[29] = (uint)LD[k];
        s[30] = (uint)(LD[k] >> 32);
    }
}
