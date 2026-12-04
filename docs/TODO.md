# What is still open

The open items of pzsolve, pzpeer and pzsign, by kind: what, why it matters, what would close it. This is the one list:
[NETWORK.md](NETWORK.md) has the technical reason of each item of pzpeer, next to its layer. The facts below were last checked
against the code in December 2026.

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

- **pzsolve on a current GPU (an RTX 4090).** Every time estimate of a network takes 5 to 10 G steps/s per card; the only card
  measured is a laptop RTX A2000, 0.92 G. `pzsolve bench` on the card closes it.
- **What stays in the code until a real machine decides**: the L2 herds of the GPU kangaroo (an RTX 40), the CUDA windows of 128
  and `NK` 256 (`pzsolve bench --variants`), and the CPU engine `shani` (`pzsolve bench` on a CPU with the SHA instructions).
- **A CPU with AVX2 and without ADX (Haswell).** It runs the AVX2 lane engines; the gain (2.3 to 2.6 times in the
  linear search) was measured on the test machine, which is not such a CPU. `pzsolve bench` on one closes it.
- **The PTX modules against the kernels.** `tools/gen_ptx.py --check` needs NVRTC, which CI does not have. The modules were made
  again from the kernels of the cycle fix with NVRTC 12.0.76 (pip `nvidia-cuda-nvrtc-cu12==12.0.76`) and pass `--check` with it;
  RELEASING.md names 12.0.140 (on the kernels before the fix the two gave the same modules but for the two comment lines at the top,
  build ID and release), whose `--check` reports all of them stale until they are made with it. Before the release:
  `python3 -I tools/gen_ptx.py --nvrtc /path/to/12.0.140/libnvrtc.so.12`, then `PZ_NVRTC=... tools/verify.sh`
  ([RELEASING.md](RELEASING.md)). No NVIDIA card ran them: the simulated driver runs the kernel source, not the modules.

## 2. Not tested for real

The machine of the tests reaches no public network: what needs one runs in the workflow `mainnet.yml`, each week and at each
change of that code, and the rest ran only against stand-ins made for the tests.

- **Two homes behind two different routers.** No real router was asked to open the port, and no two homes behind two different
  routers connected to each other and paid. What the workflow shows on the real BitTorrent DHT (`tests/peer/meet_mainnet.sh`,
  a node on Linux and one on macOS together): the DHT accepts the announce of a node and gives each the address of the other.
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
  page uses. One private transaction of your own small coin closes it.
- **The public test.** Two or three computers, a puzzle of 60 to 64 bits made for it with a small prize, `--debug FILE` on each
  (the files hold no secret). It is the first payout between real homes, and the first measure of what is an estimate today:
  the disk and the traffic of a node, the points a home publishes per second.
- **A path that no test runs**, checked by reading the code: a wait whose light chain shows nothing of a transaction (`-2`).
- **`tests/peer/e2e_linear.sh` in CI** takes 8 to 34 minutes, by where the key falls in its block, and each home has 40: a slow
  runner fails it. A key placed early in the block would bound it. Its prize part (`PZ_REGTEST`, set in the CI) adds under a
  minute.

## 3. Known limits

### pzpeer

- **Sessions** ([NETWORK.md](NETWORK.md#75-the-session-of-a-coincidence), section 7.5, has each case): the state of a session
  is in memory, a first transaction whose id a third party changes, two sessions on the same coins, two cases in which a home
  with a bitcoind reads a payout wrongly, and a second transaction at a fee rate the chain no longer takes, which waits, sent at
  every block of every later session, until the fees fall. The counts of failed signings and of payouts are kept next to the
  seed, not published in the network: they do not survive a restore of the seed alone. Those of payouts start again every 30
  days: a hostile partner can make the ten tries of a home fail every 30 days, each at the cost of a fee and a tiny coin of the
  prize.
- **A payout seen through Electrum servers rests on its block**
  ([NETWORK.md](NETWORK.md#82-without-a-bitcoind-the-light-chain), section 8.2): a partner able to mine one block could show a
  payout that is not in the chain. The home then offers `pzpeer piece`, and its line says to see the coins in the wallet first;
  `--rpc` closes it.
- **The network layer, for a public network** ([NETWORK.md](NETWORK.md#78-what-the-network-layer-still-lacks-for-a-public-network),
  section 7.8, has the reason of each): IPv6 as a way out of NAT, Tor, a defence of the rendezvous key in the BitTorrent DHT,
  spot checks of the walks, open connections instead of polls, more than one relay at a time, the cost of an identity, an
  index that fits a home.
- **A session proves before it asks the chain.** A home whose chain is not ready (headers still being fetched, a bitcoind that
  is down) gets the proof of the partner, gives its own, and fails: one of the tries of the pair, and the next is 10 minutes
  later.
- **The prize is watched by its named coins only** (the `prize=` lines of the network file, the puzzle database for the
  networks of the program): a home of a network without them learns that the prize is gone in a session, and a home of the
  shared linear search never does. A home of the linear search looks once a day: it may scan for up to a day after the prize
  is taken. A home that saw the prize gone searches again only after a restart.
- **The light chain while its headers hold less than 2^95 hashes of work** (the first fetch). A forged chain with more work
  than an honest server brings in its minute stays, as that server starts from the checkpoint at each operation.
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
- **Only a home that others can reach shows the line of the network** (its rate, the time to the key, the expected share): it
  comes from the points the home keeps for others. Asking a few custodians for their counts would give it to every home.
- **Points published per second.** About twenty thousand between two homes on the test machine; between two computers it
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
  done"). A claim costs half a block of work, and the half that a false one skipped is scanned again only in the second pass,
  which starts when 64 blocks picked in a row are all claimed: above about 95 % of the blocks, which puzzle 71 does not reach
  in years. A home that scans half of each block with 10 % of the power wins 1.06 times its share and slows the others by
  2 %; one that reads the claims and publishes none wins about 1.1 times its share.
- **A partner that keeps the signatures of a first transaction** can send it and ask for the next: each takes a fee off the
  prize, one a block at most, and is no try of the payout for the other home (counted, it would let that partner use up the
  ten tries of a home in 30 days at no cost).

### pzsolve

- **Small gaps on error paths** (found in a review of December 2026; none loses a key in a normal run):
  - a collision whose first point cannot be read back from `dp.bin` (the file moved or cut while the program runs) is lost: the
    insertion takes it for a duplicate, restarts the walker and does not write the new point to `dp.bin` (`entry_record` in
    `kangaroo.c`). Closed by writing the new point and keeping the walker;
  - a worker that puts its walkers into the open snapshot between the flush of `dp.bin` and the write of `herd.bin`
    (`kang_checkpoint` in `run_kangaroo.c`) saves them past points that may be in no file: their meeting is seen one distinguished
    point later. Closed by closing the snapshot before the flush;
  - `sched_write` (`jobq.c`) moves `state.dat` to `state.dat.bak` before it writes the new one: a full disk right after a give-back of
    the canary, then a crash before the next save, loads the `.bak`, where the keys given back count as scanned. Closed by writing the
    new state before the rotation;
  - a last save that fails still writes `COMPLETED` in `status.json` when the range was covered, and the next `hunt` stops there
    although `state.dat` is not finished (the range was scanned: no key is missed);
  - GPU: the walkers a device took from `herd.bin` are not put back when its first state write fails, and restarts beyond the 16 384
    of the list of a launch are not counted (those walkers ask again after `cap` steps).
- **Small gaps in what the options and the files say** (a second review of December 2026; none searches another range or target
  without saying so):
  - an empty value counts as an option not given: `-r ""` searches the whole puzzle, `--step ""` every key, `--part ""` the whole
    range, `-s ""` and `--seed-file ""` draw a seed, and `--encrypt-pubkey ""` writes the key in the clear (a script that passes a
    variable that is not set);
  - the name of a campaign derived from `-a` or `-k` takes the text as given: `-k` with `0x` or in capitals, an uncompressed key or
    a bech32 address in capitals make another campaign, with another seed, rather than resume (nothing is missed);
  - a campaign made with `-a` is refused when it is resumed with the `-k` of the same key ("the given public key does not match");
  - `--node` without `-s` is accepted, and each computer then has its own jump table (`merge` refuses their files);
  - `--table` is ignored without a word when `-m auto` chooses the kangaroo, and the size of an existing table wins over
    `--baby-steps`;
  - a campaign folder is checked when it is opened and its files are then opened by name: another user who can rename what the base
    folder holds can swap it for one of theirs, where the program writes files that only this user can read (1.24.0), so they get
    nothing but can delete them. A descriptor of the folder and `openat` would close it;
  - the files read back (`FOUND.txt` shown by `hunt`, the read-back of `dp.bin`) are opened with `fopen`, which follows a link and is
    not closed on `exec`: a link in a folder copied from elsewhere is read, and a descriptor open at that moment reaches the program
    of `--on-found`;
  - the password key of `--encrypt-password` uses a fixed scrypt salt, and every `PZENC1` line carries the 4-byte key id: one
    dictionary of passwords, computed once, serves against every user's line;
  - `PZ_TEST_SEAL_LOG2N` (a test variable) works in release builds too: set on a rented machine, `--encrypt-password` makes a public
    key that `decrypt-key` at home refuses as a wrong password (a warning says so).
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

## 5. Ideas, with the expected gain

- **Two CPU engines measured and not written**: the SHA-NI hash in the AVX2 lane engine, +9 %; the curve on 4 lanes of 52 bits
  with AVX-IFMA, +30 % (+45 % with the SHA-NI hash).
- **A smaller table for the kangaroo**: entries of 8 bytes in place of 16, twice the points in the same RAM.
- **Restart a walker on a path already walked.** A walker that meets a point of a home that left, or merges with a walker of
  the same kind of another home, repeats work; today the home only reports the merge. pzpeer would tell pzsolve to start it
  again from a new point.
- **The OpenCL kernels on 64-bit limbs for AMD cards** (they use 8 limbs of 32 bits): it needs a card to tune on; no gain
  measured.
- **OpenCL without a core per card.** A CPU core is left to drive each OpenCL GPU; `clFlush`, a wait, then `clFinish` would give
  it back to the search.
- **Remember the CPU engine chosen** (it is measured again at every start, about 2 seconds), and count the memory of a GPU
  once in the limit of its launches (two arrays are counted where the kernel keeps one).
- **`blockchain.scripthash.subscribe`** in the light chain, in place of reading every coin of the address again in each
  session and asking the height every 10 seconds: fewer requests to servers this project does not run.
- **A canary that knows more**: its counts kept from one session to the next (in `state.dat`), a count for each CPU core (one
  for all the threads today), for the kangaroo a distinguished point computed again now and then, and the totals of the canary
  across the blocks of a linear search kept from one run of pzpeer to the next.
- **The batch inversion in two chains for the other lane engines**: 0.4 % on AVX-512 without IFMA (measured).
- **The claims of a linear search only for those who published verified work lately**: it takes away the gain of reading without
  publishing.
