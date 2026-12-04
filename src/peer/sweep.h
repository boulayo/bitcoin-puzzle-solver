/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* SPDX-FileCopyrightText: 2026 Leonardo Boulay */
/* sweep.h - pzpeer sweep: the transaction that moves the coins of a key found by a linear search to an address of the finder. It is made
 * and signed here and sent nowhere: until it is spent, nobody knows the public key of such an address, and a transaction that waits in
 * the public mempool shows it to everyone. The range of the key is small, so a program finds the private key from the public one in
 * seconds and replaces the transaction with its own. The finder gives the transaction straight to a mining pool that accepts private
 * transactions; pzpeer only prints it. */
#ifndef PZPEER_SWEEP_H
#define PZPEER_SWEEP_H

#include "session.h"

/* the folder of the block headers of pzpeer sweep and pzpeer netcheck --chain, which have no home: fetched once, then only the new ones */
#define HEADERS_DIR "pzchain"

#define SWEEP_MAX_IN ((100000 - 100) / BTC_P2PKH_IN_SIZE)   /* the P2PKH inputs a standard transaction holds (100 000 virtual bytes): 675 */

typedef struct {
    uint64_t rate;                 /* in: satoshis per 1000 virtual bytes, 0 for twice the estimate of the chain, 50 to 1000 sat/vB; out: used */
    uint64_t total, fee, cut;      /* out: the satoshis of the coins taken, the fee, the share of the author */
    int listed, taken;             /* out: the coins of the address the chain showed, and those taken */
    bool nothing;                  /* out: the chain answered, and the address holds no coin, or none that pays the fee */
    uint8_t *raw;                  /* out: the transaction, signed, len bytes (malloc'd: the caller frees it) */
    size_t len;
} sweep_info;

/* The confirmed coins of the key to the script to (session_coins: a scan of its address and the prize coins, the prize= of a network
 * file or of the puzzle database), all at once: a transaction that spends a part of them shows the public key, and whoever is first
 * takes the rest. Every coin worth more than the fee of its own input (the address of a puzzle collects dozens of coins of dust), as many
 * as a standard transaction holds, less a fee that passes at once. With author, the share of the author of what the fee leaves goes to
 * its script (payout_author). NULL, or why there is no transaction: also when the chain did not answer about the address or about a
 * prize coin (the scan of a bitcoind failed, a server hid a coin, or listed one that no server proves, chain_spv.must_prove). */
const char *sweep_tx(const session_chain *ch, const uint8_t sec[32], const payout_coin *prize_coins, int nprize_coins, const uint8_t *to,
                     size_t to_len, const payout_terms *author, sweep_info *info);

/* The pool --private gives the transaction to: MARA's Slipstream, which mines it without showing it in the public mempool. Its interface
 * is not documented by MARA: this is the one its own page and the programs of others use. */
#define SWEEP_POOL "https://slipstream.mara.com/api/transactions"

/* pzpeer sweep --to ADDRESS [options] (pzpeer sweep --help lists them); the key (64 hex digits) is read from standard input, never from
 * the command line, where the list of processes would show it. Without --private or --pool the transaction is printed and NOT sent; with
 * them it goes to that pool only, never to the public network. On the main chain the prize coins are those of the puzzle database for
 * the address of the key (an open puzzle). */
int sweep_main(int argc, char **argv);

#endif
