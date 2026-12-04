/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* SPDX-FileCopyrightText: 2026 Leonardo Boulay */
/* t_record.c - the keys of a home, the record of a distinguished point, its proof of possession and the points of dp.bin records. The
 * points are built here with libsecp256k1 from known scalars: a puzzle key k, the start of a range, distances d of both signs. */
#include "peertest.h"
#include "dpfeed.h"
#include "keys.h"
#include "sys.h"
#include <pzcore/hash.h>
#include <secp256k1_schnorrsig.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>


static secp256k1_context *ctx;
static const uint8_t FP[32] = {0xf0, 0x0d};

static void hashed(const char *s, uint8_t out[32]) { pz_sha256((const uint8_t *)s, strlen(s), out); }

static void pub33(const uint8_t sec[32], uint8_t out[33])
{
    secp256k1_pubkey p;
    size_t n = 33;
    CHECK(secp256k1_ec_pubkey_create(ctx, &p, sec) && secp256k1_ec_pubkey_serialize(ctx, out, &n, &p, SECP256K1_EC_COMPRESSED));
}

static void test_keys(void)
{
    uint8_t seed[32], fp2[32] = {1}, a[32], b[32];
    hashed("home seed", seed);
    node_identity id, id2, few;
    CHECK(keys_identity(ctx, seed, FP, NODE_ID_ZERO_BITS, &id));
    CHECK(id.id[0] == 0 && id.id[1] == 0 && keys_id_ok(id.id, NODE_ID_ZERO_BITS));
    uint8_t again[32];
    keys_node_id(id.xonly, again);
    CHECK(!memcmp(again, id.id, 32));
    /* deterministic, and another network gives another: at 8 bits, as 16 take seconds */
    CHECK(keys_identity(ctx, seed, FP, 8, &few) && keys_identity(ctx, seed, FP, 8, &id2) && id2.j == few.j && !memcmp(id2.sec, few.sec, 32));
    CHECK(keys_identity(ctx, seed, fp2, 8, &id2) && memcmp(id2.xonly, few.xonly, 32) != 0);
    CHECK(!memcmp(id.pub33 + 1, id.xonly, 32));                                                 /* the Noise key has the same x */
    keys_start_key(seed, FP, a);
    keys_start_key(seed, fp2, b);
    CHECK(memcmp(a, b, 32) != 0 && memcmp(a, id.sec, 32) != 0);
    CHECK(keys_coin(ctx, seed, FP, 0, a) && keys_coin(ctx, seed, FP, 1, b) && memcmp(a, b, 32) != 0);
    uint8_t zid[32] = {0, 0, 0xff}, nid[32] = {0, 1};
    CHECK(keys_id_ok(zid, NODE_ID_ZERO_BITS) && !keys_id_ok(nid, NODE_ID_ZERO_BITS));
    CHECK(keys_id_ok(nid, 15) && !keys_id_ok(nid, 16) && keys_id_ok(zid, 16) && !keys_id_ok(zid, 17) && keys_id_ok(nid, 0));
    /* fewer bits (the tests of the network): the first j whose ID has 4 zero bits, about 16 tries, at or before the one with 16 */
    CHECK(keys_identity(ctx, seed, FP, 4, &few) && keys_id_ok(few.id, 4) && few.j <= id.j);
    CHECK(few.j == id.j || !keys_id_ok(few.id, NODE_ID_ZERO_BITS));
    CHECK(!keys_identity(ctx, seed, FP, 33, &few));
}

static bool exists(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (f) fclose(f);
    return f != NULL;
}

#ifndef _WIN32
static mode_t mode_of(const char *path)
{
    struct stat st;
    return lstat(path, &st) == 0 ? st.st_mode : 0;
}
#endif

/* the files of the secrets: only this user reads them, whatever was at their place before */
static void test_key_files(void)
{
    char dir[200], path[240], other[240], tmp[260], err[400];
    uint8_t v[32], got[32];
    hashed("a secret", v);
    CHECK(pt_tmpdir("t_record", dir, sizeof dir));
    snprintf(path, sizeof path, "%s/home.seed", dir);
    snprintf(other, sizeof other, "%s/elsewhere", dir);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    CHECK(keys_file_read(path, got, err, sizeof err) == 0);                                  /* none yet */
    CHECK(keys_file_write(path, v) && keys_file_read(path, got, err, sizeof err) == 1 && !memcmp(got, v, 32) && !exists(tmp));
    hashed("another secret", v);                                                             /* over the file that is there */
    CHECK(keys_file_write(path, v) && keys_file_read(path, got, err, sizeof err) == 1 && !memcmp(got, v, 32) && !exists(tmp));
    FILE *f = fopen(other, "w");
    CHECK(f && fputs("not touched\n", f) >= 0);
    if (f) fclose(f);
#ifndef _WIN32                                                 /* who may read a file, and links: on Windows the folder decides (sys.h) */
    CHECK((mode_of(path) & 0777) == 0600);
    /* a file that others can read: refused, and replaced by a private one when written (O_TRUNC kept its mode) */
    CHECK(chmod(path, 0644) == 0 && keys_file_read(path, got, err, sizeof err) == -1 && strstr(err, "chmod 600"));
    CHECK(keys_file_write(path, v) && (mode_of(path) & 0777) == 0600 && keys_file_read(path, got, err, sizeof err) == 1);
    /* a link: never followed, replaced by the file itself (the place it pointed to is left alone) */
    CHECK(chmod(other, 0600) == 0 && remove(path) == 0 && symlink(other, path) == 0);
    CHECK(keys_file_read(path, got, err, sizeof err) == -1);
    CHECK(keys_file_write(path, v) && S_ISREG(mode_of(path)) && keys_file_read(path, got, err, sizeof err) == 1);
    char back[32] = "";
    f = fopen(other, "r");
    CHECK(f && fgets(back, sizeof back, f) && !strcmp(back, "not touched\n"));
    if (f) fclose(f);
    /* a leftover temporary file, even a link, does not stop a write nor receive the secret */
    CHECK(symlink(other, tmp) == 0 && keys_file_write(path, v) && !exists(tmp) && keys_file_read(path, got, err, sizeof err) == 1);
#endif
    /* not 64 hex digits */
    f = fopen(path, "w");
    CHECK(f && fputs("-1 not a key\n", f) >= 0);
    if (f) fclose(f);
    CHECK(keys_file_read(path, got, err, sizeof err) == -1 && strstr(err, "64 hex digits"));
    CHECK(remove(path) == 0 && remove(other) == 0 && rmdir(dir) == 0);
}

/* a network with a known key: P = k*G, base, dpbits 0 (every point is distinguished) */
static void make_net(record_net *net, unsigned dpbits)
{
    uint8_t k[32], base[32] = {0}, p[33];
    hashed("puzzle key", k);
    base[31] = 0x10, base[20] = 0x01;
    pub33(k, p);
    CHECK(record_net_init(ctx, net, FP, dpbits, p, base));
}

/* R = t*Q' + d*G, its x and whether its y is even */
static bool point(const record_net *net, int t, const uint8_t d[32], uint8_t x[32])
{
    secp256k1_pubkey r, q = net->qp;
    uint8_t c[33];
    size_t n = 33;
    if (!secp256k1_ec_pubkey_create(ctx, &r, d)) {
        CHECK(!"d is a valid scalar");
        return false;
    }
    if (t) {
        const secp256k1_pubkey dg = r;
        const secp256k1_pubkey *both[2] = {&dg, &q};
        if (t < 0) CHECK(secp256k1_ec_pubkey_negate(ctx, &q));
        CHECK(secp256k1_ec_pubkey_combine(ctx, &r, both, 2));
    }
    CHECK(secp256k1_ec_pubkey_serialize(ctx, c, &n, &r, SECP256K1_EC_COMPRESSED));
    memcpy(x, c + 1, 32);
    return c[0] == 2;
}

static void test_record(void)
{
    record_net net;
    make_net(&net, 0);
    uint8_t seed[32];
    hashed("owner", seed);
    node_identity id;
    CHECK(keys_identity(ctx, seed, FP, 0, &id));               /* record_check asks only that the owner be a key */
    record r = {.t = -1, .dp = 0}, back;
    uint8_t d[32], enc[RECORD_LEN];
    hashed("distance", d);
    d[0] = 0;
    if (!point(&net, r.t, d, r.x)) {                           /* the even-y point: -R = (-t)Q' + (-d)G */
        r.t = -r.t;
        CHECK(secp256k1_ec_seckey_negate(ctx, d));
        CHECK(point(&net, r.t, d, r.x));
    }
    memcpy(r.owner, id.xonly, 32);
    CHECK(record_check(ctx, &net, &r));
    record_encode(&r, enc);
    CHECK(enc[0] == (uint8_t)(int8_t)r.t && enc[1] == 0 && !memcmp(enc + 2, r.x, 32) && !memcmp(enc + RECORD_SHORT, id.xonly, 32));
    uint8_t enc2[RECORD_LEN], wire[RECORD_SHORT];
    CHECK(record_decode(enc, &back) && record_check(ctx, &net, &back));
    record_encode(&back, enc2);
    CHECK(!memcmp(enc2, enc, RECORD_LEN));                       /* compared by the encoding: the struct has padding */
    record_short_encode(&r, wire);                               /* the first bytes alone, and the owner apart (a STORE, own.bin) */
    CHECK(!memcmp(wire, enc, RECORD_SHORT) && record_short_decode(wire, id.xonly, &back));
    record_encode(&back, enc2);
    CHECK(!memcmp(enc2, enc, RECORD_LEN));
    wire[0] = 2;
    CHECK(!record_short_decode(wire, id.xonly, &back));
    uint8_t e2[RECORD_LEN];
    memcpy(e2, enc, sizeof e2), e2[0] = 2;
    CHECK(!record_decode(e2, &back));                           /* no such type */
    memcpy(e2, enc, sizeof e2), e2[1] = RECORD_DP_MAX + 1;
    CHECK(!record_decode(e2, &back));                           /* more zero bits than a record may claim */
    memcpy(e2, enc, sizeof e2), e2[2] ^= 1;
    CHECK(!record_decode(e2, &back) || !record_check(ctx, &net, &back) || memcmp(back.x, r.x, 32));
    memset(e2 + RECORD_SHORT, 0xff, 32);
    CHECK(record_decode(e2, &back) && !record_check(ctx, &net, &back));   /* an owner that is no key */
    record_net other = net;
    other.dpbits = 1;
    CHECK(!record_check(ctx, &other, &r));                      /* fewer zero bits than the network asks */
    other = net;
    back = r, back.dp = 30;
    CHECK(!record_check(ctx, &other, &back));                   /* claims 30 zero bits that a random x has not */
    /* the proof of possession */
    uint8_t asker[32], nonce[32], sig[64], wrong[32];
    hashed("asker", asker), hashed("nonce", nonce);
    CHECK(record_prove(ctx, &net, &r, d, asker, nonce, sig) && record_proof_ok(ctx, &net, &r, asker, nonce, sig));
    nonce[0] ^= 1;
    CHECK(!record_proof_ok(ctx, &net, &r, asker, nonce, sig));
    nonce[0] ^= 1;
    memcpy(wrong, d, 32), wrong[31] ^= 1;
    CHECK(!record_prove(ctx, &net, &r, wrong, asker, nonce, sig));   /* without the distance there is no proof */
    record r2 = r;
    r2.t = r.t ? 0 : 1;                                          /* another type on the same x: the distance does not fit */
    CHECK(!record_prove(ctx, &net, &r2, d, asker, nonce, sig));
    CHECK(record_prove(ctx, &net, &r, d, asker, nonce, sig) && !record_proof_ok(ctx, &net, &r2, asker, nonce, sig));
    other = net, other.fp[5] ^= 1;
    CHECK(!record_proof_ok(ctx, &other, &r, asker, nonce, sig));   /* the proof binds the network */
    r2 = r, r2.owner[0] ^= 1;
    CHECK(!record_proof_ok(ctx, &net, &r2, asker, nonce, sig));    /* and the owner the record names */
    /* the zero bits */
    uint8_t x[32] = {0};
    x[23] = 0x01;
    CHECK(record_dp_ok(x, 0) && !record_dp_ok(x, 1));
    x[23] = 0, x[22] = 0x80;
    CHECK(record_dp_ok(x, 15) && !record_dp_ok(x, 16));
    x[22] = 0, x[24] = 0xff, x[15] = 0xff;                      /* bits 63 and 128: outside */
    CHECK(record_dp_ok(x, 64));
}

/* a record of dp.bin from a kind and a signed distance d = sign * mag, with the tag of its point; mag is below 2^191 (the top bit of mag24
 * is cleared), as the distances of pzsolve, which are signed 192-bit integers */
static void dp_record(const record_net *net, unsigned kind, int sign, const uint8_t mag24_in[24], uint8_t rec[DPBIN_REC], uint8_t x[32])
{
    uint8_t mag24[24];
    memcpy(mag24, mag24_in, 24);
    mag24[0] &= 0x7f;
    uint64_t w[3] = {0, 0, 0};
    for (int i = 0; i < 24; i++) w[2 - i / 8] = w[2 - i / 8] << 8 | mag24[i];
    uint8_t d[32] = {0};
    memcpy(d + 8, mag24, 24);
    if (sign < 0) {
        CHECK(secp256k1_ec_seckey_negate(ctx, d));
        unsigned carry = 1;
        for (int i = 0; i < 3; i++) {
            w[i] = ~w[i] + carry;
            carry = carry && w[i] == 0;
        }
    }
    static const int coef[3] = {0, 1, -1};
    (void)point(net, coef[kind], d, x);
    uint64_t limb2 = 0;
    for (int i = 8; i < 16; i++) limb2 = limb2 << 8 | x[i];
    const uint64_t tagk = (limb2 & ~7ULL) | kind;
    for (int b = 0; b < 8; b++) rec[b] = (uint8_t)(tagk >> (8 * b));
    for (int i = 0; i < 3; i++)
        for (int b = 0; b < 8; b++) rec[8 + 8 * i + b] = (uint8_t)(w[i] >> (8 * b));
}

/* the points a home published before, for dpfeed (known): those of the records of the test file, the third replaced by the first */
static bool known_points(void *user, uint64_t i, record *r)
{
    const own_point *q = user;
    if (i > 2) return false;
    memset(r, 0, sizeof *r);
    memcpy(r->x, q[i].x, 32), r->t = q[i].t;
    return true;
}

static void test_dpfeed(void)
{
    record_net net;
    make_net(&net, 0);
    for (unsigned kind = 0; kind < 3; kind++)
        for (int sign = -1; sign <= 1; sign += 2)
            for (int trial = 0; trial < 4; trial++) {
                uint8_t h[32], rec[DPBIN_REC], x[32], x2[32];
                char label[32];
                snprintf(label, sizeof label, "d %u %d %d", kind, sign, trial);
                hashed(label, h);
                dp_record(&net, kind, sign, h, rec, x);
                own_point p;
                CHECK(dpfeed_point(ctx, &net, rec, &p));
                CHECK(!memcmp(p.x, x, 32));
                CHECK(point(&net, p.t, p.d, x2) && !memcmp(x2, x, 32));       /* R = t*Q' + d*G with even y */
                rec[0] ^= 0x08;                                                 /* a tag that is not the point's */
                CHECK(!dpfeed_point(ctx, &net, rec, &p));
                rec[0] ^= 0x08;
                rec[0] = (uint8_t)((rec[0] & ~7) | 3);                          /* wild on 3Q: not in the network */
                CHECK(!dpfeed_point(ctx, &net, rec, &p));
            }
    /* a file: the header, two records, a third cut in half; then the rest of it */
    const char *path = PZ_TEST_DIR "/t_record_dp.bin";
    FILE *f = fopen(path, "wb");
    CHECK(f != NULL);
    if (!f) return;
    uint8_t hdr[DPBIN_HDR] = "PZDP5\n", rec[3][DPBIN_REC], x[32], h[32];
    fwrite(hdr, 1, sizeof hdr, f);
    for (int i = 0; i < 3; i++) {
        char label[24];
        snprintf(label, sizeof label, "file %d", i);
        hashed(label, h);
        dp_record(&net, (unsigned)i, 1, h, rec[i], x);
    }
    fwrite(rec[0], 1, DPBIN_REC, f);
    fwrite(rec[1], 1, DPBIN_REC, f);
    fwrite(rec[2], 1, 10, f);
    fflush(f);
    dpfeed df;
    own_point p[8];
    CHECK(dpfeed_open(&df, path));
    CHECK(dpfeed_read(ctx, &net, &df, p, 8) == 2 && df.next == 2 && p[1].index == 1);
    CHECK(dpfeed_read(ctx, &net, &df, p, 8) == 0);
    fwrite(rec[2] + 10, 1, DPBIN_REC - 10, f);
    fclose(f);
    CHECK(dpfeed_read(ctx, &net, &df, p, 8) == 1 && p[0].index == 2 && df.bad == 0);
    dpfeed_close(&df);
    /* the tag: x and the kind of the record (tame: t 0; wild: t 1 or -1, as y is even or odd) */
    own_point q[3];
    for (int i = 0; i < 3; i++) CHECK(dpfeed_point(ctx, &net, rec[i], &q[i]));
    CHECK(dpfeed_tag(rec[0], q[0].x, 0) && !dpfeed_tag(rec[0], q[0].x, 1) && !dpfeed_tag(rec[0], q[1].x, 0));
    CHECK(dpfeed_tag(rec[1], q[1].x, 1) && dpfeed_tag(rec[1], q[1].x, -1) && !dpfeed_tag(rec[1], q[1].x, 0));
    /* the points a home published (known), past a damaged record: the order of a point counts the points alone. They come without
     * their distance; the third, whose x is not that of its record, is recomputed */
    uint8_t bad[DPBIN_REC];
    memcpy(bad, rec[1], DPBIN_REC), bad[0] |= 7;
    CHECK((f = fopen(path, "wb")) != NULL);
    if (!f) return;
    fwrite(hdr, 1, sizeof hdr, f), fwrite(rec[0], 1, DPBIN_REC, f), fwrite(bad, 1, DPBIN_REC, f);
    fwrite(rec[1], 1, DPBIN_REC, f), fwrite(rec[2], 1, DPBIN_REC, f);
    fclose(f);
    const own_point x2 = q[2];
    q[2] = q[0];
    static const uint8_t zero[32];
    CHECK(dpfeed_open(&df, path));
    df.known = known_points, df.user = q;
    CHECK(dpfeed_read(ctx, &net, &df, p, 8) == 3 && df.bad == 1 && p[1].index == 2 && p[2].index == 3);
    CHECK(!memcmp(p[0].x, q[0].x, 32) && !memcmp(p[0].d, zero, 32) && !memcmp(p[1].x, q[1].x, 32) && !memcmp(p[1].d, zero, 32));
    CHECK(!memcmp(p[2].x, x2.x, 32) && !memcmp(p[2].d, x2.d, 32) && p[2].t == x2.t);
    dpfeed_close(&df);
    remove(path);
}

int main(void)
{
    ctx = secp256k1_context_create(SECP256K1_CONTEXT_NONE);
    test_keys();
    test_key_files();
    test_record();
    test_dpfeed();
    secp256k1_context_destroy(ctx);
    printf(g_fails ? "t_record: %d FAILED\n" : "t_record: OK\n", g_fails);
    return g_fails != 0;
}
