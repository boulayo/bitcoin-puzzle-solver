/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* SPDX-FileCopyrightText: 2026 Leonardo Boulay */
/* cmd_encrypt.c - `encrypt-keygen` (the public key to encrypt to) and `decrypt-key` (the key of a campaign that encrypted it). See encrypt.h. */
#include "encrypt.h"
#include "cmd_encrypt.h"
#include "platform.h"
#include <pzcore/address.h>
#include <pzcore/hash.h>
#include <getopt.h>
#include <errno.h>
#include <ctype.h>
#include <unistd.h>

enum { EC_EXIT_NOT_OPENED = 1, EC_EXIT_ERROR = 2 };      /* 0: the key was recovered and checked; 1: the secret does not open it; 2: the input or the arguments */

int encrypt_keygen_main(int argc, char **argv)
{
    static const struct option lo[] = {{"random", 0, 0, 'R'}, {"help", 0, 0, 'h'}, {0, 0, 0, 0}};
    bool random = false;
    optind = 1;
    opterr = 0;
    int c;
    while ((c = getopt_long(argc, argv, ":h", lo, NULL)) != -1) {
        if (c == 'R') random = true;
        else if (c == 'h') { pz_help("encrypt-keygen", stdout); return 0; }
        else pz_usage_error("encrypt-keygen", "unrecognized option '%s'", optind > 0 && optind <= argc ? argv[optind - 1] : "?");
    }
    if (optind < argc) pz_usage_error("encrypt-keygen", "unexpected argument '%s'", argv[optind]);
    pz_ge q;
    u8 q33[33];
    char hx[67], id[9];
    if (random) {
        u8 b[32];
        pz_u256 d;
        if (!pz_os_random(b, sizeof b)) pz_die("the system gives no random numbers");
        pz_seal_scalar_from_bytes(&d, b);
        pz_secure_zero(b, sizeof b);
        if (!pz_ec_mul_g(&q, &d)) pz_die("internal error: the random key is not usable");
        pz_ge_to_pub33(q33, &q);
        pz_hex_encode(q33, 33, hx);
        enc_key_id(&q, id);
        u8 kb[32];
        char sk[65];
        pz_u256_to_be(&d, kb);
        pz_hex_encode(kb, 32, sk);                                                         /* always 64 digits */
        printf("private key:  %s\npublic key:   %s\nkey id:       %s\n\n", sk, hx, id);
        pz_printf_wrap(stdout, 2, "Keep the private key secret, away from this screen and from the rented computer: it opens every key encrypted to "
                       "this public key, and without it they are lost. 'pzsolve decrypt-key --raw-key' asks for it.\n"
                       "Give the public key to 'pzsolve hunt --encrypt-pubkey'.\n");
        pz_secure_zero(sk, sizeof sk);
        pz_secure_zero(kb, sizeof kb);
        pz_secure_zero(&d, sizeof d);
        return 0;
    }
    enc_password_to_pubkey(false, &q, q33);
    pz_hex_encode(q33, 33, hx);
    enc_key_id(&q, id);
    printf("public key:   %s\nkey id:       %s\n\n", hx, id);
    pz_printf_wrap(stdout, 2, "Give the public key to 'pzsolve hunt --encrypt-pubkey'. 'pzsolve decrypt-key' asks for the same password. Nothing "
                   "was written to disk.\n\n"
                   "The password is all that protects the encrypted key: whoever has the public key can try passwords against it. Use 7 random "
                   "words or 20 random characters. A lost password is a lost key.\n");
    return 0;
}

/* ---- decrypt-key ---- */

#define IN_MAX (1 << 20)

static char *read_all_stdin(void)
{
    size_t cap = 4096, n = 0;
    char *b = pz_xmalloc(cap);
    for (;;) {
        const ssize_t k = read(0, b + n, cap - n - 1);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) break;
        n += (size_t)k;
        if (n + 1 >= cap) {
            if (cap >= IN_MAX) break;
            cap *= 2;
            b = pz_xrealloc(b, cap);
        }
    }
    b[n] = 0;
    return b;
}

static bool is_b58(char c) { return c && strchr("123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz", c) != NULL; }

/* The value of the first line "name: value" of the text (name at the start of the line, blanks allowed before it), up to a blank; false if there is none. */
static bool line_value(const char *text, const char *name, char *out, size_t cap)
{
    const size_t nl = strlen(name);
    for (const char *p = text; *p;) {
        const char *q = p;
        while (*q == ' ' || *q == '\t') q++;
        if (!strncmp(q, name, nl) && q[nl] == ':') {
            q += nl + 1;
            while (*q == ' ' || *q == '\t') q++;
            size_t n = 0;
            while (q[n] && !isspace((unsigned char)q[n])) n++;
            if (n && n < cap) { memcpy(out, q, n); out[n] = 0; return true; }
        }
        const char *e = strchr(p, '\n');
        if (!e) break;
        p = e + 1;
    }
    return false;
}

typedef struct { char text[PZ_SEAL_TEXT_BUF + 8]; int line; u8 payload[PZ_SEAL_PAYLOAD_LEN]; } token_t;

/* What the options and the arguments of `decrypt-key` give. */
typedef struct { bool raw; char address[80]; const char *file; } decrypt_opts;

/* The options; false when --help was shown (the command is done). */
static bool decrypt_parse_args(int argc, char **argv, decrypt_opts *o)
{
    static const struct option lo[] = {{"raw-key", 0, 0, 'r'}, {"address", 1, 0, 'a'}, {"help", 0, 0, 'h'}, {0, 0, 0, 0}};
    o->raw = false;
    o->address[0] = 0;
    optind = 1;
    opterr = 0;
    int c;
    while ((c = getopt_long(argc, argv, ":h", lo, NULL)) != -1) {
        switch (c) {
        case 'r': o->raw = true; break;
        case 'a':
            if (strlen(optarg) >= sizeof o->address) pz_die("--address: the value is too long");
            memcpy(o->address, optarg, strlen(optarg) + 1);
            break;
        case 'h': pz_help("decrypt-key", stdout); return false;
        case ':': pz_usage_error("decrypt-key", "the option '%s' needs a value", argv[optind - 1]);
        default: pz_usage_error("decrypt-key", "unrecognized option '%s'", optind > 0 && optind <= argc ? argv[optind - 1] : "?");
        }
    }
    if (argc - optind > 1) pz_usage_error("decrypt-key", "at most one file (or - for standard input)");
    o->file = optind < argc ? argv[optind] : NULL;
    if (!o->file && access("FOUND.txt", R_OK) == 0) o->file = "FOUND.txt";
    return true;
}

/* The text with the encrypted keys: the file, or the standard input (when there is no file or it is "-"). */
static char *decrypt_read_text(const char *file, bool from_stdin)
{
    if (from_stdin) {
        if (pz_stdin_is_terminal())
            pz_printf_wrap(stderr, 2, "Paste the line 'PZENC1:...' (and the line 'address:' of FOUND.txt, to have the key checked against it), then "
                           "end the input with Ctrl-D (on Windows: Ctrl-Z, then Enter):\n");
        return read_all_stdin();
    }
    size_t len = 0;
    char *text = pz_read_file(file, &len);
    if (!text) pz_die("cannot read %s: %s", file, strerror(errno));
    if (len > IN_MAX) pz_die("%s is too large for a file of encrypted keys", file);
    return text;
}

/* The first token of the text (the one that starts with PZENC1:), decoded, with the key id it was encrypted to shown; false, with the
 * reason on stderr, when there is none or it cannot be opened. A FOUND.txt holds one: a second one is only mentioned. */
static bool decrypt_find_token(const char *text, const char *where, token_t *t)
{
    const char *p = strstr(text, PZ_SEAL_TEXT_PREFIX);
    if (!p) {
        pz_printf_wrap(stderr, 2, "no encrypted key (a line that starts with PZENC1:) in %s\n", where);
        return false;
    }
    t->line = 1;
    for (const char *q = text; q < p; q++) t->line += *q == '\n';
    size_t n = PZ_SEAL_TEXT_PREFIX_LEN;
    while (is_b58(p[n])) n++;
    if (strstr(p + n, PZ_SEAL_TEXT_PREFIX))
        pz_printf_wrap(stderr, 2, "more than one encrypted key: only the first one (line %d) is opened; run the command once for each\n", t->line);
    snprintf(t->text, sizeof t->text, "%.*s", (int)(n < sizeof t->text - 1 ? n : sizeof t->text - 1), p);
    if (n >= sizeof t->text - 1 || pz_seal_decode(t->payload, t->text) != PZ_SEAL_OK) {
        pz_printf_wrap(stderr, 2, "line %d: the encrypted key is damaged or incomplete (its check characters do not match): copy it again\n", t->line);
        return false;
    }
    u8 kid[4];
    char idh[9];
    const pz_seal_status st = pz_seal_peek(t->payload, kid);
    if (st == PZ_SEAL_E_VERSION) {
        pz_printf_wrap(stderr, 2, "line %d: version %d of the format (this program reads version %d): use a newer pzsolve\n", t->line, t->payload[0],
                       PZ_SEAL_VERSION);
        return false;
    }
    if (st != PZ_SEAL_OK) {
        fprintf(stderr, "line %d: the encrypted key is damaged (the point inside it is not valid)\n", t->line);
        return false;
    }
    pz_hex_encode(kid, 4, idh);
    printf("line %d: encrypted to the public key with id %s\n", t->line, idh);
    return true;
}

/* The address to check the key against and the puzzle (only shown), as far as the options or the text give them. */
typedef struct { bool have_addr; char address[96]; u8 h160[20]; int puzzle; } decrypt_target;

static void decrypt_find_target(const char *text, const decrypt_opts *o, decrypt_target *tg)
{
    char pzs[16] = "";
    tg->address[0] = 0;
    if (o->address[0]) memcpy(tg->address, o->address, strlen(o->address) + 1);
    else line_value(text, "address", tg->address, sizeof tg->address);
    tg->puzzle = 0;
    if (line_value(text, "puzzle", pzs, sizeof pzs)) tg->puzzle = pz_atoi(pzs);
    tg->have_addr = tg->address[0] != 0;
}

/* Asks for the secret (the private key with --raw-key, else the password) and makes the private key `d` of it; false, with the reason
 * on stderr, when there is none or it is not usable. */
static bool decrypt_ask_secret(bool raw, bool from_stdin, pz_u256 *d)
{
    char sec[ENC_PASSWORD_MAX + 1];
    memset(sec, 0, sizeof sec);
    pz_mem_lock(sec, sizeof sec);
    memset(d, 0, sizeof *d);
    const int n = pz_read_secret(raw ? "Private key (64 hexadecimal digits): " : "Password: ", sec, sizeof sec, from_stdin);
    const char *fail = NULL;
    if (n == -2) fail = "the line is too long";
    else if (n < 0) fail = from_stdin && !pz_stdin_is_terminal() ? "the secret cannot be read: standard input gave the text and there is no terminal. Give the file as an "
                                                                  "argument and the secret as the first line of standard input"
                                                                : "no secret was read";
    else if (raw) {
        if (!pz_u256_from_hex(d, sec) || pz_u256_is_zero(d) || pz_u256_cmp(d, &pz_secp256k1_n) >= 0) fail = "that is not a private key (up to 64 hexadecimal digits, a number from 1 to the order of the curve minus 1)";
    } else if (n == 0) fail = "an empty password cannot be right";
    else {
        fputs("Deriving the key from the password (about a second)...\n", stderr);
        if (!enc_key_from_password(d, sec, (size_t)n)) fail = "not enough memory for the key derivation (256 MiB)";
    }
    pz_secure_zero(sec, sizeof sec);
    pz_mem_unlock(sec, sizeof sec);
    if (fail) {
        pz_printf_wrap(stderr, 2, "%s\n", fail);
        pz_secure_zero(d, sizeof *d);
        return false;
    }
    return true;
}

/* Shows the key that the token gave (its line of the text, the key in hex, the WIF, the addresses) and checks it against the address of the
 * target; false when it is not the target's. */
static bool decrypt_report_key(int line, const u8 key[32], const pz_u256 *k, const pz_ge *kp, const decrypt_target *tg)
{
    char key_hex[PZ_U256_HEX_BUF], wif[PZ_WIF_BUF], addr_p2pkh[PZ_P2PKH_ADDRESS_BUF], addr_p2wpkh[96];
    u8 pub[33], hk[20];
    pz_ge_to_pub33(pub, kp);
    pz_hash160(pub, 33, hk);
    pz_u256_to_hex(k, key_hex);
    pz_privkey_to_wif(key, true, wif, sizeof wif);
    pz_hash160_to_address(hk, addr_p2pkh, sizeof addr_p2pkh);
    if (pz_hash160_to_segwit_address("bc", hk, addr_p2wpkh, sizeof addr_p2wpkh) < 0) addr_p2wpkh[0] = 0;
    printf("\nKey recovered (line %d)\n  key (hex):         0x%s\n  WIF compressed:    %s\n  address (P2PKH):   %s\n  address (P2WPKH):  %s\n", line, key_hex, wif, addr_p2pkh, addr_p2wpkh);
    if (tg->puzzle) printf("  puzzle:            #%d\n", tg->puzzle);
    bool ok = true;
    if (!tg->have_addr) {
        printf("  check:             address not checked: no 'address:' line and no --address\n");
    } else if (memcmp(hk, tg->h160, 20) == 0) {
        printf("  check:             OK, it is the key of the address\n                     %s\n", tg->address);
    } else {
        printf("  check:             MISMATCH, the key is not the key of the address\n                     %s\n", tg->address);
        pz_printf_wrap(stderr, 2, "line %d: MISMATCH: the key is not the key of the address %s\n", line, tg->address);
        ok = false;
    }
    pz_secure_zero(key_hex, sizeof key_hex);
    pz_secure_zero(wif, sizeof wif);
    return ok;
}

/* Opens the token with the private key `d` and shows the key it holds; the exit status: 0 when the key was recovered and, if there is an
 * address, belongs to it. */
static int decrypt_open_token(const token_t *t, const pz_u256 *d, bool raw, const decrypt_target *tg)
{
    pz_ge q;
    char mine[9];
    if (!pz_ec_mul_g(&q, d)) { fprintf(stderr, "that is not a usable key\n"); return EC_EXIT_ERROR; }
    enc_key_id(&q, mine);
    u8 key[32];
    const pz_seal_status st = pz_seal_open(key, t->payload, d);       /* the key id is compared before anything is tried */
    if (st != PZ_SEAL_OK) {
        char theirs[9];
        pz_hex_encode(t->payload + 1, 4, theirs);
        if (st == PZ_SEAL_E_KEYID)                                    /* a wrong password is the usual mistake */
            pz_printf_wrap(stderr, 2, "line %d: encrypted to the public key with id %s, but this %s gives id %s: wrong %s\n", t->line, theirs,
                           raw ? "private key" : "password", mine, raw ? "key" : "password");
        else if (st == PZ_SEAL_E_TAG) pz_printf_wrap(stderr, 2, "line %d: the key id is right but the encrypted key was altered: it does not open\n", t->line);
        else fprintf(stderr, "line %d: the encrypted key cannot be opened (status %d)\n", t->line, (int)st);
        return EC_EXIT_NOT_OPENED;
    }
    pz_u256 k;
    pz_ge kp;
    pz_u256_from_be(&k, key);
    bool ok = pz_ec_mul_g(&kp, &k);
    if (!ok) fprintf(stderr, "line %d: the key that came out is not a valid private key (nothing is shown)\n", t->line);
    else ok = decrypt_report_key(t->line, key, &k, &kp, tg);
    pz_secure_zero(key, sizeof key);
    pz_secure_zero(&k, sizeof k);
    return ok ? 0 : EC_EXIT_NOT_OPENED;
}

int decrypt_key_main(int argc, char **argv)
{
    decrypt_opts o;
    if (!decrypt_parse_args(argc, argv, &o)) return 0;
    const bool from_stdin = !o.file || !strcmp(o.file, "-");
    char *text = decrypt_read_text(o.file, from_stdin);
    token_t tok;
    const bool usable = decrypt_find_token(text, from_stdin ? "the input" : o.file, &tok);
    decrypt_target tg;
    decrypt_find_target(text, &o, &tg);
    free(text);
    if (!usable) return EC_EXIT_ERROR;
    if (tg.have_addr && !pz_address_to_hash160(tg.address, tg.h160)) {
        fprintf(stderr, "'%s' is not a main-network address (a \"1...\" or \"bc1q...\" address)\n", tg.address);
        return EC_EXIT_ERROR;
    }
    pz_u256 d;
    if (!decrypt_ask_secret(o.raw, from_stdin, &d)) return EC_EXIT_ERROR;
    const int rc = decrypt_open_token(&tok, &d, o.raw, &tg);
    pz_secure_zero(&d, sizeof d);
    return rc;
}
