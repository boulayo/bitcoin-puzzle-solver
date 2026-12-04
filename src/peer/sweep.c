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

const char *sweep_tx(const session_chain *ch, const uint8_t sec[32], const payout_coin *prize_coins, int nprize_coins, const uint8_t *to,
                     size_t to_len, const payout_terms *author, sweep_info *info)
{
    uint8_t spk[BTC_P2PKH_LEN], op[SWEEP_MAX_IN * 36];
    payout_coin coins[SWEEP_MAX_IN + 1 + SESSION_PRIZE_MAX];   /* one more than it takes: it knows when it leaves some */
    btc_tx outs;
    int unseen;
    btc_tx_init(&outs);
    info->total = info->fee = info->cut = 0, info->listed = info->taken = 0, info->raw = NULL, info->len = 0, info->nothing = false;
    if (!btc_key_script(sec, spk)) return "not a key";
    int n = info->listed = session_coins(ch, spk, prize_coins, nprize_coins, coins, (int)(sizeof coins / sizeof *coins), &unseen);
    if (unseen)
        return "the chain did not answer about every coin of the address. A sweep of only some would show the public key and leave the"
               " rest to whoever comes first. Try again";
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
    if (!ok || left - info->cut < BTC_DUST || (author && info->cut < BTC_DUST)) return "the coins at the address do not cover the fee";
    outs.out[0].value = left - info->cut;
    if (author) outs.out[1].value = info->cut;
    info->taken = n, info->nothing = false;
    return (info->raw = btc_sign_all(&outs, op, (size_t)n, sec, &info->len)) ? NULL : "out of memory";
}

/* the prize coins of the address of a key, from the puzzle database (data/prizes.csv): those of the open puzzle it is the key of */
static int prize_coins_of(const uint8_t spk[BTC_P2PKH_LEN], payout_coin out[SESSION_PRIZE_MAX])
{
    uint8_t h160[20], a[20];
    int n = 0;
    (void)btc_script_is_p2pkh(spk, BTC_P2PKH_LEN, h160);
    for (int i = 0; i < PZ_NUM_PUZZLES; i++)
        if (pz_address_to_hash160(PZ_PUZZLES[i].address, a) && !memcmp(a, h160, 20))
            for (const puzzle_prize *z = PZ_PRIZES; z->n && n < SESSION_PRIZE_MAX; z++)
                if (z->n == PZ_PUZZLES[i].n && btc_hash_from_hex(z->txid, out[n].txid)) out[n++].vout = z->vout;
    return n;
}

/* ---- the terminal ---- */

/* a message on stdout, wrapped (home_wrap), the lines after the first indented by two */
static void out(const char *fmt, ...) __attribute__((format(SYS_PRINTF, 1, 2)));
static void out(const char *fmt, ...)
{
    char text[1200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    home_wrap(stdout, 2, text);
}

static const char USAGE[] =
    "pzpeer sweep - move the coins of a found key to ADDRESS in one transaction\n"
    "\n"
    "USAGE\n"
    "  pzpeer sweep --to ADDRESS [options]\n"
    "\n"
    "The key, 64 hex digits, is read from standard input. The transaction is\n"
    "signed and printed; it is sent only with --private or --pool.\n"
    "\n"
    "OPTIONS\n"
    "  --chain NAME    main, test, signet or regtest [main]\n"
    "  --rpc H:P:USER:PASSWORD\n"
    "                  read the chain from your own bitcoind; or --rpc H:P with\n"
    "  --rpc-cookie FILE\n"
    "                  the .cookie file of its data directory\n"
    "  --electrum H:P  without --rpc: an Electrum server (plain TCP) to read the\n"
    "                  chain from, at most 8; every answer is verified. With\n"
    "                  none, on the main chain, a built-in list is used\n"
    "  --dir DIR       without --rpc: the folder of the block headers\n"
    "                  [" HEADERS_DIR "]; they are fetched once, then only the new ones\n"
    "  --feerate N     satoshis per virtual byte, 1 to 10000 [twice what the\n"
    "                  chain estimates, kept within 50 to 1000]\n"
    "  --private       give the transaction to MARA's Slipstream pool, which\n"
    "                  mines it without showing it\n"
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
    home_err("pzpeer sweep: %s\nSee 'pzpeer sweep --help'.", what);
    return 2;
}

/* The transaction to a mining pool that does not show it in the public mempool: POST {"tx_hex": ...} to url through the curl of the system
 * (Linux, macOS, and Windows since 10 have it), so that pzpeer needs no TLS of its own. What the pool answers is printed. */
static bool send_private(const char *url, const char *hex)
{
    const char *argv[] = {"curl", "-sS", "--max-time", "60", "-H", "Content-Type: application/json", "--data-binary", "@-", "-w", "\nHTTP %{http_code}\n", url, NULL};
    int to = -1, from = -1;
    const sys_proc p = sys_spawn(argv, NULL, &to, &from);
    if (!p) return home_err("cannot start curl: install it, or give the transaction to the pool by hand");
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
    out(ok ? "The pool at %s accepted the transaction: wait for its block. Its answer:" : "The pool at %s did NOT accept the transaction. Its answer:",
        url);
    for (char *line = ans, *end; *line; line = end + (*end != 0)) {   /* a line each, and nothing that would act on a terminal */
        end = line + strcspn(line, "\n");
        for (char *c = line; c < end; c++)
            if ((unsigned char)*c < 0x20 || (unsigned char)*c >= 0x7f) *c = '?';
        if (end > line) out("%.*s", (int)(end - line), line);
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
    payout_coin prize_coins[SESSION_PRIZE_MAX];
    const char *no = sweep_tx(ch, sec, prize_coins, o->chain == BTC_MAIN ? prize_coins_of(spk, prize_coins) : 0, o->to_spk, o->to_len, NULL, &si);
    if (no && light && light->unproven[0])
        return home_err("no transaction: %s. A coin left behind would go to whoever reads the public key in the transaction. Leave that"
                        " server out (name the others with --electrum), or use your own bitcoind (--rpc)", light->unproven), 1;
    if (no) return home_err("no transaction: %s", no), 1;
    char id[65], a[32], *hex = malloc(2 * si.len + 1);
    uint8_t txid[32];
    if (!hex) return free(si.raw), home_err("out of memory"), 1;
    btc_txid(si.raw, si.len, txid), btc_hash_to_hex(txid, id), pz_hex_encode(si.raw, si.len, hex);
    printf("coins:  %d, %s BTC\n", si.taken, btc_amount(si.total, a));
    printf("to:     %s\n", o->to);
    printf("amount: %s BTC\n", btc_amount(si.total - si.fee, a));
    printf("fee:    %s BTC (%llu sat/vB)\n", btc_amount(si.fee, a), (unsigned long long)(si.rate / 1000));
    printf("txid:   %s\n\n%s\n\n", id, hex);
    static const char FIRST[] = "once this transaction shows the public key, whoever is first takes them";
    const int left = si.listed - si.taken;
    if (left && si.taken == SWEEP_MAX_IN)
        out("The address holds more coins than one standard transaction can spend: the smallest stay there, and %s.", FIRST);
    else if (left == 1) out("1 coin worth less than its input at this rate is left where it is: %s.", FIRST);
    else if (left) out("%d coins worth less than their input at this rate are left where they are: %s.", left, FIRST);
    if (!o->pool)
        out("NOT SENT. Give this transaction to a mining pool that accepts private transactions, and wait for its block: 'pzpeer sweep"
            " --private' does it, with the same options. Do not give it to a wallet, a block explorer or a Bitcoin node: in the public"
            " mempool it shows the public key, and with a key this short a program finds the private key from it in seconds and takes"
            " the coins with its own transaction.");
    const bool ok = !o->pool || send_private(o->pool, hex);
    free(hex), free(si.raw);
    return ok ? 0 : 1;
}

int sweep_main(int argc, char **argv)
{
    options o = {.dir = HEADERS_DIR};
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
        home_err("give the key, 64 hex digits, on standard input");
        goto done;
    }
    /* the chain: the bitcoind of the user, or Electrum servers whose answers are proven */
    if (o.rpc[0]) {
        if (!btc_rpc_init_arg(&rpc, o.rpc, o.cookie)) {
            home_err("--rpc: %s", rpc.err.msg);
            goto done;
        }
        ch = chain_rpc_iface(&node);
    } else {
        if (!home_lock_dir(o.dir)) goto done;
        snprintf(headers, sizeof headers, "%s/headers.bin", o.dir);
        if (!(have_light = chain_spv_init(&light, o.chain, 0, NULL, o.servers, o.nservers, headers))) {
            home_err("no chain: give --rpc (your own bitcoind) or --electrum HOST:PORT (a public server; its answers are verified)");
            goto done;
        }
        light.must_prove = btc_fee(BTC_P2PKH_IN_SIZE, o.rate ? o.rate : SWEEP_MIN_RATE) + 1;   /* what the sweep takes */
        if (!spv_tip(&light.headers, &tip))
            home_err("fetching the block headers since block %llu from the servers into %s (the first time takes minutes)",
                     (unsigned long long)light.headers.base, headers);
        ch = chain_spv_iface(&light);
    }
    if (ch.ready(ch.ctx, why, sizeof why) != 1) home_err("the chain is not ready: %s", why);
    else rc = sweep(&o, &ch, have_light ? &light : NULL, sec, spk);
done:
    if (have_light) chain_spv_free(&light);
    btc_rpc_done(&rpc);
    pz_secure_zero(sec, sizeof sec), pz_secure_zero(&o, sizeof o);
    return rc;
}
