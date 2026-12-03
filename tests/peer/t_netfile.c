/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* SPDX-FileCopyrightText: 2026 Leonardo Boulay */
/* t_netfile.c - the network file: its values, a fingerprint that does not change with the layout of the file nor with its optional lines
 * and changes with every defining line, and the files that are refused. */
#include "peertest.h"
#include "netfile.h"
#include <pzcore/address.h>
#include <pzcore/hash.h>

static const char BODY[] =
    "# a test network\n"
    "net=t1\npuzzle=0\n"
    "pubkey=0279be667ef9dcbbac55a06295ce870b07029bfcdb2dce28d959f2815b16f81798\n"
    "range=1000:ffff\njumpseed=00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff\n"
    "schema=net-06\ndpbits=8\nchain=regtest\n";

/* BODY with `from` replaced by `to`, and `more` after it */
static bool variant(const char *from, const char *to, const char *more, netfile *nf)
{
    char text[2048], err[200];
    const char *at = from ? strstr(BODY, from) : NULL;
    if (at) snprintf(text, sizeof text, "%.*s%s%s%s", (int)(at - BODY), BODY, to, at + strlen(from), more);
    else snprintf(text, sizeof text, "%s%s", BODY, more);
    return netfile_parse(text, nf, err, sizeof err);
}

int main(void)
{
    netfile a, b;
    CHECK(variant(NULL, NULL, "", &a) && !strcmp(a.net, "t1") && a.dpbits == 8 && !strcmp(a.chain, "regtest") && a.opts_len == 0);
    /* another layout and other optional lines: the same network */
    CHECK(variant("net=t1\npuzzle=0\n", "  puzzle = 0   # zero\r\n\n net=t1\n", "entry=127.0.0.1:9735\nelectrum=h:1\nentry=b:2\n", &b));
    CHECK(!memcmp(a.fp, b.fp, 32) && !strcmp(b.opts, "electrum=h:1\nentry=127.0.0.1:9735\nentry=b:2"));
    /* every defining line counts */
    static const char *const CHANGES[][2] = {{"net=t1", "net=t2"}, {"puzzle=0", "puzzle=1"}, {"range=1000", "range=1001"}, {"dpbits=8", "dpbits=9"},
                                             {"jumpseed=00", "jumpseed=01"}, {"chain=regtest", "chain=signet"}, {"pubkey=0279", "pubkey=0379"}};
    for (size_t i = 0; i < sizeof CHANGES / sizeof *CHANGES; i++) CHECK(variant(CHANGES[i][0], CHANGES[i][1], "", &b) && memcmp(a.fp, b.fp, 32));
    /* refused */
    static const char *const BAD[][2] = {{"net=t1\n", ""}, {"net=t1", "net=T1"}, {"dpbits=8", "dpbits=7"}, {"dpbits=8", "dpbits=61"},
                                         {"schema=net-06", "schema=net-05"}, {"chain=regtest", "chain=moon"}, {"range=1000:ffff", "range=ffff:1000"},
                                         {"range=1000", "range=0"}, {"pubkey=02", "pubkey=05"}, {"puzzle=0", "puzzle=257"}, {"jumpseed=00", "jumpseed=0"}};
    for (size_t i = 0; i < sizeof BAD / sizeof *BAD; i++) CHECK(!variant(BAD[i][0], BAD[i][1], "", &b));
    CHECK(!variant(NULL, NULL, "net=t1\n", &b) && !variant(NULL, NULL, "color=red\n", &b) && !variant(NULL, NULL, "no equal sign\n", &b));
    CHECK(!variant(NULL, NULL, "sig=00:00\n", &b));            /* files are not signed */
    /* the networks written in the program: puzzle 140 (its public key, its range, the jump seed from the key, 25 zero bits, the main
     * chain), the first open puzzle by default, and none for a puzzle without a public key */
    char err[200];
    uint8_t m[12 + 33] = "pznet1/jumps", seed[32];
    static const char P140[] = "031f6a332d3c5c4f2de2378c012f429cd109ba07d69690c6c701b6bb87860d6640";
    for (int i = 0; i < 33; i++) sscanf(P140 + 2 * i, "%2hhx", &m[12 + i]);
    pz_sha256(m, sizeof m, seed);
    CHECK(netfile_puzzle(140, &a, err, sizeof err) && !strcmp(a.net, "p140") && a.puzzle == 140 && a.dpbits == 25 && !strcmp(a.chain, "main") &&
          !memcmp(a.pubkey33, m + 12, 33) && !memcmp(a.jumpseed, seed, 32) && a.start.w[2] == 1ull << 11 && a.end.w[2] == (1ull << 12) - 1);
    CHECK(netfile_puzzle(0, &b, err, sizeof err) && b.puzzle == 140 && !memcmp(a.fp, b.fp, 32));
    /* the coins the creator put at its address as its prize= lines (data/prizes.csv), the three of them and nothing else (before, also
     * what strangers had sent there when the table was made); they are no part of the fingerprint */
    char line[NETFILE_LINE_MAX];
    static const char *const CREATOR[3] = {"08389f34c98c606322740c0be6a7125d9860bb8d5cb182c02f98461e5fa6cd15:139:14000000",
                                           "12f34b58b04dfb0233ce889f674781c0e0c7ba95482cca469125af41a78d13b3:64:1260000000",
                                           "5d45587cfd1d5b0fb826805541da7d94c61fe432259e68ee26f4a04544384164:88:126000000"};
    int found = 0, lines = 0;
    for (; netfile_opt(&a, "prize", lines, line, sizeof line); lines++)
        for (int k = 0; k < 3; k++) found += !strcmp(line, CREATOR[k]);
    CHECK(found == 3 && lines == 3);
    char t140[600], lo[PZ_U256_HEX_BUF], hi[PZ_U256_HEX_BUF];
    snprintf(t140, sizeof t140, "net=p140\npuzzle=140\npubkey=%s\nrange=%s:%s\njumpseed=", P140, pz_u256_to_hex(&a.start, lo), pz_u256_to_hex(&a.end, hi));
    for (int i = 0; i < 32; i++) snprintf(t140 + strlen(t140), sizeof t140 - strlen(t140), "%02x", seed[i]);
    strcat(t140, "\nschema=net-06\ndpbits=25\nchain=main\n");
    CHECK(netfile_parse(t140, &b, err, sizeof err) && !memcmp(a.fp, b.fp, 32) && !netfile_opt(&b, "prize", 0, line, sizeof line));
    for (int n = 145; n <= 160; n += 5)
        CHECK(netfile_puzzle(n, &b, err, sizeof err) && netfile_opt(&b, "prize", 2, line, sizeof line) && !netfile_opt(&b, "prize", 3, line, sizeof line));
    CHECK(netfile_puzzle(145, &b, err, sizeof err) && b.dpbits == 28 && memcmp(a.fp, b.fp, 32));
    CHECK(!netfile_puzzle(161, &b, err, sizeof err));
    /* a solved puzzle, whose key is public: a home would search for nothing, so its network, made as that of an open one, is given only
     * to who asks for it (--allow-solved). A file with such a key is that network too */
    CHECK(!netfile_get(NULL, 135, false, &b, err, sizeof err) && strstr(err, "solved") && strstr(err, "--allow-solved"));
    CHECK(netfile_get(NULL, 135, true, &b, err, sizeof err) && b.solved == 135 && !strcmp(b.net, "p135") && b.dpbits == 45 && !strcmp(b.chain, "main"));
    CHECK(netfile_get(NULL, 140, false, &b, err, sizeof err) && !b.solved);
    CHECK(variant(NULL, NULL, "", &b) && b.solved == 1 && variant("pubkey=0279", "pubkey=0379", "", &b) && !b.solved);   /* BODY: the key 1 */
    /* puzzle 71, without a public key: a linear network, of its address and blocks of 2^44 keys (and the three coins of the creator at
     * its address) */
    uint8_t h71[20];
    CHECK(netfile_puzzle(71, &b, err, sizeof err) && b.linear && b.blockbits == 44 && !strcmp(b.net, "p71") && !strcmp(b.chain, "main") &&
          pz_address_to_hash160(b.address, h71) && !memcmp(b.h160, h71, 20) && b.start.w[1] == 1ull << 6 && b.end.w[1] == (1ull << 7) - 1 &&
          netfile_opt(&b, "prize", 2, line, sizeof line) && !netfile_opt(&b, "prize", 3, line, sizeof line));
    /* a linear file: the address must be of its chain, blockbits a size a claim can prove, and no key of the kangaroo */
    static const char LIN[] = "net=lin\npuzzle=0\naddress=mmF9pY4RGQVXonKpcvvYPxkEgs42C3iSRz\nrange=1000:ffff\nblockbits=36\nchain=regtest\n";
    char t[600];
    CHECK(netfile_parse(LIN, &a, err, sizeof err) && a.linear && a.blockbits == 36);
    snprintf(t, sizeof t, "%sdpbits=20\n", LIN);
    CHECK(!netfile_parse(t, &b, err, sizeof err) && strstr(err, "does not take"));
    CHECK(!netfile_parse("net=lin\npuzzle=0\naddress=mmF9pY4RGQVXonKpcvvYPxkEgs42C3iSRz\nrange=1000:ffff\nblockbits=40\nchain=regtest\n", &b, err, sizeof err));
    CHECK(!netfile_parse("net=lin\npuzzle=0\naddress=mmF9pY4RGQVXonKpcvvYPxkEgs42C3iSRz\nrange=1000:ffff\nblockbits=36\nchain=main\n", &b, err, sizeof err));
    CHECK(!netfile_parse("net=lin\npuzzle=0\naddress=mmF9pY4RGQVXonKpcvvYPxkEgs42C3iSRz\nrange=1000:ffff\nchain=regtest\n", &b, err, sizeof err));
    TEST_DONE("t_netfile");
}
