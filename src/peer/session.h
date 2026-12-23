/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* SPDX-FileCopyrightText: 2026 Leonardo Boulay */
/* session.h - the session of a coincidence between the two homes (docs/NETWORK.md 7.5), from the hello to the payout, in the thread of its
 * caller. The channel and the chain are given as interfaces: the encrypted channel of pzpeer and bitcoind in the program, memory in the tests. */
#ifndef PZPEER_SESSION_H
#define PZPEER_SESSION_H

#include "payout.h"
#include "pieces.h"
#include <pthread.h>

#define SESSION_MSG_MAX 65535               /* a Noise frame */
#define SESSION_HELLO_MAX 512               /* the first message of a session: a hello, 419 bytes at most */

/* The messages of a session (the first byte of a frame; docs/NETWORK.md 7.4 keeps 16 to 31 for them). S_ALIVE keeps the channel busy
 * while a session waits for blocks, and is skipped by the reader. S_SECOND carries the second transaction of an earlier payout (empty from
 * a side that does not have it); S_FEE, after the proofs, the fee rate a side proposes; S_COINS the outpoints of the coins of the puzzle
 * it sees. */
enum { S_HELLO = 16, S_PROOF, S_PLAN, S_SIGNER, S_SIGNED, S_TINYSIG, S_ABORT, S_ALIVE, S_SECOND, S_FEE, S_COINS };

typedef struct {
    void *ctx;
    bool (*send)(void *ctx, const uint8_t *msg, size_t len);
    /* the next message, at most cap bytes; false at the end of the channel or after timeout_ms */
    bool (*recv)(void *ctx, uint8_t *msg, size_t cap, size_t *len, int timeout_ms);
} session_chan;

typedef struct {
    void *ctx;
    /* the confirmed coins of a P2PKH script, their values verified from the transactions that made them; -1 when the chain cannot be asked */
    int (*scan)(void *ctx, const uint8_t spk[BTC_P2PKH_LEN], payout_coin *out, int max);
    bool (*broadcast)(void *ctx, const uint8_t *raw, size_t n);   /* true when the chain has the transaction, sent now or before */
    /* the confirmations of an output: -1 spent in a block or unknown, 0 in the mempool, n in the n-th block from the top; -2 when the chain
     * did not answer (never taken for spent: F would not cancel). A spend that is not in a block does not count: it can still leave the
     * mempools, and S hold the second transaction again */
    int (*confirmations)(void *ctx, const uint8_t txid[32], uint32_t vout);
    uint64_t (*height)(void *ctx);
    uint64_t (*feerate)(void *ctx);         /* satoshis per 1000 virtual bytes for a confirmation within 2 blocks; 0: no estimate */
    /* one output of a P2PKH script (a prize of the network file or of the program): 1 when it is unspent and spendable (a bitcoind: confirmed;
     * a light chain: not proven spent, also below its checkpoint), with its value in out; 0 when it is not; -1 when the chain cannot be
     * asked */
    int (*coin)(void *ctx, const uint8_t txid[32], uint32_t vout, const uint8_t spk[BTC_P2PKH_LEN], payout_coin *out);
    /* 1 when the chain is up to date (one that is behind reports coins that are not the chain's), else 0 with the reason; asked only once
     * the partner proved its point, so a stranger's hello makes this home ask its chain nothing */
    int (*ready)(void *ctx, char *why, size_t cap);
    bool light;                             /* servers, not the home's bitcoind: they may hide a coin, so a scan without one proves nothing */
    /* The transaction, in a block, that spends an output: 1 with it whole in raw (cap bytes, its length in *len); -1 when the chain does
     * not show one (it is unspent, or the chain cannot tell). NULL on a chain that never can: a bitcoind keeps no index of the spends, while a
     * light chain proves a spend by this very transaction. It tells a payout for sure (by_second in session.c). */
    int (*spender)(void *ctx, const uint8_t txid[32], uint32_t vout, uint8_t *raw, size_t cap, size_t *len);
} session_chain;

#define SESSION_PRIZE_MAX 16               /* the prize coins of a puzzle address (prize= of the network file, data/prizes.csv) */
#define SESSION_COINS_MAX 64                /* the coins of an address a session looks at */

/* The coins of a P2PKH script, for the session and for a sweep alike: the largest of a scan of it and, of the prize coins (at most
 * SESSION_PRIZE_MAX; their values are the chain's), those the scan did not list, each looked up alone (coin). The scan of a bitcoind fails
 * when the address holds thousands of coins of dust, and the servers of a light chain may all hide a coin from theirs: the prize coins
 * are found anyway. Into out (max entries, SESSION_PRIZE_MAX of them for the prize coins); returns how many. *unseen: what the
 * chain did not answer about (the scan, each prize coin): 0 when the coins are all it has of the script. */
int session_coins(const session_chain *ch, const uint8_t spk[BTC_P2PKH_LEN], const payout_coin *prize_coins, int nprize_coins, payout_coin *out,
                  int max, int *unseen);

/* The limit of failed signings of a home (docs/NETWORK.md 7.5). A bug of the two-party signer could leak a bit of a piece
 * through each signing that fails, so every run of pzsign counts as failed, in a file, before it starts, and is taken off once it gave valid
 * signatures; at max failures on the network in 30 days, point_max for one point of the home (with any partner, in total) or ever_max of
 * the home on the network (in total: the pieces of the points of one walk differ by sums of jumps anyone can compute, so what leaks of
 * one is known of all of them), there are no more signings. The file survives a restart and a crash in the middle of a run. Runs may
 * overlap: each counts on the network before it starts, so at most max of them run at once. */
typedef struct {
    pthread_mutex_t mu;                     /* the file */
    const char *path;                       /* lines "<hex of the network fp, or of a hash of it and a point or the home> <failures> [<since>]" */
    unsigned max, point_max, ever_max;
    unsigned pay_max, pay_ever_max;         /* payouts that did not pay (each spent a fee and a tiny coin of the prize): of one point of
                                             * the home, and of the home on the network, in 30 days */
} session_limit;

/* The payout of a pair, kept by the caller from one session of the pair to the next. A session that sees the prize paid sets paid_at and
 * first; a later session settles a second transaction that was in no block yet, then pays out whatever came to the address since (a new
 * payout, whose second, once signed, is what the record holds, paid_at 0 again). F whose signing of a first transaction failed keeps the
 * coin that transaction spends (watch): S gets the signatures first and may hold the transaction, and send it later; once the coin is
 * spent in a block, the try is counted as one of F's payouts that did not pay (session.c, watch_check). */
#define PAID_TX_MAX 600                     /* a second transaction: two signed P2PKH inputs and three outputs, about 430 bytes */
typedef struct {
    uint64_t paid_at;                       /* the height at which the prize was seen spent in a block, by second when it is known; 0: not seen */
    uint8_t first[32];                      /* the txid of the first transaction, whose output 0 the payout spent */
    uint8_t second[PAID_TX_MAX];            /* the second transaction, signed (second_len 0: not known here yet) */
    size_t second_len;
    uint8_t watch[36];                      /* the first input of a first transaction that the partner alone may hold signed: txid, then
                                             * vout little-endian (watching: there is one) */
    bool watching;
} session_paid;

typedef struct {
    const secp256k1_context *ctx;
    const record_net *net;
    uint8_t base[32];                       /* the start of the range, big-endian */
    uint8_t pubkey33[33];                   /* the key of the puzzle */
    bool solved;                            /* its private key is public (netfile.solved): an address without a coin holds no prize that
                                             * servers could hide, it is only empty */
    const secp256k1_keypair *identity;      /* of this home */
    record mine, theirs;                    /* the pair, as the alert gave it; the owner of theirs is the other end of the channel */
    uint8_t d[32];                          /* the distance of mine (d mod n, big-endian) */
    uint8_t coin_sec[32];                   /* the key of the tiny coin of this home for this session */
    uint8_t pay_spk[BTC_SPK_MAX];           /* the payout address of this home */
    size_t pay_len;
    uint64_t min_feerate, max_feerate;      /* the fee rate this home proposes is twice the estimate of its chain, within these (satoshis
                                             * per 1000 virtual bytes); the higher of the two homes is taken, and one above max ends the session */
    payout_coin prize_coins[SESSION_PRIZE_MAX];   /* the prize coins of the puzzle address: the prize= outpoints of the network file */
    int nprize_coins;
    const char *pzsign;                    /* the signer */
    const char *pzsign_log;                 /* where its messages go (NULL: where pzpeer's go) */
    session_limit *limit;                   /* NULL: no limit (tests) */
    const session_chan *chan;
    const session_chain *chain;
    int timeout_ms;                         /* the longest wait for one message of the partner */
    int poll_ms;                            /* how often the chain is asked while waiting for a block */
    int alive_ms;                           /* how often S_ALIVE goes to the partner while waiting for a block (0: every minute) */
    int block_ms;                           /* a wait for n blocks gives up after (n + 6) times this, if the chain stops (0: 20 minutes) */
    int cancel_blocks;                      /* the blocks F waits for the second transaction before it cancels (3) */
    session_paid *paid;                     /* the payout of the pair, read and written (NULL: not kept) */
    void (*say)(void *user, const char *line);   /* the steps that matter to the owner, one short line each (NULL: none) */
    void (*on_paid)(void *user, const session_paid *p);   /* the record of the payout changed (paid_at, first, second, the coin watched):
                                                           * to keep it (NULL: none) */
    bool (*on_proved)(void *user);          /* the partner proved its distance, so it holds the other piece of the key; false ends the
                                             * session: this home's point has its pair with another identity already (NULL: none) */
    void *user;
} session_cfg;

/* How a session ended. SESSION_EMPTY: no coin worth a payout is at the puzzle address, and none is hidden (the prize was taken, as the
 * home's bitcoind shows; or the puzzle is solved): nothing was signed, and no later session finds more. */
typedef enum { SESSION_PAID, SESSION_CANCELLED, SESSION_FAILED, SESSION_EMPTY } session_result;

/* Runs the session. why gets the reason of a failure, or what happened. A session of a pair paid before (paid->paid_at set) that finds
 * nothing a payout takes at the address gives SESSION_PAID. */
session_result session_run(const session_cfg *cfg, char *why, size_t whylen);

#endif
