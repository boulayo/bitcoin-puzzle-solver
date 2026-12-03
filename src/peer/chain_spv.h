/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* SPDX-FileCopyrightText: 2026 Leonardo Boulay */
/* chain_spv.h - the chain of a session (session_chain) without a node of one's own (docs/NETWORK.md 8.2): several Electrum servers, none
 * of them trusted. The headers they give are kept only with their proof of work (spv.h), and from the built-in checkpoint only as a chain
 * with the work of the real one (min_work); a coin counts only with the transaction that made it and its Merkle proof; a coin is spent
 * only when a server shows the transaction that spends it, confirmed, with its proof: a spend in a mempool counts for nothing (a server
 * could show one that was never sent). What a lying server can still do is hide things: a delay, never a wrong payment. */
#ifndef PZPEER_CHAIN_SPV_H
#define PZPEER_CHAIN_SPV_H

#include "electrum.h"
#include "session.h"
#include "spv.h"
#include <pthread.h>

#define CHAIN_SPV_SERVERS 8

typedef struct {
    btc_chain chain;
    const char *servers[CHAIN_SPV_SERVERS];   /* "host:port" */
    int nservers;
    electrum conn[CHAIN_SPV_SERVERS];         /* the connections, kept from one operation to the next */
    int64_t retry[CHAIN_SPV_SERVERS];         /* a server that did not answer is left alone until this time */
    pthread_mutex_t io;                       /* one operation at a time on them */
    spv_chain headers;
    pthread_mutex_t mu;                       /* the headers: sessions share them */
    const char *headers_path;                 /* where they are kept between runs (NULL: nowhere) */
    int timeout_ms;                           /* of one call to a server; 0: 10000 */
    int op_ms;                                /* the time of the calls of one server in one operation, its headers included; 0: 60000 */
    int tip_ms;                               /* the height is asked of the servers at most this often, in ms (0: at every call;
                                               * chain_spv_init sets ten seconds but on regtest); any operation asks it too */
    int64_t synced;                           /* when it was asked last (mu) */
    struct spv_spends *spends;                /* the inputs of the transactions looked into for a spend (made at the first; io) */
    unsigned max_tip_age;                     /* a chain whose last block is older than this many seconds is not ready (0: any;
                                               * chain_spv_init sets six hours but on regtest) */
    unsigned min_work;                        /* with less than 2^min_work hashes of work in its headers the chain is not ready, and
                                               * gives way to a server's own from the checkpoint that holds more: headers a liar
                                               * gave first (0: any; chain_spv_init sets it from the built-in checkpoint down) */
    uint64_t whole;                           /* for a sweep, the least value of a coin it takes, and coins is -1 when a server lists
                                               * one that no server proves (a sweep that left it would show the public key to whoever
                                               * takes it); 0 for sessions, which one lying server would stop so */
    char unproven[300];                       /* that coin and the server that lists it (io) */
} chain_spv;

/* The light chain of a home, of pzpeer sweep and of pzpeer netcheck --chain. On the main chain, no servers (nservers 0) are the built-in
 * ones and no checkpoint (cp_hash NULL) is the built-in one (chain_spv_defaults); elsewhere cp_hash NULL is the genesis block (cp_height 0).
 * False for a checkpoint of the main chain that is not on a period boundary, or no server. */
bool chain_spv_init(chain_spv *c, btc_chain chain, uint64_t cp_height, const uint8_t *cp_hash, const char *const *servers, int nservers,
                    const char *headers_path);
/* What a network of the main chain uses when nothing else is given: public Electrum servers that take plain TCP, of different operators
 * (from the list the Electrum wallet ships; none is trusted), into servers (CHAIN_SPV_SERVERS entries; NULL: not wanted), and the block the
 * headers start from, the first of a difficulty period, below every coin of the puzzles. The number of servers. */
int chain_spv_defaults(const char **servers, uint64_t *cp_height, uint8_t cp_hash[32]);
void chain_spv_free(chain_spv *c);
session_chain chain_spv_iface(chain_spv *c);
/* Brings the headers up to what the servers have, in as many operations as bring some (the first sync from the built-in checkpoint is
 * about 640 000 headers, minutes). 1: ready; 0: not now (no server answers, or the chain they give ends too long ago), with the reason in
 * why. */
int chain_spv_ready(chain_spv *c, char *why, size_t cap);

#endif
