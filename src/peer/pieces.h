/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* SPDX-FileCopyrightText: 2026 Leonardo Boulay */
/* pieces.h - the two pieces of the key that a coincidence gives (docs/NETWORK.md 7.5, step 2). Two records on the same x, of different
 * owners and types: t0*x + d0 = t1*x + d1, so the key base + x is x0 + x1 with
 *     x0 = base - d0/D,  x1 = d1/D,  D = t0 - t1 (1 or 2 in absolute value), mod n,
 * party 0 being the owner with the smaller identity. Each home computes its piece from its own distance only; the public piece of either
 * home follows from public data (d_i*G = R - t_i*Q'), so each side knows in advance the point the other must show. */
#ifndef PZPEER_PIECES_H
#define PZPEER_PIECES_H

#include "record.h"

/* The pair in the order of the parties; false when the records are not a useful coincidence (another x, the same owner or the same type). */
bool pieces_order(const record *a, const record *b, record pair[2]);
/* The public piece X_who of a pair (ordered). base32: the start of the range, big-endian. */
bool pieces_public(const secp256k1_context *ctx, const record_net *net, const uint8_t base32[32], const record pair[2], int who,
                   secp256k1_pubkey *out);
/* The secret piece of party `me` from its distance d (d mod n, big-endian, of its record of the pair), checked against its public piece. */
bool pieces_secret(const secp256k1_context *ctx, const record_net *net, const uint8_t base32[32], const record pair[2], int me,
                   const uint8_t d[32], uint8_t piece[32]);
/* eid, the id of a pair: SHA256("pznet1/eid" || F || record 0 || record 1), their zero bits set to 0. Its first 8 hex digits are the
 * pair tag that the terminal shows ("pair 1a2b3c4d") and that a published piece carries. */
void pieces_eid(const record_net *net, const record pair[2], uint8_t eid[32]);
/* F, the party whose tiny coin goes into the second transaction: the last bit of SHA256("pznet1/first" || F || x || the two types, the
 * smaller first) picks the record of the smaller type (0) or of the larger (1). The point and the types come from the walks, so neither
 * home can choose its part: a new identity changes the order of the parties and the id of the session, not this. */
int pieces_party_f(const record_net *net, const record pair[2]);

/* ---- a piece published (pzpeer piece), and the key from the two pieces of a pair (pzpeer key) ---- */

/* The line by which a home publishes its piece of the key of a pair, self-contained:
 *     pzpiece1:<the public key of the puzzle, 66 hex digits>:<the first 8 hex digits of the id of the pair>:<the piece, 64 hex digits>
 * The key is the sum of the pieces of the two homes modulo the order n of the curve, and its public key is the one in the lines. */
#define PIECES_LINE_MAX 150        /* its 149 characters and the 0 */
typedef struct {
    uint8_t pubkey33[33], pair[4], piece[32];
} pieces_line;

void pieces_line_write(const uint8_t pubkey33[33], const uint8_t eid[32], const uint8_t piece[32], char out[PIECES_LINE_MAX]);
/* The line in text, which may hold other words around it: false when there is none, or it is not whole (a digit missing or too many, a
 * public key that is no point, a piece that is no scalar from 1 to n - 1). */
bool pieces_line_read(const secp256k1_context *ctx, const char *text, pieces_line *out);
/* The key from two lines, into key: PIECES_KEY, or why they do not make it, the closest to a key first. */
enum { PIECES_KEY, PIECES_WRONG, PIECES_SAME, PIECES_OTHER_PAIR, PIECES_OTHER_PUZZLE };
int pieces_join(const secp256k1_context *ctx, const pieces_line *a, const pieces_line *b, uint8_t key[32]);

#endif
