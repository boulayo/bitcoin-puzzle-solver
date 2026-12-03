# The shared kangaroo network: implementation

It says how the code is organized, what each module does, and the exact formats between modules. It is written for whoever works on
the code. Section 9 lists what works, what the network assumes and what is not done yet.

The words:

- **home**: one user's part of the network: a seed, its pzsolve, and the pzpeer that publishes its points and gets it paid
  (`pzpeer run`).
- **node**: a pzpeer in the table of the network (7.4), with an identity. Every home is one; `pzpeer node` is one without a search.
- **record**: what a home publishes of a distinguished point: its type, its zero bits, its x and its owner (7.2).
- **owner**: the home whose walk found the point of a record, the only one that knows its distance.
- **custodian**: a node that keeps the records of others whose keys are close to its ID (7.3). Only a node the others reach is one.
- **coincidence**: the same point in the records of two owners. With records of different types their two distances give the key.
- **piece**: what an owner of such a coincidence holds of the key: the two pieces add up to it, and no home ever has both (7.5).
- **mailbox**: a node that keeps, for an owner, the alerts of its coincidences until it asks for them (7.3).
- **relay**: a node that joins the connections of two homes that cannot dial each other (7.7).
- **claim**: in a linear search, the signed statement that a home scanned a block of keys, with its proof of work (section 11).

## 1. What runs where

```
pzsolve (libc only)                          pzpeer (pzcore + lib/secp256k1)                 pzsign (C++, cb-mpc)
  hunt --jump-seed --start-key                  reads the network file and the home seed        the two-party ECDSA signer,
  walks net-06 kangaroos                       publishes the distinguished points             one process per signing session,
  writes dp.bin as in any campaign --------->   stores the records of others (custodian)   <-> spoken to over stdin/stdout
                                                detects coincidences, sends alerts
                                                runs the signing session with the partner
                                                builds, checks and broadcasts the transactions
```

- **pzsolve** is the program people use, and knows nothing of the network. pzpeer starts it with the options of a shared walk
  (section 6): the range and the key of the network file, its jump seed, its dp bits, and a secret start key that pzpeer derives from the
  home seed. Nothing else changes in the search: the distinguished points go to `dp.bin` as in any campaign.
- **pzpeer** reads `dp.bin` as it grows, recomputes each point from its kind and distance, and publishes a record of it. It is also
  a custodian for the records of others, and the one that pays.
- **pzsign** is started by pzpeer for a signing session and dies at its end. It never touches the network or the disk: pzpeer relays
  its messages to the partner's pzsign.

## 2. Source layout

| Path | Content |
|---|---|
| `lib/secp256k1/` | libsecp256k1 0.7.1, the library of Bitcoin Core (MIT), with the ecdh, extrakeys and schnorrsig modules. Used for every operation on a secret key: BIP340 signatures, ECDH, ECDSA of the coins of the home |
| `lib/pzcore/src/seed.c` | the generator of the home seed (the OS generator, with the CPU's and the timer mixed in by HKDF) |
| `lib/pzcore/src/aead.c` | ChaCha20-Poly1305 (RFC 8439) |
| `src/peer/` | pzpeer, one file per layer (below) |
| `signer/` | pzsign: `pzsign.cpp`, the copy of cb-mpc it is built on (`vendor/`), the script that builds OpenSSL for it, its tests |
| `tests/peer/` | the unit tests of pzpeer (`make peer-test`), its fuzzer (`make peer-fuzz`) and the end-to-end tests |

Layers of pzpeer, bottom up; each one only uses the ones above it in this list:

| File | Layer |
|---|---|
| `json.c` | a small JSON reader and writer (bitcoind, pzsign) |
| `netfile.c` | the network file: its lines, its fingerprint `F`, its values |
| `sys.c`, `sys_posix.c`, `sys_win.c` | what pzpeer asks of the operating system (`sys.h`): the clock, randomness, sockets, child processes, the files of secrets, the stop signals. One implementation for Linux and macOS, one for Windows; every other file is the same code on the three |
| `dbg.c` | the debug log (`--debug FILE`) |
| `btc.c` | Bitcoin transactions: serialization, txid, legacy signature hash, scripts of addresses, DER |
| `btc_rpc.c` | the JSON-RPC client of bitcoind (HTTP/1.1, basic auth) |
| `noise.c` | Noise_XX_secp256k1_ChaChaPoly_SHA256 and the frames after it: a state machine, no I/O |
| `keys.c` | the keys derived from the home seed |
| `record.c` | the record of a distinguished point, its checks, the proof of possession |
| `net.c` | TCP: one connection per exchange, the handshake, frames, timeouts |
| `store.c` | the custodian: records by key, on disk, coincidence detection, mailboxes |
| `dht.c`, `dht_table.c`, `dht_store.c`, `dht_alert.c`, `dht_relay.c` | the node: its threads and its answers, the routing table and the lookups, the custody and the publishing of records, the alerts and the mailboxes, the relay and the channel of a session |
| `dpfeed.c` | reads the campaign's `dp.bin` and turns its records into points |
| `pieces.c` | the two pieces of the key of a coincidence |
| `signer.c` | starts pzsign and relays its frames |
| `payout.c` | the transactions of the pair: the first, the second, the cancel |
| `session.c` | the session of a coincidence, from the hello to the payout (section 7.5) |
| `bt.c` | the first contact through the Mainline DHT of BitTorrent: announce and lookup of the network's key |
| `portmap.c` | the request to the home router to let the listening port in (PCP, NAT-PMP, UPnP) |
| `chain_rpc.c` | the chain of a session on bitcoind |
| `spv.c` | block headers checked by their proof of work, Merkle branches |
| `electrum.c` | a client of the Electrum protocol (plain TCP) |
| `chain_spv.c` | the chain of a session without a node: several Electrum servers, every answer proven |
| `sweep.c` | `pzpeer sweep`: the transaction that moves the coins of a key found by a linear search, signed, and given to a mining pool only on request (`--private`) |
| `block.c` | the claim of a block of a shared linear search and its proof of work (section 11) |
| `claims.c`, `dht_claim.c` | the claims a custodian keeps, and the messages that store and ask them (section 11) |
| `linear.c` | the home of a linear search: a free block, pzsolve on it, its claim (section 11) |
| `home.c` | the daemon of a home: seed and keys, pzsolve, the feed of `dp.bin`, a session for every useful coincidence |
| `main.c` | the commands |

## 3. Conventions

- C11 (`-std=gnu11`), the style of the rest of the repository; comments say why. Every file starts with the two SPDX lines
  (`AGPL-3.0-or-later`, `SPDX-FileCopyrightText: 2026 Leonardo Boulay`), the vendored library keeps its own.
- Secrets live in buffers that are wiped with `pz_secure_zero` when done. Operations on secret scalars use libsecp256k1, never the
  variable-time code of pzcore. pzcore is used for public data (points of the search, hashes).
- All integers on the wire are big-endian. Every hash has a domain tag: `SHA256(tag || data)` with an ASCII tag such as `"pznet1/record"`.
- Every input from the network is checked for length and range before use; a malformed message closes the connection.

## 4. Keys

The home seed is 32 bytes. Everything is derived from it with HKDF-SHA256, salt `"pznet1"`, and an info that
names the use and binds the network fingerprint `F` (section 5):

| Key | info | Use |
|---|---|---|
| identity | `"identity" || F || j` | BIP340 key of the home: signs records, sessions; Noise static key. `j` (4 bytes, big-endian) is the first counter for which the node ID has 16 leading zero bits (section 7.1; the unit tests use fewer) |
| starts | `"starts" || F` | the 32-byte secret seed of the starts of pzsolve (section 6) |
| coin n | `"coin" || F || n` | secp256k1 key of the n-th tiny coin of the home (P2PKH) |

### 4.1 The home seed

`pz_seed_generate` (`lib/pzcore/include/pzcore/seed.h`, `lib/pzcore/src/seed.c`). pzpeer calls it once, when a home is created;
pzsolve uses it for the seed of every new campaign.

| Input, in the order it is read | What is read | |
|---|---|---|
| CPU generator: RDSEED, else RDRAND (x86-64); RNDRRS, else RNDR (arm64) | 4 words (256 bits) | mixed in when the CPU has one |
| timer: the cycle counter of the CPU (the monotonic clock where there is none) | 256 readings, a SHA-256 apart | mixed in |
| OS generator: getrandom, getentropy, BCryptGenRandom | 2 × 32 bytes, which must differ | mandatory |

- The OS generator is mandatory: if it fails, gives nothing or gives the same block twice there is no seed, and the message says why.
  Nothing else refuses a seed.
- The CPU generator and the timer are mixed in as they come: nothing tests them, nothing is counted for them, and a machine without a
  CPU generator, or with a timer that shows no noise, gets its seed all the same.
- The CPU generator is read first, while no other secret is in the process; the OS last, so that its output spends the least time in
  memory.
- Mixing: HKDF-SHA256 (salt `"pzseed2"`, info `"seed"`) over the three inputs, each behind its index and its length, so that the bytes
  of one never pass for another's (the format is in `seed.h`). An input that is not honest and sees the others can only grind: about
  `2^b` tries to fix `b` bits of the seed.
- The inputs are wiped before the function returns. `pz_seed_harden` turns core files off and makes the process non-dumpable; pzpeer
  calls it at its start, pzsolve for a campaign that encrypts its key.

**The guarantee.** The seed is as good as the operating system's generator, which every other secret of the programs comes from too
(the nonces of a session, the random numbers of pzsign, the scalar that encrypts a found key). If that
generator is weak, the seed is no worse than it, and as good as the better of the other two inputs. Nothing here measures entropy, so
nothing more is promised.

`lib/pzcore/tests/t_seed.c`: known answers of the mixing (computed with Python's `hmac`), every bit of every input changing the seed,
no input passing for another, 2000 seeds without a duplicate, and the OS generator failing in each of its ways (a hook of the test
build).

**Limits.**
- A seed copied with a VM image, or generated in a VM that is then cloned, is the same in every copy: the three inputs of two clones
  that start from the same state can be the same. The home seed belongs on a physical computer.
- The CPU generator cannot be checked from outside, and RNDR on Windows is not detected; the timing noise of a machine is not measured.
  That is why neither is promised anything.
- The platform is trusted: a malicious kernel, CPU or hypervisor can read the seed. Registers and copies made by the compiler are not
  wiped.

## 5. The network file

A text file of `key=value` lines. The lines that define the network:

```
net=p140
puzzle=140
pubkey=03...                 # compressed public key of the puzzle
range=8000...:ffff...        # hex, inclusive
jumpseed=<64 hex>            # public seed of the jump table, the same for everyone
schema=net-06
dpbits=30
chain=main                   # main, test, signet or regtest
```

**The networks written in the program.** Every puzzle of the table of pzsolve whose public key is known has its network in pzpeer, as a
chain's parameters are in a node of that chain: `pzpeer run --puzzle N`, and without `--puzzle` or `--network` the first puzzle whose
public key is known and whose key is not (today 140). Its lines come from the puzzle alone: `net=pN`, its public key, the range
`2^(N-1)` to `2^N - 1`, `jumpseed = SHA256("pznet1/jumps" || public key)`, `schema=net-06`, `dpbits = max(8, (N - 1) / 2 - 44)` and
`chain=main` (`pzpeer netcheck 140` prints them with their fingerprint). The seed comes from the public key, which the creator of the
puzzles fixed in 2015: nobody chose it, so nobody could have picked one that suits them, and everybody computes the same one. A home
that starts the day it gets the program and one that starts a year later are on the same network, and the second meets the walks of the
first. Knowing the seed before others is only being able to walk before them: the same work, which counts the same. The least zero bits
are the delay rule of section 6 for a network of 2^40 walkers (a million GPUs): each home adds up to 8 to them. A solved puzzle, which
only `--allow-solved` gives, is a test of a few homes: `dpbits = max(8, (N - 1) / 2 - 22)` (section 10). A puzzle of the table whose
public key is not known has the network of a linear search instead (section 11): `address=` (its P2PKH address, of its chain) and
`blockbits=44` in place of `pubkey=`, `jumpseed=`, `schema=` and `dpbits=`. A network file is for tests (a puzzle of one's own, another
chain) and for a puzzle that is not in the table.

**A solved puzzle** has its network too, made the same way from its public key, for tests: `run`, `node` and `netcheck` take it only
with `--allow-solved`, and say so when they refuse it, as there is nothing to search. A network file whose public key is that of a
solved puzzle is such a network as well (`solved` in `netfile.h`). On it a home does all it does on an open one; only, an address with
no coin worth a payout holds no prize that could be hidden or taken: it is empty, a session there pays nothing (7.5), and `pzpeer
piece` shows the pieces without a payout. Section 10 has the test.

Their fingerprint `F = SHA256("pznet1/file" || canonical lines)` **is** the network: every key, record, message and the rendezvous key
are bound to it, so two nodes are on the same network exactly when their files have the same `F`. Nobody signs a file. Whoever changes
one of those lines is on another network, as a torrent with another hash is another torrent; the file of a public network comes with
the program, as the parameters of a chain come with a node of that chain.

The other lines are settings of the node that reads them, and each is checked where it is used: `entry=host:port` (a node to start
from), `electrum=host:port` and `checkpoint=HEIGHT:HASH` (section 8.2), `prize=txid:vout:sats` (a named coin of the puzzle address,
found even when no scan of the address lists it; the txid as explorers show it; `sats` is not used, its value and script are read
from the chain). Any number of each, at most 16 `prize=`. The networks written in the program, of either kind, carry as `prize=`
lines the coins the creator put at their address (`data/prizes.csv`; `pzpeer netcheck 140` lists them): three an open puzzle, of
2015, 2017 and 2023, history that never changes. What others send there is in no table: every coin of a puzzle address is above the
checkpoint of the servers, and their scans show it as a node's does (8.2). The named coins are a defence of a home without a node:
servers that all hide a coin of the prize cannot make it look gone.

A line is `key=value`; from `#` on it is a comment, and spaces at the ends of the key and of the value do not count. Canonical lines:
the defining lines rebuilt as `key=value`, sorted bytewise, joined with `\n` (no `\n` at the end). An unknown key, or a repeated or
missing defining key, refuses the file. `puzzle=0` is a target of its own (tests); `dpbits` is 8 to 60; `schema` is `net-06`.

## 6. pzsolve in network mode

pzsolve knows nothing of the network: pzpeer reads the network file and starts pzsolve with the options of a **shared walk**:

```
pzsolve hunt -r START:END -k PUBKEY --dp-bits N --jump-seed HEX --start-key FILE -c net-NAME -d DIR --ui log
```

- `--jump-seed`: the jump table comes from this public seed (`krng_seed(jumpseed, "jumps4")`), not from the campaign seed: every home
  walks the same graph. `--start-key`: the 64 hex digits of the key *starts* of section 4, written by pzpeer to a file only this user reads.
- **campaign.conf** has `jumpseed=`, `start_key_id=` (the `seed_to_id` of the start key) and `requires=1.24.0`; `seed=` is empty. A resume
  needs the same jump seed and a start key with the same id; the reports and `FOUND.txt` show the seed as not written.
- **Species**: the table `net-06` (864 rows, `src/kang_spec_net6.inc`, made by `tools/research/kspec_table.py` from
  `tools/research/kang_net6.txt`). As with schema 3 the rows are grouped by (coefficient, residue mod 12): a walker belongs to a group for
  its life, and every start draws a band of the group by its share, so the index of a walker stays one byte (at most 64 groups).
- **Starts**: each start draws from a generator of its own, a xoshiro state set to `HMAC-SHA256(start key, "pznet1/s" || session || n)`
  (session: 8 bytes, the session number of the campaign and `--node` above it; n: 8 bytes, a counter of the starts of the session). A
  record shows the point and the type of a start, never the state of a generator that made another one. The session number is saved
  when the session starts, not at its first checkpoint: a run cut before that would leave its number to the next, which would draw the
  same starts again.
- **Distinguished points**: exactly `--dp-bits`, whatever the walkers and the memory of this home would pick. A point the table leaves out
  (thinned by the RAM limit, or the table full) still goes to `dp.bin`: the table serves the coincidences of this home, `dp.bin` those
  of the network.
- **How many zero bits.** The network file gives the least, `dpbits`; the home picks its own from N, the nodes of the network (the mean
  of the last six lookups of `dht_nodes`, as for the time estimate of 7.5), and K, the walkers of its pzsolve (`walkers` in the
  `status.json` of the campaign). The search takes about `E = 2√W` jumps.
  - The delay: once two walks meet, the walker that came second must still reach a point with the zero bits, `2^dp` of its own jumps,
    while the network's walkers, about N K of them, walk too: the search costs about `N K 2^dp` jumps more, a thirty-second of E when
    `2^dp = E / (32 N K)`.
  - The room: `E / 2^dp` records, each kept by 5 nodes; N nodes that keep S records each (the default store, 2^27) are half full at the
    end when `2^dp = 10 E / (N S)`.
  The home takes the fewer of the two, at least `dpbits` and at most `dpbits + 8` (60 at most); a custodian refuses a record that claims
  more, and a record weighs `2^dp` in the time estimate, so nobody can inflate it more. Hostile nodes that lie in the lookups move a
  home's zero bits within those 8 bits, no further. With a GPU's millions of walkers the delay decides: the room it needs is about 160
  records a walker of the network, whatever the puzzle. When the room would want more than the delay allows, the home says once that
  the custodians cannot keep every point: a full custodian still tells the coincidences of what it is given, and the answer is more
  room on the nodes.
  - The home decides once it has three lookups and pzsolve has written its walkers, at each status line (every 10 minutes), and
    changes only when the value moves by 2 or more (a network or a home 4 times bigger or smaller): pzsolve then saves its walkers
    and resumes its campaign with the new `--dp-bits`.
  - A walk of one home meets the walks of homes with other zero bits: past the meeting both walk the same path, and the first point
    that has the zero bits of both is in the records of both.
  - `dpbits.txt` in the home folder keeps the changes (`index zero-bits`, the first record of `dp.bin` that has them; rewritten whole
    at each, through a new file synced to the disk), so that each record says the zero bits pzsolve had when it wrote it; a change
    past the end of `dp.bin` (a file made again) is dropped.
- pzpeer refuses the options after `--` that it gives pzsolve itself (`-r`, `-k`, `--dp-bits`, `--jump-seed`, `--start-key`, `-c`,
  `-d` and the like).
- `pzsolve kstat net BITS TRIALS` measures the cost of the walk of the network. On the curve, W = 2^40, 3000 trials each, one thread:
  schema 3 1.061 ± 0.011, net-06 1.182 ± 0.012 steps per √W: net-06 costs 11.4 % more, as the simulator predicted (+11 %). The
  estimates of time take this cost, 1.18 (`KANG_C_NET` of pzsolve in a campaign of the network, `C_MEAN` of `home.c` for the network
  line of pzpeer, 7.5).
- **Why net-06.** After a coincidence a partner could look for the other's piece alone, with less work than a campaign, and take
  the whole prize. With net-06 that search costs 61 % of a campaign, for 11 % more work for everyone: a theft pays only for whoever
  has more than 51 % of the power of the network. The 61 % comes from a simulator and the cost of the walk from ranges of 40 bits;
  both are assumed to hold at 140 bits.

## 7. pzpeer

### 7.1 Identity and transport

- Node ID = `SHA256("pznet1/id" || xonly identity pubkey)`. It must have 16 leading zero bits: generating an identity costs about 65 000
  key derivations, a few seconds; checking one costs one hash. (S/Kademlia's static puzzle.)
- Transport: TCP, `Noise_XX_secp256k1_ChaChaPoly_SHA256`.
  - DH: libsecp256k1 ECDH, output `SHA256(compressed shared point)`, as in BOLT 8.
  - Static keys are the identity keys (compressed points on the wire, x-only identity = their x).
  - Prologue: `"pznet6" || F`, so peers of another network, or of another version of the protocol, fail the handshake.
  - The three handshake messages have fixed lengths, so they travel without a length: 33 bytes (`e`), 98 (`e`, `ee`, `s`, `es`, an
    empty payload), 67 (`s`, `se`, and as payload the port the initiator listens on, 2 bytes, 0 when it does not accept connections).
    The responder puts the initiator in its routing table with the address it sees and that port.
  - Both sides check that the node ID of the other's static key has the 16 zero bits. An initiator that dials a known contact also
    checks that the responder is that identity, before it sends the third message (the one that shows its own key).
  - After the handshake, frames of at most 65 535 bytes: a 2-byte encrypted length and the encrypted body, each with its own nonce, as in
    BOLT 8, but with one key a direction for the whole connection. Its 64-bit nonce never wraps: a connection carries one exchange or
    one session (a relay 32 MiB at most). BOLT 8 rotates its keys every 1000 encryptions, so that one who reads the keys of a live
    connection cannot read what it carried before; here that one can read the identity key and the home seed beside them.
  - One TCP connection per exchange: connect, handshake, one request frame, one answer frame, close. A session (messages 16–31) keeps its
    connection. The connect has a deadline (10 s by default), the whole handshake one more (a peer that sends a byte now and then gains
    nothing), and each frame one: a peer that stops talking costs a timeout. A malformed message, or a frame longer than the receiver
    takes, closes the connection without an answer.
  - A relayed channel (7.7) runs a second handshake, end to end, on the same socket after the relay joined it to the partner's; there the
    responder checks the initiator's identity too.
  - Ephemeral keys: 32 bytes of the operating system's generator (`pz_os_random` of pzcore, the generator of pzsolve too: getrandom,
    getentropy, BCryptGenRandom).

### 7.2 The record of a distinguished point

Fixed 66 bytes:

| Bytes | Field |
|---|---|
| 1 | signed type t: 0, +1 or −1 (as two's complement byte) |
| 1 | zero bits of x: at least `dpbits` of the network, at most `dpbits + 8` and 64 |
| 32 | x of the point; the point is the representative with even y |
| 32 | x-only identity of the owner |

The point is `R = t·Q' + d·G` with `Q' = P − base·G`, `base` the start of the range, `d` the owner's exact distance (an integer of up to
192 bits, kept at home). Checks on arrival: t in range, the zero bits in range and x has them (on `x.n[1]` as pzsolve counts them), x
on the curve, the owner an x-only key. The network's `dpbits` is the least: a home may ask pzsolve for more (section 6). Two records
are of the same point when their x is, whatever their zero bits.

A record carries no signature. Where its owner is known it travels in its **short form**, its first 34 bytes: in a STORE and a PROVE
the owner is the node that sent it, whose identity the handshake proved (7.1), and a custodian takes the records of nobody else.
Everything else a record can do (an alert, a session) waits for its owner's proof of possession, which no copier can make.

**The name of a record** is its 66 bytes with the zero bits at 0. Two custodians may hold one point of one owner with other zero bits
(the first copy each got), and it is one record: a proof, the name of a pair (7.3), the hello and the id of a session (7.5) are all
made of names.

**Proof of possession** of a record: a BIP340 signature by the key `d` (the scalar `d mod n`, adjusted so that `d·G = R − t·Q'`), over
`SHA256("pznet1/possess" || F || the name of the record || the identity of the asker || a nonce of the asker)`. No alert has any
effect before it.

### 7.3 Custody and coincidences

**The custodians of a record.** Its key is `K = SHA256("pznet1/key" || x)`, and it goes, from its owner, to the 5 nodes whose IDs are
closest to K (XOR distance).

**The store.** A custodian keeps the records in `store.bin` of its data folder, append-only: a 40-byte header (`PZSTORE2` and F: a file
of another network is refused) and 38-byte entries, the type, the zero bits, x and the number of the owner (4 bytes, little-endian).
The owners are in `store.bin.owners`: `PZOWNER2`, F, then 32 bytes an owner, in the order they came. In memory there is an index by
4 bytes of a keyed hash of x (SipHash-2-4), 8 bytes a slot, and the owners by a keyed hash of their identity. The key is drawn at each
start: a peer chooses its x within the zero bits and the rule of the custodian, and with a hash it could compute it would put its
records in one run of the table, which every record of that run would then walk.

- At start the index is rebuilt from the files: about 50 s for a full store of 2^27 records (5 GB, read from the cache of the system).
  An entry cut by a crash at the end of a file is dropped. An entry whose owner's line a crash lost names nobody: it is not indexed,
  and its number is never given to another owner.
- The file is the custodian's own, so its records are not checked again when it is opened, except the last 1024: a crash can leave an
  entry whole in length and wrong in content, and one that fails its checks there is not indexed. The records of a coincidence are
  checked again when they are read back, so a record damaged in the middle of the file never becomes an alert.
- The index takes 11 to 23 bytes a record (35 to 70 % load): 2 GB at most for the default store, and 3 GB for the moment of its last
  doubling, while the old table is still there.

**What a custodian takes.** A record costs its owner nothing to make: any x on the curve with the zero bits passes the checks of 7.2,
with no walk behind it. A flood is cheap, so everything a custodian takes is bounded:

- only the records of the node that sends them (an owner stores its own; custodians do not copy), which pass the checks of 7.2 and
  whose owner's node ID has the zero bits (an owner is a node: the alerts find it by its ID);
- only records whose key it may be a custodian of: it refuses one when its table knows 10 nodes closer to K (a sum over buckets: a
  contact of bucket j is closer exactly when bit j of `ID ⊕ K` is 1). An honest publisher found it among the 5 closest, so it knows at
  most 4 closer; a flood sprayed at random nodes is refused, and one aimed at a node costs about (nodes / 10) tries per record;
- within the rate of records of the sender's address block (7.4). A record of an owner the custodian does not know counts as 256
  records when it takes that owner, and as one when it does not (it is full, or refuses the record). A custodian keeps an owner for
  ever (the file of owners only grows), and an identity costs little: at 256 records an owner, one block fills the owners of a
  custodian no sooner than its records, in about a month. And a full custodian still tells a new home its coincidences, and answers its
  `PROVE`, at the rate of every home;
- at most `store_max` records in all (`--store-gb`, 5 GB by default: 2^27 records), owners in all one per 256 records it may hold and
  1024 more, and 8 owners of one x, with 8 more whose owners proved their records (below). There is no limit of records of one owner:
  identities are cheap, and on a small network a home is a large share of a custodian by right;
- a second record with the same x from the same owner is a duplicate: the first is kept.

The checks that cost nothing come first, the curve last. A node of a linear search (section 11) takes no record at all, and no `ALERT`,
`PROVE` or `POSSESS`, and has no `store.bin`: no walk of that network makes records, and anyone could fill its store with points of
the curve.

**A coincidence** is the same x from different owners. With the same type it is a merge (both walkers should restart); with different
types it is useful. Both are told the same way, and the owners tell them apart by the types.

**A custodian is passive**: it alerts nobody and remembers nothing of a coincidence.

1. To the owner that stores a record whose x other owners have, it answers `COINCIDENCE` (status 3): for a new record, for one it
   holds already (a republish), and for one it does not keep because it is full.
2. The owner sends `PROVE` with its proof of possession of every record of the STORE that got 3, 8 in a PROVE. The asker of the proof
   is the custodian and its nonce 32 zero bytes: a copy of it convinces that custodian alone, of what is true. A record whose distance
   the home does not know yet (after a restart it reads its `dp.bin` again) is not proved, and that custodian does not count as holding
   it: the record goes there again at the next republish (7.4), and is proved then.
3. The custodian checks each proof and takes the record as a STORE takes it (only one it may be a custodian of, within the rate of the
   block), also past the 8 owners of its x, up to 16. It answers an `MBOX` with the pairs: each record proved with every other owner of
   its x, up to 8, the newest first, as its store has them at that moment.
4. The owner takes from that answer only the pairs of the records it proved, at most 8 for each (an answer with more pairs than 8
   times the records proved is refused whole): a custodian cannot make alerts of the owner's other points, nor more than 8 of one.
5. **The owner tells the other owner itself.** Once its own proof checks out it sends `ALERT(its record, the other record, proof)` to
   the other owner when it can dial it, and to the other owner's mailboxes (the 5 nodes closest to `SHA256("pznet1/mbox" || owner)`),
   and again every hour for the day of the alert, also once it is done: a mailbox keeps its pairs in memory and may lose them. A post
   counts once the other owner or one of its mailboxes took it (answered `OK`); until then the alert waits, and posts at its next try.

What follows from this:

- A copy of another home's point, which its sender cannot prove, alerts nobody: the copier gets `COINCIDENCE` and has nothing to send.
  Nor can a stranger send the alert itself: an `ALERT` without the proof of its first record is refused.
- An owner hears of the coincidences of its records from a custodian of its own point, without its mailboxes: those of a home that
  does not listen sit near a public key, where nodes placed there could keep its alerts from it. The next republish to every custodian
  (a week at most, 7.4) brings each coincidence again, as every record gets its `COINCIDENCE` again and is proved again.
- Copies planted before the owner's record cannot hide a coincidence. A custodian that learned a point from its owner's STORE can store
  copies of it under other identities at the other custodians before the owner's republish reaches them. But a record that its owner
  proves is kept past the 8 owners of its x (each of the 8 more is a walk that reached the point: a copier cannot prove), the newest
  first shows it to the owner that comes next, and the owner's proofs and `POSSESS` tell the copies apart. Nor can copies planted on
  other records of the owner keep it from the real one: it proves every record that got 3.
- The other owner hears of a coincidence from the owner that proved, not from the custodian. If that owner stops between its PROVE and
  its ALERT, or never sends it, the other owner hears at its own next republish to every custodian, when its record gets `COINCIDENCE`
  and it proves it. An owner that proved and keeps silent gains nothing: it cannot use the coincidence alone.
- A custodian that is itself one of the owners hears of the pair as any owner does, with one difference: when its own record comes
  second (it stores it to itself), the coincidence is its own alert at once. When another owner's record comes after its own, it
  answers `COINCIDENCE` as to anyone, and alerts itself only once that owner proves the record, which a copy cannot.

**An ALERT at the node that receives it.** The node checks both records (7.2, the same x, different owners that are nodes) and the
proof of the first one's owner for the second's, and refuses the alert without them.

- It keeps the pair, with the proof, as a mailbox when it may be a mailbox of one of the owners (the rule of the custodian above, for
  the key of the mailbox), in memory: 4096 pairs, at most 64 of one owner. Two owners at one point are one pair, whatever the zero bits
  of their records. When one owner, or the mailbox, has no more room, the oldest of its pairs at the x that has the most of them goes
  (the oldest, when every x has one). Whoever holds a point can pair it with records under any names, with a valid proof of its own,
  but only at that x: a flood of such pairs pushes out its own, and to push out a real pair it needs about a point for each pair kept,
  each one a walk.
- When one owner is the node itself, the pair is an alert of the node.

**The alert of an owner.** The daemon gets an alert only when both proofs of possession are checked: the node's own (the daemon gives
the distance of the point) and the other owner's.

- The other owner's proof comes one of two ways. In its `ALERT`, which is how an owner hears of a pair from the other one. Or by
  `POSSESS`, with a nonce of the asker, which the owner that heard of the pair from a custodian asks the other owner when it can dial
  it. The proof of an `ALERT` is over the pair: the asker is the other owner and the nonce is the name of the pair,
  `SHA256("pznet1/pair" || the names of the two records in the order of their owners)`. It binds the asker, so it proves nothing to
  anyone else, and a fixed nonce lets it wait in a mailbox, which checks it, keeps it with the pair and gives it in `MBOX`. So two
  homes that do not listen prove their points to each other through their mailboxes.
- An alert that waits is tried again after a minute, then twice as late each time up to an hour, for a day. Then it is forgotten, and
  the pair is a new alert when it comes again (the other owner's `ALERT`, a mailbox poll, the next republish to every custodian):
  proofs that missed each other for a day are not the end of a coincidence. Only a wrong proof of the other owner refuses an alert. An
  alert that is done stays, so the daemon is told of the pair once, and posts its proof every hour for the rest of its day.
- A node remembers 1024 alerts. When the table is full the oldest that is done or refused goes, else the oldest that waits with no job
  in the queue, else the oldest no job is working on: a flood of alerts that will never end cannot shut out the next real one, whose
  job is queued at once and keeps it while it waits behind the jobs of the flood. An alert pushed out comes back with a mailbox poll,
  or the next republish to every custodian. An alert has one job at a time, queued or under way; the alerts that came from one address
  block hold at most 8 places in the queue of the jobs, also when they are tried again, and the kinds of jobs take turns (the alerts of
  the node, the pings).
- What can still make such a flood: a custodian of the home's points that lies in its answers to `PROVE` (at most 8 pairs for each
  record proved; each costs the home a lookup of the owner it names, one of its mailboxes and their ALERTs), and anyone that holds a
  point and sends it in pairs with a record of that x under the home's name, with valid proofs under any number of names (the home
  does not hold that point: its job finds no distance and stops there, at no cost on the network).

**The mailboxes of an owner.** It asks its 5 mailboxes for its pairs (`MBOX_GET`) at start, every hour while the others reach it, and
every minute when they do not (it does not listen, or nothing comes in at its port: 7.4). A mailbox answers the owner only (the
identity of the connection): the pairs show the points of its coincidences. The owner takes from a mailbox only the pairs that bring
the other owner's proof for it: a mailbox cannot make an alert of a pair nobody proved.

**The work of everyone, at any time.** Nothing of the table is sent live only. A custodian keeps every record on its disk, without an
end, within its limits; every owner sends its records again every day to the custodians that are new for them, every week to all, and
as soon as it is back among the others (7.4). So each point of a home that joins after months is compared with the points of every
home since the first day, at the custodians of that point: nothing is downloaded. A home away for a time loses nothing (it keeps
`home.seed` and its campaign): when it is back its records come again, the custodians tell it every coincidence with them again, and
the session of a pair starts again even if its partner had given up on it (7.7). A home that leaves for good takes its half of every
key with it: its distances are its secret, so a coincidence with its points can be paid by nobody. Its records stay in the table; a
walker of another home that meets one is on a path walked already.

### 7.4 Kademlia

k = 20, α = 3, 256 buckets. Messages (inside Noise frames, first byte the type; an answer is its request + 1, but MBOX answers PROVE;
`n` is one byte):

| Type | Message | Answer |
|---|---|---|
| 1 | PING | 2 PONG |
| 3 | FIND_NODE(target 32) | 4 NODES(n, n × (node id 32, xonly 32, ip 16, port 2)), n ≤ 20 |
| 5 | STORE(n, n × the short form of a record, 34 bytes: the owner is the sender), 1 ≤ n ≤ 255 | 6 STORED(n, n × status byte) |
| 7 | ALERT(record, record, proof 64): the proof of the first record's owner for the second's (7.3) | 8 OK |
| 9 | MBOX_GET(owner 32), from the owner | 10 MBOX(n, n × (record, record, flags, proof 64, proof 64)), n ≤ 64, the newest first; the records in the order of their owners, bit i of flags set when the proof of the owner of record i is there (else zeros) |
| 11 | POSSESS(record, nonce 32) | 12 PROOF(sig 64) |
| 13 | RELAY(name 32, partner 32) (7.7) | 14 RELAYED, when the partner came; then the bytes of the partner's connection |
| 15 | PROVE(n, n × (the short form of a record, proof 64)), 1 ≤ n ≤ 8, records a STORED said 3 for: the owner is the sender | 10 MBOX with the pairs of those records, each with every other owner of its x (no proofs in them) |
| 32 | CLAIM(a claim of a block, section 11), from its owner | 33 CLAIMED(status) |
| 34 | CLAIM_GET(index 8) | 35 CLAIMS(n, n × (length 2, claim)), n ≤ 4 |
| 16–31 | session messages (section 7.5) | |

**The messages.**

- The lengths are exact. In NODES each contact must have the ID of its identity, with the zero bits, a port, and an address the node may
  dial, or the answer is refused whole. The ip is IPv6, an IPv4 address as `::ffff:a.b.c.d`. What an answer names are the candidates of
  a lookup and no more (a contact enters the table only when it answers), and the lookup has its own limit of queries to one address
  block, so an answer may name an address twice or many contacts of one block: the table of an honest node has two identities at one
  address while a node that left has not yet failed three times.
- STORED statuses: 0 stored, 1 duplicate, 2 invalid, 3 a coincidence, of which PROVE tells (the record stored, already there, or not
  kept because the custodian is full), 4 the custodian could not write it, 5 refused for now (the custodian is full, or the owners of
  its x, or its address block is over its rate), 6 not a custodian of it (it knows 10 nodes closer to its key). A record counts as held
  for 0, 1 and 3.
- POSSESS is answered only for a record of the node itself, with its signature; the proof binds the asker's identity, which the
  handshake told. A node that cannot prove closes the connection.

**Addresses.** On a public network (the chain of the network file is `main`) a node dials and keeps only public addresses: not
unspecified, loopback, private (RFC 1918, RFC 4193), shared (RFC 6598), link-local, benchmarking, documentation, multicast or reserved.
A NODES answer that points elsewhere is refused (it would make the node connect into the user's own LAN), and so is a contact that
asks from such an address (it is answered, not kept). On a test network (`test`, `signet`, `regtest`, or `--allow-private`) they are
taken, and the limits by block below do not apply to them: the nodes of a test are on one machine.

**The limits by address block.** A block is the whole address of a loopback, private or link-local one (a machine or a LAN of its
own), else the /24 of an IPv4 address and the /32 of an IPv6 one, public or not (what one provider gets; 6to4 and Teredo too, which
carry an IPv4 address). The limits apply to public addresses everywhere, and to all addresses on a public network.

| Limit | Value |
|---|---|
| contacts of one block in a bucket, in the table | 2, 4 |
| queries of one lookup, to one block | 64, 4 (a candidate that another node named, past them, counts as failed; a contact of the own table is asked all the same) |
| connections of one block queued or being answered at a time; new ones | 4; 20 a second, 100 at once (a peer that opens connections and says nothing holds 4 handlers at most, for the 2 seconds the handshake and the request of a connection have together) |
| records stored or proved from one block | 50 a second, 100 000 at once (a home that was alone sends them all); a record of an owner the custodian does not know counts as 256 if it takes that owner, else as one |
| alerts of the node from one block waiting in its jobs (also when tried again) | 8 |
| relays (waiting or under way) of the homes of one block | 2 |

The two rates, of connections and of records, are all the rates there are. An `ALERT`, a `PROVE` and a `CLAIM` are each the one request
of their connection, so the rate of the connections bounds them, and with them the signatures a block can make a node check: one for
an ALERT, 8 for a PROVE (each also a record token), that is 160 a second for a block at most, about a hundredth of a processor. A
handler takes the handshake and the request of a connection within the same 2 seconds. The rates are buckets of tokens, kept for 4096
blocks (an entry with no connection is reused, the one used longest ago). The place of a block in that table comes from a hash keyed
with a secret of the node: blocks chosen to land in one place and push each other out, each back with a full share of tokens, would
have to know it.

**The routing table.** Buckets by the number of leading bits an ID shares with the node's own, the least recently seen contact first.

- A contact enters the table only when it answers, never from a NODES answer, and only within the limits by block: one attacker's
  nodes, on its few networks, cannot fill a bucket or the table. It goes to the tail of its bucket each time it answers.
- A full bucket pings its weakest contact (the one that failed most, the oldest among equals) and keeps it if it answers; the newcomer
  waits, and takes the place of a dead contact once it has answered a ping of its own. So an attacker cannot swap good contacts for
  its own by making one miss an answer.
- Three failed exchanges in a row at its own address drop a contact. One at an address that an answer named for it does not count:
  names of a known node at dead addresses cannot drop it.
- A known contact moves to the address it answered at only when its own failed since it last answered, and the new one's block has
  its share: a node that names it at an address of its own, which passes the bytes on to it, cannot take its place in the table and
  then cut it out.

**Whether the others reach a node.** A node that asks tells its port itself, so it is not taken at its word: the node asked pings it
at that address (3 seconds, one ping at a time for a bucket, in turn with the alerts that wait) and takes it when it answers. A node
that does not listen (`--listen 0`) tells port 0 and is never put in a table: it dials out, publishes, polls its mailboxes, and is
never a custodian. A home whose router lets nothing in listens in vain, and must live the same way:

- A node counts its port as open for an hour after a connection of another node came in, and for its first two minutes, and again
  for two minutes when it gets its first contacts after having none (the probe: those it asks dial it back).
- Without a connection in that time it tells port 0, takes no place in its own lookups, polls its mailboxes every minute and dials its
  partner or meets it at a relay (7.7). For two minutes of every hour it tells its port all the same, and the first node that dials it
  back gives it its place again.
- After a quarter of an hour of this (eight probe times) with contacts and no connection, it tells the user on the terminal that
  other nodes cannot connect to its port, and what to do (7.9), and it no longer announces itself in the table of BitTorrent. The
  first connection that comes in ends that, and the user is told so too. On a network with homes an open port is dialled within
  minutes: each home makes a lookup of a random ID every ten minutes for its estimate of the network.

**Lookups** are iterative, with α FIND_NODE always in flight: α workers each take the closest candidate not asked yet, among the `want`
closest that did not fail, and the next one as soon as its answer comes, so a slow or dead node holds one worker and not the lookup.
`want` is 20 to find nodes, 5 to find the custodians of a record or the mailboxes of an owner. The result counts the node itself
while it counts its port as open.

- A lookup ends when those `want` have all answered, or after 64 queries: answers that keep pointing at new nodes cannot make a
  lookup endless.
- It asks at most 4 nodes that others named in one address block: answers that all point at one network, a victim or the attacker's
  own, do not make the node dial it more. The contacts of its own table are asked whatever their block (the table has 4 of a block at
  most), so names that fail, placed in the block of a node the lookup knows, cannot keep it from that node.
- A node is believed while the nodes it names answer: when three more of them failed than answered, the rest of what it named is given
  up. Answers full of closer identities that do not exist cost a hash each to make.
- A candidate named again at another address before it answered keeps the last such address, and is asked there when its own fails: an
  answer that names a node first, at an address where it is not, cannot hide it from the lookup.

**Publishing.** The custodians of each record, then one STORE per custodian with all its records, 16 custodians at a time, and after
it the PROVEs of the records it said 3 for, 8 at a time, until one fails. A dead or slow custodian holds one of the 16 for a timeout,
or two. A custodian whose PROVE failed, or that told a coincidence the node could not prove yet, counts as not holding those records:
they go to it again at the next republish. Publishing does not hold a lock across an exchange: a publish goes on while a republish
waits for a custodian.

- **The custodians of a key without a lookup of its own.** A lookup finds the 20 nodes closest to a target T, and the node keeps it
  for an hour: the custodians of a key K near T come from it when it shows that they are the 5 closest of all. A node it does not have
  is at least D from T, D the distance of the farthest it has; with `d(T, K) < 2^b`, a XOR with it changes only the bits of a distance
  below b, so that node is at least D with those bits cleared from K. When the 5 closest to K among the 20 are nearer than that, they
  are the closest of all. Only a whole lookup is kept: one that left no node closer than the farthest of its result unasked (it did
  not stop at its limit of queries); a whole lookup that found fewer than 20 knows every node that answers. One cut short serves its
  own key only. The two lookups around K in the order of their targets are tried (the nearest: they share the longest prefix with K),
  else a lookup of K itself. A custodian that answers "not a custodian", or does not answer, makes the node forget the lookup it came
  from. A home thus makes a lookup per region of the IDs per hour, not per record: on a test of 31 nodes 2000 records go out in 0.5 s
  (1.4 s with a lookup per record).
- **`own.bin`** keeps the records the node published, in their order: `PZOWN002`, F, then the short form of each. A record is written
  once its STORE went out (one cut by a stop is given again after the restart). After a restart the home gives its records again from
  the first (it reads its `dp.bin` from the start): those `own.bin` has, in the same order, are not sent again (whatever their zero
  bits), and the first that differs ends that: `own.bin` is cut there, as the records after it are not the home's any more (another
  `dp.bin`).
- **The republish**, two minutes after the start and then every day: the custodians of each record again, with new lookups, and a
  record goes only to those it did not have at the last republish: the nodes that joined since, or that moved up among the closest of
  a key as others left. With no node come or gone it sends nothing (`t_dht`: 486 copies, then 0, then 20 after a node joined, all of
  them to it). It reads `own.bin` 65 536 records at a time and sends them in the order of their keys: a batch of 255 then has keys
  that follow each other and goes to a few custodians (in a simulation 5, 9 and 47 at 100, 1000 and 10 000 nodes, where records in the
  order they were found go to 100, 695 and 1183).
- **`own.cust`** keeps what the last republish saw: the records `own.bin` had, the time of the last republish to every custodian, and
  its clean lookups (target and IDs), those whose custodians all took every record they were given. A record that not all its
  custodians took (one refused, did not answer, or left its PROVE unanswered or unproved), or whose custodians came from a lookup cut
  short, makes unclean every lookup that would show it held, and the records those cover go to all their custodians the next time. The
  records published since go to all their custodians too.
- **To every custodian**: once a week every record goes to every custodian, so a custodian that lost its store gets it back, and a
  coincidence lost on the way comes again (a record that comes again gets its `COINCIDENCE` again). And at once when the node gets
  its first contacts after having none, if a record went meanwhile to no other node: the points of the first home of a network, or of
  a home that was cut off, go then. Custodians do not copy records to each other.

**Bootstrap.** The `entry=` lines of the network file, the addresses given with `--peer`, the saved `peers.txt` (whose lines name the
identity too, which is checked) up to half of the 64 tried, then the addresses found in the table of BitTorrent (7.9). A PING to each,
16 at a time, until 8 answer; then a lookup of the own ID fills the buckets. The contacts that answered are saved to `peers.txt`
(`address xonly-hex`, one per line) then, every 5 minutes and at stop. A node with an empty table tries again every 30 s.

**Refresh.** Every hour each bucket that had no lookup in its range gets one, for a random ID in it (from the first bucket a node ID
can be in to the one after the deepest that has contacts).

**Threads.** One accepts connections, 8 answer them (a connection that finds them all busy and 64 waiting is closed, and so is one
whose block is over its limits), one runs the jobs that take time (the proofs of an alert, the ping of a full bucket: each kind in
turn, the oldest first), one does the periodic work above, one meets the others in the table of BitTorrent and keeps the port open on
the router (7.9), one copies the bytes of each relay under way (7.7); a publish has 16 of its own while it stores a batch, and a lookup
3.

### 7.5 The session of a coincidence

Between the two homes, over a Noise channel between their identities (`src/peer/session.c`, run in a thread with the channel and the
chain given as interfaces). Party 0 is the owner with the smaller identity; `eid = SHA256("pznet1/eid" || F || record_0 || record_1)`;
F, the party whose tiny coin goes into the second transaction, is the record of the smaller type when the last bit of
`SHA256("pznet1/first" || F || x || the two types, the smaller first)` is 0 and the other when it is 1; S is the other party. The point
and the types come from the walks, so neither home can choose its part (a new identity changes the order of the parties, not F). Every
step is a message both sides send and then read (types 16 to 26: `S_HELLO`, `S_PROOF`, `S_PLAN`, `S_SIGNER`, `S_SIGNED`, `S_TINYSIG`,
`S_ABORT`, `S_ALIVE`, `S_SECOND`, `S_FEE` and `S_COINS`; an `S_ABORT` with its reason can come instead of any of them; `S_ALIVE`,
empty, goes every minute while a side waits for blocks or for an answer of its chain, so that the partner does not give up and NATs and
relays do not cut the channel as idle, and the reader skips it):

1. `S_HELLO`: my record, your record, a nonce, the script of my tiny coin, the latest version of the terms of the payout I know (1
   byte), my payout script. Each side checks the records, that they are a useful coincidence, that they belong to the two ends of the
   channel and that the other hello is about the same pair. The tiny coin, F's only (the script S sends is not used), grows with the
   fee rate (step 2): twice the fee of F's cancel at the lower of the two rates the homes propose, but at half the rate of the session
   at least, and the dust limit, 10 000 satoshis at least, so F can cancel at any rate (were its coin worth less than that fee, S could
   hold the second transaction back with nothing to fear). F keeps it when a try fails, so it is not sized by the higher rate: a
   partner F that proposed 4 times the other's rate would have a coin 4 times as large, and gain by stopping after the first
   transaction. It comes from the prize, and the second transaction spends it with the prize: the share of the author of what its fee
   leaves, the rest half each (below); the payout scripts must be of standard addresses. The pair pays by the older of the two versions
   of the terms; one that neither home knows ends the session. The nonce is 32 bytes from the system, new in every session: the
   partner's proof is made over it, and the two nonces make the ids of the signings (step 5), which must never repeat.
2. `S_PROOF`: the proof of possession of my record over your nonce. Then, and not before, each side asks its chain whether it is up to
   date, and sends `S_SECOND`: the second transaction of a payout of this pair it signed in an earlier session (empty when none). A
   side without one takes the partner's, checked as in step 7, and so does a side whose own is in no block when the partner's spends
   the same coins at a higher fee (a bump this side did not get whole, step 8): both decide from the same one. Then each side asks what
   fee its chain estimates, and sends `S_FEE`, the fee rate it proposes (8 bytes): a stranger's hello makes a home ask its chain
   nothing. When either side has a second transaction in no block yet, the session settles that payout first (step 8): a home stopped
   after it signed a second transaction, or one that lost its record of it, still gets paid. The fee rate is the higher of the two.
   Each proposes twice the estimate of its chain for a confirmation within 2 blocks, at least 20 and at most 1000 sat/vB: these
   transactions move a prize, and no such fee is large beside it. A rate above the home's limit ends the session, and so does a
   partner's rate more than 4 times the home's own: every try of the payout pays it from the prize. It shows the distance, hence the
   piece, so no other proof of the piece is needed. The pieces (`src/peer/pieces.c`): with `D = t0 − t1`, `x0 = base − d0/D`, `x1 =
   d1/D` (mod n); either public piece is computed by anyone from the record (`d·G = R − t·Q'`), and `X0 + X1 = P`. The hello and the
   proof of the partner are awaited 30 s at most (it makes them at once); every later message 5 minutes. Until the partner proved its
   distance a wait counts from its start, and `S_ALIVE` does not move it; after, each `S_ALIVE` gives another wait, for 2 hours at most
   (the partner's chain may be behind).
3. `S_COINS`: the outpoints of the confirmed coins of the puzzle my chain shows (36 bytes each, the txid in internal order and the
   index, big-endian), at most 64. Each side keeps those both lists hold: two chains a block apart, or a coin that came to the address
   in a block during the session, would give two first transactions (and anyone could keep that up with a coin a block); a coin only
   one side sees is left to a later session. Then `S_PLAN`: `SHA256("pznet1/plan" || the first transaction)`, which each side built on
   its own from those coins (section 8); a different hash stops the session. When the chain of a home shows nothing a payout takes at
   the address (no coin, or dust alone: coins worth less than 3 times the fee of their input, as a puzzle address collects them), the
   session ends there, before `S_COINS`: after a payout of the pair (step 8), paid; on a solved puzzle (section 5), with nothing to
   pay; on a node of one's own, with the prize taken, by another pair or by whoever has the key; through servers it proves nothing
   (they may hide the prize), and a later session asks again. With nothing to pay or the prize taken the home starts no other session
   and stops pzsolve. Then the two-party signing of its inputs (step 5; only now, when the partner has proved its distance and builds
   the same transaction), the broadcast by both, sent again at every block, and one confirmation. F first sends to its payout address
   its tiny coins of earlier sessions of the pair whose first transaction's prize output is spent in a block (a failure or a restart
   left them: no second transaction can take them any more).
4. `S_PLAN` again for the second transaction, built from the first; then F sends `S_TINYSIG`, the scriptSig of its tiny coin, which S
   checks.
5. The two-party signing: pzsign on each side, its messages (0x81) relayed as `S_SIGNER(more, bytes)` in pieces of at most 65 000
   bytes, `more` = 1 on all but the last piece; `S_SIGNED(status)` ends the messages of a side. Each signing has its id
   `SHA256("pznet1/run/" || 'A', 'B' or 'R' (a bump, step 8) || eid || nonce_0 || nonce_1)` (the nonces of party 0 and party 1). **S is
   the party of pzsign that gets the signatures first** (section 7.6): its pzsign has them at the end of the protocol, and F's only
   from S's last message, which carries them. So in the second transaction S has the whole signature first, and F, whose tiny coin is
   in it, holds the cancel; a last message of F that is garbage, or missing, leaves S without a signature, and F without one too. The
   first transaction, which only gives the prize back to the puzzle, is signed the same way. pzpeer never relays an error of pzsign:
   its reason would say which check failed, and a failure must tell the partner nothing of where it happened; the `S_SIGNED` with no
   signatures that follows stops the partner. A signing ends when no whole message of the partner came for 5 minutes, and after 15
   minutes in all, whatever else comes on the channel (one more wait at most); signatures that verify are kept whatever the partner
   sends after them, or however it leaves.
6. S keeps the second transaction (`HOME/pairs`) and sends it, again at every block until the prize moves (and every 10 minutes while
   the pair has no session, from the home itself); it stops waiting when F's tiny coin is spent alone in a block, the cancel, which
   voids it. F waits 3 blocks for the prize to move; if it does not, F sends the cancel, its tiny coin to its payout address, and the
   transaction S may be holding is worth nothing; it sends the cancel again at every block until it is in a block, or the prize moves.
   A signature held back so costs F about half an hour, 3 blocks and the block of the cancel, only when blocks come on time. A spend
   counts only once it is in a block: one in the mempool can still leave it, and S hold the second transaction again. F also sends the
   second transaction itself when it got the whole signature, and then does not cancel. A wait asks the chain once a block (and again
   every minute while it does not answer: Electrum servers answer so for a transaction none of them has, the cancel while the second
   waits in the mempools); a wait for n blocks counts them from the first height the node gives, and gives up after (n + 6) × 20
   minutes if the chain stops (a node that stops answering keeps its last height): the session ends instead of waiting for ever, and F,
   then, tries its cancel. A wait also gives up two blocks after the coins it waits on went another way in a block (an old copy of the
   first transaction, another pair's). The inputs of the second transaction signal that it may be replaced (sequence 0xfffffffd, BIP
   125), for its bump (step 8).
7. The payout counts only when the spend of output 0 of the first transaction is this pair's second transaction: another pair's first
   transaction can spend it too, the prize going back to the puzzle address, and a reorganization can leave the first transaction out.
   A side tells by what its chain shows, the surest first (`by_second`). The transaction that spent the prize output, where the chain
   gives it (`spender` of `session_chain`: a light chain proves a spend by that very transaction, a node keeps no index of the spends):
   it is the second, in whatever version, when it also spends F's tiny coin, output 1. Then an output of the second transaction the
   side holds, in a block: a node lists it while it is unspent, and a light chain also proves its spend. Then F's tiny coin, which only
   the second spends along with the prize (F's cancel spends it alone): unspent on a node, nothing was paid; through servers, which may
   hide its spend, that says nothing, and a later session settles it; spent, it is the payout for F without the second, which signed no
   other spend of it. A side that holds the second and sees none of its outputs on a node takes the pair for not paid. A second
   transaction that comes in the `S_SECOND` of a later session is checked (`second_ok`): it spends outputs 0 and 1 of one first
   transaction, and both its inputs are validly signed, which only the two homes together can do for the first; that signature covers
   every output, so they are the ones the home signed for then (they are not compared with the payout addresses of the later session: a
   home may have changed its own since). The joint signature is by the key of the puzzle, the same for every pair of the network, so
   the transaction is this pair's only when it spends the first transaction the home recorded, or, for a home without a record, when
   its tiny coin is the home's own (F) or it pays the home (S): the second of another pair is not taken.
8. A second transaction of an earlier session that is in no block yet (the chain did not take it, or a home stopped before its block)
   is settled before anything else. One whose two coins are still unspent and whose fee is less than half of what the rate of this
   session gives (the chain asks more now, and it could wait for ever) is bumped first (`payout_bump`): both sides build it again from
   the same coins to the same outputs, those of the kept transaction and not the payout addresses of the day, at the rate of the
   session, its values by the same split; then its plan, F's `S_TINYSIG` and the two-party signing as in steps 4 and 5, and the new one
   is kept and sent, and replaces the old one in the mempools. Whichever of the two is mined pays each side its share. No try of the
   payout counts (no prize moves); the signing counts as any. A partner can raise the rate of a session to 4 times the home's, so a
   bump comes at most once each time the rate doubles, about 6 times between 20 and 1000 sat/vB. Then the kept one is sent at every
   block, for 144 blocks at most, until output 0 of its first transaction is spent in a block: paid (step 7), or taken by another pair.
   One whose coins went another way (F's cancel, or another pair) is forgotten. Then the session goes on with what is at the address:
   coins sent there after a payout are paid out by a new payout of the pair, whose second transaction, once signed, is then the one
   each home keeps.

   The payout needs the key nowhere: the two transactions pay the prize, 45% to each and 10% to the author, with the joint signature
   alone, and each home keeps its piece. What only the key opens stays under the joint key: the coins of the address on the chains that
   split from Bitcoin in 2017 and after (the prizes of 2015 and of July 2017 are there too: 1.40 BCH and 1.40 BSV at #140, about 300
   euros in November 2026, against 14 BTC), and the dust that no payout takes.

**Publishing the pieces** (`pzpeer piece` and `pzpeer key`: `home_piece` in `src/peer/home.c`, `src/peer/pieces.c`). Each home can
publish its piece of the key of a pair, on its own, when and if it wants; once both have, anyone has the key. `pzpeer piece`, with the
`--puzzle`, `--network` and `--dir` of the home or started in its folder, needs no partner and no network, and the home may be running.
For each pair of `HOME/pairs` it prints one line, to paste where others read it:

```
pzpiece1:<public key of the puzzle, 66 hex digits>:<pair, 8 hex digits>:<piece, 64 hex digits>
```

The pair is the start of its eid, as the terminal names it; the piece is `x0` or `x1` of step 2, 32 bytes, big-endian. The home reads
the distance of its point from the `dp.bin` of the campaign, and prints the line only when its piece and the public piece the partner
proved it holds add up to the key of the puzzle. `pzpeer key LINE LINE` (or the lines on the standard input, among other text or not,
any number of them) is for anyone, with no home: it takes two lines of one public key and one pair, adds the pieces, checks the sum
against the public key, and prints the private key, its WIF, its address and the number of the puzzle. It says when the lines are of
two puzzles or two pairs, when they hold the same piece, and when they do not add up to the key (a wrong digit). Without pzpeer, with
any tool of secp256k1: the key is

```
k = (a + b) mod n      n = FFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFEBAAEDCE6AF48A03BBFD25E8CD0364141
```

with a and b the pieces of the two lines, and `k·G` is the public key in them.

A pair is in `HOME/pairs` once its partner proved, in a session, that it holds the other piece (step 2), paid or not. A piece published
before the prize is paid lets the partner take the whole prize alone, and so does any home whose walk joined this one's. So `pzpeer
piece` shows the piece of a pair only once its payout is in a block, and names the pairs it leaves out; on a solved puzzle, which has
nothing to protect, it shows them all, and `--unpaid` shows them all anywhere. It does not ask the chain: a payout a few blocks deep is
the time to publish. Once both pieces are public, whoever is first takes what is at the address, or comes to it later, on Bitcoin and
on the chains that split from it. What else a piece gives away: the partner has the whole key from the first of the two publications,
alone until it publishes too, so the home that publishes first leaves it what only the key opens. And a piece is the distance of one
point of a walk of the home, from which anyone computes the distance of every other point of that walk and of the walks that joined it
(the jumps are public), and can then prove those points as its own (7.2): on a network that still searches, the home gives away its
place in the pairs they make.

**The limit of failed signings.** A bug of the signer could leak a bit of a piece through each signing that fails (a selective
failure), so the home counts them in `HOME/failed-signings`, lines `<hex of the network fingerprint, of SHA256("pznet1/fail" ||
fingerprint || x of an own point), or of SHA256("pznet1/ever" || fingerprint || identity of the home)> <failures>`, and on the line of
a network the time of its first failure (a line at 0 is left out): every run of pzsign counts as failed before it starts (written
through a new file, synced, that replaces the old one) and is taken off when it gives valid signatures, so a crash or a kill in the
middle counts; a pzsign that could not start counts nothing, nor one that got no whole message of the partner's pzsign (a partner late
or gone: what may leak is in the answers to its messages), and neither does P2 (F) when it gave all its messages and only the
signatures of P1 did not come or do not verify (pzsign ends with 0x84): nothing it answered depends on that, and a partner that keeps
them could otherwise use up the home's count. At 10 failures on a network in 30 days, with any partner, 3 on one own point for ever,
with any partner (the piece at stake is that of the point, and whoever knows the distance of the other point can name it again under
new identities, each a new eid), or 64 of the home on the network for ever, the home signs no more there, and says so before the plan
of the first transaction, so that the partner's pzsign does not start (it would count a failure of its own). Runs may overlap: each
counts on the line of the network before it starts, so at most 10 are under way. The count of a network starts again 30 days after its
first failure: a partner that spoils its messages, with the points of a merger, could otherwise stop an honest home on the network for
ever. The count of a point does not bound what leaks of a walk: once a tame and a wild walk of two homes have met, both find every
later distinguished point of that path, each a new coincidence of the same pair, and the pieces of the home there differ from one
another by sums of jumps that anyone computes from the public seed. A leak about one is a leak about all, and each new point would give
the partner three more failures. What bounds it is the count of the network, ten every 30 days, and, since that one starts again, the
count of the home: at 64 failures in all (kept under the identity of the home, which comes from its seed) the home signs nothing more
on the network, and the reason it gives says what to do: move `home.seed` away and start again. A new seed is new walks and new pieces,
and what may have leaked of the old ones is worth nothing; the points of the old seed are lost to the search.

**The limit of payouts.** Each first transaction pays a fee and F's tiny coin from the prize, so a payout counts, in the same file
under `SHA256("pznet1/paid" || fingerprint || x of the own point)` and `SHA256("pznet1/pays" || fingerprint || identity of the home)`,
from the signing of its first transaction until the prize is paid. At 5 on one own point the home tries no more there, and at 10 of the
home on the network, for ever, it tries no more on the network (the reason says to move `home.seed` away, as for failed signings).
Without them a partner can make the pair try again and again: F spending its tiny coin before the second transaction, S keeping either
signature back, an old copy of the first transaction sent before the new one; each try costs the prize a fee and a tiny coin, and a
partner F gains by it (it keeps its tiny coin whole, and loses only its share of the fee). The count of a point alone does not bound
it: each later point of a walk that met the partner's gives 5 more tries. Ten: a prize is paid once, so an honest home has a few tries
that did not pay at most (a restart, a partner gone, two pairs of the same homes at once), and ten fees and tiny coins are about 0.005
BTC at 80 sat/vB and 0.06 BTC at the ceiling of 1000. A line of an own point is above 0 only while that of the home is, so a network
has at most 3 + 64 + 10 lines in the file. Not done yet: the count published in the network and countersigned by the partner, so that
it survives a restore of the seed; the file is next to the seed and goes with it in a copy.

**The share of the author** (`src/peer/payout.c`). The second transaction has a third output: 10% of what its fee leaves goes to the
author of pzpeer, at `bc1qfw2y5xzvsy6w70rwqfq6n65tahk906678c7tvz`, and each home gets 45%. The share and the address are in the code,
by version of the terms (`payout_author`), not in the network file nor in an option: nobody sets them, and they are outside the
fingerprint of the network, so a later version may change the address or lower the share without a new network and without losing a
point. A pair pays by the older version of its two homes, which a newer one knows: an older home and a newer one
always pay each other. The second transaction is signed by both homes together, and a home checks its outputs before it signs (the
plan; one it gets later from the partner, `second_ok`, carries that signature over all of them): a home that runs a program changed to
leave the share out pays it all the same when its partner runs this one, and the session fails otherwise. A home whose pzsolve finds
the key on its own sends the coins of the puzzle at once, 90% to its payout address and 10% to the author (`solo_payout`, `sweep_tx`),
but only once its own sessions are over and no second transaction it signed waits for its block: one of them may be paying it with a
partner, whose share it would otherwise take. The public key of the puzzle is known, so that transaction shows nothing and goes to the
public mempool; it is tried again every minute for an hour while the chain does not take it, and the key goes on the terminal once the
coins are sent (or at the last try). The coins are those of a session, the scan of the address and its named coins, all of them or none
(8.2: when the chain does not answer about every coin, it sends nothing, and says why). A key pzsolve encrypted is not read, and its
line says so. The terms are shown at the first start of a home, which asks to accept them (or `--accept-terms`), and in one line at
every start.

**The pairs of a home** (`HOME/pairs`, `src/peer/home.c`). A pair goes into the file when its partner proves its piece: a line `<eid>
<txid of the first transaction> <height of the payout> <second transaction, or -> <record of the home> <record of the partner>` (hex),
the txid all zeros and the height 0 before a payout. The first and the second transaction are written as soon as the second is signed,
the height once the payout is seen in a block; the file is written again whole, through a new file, at each change of a pair. `pzpeer
piece` publishes from it. At a start the pairs with a payout have a session, which settles a second transaction that was in no block
and pays out the coins sent to the address since (step 8); the others start again with the alerts of the table. With the prize paid
pzsolve has nothing more to search: the home stops it, and does not start it again at the next start; it stays on, a custodian.

**What the terminal shows.** Every line has its time, is at most 80 columns wide and goes on under its own text; a path, a txid or a
key that does not fit gets a line of its own (`home_wrap`, the one function that breaks the lines of pzpeer). At the start the terms,
the payout address, the chain, the home and its network. A home that finds points faster than it publishes them (a few hundred a second
on a test machine: at dpbits 30, tens of graphics cards in one home) says so with the status line, with the number of points that wait
in its dp.bin. Then one line for each step that matters, with the pair it is of (`pair 1a2b3c4d: ...`, the 8 digits `pzpeer piece`
shows too): the coincidence and its partner, the proofs, each transaction sent (its txid) and confirmed, F's wait and cancel, and the
end of the session: `paid: 0.44997 BTC to the payout address of this home`, `not paid: REASON`, `cancelled: REASON`, or that nothing is
at the address to pay; after a payout, and on a solved puzzle, one more line gives the command that publishes the piece (`pzpeer piece`
with the options of the home). With the prize paid, taken, or nothing to pay, pzsolve stops; a coincidence that comes after starts no
session, which one line says, and a meeting of two walkers of the same kind is told once. A home that paid stays on, a custodian. When
pzsolve ends on its own the line says whether it found the key (and where it is) or why it stopped; one that found it sends the coins,
and a line gives the amounts and the txid, or says that nothing is at the address. Every 10 minutes a line of the network: its nodes,
the points in all, its jumps a second and the share of this home, with what it gets of the prize on average (its share of the work
times the 90% the terms leave to the homes: two homes split a prize, one alone takes it whole, so either way the share of the work),
and the time within which the key comes with half the chance and with 9 in 10. The network is estimated from what this home keeps as a
custodian, so only a home that listens shows it: a record goes to the 5 nodes closest to its key, so the network holds about `held ×
nodes / 5` records (`held` those this home keeps), each worth `2^dp` jumps on average with dp its zero bits, and its rate is the growth
of their worth over the last hour. The nodes come from the distances of the 20 closest to a random point (`dht_nodes`: the j-th of N
nodes is at about j / (N + 1) of the space of the IDs), a fifth off for one lookup, the mean of the last six used. Then the model of
pzsolve: the key comes after n jumps with `P = 1 − exp(−(n/c)^2)`, `c = 1.18 / 0.8862 × √W` (1.18 is the cost of the walk of `net-06`,
section 6), and given the work done (`done`) half the chance is within `√(done² + c² ln 2) − done` more jumps, 9 in 10 within `√(done²
+ c² ln 10) − done`. `t_dht` checks the estimate on 30 nodes and 2000 records (about 32 and 2120). It saturates when the custodians are
full (`--store-gb`), and it trusts nothing a node says about itself: a point costs the work of a point, real or not.

**The daemon** (`src/peer/home.c`). A session starts on the alert of the table (both proofs checked there) or on a hello that names the
pair; anyone can copy the x of a published record into a record of its own, so a session started by a hello alone costs little before
the proofs (pzsign starts after them, step 3), at most 16 of them run at a time, one per partner, and their slots are given back when
they end unless the partner proved its distance: at least 48 of the 64 slots are always there for the pairs the table alerted. Once a
partner proved its distance on an own point, the point has its pair: no other pair on it gets a slot, a session of another pair on it
ends at its own proof, and the slots other pairs hold on it are given back when their sessions end (the records of one partner named
under other identities, which a custodian alerts together, and copies that nobody can prove); while a session runs on a point a hello
for another pair on it is refused. The rule lives in memory: after a restart another identity of the same partner may be the pair of
the point, and it finds the same counts of failed signings and of payouts, which are by the own point, not by the pair. A pair that the
table alerted, or whose partner proved its distance, and whose session did not pay starts again 10 minutes after it ends, up to 144
times (a session may wait for blocks for a day); then its slot is given back, and an alert that comes again starts it afresh, within
the limits above. Two walks that met give a coincidence at every later point of their path, each a pair of the same two homes: their
sessions run one at a time, as each would build its first transaction from the same coins. A pair whose partner is in a session waits
for its end, and a hello for another pair of that partner is refused meanwhile; when each home started a different pair, and both
still wait for their channel, the pair with the smaller id goes on, which the two homes work out alike. Once the prize is paid, taken,
or there is nothing to pay, the pairs that wait give their slots back; those that paid, or signed a second transaction, go on.

**The watch of the prize.** A home asks its chain for the named coins of the prize (the `prize=` lines of the network file, the table
of the program for its networks) when it starts and then every hour, so that it does not search for a prize that others took: a pair it
has no part in, or whoever has the key. The prize is gone when each named coin is spent in a block and no coin worth a payout is at the
puzzle address. A node of one's own says both. Servers may hide a coin, so through them each named coin must be proven spent by the
transaction that spends it, and so must what that transaction paid back to the address (the first transaction of a pair does, and a
cancel leaves the prize there), 8 times over at most; what they do not prove leaves the home searching. Then pzsolve stops, or is not
started, and the home stays on as a custodian. A network without named coins, and a solved puzzle, are not watched; a home that saw the
prize gone looks again only after a restart.

`tests/peer/t_session.c` runs both homes against each other with the real pzsign, on a chain in memory that checks every input or on a
bitcoind in regtest; each of its cases says what it checks.

Not yet handled: a first transaction whose signature encoding a third party changes before it is mined (its txid changes: the session
waits for its own txid and gives up); the state of a session is in memory only (after a restart the pair starts again from the coins as
they are), but for a payout (`HOME/pairs`); two sessions of one puzzle at once build their first transactions from the same coins, and
the one that loses gives up two blocks after the other's is in a block; on a node, a second transaction whose outputs are all spent
before the home looks again (it was stopped meanwhile) is taken for not paid, as nothing tells it from one that was never mined: the
home then finds the prize gone; F without the second (the partner kept the signature) reads the payout from its tiny coin, which a node
also shows as spent after a reorganization that left the first transaction out for good.

### 7.6 pzsign

pzsign runs the two-party ECDSA of cb-mpc, Coinbase's library (after Lindell 2017; MIT; a copy in `signer/vendor` with two changes
for Windows). pzpeer starts one `pzsign sign` for each signing (`src/peer/signer.c`), gives it the job and relays its messages to the
partner's pzsign (7.5, step 5). [signer/README.md](https://github.com/boulayo/bitcoin-puzzle-solver/blob/main/signer/README.md) has its frames, its job and its envelope byte by byte, its
steps and its tests. What a session rests on:

- **The job** names the party (0 or 1), the party that is P1 of the protocol, the signing id, the own piece (that of party 0 includes
  `base`), the two public pieces, which pzpeer computes from the records (7.5), the puzzle key and the digests. The pieces are checked
  before anything else: each `x_i·G` equals its public piece, and the two add up to the puzzle key.
- **A signing** imports the two pieces through the key generation of the library, with each party's piece in place of a random one
  (the commitments, the proofs of knowledge of the pieces, a fresh Paillier key of P1 with the proofs that it and the encryption of its
  piece are well formed); the key must come out as the puzzle key. Then it signs all the digests in one run. The name of P1 carries the
  signing id, and every proof is bound to an id that both sides make random together, so that no proof counts in another signing. No
  presignature, no state between signings, nothing on disk.
- **P1 gets the signatures** from the protocol and sends them to P2. Each side verifies them against the puzzle key before it gives
  them to pzpeer, which verifies each again with libsecp256k1 in the transaction (section 8). That last message can be lost after P1
  has the signatures: P1 ends with them and P2 with an error. pzpeer makes S the P1 of every signing: this is the case of the cancel
  lever of step 6 of section 7.5.
- **The end** of a signing is one frame: the signatures (0x82); the reason of a failure (0x83), which pzpeer never relays; or 0x84,
  from a P2 that gave all its messages and only lacks the signatures of P1, which pzpeer does not count as a failed signing (7.5).
- **No timeouts**: pzpeer ends a process that does not answer, and kills it once its last frame came or did not come in time (a pzsign
  that stopped reading would otherwise keep the relay of the partner's messages waiting for ever). Its pipes are not inherited by any
  other program pzpeer starts, nor are dp.bin and the sockets.

**The review of how pzsign uses the library** (by the author of pzsign, not an outside audit). What was read: `pzsign.cpp`, and in
cb-mpc the two-party key generation and signing (`protocol/ecdsa_2p.cpp`, `protocol/ec_dkg.cpp`), the proofs they use about Paillier
(`zk/zk_paillier.cpp`) and the commitments (`zk/zk_pedersen.cpp`, `protocol/int_commitment.cpp`, `zk/zk_unknown_order.cpp`).

- The commitments of the key generation are in a fixed group: its modulus is a constant of the library and its second generator comes
  from a hash, so neither party chooses them. The proofs that P1's Paillier key and the encryption of its piece are well formed take
  their challenges from the other party after P1 committed, so they cannot be retried offline. Their margin is about 2^-50 a run, not
  2^-128: a P1 that cheated in them and was lucky once could learn the other piece in that run. Every failed run counts toward the
  limit of failed signings (7.5), 3 on an own point, so the chance stays near 3·2^-50.
- A message of the partner inside the size limit of its phase can make the library reserve about 400 times its size (about 120 MB for a
  run of 64 digests) before it is refused: memory only, and the runs under way are bounded by the limit of failed signings (7.5).
- The signing uses the default protocol of the library, which makes P2 prove its last message well formed: the variant without that
  proof, whose failures can leak a bit of P1's piece, is not used. That proof uses commitments modulo a number whose factors Coinbase
  generated once (its `SECURE_USAGE.md`); with the published proof that the parameters are related as they must be, the one trust
  left is that nobody kept the factors: whoever did could cheat in that proof as F, which is what the limit of failed signings
  (section 7.5) bounds.
- The digests are given to the library reduced mod n: ECDSA uses nothing else of them, and the library's proofs and its own check need
  them so (the tests sign a digest above the order).
- `signer/test.py` plays the partner that cheats: one byte changed in the middle or in the header of each message, in turn, or the
  message dropped; the messages of an earlier signing given again; another digest; another signing id; a piece that is not its public
  piece; pieces that are not the key; malformed jobs. In every case no side gets a signature, but P1 when its own last message, the
  signatures themselves, is the one damaged.

What this does not give: a proof that the library has no flaw. Its protocols have published specifications and proofs, and the library
had two audits in 2024; an implementation can still differ from its proof, and finding that kind of flaw is the work of an outside
audit of how this network uses it.

### 7.7 The relay

Most homes are behind a router that takes no connection from outside, and a session needs a channel between the two homes of a pair.
When neither can dial the other, a node that listens joins their connections (`src/peer/dht.c`, the copy in `net_splice`).

- **Which relay.** Time is cut in slots of 60 s (`s = unix time / 60`). The relay of a pair in slot s is the node closest to
  `SHA256("pznet1/relay" || name || s)` (s as 8 bytes, big-endian; name: the eid of the session) that is neither home, found by a
  lookup: both homes find the same one without a word between them. A relay that is down, full or lying costs one slot, and the next
  slot has a relay of its own under another key. A fixed list tried in order would not do: its first relay could hold both homes for
  ever by answering nothing, and two homes that fail on different relays of the list would never meet. So no node placed near one key
  can stop a pair. The clocks of the two homes must differ by less than a slot: each home waits at the relay of its slot until that
  slot ends, so the two waits overlap (the relay keeps a home that waits a slot and a quarter).
- **The joins.** Each home dials the relay (checking its identity), sends `RELAY(name, partner)` and waits until the end of its slot.
  The relay matches two joins with the same name where each names the other as its partner (the handshake told the relay who joined),
  so a third party that names the pair is joined to nobody. It answers `RELAYED` to both, and from then on copies the bytes of each
  connection to the other as they come. It closes a join over its limits, and both joins of a pair it cannot serve; a home whose
  partner did not come is closed after a slot and a quarter, and a join whose partner left meanwhile is not matched.
- **End to end.** After `RELAYED` the two homes run a Noise XX handshake through the relay, on the same sockets: party 0 (the smaller
  identity) initiates, and each side checks that the other's static key is the partner (the initiator before it shows its own). The
  relay sees ephemeral keys and ciphertext only: it can stop or delay the channel, not read or change it. The session then runs on it
  as on a direct one.
- **Limits at the relay:** 32 relays under way at once and 256 homes waiting (a waiting home is an open connection, without a thread;
  with 2 per block it takes 16 and 128 address blocks to fill them; pzpeer raises the files it may have open to 4096 where the system
  lets it, as macOS gives a program 256); 2 relays (waiting or under way) per address block of the homes, counted for the home that
  waits and for the one that joins it (no limit per identity: an identity costs less than an address); 32 MiB per relay, both ways
  together (a session moves about 100 KB, the largest message of pzsign 36 KB); 4 hours per relay (the channel stays open while the
  session waits for the confirmation of its first transaction), and 3 minutes without a byte (a session says it is alive every minute):
  pairs that join and say nothing do not hold the relays. A relay under way is one thread that copies through the receive buffers of
  the two connections. A node of a linear search (section 11) relays nothing: that search has no sessions, and its relays would serve
  strangers only.
- **The channel of a session:** `dht_channel(partner, eid)` gives the daemon one connection with the partner, whichever way it comes.
  Party 0 dials the partner it finds in the table, and so does a side nobody reaches (nobody can dial it). A side the others reach
  gives the partner's own connection (the one `on_session` got) the first slot, then dials the partner too: the partner may not reach
  it, or may wait for nothing (its session gave up on the pair long ago, and a home back after an absence starts it again). Then the
  relay of each slot, slot after slot, while the partner's connection is still taken if it comes, also during the wait at a relay; for
  10 minutes. `home.c` asks it for every session with its hello ready: the partner closes a connection whose hello does not come within
  2 seconds of the connection, handshake included; the chain, which can take longer to answer, is asked only once the partner proved
  its piece (7.5).
- The relay carries sessions only: the proofs of an alert go through the mailboxes (7.3), the requests of the table are not relayed.

`tests/peer/t_net.c` splices two connections, runs 6 MB through them end to end, and checks both identities and the limit of bytes.
`tests/peer/t_dht.c` has two homes that do not listen prove their points to each other through their mailboxes and run a stand-in
session of 2 × 2.4 MB through the relay of their slot, then tries the limits of a relay: a wait without a partner, a third party, the
relays at once, the bytes.

### 7.8 What the network layer still lacks for a public network

| Missing | Why it is not done |
|---|---|
| IPv6 as a way out of NAT | addresses, listening (`::` takes IPv4 too) and NODES carry IPv6 already, but a home does not learn or announce a public IPv6 address of its own: a responder keeps the address it sees. There is no IPv6 on the test machine |
| Tor, optional | a SOCKS5 client in `net.c`, and onion addresses in NODES, which has 16 bytes for an address: a new format. A node behind Tor cannot be a custodian, like one that does not listen |
| A defence of the rendezvous key in the BitTorrent DHT | nodes that sit close to the key there can hide the announces (7.9). The rule that ties a node ID of that table to its address (BEP 42) would make it dear; many nodes of that table do not follow it yet |
| Spot checks of the walks | they need the previous distinguished point of a walk from its owner, so pzsolve and `dp.bin` would have to keep the chain of each walker; a check costs minutes of a core and needs a protocol of its own (ask, walk, revoke a machine) |
| Open connections instead of polls | a home that does not listen polls its mailboxes every minute (a lookup and 5 connections); it should keep a few connections open to reachable nodes and get its alerts on them |
| More than one relay at a time | a pair tries one relay per slot; two homes that cannot reach the same node in any slot (a network that blocks part of the Internet) get no channel |
| The cost of an identity | 16 zero bits cost seconds, so thousands of identities are cheap: the limits by block bound what one network can do, not what many networks (a botnet, a cloud) can |
| An index that fits a home | the index takes 8 bytes a slot, 11 to 23 bytes a record (7.3): 2 GB for the 2^27 records of the default store (5 GB of disk), 4 GB for 2^28 (10 GB); a larger store needs its index on disk |

### 7.9 Finding and reaching the others

**The first contact.** The owner of the network runs no server. Three things make the first contact, used together:

- `peers.txt`: the contacts that answered in an earlier run.
- `--peer HOST:PORT`, or an `entry=` line of a network file: an address from someone who is already in.
- **The Mainline DHT of BitTorrent** (`bt.c`, BEP 5), for who has neither. A node that listens announces its port there under the key
  `SHA256("pznet1/bt" || F)` cut to 20 bytes, and every node looks the key up: a round when it starts, then every quarter of an hour,
  since the nodes of that table forget an announce after about half an hour (every two minutes while it has no contact). A round is a
  lookup with `get_peers`, eight questions at a time, until the eight closest nodes that answered are closer than any node not asked
  yet (96 questions and 20 seconds at most), then `announce_peer` to those eight. A node that knows its port shut (7.4) only looks: its
  announce would send the others to an address that takes no connection. pzpeer asks and never answers: it is a guest of that table
  for some tens of packets every quarter of an hour, over UDP and IPv4. A network of the main chain starts from the well-known
  routers of that table (`router.bittorrent.com:6881`, `dht.transmissionbt.com:6881`, `router.utorrent.com:6881`,
  `dht.libtorrent.org:25401`), unless `--no-bt`; `--bt-router HOST:PORT` gives others, and is the only way a test network uses it.

Only addresses pass through that table, and none is believed: each is a candidate for the next bootstrap, which dials it with Noise
and takes it only when it is a node of this network with a valid node ID; an address that is not public is dropped on a network of
the main chain. The records, the alerts and the sessions never go there. That table takes an announce only for the address it comes
from (the token of BEP 5), so nobody can announce a third party to make the nodes dial it. A packet from that table counts only when
it comes from the address asked, with the number of the question, and is read within its bounds; on a network of the main chain a
node of that table that an answer names at an address that is not public is not asked (the question would go into the user's LAN).

What an attacker can do there: put nodes close to the key, take the announces and give back nothing or only its own nodes. A node
that enters for the first time then finds nobody, or only the attacker, who can hide records from it and delay its alerts (7.4 says
what the table does against that) and can steal nothing: a node stores only its own records, a coincidence is proven by both owners,
and the payout needs both signatures. `peers.txt` and `--peer` do not depend on that table.

**The port.** A node listens on TCP port 28140 unless `--listen` says otherwise (`--listen 0`: it only dials out). Behind a home
router it is dialled only when the router lets the port in, and pzpeer asks the router for it unless `--no-portmap` (`portmap.c`), as
Bitcoin Core does: the `--listen` port over TCP, the same port outside, for two hours, asked again before half of the time the router
gives passes. First by PCP (RFC 6887), one datagram to port 5351 of the router of the default route and its answer, which counts only
from there; a router that only speaks NAT-PMP (RFC 6886) answers PCP with version 0 and is asked in that way. A router that speaks
neither is asked by UPnP IGD: a search on the LAN (SSDP), the description of the router, and `AddPortMapping`; a router that only
takes mappings without end gets one. Nothing the router says there is followed out of the LAN: its description and its control
address must be at the address its answer came from, and that address must not be a public one. pzpeer deletes the mapping when it
stops (one left by a crash lasts its two hours).

**What two homes need to reach each other.** Nothing has to be let in for a home to search and be paid: it dials out. What it needs is
that some nodes of the network take connections, because its records go to custodians, its alerts wait in mailboxes, and a pair that
cannot dial each other meets at a relay: all three are nodes that listen and are reached. The whole network assumes that some nodes
are always reached from outside: without them nobody keeps a point.

| The two homes of a pair | Their channel |
|---|---|
| one of them is reached | the other dials it: a home that is not reached always dials, and of two that are, party 0 |
| neither is reached | both dial the relay of the minute, a third node, and run their session through it, encrypted end to end (7.7); their clocks must agree within less than a minute |
| no node of the network is reached | none: no node has a contact; the points of each home wait there, and go out at its first contact |

A node is reached when TCP port 28140 (or the `--listen` port) comes to it from the internet: it has a public address (a rented
server), or its router forwards the port, at pzpeer's request or set by hand. Where the provider shares one address among customers
(carrier-grade NAT) no forwarding at home helps; such a home runs as one that does not listen, and loses nothing but the custody. The
homes that are reached carry the network: the more of them, the more custodians, mailboxes and relays.

What the program tells:

- at the start, whether it listens and the contacts it found; a home says so while it has no contact, and that its points wait;
- when it has contacts and no connection came in for a quarter of an hour, three lines on the terminal: other nodes cannot connect
  to this one on its port; a home still searches and gets paid, but keeps no records for others; to let them in, forward the port on
  the router to this computer. One line when connections come in again;
- with `--verbose` (and in the file of `--debug`), the line `router:` says which way opened the port on the router, or why none did;
  the lines `rendezvous:` say whether the table of BitTorrent answered, how many of its nodes took the announce and which addresses
  it gave; the lines `bootstrap:` say how many of the addresses tried answered.

`t_bt` and `t_portmap` run against a table and a router made in the tests (nodes that send random bytes, answers to other questions,
nodes that do not exist, peers without end; a router that speaks PCP, one that only speaks NAT-PMP, the UPnP ones);
`tests/peer/e2e_meet.sh` starts three nodes that are given no address and find each other through `tests/peer/bt_table.py`.
`tests/peer/meet_mainnet.sh` is the check on the real table: one node of the network of puzzle 140 for three minutes, which prints
whether the table answered, whether it took the announce, and the addresses under the key of the network; two machines that run it
at the same time find each other's address there (the job `meet` of the workflow `mainnet.yml`, on Linux and macOS: they do). No
real router has been tried.

## 8. Transactions

- Inputs: P2PKH only (the puzzle address and the tiny coins), legacy signature hash, `SIGHASH_ALL`, low `s`. The first transaction
  of a pair takes at most 8 coins of the puzzle, the largest (each is a two-party signing), and leaves those worth less than 3 times
  the fee of their input; the second has two, the prize and F's tiny coin; the one that sends F its tiny coins of earlier sessions has at
  most 16; the sweep of a key up to 675, the most a standard transaction (100 000 virtual bytes) holds.
- Outputs to any standard address of the chain of the network file, none below the dust limit of P2PKH (546 satoshis, the highest of
  the standard forms). The second transaction pays 10% to the author and the rest half each (7.5).
- Amounts: the signature of a legacy input does not cover the value it spends, and a value too low would give the difference to the
  miners. Where a value comes from a source that is not trusted, it is verified from the previous transaction (its hash is its id):
  `btc_prevout` takes the raw bytes of the previous transaction, in either serialization, and gives the value and the script of the
  output only when the hash of those bytes is the txid. With the home's own node (8.1) the node itself is the verification.
- Fees: in satoshis per 1000 virtual bytes, as `estimatesmartfee` gives them (BTC per kvB, read exactly, never through a double), for
  a confirmation within 2 blocks. Our transactions are legacy, so their virtual size is their size; it is counted with every signature
  at its longest (71 bytes of DER with a low `s`, and the hashtype), and the fee is rounded up: the rate paid is never below the one
  agreed.
- Blocks: a spend counts once it is in a block, and the second transaction is built on the first after one confirmation (7.5). It is
  assumed that miners do not rewrite tens of blocks.
- The vectors of `tests/peer/t_btc.c` come from transactions of the main chain, pinned by their txids, and from
  `tests/peer/gen_btc_vectors.py`, an independent implementation in Python of the serialization, the legacy signature hash, RFC 6979 and
  DER (`python3 tests/peer/gen_btc_vectors.py > tests/peer/btc_vectors.h`).
- `tests/peer/fuzz_peer.c` mutates JSON documents, raw transactions and HTTP replies and checks that the readers agree with each other
  (`make peer-fuzz`, under the sanitizers: `make BUILD=build_asan OPT="-O1 -fsanitize=address,undefined" peer-fuzz FUZZ_SECONDS=300`).

**The coins of an address** are the same for a session, for the solo payout of a home and for `pzpeer sweep` (`session_coins`): the
largest a scan of the address lists, and its named coins, the `prize=` lines of the network file (section 5). A named coin the scan
does not list is looked up alone, by its txid: the prize is found also when the scan of a node fails (8.1) or every server hides it
(8.2). A session looks at 64 coins, 48 of them of the scan; two homes that see different coins build the first transaction from
those both see (`S_COINS`, 7.5), and a coin only one of them sees is left to a later session. It is assumed that the creator of the
puzzles, who has every key, does not move the coins: a session that finds the address empty ends, and the search with it (7.5).

**A sweep** of a key found alone, by `pzpeer sweep` or by the solo payout of a home (7.5), takes every coin worth more than the fee
of its own input, all in one transaction, up to the 675 inputs a standard one holds. Its transaction shows the public key, and
whoever is first takes what it left. So it makes no transaction, and says why, when the chain did not answer about the address or
about a named coin; and what it leaves on purpose it says: the coins worth less than their input, and the smallest when the address
holds more than one transaction takes (it asks the chain for one coin more, to know). The fee is twice the estimate of the chain, 50
to 1000 sat/vB (a pair starts at 20: it can pay again at a higher rate, while this transaction goes once, raced by whoever reads the
key in it); `pzpeer sweep --feerate` gives another, 1 to 10 000 sat/vB.

### 8.1 The home's node

`pzpeer run --rpc` is the home's own bitcoind, on the same machine or over a link the user trusts (the JSON-RPC is plain HTTP with basic
authentication). It is trusted as a wallet trusts its node: it validated every block, and what it says of its own set of unspent outputs
is the chain, values included. So the coins of an address are taken with their values from `scantxoutset`, which reads that set, and a
pruned node serves as well as a full one. A node that is not trusted could hide coins, report spent ones, or give a value too low: a
node of someone else is not supported, and 8.2 is the way without a node of one's own. Every reply is still read as hostile input: a
malformed one is refused, never read past its buffers.

- Credentials: `--rpc HOST:PORT --rpc-cookie FILE` takes them from the `.cookie` that bitcoind writes in its data directory when it has
  no `rpcpassword` (its default; `~/.bitcoin/.cookie` on the main chain, `~/.bitcoin/testnet3/.cookie`, `signet/`, `regtest/`), and no
  password goes on the command line, where the list of processes shows it. Only the user of bitcoind reads the file, unless bitcoind
  runs with `-rpccookieperms=group` (Bitcoin Core 28). bitcoind writes a new cookie each time it starts: the client reads the file
  again when the node refuses it. With `--rpc HOST:PORT:USER:PASSWORD` the password is the rest of the text (`[::1]:8332` for IPv6),
  and pzpeer blanks it in its own command line. `pzpeer run` checks the option when it starts and says where the node is; a node that
  is not running yet (no cookie) only delays the sessions.
- A node that is behind: a session starts only on a node of the chain of the network file (`chain` of `getblockchaininfo`, where
  `testnet4` counts as `test`), out of its initial download, with its blocks at most one behind the headers it knows
  (`chain_rpc_ready`). A node on another chain stops `pzpeer run` at its start; one still syncing only delays the sessions.
- The scan reads the whole set of unspent outputs, minutes on the main chain, and the node runs one at a time: a session waits for the
  scan of another (the partner on the same node, a wallet) as long as a scan may take (30 minutes). A scan it gives up on is aborted:
  the node would go on with it, and refuse the next one meanwhile.
- Thousands of tiny coins may be sent to a puzzle address. Of what the scan lists the client keeps the largest it is asked for, 48 for
  a session and 676 for a sweep, one more than it takes (equal values by outpoint, the order of `payout_first`, so that both homes
  keep the same), not the first the node lists: it lists them in the order of their txids, where the prize may come last.
- An address with more than about 45 000 coins makes the reply of the scan larger than the 16 MB of the JSON reader, and the scan fails:
  it would cost an attacker about 0.3 BTC (the coins of 546 satoshis and their fees), much less than a prize. A session then pays the
  named coins, each asked with `gettxout`: unspent, confirmed (mature for a coinbase), of the puzzle's script, with the node's value.
  A sweep makes no transaction: the named coins alone would leave the rest.
- When the node does not answer for a while, the height is the last it gave, never 0: a session counts blocks from a height, and F
  would cancel at once.
- An output spent only in the node's mempool still counts as unspent (`gettxout` without the mempool, which reads the set of the
  chain; when the output is not there, `getmempoolentry` tells a transaction that waits there from a spend in a block): a spend counts
  once it is in a block (7.5, step 6).

### 8.2 Without a node of one's own

`pzpeer run` without `--rpc` reads the chain from Electrum servers (`chain_spv.c`, a second `session_chain` beside `chain_rpc.c`, on
`electrum.c`, the client, and `spv.c`, the headers and the Merkle branches): those of `--electrum HOST:PORT` and the
`electrum=host:port` lines of the network file, 8 at most; a network of the main chain with none of either uses a built-in list of
eight public servers of different operators. The connection is plain TCP, one JSON object a line: as every answer is proven, TLS
would add a dependency and no safety. The connections stay open from one question to the next (a session asks once a block while it
waits for one, and the height every 15 seconds, which the servers are asked every 10 seconds at most for all the sessions); the
servers are asked one after another, each with a minute for its calls of an operation, its headers included, and one that takes no
connection, or announces blocks it cannot show, is left alone for ten minutes.

None is trusted: nothing a server says is believed without a proof, and what a lying server can still do is hide things, which is a
delay and never a wrong payment. A node of one's own stays the stronger choice, as it also checks the rules that the proof of work
alone does not (below).

1. **Headers.** They start from a checkpoint, `checkpoint=HEIGHT:HASH` of the network file (the hash as explorers show it; on the main
   chain its height is a multiple of 2016; another chain may start from its first block). A network of the main chain without one
   starts from block 338688, the first of the difficulty period in which the coins of the puzzles begin (the first in block 339085,
   January 2015): every coin ever sent to a puzzle address is above it and is proven like any other, so it never needs to move. Every
   header after the checkpoint is asked of every server and checked: the hash of the one before, its proof of work below its target,
   on the main chain the target of every 2016 blocks, its time above the median of the 11 before and no more than two hours ahead. Of
   a batch with an invalid header the valid ones before it are kept. A branch replaces the end of the kept chain only with more work;
   it is looked for up to 1000 blocks back, and a server whose chain leaves the kept one further back is taken for one that lies
   (but see 2). The kept chain is the clock of the session: the blocks F waits count on it, and no server can make them come faster
   without the work.
2. **The work of the whole chain.** A header proves the work of its own target, and the targets of 2015 are easy today: from the
   built-in checkpoint a liar could mine a chain of its own in days (about 2^79 hashes), each period at a quarter of the difficulty
   of the one before, and anyone on the path of a plain connection can be the first server to answer a home that has no headers. So
   from that checkpoint, or a lower one, a chain is ready only with 2^95 hashes of work in its headers (`min_work`; the real one
   passed that in 2024). And while the kept chain holds less, a server whose headers do not continue it (its last block is none of
   ours, or nothing it gives fits) is asked for its own chain from the checkpoint, as far as its minute goes, and the one with more
   work is kept, in memory and in the file: a few periods of the real chain outweigh a forged one, so the real chain takes the place
   of a forged one, never the other way.
3. **The file.** The chain is kept in `headers.bin` of the home's folder, 80 bytes a block: about 640 000 headers from the built-in
   checkpoint, 51 MB on disk and in memory. A home fetches them when it starts, before it joins the network, so that no session waits
   for them, in as many operations as bring headers (2016 a request, a minute of each server an operation), and saves what each server
   brought. A home without a file of its own first reads the one that `pzpeer netcheck --chain` or `pzpeer sweep` left in `pzchain/` of
   the folder it is started in, checked as its own is, and fetches only what is missing. A save appends the new headers; it writes the
   file whole after a branch replaced headers it holds, or when the file is not as the last save left it. Every header of the file is
   checked again when it is read, and what is valid of a damaged file is kept. A chain whose last block is more than six hours old is
   not ready (regtest: any), and a session waits; while the headers are still coming it says so.
4. **Coins.** `blockchain.scripthash.listunspent` of the address from each server, and the union of what they list, the largest first.
   For each coin, the transaction that made it (`blockchain.transaction.get`), whose hash must be its txid, and its Merkle branch
   (`blockchain.transaction.get_merkle`) to the header of its height in the kept chain: then it is confirmed, as deep as that header.
   A home with a node and one without see the same coins.
5. **Spent** is proven too. A coin a server lists is dropped only when another shows the transaction that spends it, confirmed with
   its branch. For the wait of F and the confirmations of our own transactions, an output is spent only when such a transaction is
   confirmed: a server that just stops listing the prize proves nothing, nor does one that shows a spend in its mempool (the partner
   could run it, and keep the transaction to itself). Every confirmed transaction of the history of the script from the block of the
   coin on is looked into, oldest first, as far as the server's minute goes, every input of it however many it has, and what each
   spends is kept for the next look: dust sent to the address cannot hide a spend, nor can the shape of the transaction that spends.
   Servers that show no coin at the puzzle address do not make the home take the prize for gone (7.5, step 3).
6. **Named coins** are looked up by the txid the file or the program names: its bytes, hashed to it, give the value and the script,
   and the coin counts unless a server proves it spent. So servers that all hide a named coin from their scans cannot make it look
   gone, nor can a checkpoint of a network file above it; a server that hides its spend only makes the first transaction spend a coin
   that is gone, which the network refuses.
7. **Our transactions** go to every server; the broadcast holds when a server then serves the transaction back.
8. **Fee rate:** the lower median of `blockchain.estimatefee` of the servers that answer: servers that raise it win only as a majority.
   None when no server gives one; then the floor of the caller is the rate (20 sat/vB for a pair, 50 for a sweep), as on a node
   without an estimate.

**A sweep** (section 8) refuses when no server gives the transaction of a named coin, or none answers about the address: try again,
or use `--rpc`. `pzpeer sweep` also refuses when a server lists a coin worth its input that none proves (below the checkpoint, or no
branch from any server), and names the server and the coin: taken, a coin a server made up would make the transaction invalid after
it showed the public key; left, a real one would go to whoever is first. Sessions leave such a coin out and refuse nothing for it,
as one lying server would stop them; so does the solo payout, whose public key is known: what it leaves is the home's alone. A spend
the servers hide makes the transaction invalid, never partial. `pzpeer sweep` keeps the headers in `DIR/headers.bin` (`--dir`,
default `pzchain`, a folder of this user locked as a home's). `pzpeer netcheck N --chain` uses the same folder: it shows the coins of
puzzle N as a home without a node sees them, the named ones one by one and the scan of the address, each proven, the check of a
machine before a home runs on it without a node; `tests/peer/mainnet.sh` runs it on puzzles 140 and 71 with a sweep that sends
nothing, by hand and in the weekly workflow `.github/workflows/mainnet.yml` on Linux, macOS and Windows.

What it does not check: that the transactions of a block are valid. A coin that does not exist, or a spend that never happened, needs
a block with real work that holds it. With the work the whole chain must hold, such a block leaves the real chain in 2024 or later,
where it costs most of what a block costs today; an honest server then brings the real chain back, unless the false blocks are more
than 1000. And it gains little: the homes sign a first transaction the network refuses, or take for paid a payout that is not in
the chain. A `checkpoint=` above the built-in one has no such floor: its false blocks cost what blocks cost at the
checkpoint. On testnet and signet only the proof of work against the header's own target is checked (their rules of minimum
difficulty and of signed blocks are not): good for tests, not for money.

`t_spv` checks the rules on real headers of the main chain; `t_chain_spv` runs the sessions' calls and the sweep of a key against
servers that lie in each of these ways, its cases each with what it checks; `PZ_E2E_LIGHT=1 tests/peer/e2e_net.sh` pays a coincidence
with three homes that have no node; no session has run on public servers yet.

## 9. Status

Everything below works and is tested; `tests/peer/e2e_net.sh` runs the whole of it on one machine with a bitcoind in regtest: a custodian
node and three homes (`pzpeer run`, each with its pzsolve), a puzzle of 58 bits funded with 1 BTC. On Bitcoin Core 28.1 a coincidence
between two homes ends in the payout: 45% each of the prize less two fees and 10% to the author, nothing left on the puzzle address.
With so few homes a home may find the key on its own first (its own walkers meet too): it sends the coins at once, 90% to itself and 10%
to the author, which the script checks, and then starts a new try with a new puzzle. The cases of the session (the payout, and the
cancel when a partner keeps the second transaction) also run on the node in `t_session` with `PZ_REGTEST`.

What the network assumes:

- some nodes are always reached from outside (7.9): they are the custodians, the mailboxes and the relays of all the others;
- the cost of the walk and of a theft, measured on ranges of 40 bits and in a simulator, hold at 140 bits (section 6);
- the disk and the traffic of a node stay small on a network of thousands of nodes: neither has been measured there;
- the creator of the puzzles does not move the coins while the search runs, and miners do not rewrite tens of blocks: a payout
  counts after a few blocks (7.5).

| Part | State |
|---|---|
| pzsolve in network mode (section 6) | done; `tests/e2e.sh`, `kstat net` (net-06 measured on the curve) |
| pzcore: ChaCha20-Poly1305, the generator of the home seed (section 4.1) | done (`t_aead`: RFC 8439 vectors; `t_seed`) |
| `noise.c`, `keys.c`, `record.c`, `dpfeed.c` | done (`t_noise`: byte for byte against the noiseprotocol package of Python; `t_record`; `pzpeer dpcheck` on real dp.bin files) |
| `net.c`, `store.c`, `dht.c` and its parts | done (`t_net`, `t_store`, `t_dht`: 34 nodes in one process), with the limits of 7.3 and 7.4 and the relay of 7.7; what a public network still needs is in 7.8 |
| `json.c`, `btc.c`, `btc_rpc.c`, `chain_rpc.c` | done (`t_json`, `t_btc`, `t_btc_rpc`, `t_chain_rpc`, `fuzz_peer`; `t_session` with `PZ_REGTEST` on Bitcoin Core 28.1; the coins also on a pruned node) |
| `bt.c`, `portmap.c` | done (`t_bt`, `t_portmap`, `tests/peer/e2e_meet.sh`); `tests/peer/meet_mainnet.sh` is the check on the real table of BitTorrent (7.9); no real router has been tried |
| `sweep.c` | done (`tests/peer/e2e_sweep.sh`: the node would take the transaction, and pzpeer did not send it); `--private` tried against a stand-in of the pool, not the real one |
| `block.c`, `claims.c`, `dht_claim.c`, `linear.c` | done (`t_block`, `t_netfile`, `t_dht`; `tests/peer/e2e_linear.sh`: a node and two homes, two blocks of 2^34 keys, the key found and the claims held); the spot checks to come |
| `spv.c`, `electrum.c`, `chain_spv.c` | done (`t_spv`, `t_chain_spv`, `PZ_E2E_LIGHT=1 tests/peer/e2e_net.sh`; `tests/peer/mainnet.sh` reads the coins of two puzzles from the public servers); no session has run on public servers |
| pzsign, `signer.c`, `pieces.c`, `payout.c`, `session.c` | done (`make signer-test`; `t_pieces`, `t_payout`, `t_session`: the payout and the cancel, in memory and on regtest) |
| `netfile.c`, `pzpeer netcheck` | done (`t_netfile`) |
| `sys.c`, `sys_posix.c`, `sys_win.c` | done on Linux (`t_sys`). Windows: `make windows winsigner` builds `pzpeer.exe` and `pzsign.exe` with MinGW-w64, and under Wine the unit tests pass (`make wintest`; all but `t_btc_rpc`, `t_chain_rpc` and `t_session`, whose stand-ins are POSIX programs), three nodes find each other (`PZPEER="wine build/win/pzpeer.exe" tests/peer/e2e_meet.sh`) and `t_pieces` signs with `pzsign.exe`; on the Windows machine of the CI the same unit tests pass, `t_sys` with the Ctrl-Break by which pzpeer stops pzsolve (Wine does not deliver it) and `t_pieces` signing with `pzsign.exe`. macOS: the CI builds pzpeer and pzsign and passes their tests, the signing included, on both architectures (x86_64 under Rosetta). A whole network (pzsolve, the session, a payout) has not been run on a real Windows or on a Mac |
| `home.c`, `pzpeer run` | done (`tests/peer/e2e_net.sh`) |
| to come | the restart of the walkers of a merge (a merge is only logged); a session that survives a restart of pzpeer; the spot checks of the walks; a whole network on a real Windows and on a Mac; the public test |

## 10. A test network on one machine

```sh
make && make peer && make signer            # pzsolve, pzpeer, pzsign (OpenSSL is fetched and built the first time)
make peer-test                              # the unit tests, the signing ones with the real pzsign
bitcoind -regtest -daemon -rpcuser=pz -rpcpassword=pz -fallbackfee=0.0002
PZ_REGTEST=127.0.0.1:18443:pz:pz PZSIGN=build/pzsign build/peer/t_session    # the session on the node
PZ_REGTEST=127.0.0.1:18443:pz:pz tests/peer/e2e_net.sh   # the whole network: a custodian node, three homes, a payout, the key
tests/peer/try_solved.sh                    # two homes on a solved puzzle of the main chain: a session, nothing to pay, the key
```

**A test on a solved puzzle**, with nothing to win and nothing to lose: on each of two computers,

```sh
pzpeer run --puzzle 48 --allow-solved            # the chain from public servers; or --rpc ..., a bitcoind of one's own
```

The homes find each other as on any network of the main chain and search the key from the public key. When a walk of one meets a walk
of the other they prove their pieces to each other, look up the coins of the address, find none worth a payout and say so: nothing is
signed, nothing is sent, and pzsolve stops. Then `pzpeer piece --puzzle 48` on each prints its piece, and `pzpeer key` with the two
lines gives the key, the one `pzsolve puzzle 48` shows. A home whose pzsolve finds the key before the two walks meet says so, finds
nothing at the address, sends nothing and shows the key: a home has tame and wild walkers, which meet each other too, so with two
homes alike that is the end about one time in two. To see the session every time, give one home only tame walkers and the other only
wild ones, `PZ_TEST_HERD=tame` and `PZ_TEST_HERD=wild` in the environment of pzpeer (pzsolve reads it; for tests): neither finds the
key alone.

The size to take. The two homes make about `2^((N + 1) / 2)` jumps between them, twice the square root of the range (`pzsolve bench`
tells the jumps a second of a machine): seconds on puzzle 48, some hours on puzzle 90 with two graphics cards. The network of a solved
puzzle N has `max(8, (N - 1) / 2 - 22)` zero bits: a few million points a home in the whole search, whatever N, so a search of an hour
publishes a thousand or two a second. On a puzzle the machines search in a few minutes a home finds its points faster than it
publishes them (it says so): the other sees its walks late, and the session comes later than the walks met. Up to about 58 bits that
is still within a minute ([PZPEER.md](PZPEER.md) 3.2 has a table of sizes and times).
`tests/peer/try_solved.sh [N]` is that test on one machine, two homes in two folders on puzzle 48: it checks the key of the two
pieces against the table, and the end of a home that found the key alone. `PZ_RPC=H:P:USER:PASSWORD` runs it on a node. It is part of
`tests/peer/mainnet.sh`, which the workflow `mainnet.yml` runs on Linux, macOS and Windows against the public servers.

The first start shows the terms of the payout and asks to accept them, then asks the payout address (any standard address); both are
kept in the folder (`HOME/terms`, `HOME/payout`), so the next start needs neither. A service, which has no terminal, takes `--payout
ADDRESS --accept-terms` once. The home has pzsolve hunting, its points published, the records of others kept and its coincidences paid.
What it adds on its own: the folder `pznet-NAME` (`--dir`), pzsolve and pzsign beside pzpeer, port 28140 opened on the router, the
other nodes found in the table of BitTorrent and the chain read from Electrum servers (on the main chain a built-in list and
checkpoint; on a test chain `--electrum`, `--bt-router` or `--peer`, and `--rpc` for a node of one's own). `--debug FILE` writes every
message, step and answer of the chain with its time, and no secret: the file to read when something went wrong. Options after `--` go
to pzsolve (`-- -t 2 --no-gpu`).

**A home that starts with the computer** is a task of the system: start it once by hand (the terms and the payout address), then add,
with the full paths and `--dir`:
- Linux and macOS: `crontab -e`, a line `@reboot /PATH/pzpeer run --network /PATH/net.txt --dir /PATH/home >> /PATH/home.log 2>&1`;
- Windows: `schtasks /create /tn pzpeer /sc onlogon /tr "C:\PATH\pzpeer.exe run --network C:\PATH\net.txt --dir C:\PATH\home"`.

With a bitcoind of its own and no `rpcpassword`, `--rpc 127.0.0.1:8332 --rpc-cookie ~/.bitcoin/.cookie` takes its credentials from its
cookie file instead (section 8.1).

The home seed is made on the first run in `HOME/home.seed` (keep a copy: it is the key of every point of the home); pzpeer refuses a
seed file that others may read, or a link, and a home folder that others can open (on Windows it gives the folder the rights of this
user and of the system alone, also when the folder was made from an elevated shell). A folder is for one pzpeer at a time (`HOME/lock`,
held while it runs: a second one on it stops at once; two would write over each other's records, journals and sessions).
`HOME/start.key` is the start key pzpeer gives to pzsolve, written at every start through a new file of mode 0600; `HOME/terms` and
`HOME/payout` keep the terms accepted and the payout address; `HOME/failed-signings` counts the failed signings (section 7.5); the
campaign is in `HOME/campaigns/net-NAME`, its output in `HOME/pzsolve.out`, and what pzsign says in `HOME/pzsign.out`. `HOME/pairs`
keeps the pairs whose partner proved its piece of the key, with their payout (section 7.5): `pzpeer piece` publishes from it, and after
a payout the session of the pair at each start pays out what came to the address since. `HOME/dpbits.txt` keeps the zero bits of the
points of pzsolve (section 6), and without `--rpc` `HOME/headers.bin` the block headers (section 8.2); the node of the home keeps its
contacts and the records it holds for others in `HOME/node/`.

### A node that stays on

What a Bitcoin node does is the model.
- **Where.** A machine with no personal data on it (a small rented server, a small computer of its own) rather than one that holds
  them, such as a NAS: the port is open to everyone, and a fault of pzpeer would give whoever used it what pzpeer can reach.
- **How.** `pzpeer node` (`--puzzle N` for another puzzle than the first open one): no pzsolve, a custodian and a relay only; its
  identity is `DIR/node.seed`, made at the first start (as a Bitcoin node keeps its keys in its data folder, never on the command
  line). As its own user that sees only its folder: [`tools/pzpeer-node.service`](https://github.com/boulayo/bitcoin-puzzle-solver/blob/main/tools/pzpeer-node.service) is the systemd unit,
  with the protections of the unit of Bitcoin Core (`systemd-analyze security` rates it 1.3, where 10 is a service with none).
- **The port.** Only TCP 28140: a rented server has it open already; at home it is opened by hand on the router toward that machine, so
  the request to the router is off (`--no-portmap`). The node shows the others its address and port, as every node of the table does,
  and nothing else.
- **Disk and memory.** `--store-gb N` (5 by default): once the store is full its index takes 30 to 60 % of N GB in RAM, depending on N
  (2 GB at the default, two fifths; section 7.3).
- **A VPN such as Tailscale** is for reaching the machine, not for the network: the other nodes reach a custodian only at a public
  address. Bitcoin Core also takes connections through a Tor onion service, with no open port and no address shown; in a table such as
  this one every node must reach every custodian, so a custodian behind Tor would serve only the nodes that have Tor too: not now.

## 11. The shared linear search

A puzzle whose public key is not known is searched key by key, and the key is seen whole by whoever tries it: no prize can be split.
What a network can do is keep two people from trying the same keys: a register of the blocks already tried. Tried once, the range
ends for sure, and in half the keys on average; nothing more than that is gained.

A register is worth what its entries are worth, so every entry carries a proof of work.

**Near misses (pzsolve).** Every CPU engine and GPU kernel compares bytes 8 to 11 of the hash160 of a key with the target's
before the rest. A key that passes is a *near miss*: one key in 2^32. The engines report them (`scan_job.on_near`, the hits of the
kernel), the host checks each on the CPU (`run_scan_candidate`, which also takes the key of the campaign from among them), and
`hunt --near` writes them to `near.txt` of the campaign. Nothing else in pzsolve knows of a network.

**The network.** A network file with `address=` (the P2PKH address of the puzzle, of its chain) and `blockbits=` in place of `pubkey=`,
`jumpseed=`, `schema=` and `dpbits=` is a linear search; the network of every puzzle of the table without a known public key is in the
program, with blocks of 2^44 keys (`pzpeer run --puzzle 71`, `pzpeer netcheck 71`). The range is cut into blocks of 2^blockbits keys
from its start, the last one maybe shorter (`block_range`, `block_count`): puzzle 71 has 2^26 of them.

**The claim of a block (`block.c`, `t_block`).** A *proof key* of a block is a near miss (blocks of 34 to 37 bits: bytes 8 to 11 of the
target's) or a near miss with byte 12 of the target's too (42 to 45 bits): 16 in a block of 2^36 or 2^44 on average, 4 in one of 2^34
(for tests). A claim is

| Field | Bytes | |
|---|---|---|
| index | 8 | the block, big-endian |
| owner | 32 | x-only identity of who scanned it |
| n | 1 | proof keys, 64 at most |
| offsets | 6 each | of the proof keys in the block, increasing |
| signature | 64 | BIP340, by the owner, over `SHA256("pznet1/block" \|\| F \|\| the fields before it)` |

and is valid with a good signature, increasing offsets inside the block, every key a proof key, and at least half the average number
of them (`block_min_proofs`: 8 at 36 and 44 bits), so that a false claim costs half a block of work on average. An honest scan has
fewer in about one block in a hundred at 36 and 44 bits (one in ten at 34 and 42, one in a thousand at 37 and 45): its claim is kept
by its home, which does not scan that block again, but not taken by the custodians, and other homes may scan it again. Those blocks
cost little of the time to the key, which they do not hide (whoever scans one finds the key in it). Checking a claim costs some tens of
hashes. A claim shows that at least half of the block was tried, on average; it cannot show that no key was skipped.

**The register (`claims.c`, `dht_claim.c`).** A claim goes to the 5 nodes closest to `SHA256("pznet1/blockkey" || F || index)`, with
`CLAIM(claim)` (type 32, answered `CLAIMED(status)`: 0 stored, 1 already held from this owner, 2 nothing new, 3 refused (not a
custodian of that key, 4 owners of the block already, the store full), 4 not valid or not written), from its owner only (the
owner in the claim is the identity of the connection), checked before it is kept (a claim is the one request of its connection: the
rate of the connections of an address block bounds them). The first three leave the claim held. A custodian keeps at most 4 owners of
a block, and another owner only with a proof key
that the claims it holds of the block lack: the proof keys of a block are the same for whoever scans it, so a claim copied under a new
identity, which costs nothing, brings none ("nothing new"), while the scan of a block that a false claim covered brings the keys the
false claim left out. 2^21 claims in all, in `claims.bin` (slots of 491 bytes, about 1 GB); a slot that cannot be read (a write cut by
a crash) ends the file there at the next start. In memory a table of the block of each slot, by the index of the block, at most half
full: 16 bytes a slot, 64 MB at 2^21 claims, and a few steps to find the claims of a block or add one. At start the table is made
again from the file: 1.5 s for 2^21 claims read from the cache of the system. `CLAIM_GET(index)` (34) is answered
`CLAIMS(n, n × (length 2, claim))` (35), and whoever asks checks each claim itself.

**The home (`linear.c`).** `pzpeer run` on a linear network: no payout, no terms, no chain. The home picks a block at random that it
did not scan itself, asks its custodians whether anyone claimed it, and tries another one while it is claimed. After 64 claimed ones,
the second pass: of those 64, the one whose claims show the fewest proof keys is scanned again, so that a false claim, which shows few,
delays the key and does not hide it. With many homes two seldom pick the same block. Then `pzsolve hunt -r BLOCK -a ADDRESS --near
--stop-with-input` scans it (the campaign `campaigns/b<index>`, which a restart resumes: the block under way is in `block`); at its end
the home makes the claim from `near.txt`, keeps it in `own_claims.bin` (a file of claims as above: the blocks this home scanned),
publishes it when it has enough proof keys, and deletes the campaign. Its claims go to their custodians again from two minutes after a
start, one a turn of the loop, and then every day. A key found stays in `FOUND.txt` of its campaign, and the home stops. Options of
pzsolve after `--` are refused when pzpeer sets them itself, `--part` among them (half a block would be claimed).

**The time.** Every 10 minutes the home says the blocks it scanned and its contacts, the block under way, and the claims the network
holds, estimated as those this node keeps × nodes / 5 (a home that does not listen keeps none, and shows no estimate). A block has one
claim, seldom more.

**Not done.** Spot checks, where a node scans a random slice of a claimed block and asks the owner for its near misses of that slice (a
near miss the owner cannot show would be a proof of fraud that everyone can check): they need a protocol of their own. Without them a
false claim costs the network the time to its second pass, which takes the blocks with the fewest proof keys first.

**When the key is found** nothing is sent. pzsolve and the home warn not to spend it through the public mempool: the transaction shows
the public key, and with a key that short anyone finds the private key in seconds and sends the coins elsewhere first. `pzpeer sweep`
makes and signs the transaction (`sweep.c`) and prints it; with `--private` it gives it to MARA's Slipstream, a pool that mines
transactions without showing them (free and open to all since August 2026), and to nothing else: a `POST` of `{"tx_hex": ...}` to
`https://slipstream.mara.com/api/transactions` through the `curl` of the system (Linux, macOS, and Windows since 10 have it), so that
pzpeer needs no TLS of its own. That interface is not documented by MARA: it is the one its page and the programs of others use, and
`--pool URL` gives another address. The coins are those of the key's address, all of them or none (8.2): with `--rpc`, what the node
lists; without a node, what the servers list and prove, and the coins of the creator the program names for an open puzzle
(`data/prizes.csv`); when the chain does not answer about every coin, or a server lists one that none proves, it makes no transaction
and says so.
