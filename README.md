# pzsolve

[![CI](https://github.com/boulayo/bitcoin-puzzle-solver/actions/workflows/ci.yml/badge.svg)](https://github.com/boulayo/bitcoin-puzzle-solver/actions/workflows/ci.yml)

pzsolve is a solver for the **Bitcoin Puzzle**, the series of 160 addresses where private key *n* lies in `[2^(n-1), 2^n - 1]`, written in C.
It brings together the three methods that make sense for it (a linear scan of the range, baby-step giant-step with a table in RAM, and
Pollard's kangaroo), picks the one that fits what you know about the target, and runs it on the CPU with SIMD code (AVX2, AVX-512,
AVX-512 IFMA, the SHA extensions) and on GPUs through CUDA and OpenCL.

It picks the fastest CPU engine by itself and, on a machine with a usable GPU, measures the best mix of CPU threads and GPUs the first time.
Every engine and every GPU is checked bit by bit against a reference before it is used, and every candidate key is re-verified. Campaigns
resume after any interruption and can be shared among several computers.

Free software: if it is useful to you, you can [support the project](#support-the-project).

## Quick start

Download the archive for your platform from the [Releases page](https://github.com/boulayo/bitcoin-puzzle-solver/releases), unpack it
and check it with `SHA256SUMS`. Nothing needs to be installed; for NVIDIA GPUs the normal graphics driver is enough (version 525 or
later).

```sh
./pzsolve devices          # the hardware it found
./pzsolve selftest         # correctness checks, GPUs included
./pzsolve puzzle 71        # the puzzle, and the time it takes on this machine
./pzsolve hunt -p 71       # start; Ctrl-C stops, the same command resumes
./pzsolve list             # the progress of every campaign
./pzsolve hunt -p 40       # a test run on a solved puzzle: it finds the key within seconds
```

On Windows it is `.\pzsolve.exe` in PowerShell. The campaigns are kept in a `campaigns` folder where you run the command. The
first start with a GPU takes a few minutes longer: the driver compiles the kernels and the program measures the machine, once.

A target that is not a puzzle takes `-a ADDRESS` or `-k PUBLIC_KEY` and a range, `-r START:END` (hexadecimal). Several computers
on one linear scan take the same seed and a share each; `--limit` uses part of a machine:

```sh
./pzsolve hunt -p 71 -s "a phrase of your own" --part 0/2     # computer A
./pzsolve hunt -p 71 -s "a phrase of your own" --part 1/2     # computer B
./pzsolve hunt -p 71 --limit 50                               # half of this machine
```

`pzsolve hunt --help` lists every option; the guide is [`docs/USAGE.md`](docs/USAGE.md). On a rented computer follow
[`docs/RENTED.md`](docs/RENTED.md): the key is encrypted the moment it is found.

The archives hold two more programs: `pzpeer`, the daemon of the shared network, in which computers search one puzzle together
and share the prize, and `pzsign`, the two-party signer it runs. [`docs/PZPEER.md`](docs/PZPEER.md) is the guide to try pzpeer and
then use it; [`docs/NETWORK.md`](docs/NETWORK.md) describes the network.

> **Honest numbers.** The program is correct and fast, but the puzzles that are still open are computationally enormous.
> `pzsolve puzzle 71` shows how long a search would take *on your machine*: puzzle 71 needs about 6·10^20 keys on average, which
> is thousands of years even at billions of keys per second. No search order raises the chance of success per key scanned; the
> campaign order only keeps you from overlapping with people who scan sequentially and makes a campaign reproducible and resumable.

## What it does

| What you know | Algorithm | Average cost |
|---|---|---|
| only the **address** | linear scan: batch inversion with the ± symmetry, SIMD curve arithmetic, SIMD/GPU hash160 | ½ · 2^(n-1) keys |
| the **public key** too, and the table fits in RAM (no GPU) | **symmetric BSGS with a RAM table** (reusable from SSD) | **≈ 1.0 · √W** steps (W = 2^(n-1)), deterministic |
| the **public key** too, table too large or GPU available | symmetric Pollard kangaroo | ≈ 1.06 · √W steps measured, ≈ 1.04 expected at puzzle scale (model) |

`--mode auto` (the default) chooses for you. A "step" is one kangaroo jump or one BSGS giant step; a "key" is one candidate key of the
linear scan. The algorithms are explained in [`docs/ALGORITHMS.md`](docs/ALGORITHMS.md).

* **All puzzles are built in.** `pzsolve puzzles` lists puzzles 1-160 and `pzsolve hunt -p N` starts a campaign; range, address and public
  key come from a database checked against an independent Python reference. The withdrawn puzzles 161-256 are there too, reached with
  `pzsolve puzzle N` and `hunt -p N`. Running the same command again **resumes** the campaign. `pzsolve list` shows progress, speed and time left.
* **One visiting order per campaign.** A random 256-bit seed (reusable with `--seed`) drives a bijective pseudo-random permutation of
  blocks: nothing is skipped or repeated, and inside a block the scan is sequential.
* **CPU engines.** Montgomery batch inversion with the ± symmetry, curve arithmetic on SIMD lanes (AVX2, AVX-512, AVX-512 IFMA) and
  SIMD hash160, with the SHA-256 stage on the SHA instructions where the CPU has them.
* **GPU: CUDA and OpenCL.** CUDA uses the driver that comes with the normal NVIDIA driver (no toolkit needed); OpenCL covers AMD and
  Intel.
* **Several computers.** Linear scan: `--part Q/T` (same seed) splits the work with no communication, and `pzsolve split` divides it in
  proportion to speed. Kangaroo: `--node N` and `pzsolve merge` combine the distinguished points.
* **Use only part of the machine.** `--limit X` uses X % of the CPU threads and of the GPU work-items at full speed, without pauses.
* **Persistent campaigns.** Atomic checkpoints, resume after Ctrl-C, crash, reboot or sleep, and a lock against two processes on the
  same campaign. `--keep-awake` prevents sleep on Windows and macOS.
* **Self-tuning.** `--retune` measures the machine again, `PZ_NO_PROFILE=1` skips it; `bench --together`, `bench --variants` (every GPU kernel
  variant, measured in turns) and `doctor`: see [USAGE](docs/USAGE.md) 7.4 to 7.6.
* **Rented computers.** `--encrypt-pubkey` (or `--encrypt-password`) encrypts the key to a public key the moment it is found: the
  screen, `FOUND.txt` and the log carry only a line `PZENC1:...`, safe to send anywhere (`--on-found` runs your command with it),
  and `pzsolve decrypt-key` opens it at home with the password that `pzsolve encrypt-keygen` was given. It protects what is left
  behind, not a machine whose administrator reads the memory while it runs: [USAGE](docs/USAGE.md) section 11.
* **Live panel and files.** A panel updated once per second shows the speed of each device, the time left and the chance of success.
  The campaign folder holds `report.txt`, `status.json`, `log.txt` and, when the key is found, `FOUND.txt` (permissions 0600).

## Supported platforms

| Platform | CPU code | GPU |
|---|---|---|
| Linux x86-64, Windows x86-64 (10/11, static exe) | portable, AVX2, SHA extensions, AVX-512, AVX-512 IFMA (chosen at run time) | NVIDIA through CUDA, others through OpenCL |
| Linux arm64 | portable code, plus NEON engines with the hardware SHA-256 of the CPU | whatever the CUDA/OpenCL drivers offer |
| macOS arm64 (Apple silicon) | portable code, plus NEON engines with the hardware SHA-256 | none: CPU only |
| macOS Intel | portable code only | none: CPU only |

On arm64 only the hash stage of the linear scan uses NEON and the CPU's SHA-256 instructions; the curve arithmetic, the kangaroo and BSGS
run portable code, which is much slower than the x86-64 SIMD engines. Use these builds to try the program, run the tests or search small
puzzles. The Linux x86-64 binary needs glibc 2.34 or later (Ubuntu 22.04+, Debian 12+).

On macOS a browser download is quarantined and the binary is not notarized: run `xattr -dr com.apple.quarantine <folder>` once, or
build from source. On Windows, SmartScreen may ask for "More info" and "Run anyway".

## How it compares

Cost in steps, in units of √W, where W is the size of the range. This compares steps only: it says nothing about raw speed, which depends
on hardware and kernel quality. Run `pzsolve bench` to measure yours, and please share comparisons with other tools in the Issues.

| Method | Average cost | Status |
|---|---|---|
| classic Pollard kangaroo (van Oorschot-Wiener) | ≈ 2·√W | literature |
| symmetric kangaroo with ± classes (Galbraith-Ruprai) | ≈ 1.36·√W | theory |
| RCKangaroo | 1.15·√W | the figure published by its author |
| pzsolve | 1.06·√W | measured, W = 2^32 to 2^44, real curve |
| pzsolve, at puzzle scale | ≈ 1.04·√W | modelled, not measured |
| BSGS with ± and a table of √W/2 entries | 1.0·√W | needs a table that fits in RAM: not feasible for the open puzzles |

The full tables and the model are in [`docs/ALGORITHMS.md`](docs/ALGORITHMS.md) (sections 8.8 and 8.10) and, for the measurements behind them,
in [`docs/RESEARCH.md`](https://github.com/boulayo/bitcoin-puzzle-solver/blob/main/docs/RESEARCH.md) (same sections).

## Limits and what to expect

| Puzzle | Known | Average work | Assumed speed | Time |
|---|---|---|---|---|
| 71 | address only | 5.9·10^20 keys | 1 G keys/s | 50 % in 18,700 years |
| 71 | address only | 5.9·10^20 keys | 10 G keys/s | 50 % in 1,870 years |
| 140 | public key | 8.8·10^20 steps | 1 G steps/s | median 26,300 years |
| 160 | public key | 9.1·10^23 steps | 1 G steps/s | median 27 million years |

* **Collaboration is needed.** Speeds add up across computers, but the open puzzles are many orders of magnitude beyond one machine.
  Puzzle 135, now solved, reportedly took about 300 GPUs for 5 months (a reported figure, not verified here).
* **This is a research and educational tool.** There is no guarantee of finding anything. The "solved / open" state comes from the
  date the database was created: check on a blockchain explorer that the funds are still there before a long campaign.
* Only addresses of a **compressed** public key are supported: P2PKH (`1...`) and native SegWit P2WPKH (`bc1q...`).
* The kangaroo is probabilistic and its cost has a long tail. GPU speeds were measured on one NVIDIA card (CUDA) and one Intel
  integrated GPU (OpenCL); the kangaroo on the GPU is limited by memory bandwidth, and AMD cards are untested for speed.

## What was measured, and on what

The speeds quoted in the documentation come from two machines of the maintainer, and several engines have no figure at all. This table
says, for each engine, where its figure comes from and with which version; `pzsolve bench` measures your own machine.

| Engine | Machine | Figure | Version |
|---|---|---|---|
| linear scan, CPU | Core i7-11850H (8 cores, 16 threads, AVX-512 IFMA), `bench`, `avx512i` | 157.9 M keys/s on 16 threads, 30.3 M on one; 133 M on 15 threads next to the GPU in a campaign | 1.15.0 ([RESEARCH](https://github.com/boulayo/bitcoin-puzzle-solver/blob/main/docs/RESEARCH.md) 10.5) |
| linear scan, GPU, CUDA | RTX A2000 Laptop (20 SM, 4 GB), `bench --variants`, window 512 with the register cap | 888 M keys/s (median of three turns) | 1.20.0 (RESEARCH 5) |
| linear scan, GPU, OpenCL | Intel UHD of the same laptop (Xe-LP, 32 EU) | 17.5 M keys/s in `bench`, 16 M in a campaign | 1.15.0 (RESEARCH 10.5) |
| kangaroo, CPU | the same i7-11850H, IFMA lanes | 261 M steps/s on 16 threads, 48.0 M on one | 1.15.0 (RESEARCH 10.5) |
| kangaroo, GPU, CUDA | the same RTX A2000 Laptop, `NK` 128 quads (the tuner's pick) | 908 M steps/s | 1.20.0 (RESEARCH 5) |
| kangaroo, GPU, OpenCL | the same Intel UHD | 56 M steps/s | 1.15.0 (RESEARCH 10.5) |
| BSGS | one thread of a Xeon at 2.8 GHz under KVM, AVX-512 lanes | 36 ns of arithmetic per giant step plus 16 to 45 ns of table lookups (a table in L2, or 768 MiB); no whole-machine rate | 1.14.0 (RESEARCH 8.11) |
| AMD GPUs (OpenCL) | none | not measured: instruction counts only (clang) | 1.15.0 |
| Linux arm64, Apple silicon (NEON engines) | the CI machines | not measured as a rate: only against the portable engine on the same machine (about 55 to 60 % faster on Linux arm64) | 1.8.1 |
| macOS (Intel and Apple silicon) | none | not measured: the CI builds and tests the binaries, the speed is unknown | - |

The GPU figures are `bench` peaks on a laptop: in a campaign CPU and GPU share one power budget and after a few minutes the machine sits
lower (RESEARCH 10.5: 940 to 960 M keys/s for CPU and GPU together after two minutes, 880 to 900 after ten).

## Building from source

Requirements: `gcc` 9 or later (or `clang`) and `make`. No GPU SDK is needed to compile.

```sh
make            # builds build/pzsolve
make test       # unit tests and the built-in self-test
make e2e        # end-to-end tests on small puzzles (about 10 minutes)
make windows    # build/win/pzsolve.exe and pzpeer.exe, cross-compiled with MinGW-w64
make peer       # builds build/pzpeer (make signer: build/pzsign, with a C++ compiler; it fetches and builds OpenSSL)
```

The binary is portable and chooses its engine at run time (AVX2, AVX-512, IFMA, NEON), and the GPU kernels are compiled by the driver for the
card, so compiling on your own machine does not make it faster: `make ARCH_NATIVE=1` (`-march=native`) measured the same speed within the
noise of `bench` on an AVX-512 IFMA machine, and the result may not run on other CPUs.

The macOS and arm64 builds are built and tested by the CI on every push; the full verification is described in
[CONTRIBUTING.md](https://github.com/boulayo/bitcoin-puzzle-solver/blob/main/CONTRIBUTING.md).

## Documentation

* [`docs/USAGE.md`](docs/USAGE.md): commands, all options, the campaign folder, GPUs, several computers, troubleshooting, Windows.
* [`docs/PZPEER.md`](docs/PZPEER.md): the guide to pzpeer, from the first test on two computers to the payout and the pieces of the key.
* [`docs/NETWORK.md`](docs/NETWORK.md): the shared network of pzpeer and pzsign.
* [`docs/RENTED.md`](docs/RENTED.md): the checklist for a rented computer, from the checksum of the binary to the decryption of the key at home.
* [`docs/ALGORITHMS.md`](docs/ALGORITHMS.md): the algorithms, the running times and the theoretical limits.
* [`docs/RESEARCH.md`](https://github.com/boulayo/bitcoin-puzzle-solver/blob/main/docs/RESEARCH.md): the research log, what was tried and what was measured (variants that were discarded, intermediate measurements).
* [`docs/ARCHITECTURE.md`](https://github.com/boulayo/bitcoin-puzzle-solver/blob/main/docs/ARCHITECTURE.md): how the source is organized.
* [`docs/RELEASING.md`](https://github.com/boulayo/bitcoin-puzzle-solver/blob/main/docs/RELEASING.md): versioning and the release procedure.
* [`CHANGELOG.md`](CHANGELOG.md) and [`tools/README.md`](https://github.com/boulayo/bitcoin-puzzle-solver/blob/main/tools/README.md): what changed, and the helper tools.

## Responsible use

pzsolve is meant for the public Bitcoin Puzzle transaction and for other keys you are entitled to search. Do not use it against
wallets that are not yours. The author takes no responsibility for how the program is used.

## Support the project

pzsolve is free and developed in spare time. If it saved you time or taught you something, a donation is appreciated and never expected.

| **Bitcoin (on-chain)** | **Bitcoin (Lightning address)** |
|:---:|:---:|
| <img src="docs/img/donate-bitcoin.svg" width="190" alt="QR code of the Bitcoin address"> | <img src="docs/img/donate-lightning.svg" width="190" alt="QR code of the Lightning address"> |
| `bc1qfw2y5xzvsy6w70rwqfq6n65tahk906678c7tvz` | `trivialalarm90@cake.cash` |

Scan a code with your wallet, or copy the text. pzsolve also shows these addresses when it finds a key. The only official place for
them is this README in the official repository: be wary of copies elsewhere.

## License

pzsolve is free software, licensed under the **GNU Affero General Public License, version 3 or later** (`AGPL-3.0-or-later`, see
[LICENSE](LICENSE)). You may use, study, modify and share it. If you distribute a modified version, or let users interact with one over
a network, you must offer them the complete corresponding source code under the same license.

**Additional terms (AGPL section 7).** In addition to the AGPL, whoever distributes pzsolve, modified or not, must keep the copyright
notice, the license and the [NOTICE](NOTICE) file, keep the notice that `pzsolve version` prints, mark a modified version as different from
the original and not present it as the original. The terms are in [NOTICE](NOTICE).

**Commercial license.** If you want to use pzsolve in a proprietary product or service without the obligations of the AGPL, a paid
commercial license is available. Open an issue titled "Commercial license" (without confidential details) or write to leonardo@boulayo.it. Contributions are welcome under [CONTRIBUTING.md](https://github.com/boulayo/bitcoin-puzzle-solver/blob/main/CONTRIBUTING.md).

Copyright (C) 2026 Leonardo Boulay.
