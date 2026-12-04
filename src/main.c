/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* main.c - pzsolve command line interface. */
#include "run.h"
#include "cmd.h"
#include "selftest.h"
#include "doctor.h"
#include "kangaroo.h"
#include "bsgs.h"
#include "platform.h"
#include "envopts.h"
#include "cmd_encrypt.h"
#include <getopt.h>
#include <errno.h>
#include <stdarg.h>

/* The help texts are written as they are printed, 79 columns at most (a line that fills the 80th wraps on some terminals); on a
 * narrower terminal help_print wraps them, each description under its own column. */

/* The legal notice that `pzsolve version` prints and that a version derived from this one has to keep (NOTICE, additional terms under
 * section 7 of the AGPL). */
static const char legal_notice[] =
"Copyright (C) 2026 Leonardo Boulay\n"
"License: GNU AGPL version 3 or later, with the additional terms of the NOTICE\n"
"file (section 7 of the AGPL).\n"
"This is free software: you may use, study, change and share it under those\n"
"terms. There is NO WARRANTY.\n"
"Source code and NOTICE: https://github.com/boulayo/bitcoin-puzzle-solver\n";

static void help_print(FILE *f, const char *text) { pz_fputs_wrap(f, text, PZ_LINE_MAX, -1); }

static const char main_text[] =
"pzsolve " PZ_VERSION " - a solver for the Bitcoin Puzzle\n"
"\n"
"USAGE\n"
"  pzsolve <command> [options]\n"
"  pzsolve help <command>    the options of a command\n"
"\n"
"COMMANDS\n"
"  hunt             start or resume a search campaign\n"
"  info             the report of a campaign\n"
"  list             the campaigns of a folder: state, progress, speed, time left\n"
"  where            when a linear or BSGS campaign reaches a key\n"
"  merge            add the points of other computers to a kangaroo campaign\n"
"  split            divide the --part shares among computers by their speeds\n"
"  puzzle           a puzzle: its data and the effort to solve it\n"
"  puzzles          the 160 puzzles: status, public key, address, effort\n"
"  encrypt-keygen   make the public key a campaign encrypts its key to\n"
"  decrypt-key      decrypt the key that a campaign found and encrypted\n"
"  devices          the CPU, its engines, the RAM and the GPUs\n"
"  selftest         the built-in correctness checks\n"
"  bench            the speed of the CPU and GPU engines\n"
"  doctor           check the program, the machine and the campaigns\n"
"  kstat            the cost of the kangaroo, measured on random keys\n"
"  version          the version and the license\n"
"\n"
"EXAMPLES\n"
"  pzsolve puzzles --open                 the open puzzles\n"
"  pzsolve hunt -p 71                     start or resume puzzle 71\n"
"  pzsolve hunt -r 8000:ffff -a ADDRESS   your own range and target\n"
"  pzsolve list                           the state of every campaign\n"
"\n"
"Free software (GNU AGPL 3 or later), no warranty: 'pzsolve version'.\n";

static const char hunt_text[] =
"pzsolve hunt - start or resume a search campaign\n"
"\n"
"USAGE\n"
"  pzsolve hunt (-p N | -r START:END) [-a ADDRESS | -k PUBKEY] [options]\n"
"\n"
"The same command resumes the campaign. docs/USAGE.md explains every option.\n"
"\n"
"TARGET\n"
"  -p, --puzzle N          puzzle 1..256: its range, its address and, if known,\n"
"                          its public key\n"
"  -r, --range S:E         the keys from S to E, in hexadecimal; with -p, the\n"
"                          target of the puzzle in this range. The linear search\n"
"                          scans exactly these keys; the kangaroo and BSGS also\n"
"                          find a key that lies a little outside them\n"
"      --step STEP         only the keys S, S + STEP, S + 2*STEP, ... of the\n"
"                          range (hexadecimal)\n"
"  -a, --address ADDR      the address to find: \"1...\" or \"bc1q...\"\n"
"  -k, --pubkey HEX        the public key of the target, 66 or 130 hex digits:\n"
"                          the kangaroo and BSGS need it\n"
"\n"
"CAMPAIGN\n"
"  -c, --campaign NAME     the name of the campaign [pN for -p N alone, else\n"
"                          made from the range and the target]\n"
"  -d, --dir DIR           folder of the campaigns [./campaigns]\n"
"  -s, --seed SEED         the seed: 64 hex digits, or any text [random]\n"
"      --seed-file FILE    read the seed from the first line of FILE; \"-\": from\n"
"                          standard input, without echo\n"
"\n"
"METHOD\n"
"  -m, --mode M            auto, linear, kangaroo or bsgs [auto: linear without\n"
"                          a public key, else kangaroo or bsgs]\n"
"\n"
"RESOURCES\n"
"  -t, --threads N         CPU threads [all]\n"
"      --no-cpu            do not use the CPU\n"
"      --no-gpu            do not use the GPUs\n"
"      --gpu LIST          only these GPUs: indices of 'devices', with commas\n"
"      --limit X           use X% of the CPU threads and of the GPUs, 1..99\n"
"      --mem GIB           kangaroo, bsgs: the RAM limit of the table, in GiB\n"
"                          [kangaroo: 40% of the free RAM; bsgs: 70%]\n"
"      --keep-awake        Windows, macOS: do not sleep while the campaign runs\n"
"      --stop-with-input   stop and save when standard input ends\n"
"\n"
"SEVERAL COMPUTERS (the same -s on all of them)\n"
"      --part Q/T          linear: scan share Q of T, counted from 0; several\n"
"                          shares: 0,1/4 or 0-6/9\n"
"      --node N            kangaroo: the number of this computer, 0..65535 [0];\n"
"                          'merge' joins the points of the computers\n"
"\n"
"ENCRYPTING THE KEY (rented computers)\n"
"      --encrypt-pubkey HEX  encrypt the key that is found to this public key,\n"
"                            made by 'encrypt-keygen': the screen and FOUND.txt\n"
"                            get only the encrypted line\n"
"      --encrypt-password    the same, with the public key made from a password\n"
"                            typed now\n"
"      --on-found COMMAND    run COMMAND with the shell when the key is found\n"
"\n"
"DISPLAY\n"
"      --ui U              auto, full (a panel), line (one line) or log (one\n"
"                          line per minute) [auto: full on a terminal]\n"
"  -q, --quiet             only warnings, errors and the result\n"
"  -v, --verbose           more messages\n"
"\n"
"ADVANCED\n"
"      --near              linear: write the near misses to near.txt\n"
"      --block-bits B      linear: blocks of 2^B keys, 20..40 [from the range]\n"
"      --dp-bits B         kangaroo: zero bits of a distinguished point, 0..60\n"
"                          [0: chosen by the program]\n"
"      --table FILE        bsgs: read the table of baby steps from FILE; if\n"
"                          there is none, build it and save it there\n"
"      --baby-steps N      bsgs: baby steps of a new table [from the range and\n"
"                          the RAM]\n"
"      --retune            measure again the best mix of CPU threads and GPUs\n"
"      --jump-seed HEX     for the shared network (docs/NETWORK.md): the public\n"
"                          seed of the jumps; pzpeer sets it\n"
"      --start-key FILE    with --jump-seed: the file of the secret key of the\n"
"                          starting points\n"
"\n"
"ENVIRONMENT\n"
"  PZ_ISA, PZ_GPU_API, PZ_NO_PROFILE and others: docs/USAGE.md, section 7.10\n"
"\n"
"EXIT STATUS\n"
"  0      the key was found, now or by an earlier run: it is in FOUND.txt\n"
"  1      the whole range, or the whole --part, was searched without the key\n"
"  2      an error\n"
"  130    interrupted (Ctrl-C, SIGTERM, a closed terminal): the state is saved\n";

static const char bench_text[] =
"pzsolve bench - the speed of the CPU and GPU engines\n"
"\n"
"USAGE\n"
"  pzsolve bench [--gpu-only] [--retune]\n"
"  pzsolve bench --together [--linear] [-t N] [--gpu LIST]\n"
"  pzsolve bench --variants [--turns N] [--retune]\n"
"\n"
"Without options: every CPU engine, the kangaroo, BSGS and the GPUs.\n"
"\n"
"OPTIONS\n"
"      --gpu-only          only the GPUs\n"
"      --retune            choose the variant of the GPU kernels again; with\n"
"                          --variants, save what its tables choose\n"
"      --together          CPU and GPUs together as in a campaign, with several\n"
"                          numbers of CPU threads and each slower GPU off in\n"
"                          turn: the best mix\n"
"      --linear            with --together: the linear search instead of the\n"
"                          kangaroo\n"
"  -t, --threads N         with --together: only N CPU threads\n"
"      --gpu LIST          with --together: only these GPUs, as in hunt\n"
"      --variants          every variant of the kernels of each GPU, in turns\n"
"      --turns N           with --variants: N turns, 1..9 [3]\n";

static const char info_text[] =
"pzsolve info - the report of a campaign\n"
"\n"
"USAGE\n"
"  pzsolve info (-c NAME | -p N) [-d DIR]\n"
"\n"
"OPTIONS\n"
"  -c, --campaign NAME     the campaign\n"
"  -p, --puzzle N          the campaign of puzzle N, named pN\n"
"  -d, --dir DIR           folder of the campaigns [./campaigns]\n";

static const char list_text[] =
"pzsolve list - the campaigns of a folder: state, progress, speed, time left\n"
"\n"
"USAGE\n"
"  pzsolve list [-d DIR]\n"
"\n"
"OPTIONS\n"
"  -d, --dir DIR           folder of the campaigns [./campaigns]\n";

static const char where_text[] =
"pzsolve where - when a linear or BSGS campaign reaches a key\n"
"\n"
"USAGE\n"
"  pzsolve where (-c NAME | -p N) --key HEX [-d DIR]\n"
"\n"
"OPTIONS\n"
"  -c, --campaign NAME     the campaign\n"
"  -p, --puzzle N          the campaign of puzzle N, named pN\n"
"      --key HEX           the private key, in hexadecimal\n"
"  -d, --dir DIR           folder of the campaigns [./campaigns]\n";

static const char merge_text[] =
"pzsolve merge - add the points of other computers to a kangaroo campaign\n"
"\n"
"USAGE\n"
"  pzsolve merge (-c NAME | -p N) -f PATH [-f PATH ...] [options]\n"
"\n"
"OPTIONS\n"
"  -c, --campaign NAME     the campaign; it must not be running\n"
"  -p, --puzzle N          the campaign of puzzle N, named pN\n"
"  -f, --file PATH         the dp.bin of another computer, or its campaign\n"
"                          folder; up to 16\n"
"  -d, --dir DIR           folder of the campaigns [./campaigns]\n"
"      --mem GIB           the RAM limit of the table of points, in GiB [as in\n"
"                          hunt]\n"
"  -q, --quiet             fewer messages\n"
"      --encrypt-pubkey HEX, --encrypt-password, --on-found COMMAND\n"
"                          as in hunt\n"
"\n"
"EXIT STATUS\n"
"  0      the files were merged, or the key was found\n"
"  2      a file could not be merged, or another error\n";

static const char split_text[] =
"pzsolve split - divide the --part shares among computers by their speeds\n"
"\n"
"USAGE\n"
"  pzsolve split SPEED SPEED [SPEED ...]\n"
"\n"
"ARGUMENTS\n"
"  SPEED    the keys per second of a computer: a number, also with k, M, G or T\n"
"           (800M, 1.5G); 2 to 64 computers\n";

static const char doctor_text[] =
"pzsolve doctor - check the program, the machine and the campaigns\n"
"\n"
"USAGE\n"
"  pzsolve doctor [-d DIR]\n"
"\n"
"OPTIONS\n"
"  -d, --dir DIR           folder of the campaigns [./campaigns]\n";

static const char puzzle_text[] =
"pzsolve puzzle - a puzzle: its data and the effort to solve it\n"
"\n"
"USAGE\n"
"  pzsolve puzzle N [--rate SPEED]\n"
"\n"
"OPTIONS\n"
"      --rate SPEED        the speed for the times, in keys per second: a\n"
"                          number, also with k, M, G or T (800M, 1.5G) [measured\n"
"                          on the CPU of this machine]\n";

static const char puzzles_text[] =
"pzsolve puzzles - the 160 puzzles: status, public key, address, effort\n"
"\n"
"USAGE\n"
"  pzsolve puzzles [--open | --solved] [--pubkey]\n"
"\n"
"OPTIONS\n"
"      --open              only the open puzzles\n"
"      --solved            only the solved puzzles\n"
"      --pubkey            only the puzzles with a known public key\n";

static const char devices_text[] =
"pzsolve devices - the CPU, its engines, the RAM and the GPUs\n"
"\n"
"USAGE\n"
"  pzsolve devices\n";

static const char selftest_text[] =
"pzsolve selftest - the built-in correctness checks: the CPU engines, the\n"
"kangaroo, BSGS and the GPUs\n"
"\n"
"USAGE\n"
"  pzsolve selftest\n";

static const char kstat_text[] =
"pzsolve kstat - the cost of the kangaroo, measured on random keys\n"
"\n"
"USAGE\n"
"  pzsolve kstat [net] BITS TRIALS [THREADS [R [DP]]]\n"
"\n"
"ARGUMENTS\n"
"  net        the walk of the shared network (docs/NETWORK.md)\n"
"  BITS       ranges of 2^BITS keys, 4..64\n"
"  TRIALS     the keys to find\n"
"  THREADS    CPU threads [1]\n"
"  R          the jumps of the table, a power of 2 up to 256 [256]; with R, a\n"
"             walker that finds no distinguished point is not restarted\n"
"  DP         zero bits of a distinguished point, 0..40 [0: chosen]\n";

static const char encrypt_keygen_text[] =
"pzsolve encrypt-keygen - make the public key a campaign encrypts its key to\n"
"\n"
"USAGE\n"
"  pzsolve encrypt-keygen [--random]\n"
"\n"
"Run it on a computer you trust. It asks for a password, twice, and prints\n"
"the public key for 'hunt --encrypt-pubkey'; 'decrypt-key' asks for the same\n"
"password. Nothing is written to disk. Without a terminal, the password is\n"
"the first line of standard input.\n"
"\n"
"Whoever has the public key can try passwords against it: use 7 random words\n"
"or 20 random characters. A lost password is a lost key.\n"
"\n"
"OPTIONS\n"
"      --random            no password: make a random private key and print it\n"
"                          too; 'decrypt-key --raw-key' asks for it\n";

static const char decrypt_key_text[] =
"pzsolve decrypt-key - decrypt the key that a campaign found and encrypted\n"
"\n"
"USAGE\n"
"  pzsolve decrypt-key [--raw-key] [--address ADDRESS] [FILE | -]\n"
"\n"
"Takes the first 'PZENC1:...' line of FILE, asks for the password and prints\n"
"the key (hex and WIF) and its addresses. Without FILE it reads FOUND.txt of\n"
"the current folder or, if there is none, standard input; '-' is standard\n"
"input. With an 'address:' line in the text (FOUND.txt has one) or with\n"
"--address, it checks that the key is the key of that address.\n"
"\n"
"OPTIONS\n"
"      --raw-key           ask for the private key that 'encrypt-keygen\n"
"                          --random' printed, not for a password\n"
"      --address ADDRESS   the address the key must be the key of\n"
"\n"
"EXIT STATUS\n"
"  0      the key was decrypted and, if an address was given, is its key\n"
"  1      a wrong password or key, or the key of another address\n"
"  2      no usable input\n";

static const char version_text[] =
"pzsolve version - the version and the license\n"
"\n"
"USAGE\n"
"  pzsolve version\n";

static const struct { const char *cmd, *text; } help_texts[] = {
    {"hunt", hunt_text}, {"info", info_text}, {"list", list_text}, {"where", where_text}, {"merge", merge_text}, {"split", split_text},
    {"puzzle", puzzle_text}, {"puzzles", puzzles_text}, {"encrypt-keygen", encrypt_keygen_text}, {"decrypt-key", decrypt_key_text},
    {"devices", devices_text}, {"selftest", selftest_text}, {"bench", bench_text}, {"doctor", doctor_text}, {"kstat", kstat_text},
    {"version", version_text},
};

/* The help text of a command (NULL: the general one); NULL when there is no such command. */
static const char *help_text(const char *topic)
{
    if (!topic) return main_text;
    for (size_t i = 0; i < sizeof help_texts / sizeof *help_texts; i++)
        if (!strcmp(topic, help_texts[i].cmd)) return help_texts[i].text;
    return NULL;
}

/* The help of a command: "pzsolve help hunt", "pzsolve hunt --help". False when there is no such command. */
bool pz_help(const char *topic, FILE *f)
{
    const char *t = help_text(topic);
    if (t) help_print(f, t);
    return t != NULL;
}

/* A command line that cannot be run: the message, then the usage line of the command, taken from its help (the only copy), and where to
 * read the rest. */
void pz_usage_error(const char *cmd, const char *fmt, ...)
{
    char msg[600], use[400] = "";
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    const char *t = cmd && cmd[0] ? help_text(cmd) : NULL, *u = t ? strstr(t, "USAGE\n") : NULL;
    if (u) {
        u += 6;
        while (*u == ' ') u++;
        snprintf(use, sizeof use, "\n  usage: %.*s", (int)strcspn(u, "\n"), u);
    }
    if (t) pz_die("%s%s\n  (see 'pzsolve help %s')", msg, use, cmd);
    pz_die("%s (see 'pzsolve help')", msg);
}

static const char *g_cmd = "";

enum { O_TABLE = 998, O_BSGSN = 997, O_UI = 999, O_NOCPU = 1000, O_NOGPU, O_GPU, O_CHUNK, O_DP, O_MEM, O_KEY, O_RETUNE, O_AWAKE, O_NEAR, O_NODE, O_PART, O_LIMIT, O_ENCPUB, O_ENCPW, O_ONFOUND, O_JUMPSEED, O_STARTKEY, O_STEP, O_STOPIN, O_SEEDFILE };

static const struct option long_opts[] = {
    {"puzzle", 1, 0, 'p'}, {"range", 1, 0, 'r'}, {"address", 1, 0, 'a'}, {"pubkey", 1, 0, 'k'},
    {"campaign", 1, 0, 'c'}, {"dir", 1, 0, 'd'}, {"seed", 1, 0, 's'}, {"mode", 1, 0, 'm'}, {"threads", 1, 0, 't'},
    {"no-cpu", 0, 0, O_NOCPU}, {"no-gpu", 0, 0, O_NOGPU}, {"gpu", 1, 0, O_GPU},
    {"block-bits", 1, 0, O_CHUNK}, {"dp-bits", 1, 0, O_DP}, {"mem", 1, 0, O_MEM}, {"quiet", 0, 0, 'q'}, {"verbose", 0, 0, 'v'},
    {"key", 1, 0, O_KEY}, {"ui", 1, 0, O_UI}, {"table", 1, 0, O_TABLE}, {"baby-steps", 1, 0, O_BSGSN},
    {"bsgs-entries", 1, 0, O_BSGSN}, {"chunk-bits", 1, 0, O_CHUNK},   /* the older names of --baby-steps and --block-bits */
    {"retune", 0, 0, O_RETUNE}, {"keep-awake", 0, 0, O_AWAKE}, {"near", 0, 0, O_NEAR}, {"node", 1, 0, O_NODE},
    {"part", 1, 0, O_PART}, {"limit", 1, 0, O_LIMIT}, {"encrypt-pubkey", 1, 0, O_ENCPUB}, {"encrypt-password", 0, 0, O_ENCPW},
    {"on-found", 1, 0, O_ONFOUND}, {"jump-seed", 1, 0, O_JUMPSEED}, {"start-key", 1, 0, O_STARTKEY}, {"step", 1, 0, O_STEP}, {"stop-with-input", 0, 0, O_STOPIN},
    {"seed-file", 1, 0, O_SEEDFILE}, {"file", 1, 0, 'f'}, {"help", 0, 0, 'h'},
    {0, 0, 0, 0}};

/* ---- the values of the options: the whole text must be a number in its range (atoi would take "12abc"); integers go through
 * pz_arg_int (util.c) ---- */

/* --mem: GiB, at least 1 MiB (less leaves no room for a table: 32 bytes would make a table of no entries) and at most 1e9 GiB, which still
 * fits in 64 bits of bytes. */
static double opt_mem_gib(const char *opt, const char *s)
{
    char *end;
    errno = 0;
    double v = strtod(s, &end);
    if (end == s || *end || errno == ERANGE || !(v >= 0.001) || v > 1e9)
        pz_die("%s: invalid value '%s' (expected GiB, at least 0.001 and at most 1000000000)", opt, s);
    return v;
}

/* Copies the value of an option into a field of the options: a value that does not fit is refused, not cut. */
static void opt_copy(const char *opt, char *dst, size_t n, const char *val)
{
    if (strlen(val) >= n) pz_die("%s: the value is too long (at most %zu characters)", opt, n - 1);
    memcpy(dst, val, strlen(val) + 1);
}

static u64 opt_u64(const char *opt, const char *s, u64 lo, u64 hi)
{
    u64 v;
    if (!pz_parse_u64(s, &v) || v < lo || v > hi) pz_die("%s: invalid value '%s' (expected an integer between %llu and %llu)", opt, s, (unsigned long long)lo, (unsigned long long)hi);
    return v;
}

/* A device name of Windows, with or without an extension ("con", "NUL.txt", "com1", "lpt9"): no file or folder can have it there. */
static bool windows_device_name(const char *n)
{
    static const char *const dev[] = {"con", "prn", "aux", "nul"};
    char head[8];
    size_t l = strcspn(n, ".");
    if (l == 0 || l >= sizeof head) return false;
    for (size_t i = 0; i < l; i++) head[i] = (char)((n[i] >= 'A' && n[i] <= 'Z') ? n[i] + 32 : n[i]);
    head[l] = 0;
    for (size_t i = 0; i < sizeof dev / sizeof *dev; i++)
        if (!strcmp(head, dev[i])) return true;
    return l == 4 && (!strncmp(head, "com", 3) || !strncmp(head, "lpt", 3)) && head[3] >= '0' && head[3] <= '9';
}

/* Campaign names become directory names: keep them to a safe alphabet (no path separators, no leading dot), and to names that every
 * system can have, because a campaign folder is copied between computers (Windows refuses a trailing dot and the device names). */
static bool valid_campaign_name(const char *n)
{
    size_t l = strlen(n);
    if (l == 0 || l > 80 || n[0] == '.' || n[l - 1] == '.' || windows_device_name(n)) return false;
    for (size_t i = 0; i < l; i++) {
        char c = n[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.')) return false;
    }
    return true;
}

/* The text of the option getopt_long has just rejected (unknown, or missing its value). A short option, alone or in a cluster ("-xq"), is
 * named by optopt: the element of argv that getopt is working on is not the one before optind then. A long one has been consumed whole. */
static const char *bad_option(char **argv, char *buf, size_t n)
{
    if (optopt > 32 && optopt < 127) {
        snprintf(buf, n, "-%c", optopt);
        return buf;
    }
    return argv[optind - 1];
}

/* The options each command takes (the long names, between blanks); hunt takes all of them but those named in `not`. Any other is refused, rather
 * than silently ignored. */
static const struct { const char *cmd, *only, *not; } cmd_opts[] = {
    {"hunt", NULL, " key file "},
    {"info", " campaign puzzle dir ", NULL},
    {"list", " dir ", NULL},
    {"where", " campaign puzzle dir key ", NULL},
    {"merge", " campaign puzzle dir file mem quiet encrypt-pubkey encrypt-password on-found ", NULL},
};

/* Refuses the option `c` (as getopt_long returned it) when the command does not use it. */
static void check_option_used(int c)
{
    const struct option *lo = NULL;
    for (const struct option *q = long_opts; q->name; q++)
        if (q->val == c) { lo = q; break; }
    if (!lo || c == 'h') return;
    char key[40];
    snprintf(key, sizeof key, " %s ", lo->name);
    for (size_t i = 0; i < sizeof cmd_opts / sizeof *cmd_opts; i++) {
        if (strcmp(cmd_opts[i].cmd, g_cmd) != 0) continue;
        const bool used = cmd_opts[i].only ? strstr(cmd_opts[i].only, key) != NULL : !strstr(cmd_opts[i].not, key);
        if (used) return;
        char sh[8] = "";
        if (c > 32 && c < 127) snprintf(sh, sizeof sh, " (-%c)", c);
        pz_usage_error(g_cmd, "the option --%s%s is not used by '%s'", lo->name, sh, g_cmd);
    }
}

void parse_opts(int argc, char **argv, opts_t *o)
{
    memset(o, 0, sizeof *o);
    o->threads = -1;
    o->chunk_bits = -1;
    o->dp_bits = -1;
    o->mem_gib = -1;
    snprintf(o->dir, sizeof o->dir, "campaigns");
    snprintf(o->mode, sizeof o->mode, "auto");
    optind = 1;
    int c;
    char optbuf[8];
    opterr = 0;
    while ((c = getopt_long(argc, argv, ":p:r:a:k:c:d:s:m:t:f:qvh", long_opts, NULL)) != -1) {
        check_option_used(c);
        switch (c) {
        case 'p': o->puzzle = (int)pz_arg_int("--puzzle", optarg, 1, 256); break;
        case 'r': opt_copy("--range", o->range, sizeof o->range, optarg); break;
        case 'a': opt_copy("--address", o->address, sizeof o->address, optarg); break;
        case 'k': opt_copy("--pubkey", o->pubkey, sizeof o->pubkey, optarg); break;
        case 'c':
            if (!valid_campaign_name(optarg)) pz_die("invalid campaign name '%s' (allowed: letters, digits, '-', '_', '.'; at most 80 characters; cannot start or end with '.' or be a Windows device name such as con, nul, com1 or lpt1)", optarg);
            pz_strlcpy(o->campaign, optarg, sizeof o->campaign);
            break;
        case 'd':
            if (!optarg[0]) pz_die("--dir: invalid value '' (expected the name of a folder)");
            opt_copy("--dir", o->dir, sizeof o->dir, optarg);
            break;
        case 's': opt_copy("--seed", o->seed, sizeof o->seed, optarg); break;
        case O_SEEDFILE: opt_copy("--seed-file", o->seed_file, sizeof o->seed_file, optarg); break;
        case 'm': {
            search_mode m;
            opt_copy("--mode", o->mode, sizeof o->mode, optarg);
            if (strcmp(optarg, "auto") && !mode_from_name(optarg, &m)) pz_die("--mode: invalid value '%s' (expected auto, linear, kangaroo or bsgs)", optarg);
            break;
        }
        case 't': o->threads = (int)pz_arg_int("--threads", optarg, 1, RUN_MAX_THREADS); break;
        case O_NOCPU: o->no_cpu = true; break;
        case O_NOGPU: o->no_gpu = true; break;
        case O_RETUNE: o->retune = true; break;
        case O_AWAKE: o->keep_awake = true; break;
        case O_STOPIN: o->stop_input = true; break;
        case O_NEAR: o->near = true; break;
        case O_PART: {
            part_spec ps;
            char perr[300];
            if (!part_parse(optarg, &ps, perr, sizeof perr)) pz_die("--part: %s", perr);
            part_format(&ps, o->part, sizeof o->part);                 /* canonical; empty when it means the whole order */
            if (!o->part[0]) pz_strlcpy(o->part, "0/1", sizeof o->part);
            break;
        }
        case O_LIMIT: o->limit = (int)pz_arg_int("--limit", optarg, 1, 99); break;
        case O_NODE: o->node = (int)pz_arg_int("--node", optarg, 0, 65535); o->node_given = true; break;
        case 'f':
            if (o->nfiles >= 16) pz_die("at most 16 files at a time with -f");
            opt_copy("--file", o->files[o->nfiles], sizeof o->files[0], optarg);
            o->nfiles++;
            break;
        case O_GPU:
            if (!pz_index_list_valid(optarg)) pz_die("--gpu: invalid list '%s' (comma-separated indices, see 'devices')", optarg);
            opt_copy("--gpu", o->gpu, sizeof o->gpu, optarg);
            break;
        case O_CHUNK: o->chunk_bits = (int)pz_arg_int("--block-bits", optarg, 20, 40); break;   /* smaller blocks starve the GPUs and slow the CPU */
        case O_DP: o->dp_bits = (int)pz_arg_int("--dp-bits", optarg, 0, 60); break;
        case O_MEM: o->mem_gib = opt_mem_gib("--mem", optarg); break;
        case 'q': o->quiet = true; break;
        case 'v': o->verbose = true; break;
        case O_ENCPUB: opt_copy("--encrypt-pubkey", o->encrypt_pubkey, sizeof o->encrypt_pubkey, optarg); break;
        case O_ENCPW: o->encrypt_password = true; break;
        case O_ONFOUND: opt_copy("--on-found", o->on_found, sizeof o->on_found, optarg); break;
        case O_JUMPSEED: opt_copy("--jump-seed", o->jump_seed, sizeof o->jump_seed, optarg); break;
        case O_STARTKEY: opt_copy("--start-key", o->start_key, sizeof o->start_key, optarg); break;
        case O_STEP: opt_copy("--step", o->step, sizeof o->step, optarg); break;
        case O_KEY: opt_copy("--key", o->key, sizeof o->key, optarg); break;
        case O_TABLE: opt_copy("--table", o->table, sizeof o->table, optarg); break;
        case O_BSGSN: o->bsgs_entries = opt_u64("--baby-steps", optarg, 1, BS_MAX_T); break;
        case O_UI:
            if (!strcmp(optarg, "auto")) o->ui = UI_AUTO;
            else if (!strcmp(optarg, "full")) o->ui = UI_FULL;
            else if (!strcmp(optarg, "line")) o->ui = UI_LINE;
            else if (!strcmp(optarg, "log")) o->ui = UI_LOG;
            else pz_die("--ui: invalid value '%s' (expected auto, full, line or log)", optarg);
            break;
        case 'h':
            if (!pz_help(g_cmd, stdout)) pz_help(NULL, stdout);
            exit(0);
        case ':': pz_usage_error(g_cmd, "the option '%s' needs a value", bad_option(argv, optbuf, sizeof optbuf));
        default:
            pz_usage_error(g_cmd, "unrecognized option '%s'", bad_option(argv, optbuf, sizeof optbuf));
        }
    }
    if (optind < argc) {
        /* a bare value is almost always a forgotten option name ("hunt 71" instead of "hunt -p 71") */
        const char *a = argv[optind];
        const bool is_number = a[0] >= '0' && a[0] <= '9';
        if (is_number) pz_usage_error(g_cmd, "unexpected argument '%s' (did you mean -p %s?)", a, a);
        pz_usage_error(g_cmd, "unexpected argument '%s' (options start with - or --)", a);
    }
    if (o->encrypt_pubkey[0] && o->encrypt_password) pz_die("--encrypt-pubkey and --encrypt-password cannot be used together: give the public key, or type a password");
    /* the campaign of puzzle N is pN; with a range, a step or a target of its own it is another search, which hunt names itself */
    if (!o->campaign[0] && o->puzzle && !o->range[0] && !o->step[0]) {
        snprintf(o->campaign, sizeof o->campaign, "p%d", o->puzzle);
        o->campaign_auto = true;
    }
}

int main(int argc, char **argv)
{
    pz_console_init();
    pz_env_init();                                         /* the only place that reads the environment (envopts.h) */
    if (argc < 2) {
        pz_help(NULL, stderr);
        if (pz_console_is_own()) {
            /* double-clicked in Explorer: the window would vanish before the text could be read */
            fprintf(stderr, "\nThis is a command-line program: open PowerShell (or the Command Prompt) in its folder\n"
                            "and run for example  .\\pzsolve.exe puzzles --open\n\nPress Enter to close...");
            getchar();
        }
        return PZ_EXIT_ERROR;
    }
    const char *cmd = argv[1];
    g_cmd = cmd;
    if (argc == 3 && (!strcmp(argv[2], "--help") || !strcmp(argv[2], "-h")) && pz_help(cmd, stdout)) return 0;   /* every command: "pzsolve puzzle --help" */
    const bool noargs = !strcmp(cmd, "devices") || !strcmp(cmd, "selftest") || !strcmp(cmd, "version");
    if (noargs && argc > 2) pz_usage_error(cmd, "the command '%s' takes no arguments ('%s' not recognized)", cmd, argv[2]);
    if (!strcmp(cmd, "hunt")) return cmd_hunt(argc - 1, argv + 1);
    if (!strcmp(cmd, "info")) return cmd_info(argc - 1, argv + 1);
    if (!strcmp(cmd, "list")) return cmd_list(argc - 1, argv + 1);
    if (!strcmp(cmd, "where")) return cmd_where(argc - 1, argv + 1);
    if (!strcmp(cmd, "split")) return cmd_split(argc - 1, argv + 1);
    if (!strcmp(cmd, "puzzle")) return cmd_puzzle(argc - 1, argv + 1);
    if (!strcmp(cmd, "puzzles")) return cmd_puzzles(argc - 1, argv + 1);
    if (!strcmp(cmd, "devices")) return cmd_devices();
    if (!strcmp(cmd, "selftest")) return selftest_run();
    if (!strcmp(cmd, "bench")) return bench_run(argc - 1, argv + 1);
    if (!strcmp(cmd, "doctor")) return doctor_run(argc - 1, argv + 1);
    if (!strcmp(cmd, "merge")) return cmd_merge(argc - 1, argv + 1);
    if (!strcmp(cmd, "kstat")) return kangaroo_stats(argc - 1, argv + 1);
    if (!strcmp(cmd, "encrypt-keygen")) return encrypt_keygen_main(argc - 1, argv + 1);
    if (!strcmp(cmd, "decrypt-key")) return decrypt_key_main(argc - 1, argv + 1);
    if (!strcmp(cmd, "version") || !strcmp(cmd, "--version") || !strcmp(cmd, "-V")) {
        printf("pzsolve %s (%s)\n", PZ_VERSION, PZ_BUILD_INFO);
        help_print(stdout, legal_notice);
        return 0;
    }
    if (!strcmp(cmd, "help") || !strcmp(cmd, "--help") || !strcmp(cmd, "-h")) {
        if (argc > 3) pz_die("help takes one command at most ('%s' not recognized)", argv[3]);
        if (!pz_help(argc > 2 ? argv[2] : NULL, stdout)) pz_die("no help for '%s': not a command (see 'pzsolve help')", argv[2]);
        return 0;
    }
    pz_die("unknown command '%s' (see 'pzsolve help')", cmd);
    return PZ_EXIT_ERROR;
}
