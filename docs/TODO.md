# What is still open

The open items of pzsolve, pzpeer and pzsign, by kind: what, why it matters, what would close it. What pzpeer does not handle yet,
layer by layer, is in [NETWORK.md](NETWORK.md); the facts below were last checked against the code in December 2026.

## 1. Waiting for the owner

### Decisions

- **An outside review of the two-party signing.** How pzsign uses cb-mpc was reviewed by its author only, and the audits of the
  library (2024) are not of this use. A flaw there could give a partner a piece of a key. To decide: a review before a network
  holds real coins. Advice: yes, before the network of puzzle 140 is announced.
- **Legal.** A network that splits prizes among strangers: the warnings it must show, the liability of the author, the taxes on
  the shares. `NOTICE`, the license of contributions (`CONTRIBUTING.md`) and the commercial license were not read by a lawyer
  either. Closed by that reading.
- **A home that leaves for good** takes with it its half of every key its points would open: a coincidence with one of them
  pays nobody. Today the way out is to give someone the folder of the home (`home.seed` and the campaign). To decide: whether a
  command should do it ("pass the home").
- **Security reports.** `SECURITY.md` gives the address of the README. To decide: whether that is the channel, and whether to
  turn on the private reports of GitHub.
- **The test branches on GitHub** (`test-122`, `test-123`, `test-1231`, `test-1232`, `test-gpu-*`, `fix-intel-cl`): to delete.

### Measurements on real hardware

- **pzsolve on a current GPU (an RTX 4090).** Every time estimate of a network takes 5 to 10 G steps/s a card; the only card
  measured is a laptop RTX A2000, 0.92 G. `pzsolve bench` on the card closes it.
- **What stays in the code until a real machine decides**: GPU launches of a fixed length (about 250 lines less), the L2 herds
  of the GPU kangaroo (an RTX 40), the CUDA windows of 128 and `NK` 256 (`pzsolve bench --variants`), and the CPU engine `shani`
  (`pzsolve bench` on a CPU with the SHA instructions).
- **A CPU with AVX2 and without ADX (Haswell).** It runs the AVX2 lane engines since 1.24.0; the gain (2.3 to 2.6 times in the
  linear search) was measured on the test machine, which is not such a CPU. `pzsolve bench` on one closes it.
- **The PTX modules against the kernels.** `tools/gen_ptx.py --check` needs NVRTC, which neither the development machine nor CI
  has: the committed modules were not checked against the kernels as they are now, and a stale one would run old code on NVIDIA
  cards. Before the release: `PZ_NVRTC=/path/to/libnvrtc.so.12 tools/verify.sh` ([RELEASING.md](RELEASING.md)).

## 2. Not tested for real

These ran only against stand-ins made for the tests. The machine of the tests reaches no public network.

- **The table of BitTorrent and a home router.** The rendezvous and the request to open the port: on two computers of two home
  networks, `pzpeer node --network FILE --bt-router router.bittorrent.com:6881 --verbose`, and the lines `rendezvous:` and
  `router:` say what happened.
- **Public Electrum servers.** The chain without a node (the headers from block 338688, the coins, the spends):
  `tests/peer/mainnet.sh` on a computer with the Internet, or the workflow `mainnet.yml` run by hand. It sends nothing, and it
  times the first fetch of the headers.
- **A whole network on a real Windows and on a Mac.** The CI machines pass the unit tests, the two-party signing among them;
  three homes paid a coincidence on Linux and, with the Windows programs, under Wine. `pzpeer run --network FILE --payout ADDRESS
  --debug FILE` on each system, with another computer, closes it.
- **Encryption on a real Windows**: the password typed at a real console (the tests give it through a pipe), and a console
  closed at an encrypted find, which must wait for the deletion of the files.
- **`pzpeer sweep --private` and the real pool.** MARA does not document the address the transaction goes to: it is the one its
  page uses. One private transaction of a small coin of one's own closes it.
- **The public test.** Two or three computers, a puzzle of 60 to 64 bits made for it with a small prize, `--debug FILE` on each
  (the files hold no secret). It is the first payout between real homes, and the first measure of what is an estimate today:
  the disk and the traffic of a node, the points a home publishes a second.
- **Two paths that no test runs**, checked by reading the code: a session that prefers the partner's second transaction when it
  was signed again at a higher fee (`S_SECOND`), and a wait whose light chain shows nothing of a transaction (`-2`).
- **`tests/peer/e2e_linear.sh` in CI** takes 8 to 34 minutes, by where the key falls in its block, and each home has 40: a slow
  runner fails it. A key placed early in the block would bound it.

## 3. Known limits

### pzpeer

- **A session lives in memory.** After a restart of pzpeer the pair starts again from the coins as they are; only a signed
  payout is kept (`paid` in the folder of the home). A restart after the first transaction costs a try of the payout: a fee and
  a tiny coin from the prize. Closed by keeping the state of a session.
- **"paid" can be wrong.** A payout is told by the tiny coin spent along with the prize. When another pair takes the prize
  while this pair's second transaction waits, and the tiny coin is then swept, the home says "paid". No coin moves otherwise.
- **A sweep without a node, with one slow server and hundreds of coins at the address**, can use up the minute of the server
  and refuse (it never sweeps a part). `--rpc` has no such limit.
- **The table of alerts (1024).** When it is full, an alert that is done and still sends its proof again is the first to go: a
  partner that never got the proof hears of the pair at a later republish.
- **Only a home that listens shows the line of the network** (its rate, the time to the key, the expected share): it comes from
  the points the home keeps for others. Asking a few custodians for their counts would give it to every home.
- **Points published a second.** A few hundred on the test machine. A home that finds more (tens of GPUs at the zero bits of
  puzzle 140) publishes late and says how many wait. Not measured on a real network.
- **A key that pzsolve encrypts** (`--encrypt-pubkey` after `--`) is not read by the home, which sends no coins: whoever
  decrypts it moves them, and the share of the author is left to trust. Closed by pzsolve giving pzpeer the key before it
  encrypts it.
- **Dead contacts are dialled again.** A lookup remembers a contact that does not answer only when it is in its table, so a node
  that names dead ones has them dialled at every lookup. A refusal costs nothing on Linux and macOS, 2 seconds on Windows. A
  short memory of the refusals would close it.
- **Secret values may stay in the memory of pzsign** until it ends, in the pools of the big numbers of OpenSSL. Accepted:
  pzsign lives for seconds, leaves no core file, and on Linux no other process of the user can read it; locking its memory
  makes it fail on the large messages of the signing.
- **The shared linear search has no spot checks.** A false claim costs half a block of work and delays the key until the second
  pass, and a home that reads the claims and publishes none wins a little more often than its share (about 1.1 times with 10 %
  of the power). The checks need a protocol of their own.

### pzsolve

- **BSGS can report a key just past the end of the range** (a range that ends at `0x3d94cd00` finds the key `0x3d94cd64` of
  puzzle 30). Harmless: the key is the right one. The help of `-r` says that a key outside the range is not reported.
- **The steps of a kangaroo campaign are counted in 64 bits**: 1.8·10^19, 58 years of one card at 10 G steps/s, 7 months of a
  hundred. What happens past it was never tried.
- **The kangaroo and BSGS have no canary**: an engine that starts to miss there is seen only by the checks of the start and of
  `selftest`.

## 4. Libraries to update

- **OpenSSL.** pzsign is built on 3.6.4, the release cb-mpc names (`signer/openssl.sh`). 3.6.5 is out: 13 CVEs, none in what
  pzsign uses. To write first: the steps of an update (the version and the hash in `signer/openssl.sh`, the version check in
  the copy of cb-mpc, `signer/openssl-LICENSE.txt` taken again, the tests).
- **libsecp256k1.** `lib/secp256k1` is 0.7.1; 0.8.0 is out, with no security fix and a verification up to 11 % faster.
- **cb-mpc.** The copy is commit `0b71670` (2026-10-05), after the four fixes of the two-party signing of July and August 2026.
  At every update, `import_piece` of `signer/pzsign.cpp` must be compared again with the `dkg` of the library, which it follows.
- **The protections of the compiler** (stack protector, `_FORTIFY_SOURCE`) come from the defaults of the distribution only:
  `pzpeer.exe` and `pzsign.exe` have none. To write in the `Makefile` for pzpeer and pzsign.

## 5. Ideas, with the expected gain

- **Two CPU engines measured and not written**: the SHA-NI hash in the AVX2 lane engine, +9 %; the curve on 4 lanes of 52 bits
  with AVX-IFMA, +30 % (+45 % with the SHA-NI hash).
- **A smaller table for the kangaroo**: entries of 8 bytes in place of 16, and a table of any size in place of a power of two
  within `--mem`, which leaves up to half of the limit unused. Twice the points in the same RAM, or more.
- **Restart a walker on a path already walked.** A walker that meets a point of a home that left, or merges with a walker of the
  same kind of another home, repeats work; today the home only reports the merge. pzpeer would tell pzsolve to start it anew.
- **OpenCL without a core per card.** A CPU core is left to drive each OpenCL GPU; `clFlush`, a wait, then `clFinish` would give
  it back to the search.
- **Remember the CPU engine chosen** (it is measured again at every start, about 2 seconds), and count the memory of a GPU
  once in the limit of its launches (two arrays are counted where the kernel keeps one).
- **`blockchain.scripthash.subscribe`** in the light chain, in place of reading every coin of the address again in each
  session and asking the height every 10 seconds: fewer requests to servers this project does not run.
- **A canary that knows more**: its counts kept from one session to the next (in `state.dat`), a count for each CPU core (one
  for all the threads today), and for the kangaroo a distinguished point computed again now and then.
- **The batch inversion in two chains for the other lane engines**: 0.4 % on AVX-512 without IFMA (measured).
- **The claims of a linear search only for who published verified work lately**: it takes away the gain of reading without
  publishing.
