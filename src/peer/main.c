/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* SPDX-FileCopyrightText: 2026 Leonardo Boulay */
/* main.c - pzpeer, the program of the shared network (docs/NETWORK.md). */
#include "btc.h"
#include "chain_spv.h"
#include "dbg.h"
#include "sys.h"
#include "dht.h"
#include "dpfeed.h"
#include "home.h"
#include "netfile.h"
#include "pieces.h"
#include "sweep.h"
#include "../puzzles.h"
#include <pzcore/address.h>
#include <pzcore/hash.h>
#include <pzcore/seal.h>
#include <pzcore/seed.h>
#include <signal.h>
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifdef _WIN32
#define DIR_SEP '\\'
#else
#define DIR_SEP '/'
#endif
#define DEFAULT_PORT 28140         /* the TCP port a node listens on when --listen says nothing */

/* the help, on stdout when it was asked for (status 0), else on stderr (2) */
static int usage_to(FILE *f)
{
    fprintf(f, "pzpeer %s - the shared search for the key of a Bitcoin puzzle\n", PZ_VERSION);
    fputs("\n"
          "USAGE\n"
          "  pzpeer run [options] [-- PZSOLVE OPTIONS]\n"
          "  pzpeer node [options]\n"
          "  pzpeer piece [network options] [--unpaid]\n"
          "  pzpeer key [LINE LINE]\n"
          "  pzpeer sweep --to ADDRESS [options]\n"
          "  pzpeer netcheck N|FILE [--coins] [--allow-solved]\n"
          "  pzpeer dpcheck N|FILE DP_BIN\n"
          "  pzpeer version\n"
          "\n"
          "COMMANDS\n"
          "  run       a home: pzsolve on the network. A prize found with another home\n"
          "            pays 45% to each home and 10% to the author of pzpeer\n"
          "  node      a node without pzsolve: it keeps points for others and relays\n"
          "            between homes that cannot connect to each other\n"
          "  piece     print this home's piece of the key of a pair, to publish it\n"
          "  key       the private key, from the pieces that two homes published\n"
          "            (without LINE LINE: read from standard input)\n"
          "  sweep     build and sign the transaction that moves the coins of a found\n"
          "            key; sent only with --private or --pool ('pzpeer sweep --help')\n"
          "  netcheck  the values and the fingerprint of a network; with --coins, also\n"
          "            its coins as a home without a bitcoind sees them\n"
          "  dpcheck   recompute every point of a campaign's dp.bin (a test)\n"
          "  version   the version and the license\n"
          "\n"
          "NETWORK (run, node, piece)\n"
          "  --puzzle N         the built-in network of puzzle N [the first open puzzle\n"
          "                     with a known public key]. A puzzle without a public key\n"
          "                     gets a linear search: the home scans unclaimed blocks,\n"
          "                     and nothing is paid\n"
          "  --network FILE     a network file, for tests and for your own puzzles\n"
          "  --allow-solved     accept a solved puzzle, as a test: nothing to win\n"
          "  --dir DIR          the folder of the home [pznet-NAME] or of the node\n"
          "                     [pznode-NAME]\n"
          "\n"
          "NODE (run, node)\n"
          "  --listen PORT      the TCP port that other nodes connect to [28140];\n"
          "                     0: do not listen, only connect out\n"
          "  --bind ADDR        listen on this address only\n"
          "  --no-portmap       do not ask the router to open the port\n"
          "  --contact H:P      a node to contact at the start, besides those found\n"
          "  --bt-node H:P      find the other nodes through this BitTorrent DHT node,\n"
          "                     not the well-known ones (a test network uses the DHT\n"
          "                     only with this option)\n"
          "  --no-bt            do not use the BitTorrent DHT\n"
          "  --allow-private    accept private addresses on a main-chain network\n"
          "  --store-gb N       disk for the points kept for others, in GB [5]; their\n"
          "                     index takes 30 to 60% of that in RAM\n"
          "  --verbose          log what the node does, to stderr\n"
          "  --debug FILE       write every message, step and chain answer to FILE\n"
          "                     (no secrets)\n"
          "\n"
          "HOME (run)\n"
          "  --payout ADDRESS   the address that receives this home's share; saved in\n"
          "                     the folder, and asked for on a terminal when missing\n"
          "  --accept-terms     accept the payout terms without being asked\n"
          "  --rpc H:P:USER:PASSWORD\n"
          "                     read the chain from your own bitcoind; or\n"
          "  --rpc H:P --rpc-cookie FILE\n"
          "                     with the .cookie file of its data directory\n"
          "  --electrum H:P     without --rpc: an Electrum server (plain TCP) to read\n"
          "                     the chain from, at most 8; every answer is verified.\n"
          "                     The network file can name others. With none, on the\n"
          "                     main chain, a built-in list is used\n"
          "  --pzsolve PATH, --pzsign PATH\n"
          "                     the two programs [next to pzpeer]\n"
          "  --id-bits N, --exit-when-done, --solo-wait SECONDS\n"
          "                     for tests\n"
          "\n"
          "PIECE (piece)\n"
          "  --unpaid           also print the piece of a pair that is not paid yet.\n"
          "                     Whoever has both pieces can take the whole prize\n", f);
    return f == stdout ? 0 : 2;
}

/* a wrong command line: what is wrong (cmd NULL: before any command), status 2 */
static int __attribute__((format(SYS_PRINTF, 2, 3))) bad(const char *cmd, const char *fmt, ...)
{
    char what[400];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(what, sizeof what, fmt, ap);
    va_end(ap);
    home_err("pzpeer%s%s: %s\nSee 'pzpeer --help'.", cmd ? " " : "", cmd ? cmd : "", what);
    return 2;
}

/* a puzzle number (the network written in the program), or 0 for the path of a network file */
static int puzzle_of(const char *s)
{
    int n = 0;
    for (; *s >= '0' && *s <= '9' && n <= 1000; s++) n = n * 10 + (*s - '0');
    return *s || n < 1 || n > 1000 ? 0 : n;
}

/* Loads the network of a file, or of a puzzle when path is NULL, and prepares the checks of its records (net) or, for a linear network,
 * of its claims (bn): a linear network has no records, and its nodes accept none (dht.c, answer). */
static bool load_net(const secp256k1_context *ctx, const char *path, int puzzle, bool allow_solved, netfile *nf, record_net *net, block_net *bn)
{
    char err[300];
    uint8_t base[32];
    if (!netfile_get(path, puzzle, allow_solved, nf, err, sizeof err)) return home_err("%s", err);
    if (nf->linear) {
        memset(net, 0, sizeof *net), memcpy(net->fp, nf->fp, 32), net->dpbits = RECORD_DP_MAX;
        netfile_blocks(nf, bn);
        return true;
    }
    pz_u256_to_be(&nf->start, base);
    return record_net_init(ctx, net, nf->fp, nf->dpbits, nf->pubkey33, base) ||
           home_err("the start of the range is the key of the puzzle (network %s)", nf->net);
}

static int cmd_dpcheck(const secp256k1_context *ctx, const char *netpath, const char *dppath)
{
    netfile nf;
    record_net net;
    block_net bn;
    dpfeed df;
    if (!load_net(ctx, puzzle_of(netpath) ? NULL : netpath, puzzle_of(netpath), true, &nf, &net, &bn)) return 1;
    if (nf.linear) return home_err("network %s: a linear search has no dp.bin", nf.net), 1;
    if (!dpfeed_open(&df, dppath)) return home_err("%s: not a dp.bin of this version", dppath), 1;
    own_point p[256];
    uint64_t by_type[3] = {0, 0, 0};
    for (int n; (n = dpfeed_read(ctx, &net, &df, p, 256)) > 0;)
        for (int i = 0; i < n; i++) by_type[p[i].t + 1]++;
    printf("%llu points: %llu tame, %llu wild+, %llu wild-, %llu wrong\n", (unsigned long long)df.next, (unsigned long long)by_type[1],
           (unsigned long long)by_type[2], (unsigned long long)by_type[0], (unsigned long long)df.bad);
    dpfeed_close(&df);
    return df.bad ? 1 : 0;
}

/* --coins: the coins of the address of a puzzle as a home without a bitcoind sees them, from the Electrum servers of the program, each
 * one proven: the prize coins one by one, then the scan of the address. The block headers are kept in HEADERS_DIR, as pzpeer sweep keeps
 * them (the first time some 640 000: minutes). The check of a machine that will run without a bitcoind. */
static int netcheck_coins(const netfile *nf)
{
    uint8_t h160[20], spk[BTC_SPK_MAX], txid[32];
    uint64_t tip;
    enum { COINS = 64 };                                        /* the coins of the scan it adds up: one more is asked for, to know */
    char why[300], line[NETFILE_LINE_MAX], hex[65], text[600];
    payout_coin coins[COINS + 1];
    chain_spv spv;
    if (strcmp(nf->chain, "main")) return home_err("--coins: for a network of the main chain"), 1;
    if (nf->linear && btc_address_script(BTC_MAIN, nf->address, spk) != BTC_P2PKH_LEN) return home_err("--coins: not a P2PKH address"), 1;
    if (!nf->linear) pz_hash160(nf->pubkey33, 33, h160), btc_script_p2pkh(h160, spk);
    if (!home_lock_dir(HEADERS_DIR) || !chain_spv_init(&spv, BTC_MAIN, 0, NULL, NULL, 0, HEADERS_DIR "/headers.bin")) return 1;
    spv.must_prove = 1;                                         /* every coin listed must be proven */
    if (!spv_tip(&spv.headers, &tip)) {
        snprintf(text, sizeof text, "fetching the block headers since block %llu from the servers into " HEADERS_DIR "/headers.bin (the first"
                 " time takes minutes)", (unsigned long long)spv.headers.base);
        home_wrap(stdout, 4, text);
    }
    int ok = chain_spv_ready(&spv, why, sizeof why) == 1;
    snprintf(text, sizeof text, "chain: %s", why);
    home_wrap(stdout, 4, text);
    const session_chain ch = chain_spv_iface(&spv);
    for (int i = 0; ok && netfile_opt(nf, "prize", i, line, sizeof line); i++) {
        unsigned vout;
        if (sscanf(line, "%64[0-9a-fA-F]:%u", hex, &vout) != 2 || !btc_hash_from_hex(hex, txid)) continue;
        const int k = ch.confirmations(ch.ctx, txid, vout);
        printf("%s\n    ", line);                               /* the coin on a line of its own: 79 columns */
        if (k > 0) printf("unspent, %d confirmations, proven\n", k);
        else printf("%s\n", k == 0 ? "unspent, not yet proven in a block" : k == -1 ? "spent, proven" : "no server gives it");
        ok = k != -2;
    }
    const int m = ok ? ch.scan(ch.ctx, spk, coins, COINS + 1) : -1;
    uint64_t total = 0;
    for (int i = 0; i < m && i < COINS; i++) total += coins[i].value;
    if (ok && m > COINS)
        printf("address scan: more than %d coins; the first %d have %llu satoshis,\neach proven in a block\n", COINS, COINS,
               (unsigned long long)total);
    else if (ok && m >= 0) printf("address scan: %d coins, %llu satoshis, each proven in a block\n", m, (unsigned long long)total);
    else if (ok) snprintf(text, sizeof text, "address scan: %s", spv.unproven[0] ? spv.unproven : "no server answered"), home_wrap(stdout, 4, text);
    chain_spv_free(&spv);
    return ok && m >= 0 ? 0 : 1;
}

static int cmd_netcheck(int argc, char **argv)
{
    netfile nf;
    char err[300], a[PZ_U256_HEX_BUF], b[PZ_U256_HEX_BUF], fp[65], kind[160], text[700], line[NETFILE_LINE_MAX];
    bool coins = false, allow_solved = false;
    if (argc < 3) return bad("netcheck", "give a puzzle number or a network file");
    for (int i = 3; i < argc; i++)
        if (!strcmp(argv[i], "--coins")) coins = true;
        else if (!strcmp(argv[i], "--allow-solved")) allow_solved = true;
        else return bad("netcheck", "unexpected argument '%s'", argv[i]);
    if (!netfile_get(puzzle_of(argv[2]) ? NULL : argv[2], puzzle_of(argv[2]), allow_solved, &nf, err, sizeof err)) return home_err("%s", err), 1;
    if (nf.linear) snprintf(kind, sizeof kind, "linear, of address %s, in blocks of 2^%u keys", nf.address, nf.blockbits);
    else snprintf(kind, sizeof kind, "kangaroo, schema %s, %u zero bits", nf.schema, nf.dpbits);
    pz_hex_encode(nf.fp, 32, fp);
    snprintf(text, sizeof text, "network      %s: puzzle %d%s, chain %s\nrange        %s to %s\nsearch       %s\nfingerprint  %s", nf.net, nf.puzzle,
             nf.solved ? " (solved)" : "", nf.chain, pz_u256_to_hex(&nf.start, a), pz_u256_to_hex(&nf.end, b), kind, fp);
    home_wrap(stdout, 13, text);
    if (coins) return netcheck_coins(&nf);
    for (int i = 0; netfile_opt(&nf, "prize", i, line, sizeof line); i++) printf("%s%s\n", i ? "" : "prize coins (txid:output:satoshis)\n", line);
    return 0;
}

static volatile sig_atomic_t interrupted;

static void on_signal(int sig)
{
    (void)sig;
    interrupted = 1;
}

/* The options of pzpeer run, node or piece (cmd; piece accepts those of run, so that the command line of a home serves it) into cfg, and the
 * debug log opened: -1 when they are good, else the status to end with (0 after --help). The lists cfg points to are kept here, for the
 * life of the process. */
static int options(const char *cmd, int argc, char **argv, home_cfg *cfg)
{
    static const char *peers[32], *servers[8], *routers[8];        /* the most of each: the option says so past them */
    const char *debug = NULL;
    const bool run = strcmp(cmd, "node") != 0;
    cfg->peers = peers, cfg->electrum = servers, cfg->bt_routers = routers;
    for (int i = 2; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (run && !strcmp(a, "--")) {                          /* the rest goes to pzsolve hunt, but not what pzpeer sets itself */
            static const char *const OWN[] = {"--puzzle", "--range", "--address", "--pubkey", "--campaign", "--dir", "--seed", "--mode", "--step",
                                              "--part", "--dp-bits", "--jump-seed", "--start-key", "--ui"};   /* --part: half a block would be claimed */
            for (int j = i + 1; j < argc; j++) {
                const char *o = argv[j];
                const size_t l = strcspn(o, "=");                 /* pzsolve accepts a long option by any unique start of its name */
                bool own = false;
                if (o[0] == '-' && o[1] != '-')                    /* short ones, also grouped (-qk) or with their value (-k02aa) */
                    for (const char *c = o + 1; *c && isalpha((unsigned char)*c) && !own; c++) own = strchr("prakcdsm", *c) != NULL;
                for (size_t k = 0; !own && o[0] == '-' && o[1] == '-' && l > 2 && k < sizeof OWN / sizeof *OWN; k++) own = !strncmp(o, OWN[k], l);
                if (own) return bad(cmd, "%s after --: pzpeer itself sets the range, the part, the key, the walk and the folder of pzsolve", o);
            }
            cfg->pzsolve_args = (const char *const *)argv + i + 1, cfg->npzsolve_args = argc - i - 1;
            break;
        }
        if (!strcmp(a, "--verbose")) { cfg->verbose = true; continue; }
        if (!strcmp(a, "--allow-private")) { cfg->allow_private = true; continue; }
        if (!strcmp(a, "--no-bt")) { cfg->no_bt = true; continue; }
        if (!strcmp(a, "--no-portmap")) { cfg->portmap = false; continue; }
        if (!strcmp(a, "--allow-solved")) { cfg->allow_solved = true; continue; }
        if (!strcmp(cmd, "piece") && !strcmp(a, "--unpaid")) { cfg->unpaid = true; continue; }
        if (run && !strcmp(a, "--exit-when-done")) { cfg->exit_when_done = true; continue; }
        if (run && !strcmp(a, "--accept-terms")) { cfg->accept_terms = true; continue; }
        if (!strcmp(a, "--help")) return usage_to(stdout);
        if (!v) return bad(cmd, strncmp(a, "--", 2) ? "unexpected argument '%s'" : "unrecognized option '%s', or it needs a value", a);
        if (!strcmp(a, "--network")) cfg->network = v;
        else if (!strcmp(a, "--puzzle") && !(cfg->puzzle = puzzle_of(v))) return bad(cmd, "--puzzle: invalid value '%s' (expected a puzzle number)", v);
        else if (!strcmp(a, "--puzzle")) {}
        else if (!strcmp(a, "--dir")) cfg->dir = v;
        else if (!strcmp(a, "--bind")) cfg->listen_host = v;
        else if (!strcmp(a, "--contact") || !strcmp(a, "--bt-node") || (run && !strcmp(a, "--electrum"))) {
            const bool peer = !strcmp(a, "--contact"), router = !strcmp(a, "--bt-node");
            const char **list = peer ? peers : router ? routers : servers;
            int *n = peer ? &cfg->npeers : router ? &cfg->nbt_routers : &cfg->nelectrum;
            const int most = peer ? 32 : 8;
            if (*n == most) return bad(cmd, "%s: at most %d of them", a, most);
            list[(*n)++] = v;
        }
        else if (!strcmp(a, "--debug")) debug = v;
        else if (run && !strcmp(a, "--payout")) cfg->payout = v;
        else if (run && !strcmp(a, "--rpc")) {                 /* kept here, and blanked where the list of processes shows it */
            static char rpc[512];
            if (strlen(v) >= sizeof rpc) return bad(cmd, "--rpc: longer than %zu characters", sizeof rpc - 1);
            strcpy(rpc, v), cfg->rpc = rpc;
            memset(argv[i + 1], 'x', strlen(v));
        }
        else if (run && !strcmp(a, "--rpc-cookie")) cfg->rpc_cookie = v;
        else if (run && !strcmp(a, "--pzsolve")) cfg->pzsolve = v;
        else if (run && !strcmp(a, "--pzsign")) cfg->pzsign = v;
        else if (!strcmp(a, "--listen") || !strcmp(a, "--store-gb") || (run && (!strcmp(a, "--id-bits") || !strcmp(a, "--solo-wait")))) {
            char *end;
            const long n = strtol(v, &end, 10), lo = !strcmp(a, "--store-gb") ? 1 : 0,   /* --store-gb 0 would be the default, not none */
                       hi = !strcmp(a, "--listen") ? 65535 : !strcmp(a, "--id-bits") ? 32 : 1000000;
            if (*end || n < lo || n > hi)
                return bad(cmd, "%s: invalid value '%s' (expected %s%ld to %ld)", a, v, !strcmp(a, "--listen") ? "a port from " : "", lo, hi);
            if (!strcmp(a, "--listen")) cfg->listen_port = (int)n;
            else if (!strcmp(a, "--id-bits")) cfg->id_bits = (unsigned)n;
            else if (!strcmp(a, "--solo-wait")) cfg->solo_wait = (unsigned)n;
            else cfg->store_gb = (unsigned)n;
        } else return bad(cmd, "unrecognized option '%s'", a);
        i++;
    }
    if (debug && !dbg_open(debug)) return home_err("--debug: cannot write %s", debug), 1;
    return -1;
}

/* A node for manual tests of the network: no points of its own (no dp.bin, no sessions), so it is a custodian and a mailbox only. */
static int cmd_node(const secp256k1_context *ctx, int argc, char **argv)
{
    home_cfg opt = {.id_bits = NODE_ID_ZERO_BITS, .listen_port = DEFAULT_PORT, .portmap = true};
    const int rc = options("node", argc, argv, &opt);
    if (rc >= 0) return rc;
    char dirname[48], seedpath[1100], err[300], idhex[9];
    netfile nf;
    record_net net;
    block_net bn;
    uint8_t seed[32];
    node_identity id;
    if (!load_net(ctx, opt.network, opt.puzzle, opt.allow_solved, &nf, &net, &bn)) return 1;
    if (!opt.dir) snprintf(dirname, sizeof dirname, "pznode-%.31s", nf.net), opt.dir = dirname;
    if (!home_lock_dir(opt.dir)) return 1;
    snprintf(seedpath, sizeof seedpath, "%s/node.seed", opt.dir);      /* its identity, as the keys of a Bitcoin node in its folder */
    const int got = keys_seed_file(seedpath, seed, err, sizeof err);
    if (!got) return home_err("%s", err), 1;
    if (got == 2) home_say("new node seed written to %s: the identity of this node (no coins depend on it)", seedpath);
    const bool have_id = keys_identity(ctx, seed, nf.fp, opt.id_bits, &id);
    pz_secure_zero(seed, sizeof seed);
    if (!have_id) return home_err("no identity from this node seed"), 1;
    dht_config cfg = home_node_config(&opt, &nf, &net, &id, opt.dir);
    cfg.blocks = nf.linear ? &bn : NULL;
    dht *d = dht_create(&cfg, err, sizeof err);
    if (!d) return pz_secure_zero(&id, sizeof id), home_err("%s", err), 1;
    pz_hex_encode(id.xonly, 4, idhex);
    sys_on_stop(on_signal);
    const int n = dht_start(d, err, sizeof err);
    char how[40] = "not listening";
    if (opt.listen_port) snprintf(how, sizeof how, "listening on port %u", dht_port(d));
    if (n >= 0) home_say("node %s on network %s: %s, %d contact%s", idhex, nf.net, how, n, n == 1 ? "" : "s");
    else home_err("%s", err);
    for (int tick = 1; n >= 0 && !interrupted; tick++) {
        sys_sleep_ms(200);
        if (tick % 300 == 0) {                                 /* every minute */
            const int c = dht_contact_count(d);
            home_say("%d contact%s, %llu %s kept for others", c, c == 1 ? "" : "s",
                     (unsigned long long)(nf.linear ? dht_claims_held(d) : dht_records_held(d)), nf.linear ? "claims" : "points");
        }
    }
    dht_stop(d);
    pz_secure_zero(&id, sizeof id);                             /* the node used it to its end */
    return n < 0;
}

/* name beside this program when it was started by a path, else name alone, for PATH */
static const char *beside(const char *self, const char *name, char out[4096])
{
    size_t dir = 0;
    for (size_t i = 0; self[i]; i++)
        if (self[i] == '/' || (DIR_SEP != '/' && self[i] == DIR_SEP)) dir = i + 1;
    snprintf(out, 4096, "%.*s%s", (int)dir, self, name);
    return out;
}

static int cmd_run(int argc, char **argv)
{
    char solve[4096], sign[4096];
    home_cfg cfg = {.pzsolve = beside(argv[0], "pzsolve", solve), .pzsign = beside(argv[0], "pzsign", sign), .id_bits = NODE_ID_ZERO_BITS,
                    .listen_port = DEFAULT_PORT, .portmap = true};
    const int rc = options("run", argc, argv, &cfg);
    if (rc >= 0) return rc;
    netfile nf;
    char err[300], dirname[48];
    if (!netfile_get(cfg.network, cfg.puzzle, cfg.allow_solved, &nf, err, sizeof err)) return home_err("%s", err), 1;
    if (!cfg.dir) snprintf(dirname, sizeof dirname, "pznet-%.31s", nf.net), cfg.dir = dirname;
    return home_lock_dir(cfg.dir) ? home_run(&cfg, &nf) : 1;
}

/* pzpeer piece: the pieces a home can publish (home_piece), from its folder: --dir, the one pzpeer run makes, or the folder pzpeer is
 * started in. It needs no network and no lock: a home that runs can be asked. */
static int cmd_piece(int argc, char **argv)
{
    home_cfg cfg = {0};
    const int rc = options("piece", argc, argv, &cfg);
    if (rc >= 0) return rc;
    netfile nf;
    char err[300], dirname[48];
    if (!netfile_get(cfg.network, cfg.puzzle, true, &nf, err, sizeof err)) return home_err("%s", err), 1;
    snprintf(dirname, sizeof dirname, "pznet-%.31s", nf.net);
    return home_piece(&nf, cfg.dir ? cfg.dir : access(dirname, F_OK) == 0 ? dirname : ".", cfg.unpaid);
}

/* pzpeer key: the private key of a puzzle from the lines by which the two homes of a pair published their pieces (pzpeer piece), given
 * as arguments or on the standard input, among other text or not: the first two that are of one pair and add up to the key. */
static int cmd_key(const secp256k1_context *ctx, int argc, char **argv)
{
    enum { LINES = 128 };
    static const char *const WHY[] = {"", "these pieces do not make the key: a digit is wrong in one of the lines",
                                      "the lines hold the same piece: the line of the other home of the pair is needed",
                                      "the lines belong to different pairs (the 8 digits before the piece): the two homes must publish their"
                                      " lines of the same pair",
                                      "the lines belong to different puzzles: their public keys differ",
                                      "two 'pzpeer piece' lines are needed, one from each home of a pair, as arguments or on standard input"};
    static pieces_line p[LINES];
    static char text[4096];
    uint8_t key[32], h160[20];
    char hex[65], wif[PZ_WIF_BUF], addr[64], pub[67];
    int n = 0, damaged = 0, why = PIECES_OTHER_PUZZLE + 1, at = 0;      /* at: a line of the two that came closest to a key */
    for (int i = 2; i < argc && n < LINES; i++) pieces_line_read(ctx, argv[i], &p[n]) ? n++ : damaged++;
    while (argc == 2 && n < LINES && fgets(text, sizeof text, stdin))
        if (strstr(text, "pzpiece1:")) pieces_line_read(ctx, text, &p[n]) ? n++ : damaged++;
    for (int i = 0; i < n && why; i++)
        for (int j = i + 1; j < n && why; j++) {
            const int w = pieces_join(ctx, &p[i], &p[j], key);
            if (w < why) why = w, at = i;
        }
    if (damaged) home_err("%d line%s damaged. A line is 'pzpiece1:' followed by three groups of 66, 8 and 64 hex digits, separated by ':'",
                          damaged, damaged == 1 ? " is" : "s are");
    if (why) return home_err("%s", WHY[why]), 1;
    pz_hex_encode(key, 32, hex), pz_hex_encode(p[at].pubkey33, 33, pub);
    pz_hash160(p[at].pubkey33, 33, h160);
    printf("private key hex: 0x%s\n", hex + strspn(hex, "0"));
    if (pz_privkey_to_wif(key, true, wif, sizeof wif)) printf("WIF compressed:  %s\n", wif);
    if (pz_hash160_to_address(h160, addr, sizeof addr)) printf("address:         %s\n", addr);
    int puzzle = 0;
    for (int i = 0; i < PZ_NUM_PUZZLES; i++)
        if (!strcmp(PZ_PUZZLES[i].pubkey, pub)) puzzle = PZ_PUZZLES[i].n;
    if (puzzle) printf("puzzle:          %d\n", puzzle);
    else printf("puzzle:          none of the table: check the address\n");
    pz_secure_zero(key, sizeof key), pz_secure_zero(hex, sizeof hex), pz_secure_zero(wif, sizeof wif);
    return 0;
}

int main(int argc, char **argv)
{
#ifdef SIGPIPE
    signal(SIGPIPE, SIG_IGN);                                   /* a terminal or a pipe that goes away is no reason to die, leaving pzsolve */
#endif
    const char *cmd = argc >= 2 ? argv[1] : "";
    if (!strcmp(cmd, "--help") || !strcmp(cmd, "-h") || !strcmp(cmd, "help")) return usage_to(stdout);
    if (argc == 3 && !strcmp(argv[2], "--help") && strcmp(cmd, "sweep")) return usage_to(stdout);   /* sweep has its own help */
    if (!strcmp(cmd, "version")) {                              /* the notice of pzsolve, word for word */
        printf("pzpeer %s (%s)\n", PZ_VERSION, PZ_BUILD_INFO);
        home_wrap(stdout, 0, "Copyright (C) 2026 Leonardo Boulay\n"
                             "License: GNU AGPL version 3 or later, with the additional terms of the NOTICE file (section 7 of the AGPL).\n"
                             "This is free software: you may use, study, change and share it under those terms. There is NO WARRANTY.\n"
                             "Source code and NOTICE: https://github.com/boulayo/bitcoin-puzzle-solver");
        return 0;
    }
    (void)pz_seed_harden();                                     /* the home seed, the pieces, the keys of the tiny coins: no core file */
    sys_more_files();
    const secp256k1_context *ctx = keys_ctx();
    return !strcmp(cmd, "run")      ? cmd_run(argc, argv)
         : !strcmp(cmd, "node")     ? cmd_node(ctx, argc, argv)
         : !strcmp(cmd, "piece")    ? cmd_piece(argc, argv)
         : !strcmp(cmd, "key")      ? cmd_key(ctx, argc, argv)
         : !strcmp(cmd, "sweep")    ? sweep_main(argc, argv)
         : !strcmp(cmd, "netcheck") ? cmd_netcheck(argc, argv)
         : !strcmp(cmd, "dpcheck")  ? argc == 4 ? cmd_dpcheck(ctx, argv[2], argv[3])
                                                : bad("dpcheck", "give a puzzle number or a network file, and a dp.bin")
         : argc < 2                 ? usage_to(stderr)
                                    : bad(NULL, "unknown command '%s'", cmd);
}
