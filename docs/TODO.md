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

The machine of the tests reaches no public network: what needs one runs in the workflow `mainnet.yml`, each week and at each
change of that code, and the rest ran only against stand-ins made for the tests.

- **Two computers on two home networks.** No real router was asked to open the port, and no two homes on two networks
  connected to each other and paid. What the workflow shows on the real table of BitTorrent (`tests/peer/meet_mainnet.sh`, a
  node on Linux and one on macOS together): the table takes the announce of a node and gives each the address of the other.
  Their machines accept no connection, so the two never dial each other. The test to make: two homes on a solved puzzle
  ([PZPEER.md](PZPEER.md), section 3.2), with `--verbose` for the lines `rendezvous:` and `router:`.
- **Public Electrum servers.** The workflow runs `tests/peer/mainnet.sh` on Linux, macOS and Windows: the headers from block
  338688 (20 to 50 seconds there), the coins of puzzles 140 and 71 proven, and two homes on a solved puzzle
  (`tests/peer/try_solved.sh`), whose session finds nothing to pay. A session that pays through the servers ran only against
  the stand-in of the tests.
- **A whole network on a real Windows and on a Mac.** The CI machines pass the unit tests, the two-party signing among them;
  three homes paid a coincidence on Linux and, with the Windows programs, under Wine. `pzpeer run --network FILE --payout ADDRESS
  --debug FILE` on each system, with another computer, closes it.
- **The OpenCL path as it is in 1.24.0** ran on no device: the development machine has none, and CI tries it only where a
  runner shows one. `pzsolve selftest` and `pzsolve bench` on a computer with an OpenCL GPU close it.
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

- **Sessions: what they do not handle yet is in [NETWORK.md](NETWORK.md#75-the-session-of-a-coincidence), section 7.5**: the
  state of a session is in memory, a first transaction whose id a third party changes, two sessions on the same coins, and two
  cases in which a home with a node reads a payout wrongly.
- **Two pairs of the same two homes can have their sessions at once.** A home starts them one at a time, but it takes the hello
  of the partner for another pair meanwhile: when each home starts a different one, both run on the same coins, and one gives
  up. The check of the start (`partner_busy`) on a hello too would close it.
- **A session proves before it asks the chain.** A home whose chain is not ready (headers still being fetched, a node that is
  down) gets the proof of the partner, gives its own, and fails: one of the tries of the pair, and the next is 10 minutes later.
- **A home learns that the prize is gone in a session only, and forgets it at a restart.** Nothing else looks at the puzzle
  address: pzsolve searches until then, and again after a restart. A partner that knows takes no session and does not say why:
  the pair ends "not paid" on the other home, which tries again for a day.
- **The block headers are fetched once a folder.** `pzpeer netcheck --chain` and `pzpeer sweep` keep them in `pzchain/`, a home
  in its own folder: a user who checks and then starts a home waits for the 51 MB twice. A home could take a copy.
- **The light chain while its headers hold less than 2^95 hashes of work** (the first fetch). A forged chain with more work than
  an honest server brings in its minute stays, as that server starts from the checkpoint at each operation; and a lying server
  that answers alone and keeps giving cheap headers keeps `ready` in its loop, which does not return.
- **A slow Electrum server costs each operation its minute**: the servers are asked in turn. A sweep with hundreds of coins at
  the address can use up that minute and refuse (it never sweeps a part); `--rpc` has no such limit.
- **The light chain keeps the spends of 2048 transactions** between two looks at an address. With more of them above a coin
  (dust sent to the puzzle address) a look reads again what an earlier one read, and may not reach the spend. Not tried.
- **`pzpeer sweep` takes the coins that are in a block, coinbase coins once mature.** A coin still in the mempool stays at the
  address, and nothing says so.
- **Clocks.** Two homes that nobody can dial meet at the relay of the minute only when their clocks agree within a minute
  ([NETWORK.md](NETWORK.md#77-the-relay), section 7.7); a home whose clock is off is not told.
- **The notice of a shut port can be false on a network of nodes without homes**: nothing dials an open port there within the
  quarter of an hour. Homes do, with the lookups of their estimates.
- **One ping at a time for a bucket of the table.** While it waits (3 seconds for a silent address) a new node that asks is not
  noted: nodes that keep asking from addresses nobody reaches delay the entry of an honest one into that bucket.
- **The table of alerts (1024).** When it is full, an alert that is done and still sends its proof again is the first to go: a
  partner that never got the proof hears of the pair at a later republish.
- **Only a home that listens shows the line of the network** (its rate, the time to the key, the expected share): it comes from
  the points the home keeps for others. Asking a few custodians for their counts would give it to every home.
- **Points published a second.** About twenty thousand between two homes on the test machine; between two computers it
  depends on the link and is not measured. A home that finds more (one core on a solved puzzle of 58 bits) publishes late and
  says how many wait: it does not add zero bits by itself, and on a search of minutes the session comes late.
- **A key that pzsolve encrypts** (`--encrypt-pubkey` after `--`) is not read by the home, which sends no coins: whoever
  decrypts it moves them, and the share of the author is left to trust. Closed by pzsolve giving pzpeer the key before it
  encrypts it.
- **Dead contacts are dialled again.** A lookup remembers a contact that does not answer only when it is in its table, so a node
  that names dead ones has them dialled at every lookup. A refusal costs nothing on Linux and macOS, 2 seconds on Windows. A
  short memory of the refusals would close it.
- **Secret values may stay in the memory of pzsign** until it ends, in the pools of the big numbers of OpenSSL. Accepted:
  pzsign lives for seconds, leaves no core file, and on Linux no other process of the user can read it; locking its memory
  makes it fail on the large messages of the signing.
- **The shared linear search has no spot checks** ([NETWORK.md](NETWORK.md#11-the-shared-linear-search), section 11, "Not
  done"). And a home that reads the claims and publishes none wins a little more often than its share (about 1.1 times with
  10 % of the power).

### pzsolve

- **Options of another method are ignored without a word**: `--dp-bits` and `--bsgs-entries` with a linear search,
  `--bsgs-entries` with the kangaroo, `--dp-bits` with BSGS. Refusing them, as `--near` and `--node` are, would close it.
- **The files an encrypting campaign deletes are not overwritten** ([USAGE.md](USAGE.md), section 11.5): a disk may keep them.
- **Only addresses of a compressed public key** are searched (P2PKH and P2WPKH).
- **The shares of a `--part` split are fixed**: a fast computer does not take over from a slow one. The shared linear search
  of pzpeer gives the blocks out as they are claimed, for the puzzles of its networks.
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
- **The OpenCL kernels on 64-bit limbs for AMD cards** (they use 8 limbs of 32 bits): it needs a card to tune on; no gain
  measured.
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
