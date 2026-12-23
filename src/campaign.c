/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* campaign.c - configuration persistence, seeds. */
#include "campaign.h"
#include <pzcore/address.h>
#include <pzcore/hash.h>
#include <pzcore/seal.h>
#include <pzcore/seed.h>
#include "platform.h"
#include <errno.h>

/* ---- modes, ranges and block sizes ---- */

const char *mode_name(search_mode m) { return m == MODE_KANGAROO ? "kangaroo" : m == MODE_BSGS ? "bsgs" : "linear"; }

bool mode_from_name(const char *name, search_mode *m)
{
    for (search_mode k = MODE_LINEAR; k <= MODE_BSGS; k++)
        if (!strcmp(name, mode_name(k))) return *m = k, true;
    return false;
}

bool puzzle_range(int n, pz_u256 *start, pz_u256 *end)
{
    if (n < 1 || n > 256) return false;
    *start = pz_u256_pow2((unsigned)n - 1);
    pz_u256 top = pz_u256_pow2((unsigned)n);
    pz_u256 one = pz_u256_from_u64(1);
    if (n == 256) pz_u256_sub(end, &pz_secp256k1_n, &one);     /* keys stop at the group order n - 1 < 2^256 - 1 */
    else pz_u256_sub(end, &top, &one);
    return true;
}

/* a / d (d not 0), shift and subtract */
static pz_u256 div_u256(const pz_u256 *a, const pz_u256 *d)
{
    pz_u256 q = pz_u256_zero(), r = pz_u256_zero();
    for (int i = 255; i >= 0; i--) {
        const bool top = pz_u256_bit(&r, 255);
        r = pz_u256_shl(&r, 1);
        r.w[0] |= pz_u256_bit(a, (unsigned)i);
        if (top || pz_u256_cmp(&r, d) >= 0) pz_u256_sub(&r, &r, d), q.w[i / 64] |= 1ULL << (i % 64);   /* top: 2^256 + r is above d */
    }
    return q;
}

bool cfg_set_step(campaign_cfg *c, const pz_u256 *start, const pz_u256 *end, const pz_u256 *step, const char **why)
{
    if (pz_u256_is_zero(step) || pz_u256_cmp(step, &pz_secp256k1_n) >= 0) return *why = "--step must be at least 1 and below the group order", false;
    pz_u256 span;
    pz_u256_sub(&span, end, start);
    const pz_u256 count = div_u256(&span, step);                /* the keys after the first */
    c->has_step = true;
    c->step = *step;
    pz_u256_submod_n(&c->step_base, start, step);
    c->range_start = pz_u256_from_u64(1);
    pz_u256_add_u64(&c->range_end, &count, 1);
    return true;
}

void cfg_key_of(const campaign_cfg *c, const pz_u256 *i, pz_u256 *key)
{
    if (!c->has_step) return (void)(*key = *i);
    pz_u256 t = *i;
    if (pz_u256_cmp(&t, &pz_secp256k1_n) >= 0) pz_u256_sub(&t, &t, &pz_secp256k1_n);
    pz_u256_mulmod_n(&t, &t, &c->step);
    pz_u256_addmod_n(key, &t, &c->step_base);
}

bool cfg_index_of(const campaign_cfg *c, const pz_u256 *key, pz_u256 *i)
{
    if (pz_u256_cmp(key, &pz_secp256k1_n) >= 0) return false;
    if (c->has_step) {
        pz_u256 inv;
        pz_u256_submod_n(i, key, &c->step_base);
        pz_u256_invmod_n(&inv, &c->step);
        pz_u256_mulmod_n(i, i, &inv);
    } else *i = *key;
    return pz_u256_cmp(i, &c->range_start) >= 0 && pz_u256_cmp(i, &c->range_end) <= 0;
}

bool cfg_search_pubkey(const campaign_cfg *c, pz_ge *q)
{
    if (!c->has_step) return *q = c->pubkey, true;
    pz_ge o, t = c->pubkey;
    pz_u256 inv;
    if (!pz_u256_is_zero(&c->step_base) && (!pz_ec_mul_g(&o, &c->step_base) || !pz_ge_sub(&t, &c->pubkey, &o))) return false;
    pz_u256_invmod_n(&inv, &c->step);
    return pz_ec_mul(q, &t, &inv);
}

char *cfg_range_text(const campaign_cfg *c, char *out, size_t cap)
{
    char a[PZ_U256_HEX_BUF], b[PZ_U256_HEX_BUF], st[PZ_U256_HEX_BUF];
    pz_u256 first, last;
    cfg_key_of(c, &c->range_start, &first), cfg_key_of(c, &c->range_end, &last);
    if (c->has_step) snprintf(out, cap, "0x%s - 0x%s, step 0x%s", pz_u256_to_hex(&first, a), pz_u256_to_hex(&last, b), pz_u256_to_hex(&c->step, st));
    else snprintf(out, cap, "0x%s - 0x%s", pz_u256_to_hex(&first, a), pz_u256_to_hex(&last, b));
    return out;
}

pz_u256 cfg_range_size(const campaign_cfg *c)
{
    pz_u256 d, one = pz_u256_from_u64(1);
    pz_u256_sub(&d, &c->range_end, &c->range_start);
    pz_u256_add(&d, &d, &one);
    return d;
}

unsigned cfg_default_chunk_bits(const pz_u256 *range_size)
{
    pz_u256 m1, one = pz_u256_from_u64(1);
    pz_u256_sub(&m1, range_size, &one);
    unsigned rb = pz_u256_bits(&m1);        /* range ~ 2^rb */
    int b = (int)rb - 12;                /* at least ~4096 chunks when the range allows it */
    if (b < 12) b = 12;
    if (b > 36) b = 36;
    return (unsigned)b;
}

unsigned cfg_clamp_chunk_bits(const pz_u256 *range_size, unsigned cb)
{
    const pz_u256 chunk = pz_u256_pow2(cb);
    if (pz_u256_cmp(&chunk, range_size) <= 0) return cb;
    const unsigned b = pz_u256_bits(range_size) - 1;          /* the largest block that fits, at least 2 keys */
    return b < 1 ? 1 : b;
}

/* The default block size (bits) of a linear search over range_size keys split in `shares` parts (1 without --part). A launch of a GPU
 * cannot cross a block, and its controller aims at launches of about a third of a second (up to 2^33 keys on the fastest cards): with
 * blocks of 2^24 keys a GPU loses about a fifth of its speed in launches too short to amortize their fixed cost. So the blocks are as
 * large as the range allows while each share keeps at least 16 of them, and never above 2^36.
 * It depends on the range and the number of shares only, never on the machine: the computers of a --part split must agree on it. */
unsigned cfg_linear_chunk_bits(const pz_u256 *range_size, unsigned shares)
{
    pz_u256 m1, one = pz_u256_from_u64(1);
    pz_u256_sub(&m1, range_size, &one);
    int b = (int)pz_u256_bits(&m1) - 4;      /* 16 blocks */
    for (unsigned s = 1; s < shares; s <<= 1) b--;   /* ... for each share: ceil(log2(shares)) more bits of blocks */
    if (b < 12) b = 12;
    if (b > 36) b = 36;
    return (unsigned)b;
}

/* ---- seeds ---- */

void seed_generate(u8 seed[32])
{
    char err[160];
    if (!pz_seed_generate(seed, err, sizeof err)) pz_die("cannot generate a seed: %s", err);
}

void seed_from_text(const char *text, u8 seed[32])
{
    u8 buf[512];
    size_t n = strlen(text);
    if (n == 64 && pz_hex_decode(text, seed, 32) == 32) return;
    if (n > sizeof buf - 8) n = sizeof buf - 8;
    memcpy(buf, "PZSEED1:", 8);
    memcpy(buf + 8, text, n);
    pz_sha256(buf, n + 8, seed);
    pz_secure_zero(buf, sizeof buf);
}

void seed_to_id(const u8 seed[32], char id[17])
{
    u8 h[32], buf[40];
    memcpy(buf, "PZID", 4);
    memcpy(buf + 4, seed, 32);
    pz_sha256(buf, 36, h);
    pz_hex_encode(h, 8, id);
    pz_secure_zero(buf, sizeof buf);               /* the seed leads to the key of a campaign that encrypts it: no copy stays */
}

void cfg_split_id(const campaign_cfg *c, char id[9])
{
    part_spec ps;
    char err[200];
    u8 b[8 + 32 + 20 + 4 * 32 + 3], h[32];
    const unsigned total = part_parse(c->part, &ps, err, sizeof err) ? ps.total : 0;
    memcpy(b, "PZSPLIT1", 8);
    memcpy(b + 8, c->seed, 32);
    memcpy(b + 40, c->target_h160, 20);
    pz_u256_to_be(&c->range_start, b + 60);
    pz_u256_to_be(&c->range_end, b + 92);
    pz_u256_to_be(&c->step, b + 124);                  /* zero without --step */
    pz_u256_to_be(&c->step_base, b + 156);
    b[188] = (u8)c->chunk_bits;
    b[189] = (u8)(total >> 8), b[190] = (u8)total;
    pz_sha256(b, sizeof b, h);
    pz_hex_encode(h, 4, id);
    pz_secure_zero(b, sizeof b);                   /* it held the seed */
}

/* ---- the shares of --part ---- */

bool part_parse(const char *text, part_spec *out, char *err, size_t errn)
{
    memset(out, 0, sizeof *out);
    if (!text || !text[0]) return true;
    const char *slash = strchr(text, '/');
    if (!slash || slash == text || !slash[1]) { snprintf(err, errn, "expected SHARES/TOTAL, for example 0/2 or 0-6/9"); return false; }
    unsigned total = 0;
    for (const char *p = slash + 1; *p; p++) {
        if (*p < '0' || *p > '9' || total > PART_MAX_TOTAL) { snprintf(err, errn, "the total of shares must be a number between 1 and %d", PART_MAX_TOTAL); return false; }
        total = total * 10 + (unsigned)(*p - '0');
    }
    if (total < 1 || total > PART_MAX_TOTAL) { snprintf(err, errn, "the total of shares must be a number between 1 and %d", PART_MAX_TOTAL); return false; }
    bool taken[PART_MAX_TOTAL];
    memset(taken, 0, sizeof taken);
    const char *p = text;
    while (p < slash) {
        unsigned v[2] = {0, 0};
        int nv = 1;
        const char *q = p;
        bool digits = false;
        for (; q < slash && *q != ','; q++) {
            if (*q == '-' && nv == 1 && digits) { nv = 2; digits = false; continue; }
            if (*q < '0' || *q > '9' || v[nv - 1] > PART_MAX_TOTAL) { snprintf(err, errn, "invalid shares: '%.*s'", (int)(slash - text), text); return false; }
            v[nv - 1] = v[nv - 1] * 10 + (unsigned)(*q - '0');
            digits = true;
        }
        if (!digits) { snprintf(err, errn, "invalid shares: '%.*s'", (int)(slash - text), text); return false; }
        const unsigned a = v[0], b = nv == 2 ? v[1] : v[0];
        if (a > b) { snprintf(err, errn, "share range is reversed: %u-%u", a, b); return false; }
        if (b >= total) { snprintf(err, errn, "share %u does not exist: with %u shares they go from 0 to %u", b, total, total - 1); return false; }
        for (unsigned i = a; i <= b; i++) {
            if (taken[i]) { snprintf(err, errn, "share %u is listed twice", i); return false; }
            taken[i] = true;
        }
        if (q < slash && q + 1 == slash) { snprintf(err, errn, "trailing comma at the end of the list of shares"); return false; }
        p = q < slash ? q + 1 : q;
    }
    unsigned n = 0;
    for (unsigned i = 0; i < total; i++) if (taken[i]) out->res[n++] = (unsigned short)i;
    if (n == total) return true;                       /* all of them: the whole order, no split */
    out->total = total;
    out->count = n;
    return true;
}

void part_format(const part_spec *p, char *out, size_t n)
{
    if (n == 0) return;
    out[0] = 0;
    if (!p->total) return;
    size_t o = 0;
    for (unsigned i = 0; i < p->count && o + 16 < n;) {
        unsigned j = i;
        while (j + 1 < p->count && p->res[j + 1] == p->res[j] + 1) j++;
        if (j > i) o += (size_t)snprintf(out + o, n - o, "%s%u-%u", o ? "," : "", p->res[i], p->res[j]);
        else o += (size_t)snprintf(out + o, n - o, "%s%u", o ? "," : "", p->res[i]);
        i = j + 1;
    }
    snprintf(out + o, n - o, "/%u", p->total);
}

bool part_split(const u64 *speed, unsigned n, unsigned total, unsigned *counts)
{
    if (n == 0 || n > total || total > PART_MAX_TOTAL) return false;
    u128 sum = 0;
    for (unsigned i = 0; i < n; i++) {
        if (speed[i] == 0) return false;
        sum += speed[i];
    }
    u128 rem[PART_MAX_TOTAL];
    unsigned given = 0;
    for (unsigned i = 0; i < n; i++) {
        const u128 num = (u128)speed[i] * total;
        counts[i] = (unsigned)(num / sum);
        rem[i] = num % sum;
        given += counts[i];
    }
    for (unsigned left = total - given; left > 0; left--) {     /* the leftover shares go to the largest remainders, first computer on ties */
        unsigned best = 0;
        for (unsigned i = 1; i < n; i++) if (rem[i] > rem[best]) best = i;
        counts[best]++;
        rem[best] = 0;
    }
    for (unsigned i = 0; i < n; i++) {                       /* nobody is left without a share: the largest computer gives one up */
        while (counts[i] == 0) {
            unsigned big = 0;
            for (unsigned j = 1; j < n; j++) if (counts[j] > counts[big]) big = j;
            counts[big]--;
            counts[i]++;
        }
    }
    return true;
}

/* ---- campaign.conf ---- */

/* A device name of Windows, with or without an extension ("con", "NUL.txt", "com1", "lpt9"): no file or folder can have it there. */
static bool windows_device_name(const char *n)
{
    static const char *const dev[] = {"con", "prn", "aux", "nul"};
    char head[8];
    size_t l = strcspn(n, ".");
    if (l == 0 || l >= sizeof head) return false;
    for (size_t i = 0; i < l; i++) head[i] = (char)((n[i] >= 'A' && n[i] <= 'Z') ? n[i] + 32 : n[i]);
    head[l] = 0;
    for (size_t i = 0; i < sizeof dev / sizeof *dev; i++)
        if (!strcmp(head, dev[i])) return true;
    return l == 4 && (!strncmp(head, "com", 3) || !strncmp(head, "lpt", 3)) && head[3] >= '0' && head[3] <= '9';
}

bool cfg_valid_name(const char *n)
{
    size_t l = strlen(n);
    if (l == 0 || l > 80 || n[0] == '.' || n[l - 1] == '.' || windows_device_name(n)) return false;
    for (size_t i = 0; i < l; i++) {
        char c = n[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.')) return false;
    }
    return true;
}

/* The check line of campaign.conf: 16 hex digits of the SHA-256 of the text before it. */
static void conf_check(const char *text, size_t len, char out[17])
{
    u8 h[32];
    pz_sha256((const u8 *)text, len, h);
    pz_hex_encode(h, 8, out);
}

/* The start of the check line of text, NULL when it has none (a file of 1.23.4 or earlier). */
static const char *conf_check_line(const char *text)
{
    const char *v = pz_kv_find(text, "check", '=', 0);
    return v ? v - 6 : NULL;
}

/* text (len bytes, in a buffer of cap) with its check line at the end; the new length, or -1 when it does not fit. */
static int conf_seal(char *text, size_t len, size_t cap)
{
    char ck[17];
    conf_check(text, len, ck);
    const int n = snprintf(text + len, cap - len, "check=%s\n", ck);
    return n < 0 || (size_t)n >= cap - len ? -1 : (int)len + n;
}

int cfg_save(const campaign_cfg *c, const char *path)
{
    char buf[4096], start_hex[80], end_hex[80], hash160_hex[130], seed_hex[65], pubkey_hex[80], encrypt_pubkey_hex[67] = "";
    pz_u256_to_hex(&c->range_start, start_hex);
    pz_u256_to_hex(&c->range_end, end_hex);
    pz_hex_encode(c->target_h160, 20, hash160_hex);
    if (c->net) seed_hex[0] = 0;           /* the start key of a shared walk stays in memory: pzpeer gives it at every start */
    else pz_hex_encode(c->seed, 32, seed_hex);
    pubkey_hex[0] = 0;
    if (c->has_pubkey) pz_hex_encode(c->pubkey33, 33, pubkey_hex);
    if (c->has_encrypt) pz_hex_encode(c->encrypt_pubkey33, 33, encrypt_pubkey_hex);
    char net_lines[160] = "", step_lines[180] = "";
    if (c->has_step) {                     /* the first key and the step: the range above is of the index */
        char a[PZ_U256_HEX_BUF], b[PZ_U256_HEX_BUF];
        pz_u256 first;
        cfg_key_of(c, &c->range_start, &first);
        snprintf(step_lines, sizeof step_lines, "step_start=%s\nstep=%s\n", pz_u256_to_hex(&first, a), pz_u256_to_hex(&c->step, b));
    }
    if (c->net) {
        char js[65];
        pz_hex_encode(c->net_jumpseed, 32, js);
        snprintf(net_lines, sizeof net_lines, "jumpseed=%s\nstart_key_id=%s\n", js, c->net_keyid);
    }
    /* the lines below part= are there only when they are used: the file of a campaign without them is as before */
    const char *req = c->net ? PZ_REQUIRES_NET : c->has_step ? PZ_REQUIRES_STEP : NULL;
    const char *herd = c->test_herd == 't' ? "test_herd=tame\n" : c->test_herd == 'w' ? "test_herd=wild\n" : "";
    int n = snprintf(buf, sizeof buf,
        "# pzsolve campaign (do not edit by hand)\n"
        "format=%u\n"
        "created_with=%s\n"
        "created_at=%.0f\n"
        "name=%s\n"
        "puzzle=%d\n"
        "range_start=%s\n"
        "range_end=%s\n"
        "address=%s\n"
        "hash160=%s\n"
        "pubkey=%s\n"
        "mode=%s\n"
        "seed=%s\n"
        "chunk_bits=%u\n"
        "dp_bits=%u\n"
        "bsgs_entries=%llu\n"
        "part=%s\n"
        "%s%s%s%s%s%s%s%s%s",
        c->format_version, c->created_with, c->created_at, c->name, c->puzzle, start_hex, end_hex,
        c->address, hash160_hex, pubkey_hex, mode_name(c->mode), seed_hex, c->chunk_bits, c->dp_bits, (unsigned long long)c->bsgs_t, c->part,
        c->has_encrypt ? "encrypt_pubkey=" : "", encrypt_pubkey_hex, c->has_encrypt ? "\n" : "", net_lines, step_lines, herd,
        req ? "requires=" : "", req ? req : "", req ? "\n" : "");
    if (n < 0 || (size_t)n >= sizeof buf || (n = conf_seal(buf, (size_t)n, sizeof buf)) < 0) { errno = ENOSPC; return -1; }
    return pz_write_file_atomic(path, buf, (size_t)n, 0600);   /* the seed: like every file of a campaign, for this user alone */
}

int cfg_add_encrypt_pubkey(const campaign_cfg *c, const char *path)
{
    char *text = pz_read_own_file(path, NULL);
    if (!text) return -1;
    char hx[67];
    pz_hex_encode(c->encrypt_pubkey33, 33, hx);
    const char *ck = conf_check_line(text);                  /* the line goes before the check, which is made again over all */
    if (ck) {
        const char *end = strchr(ck, '\n');
        memmove((char *)ck, end ? end + 1 : ck + strlen(ck), strlen(end ? end + 1 : ck + strlen(ck)) + 1);
    }
    const size_t l = strlen(text), cap = l + 140;
    char *out = pz_xmalloc(cap);
    int n = snprintf(out, cap, "%s%sencrypt_pubkey=%s\n", text, l && text[l - 1] != '\n' ? "\n" : "", hx);
    if (n > 0) n = conf_seal(out, (size_t)n, cap);         /* a file of an earlier version gets its check line too */
    const int rc = n < 0 ? -1 : pz_write_file_atomic(path, out, (size_t)n, 0600);
    free(out);
    free(text);
    return rc;
}

/* "X.Y.Z" as three numbers; false when the text does not start with three numbers separated by dots */
static bool version_parse(const char *s, unsigned long v[3])
{
    for (int i = 0; i < 3; i++) {
        if (*s < '0' || *s > '9') return false;
        v[i] = 0;                               /* no strtoul: on glibc >= 2.38 it would pull in __isoc23_strtoul (common.h) */
        while (*s >= '0' && *s <= '9' && v[i] < 100000000UL) v[i] = v[i] * 10 + (unsigned long)(*s++ - '0');
        if (i < 2) { if (*s != '.') return false; s++; }
    }
    return true;
}

int cfg_version_cmp(const char *a, const char *b)
{
    unsigned long va[3] = {0, 0, 0}, vb[3] = {0, 0, 0};
    (void)version_parse(a, va);
    (void)version_parse(b, vb);
    for (int i = 0; i < 3; i++) if (va[i] != vb[i]) return va[i] < vb[i] ? -1 : 1;
    return 0;
}

static const char *cfg_val(char *text, const char *key, char *out, size_t outlen)
{
    const char *v = pz_kv_find(text, key, '=', 0);
    if (!v) return NULL;
    size_t len = strcspn(v, "\n");
    if (len >= outlen) len = outlen - 1;
    memcpy(out, v, len);
    out[len] = 0;
    return out;
}

int cfg_load(campaign_cfg *c, const char *path, char *err, size_t errlen)
{
    char *text = pz_read_own_file(path, NULL);
    if (!text) { snprintf(err, errlen, "cannot read %s: %s", path, strerror(errno)); return -1; }
    char v[PART_TEXT], v2[256];
    memset(c, 0, sizeof *c);
#define BAD(...) do { snprintf(err, errlen, __VA_ARGS__); free(text); return -1; } while (0)
#define GET(k) if (!cfg_val(text, k, v, sizeof v)) BAD("missing key '%s' in %s", k, path);
    GET("format") c->format_version = (u32)pz_strtou64(v);
    if (c->format_version != PZ_FORMAT_VERSION) BAD("campaign format %u not supported by this version (expected %u)", c->format_version, PZ_FORMAT_VERSION);
    /* the version the campaign needs: an older one must not resume it, because it would ignore what it does not know (step: every key of the
     * range would be searched) */
    if (cfg_val(text, "requires", v, sizeof v) && v[0]) {
        unsigned long dummy[3];
        if (!version_parse(v, dummy)) BAD("invalid requires '%.20s' in %s (expected a version X.Y.Z)", v, path);
        if (cfg_version_cmp(PZ_VERSION, v) < 0)
            BAD("this campaign needs pzsolve %.20s or later: it was made with a feature this version does not have (this is pzsolve %s)", v, PZ_VERSION);
    }
    GET("created_with") pz_strlcpy(c->created_with, v, sizeof c->created_with);
    GET("created_at") c->created_at = atof(v);
    GET("name") pz_strlcpy(c->name, v, sizeof c->name);
    GET("puzzle") c->puzzle = pz_atoi(v);
    GET("range_start") if (!pz_u256_from_hex(&c->range_start, v)) BAD("invalid range_start");
    GET("range_end") if (!pz_u256_from_hex(&c->range_end, v)) BAD("invalid range_end");
    GET("address") pz_strlcpy(c->address, v, sizeof c->address);
    GET("hash160") if (pz_hex_decode(v, c->target_h160, 20) != 20) BAD("invalid hash160");
    if (!c->address[0]) pz_hash160_to_address(c->target_h160, c->address, sizeof c->address);   /* a campaign that had only the hash160 */
    GET("pubkey")
    if (v[0]) {
        if (pz_hex_decode(v, c->pubkey33, 33) != 33 || !pz_ge_from_pubkey(&c->pubkey, c->pubkey33, 33)) BAD("invalid pubkey");
        c->has_pubkey = true;
    }
    GET("mode")           /* not guessed: a search of another kind than the campaign's would run on its state */
    if (!mode_from_name(v, &c->mode)) BAD("unknown mode '%.20s' in %s (a campaign of another version?)", v, path);
    if (cfg_val(text, "jumpseed", v, sizeof v) && v[0]) {                            /* a shared walk: no seed on disk (cfg_save) */
        c->net = true;
        if (pz_hex_decode(v, c->net_jumpseed, 32) != 32) BAD("invalid jumpseed");
        GET("start_key_id") pz_strlcpy(c->net_keyid, v, sizeof c->net_keyid);
    } else {
        GET("seed") if (pz_hex_decode(v, c->seed, 32) != 32) BAD("invalid seed");
    }
    GET("chunk_bits") c->chunk_bits = (unsigned)pz_strtou64(v);
    GET("dp_bits") c->dp_bits = (unsigned)pz_strtou64(v);
    if (c->chunk_bits > 256 || c->dp_bits > 64) BAD("invalid chunk_bits or dp_bits in %s", path);   /* a damaged file: each mode checks its own bounds later */
    GET("bsgs_entries") c->bsgs_t = pz_strtou64(v);
    GET("part")
    if (v[0]) {
        part_spec ps;
        if (!part_parse(v, &ps, v2, sizeof v2)) BAD("invalid part in %s: %s", path, v2);
        part_format(&ps, c->part, sizeof c->part);
    }
    if (cfg_val(text, "encrypt_pubkey", v, sizeof v) && v[0]) {                      /* only in a campaign that encrypts the key */
        if (pz_hex_decode(v, c->encrypt_pubkey33, 33) != 33 || !pz_ge_from_pubkey(&c->encrypt_pubkey, c->encrypt_pubkey33, 33))
            BAD("invalid encrypt_pubkey in %s (the key would not be encrypted: the campaign is not started)", path);
        c->has_encrypt = true;
    }
    if (cfg_val(text, "step", v, sizeof v) && v[0]) {                                /* a campaign with a step (1.24.0) */
        pz_u256 first;
        if (!cfg_val(text, "step_start", v2, sizeof v2) || !pz_u256_from_hex(&first, v2) || !pz_u256_from_hex(&c->step, v) ||
            pz_u256_is_zero(&c->step) || pz_u256_cmp(&c->step, &pz_secp256k1_n) >= 0 || pz_u256_cmp(&first, &pz_secp256k1_n) >= 0)
            BAD("invalid step or step_start in %s", path);
        c->has_step = true;
        pz_u256_submod_n(&c->step_base, &first, &c->step);
    }
    if (cfg_val(text, "test_herd", v, sizeof v) && v[0]) {                           /* a test campaign of one herd (PZ_TEST_HERD) */
        if (strcmp(v, "tame") && strcmp(v, "wild")) BAD("invalid test_herd '%.20s' in %s", v, path);
        c->test_herd = v[0];
    }
    /* what the fields say of one another: a file changed by hand or by the disk would search another target, or another range, than the one
     * it shows; the name goes into commands that are printed to be run, and to the program of --on-found */
    u8 h[20];
    if (!cfg_valid_name(c->name)) BAD("invalid name in %s", path);
    if (!pz_address_to_hash160(c->address, h) || memcmp(h, c->target_h160, 20) != 0) BAD("the address and the hash160 of %s do not match", path);
    if (c->has_pubkey && (pz_hash160(c->pubkey33, 33, h), memcmp(h, c->target_h160, 20) != 0)) BAD("the pubkey and the hash160 of %s do not match", path);
    if (pz_u256_cmp(&c->range_start, &c->range_end) > 0 || pz_u256_cmp(&c->range_end, &pz_secp256k1_n) >= 0) BAD("invalid range in %s", path);
    /* the check line (1.24.0): any change to the text above it, such as a bit of encrypt_pubkey, which would encrypt the key to a key nobody
     * holds; lines after it were added by an earlier version (cfg_add_encrypt_pubkey, which wrote none) */
    const char *ck = conf_check_line(text);
    if (ck) {
        char want[17];
        conf_check(text, (size_t)(ck - text), want);
        if (strncmp(ck + 6, want, 16) != 0 || (ck[22] != '\n' && ck[22] != 0))
            BAD("%s is damaged: it does not match its check line (a change by hand, or by the disk); the campaign is not started, and a copy of "
                "the folder made before the damage resumes it", path);
    }
#undef GET
#undef BAD
    free(text);
    return 0;
}
