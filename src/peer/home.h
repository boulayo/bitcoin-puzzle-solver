/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* SPDX-FileCopyrightText: 2026 Leonardo Boulay */
/* home.h - a home (pzpeer run, docs/NETWORK.md 7): the home seed and the keys, pzsolve on the network with the start key, the points of
 * its dp.bin published, a node of the table that keeps the records of others, and a session for every useful coincidence, paid through
 * its own bitcoind or, without one, through Electrum servers whose answers are checked (chain_spv.h). */
#ifndef PZPEER_HOME_H
#define PZPEER_HOME_H

#include "chain_spv.h"
#include "dht.h"
#include "netfile.h"
#include "sys.h"
#include <stdbool.h>
#include <stdio.h>

#define PZSOLVE_STOP_MS 60000      /* a stopped pzsolve saves its state (the walkers of a GPU too) within this, or is interrupted */
#define PZSOLVE_RETRIES 3          /* the starts again of a pzsolve that failed, in one run of pzpeer */
#define PZSOLVE_RETRY_S 600        /* the wait before each of them */
#define HOME_COLS 79               /* what pzpeer writes to a terminal: a line of 80 adds an empty one on some consoles */

/* Text to a terminal, in lines of at most HOME_COLS columns broken at its spaces, those after the first `hang` columns in; a newline in
 * the text starts a first line again. A word too long for a line (a path, a key) is not broken: it gets a line of its own. Every message
 * of pzpeer that is not laid out by hand goes through it; one call writes its text whole, whatever other threads write. */
void home_wrap(FILE *f, int hang, const char *text);
/* A line for the owner of the home on the terminal, with the time, and into the debug log (home_say_secret: not into it). */
void home_say(const char *fmt, ...) __attribute__((format(SYS_PRINTF, 1, 2)));
void home_say_secret(const char *fmt, ...) __attribute__((format(SYS_PRINTF, 1, 2)));
/* A message on stderr, wrapped, its later lines 4 columns in. Always false: for a caller that gives up with it. */
bool home_err(const char *fmt, ...) __attribute__((format(SYS_PRINTF, 1, 2)));

/* The options of the command line of pzpeer run, node and piece. */
typedef struct {
    const char *network;            /* the network file; NULL: the network of puzzle (written in the program) */
    int puzzle;                     /* 0: the first open puzzle with a public key */
    bool allow_solved;              /* the network of a solved puzzle is accepted too: a test */
    const char *dir;                /* the folder of the home (home.seed, start.key, the campaign, the node's files), made private and locked
                                       by the caller (home_lock_dir) */
    const char *pzsolve, *pzsign;   /* the programs: a path, or a name looked up in PATH */
    const char *payout;             /* the payout address of this home; NULL: the one kept in the folder, else asked on the terminal */
    bool accept_terms;              /* the terms of the payout (payout.h) are accepted without the question of the first start */
    const char *rpc;                /* bitcoind: host:port:user:password, or host:port with rpc_cookie (btc_rpc_init_arg) */
    const char *rpc_cookie;         /* the cookie file of bitcoind, or NULL */
    const char *const *electrum;    /* without rpc: Electrum servers host:port, besides the electrum lines of the network file (chain_spv.h);
                                     * a network of the main chain with none of either uses a built-in list */
    int nelectrum;
    const char *listen_host;        /* NULL: every address */
    int listen_port;                /* 0: do not listen (dial out only) */
    unsigned store_gb;              /* the records kept for others, in GB of disk; 0: the default (5) */
    const char *const *peers;       /* host:port, besides the entry lines of the network file */
    int npeers;
    const char *const *bt_routers;  /* nodes of the BitTorrent DHT to find the others through (bt.h); none given: the well-known ones */
    int nbt_routers;                /*   on a network of the main chain, none on a test network */
    bool no_bt;                     /* do not use the BitTorrent DHT */
    bool portmap;                   /* ask the router of the LAN to open the listening port */
    unsigned id_bits;               /* leading zero bits of node IDs (NODE_ID_ZERO_BITS; fewer on a test network) */
    const char *const *pzsolve_args; /* more options for pzsolve hunt (for example -t 2 --no-gpu) */
    int npzsolve_args;
    bool allow_private;             /* loopback and private addresses on a main-chain network too (other chains allow them) */
    bool exit_when_done;            /* tests: stop after the first session that ends, or when pzsolve ends */
    unsigned solo_wait;             /* tests: seconds before the coins of a key pzsolve found on its own are sent (a pair that met is paid first) */
    bool verbose;
    bool unpaid;                    /* pzpeer piece: also the pairs whose prize is not paid */
} home_cfg;

/* Makes dir if it is not there, for this user alone, and takes its lock (one pzpeer per folder); false, with the reason on stderr, when it
 * cannot. For a home, a node and the headers of pzpeer sweep. */
bool home_lock_dir(const char *dir);

/* The home seed of the folder dir: made once (lib/pzcore/src/seed.c), with a line on the terminal, and kept. False, with the reason in
 * err, when there is none. */
bool home_seed(const char *dir, uint8_t seed[32], char *err, size_t errlen);

/* The node of a home, or of pzpeer node, in the folder dir, as cfg and the network say: the boot list (the entry lines of the network file,
 * then the peers given), the BitTorrent DHT, the port, the custody. The caller adds its callbacks, or the blocks of a linear search. */
dht_config home_node_config(const home_cfg *cfg, const netfile *nf, const record_net *net, const node_identity *id, const char *dir);

/* The value of key (a string, or a number as its text) in the status.json pzsolve keeps in the folder of a campaign; false when it has
 * none. */
bool home_status(const char *campdir, const char *key, char *out, size_t cap);

/* The chain of a home, at its start: with cfg->rpc its bitcoind, checked now (a wrong --rpc is said at once, not when it is needed); else
 * the light chain of Electrum servers into spv, its headers in the folder (headers.bin), fetched now (the first time: minutes). A line
 * says where the chain is, and that `what` waits while it is not ready. 0, or the status pzpeer ends with, the reason on stderr. */
int home_chain_open(const home_cfg *cfg, const netfile *nf, btc_chain chain, chain_spv *spv, const char *what);
/* The prize coins of the network (its prize= lines, TXID:VOUT:SATOSHIS), into out (SESSION_PRIZE_MAX of them); a line that is not one is
 * said and ignored. How many. */
int home_prize_coins(const netfile *nf, payout_coin *out);
/* Whether the prize at the P2PKH script spk is gone, on the chain of the home (its bitcoind with cfg->rpc, else spv): the n prize coins
 * are spent in a block and no coin worth a payout is at the address. Only a proven spend says so: a chain that is not ready, and servers
 * that hide a coin, give false. */
bool home_prize_gone(const home_cfg *cfg, btc_chain chain, chain_spv *spv, const uint8_t spk[BTC_P2PKH_LEN], const payout_coin *prize, int n);

/* Runs the home of the network nf until SIGINT or SIGTERM (or, with exit_when_done, the end of the first session or of pzsolve). 0 when
 * it ended well. */
int home_run(const home_cfg *cfg, const netfile *nf);

/* pzpeer piece: for every pair of the home in dir whose partner proved its piece of the key (HOME/pairs), the line that publishes this
 * home's piece (pieces.h), on stdout, then what publishing it means. A pair whose prize is not paid has none, as whoever has both pieces
 * takes the prize alone: unless the puzzle is a solved one, or unpaid asks for it anyway. 0 when a line was printed. */
int home_piece(const netfile *nf, const char *dir, bool unpaid);

#endif
