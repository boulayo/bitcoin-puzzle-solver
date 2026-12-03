/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* SPDX-FileCopyrightText: 2026 Leonardo Boulay */
/* sweep.c - see sweep.h. */
#include "sweep.h"
#include "chain_rpc.h"
#include "chain_spv.h"
#include "home.h"
#include "sys.h"
#include "../puzzles.h"
#include <pzcore/address.h>
#include <pzcore/seal.h>
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SWEEP_MIN_RATE 50000       /* satoshis per 1000 virtual bytes: the least and the most a sweep pays by the estimate of the chain */
#define SWEEP_MAX_RATE 1000000
#define FEERATE_MAX 10000          /* --feerate, in satoshis per virtual byte: a slip of the hand does not give the coins to the miners */

const char *sweep_tx(const session_chain *ch, const uint8_t sec[32], const payout_coin *named, int nnamed, const uint8_t *to, size_t to_len,
                     const payout_terms *author, sweep_info *info)
{
    uint8_t spk[BTC_P2PKH_LEN], op[SWEEP_MAX_IN * 36];
    payout_coin coins[SWEEP_MAX_IN + 1 + SESSION_PRIZES_MAX];   /* one more than it takes: it knows when it leaves some */
    btc_tx outs;
    int unseen;
    btc_tx_init(&outs);
    info->total = info->fee = info->cut = 0, info->listed = info->taken = 0, info->raw = NULL, info->len = 0, info->nothing = false;
    if (!btc_key_script(sec, spk)) return "not a key";
    int n = info->listed = session_coins(ch, spk, named, nnamed, coins, (int)(sizeof coins / sizeof *coins), &unseen);
    if (unseen)
        return "the chain did not answer about every coin of the address: a sweep of some of them would show the public key and leave the"
               " others to whoever is first. Try again";
    info->nothing = true;                                       /* until a transaction is made: the chain answered */
    if (!n) return "the address has no confirmed coin";
    /* Twice the estimate, 50 to 1000 sat/vB: no server sets the fee of a prize. The floor is above the 20 sat/vB of a pair (home.c): a
     * pair can pay again at a higher rate, while this transaction goes once, and whoever sees its key in it races it */
    if (!info->rate) {
        const uint64_t est = 2 * ch->feerate(ch->ctx);
        info->rate = est < SWEEP_MIN_RATE ? SWEEP_MIN_RATE : est > SWEEP_MAX_RATE ? SWEEP_MAX_RATE : est;
    }
    n = (int)payout_largest(coins, (size_t)n, SWEEP_MAX_IN, btc_fee(BTC_P2PKH_IN_SIZE, info->rate) + 1);
    for (int i = 0; i < n; i++) {
        info->total += coins[i].value;
        memcpy(op + 36 * i, coins[i].txid, 32);
        for (int b = 0; b < 4; b++) op[36 * i + 32 + b] = (uint8_t)(coins[i].vout >> (8 * b));
    }
    /* the outputs, for the size; their values once the fee is known */
    bool ok = n > 0 && btc_tx_add_out(&outs, 0, to, to_len) && (!author || btc_tx_add_out(&outs, 0, author->author_spk, author->author_len));
    info->fee = ok ? btc_fee(btc_vsize_p2pkh((size_t)n, outs.out, outs.n_out), info->rate) : 0;
    const uint64_t left = info->total > info->fee ? info->total - info->fee : 0;
    info->cut = author ? left * author->author_pct / 100 : 0;
    if (!ok || left - info->cut < BTC_DUST || (author && info->cut < BTC_DUST)) return "its coins do not pay the fee";
    outs.out[0].value = left - info->cut;
    if (author) outs.out[1].value = info->cut;
    info->taken = n, info->nothing = false;
    return (info->raw = btc_sign_all(&outs, op, (size_t)n, sec, &info->len)) ? NULL : "out of memory";
}

/* the named coins of the address of a key, from the table of the program (data/prizes.csv): those of the open puzzle it is the key of */
static int named_coins(const uint8_t spk[BTC_P2PKH_LEN], payout_coin out[SESSION_PRIZES_MAX])
{
    uint8_t h160[20], a[20];
    int n = 0;
    (void)btc_script_is_p2pkh(spk, BTC_P2PKH_LEN, h160);
    for (int i = 0; i < PZ_NUM_PUZZLES; i++)
        if (pz_address_to_hash160(PZ_PUZZLES[i].address, a) && !memcmp(a, h160, 20))
            for (const puzzle_prize *z = PZ_PRIZES; z->n && n < SESSION_PRIZES_MAX; z++)
                if (z->n == PZ_PUZZLES[i].n && btc_hash_from_hex(z->txid, out[n].txid)) out[n++].vout = z->vout;
    return n;
}

/* ---- the terminal ---- */

#define COLS 80

/* A message, wrapped between its words at COLS columns, the lines after the first indented by two. A word that does not fit (a txid, a
 * path) is on a line of its own. */
static void say(FILE *f, const char *fmt, ...) __attribute__((format(SYS_PRINTF, 2, 3)));
static void say(FILE *f, const char *fmt, ...)
{
    char text[1200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    int col = 0;
    for (const char *w = text; *w;) {
        const int n = (int)strcspn(w, " ");
        if (col > 2 && col + 1 + n > COLS) col = fprintf(f, "\n  ") - 1;
        else if (col) col += fprintf(f, " ");
        col += fprintf(f, "%.*s", n, w);
        w += n + (w[n] == ' ');
    }
    fputc('\n', f);
}

static const char USAGE[] =
    "usage: pzpeer sweep --to ADDRESS [options]\n"
    "  The coins of a found key to ADDRESS, all of them in one transaction. The\n"
    "  key, 64 hex digits, is read from the standard input. The transaction is\n"
    "  signed and printed, and sent nowhere unless --private or --pool is given.\n"
    "options:\n"
    "  --chain NAME    main (the default), test, signet or regtest\n"
    "  --rpc H:P:USER:PASSWORD\n"
    "                  the chain from a bitcoind of one's own; or --rpc H:P with\n"
    "  --rpc-cookie FILE\n"
    "                  the .cookie file of its data directory\n"
    "  --electrum H:P  without --rpc: an Electrum server (plain TCP) to read the\n"
    "                  chain from, at most 8; every answer is proven. With none,\n"
    "                  on the main chain, a built-in list\n"
    "  --dir DIR       without --rpc: where the block headers are kept (default\n"
    "                  " SWEEP_DIR "), fetched once, then only the new ones\n"
    "  --feerate N     satoshis per virtual byte, 1 to 10000 (default: twice\n"
    "                  what the chain estimates, 50 to 1000)\n"
    "  --private       give the transaction to the Slipstream pool of MARA,\n"
    "                  which mines it without showing it\n"
    "  --pool URL      give it to another pool that does the same\n";

/* a wrong command line: what is wrong, status 2 */
static int bad(const char *fmt, ...) __attribute__((format(SYS_PRINTF, 1, 2)));
static int bad(const char *fmt, ...)
{
    char what[300];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(what, sizeof what, fmt, ap);
    va_end(ap);
    say(stderr, "pzpeer sweep: %s (see 'pzpeer sweep --help')", what);
    return 2;
}

/* The transaction to a mining pool that does not show it in the public mempool: POST {"tx_hex": ...} to url through the curl of the system
 * (Linux, macOS, and Windows since 10 have it), so that pzpeer needs no TLS of its own. What the pool answers is printed. */
static bool send_private(const char *url, const char *hex)
{
    const char *argv[] = {"curl", "-sS", "--max-time", "60", "-H", "Content-Type: application/json", "--data-binary", "@-", "-w", "\nHTTP %{http_code}\n", url, NULL};
    int to = -1, from = -1;
    const sys_proc p = sys_spawn(argv, NULL, &to, &from);
    if (!p) return say(stderr, "cannot start curl: install it, or give the transaction to the pool by hand"), false;
    const bool sent = sys_pipe_write(to, "{\"tx_hex\":\"", 11) && sys_pipe_write(to, hex, strlen(hex)) && sys_pipe_write(to, "\"}", 2);
    sys_pipe_close(to);
    char ans[2048];
    size_t n = 0;
    while (n + 1 < sizeof ans && sys_pipe_read(from, ans + n, 1, 70000)) n++;
    ans[n] = 0;
    sys_pipe_close(from);
    int st = -1;
    (void)sys_proc_ended(p, true, &st);
    const bool ok = sent && st == 0 && strstr(ans, "\nHTTP 2") != NULL;
    say(stdout, ok ? "The pool at %s took the transaction: wait for its block. Its answer:" : "The pool at %s did NOT take the transaction. Its answer:", url);
    for (char *line = ans, *end; *line; line = end + (*end != 0)) {   /* a line each, and nothing that would act on a terminal */
        end = line + strcspn(line, "\n");
        for (char *c = line; c < end; c++)
            if ((unsigned char)*c < 0x20 || (unsigned char)*c >= 0x7f) *c = '?';
        if (end > line) say(stdout, "%.*s", (int)(end - line), line);
    }
    return ok;
}

typedef struct {
    const char *to, *cookie, *pool, *dir, *servers[CHAIN_SPV_SERVERS];
    char rpc[BTC_RPC_AUTH_MAX + 300];                          /* --rpc, copied: the list of processes does not keep the password */
    int nservers;
    btc_chain chain;
    uint64_t rate;                                             /* --feerate in satoshis per 1000 virtual bytes, 0: the estimate */
    uint8_t to_spk[BTC_SPK_MAX];
    size_t to_len;
} options;

/* the command line into o: -1 when it is good, else the status to end with (0 after --help) */
static int parse(int argc, char **argv, options *o)
{
    const char *chain = "main";
    for (int i = 2; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "--help")) return fputs(USAGE, stdout), 0;
        if (!strcmp(a, "--private")) {
            if (!o->pool) o->pool = SWEEP_POOL;
            continue;
        }
        if (!v) return bad(strncmp(a, "--", 2) ? "unexpected argument '%s'" : "unrecognized option '%s', or it needs a value", a);
        if (!strcmp(a, "--to")) o->to = v;
        else if (!strcmp(a, "--chain")) chain = v;
        else if (!strcmp(a, "--rpc-cookie")) o->cookie = v;
        else if (!strcmp(a, "--pool")) o->pool = v;
        else if (!strcmp(a, "--dir") && strlen(v) < 1000) o->dir = v;
        else if (!strcmp(a, "--dir")) return bad("--dir: too long");
        else if (!strcmp(a, "--rpc")) {                        /* kept here, and blanked where the list of processes shows it */
            if (strlen(v) >= sizeof o->rpc) return bad("--rpc: too long");
            strcpy(o->rpc, v);
            memset(argv[i + 1], 'x', strlen(v));
        } else if (!strcmp(a, "--electrum")) {
            if (o->nservers == CHAIN_SPV_SERVERS) return bad("--electrum: at most %d servers", CHAIN_SPV_SERVERS);
            o->servers[o->nservers++] = v;
        } else if (!strcmp(a, "--feerate")) {
            char *end;
            const unsigned long r = strtoul(v, &end, 10);
            if (!isdigit((unsigned char)*v) || *end || r < 1 || r > FEERATE_MAX)
                return bad("--feerate: invalid value '%s' (expected 1 to %d satoshis per virtual byte)", v, FEERATE_MAX);
            o->rate = 1000 * r;
        } else return bad("unrecognized option '%s'", a);
        i++;
    }
    if (!o->to) return bad("--to ADDRESS is missing");
    if (!btc_chain_parse(chain, &o->chain)) return bad("--chain: invalid value '%s' (expected main, test, signet or regtest)", chain);
    if (!(o->to_len = btc_address_script(o->chain, o->to, o->to_spk))) return bad("--to: '%s' is not an address of the %s chain", o->to, chain);
    return -1;
}

/* the transaction of the key on the terminal, and to the pool when one is given: the status of the program */
static int sweep(const options *o, const session_chain *ch, const chain_spv *light, const uint8_t sec[32], const uint8_t spk[BTC_P2PKH_LEN])
{
    sweep_info si = {.rate = o->rate};
    payout_coin named[SESSION_PRIZES_MAX];
    const char *no = sweep_tx(ch, sec, named, o->chain == BTC_MAIN ? named_coins(spk, named) : 0, o->to_spk, o->to_len, NULL, &si);
    if (no && light && light->unproven[0])
        return say(stderr, "no transaction: %s. Left behind, that coin would go to whoever reads the public key in the transaction. Leave that"
                           " server out (--electrum gives the others), or use a node of your own (--rpc)", light->unproven), 1;
    if (no) return say(stderr, "no transaction: %s", no), 1;
    char id[65], a[32], *hex = malloc(2 * si.len + 1);
    uint8_t txid[32];
    if (!hex) return free(si.raw), say(stderr, "out of memory"), 1;
    btc_txid(si.raw, si.len, txid), btc_hash_to_hex(txid, id), pz_hex_encode(si.raw, si.len, hex);
    printf("coins:  %d, %s BTC\n", si.taken, btc_amount(si.total, a));
    printf("to:     %s\n", o->to);
    printf("amount: %s BTC\n", btc_amount(si.total - si.fee, a));
    printf("fee:    %s BTC (%llu sat/vB)\n", btc_amount(si.fee, a), (unsigned long long)(si.rate / 1000));
    printf("txid:   %s\n\n%s\n\n", id, hex);
    static const char FIRST[] = "once this transaction shows the public key, whoever is first takes them";
    const int left = si.listed - si.taken;
    if (left && si.taken == SWEEP_MAX_IN) say(stdout, "The address holds more coins than a standard transaction takes: the smallest stay there, and %s.", FIRST);
    else if (left == 1) say(stdout, "1 coin worth less than its input at this rate is left where it is: %s.", FIRST);
    else if (left) say(stdout, "%d coins worth less than their input at this rate are left where they are: %s.", left, FIRST);
    if (!o->pool)
        say(stdout, "NOT SENT. Give this transaction to a mining pool that takes private transactions, and wait for its block: pzpeer sweep"
                    " --private does it, with the same options. Do not give it to a wallet, a block explorer or a node: in the public mempool it"
                    " shows the public key, and with a key this short a program finds the private key from it in seconds and takes the coins"
                    " with a transaction of its own.");
    const bool ok = !o->pool || send_private(o->pool, hex);
    free(hex), free(si.raw);
    return ok ? 0 : 1;
}

int sweep_main(int argc, char **argv)
{
    options o = {.dir = SWEEP_DIR};
    const int status = parse(argc, argv, &o);
    if (status >= 0) return status;
    uint8_t sec[32], spk[BTC_P2PKH_LEN];
    btc_rpc rpc = {0};
    chain_rpc node = {.rpc = &rpc, .chain = o.chain};
    chain_spv light;
    session_chain ch;
    bool have_light = false;
    char hex[80] = "", why[300], headers[1100];
    uint64_t tip;
    int rc = 1;
    setvbuf(stdin, NULL, _IONBF, 0);                            /* the key only in hex, which is wiped */
    if (isatty(0)) fputs("the key, 64 hex digits: ", stderr);
    if (!fgets(hex, sizeof hex, stdin)) hex[0] = 0;
    hex[strcspn(hex, " \t\r\n")] = 0;
    const bool key_ok = strlen(hex) == 64 && pz_unhex(hex, 64, sec) && btc_key_script(sec, spk);
    pz_secure_zero(hex, sizeof hex);
    if (!key_ok) {
        say(stderr, "the key must be 64 hex digits on the standard input");
        goto done;
    }
    /* the chain: the node of the user, or Electrum servers whose answers are proven */
    if (o.rpc[0]) {
        if (!btc_rpc_init_arg(&rpc, o.rpc, o.cookie)) {
            say(stderr, "--rpc: %s", rpc.err.msg);
            goto done;
        }
        ch = chain_rpc_iface(&node);
    } else {
        if (!home_own_dir(o.dir)) goto done;
        snprintf(headers, sizeof headers, "%s/headers.bin", o.dir);
        if (!(have_light = chain_spv_init(&light, o.chain, 0, NULL, o.servers, o.nservers, headers))) {
            say(stderr, "no chain: give --rpc (a bitcoind of your own) or --electrum HOST:PORT");
            goto done;
        }
        light.whole = btc_fee(BTC_P2PKH_IN_SIZE, o.rate ? o.rate : SWEEP_MIN_RATE) + 1;   /* what the sweep takes */
        if (!spv_tip(&light.headers, &tip))
            say(stderr, "the block headers since block %llu are fetched from the servers into %s (the first time: minutes)",
                (unsigned long long)light.headers.base, headers);
        ch = chain_spv_iface(&light);
    }
    if (ch.ready(ch.ctx, why, sizeof why) != 1) say(stderr, "the chain is not ready: %s", why);
    else rc = sweep(&o, &ch, have_light ? &light : NULL, sec, spk);
done:
    if (have_light) chain_spv_free(&light);
    btc_rpc_done(&rpc);
    pz_secure_zero(sec, sizeof sec), pz_secure_zero(&o, sizeof o);
    return rc;
}
