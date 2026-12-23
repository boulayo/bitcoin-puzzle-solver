# Changelog

Format based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/); versioning follows [Semantic Versioning](https://semver.org/).
Each release is tagged `vX.Y.Z` (see [`docs/RELEASING.md`](https://github.com/boulayo/bitcoin-puzzle-solver/blob/main/docs/RELEASING.md)).

## [1.24.0] — unreleased

Two new programs come with pzsolve: pzpeer, which joins the pzsolve of many computers in one search, over a network without servers, and
pays the prize to the two whose walks meet, and pzsign, the two-party signer of that payout. Campaigns of 1.23.4 resume as they are.
On public networks they ran only in the workflow `mainnet.yml` (the chain from public servers, the BitTorrent DHT); two homes behind
two different routers, and a payout on the main chain, did not:
[`docs/TODO.md`](https://github.com/boulayo/bitcoin-puzzle-solver/blob/main/docs/TODO.md) lists what is not tested for real.

### Added

**pzpeer and pzsign, the shared network** (the guide is
[`docs/PZPEER.md`](https://github.com/boulayo/bitcoin-puzzle-solver/blob/main/docs/PZPEER.md), the description
[`docs/NETWORK.md`](https://github.com/boulayo/bitcoin-puzzle-solver/blob/main/docs/NETWORK.md))

- `pzpeer run` is a home: it runs pzsolve on the kangaroo walk that every home of a network shares, publishes each distinguished
  point (never its distance), keeps the points of others (5 GB of disk by default, `--store-gb`) and pays out its coincidences.
  Keep a copy of `home.seed`, in its folder: it is the secret of the home. `pzpeer node` is a node without pzsolve, which keeps
  points and relays (`tools/pzpeer-node.service`: a systemd unit for one).
- A home whose pzsolve fails (an error, a crash, a kill) says `pzsolve ended with status N: it starts again in 10 minutes
  (K of 3)` and starts it again 10 minutes later, 3 times at most in one run of pzpeer; then it searches no more and stays on
  as a custodian. A home keeps the index of its own points in 11 to 23 bytes a point, and stops with an error (exit status 1)
  when it has no memory left for it: a coincidence on a point it cannot find could never be paid. A restart takes the points
  it published from `own.bin`, checked against the tags of `dp.bin`, and computes only the others: 3 million points in 3 s,
  where computing them costs 70 s of a core.
- The networks are in the program: `pzpeer run --puzzle N`, and without `--puzzle` the first open puzzle whose public key is
  known (140 in this version). A network is the fingerprint of the values that define it (`pzpeer netcheck N` shows them):
  nobody signs it and nobody runs a server for it. `--network FILE` is for tests.
- The nodes find each other in the BitTorrent DHT and listen on port 28140, which they ask the router to open
  (`--no-portmap`). A point goes to the 5 nodes closest to it, which tell its owner when another home has the same one. A home
  that nobody can dial takes part through the mailboxes and the relay of other nodes: after a quarter of an hour it says that
  its port is shut, and that forwarding it on the router opens it.
- A coincidence of two homes gives each one piece of the key and neither the key. They sign two transactions together with pzsign
  (the two-party ECDSA of Coinbase's cb-mpc; pzpeer starts `pzsign sign` for each signature): the first sends the prize back to
  the puzzle address, with a tiny coin for one home; the second pays 45 % to each home and 10 % to the author of pzpeer. If the
  partner holds the second back, the home of the tiny coin spends it after 3 blocks, which voids it. A home whose pzsolve finds
  the key on its own sends the coins at once, 90 % to itself and 10 % to the author, and while the chain does not accept the
  transaction sends the same one again every minute, for an hour. An address that holds only dust has no prize. A home looks
  at the coins of the prize when it starts and every hour, and stops its search once others took them. The first start
  shows these terms and asks to accept them, then asks the payout address (`--accept-terms --payout ADDRESS` for a service).
- The two homes of a coincidence are a pair. Each step of its payout is a line on the terminal, `pair <8 digits>: ...`, and the
  last one says `paid:`, `not paid:` or `cancelled:`; the file `pairs` of the home keeps its pairs. Once a pair is paid,
  `pzpeer piece` prints this home's piece of the key as one line to publish (`--unpaid`: before that too, when whoever has both
  pieces takes the whole prize), and `pzpeer key` gives the key from the lines of the two homes.
- With or without your own bitcoind (`--rpc`), pruned or not. Without it pzpeer asks several Electrum servers and trusts none:
  a header counts with its proof of work (from block 338688 on: 51 MB at the first start), a coin with its Merkle proof, a
  spend once it is in a block. The headers must hold 2^95 hashes of work in all, and until they do a chain with more work
  replaces them: a chain forged from that block of 2015 costs far less. A lying server can delay a payout, not misdirect it.
  Without it, the line that offers `pzpeer piece` after a payout says to see the coins in your wallet first: a partner able to
  mine a block could fake that payout.
- The shared linear search, for a puzzle whose public key is not known (`pzpeer run --puzzle 71`): a home scans a block of 2^45
  keys that nobody claimed and publishes its claim with the near misses that prove the scan; when it finds only claimed blocks,
  it scans again the one whose claims show the fewest proofs. Nothing is paid or split: a key found stays with its finder.
  While pzsolve scans a block, the home picks the next one, and picks again if someone claims it meanwhile: pzsolve goes on with
  it as soon as a block ends, and the claim is published after. The near misses of all the blocks of a run make one canary:
  when they are too few, the home says once that the search misses keys, and to run `pzsolve selftest`. The home looks at the
  coins of the prize when it starts and every day, with the chain of a kangaroo home (the light chain by default, whose first
  start fetches the block headers, or `--rpc`), and stops its search once they are spent in a block. A pzsolve that fails
  starts again 10 minutes later, 3 times at most in a run, as in a kangaroo home.
- `pzpeer sweep --to ADDRESS` signs the transaction that moves every coin of a found key (the key on its standard input),
  prints it with its coins, amount and fee in BTC, and sends nothing; with `--private` it goes to MARA's Slipstream, a mining
  pool that keeps it out of the public mempool. `--feerate` takes 1 to 10000 satoshis per virtual byte; `pzpeer sweep --help`
  lists the options.
- `pzpeer netcheck N --coins` shows the coins of puzzle N as a home without a bitcoind sees them, each one proven, and sends
  nothing: the check of a machine before a home runs on it.
- `--allow-solved` takes the network of a solved puzzle, as a test with nothing to win: its distinguished points have
  `max(8, (N - 1) / 2 - 22)` zero bits, which fits a few homes, and a pair ends with nothing to pay and two pieces that give the
  key. `tests/peer/try_solved.sh N` is that test on one machine, with two homes.
- Every line pzpeer prints fits a terminal of 80 columns, a long one wrapped under its text. `pzpeer --help` lists the options;
  `pzpeer version` and `pzsign version` show the license.
- The release archives hold the three programs (keep them in one folder), with `licenses/`, `NOTICE`, `docs/PZPEER.md` and
  `docs/NETWORK.md`. From the source: `make peer signer`.

**pzsolve**

- `hunt --step STEP`: only the keys `S, S + STEP, S + 2·STEP, ...` of the range, for a key whose unknown bits are one block in the
  middle; every method runs at its full speed. Such a campaign needs 1.24.0.
- The kangaroo keeps its walkers across a stop, in `herd.bin` of the campaign (those of a GPU too): the next run of the same
  computer walks on from there. 1.23.4 lost about `walkers × 2^dp-bits` steps at every stop. They are also saved every 30
  minutes: a run that does not stop well (a crash, `kill -9`, a power cut, a second Ctrl-C) loses at most about half an hour
  of work.
- `hunt --seed-file FILE`: the seed from the first line of a file, or with `-` from the standard input, so that it stays out of
  the history of the shell and of the list of processes.
- The split id of a `--part` campaign, in the log, in `report.txt` and in `where`: the same 8 hex digits on every computer of a
  split. A computer that shows another id has another `-s`, range or `--block-bits`.
- The canary of the linear search. One key in 2^32 is a near miss (its hash160 has four bytes of the target's), so every engine
  must report about that many. A CPU engine or a GPU that reports far too few in 2^38 keys misses keys: an error line says so,
  it is no longer used, and its keys are scanned again (`docs/ALGORITHMS.md` 2.4).
- `hunt --near` writes the near misses of a linear search to `near.txt`: they prove that a range was scanned.
- `hunt --stop-with-input`: the end of the standard input stops the campaign as a Ctrl-C does, so that pzsolve ends with the
  program that started it.
- `hunt --jump-seed HEX --start-key FILE`: the kangaroo of the shared network (pzpeer gives both); `kstat net` measures its cost.
- A key found by a linear search, for an address whose public key was not known, comes with a warning: in the public mempool
  its transaction shows the public key, from which a key this short is found in seconds. `pzpeer sweep` makes the transaction
  for a mining pool.
- `PZ_TEST_HERD=tame` or `wild`, for tests: a new kangaroo campaign gets walkers of that kind only and keeps it. It finds no key
  alone; two computers with one kind each, as two homes of pzpeer, find it only together.

### Changed

- A new campaign with `--part` needs `-s` or `--seed-file`, the same on every computer. 1.23.4 drew a seed and printed it in the
  log; computers started without it each drew their own, and their shares overlapped and left blocks that none scanned.
- `-s auto` is refused: without `-s` a new campaign draws its seed at random, as before.
- The seed of a new campaign mixes the generator of the operating system with the generator and the timer of the CPU.
- Speed. A CPU with AVX2 and without ADX (Haswell) runs the AVX2 lane engines, not the portable code: 2.3 to 2.6 times the keys
  per second of the linear search, 1.8 times the steps of the kangaroo (on the test machine, not on a Haswell). The scalar step
  of the kangaroo is 14 to 16 % faster. BSGS with AVX-512 IFMA takes 10 % less time per window.
- `decrypt-key` opens one `PZENC1:` line per run, the first of the text, and says so when there are more (1.23.4: up to 64).
- `merge` writes what it merged, and a key it finds, to the log of the campaign.
- Every text fits a terminal of 80 columns (it was 128): one function wraps them, a key or a path that does not fit has a line
  of its own, and a terminal that does not say its width counts as 80. A log sent to a file or a pipe keeps one line per
  message. The helps are shorter. `list` has the columns NAME, N, MODE, STATE, PROGRESS, SPEED, LEFT (50%) and UPDATED;
  `report.txt`, `info`, the panel and the tables of `bench` are narrower. In `FOUND.txt` the public key and the campaign seed
  are on the line after their label; `private key hex:` is as it was.
- One word for one thing: the walkers of a GPU are "walkers" in its start line (`GPU[0]: N walkers (M work-items x K), ...`),
  and puzzles 161 to 256, whose coins the creator took back, are "withdrawn" in `puzzle`, `hunt -p 161` and `selftest`.
- A GPU block of a linear search that the CPU scans again is logged as "the kernel left a block to the CPU (an exceptional
  point, or more than N candidates)", not as a "numeric anomaly". `where` of a campaign that does not exist says
  `campaign 'X' not found in DIR`, as `info` does.
- The table of distinguished points of the kangaroo can have any number of entries. When memory sets `--dp-bits` it takes the
  whole `--mem` (it took the largest power of two within it, as little as half), and it grows to twice its entries or to what
  the limit leaves.
- Two options have the names that say what they count: `--block-bits` (the blocks of the linear search) and `--baby-steps`
  (the baby steps of a BSGS table). Their older names, `--chunk-bits` and `--bsgs-entries`, still work.
- `--dp-bits` with a search that is not the kangaroo, and `--baby-steps` with one that is not BSGS, are refused: they were
  silently ignored.
- The documents are in `docs/` (they were in `docs/en/`); `docs/TODO.md` lists what is still open. The release archives also
  hold `docs/RENTED.md`.
- Simpler code, for those who work on it: pzcore has the generator of the system (`pz_os_random`), the seed generator, the hex
  functions and the batch inversion of the lanes; `tests/t_kernels.c` is gone (`make test` checks `modules.txt`); the research
  tools of abandoned work left `tools/research/`. CI also tests pzpeer and pzsign, and the workflow `mainnet.yml` runs each
  week, and at each change of that code, what needs the real networks: the Electrum servers (`tests/peer/mainnet.sh`) and two
  nodes that look for each other in the BitTorrent DHT (`tests/peer/meet_mainnet.sh`). `tools/release.sh` ends with the two
  pushes to run: the commit, then the tag once CI has passed.

### Removed

- The CPU engine `avx512`: every CPU that ran it runs `avx512v`, which is 1.7 times faster. `PZ_ISA=avx512` is refused.
- Two forms of the GPU kangaroo kernel that measured slower or that no tuning picked: "tags once" (`PZ_GPU_NK` with `m`) and
  the block herd (`PZ_GPU_NK=4g`). Those values are ignored with a warning. 19 CUDA modules instead of 26; the first tuning of
  a GPU measures 8 kangaroo variants instead of 14 with CUDA, 6 instead of 12 with OpenCL.
- BSGS tables of 1.13.0 and earlier (`PZBSGS01`, `PZBSGS02`): `hunt` refuses such a `--table` file and says to delete it; the next
  run builds the table again, in half the RAM. A table holds no key, seed or progress.
- A `dp.bin` of 1.9.0 and earlier (`PZDP1` to `PZDP3`) is refused: move it away. 1.23.4 set it aside and started a new one.
- The remembered speed: the time left no longer starts from the speed of an earlier run or of the tuning. It appears 3 s after
  every engine has produced something and is provisional for its first minute. `doctor` no longer lists those speeds.
- `doctor --full` (`pzsolve selftest` runs the self-test), the lines of `doctor` on the power plan and the clock, the CPU cache
  sizes in `devices` and `doctor`, and `bench --prio-gpu` (`bench --together` reads `PZ_PRIO_GPU`, as `hunt` does).
- The tuning of the length of a GPU launch (1.20.0): every launch aims at 0.35 s. On a fast card the history of the kangaroo
  caps a launch below that anyway, and the linear kernel loses under 0.3 % at that length. `bench` and `doctor` give no launch
  length, `bench --variants` has no table of lengths, and the first tuning of a GPU is a few seconds shorter. A length after the
  variant in `gpu_tune.txt` (1.20.0 to 1.23.4) is ignored.
- `stats.csv`, and `PZ_KANG_VERBOSE` (the speeds of the CPU kangaroo steps are debug lines of the log, which `-v` shows).
- The messages that told what replaced the options removed in 1.23.0 (`--new`, `--resume`, `-H`, `--gpu-api` and the others):
  they are unknown options now, refused with exit status 2 as before.
- The Italian documents (`docs/it/`).

### Fixed

- Kangaroo: two walkers that met could part again before their next distinguished point, and that meeting was lost. The detection
  of fruitless cycles took a point that comes back in the bounce of a cycle of 2 for a cycle, depending on where each walker's
  checkpoint fell: walkers of one trail parted about once in 33 000 steps, so that a meeting was seen with probability about 1 / (1 +
  2^dp / 33 000), 20 % at 17 zero bits and almost never at the 25 and more of large puzzles and of the network of puzzle 140. The
  checkpoint is now the whole state of the walker, the same on the CPU, in the CUDA modules and in OpenCL. `pzsolve kstat 56 40 1 256
  16`: 2.12 → 1.72 √W, with `net` 2.20 → 1.52. The walk changes only where it leaves a cycle: campaigns and `herd.bin` of 1.23.4
  continue as they are, and a computer of the campaign that still runs 1.23.4 parts from the others about as often as before. A
  self-test runs two herds on the same trails at different step numbers and checks that they stay together (1.23.4 fails it).
- Kangaroo, intervals above 2^187.4 keys: the walkers on 3Q that start more than 2^189 below zero, an eighth of the herd, were refused
  when `herd.bin` was read back and started again elsewhere.
- Kangaroo: when the distinguished points could not all be written at the end of a run (a full disk), `herd.bin` was replaced anyway,
  with walkers past points that are in no file. The last `herd.bin` stays, and the run says so.
- `hunt -p N` with `-a` or `-k` of another target took the name `pN` of the puzzle's campaign: a later `hunt -p N` resumed that other
  search and, at its end, said that the whole range of puzzle N was searched without the key. Such a command now makes its own
  campaign, `pN-xxxxxxxx`, as section 5 of `USAGE.md` says; `-p N` alone refuses a campaign of another target or of part of the range
  (one named with `-c`, or a `pN` made by an earlier version) and says how to resume it.
- An encrypting campaign deletes every file of its folder but `FOUND.txt` and `campaign.conf` when it finds the key, and a new campaign
  was made in any folder that existed: `-d ~ -c Documents` closed the folder of documents to other users at the start and emptied it
  at the find. A new campaign is made only in a new folder, an empty one, or one that holds only files of a campaign.
- A user who could rename what the base folder of the campaigns holds (`-d` on a folder that others can write) could swap a campaign
  folder, once checked, for one of theirs, where `FOUND.txt` went through a temporary file they had made in advance under the name it
  would take, readable by them, and the seed into files that everyone could read. Every file of a campaign is now made by the program
  (a temporary file is never one that was there, and its name cannot be guessed) for its user alone (0600), no file of another user
  is written, and the unfinished last line of `near.txt` is cut without following a link.
- `campaign.conf` had no check of its own. A bit changed by the disk in `encrypt_pubkey` that left a point of the curve made the
  campaign encrypt the key it found to a key that nobody holds, and delete its state and its seed; a range or a `hash160` changed
  that way searched something else than what the reports showed. The file ends with a check line, and its fields are checked against
  one another (address, `hash160`, public key, range, name); a file of an earlier version, without the line, is read as before.
- `report.txt` of an encrypting campaign, and with it `pzsolve info` on the screen, showed the seed, which with the progress says where
  the key is: section 11.5 of `USAGE.md` counts the screen and its scrollback among what keeps nothing of it after the find. The
  report no longer shows it (it is in `campaign.conf` until the find).
- A key that could not be saved (`FOUND.txt` not written, or the key not encrypted) was reported as found: `report.txt`,
  `status.json`, `list` and `info` said `FOUND`, and a checkpoint taken at that moment could record its block as scanned, so
  that the next start skipped the key. They say `STOPPED`, and no state has that block as scanned. The kangaroo finds such a
  key again with the same command (in 1.23.4 a new session walked another way).
- After an encrypted find, the same `hunt` command with its `-s` shows `FOUND.txt` (1.23.4: "the given seed does not match"),
  and `where` says that the visit order went with the seed (1.23.4 printed an order made from a seed of zeros).
- `dp.bin` reaches the disk at every checkpoint (it was only flushed). A checkpoint that keeps the disk busy for more than 15
  seconds is no longer taken for a suspension of the system.
- The quick check of a CPU engine planted one key in one window: an engine that missed the keys above the centre of a window, or
  every lane of a vector but one, passed it. It plants a key in every window and wherever a window takes a branch of its own.
  When no engine passes, the search stops and says so (it continued with the portable one).
- The CPU step of the kangaroo is chosen from three samples of each form, taken in turn: one sample could pick the slower form
  for a whole run after a busy moment.
- GPU: a block of a linear search whose first centre is the point at infinity was taken for an error of the device (the CPU
  scans it now); an OpenCL launch is rounded up to a multiple of 64 work-items (the last block of a range left the driver
  work-groups of 1), and a device whose compiler refused the inline assembly builds without it from then on. macOS on arm64:
  the SHA-256 instructions are no longer probed with a sysctl that macOS 11 lacks.
- A GPU block that the CPU scans again, cut by a stop, counted all its keys in the speed: it counts those scanned.
- Two pzsolve on one computer, each with fewer threads than the cores, pinned their threads to the same cores and shared them
  (two runs of `-t 2` on 4 cores: 51 M keys/s in all, 96 M now). A run pins its threads only when it uses every core.
- A BSGS stopped while it builds its table reported the speed of the table as the speed of the search, and a time left made
  from it: the reports give no speed and "Time left: unknown".
- `near.txt`: a last line that a crash cut short is removed before the next session writes (the next line was joined to it).
- `tools/verify.sh` keeps `build/openssl`, which its own clean removed: its tests of pzsign, and of the two-party signing in
  the tests of pzpeer, were always skipped. Without an OpenCL device its sanitizer step is skipped, not counted as a failure.
- A kangaroo campaign whose `herd.bin` holds walkers but whose `dp.bin` is new (removed, or lost) warns that the points those
  walkers found are gone, instead of continuing in silence; and `herd.bin` gives at most twice the walkers of the run, so that a
  damaged or foreign file cannot make the start take the whole memory.
- A file that could not be read to its end (an error of the disk) no longer passes for a shorter file.
- A `campaign.conf` whose `chunk_bits` is above 256 or whose `dp_bits` is above 64 (a damaged file) is refused where it is read,
  with the reason, instead of further on.
- pzsign is built on OpenSSL 3.6.5 (`signer/openssl.sh`); the copy of cb-mpc, which checks the exact version for the OpenSSL
  structures it copies, accepts it, as the file those structures come from is the same in both releases (`signer/vendor/README.md`).

### Security

- pzpeer, the session of a coincidence: S, which gets the signatures of the first transaction first, could keep it to itself and
  send it to the chain whenever it liked, and the try did not count for F; so a partner S could take a fee off the prize once per
  session, for as long as the home of F went on, and a mining S kept those fees. F now keeps the coin that transaction spends
  (`HOME/pairs`) and, at its next session of the pair, counts the try as a payout that did not pay once the coin is spent in a
  block: 5 on a point and 10 in 30 days at most, as for every try; and after each such session F waits twice as long before the
  next one, from 10 minutes up to about 10 hours. NETWORK.md 7.5 says how.
- pzpeer: a partner's fee rate is taken up to twice this home's own (4 times before): every try of the payout pays it from the prize.
- pzpeer: S without a record of the pair's payout took a second transaction the partner gave as its own when it paid this home's
  address: the partner could give the second of another pair of the same home, whose coins once spent would have looked like a
  payout of this one. S that has no record signed no second of the pair, so none it is given is its own.
- pzpeer: the limit of failed signings counts a run only when the home plays P1 (S): what a failed run can leak is a bit of P1's
  piece, and nothing P2 answers depends on its own piece. A partner that spoiled the runs of a home playing P2 could use up that
  home's 10 failures in 30 days and its 64 ever (which stop the home on the network for good) at no cost; now it uses up nothing.
- pzpeer: a connection that comes in has a second for its handshake (2 before, with the request), and a node has 16 handlers (8
  before): two /24 blocks that opened connections and said nothing held every handler and closed the node to everyone else;
  four are needed now, and NETWORK.md 7.4 says what the limits leave open.
- pzpeer, the light chain: a transaction of exactly 64 bytes is taken for none in a Merkle proof and in a spend, as its bytes could
  be an inner node of the tree (CVE-2017-12842).
- pzpeer: the documents say what a home can choose of its part (F or S) once two walks met, what a party on the path of a plain
  connection to a server can do (hide, as a server can), what a flood of pairs costs at a mailbox, and what a host name given to
  `--contact` or in an `entry=` line leaves to whoever answers the DNS.
- pzsolve: `dp.bin`, `FOUND.txt`, `campaign.conf`, `status.json` and `report.txt` of a campaign are read through no link, as they
  are written, and `near.txt` is cut back through its descriptor; a `dp.bin` that is a link stops the campaign with the reason. The
  folder of a campaign is checked and made private through its descriptor, not by its name twice.
- pzsolve: when a campaign that found its key deletes its files, only the files the program itself writes go, by their exact names
  and endings (`.bak`, `.tmp`, `dp.bin.vN`): a `FOUND.txt.old` or a `report.txt.2025` the user kept in the folder stayed before
  only by chance of its name.

- An encrypting campaign that finds its key keeps `FOUND.txt` and `campaign.conf` without its seed, and deletes every other file
  of its folder. 1.23.4 left the reports and the log, which say how far the search got: with another copy of the seed (every
  computer of a `--part` split has one, and `-s` leaves one in the history of the shell) that gave the key back in under a
  second. No last report is written, and the exit status of `--on-found` is on the terminal only.
- If the program ends between the find and the deletion (a second Ctrl-C, `kill -9`, a power cut), the next `hunt` or `merge` of
  the campaign deletes the files before it shows `FOUND.txt`. On Windows a console closed at the find waits for the deletion.
- A `--part` campaign no longer prints its seed in the log at every start, and at an encrypted find the copies of the seed in
  memory are wiped.
- Windows: the folder of a campaign is its owner's alone, as on Linux and macOS. A folder made under `C:\` let every user of the
  machine read the key and the seed and change `campaign.conf`. A folder that another user made is refused, and the folder must
  be on NTFS.
- `dp.bin` of a kangaroo campaign, whose distances lead to the key, is made for the user alone (mode 0600), as `FOUND.txt` is.

## [1.23.4] — 2026-11-14

Fixes from a second review of the program, each case tried as an attacker would. Campaigns of 1.23.3 resume as they are.

### Security
- `merge` of an encrypting campaign that found the key cleared nothing: the seed and `dp.bin` stayed, and the key came back in two
  seconds. `merge` now ends as `hunt` does: the seed goes from `campaign.conf`, the state and `dp.bin` are deleted, the folder must be
  its owner's alone, and the command fails when `FOUND.txt` cannot be written.
- Encryption added to a campaign on resume left the seed in `log.txt` (the line of `--part`): those lines are taken out of the log.
- The files of a campaign (the lock, the log, `stats.csv`, `dp.bin`, the temporary files) are never opened through a link: a folder
  copied from elsewhere could hold one that points at another file of the user, which the lock emptied. The log and `stats.csv` are
  made for the user alone.

### Fixed
- A key that could not be encrypted at the find (the system gave no random numbers) left a `FOUND.txt` saying "not saved" and wiped
  the campaign, whose next run then said "found" without searching. Now nothing is written and the state stays as it was, so that a
  new search finds the key again.
- For the kangaroo, a key that could not be written to `FOUND.txt` is no longer said to be found again by the same command: a new
  session walks another way.

## [1.23.3] — 2026-11-13

Fixes from a complete review of the program. Campaigns of 1.23.2 resume as they are.

### Security
- An encrypting campaign (`--encrypt-pubkey`) left behind what gave the plain key back: the state said where the search stood at the
  find and the seed gave the order of the blocks, so whoever read the folder afterwards found the key again in a tenth of a second.
  At the find the seed is now replaced with zeros in `campaign.conf` and left out of `FOUND.txt` and of the log, and `state.dat`,
  its copy and `dp.bin` are deleted. A copy of the folder made before the find still holds the seed (USAGE 11.5).
- The folder of a campaign is its owner's alone (mode 0700), and a folder that belongs to another user is refused: other users of the
  machine could read the state of a search, or plant a folder with links and a configuration of theirs.
- The scratch folders of the kangaroo self-tests (`pzkang*` in the temporary folder) are cleaned up only when they are real folders of
  this user, and links are never followed: another user could plant one whose cleanup deleted this user's files.
- Windows: the libraries of the GPU drivers (`nvcuda.dll`, `OpenCL.dll`) are loaded from the system folder only, and `powercfg` is run
  by its full path. On a machine without that driver Windows went on to the current folder, so a campaign folder holding a file of
  that name (a share, a downloaded archive) ran it inside pzsolve. On macOS the OpenCL loader of Homebrew is opened by its full path
  for the same reason. `PZ_CUDA_LIB=PATH` names a CUDA driver to load by its path (the tests give their simulated driver this way).

### Fixed
- A key found while the disk was full was lost: `FOUND.txt` could not be written, yet the state recorded the block as searched, and the
  next start ended "completed without the key". A campaign now keeps two blocks of the disk for `FOUND.txt` (`reserve.bin`) and gives
  them back at the find; if the file still cannot be written, the state is left as it was before the find, so that the same command
  finds the key again, and the exit status is 2.
- Linear search on a GPU: the size of a launch could stop adapting to the device (it was compared with a claim that the scheduler had
  rounded down to 1024 keys).

### Tests
- `tests/e2e.sh`: links planted in the scratch folders, a find on a full disk, the mode of the campaign folder and `reserve.bin`, and
  what an encrypting campaign leaves after a find. `tools/verify.sh`: a `nvcuda.dll` beside the Windows exe is not loaded.

## [1.23.2] — 2026-11-08

### Added
- When a key is found, a few lines under the box congratulate the finder and give the donation addresses of the README (Bitcoin and
  Lightning), with a pointer to the README of the official repository to check them against. They are not shown when the key could not
  be encrypted and was lost.

## [1.23.1] — 2026-11-07

### Changed
- `report.txt` and `status.json` are rewritten once a minute, together with the checkpoint, instead of every 5 seconds: the panel on
  the screen still updates every second, and the files are still written 2 s after the start, after a system suspension and at the end.
  A campaign folder kept in a synced folder (OneDrive, Dropbox, Google Drive) or on a network disk is no longer uploaded every few seconds.

## [1.23.0] — 2026-11-05

### Removed
- Eight options of `hunt` that had no use in a normal campaign. Each one is now refused with exit status 2 and a message that says what
  to use instead (USAGE.md 3):
  - `-H`/`--hash160`: give the address with `-a`.
  - `--new` and `--resume`: `hunt` creates the campaign or resumes it.
  - `--report-interval` and `--checkpoint-interval`: the panel is updated every second, the state is saved every 60 seconds.
  - `--gpu-api`, `--no-tune`: the environment variables `PZ_GPU_API` and `PZ_NO_PROFILE`, as before.
  - `--isa`, `--prio-gpu`: the new environment variables `PZ_ISA` and `PZ_PRIO_GPU`, same values. `bench --together --prio-gpu` stays.
### Changed
- `help hunt` lists the options most campaigns need first and the others under "ADVANCED".
- A test build reports its own version, `X.Y.Z-test.COMMIT`: a build from a commit that is not the release tag no longer shares the saved
  GPU tuning and machine profile with the release (RELEASING.md).
- `tools/verify.sh` runs its sections in parallel (`-j N`, default the number of cores): about 15 minutes instead of 50 on four cores.

## [1.22.0] — 2026-11-05

### Added
- `campaign.conf` gets `requires=X.Y.Z` when the campaign encrypts the key: a version older than that refuses to resume it instead of
  writing the key in plain. Versions 1.21.0 and 1.21.1 do not know the line and still ignore it (ALGORITHMS.md 12.5).
- `docs/RENTED.md`, with its Italian translation: the checklist for a computer you do not control, from the checksum of the binary to
  `decrypt-key` at home. The README has a table of what was measured, on which machine and in which version.
- `tools/check_docs.sh` keeps the English and Italian guides in step (sections, options, variables, links); run by `verify.sh` and the CI.
### Changed
- The release workflow refuses to publish unless the CI has passed on the exact commit; the macOS Intel binary is built on the Apple
  Silicon runner and self-tested under Rosetta (the Intel runners of GitHub are scarce and being retired).
- Sources: `platform.c` is `platform_posix.c` and `platform_win.c`; `main.c` keeps `main`, the dispatch and the help texts, the commands
  are in `cmd_*.c`; the interleaved form of the linear kernel left `pz_linear.cl` for `tools/research/`. No change of behaviour (output
  byte-identical to 1.21.1 on every command).
- Tests: the timing checks of `tests/e2e.sh` and `tools/verify.sh` wait for a state with a deadline instead of sleeping a fixed time,
  so a loaded machine no longer gives false alarms.
- CHANGELOG: the entries from 1.19.0 on say what changed in a few lines and point to RESEARCH.md for the measurements.

## [1.21.1] — 2026-11-04

### Fixed
- A file size limit (`ulimit -f`) no longer kills the program: the write past the limit fails like a full disk, is logged, and the session
  is saved. The two write signals are ignored for every command, `merge` included.
- The box printed when the key is found no longer says "saved in" when `FOUND.txt` could not be written: it says that the key was not
  saved and must be copied from the screen (plain and encrypted).
- Ctrl-C during the one-time tuning of the GPU kernels stops it at once (the default variant is kept and nothing is saved) instead of
  being ignored until the measurements end.
- Documentation and help texts: the Italian guide describes the tuner of 1.20.0; the exit status of `merge`, the log lines of the machine
  profile, the sizes in ARCHITECTURE.md, the default of `--part` and the memory rule of `merge --mem` are corrected; `FOUND.txt` has no
  0600 permissions on Windows.

### Changed
- Source and tests, no change of behaviour: every file says in its first line what it holds, its parts are in reading order with a section
  comment each, names say what they hold or do (`deep` to `full` in `doctor`, `load_chunk` to `load_block`), five unused functions and two
  macros are gone, and the steps of the tests have names.
- Internal reorganization, no change of behaviour: `gpu_tune.c` is split into the tuner, the benchmark (`gpu_bench.c`) and the self-test of
  the choice (`gpu_tune_selftest.c`), and the encoding of a GPU kernel variant lives in `gpu_variant.c`, so that a new variant is one table
  row. The output of every command, the files, the codes of the variants and the saved choices are the same as in 1.21.0 (checked on `help`,
  `version`, `selftest`, `bench --variants`, `decrypt-key` and a harness over 1152 device configurations); the kernels and the PTX modules
  are untouched. ARCHITECTURE.md section 1.

## [1.21.0] — 2026-11-01

### Added
- Encrypting the key that is found, for computers that someone else controls: `hunt` and `merge` take `--encrypt-pubkey HEX` (66 digits
  compressed, 130 uncompressed) or `--encrypt-password` (typed hidden, twice; the public key is made from it), and the box on the screen,
  `FOUND.txt` and `log.txt` then carry only a line `PZENC1:...` (ECIES on secp256k1, Base58Check), safe to send anywhere, and never the key
  nor its public key. An invalid key stops the command before anything is created; the program never falls back to showing the key.
  USAGE section 11, ALGORITHMS section 12.
- The public key is stored in `campaign.conf` (`encrypt_pubkey`, written only when it is used: the files of other campaigns and of older
  versions are unaffected); a resumed campaign uses it, a different key is refused, a campaign started without one can be given one on
  resume. Core dumps are turned off (Linux, macOS; on Linux the process is also non-dumpable), the key is wiped as soon as the line is
  made, and the password buffers and the scrypt memory are locked in RAM when the system allows it.
- `--on-found COMMAND` runs a command once, with `/bin/sh -c` (Windows: `cmd.exe /c`), after `FOUND.txt` is written, in a thread of its
  own (at most 120 seconds; the search does not wait for it), with `PZ_FOUND_SEALED`, `PZ_FOUND_ADDRESS`, `PZ_FOUND_PUZZLE`,
  `PZ_FOUND_CAMPAIGN` and `PZ_FOUND_FILE` in its environment, never the key. It is not stored in the campaign: give it at every start.
- New commands `encrypt-keygen [--random]` (the public key from a password, or a random key pair; a warning under 12 characters) and
  `decrypt-key [--raw-key] [--address A] [FILE | -]` (finds every `PZENC1:` token in a file or a pasted text, says "wrong password" by key
  id before trying, prints the key, its WIF and its two addresses, and checks the key against the `address:` line or `--address`: exit
  status 1 on a mismatch or a wrong secret, 2 when the input is not usable). The password is read with the echo off, never from an argument.
- pzcore: `seal.h` (HMAC-SHA256, HKDF-SHA256, PBKDF2, scrypt, a constant-time comparison, a wipe the compiler cannot remove, the seal and
  its opening) and `pz_ec_mul`, tested with the vectors of RFC 4231, 5869 and 7914 and an independent Python generator. Tests `t_kdf`,
  `t_seal`, `t_encrypt`, the encrypted key in `selftest`, the end-to-end cases of the three modes and `tests/pty_seal.py` for the hidden
  prompt; `PZ_TEST_SEAL_LOG2N` (tests only, with a warning) lowers the scrypt cost.

### Changed
- When the key is encrypted, `FOUND.txt` no longer carries the public key of the key found (nor the private key): it has the date, campaign,
  puzzle, address, seed, version, the key id and the encrypted line. Without `--encrypt-pubkey` or `--encrypt-password` everything is as before.

## [1.20.1] — 2026-11-01

### Added
- Legal notice: `pzsolve version` also prints the copyright, the license and the warranty disclaimer, and the main help ends with them.
  The new `NOTICE` file adds two terms under section 7 of the AGPL (whoever conveys pzsolve keeps the notices and marks a modified version
  as different from the original); the README states them, and the pzcore folder has its own `NOTICE` and `LICENSE`.

### Changed
- pzcore carries the copyright and the license of the project in its own files: the `SPDX-FileCopyrightText: 2026 Leonardo Boulay` line
  next to every `SPDX-License-Identifier`, also in the generated test files, and `lib/pzcore/LICENSE`.
- Documentation: the README (English and Italian) mentions `bench --variants` and says that `make ARCH_NATIVE=1` does not make the program
  faster: the engine is chosen at run time and the GPU kernels are compiled by the driver (measured on an AVX-512 IFMA machine, the same
  speed within the noise of `bench`).

## [1.20.0] — 2026-11-01

### Added
- `bench --variants [--turns N]`: every variant of the linear and kangaroo kernels of each GPU, measured fairly in one run (3 s of warm-up,
  then three turns: in order, reversed, in order), one table per kernel with the code that `PZ_GPU_HALF` or `PZ_GPU_NK` takes, the rate of
  each turn, the median, the tuner's saved choice and what its rule would pick, then the rate of the variant in use at launches of 0.15 to
  1.4 s. Nothing is saved unless `--retune` is given too. `bench` also prints the launch length of each kernel. USAGE section 7.5.
### Changed
- Panel: with more than four GPUs, or when their names do not fit the terminal, the speed line gives their sum with the least and the
  greatest (`GPU x8: 7.21 G (870.12 M to 912.33 M each)`) instead of a rate per card; `report.txt` and `status.json` list every worker.
- GPU tuning: 3 s of warm-up, the variants measured in turns (in order, reversed, in order, so that the drift of a laptop clock weighs the
  same on all), the median of each, the default kept unless another is more than 1 % faster, and among the variants within 1 % the largest
  window (the most walkers per work-item for the kangaroo), since on the RTX A2000 windows 256 and 512 measure the same in `bench` and 512
  is faster in a campaign. The log gives the code to force the choice. About a minute per kernel once, then saved. ALGORITHMS section 5.
- GPU launches: their length is tuned per device (the shortest of 0.15, 0.35, 0.7 and 1.4 s within 1 % of the best) instead of the fixed
  0.35 s of 1.19.x, and saved in `gpu_tune.txt` next to the variant (a line of 1.19.x without it means 0.35 s). The speed of a GPU on the
  dashboard and in `bench --together` is taken between the ends of its launches, so that long launches do not make it swing. Measured on
  simulated devices only. ALGORITHMS section 5.
- GPU kangaroo: a second form of the metadata of a step, "tags once" (`PZ_GPU_NK` with `m` after the letter: `128m`, `128bm`, `128cm`), as
  variants the tuner measures next to the kernels of 1.19.2, which stay the default (every module byte for byte the PTX of 1.19.2). On the
  RTX A2000 Laptop (`bench --variants`, medians of three turns) `NK` 64 quads with the tags once gives 922 M steps/s against 896, the
  tuner's pick (+1.5 % over 1.19.2's best), while `NK` 128 quads loses (743 against 908). Six more PTX modules, 243 KB more in the
  executable. The byte audit of the step and the measurements: RESEARCH.md section 5.
- CUDA linear search: three forms were built and timed on the RTX A2000 Laptop with `bench --variants` and none is kept: two that move hash
  work onto the FMA pipe (863.6 against 875.0 M keys/s and 808.2, window 512 with the register cap) and one with the hash of a pair of
  keys and the curve arithmetic of the next in one instruction stream (851 against 888; it stays in the source under `PZ_INTERLEAVE`, no
  module uses it). The CUDA linear kernels are those of 1.19.2. The issue model, the floor of the hash160 filter and the counts: RESEARCH.md section 5.
- Documentation: RESEARCH.md 8.14 searches once more for a lower constant of the kangaroo (the literature from Pollard 2000 to 2026 and
  ten ideas priced in the exact pair model and the walk model): none reaches 1 % under the constraints of a campaign, and the program is
  unchanged. New scripts in `tools/research` (`ksched.py`, `kprecomp.py`, `klambda.py`, `kideal.py`, the option `cheap=1` of `kwalk.c`).

## [1.19.2] — 2026-10-31

### Changed
- CPU, AVX-512 IFMA lanes: four masks that did nothing are gone and a product with an added term starts from that term. Measured on one
  thread (Sapphire Rapids class Xeon): kangaroo lanes +1.8 %, pairs +1.3 %, linear search +0.9 %. Same results bit for bit. RESEARCH.md
  10.8 also records the attempt to schedule the IFMA curve step by hand, none of it faster on every processor model.
- CUDA linear search: the energy model per key from the SASS (`tools/research/sass_energy.py`) and the measurement on an RTX A2000 Laptop
  of the three changes it suggested: one cost 2.8 % and the others did not win it back, so the CUDA linear kernels are those of 1.19.0.
  RESEARCH.md section 5.
- `tools/gen_ptx.py` compiles every module in a process of its own (in one process the output of the largest module changed between runs,
  and `--check` failed at random). The callseq comments of all the modules are renumbered; no instruction changes.
- GPU kernels, GPU tuning and the choice of CPU threads and GPUs are those of 1.19.1; the tuning is saved per version, so the first run of
  this version measures the GPU variants again.

### Added
- GPU kangaroo: a *block herd* kernel variant (`kang4g`, "NK 4 block herd"), forced with `PZ_GPU_NK=4g`: 4 walkers per work-item in
  registers for the whole launch and one field inversion per block of 128 work-items and round, so a step touches the device memory only
  for its 2-byte history. Bit-exact against the CPU; slower than `NK` 128 quads on the A2000, as the model expected, so no tuner measures
  it. ALGORITHMS section 5, RESEARCH.md section 5.

## [1.19.1] — 2026-10-30

### Changed
- Linear search: the default size of the blocks is as large as the range allows, with at least 16 blocks for each share of `--part` and at
  most 2^36 keys (a range of 2^36 keys now gets blocks of 2^32, was 2^24): a GPU launch cannot cross a block, and with blocks of 2^24 keys
  an RTX A2000 Laptop ran 647 against 827 M keys/s. The value depends on the range and the number of shares only; existing campaigns
  keep the value in `campaign.conf`; BSGS and the kangaroo are not changed. **Upgrade note.** The computers of a `--part` split must have
  the same block size: if one of them runs a version before 1.19.1, give `--chunk-bits` explicitly on all of them.

## [1.19.0] — 2026-10-30

### Changed
- CPU linear search, lane engines: the hash filter has fewer operations on the two vector ports (the majority function of SHA-256 is one
  `vpternlogd` with AVX-512, the RIPEMD-160 round constants are broadcast operands from a table). Measured on one thread: avx512i +2.0 %
  (275 to 269 instructions per key), avx512v +1.2 %; AVX2 and SSE2 within 0.1 %. Same digests, same candidates.
- Documentation: RESEARCH.md 10.7 records what was measured and dropped (the step of the next points interleaved with the hash of the last
  batch, the compiler variants for the engine object) and why the second thread of a core adds 9 to 12 % on the laptop of 10.5.

## [1.18.0] — 2026-10-30

### Changed
- CUDA linear search: the additions of SHA-256 and RIPEMD-160, the carries out of the field addition chains and the normalization of x
  are `IMAD` with a multiplier of 1 read from the constant bank, so they run on the FMA pipe, which was idle three quarters of the time,
  and the ALU pipe that bounds the kernel keeps only the rotations, the logic and the carry chains: per key on sm_86 2249 to 1743
  ALU-pipe instructions and 515 to 1385 FMA-pipe ones (3155 in all, was 2791), modelled time per key -20 to -23 % (RESEARCH.md section 5
  has the model, checked against the 793 M keys/s of the A2000, the budget per phase, and why the borrow of a subtraction cannot be
  taken that way: `ptxas` carries the inverse of the PTX borrow, which the first test build read wrongly on the card). Counted with
  ptxas; measured on an RTX A2000 Laptop: 793 to 882 M keys/s in `bench` (+11 %), self-tests passing. The register-capped variants no
  longer spill; the kangaroo kernels are unchanged; the OpenCL kernels compile to the same code as before.

## [1.17.0] — 2026-10-30

### Changed
- AVX-512 IFMA lanes (linear search and kangaroo): the subtractions that follow a product (`x3 = λ² − x − x'`, `y3 = λ·t − y`) go into the
  product as a term added before its reduction, so their carry pass, a stage of the dependency chain of every point, is gone. Measured on
  one thread: linear search avx512i +2 % (the curve part alone +7 %), kangaroo avx512i +3 to +4 %, avx512i2 unchanged; 280 to 275
  instructions per key (kangaroo lane step 143.2 to 141.1). The 29-bit engines are unchanged.
- Kangaroo: where RAM does not set `dp-bits`, the automatic value is one bit lower (the overhead term goes from 0.01 to 0.005 of `√W`):
  the delay of the last distinguished point, about `0.95·K·2^dp-bits` steps (measured in the walk model and on the real curve, RESEARCH.md
  8.13), falls from 0.7 % to 0.35 % of the expected steps on average, for twice the table and twice the `dp.bin`. CPU herds and GPU herds
  up to 2^20 walkers on machines with 32 GB and more are affected; with 2^22 walkers memory sets `dp-bits` below 128 GB and nothing changes.
  The jumps, the walks and the format of `dp.bin` are unchanged: campaigns resume as they are, and the points already recorded stay valid.
- `pzsolve kstat` prints the standard error of the mean.
- The build refuses an incompatible pointer type (`-Werror=incompatible-pointer-types`): GCC only warns about it by default, and a call
  with the address of a pointer instead of the pointer reads the wrong memory.
- Documentation: RESEARCH.md 10.6 has the cycle model of the lane engines (ports, the AVX-512 clock, where the cycles of a key go) and the
  changes that were measured and dropped; 8.13 records the last percent of the kangaroo constant: finer start bands gave 0.8 ± 0.3 % on the
  real curve and 0.23 % in the exact model of the puzzles, below the bar for a change of the walk, and the finding that a resume draws new
  starts, so the bands and shares are not part of what a resume needs (`tools/research/kang_schema3f.txt` keeps the layout).

## [1.16.0] — 2026-10-30

### Changed
- The first-run measurement of CPU threads and GPUs also tries one CPU thread fewer per CUDA device, and leaves out a GPU whose loss is not
  measurable (a configuration without it within 1 % of the best, confirmed in alternating pairs like a faster one): on a laptop such a
  device costs more shared power than it returns. Measured on an i7-11850H with an RTX A2000 and an Intel UHD: the integrated GPU gave
  16 M keys/s and cost the other GPU 90 M; without it the linear search went from 865 to 948 M keys/s. `--retune` redoes the choice.
- Documentation: RESEARCH.md 10.5 models the linear search on that laptop against the owner's measurements: port floors of Tiger Lake
  (112 cycles per key against 158 measured), why SHA-NI does not pay there, the issue ceiling of the A2000 (the kernel at 73 % of its
  ALU pipe), power sharing between CPU and GPU; what the options do.

## [1.15.1] — 2026-10-29

### Fixed
- OpenCL on GPUs other than AMD (Intel, NVIDIA through OpenCL): the add-with-carry and subtract-with-borrow helpers of the field
  arithmetic went through a 64-bit sum, which the Intel Xe-LP compiler got wrong in a chain of eight: the start-up self-test reported
  "operation 3 differs from the CPU" and the device was excluded. They use 32-bit operations only now. Reported on an Intel UHD (Tiger Lake).

## [1.15.0] — 2026-10-29

### Changed
- CPU kangaroo: x and y of a step are made canonical by the fast reduction (the full one only for a vector with a lane that needs it); the
  jump coordinates are stored as `K1 − c`, so the subtractions of the step become additions; on AVX2 the jump entries are read as rows and
  transposed. Measured on one thread against 1.14.0: avx512i2 +7.2 %, avx2v +5.3 %, avx512i +4.0 %, avx512v +2.7 %. The jumps, the walk
  and `dp.bin` are unchanged.
- BSGS with AVX-512 IFMA: the x of a giant step is made canonical by its top limb, about 5 % faster.
- Kangaroo walker starts about twice as fast: herd starts are made affine 64 at a time, and every `k·G` uses signed 8-bit comb windows (at
  most 32 additions instead of 64; table 264 KB, was 61 KB). A GPU herd of 2^22 walkers needs about 26 s of CPU time to start instead of 52.
- GPU kernels: a subtraction from a normalized value skips its second correction (CUDA kangaroo step 1167 to 1132 instructions, linear
  search -1 % per key on sm_86; one spill of `kang128b` is gone).
- OpenCL on AMD GPUs (gfx9 to gfx12): the field product in inline assembly on `v_mad_u64_u32` with its carry out (multiplication -22 %,
  kangaroo step loop -11 %, linear loop -17 % in instructions). A build or a start-up self-test that fails with it falls back to the C form.
- GPU figures are instruction counts (ptxas, clang for AMD); not yet measured on a card.
- Documentation: RESEARCH.md 10.4 and section 5 log what was measured, including the tables that do not pay (the jump table in L1 or in
  shared memory, a larger linear window, precomputed hash words, per-jump constants).

## [1.14.0] — 2026-10-29

### Changed
- **Upgrade note.** BSGS tables are saved as `PZBSGS03`, which 1.13.0 and earlier cannot read. `PZBSGS02` and `PZBSGS01` tables are still
  read and used as they are.
- BSGS: the baby-step table keeps a 32-bit tag in 4-byte cells (16 per cache line, 70 % in use): 5.7 bytes per baby step instead of 11.4, so
  twice the baby steps fit in the same RAM. When a tag matches, the baby index is found again by a small search, a few milliseconds about once
  per 3·10^8 giant steps. Measured: 0.78 of the time per giant step at equal table size, and about half the time per key when RAM limits the
  table (2^51 keys with `--mem 0.05`: 3.5 s to 1.2 s). With 128 GB BSGS now pays off up to about 2^71 keys instead of 2^69.
- Faster field inversion on the CPU: divsteps in variable time instead of an addition chain (about 4 times faster), and the SIMD lanes are
  inverted together through one scalar inversion. Herd start about twice as fast; a walker start needs one inversion instead of two.
- Faster lane arithmetic: the canonical reduction needs two carry passes instead of four; subtractions that only feed a product skip their
  carry pass; on AVX2 the column sums of a product are no longer reordered and spilled by the compiler.
- Faster lane kangaroo: x3 and x − x3 come from the denominator with lazy carries, and restarted walkers are found a vector at a time.
  Measured on one thread against 1.13.0 (interleaved runs): about +38 % on AVX2 lanes, +18 % on AVX-512 lanes, +10 % with IFMA.
- Faster CPU linear search: x and the parity of y are made canonical by a fast path; the filter compares hash160 word 2, which needs four
  fewer RIPEMD-160 steps; the lane engines hash eight batches at a time; with IFMA the batch inversion runs as two chains of products; on
  AVX-512 the field products are inlined; on AVX2 the byte swap and the rotations by 8 are one byte shuffle; the scalar engines form
  x(C)+x(i·G) once per pair. Measured on one thread against 1.13.0: avx2v about +25 %, avx512v about +20 %, avx512i +12 %, avx2 +10 %,
  avx512 +9 %. BSGS giant steps on lanes: +4 to +13 % from the same arithmetic.
- GPU (CUDA): one `IMAD.WIDE` per limb product in the field multiplication and square (multiplication 235 to 121 instructions); the modular
  inversion does its divsteps in variable time (about 14,600 instead of 22,000 instructions per warp); the jump table is read with 16-byte
  loads; RIPEMD-160 byte swaps are one `PRMT`; x3 on one pair of borrow chains. Instructions per kangaroo step on sm_86: 1868 to 1167
  (-38 %); per key of the linear search: about -18 %. Counted with ptxas, not yet measured on a card; the tuner picks the fastest variant.
- GPU linear kernel: filter on hash160 word 2, and the keys that pass are hashed again in full on the device, so a hit matches all 160 bits.
- OpenCL on AMD GPUs (and pocl): field arithmetic on add-with-carry chains, 40 to 49 % fewer instructions per kangaroo step (static counts
  for gfx906, gfx1030, gfx1100). NVIDIA through OpenCL and Intel keep the portable code.
- `bench`: kangaroo ceilings computed from about 1300 instructions per GPU step instead of 2200.
- Documentation: the expected cost of the kangaroo at the scale of the open puzzles is about 1.04·√W (was 1.02, from a run of 300 trials);
  RESEARCH.md 8.12 splits the cost from the counting bound 0.67 to the measured 1.06 and lists the ideas measured and dropped (longer jumps,
  other jump distributions, finer bands, other species); 8.11, 10.2 and 10.3 and section 5 log every measurement of this release.
- Research tools: `tools/research/kwalk.c` (the walk of schema 3 with the split of its cost) and `tools/research/kcover.py`.

## [1.13.0] — 2026-10-29

### Changed
- **Upgrade note.** Every command refuses the options it does not use (for example `list -t 7`) instead of ignoring them; `--mem` must be
  at least 0.001 (GiB); `merge` exits with 2, not 1, when a file cannot be merged. Scripts that relied on the old behaviour must be adjusted.
- The kangaroo table of distinguished points uses 16 bytes per entry instead of 32: it keeps the index of the point in `dp.bin` and reads the
  distance back when two kinds of walkers meet. Where memory sets `dp_bits` it is one bit lower, which halves the delay before a collision is
  seen. Modelled with 2^22 kangaroos on puzzle 140: 1.10 to 1.08 times the square root of the range with 32 GB, 1.15 to 1.10 with 16 GB,
  1.23 to 1.15 with 8 GB; 1 % or less with 2^20 kangaroos or 64 GB and more. Measured on 2^40 and 2^44 keys with a small `--mem`: 8 to 9 %
  fewer steps. `dp.bin` is unchanged; points that are in no log keep a full copy, so a solve is never lost.
- CPU threads go to distinct physical cores first for every thread count (`-t N`, the machine profile, `bench`), not only with `--limit`.
  This matters where the two threads of a core are numbered next to each other (Windows, Intel hybrid CPUs).
- Kangaroo on CPUs with SMT: the mixed layout (vector step on the first thread of each core, BMI2/ADX step on the other) is measured at
  start-up and used when it is at least 3 % faster (+14 % on the CI runner). `PZ_KANG_MIX=0` turns it off, `=1` forces it.
- BSGS: the table is built in blocks sized to the table and the threads, so small tables use every thread (`bench`: about 3 times faster on 4
  cores). The table is the same.
- GPU kangaroo: the tuner also tries wider herds (4 and 8 times the work-items per compute unit with OpenCL, at most 128 per unit on Intel
  GPUs; 512 threads per SM on CUDA cards with more than about 80 SMs); a launch runs up to 256 rounds when the device memory allows and reads
  its two counters in one transfer; the replay at the end of a launch loads the jump history 8 entries at a time. Correctness checked on the
  simulated CUDA driver and on pocl; the gain on real cards is not measured yet.
- CUDA linear search: the register-capped variants get a grid of 4 blocks per SM, the occupancy they were built for.
- Terminal output:
  - the kangaroo start-up is one line with grouped digits (the internals with `-v`);
  - GPU tuning prints one line per GPU and kernel, with the rates of every variant in `log.txt`;
  - the jump table id is shown with any `--node`, 0 included;
  - a completed campaign is shown as completed, and resuming it prints one line and exits with 1 instead of running a session;
  - usage errors show the usage line of the command;
  - the main help has one line per command, and `hunt --help` documents every option and the complete rule of `-m auto`;
  - `info` and finished campaigns show no rows of zeros; chance windows stop at the first 100 %; a range size is written `2^k` only when
    it is exact;
  - tables of `bench --together` are never wrapped;
  - a GPU runtime switched off by `PZ_NO_CUDA` or `PZ_NO_OPENCL` is reported as disabled.
- The thinning of the table of distinguished points is an information, not a warning: it is expected in about one run in five where memory
  sets `dp_bits`.
- Documentation: shorter guide (the option list is `pzsolve hunt --help`), a glossary, the GPU memory of the kangaroo (40 MiB plus 256 bytes
  per kangaroo), `--mem` in GiB; release archives ship only the user documents.

### Fixed
- A failed opening of `dp.bin` for a reason other than a missing file (permissions, disk error) recreated it empty.
- A thread count in `machine_profile.txt` beyond the worker limit stopped the kangaroo with "too many workers".
- `doctor` on an empty campaigns folder, and `--mem` below 32 bytes, did undefined operations.
- `log.txt` got two "final state" lines in log mode and none with the panel; log records written to a file or a pipe were split; `--ui line`
  and `info` ignored the terminal width; the panel stopped at 110 columns instead of 128.
- The first-run measurement wrote its kangaroo set-up into the log of the new campaign.
- `split` and `puzzle --rate` accepted speeds with blanks, a sign or hexadecimal digits.
- Messages: a foreign `dp.bin` is "left as it is", a log with another jump table means "another seed", GPUs are always named `GPU[n]`;
  `FOUND.txt` writes the key with `0x`.

## [1.12.0] — 2026-10-29

### Removed
- `--limit 100` is refused (no `--limit` means no limit, as before). Scripts that passed 100 must drop the option.

### Changed
- **Upgrade note.** The kangaroo log `dp.bin` now starts with `PZDP5` and records the jump table: versions before 1.12.0 cannot read a log written
  by 1.12.0. Logs written by 1.9.1 to 1.11.0 (`PZDP4`) are still read, appended to and merged.
- Faster hash160 stage: the filter on the first word of the hash no longer computes the unused part of RIPEMD-160, the SHA-256 round constants
  are read as broadcasts from memory and the byte swap is one shuffle on AVX-512. Instructions per key: -7.4 % (AVX-512), -3.6 % (AVX2); time
  measured in interleaved runs: about -4 % on both.
- Faster lane kangaroo: the second pass of a step reads only the parts of the jump it needs. Time per step: -4.5 % (AVX2 lanes), -3.8 %
  (AVX-512 lanes); about -2 % of instructions on the IFMA variants.
- The kangaroo picks its distinguished-point density with a margin of 1.3 instead of 4 when memory decides it, now that the table is thinned in
  place: the expected cost on machines where memory sets `dp_bits` drops (modelled, puzzle 140 with 2^22 kangaroos: 1.19 to 1.10 times
  the square root of the range at 32 GB, 1.33 to 1.15 at 16 GB), and `dp.bin` grows 2 to 4 times.
- `merge` refuses a log written with another jump table (another seed or another setup) instead of merging points that can never meet.
- Terminal output reviewed: fewer lines at start-up (one line per GPU, the machine profile only when it changes something, the jump table id
  only with `--node`) and at the end (the path of `FOUND.txt` once, no time left after the end); one format for numbers, percentages,
  durations and labels; output wraps at the width of the terminal (at most 128 columns); every command has a short help
  (`pzsolve help CMD`, `CMD --help`); errors say what to do next; `where` says whether the key was already scanned; `info` and `list` show
  the time left at the last speed for a stopped campaign and hide it for a finished one. Labels of `report.txt` changed slightly (the keys of
  `status.json` did not; its ETAs are null when beyond the model).
- The documentation describes what the program does now; history and discarded variants are in `docs/RESEARCH.md`; the Italian guide has
  the same sections as the English one.

### Fixed
- Windows: a `dp.bin` larger than 2 GiB could not be cut back after a torn write (resume failed) or, above 4 GiB, was cut to the wrong size.
- The kangaroo now warns when it has done 5 times the expected effort without a collision (wrong public key or range) instead of showing
  "100 %" and "<0.1 s" forever.
- BSGS: the speed shown after the table was built was the speed of the baby steps, and so were the time left and `list`.
- Custom targets were shown as "puzzle #0"; the BSGS notice about GPUs was printed without any GPU; the panel cut words at 80 columns;
  `help CMD` printed the main help; `split` refused decimal speeds such as `1.5G`.
- A big batch of points from a GPU could write the kangaroo log while holding the table lock.
- A fatal error could leave a torn line at the end of `log.txt` when another thread was logging at the same moment.
- The CI check of the puzzle database failed where Python's hashlib lacks RIPEMD-160 (`tools/ref.py` has its own now).

## [1.11.0] — 2026-10-28

### Added
- Exit status of `hunt`: 0 key found, 1 search finished without the key, 130 interrupted (Ctrl-C, SIGTERM, SIGHUP), 2 error. A failed final
  state save is now 2.
- A fatal error is also written to the `log.txt` of the campaign, so after a crash the log says why the run stopped.
- `tests/t_env.c` and the sanitizer flag `float-cast-overflow` in the sanitizer builds.

### Changed
- BSGS: the baby-step table is made of buckets of 8 cells (one cache line) at 70 % load: 11.4 bytes per baby step instead of 12.3, and a
  lookup compares the 8 tags of a cache line at once instead of walking a run of cells. The search is 20 to 30 % faster at equal RAM
  (measured on tables from 256 MiB to 3.5 GiB; on builds without SSE2 only the 8 % more baby steps remain). Tables are saved as `PZBSGS02`;
  those of earlier versions (`PZBSGS01`) are still read and used as they are (they need 12.3 bytes per baby step), but earlier versions
  cannot read the new files.
- The kangaroo thins its table of distinguished points in place: the peak memory drops from twice the limit to the limit (measured 521 to
  256 MiB at `--mem 0.25`), and the table grows only if the old and the new one fit in the limit together.
- The dashboard no longer waits for the table of the kangaroo while it is rebuilt (the pause was up to several seconds and could be taken for
  a system suspension), and the log of distinguished points is written outside the table lock, under a lock of its own: a slow or remote
  disk no longer stalls the search threads.
- GPU start-up: the devices are tested and tuned at the same time.
- Every environment variable is read once at start-up into a single structure (`src/envopts.c`); the names and values documented are the same.
  The flag variables follow one rule (on for any value but empty and "0"), a malformed number is reported once and ignored, and the warnings
  print at the start of every command.
- `bench -t` and the parameters of `kstat` are read strictly (`12abc` is refused, `bench -t 0` too). The Italian spellings of options
  are gone; the Italian state words in old `status.json` files are still read.
- `doctor` counts the suspensions in `log.txt` without reading the whole file, and `doctor --full` runs the GPU tests once.
- The state of a run (BSGS, linear workers, benchmark totals) lives in the run, so several runs in one process cannot interfere.
- One list of CUDA modules, one header for the numbers the kernel and the host share, one procedure for choosing the variant of either GPU
  kernel, one rule for the per-ISA objects of the Makefile. The code of the search loops is unchanged.
- The linear search ignores a hit beyond the end of `--range` (the last block is scanned in whole lanes): `-r 1:fff` no longer reports key
  0x1000.
- Documentation brought up to date (architecture notes, usage guides, tools table, release notes).

### Fixed
- A very small `--dp-bits` on a huge range (for example `hunt -p 140 --dp-bits 2`) overflowed a floating-point to integer conversion
  (undefined behaviour); the table size is now taken from the memory limit.

## [1.10.0] — 2026-10-28

### Added
- `shani`: on x86-64 CPUs with the SHA extensions (AMD Zen 2 and later, Intel Ice Lake and later) a hash160 stage that runs SHA-256 on
  `sha256rnds2`/`sha256msg1`/`sha256msg2` and RIPEMD-160 on the AVX2 lanes, as the pzcore batch implementation `"shani"` (selected by name)
  and as the CPU engine `--isa shani`, which `--isa auto` uses only if it measures faster. Without the extensions nothing changes. The
  start-up check of every engine now also compares each lane of its hash with the scalar code. `make test-shani` runs the SHA-extension code
  under QEMU.
- The CI prints the speed of the CPU engines on every Linux runner, runs the self-test against the simulated CUDA driver, checks the puzzle
  database, and has a job for the SHA-extension code under QEMU.

### Changed
- Release binaries are shipped without debug information and the CUDA modules are embedded compressed (a small LZ decoder, a dictionary per
  family of modules): the Linux binary goes from 22.7 MB to 2.8 MB, the release archives from 5 MB to 1.5 MB. Crash backtraces of release
  builds show no function names.
- `kangaroo.c` and `gpu.c` are split by concern (`kang_log.c`, `kang_cpu.c`, `kang_selftest.c`, `gpu_tune.c`, `gpu_selftest.c`); the code of
  the search loops is byte for byte the same.
- The algorithms document is split: `docs/ALGORITHMS.md` describes what the program does, `docs/RESEARCH.md` is the log of what was
  tried and measured. The time tables of the kangaroo and of the BSGS comparison are recomputed with the constant the program uses (1.06).
- `report.txt` and `status.json` are written without waiting for the disk (fewer syncs); `status.json` lists every worker.
- `hunt` checks everything that can make a campaign unusable before it creates the folder, and a command that created a campaign can resume it
  when an option was cut down to fit the range.
- The kangaroo accepts intervals up to 2^188 keys (puzzles up to 189), not 2^190: above 2^188 the 192-bit exponents of part of the walkers wrapped
  and a third of the herd was wasted.

### Fixed
- Two simultaneous starts of the same new campaign could leave the seed of the loser in `campaign.conf`, so that a later resume scanned other blocks
  than the ones recorded as done. The folder is now locked before the file is written, and `state.dat` records an identifier of the seed
  (a `state.dat` of another seed is refused; files without it still load).
- `where` on a BSGS campaign always printed the last step.
- Two processes writing the shared caches (`machine_profile.txt`, `gpu_tune.txt`) could corrupt them or lose an update; the temporary file of an
  atomic write is now unique and the profile is merged under a lock.
- The first-run measurement saved a result even when nothing had been measured, and spent two minutes at every start when the cache folder was not
  writable; Ctrl-C during it now ends it at once and removes its scratch folder.
- Options: a rejected option is named correctly (`hunt -xq`), empty or oversized values of `-d`, `-r`, `-f` are refused instead of being cut,
  `--mem` is capped; campaign names that Windows cannot have (`con`, `nul`, ...) are refused; log files are written in binary mode on Windows.
- Kangaroo log: a read error was taken for the end of the file and the log was truncated there; a file shorter than its header blocked the
  campaign; a log of a newer version was moved away as if older. The progress line showed the wrong counter for the points lost.
- GPU: the start-up check of the linear kernel missed the centre key and the edges of each group, so a defect there would have passed; after a
  failed launch the launch size is reduced; the recovery counter decays after ten good minutes (a laptop that sleeps every night no longer loses
  its GPU); the self-tests use a random generator per device; one transient API error at start-up no longer excludes the GPU; Ctrl-C interrupts
  a recovery wait; the kangaroo kernel is built once at start-up instead of eight times.
- Build: the objects that print the version are rebuilt when `VERSION` changes; an interrupted generation of an embedded file no longer breaks the
  next build; Apple clang is recognized from the first line of `--version` only; line endings are fixed for Windows checkouts. The release
  workflow runs one release per version at a time and refuses to replace the assets of a tag that points to another commit unless asked.

## [1.9.1] — 2026-10-28

### Removed
- The older kangaroo layouts (schemas 1 and 2) of the development builds, their log formats (`PZDP1` to `PZDP3`), the conversion of old logs and the
  variable `PZ_KANG_SCHEMA`. Every campaign now uses schema 3, which versions 1.8.0 to 1.9.0 already used for every campaign with at least 256
  kangaroos (all the open puzzles); campaigns started with them in that case resume unchanged (same jump table, same `dp.bin`).
- **Upgrade note.** Versions 1.8.0 to 1.9.0 used schema 1 for a new kangaroo campaign with fewer than 256 kangaroos, that is on small intervals
  (below about 2^28 to 2^32 keys, depending on the number of threads) or with `-m kangaroo` on a small range. Such a campaign has a `dp.bin` starting
  with `PZDP2`, whose points 1.9.1 cannot use: `hunt` keeps the file as `dp.bin.v2`, says so and goes on with a new log (the keys already scanned
  by that campaign are scanned again), and `merge` refuses the file with an explanation.
- Cost on small intervals: schema 3 takes more steps than schema 1 did when there are few kangaroos (`kstat`, 1 thread: W = 2^24, 1.54 instead of 1.40
  times √W; at 2^28 the means are about equal, 1.2, with a longer tail), and the same from 2^32 on.
- The option `--no-progress`: use `--ui log`.

### Changed
- The Italian documentation is reduced to the README and the usage guide (the translations of the algorithms, architecture, data, release and tools
  documents were behind the English ones); they point to the English documents.
- The simulators and measurement scripts behind `docs/ALGORITHMS.md` moved to `tools/research/`; `tools/export_public.sh` is no longer in the repository.

## [1.9.0] — 2026-10-24

### Added
- `lib/pzcore`: the crypto core (256-bit integers, secp256k1 field and curve, SHA-256 / RIPEMD-160 / HASH160, Base58Check, bech32 / bech32m,
  SegWit addresses, the keyed permutation, and HASH160 of many keys with the best SIMD code of the CPU) as a reusable C library with its own
  README, tests and examples. `make lib`, `lib-test`, `lib-examples`, `lib-cxx`. pzsolve links the same archive.

### Changed
- Every exported name of the core has the `pz_` prefix; functions return errors instead of exiting; the campaign permutation is unchanged
  (380 values produced by 1.8.1 are pinned by a test).
- Faster scalar code (median of interleaved runs, ns): RIPEMD-160 353 -> 160, SHA-256 of 33 bytes 313 -> 239, HASH160 of one key 640 -> 360,
  square root 8.7 us -> 3.9 us. The search engines run at the same speed as before (within the noise, checked by an independent review).
- A plain `make` builds `build/pzsolve` again after the library rules were added; the field code compiles with `-O0` and `-mbmi2 -madx`.

### Fixed
- Base58Check encoding overflowed a stack buffer for payloads above 124 bytes and cut texts that did not fit.
- 65-byte public keys with a coordinate written as x + p were accepted.
- The permutation could loop forever for a number outside its domain; the point at infinity of a Jacobian sum kept stale coordinates;
  a bit index of 256 or more read out of bounds; a valid empty Base58Check payload was refused.

## [1.8.1] — 2026-10-24

### Fixed
- The table of distinguished points of the kangaroo could be up to twice as large as the memory limit (`--mem` or the automatic limit):
  its size is a power of two and was rounded up past the limit. It is now rounded down.
- `doctor --full` no longer mixes the two output streams, and `doctor` reports a wrong option like every other command.

### Changed
- No line printed to the terminal is longer than 128 columns: the help, the log lines, `doctor` and `devices` are wrapped at a space
  with a hanging indent. The log file `log.txt` keeps whole lines.
- `selftest` no longer prints the log lines of the small campaigns it runs (temporary paths, "KEY FOUND"), and its results are one
  aligned list with one line per group.
- `bench`, `devices`, `puzzle`, `list`, `info`, `merge` and `kstat` print aligned tables and property lists, with shorter texts;
  `bench --together` is a table with one column per device. In `report.txt` some labels changed slightly: scripts should read
  `status.json`, whose keys are unchanged.
- `puzzle N`: no control characters when the output is not a terminal, digit groups in the key count, thousands separators in the
  years, a final line with the command that starts the campaign, and `--rate` accepts the suffixes k, M, G and T (`--rate 800M`).
- An unknown command or option gets a one-line message that points to `pzsolve help`, instead of the whole help text. All errors start
  with `ERROR:`.
- Long lines are broken at natural places: after a sentence, a semicolon, a colon or a comma, never between a number and its unit. The
  live panel drops whole fields instead of cutting one in half.

### Added
- arm64 (Linux and Apple silicon): the engines `neon` and `neon2` hash with NEON and the hardware SHA-256 of the CPU, chosen by the
  start-up benchmark (`--isa neon|neon2`); the linear scan is about 55-60% faster than the portable engine on Linux arm64 and faster on
  Apple silicon (measured on CI machines). CPUs without the SHA-256 instructions keep the portable engine.
- Native SegWit addresses (`bc1q...`, P2WPKH) are accepted as targets, besides `1...` addresses.
- `pzsolve help hunt` and `pzsolve help bench` show the options of a command, grouped by topic.
- The README shows what sets the program apart; the CI badge; a bug report form for issues.

## [1.8.0] — 2026-10-23

### First public release
- Linear scan, BSGS and kangaroo on the CPU (SIMD) and on GPUs (CUDA, OpenCL) for the 160 puzzles, with resumable campaigns, several
  computers on the same search, self-tuning and a live panel. The documentation is in English; the Italian one is under `docs/it/`.
- Builds for Linux x86-64, Linux arm64, macOS (Apple silicon and Intel) and Windows x86-64, published on GitHub Releases with
  `SHA256SUMS`. The macOS and Linux arm64 builds run the portable scalar engine on the CPU only.
- The jump table of schema 3 is computed with integer arithmetic only, so computers of any architecture working on the same campaign
  agree. The startup log prints `jump table id XXXXXXXX`, and it must be the same on every computer. Campaigns of schemas 1 and 2
  use `long double` and only work consistently on x86-64 (the program warns on other architectures).
- License: `AGPL-3.0-or-later`, with a commercial license available (see the README).

Earlier version numbers (1.0.0 to 1.7.9) were development builds that were never released.
