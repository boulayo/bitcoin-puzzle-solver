/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* SPDX-FileCopyrightText: 2026 Leonardo Boulay */
/* dpfeed.c - the points of dp.bin (see dpfeed.h). */
#include "dpfeed.h"
#include "sys.h"
#include <pzcore/seal.h>
#include <string.h>
#include <sys/types.h>

static const uint8_t ORDER[32] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xfe,
                                  0xba, 0xae, 0xdc, 0xe6, 0xaf, 0x48, 0xa0, 0x3b, 0xbf, 0xd2, 0x5e, 0x8c, 0xd0, 0x36, 0x41, 0x41};

static uint64_t le64(const uint8_t *p)
{
    uint64_t v = 0;
    for (int i = 7; i >= 0; i--) v = v << 8 | p[i];
    return v;
}

/* out = n - mag (mag < 2^192 < n), big-endian */
static void order_minus(const uint8_t mag[32], uint8_t out[32])
{
    int borrow = 0;
    for (int i = 31; i >= 0; i--) {
        const int v = ORDER[i] - mag[i] - borrow;
        out[i] = (uint8_t)v;
        borrow = v < 0;
    }
}

/* whether tagk, the first word of a record, is the tag of the point x: bits 131 to 191 of x (x.n[2] of pzsolve) above the kind */
static bool tag_is(uint64_t tagk, const uint8_t x[32])
{
    uint64_t limb2 = 0;
    for (int i = 8; i < 16; i++) limb2 = limb2 << 8 | x[i];
    return !((tagk ^ limb2) >> 3);
}

bool dpfeed_point(const secp256k1_context *ctx, const record_net *net, const uint8_t rec[DPBIN_REC], own_point *out)
{
    static const int COEF[3] = {0, 1, -1};                    /* the kinds of src/kangaroo_priv.h: tame, wild +, wild - */
    const uint64_t tagk = le64(rec);
    const unsigned kind = (unsigned)(tagk & 7);
    if (kind > 2) return false;
    uint64_t w[3] = {le64(rec + 8), le64(rec + 16), le64(rec + 24)};
    const bool neg = w[2] >> 63;
    if (neg) {                                                 /* |d| of the two's complement */
        unsigned carry = 1;
        for (int i = 0; i < 3; i++) {
            w[i] = ~w[i] + carry;
            carry = carry && w[i] == 0;
        }
    }
    uint8_t mag[32] = {0};
    for (int i = 0; i < 3; i++)
        for (int b = 0; b < 8; b++) mag[31 - 8 * i - b] = (uint8_t)(w[i] >> (8 * b));
    if (neg) order_minus(mag, out->d);
    else memcpy(out->d, mag, 32);
    out->t = COEF[kind];
    secp256k1_pubkey r, q = net->qp;
    uint8_t c[33];
    size_t cl = 33;
    bool ok = secp256k1_ec_pubkey_create(ctx, &r, out->d);    /* d*G, constant time: d is a secret */
    if (ok && out->t) {
        const secp256k1_pubkey dg = r;
        const secp256k1_pubkey *both[2] = {&dg, &q};
        ok = (out->t > 0 || secp256k1_ec_pubkey_negate(ctx, &q)) && secp256k1_ec_pubkey_combine(ctx, &r, both, 2);
    }
    ok = ok && secp256k1_ec_pubkey_serialize(ctx, c, &cl, &r, SECP256K1_EC_COMPRESSED);
    if (ok && c[0] == 3) {                                     /* the record names the even-y point: -R = (-t)Q' + (-d)G */
        out->t = -out->t;
        ok = secp256k1_ec_seckey_negate(ctx, out->d);
    }
    if (ok) memcpy(out->x, c + 1, 32);
    ok = ok && tag_is(tagk, out->x) && record_dp_ok(out->x, net->dpbits);
    pz_secure_zero(mag, sizeof mag);
    pz_secure_zero(w, sizeof w);
    if (!ok) pz_secure_zero(out, sizeof *out);
    return ok;
}

bool dpfeed_tag(const uint8_t rec[DPBIN_REC], const uint8_t x[32], int t)
{
    const uint64_t tagk = le64(rec), kind = tagk & 7;
    return tag_is(tagk, x) && (kind ? kind <= 2 && t : !t);
}

bool dpfeed_open(dpfeed *df, const char *path)
{
    memset(df, 0, sizeof *df);
    uint8_t hdr[DPBIN_HDR];
    df->f = sys_fopen(path, "rb");                             /* the distances of the home: not for the programs pzpeer starts */
    if (!df->f) return false;
    setvbuf(df->f, NULL, _IONBF, 0);                            /* nor in a buffer of stdio: dpfeed_read wipes its own */
    if (fread(hdr, 1, sizeof hdr, df->f) != sizeof hdr || memcmp(hdr, "PZDP5\n", 6) != 0) {
        dpfeed_close(df);
        return false;
    }
    return true;
}

void dpfeed_close(dpfeed *df)
{
    if (df->f) fclose(df->f);
    df->f = NULL;
}

uint64_t dpfeed_waiting(dpfeed *df)
{
    if (!df->f || fseeko(df->f, 0, SEEK_END) != 0) return 0;   /* dpfeed_read seeks to its record before it reads */
    const off_t end = ftello(df->f);
    const uint64_t all = end > DPBIN_HDR ? (uint64_t)(end - DPBIN_HDR) / DPBIN_REC : 0;
    return all > df->next ? all - df->next : 0;
}

/* the point of the next record when the caller knows it (df->known), without its distance */
static bool known_point(const dpfeed *df, const record_net *net, const uint8_t rec[DPBIN_REC], own_point *p)
{
    record r;
    if (!df->known || !df->known(df->user, df->next - df->bad, &r) || !dpfeed_tag(rec, r.x, r.t) || !record_dp_ok(r.x, net->dpbits))
        return false;
    memset(p, 0, sizeof *p);
    memcpy(p->x, r.x, 32), p->t = r.t;
    return true;
}

int dpfeed_read(const secp256k1_context *ctx, const record_net *net, dpfeed *df, own_point *out, int max)
{
    int n = 0;
    uint8_t rec[64][DPBIN_REC];
    if (fseeko(df->f, (off_t)(DPBIN_HDR + df->next * DPBIN_REC), SEEK_SET) != 0) return 0;
    for (size_t want = 0, got = 0; n < max && got == want;) {  /* up to the end, or to a record being written */
        want = max - n < 64 ? (size_t)(max - n) : 64;
        got = fread(rec, DPBIN_REC, want, df->f);
        for (size_t i = 0; i < got; i++, df->next++)
            if (known_point(df, net, rec[i], &out[n]) || dpfeed_point(ctx, net, rec[i], &out[n])) out[n++].index = df->next;
            else df->bad++;
    }
    clearerr(df->f);                                           /* the next call sees what pzsolve appended meanwhile */
    pz_secure_zero(rec, sizeof rec);
    return n;
}

bool dpfeed_find(const secp256k1_context *ctx, const record_net *net, const char *path, const uint8_t x[32], int t, uint8_t d[32])
{
    static uint8_t rec[512][DPBIN_REC];
    dpfeed df;
    own_point p;
    bool found = false;
    if (!dpfeed_open(&df, path)) return false;
    for (size_t n; !found && (n = fread(rec, DPBIN_REC, 512, df.f)) > 0;)
        for (size_t i = 0; i < n && !found; i++)                /* by the tag, few are recomputed */
            found = dpfeed_tag(rec[i], x, t) && dpfeed_point(ctx, net, rec[i], &p) && !memcmp(p.x, x, 32) && p.t == t;
    if (found) memcpy(d, p.d, 32);
    pz_secure_zero(&p, sizeof p), pz_secure_zero(rec, sizeof rec);
    dpfeed_close(&df);
    return found;
}
