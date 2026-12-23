# pzpeer: try it, then use it

pzpeer joins the pzsolve of many computers in one search for the key of a Bitcoin puzzle. Each computer is a **home**:
`pzpeer`, which runs `pzsolve` for the search and `pzsign` for the payout. There is no server: the homes find each other
and keep each other's points. When a walk of one home meets a walk of another (a **coincidence**: a collision between
the points of two homes), each of the two holds one piece of the key and neither holds the key: they sign the payout
together, 45 % of the prize to each and 10 % to the author of pzpeer. A home whose pzsolve finds the key alone sends
90 % to itself and 10 % to the author. The design, the protocol and what a home is protected against are in
[NETWORK.md](NETWORK.md); this guide says what to type and what to expect.

> The open puzzles are enormous, also for a network: a home that others can reach shows every 10 minutes the time within
> which the network has a 50 % chance of the key. And no two homes on two different connections have yet paid a prize
> on the main chain: start with the tests of section 3, and see
> [what is not tested for real](https://github.com/boulayo/bitcoin-puzzle-solver/blob/main/docs/TODO.md).

The commands are written as Linux and macOS take them, from the folder of the programs: `./pzpeer ...`. On Windows type
`pzpeer ...` in cmd and `.\pzpeer ...` in PowerShell. Ctrl-C stops a home, which first gives a payout in progress up
to ten minutes to end; started again, it resumes its search.

## 1. What you need

- **The three programs in one folder**, as the archive has them: pzpeer starts the `pzsolve` and the `pzsign` beside it.
- **A payout address**: any standard address of a wallet of yours (`1...`, `3...`, `bc1q...`, `bc1p...`).
- **Disk and memory.** Up to 5 GB of disk for the points the home keeps for others (`--store-gb N` for another size);
  their index takes 30 to 60 % of that in memory once the store is full, 2 GB at the default. The points the home finds
  itself take 11 to 23 bytes each in memory. Without your own bitcoind, 51 MB more for the block headers (3.3).
- **TCP port 28140, to be reachable.** A home always dials out, which is enough to search and to be paid. It is
  *reachable* when other nodes can also connect to it, on TCP port 28140; only a reachable home keeps points for others,
  and the network lives on those that do ([NETWORK.md 7.9](NETWORK.md#79-finding-and-reaching-the-others)). Behind a
  router:
  - pzpeer asks the router to forward the port, by itself (`--no-portmap`: do not ask);
  - if the router does not do it, forward the port by hand: in the settings of the router ("port forwarding"), TCP port
    28140 from outside to the same port of this computer;
  - where the provider shares one public address among its customers, nothing done at home helps: the home only dials
    out.

  A home with contacts, to which nobody connected for a quarter of an hour, says
  `other nodes cannot connect to this one on TCP port 28140` (section 6). With `--verbose` a line `router:` says what
  the router answered.
- **The first start** shows the terms of the payout, the shares above, and asks to type `yes` to accept them, then asks
  the payout address. Both answers are kept in the folder of the home (`pznet-p140` for puzzle 140; `--dir DIR` for
  another) and are not asked again. The home also makes its `home.seed` there. **Keep a copy of `home.seed` off the
  computer**: it is the identity of the home and the secret behind every point it publishes. A coincidence can come
  months after a point was published, and only the home that still has its seed and its folder can sign that payout
  (section 7).

## 2. Check before you start

```sh
./pzpeer netcheck 140            # the network of puzzle 140
./pzpeer netcheck 140 --coins    # and its coins, read without a bitcoind
```

The first prints the network as the program has it. Two computers are on the same network when they print the same
fingerprint:

```
network      p140: puzzle 140, chain main
range        80000000000000000000000000000000000 to
             fffffffffffffffffffffffffffffffffff
search       kangaroo, schema net-06, 25 zero bits
fingerprint  76386661e0f548f6fd589c4aee6ee2ee6f6626cceb2381e273e4e67bf669e377
prize coins (txid:output:satoshis)
08389f34c98c606322740c0be6a7125d9860bb8d5cb182c02f98461e5fa6cd15:139:14000000
12f34b58b04dfb0233ce889f674781c0e0c7ba95482cca469125af41a78d13b3:64:1260000000
5d45587cfd1d5b0fb826805541da7d94c61fe432259e68ee26f4a04544384164:88:126000000
```

The *zero bits* say how rare the points are that a home publishes: with 25, at most one point of a walk in 2^25 (pzsolve
calls the number `--dp-bits`).

The second is the check of a computer that will run a home without a bitcoind. It reads the chain as such a home does,
from public Electrum servers, and accepts nothing they say without its proof. The first time it fetches the block
headers since 2015 into `pzchain/headers.bin`, some 640 000 of them, 51 MB: half a minute on a fast link, minutes on a
slow one. Later runs fetch only the new blocks. Then it prints `chain: block N, 8 servers`, each of the three coins
above with `unspent, N confirmations, proven`, and what a scan of the address finds. It sends nothing. `chain: no
Electrum server answers` means that this computer does not reach the servers: they listen on TCP port 50001, which a
firewall or the network may block. Your own bitcoind is the other way (3.3).

## 3. Try it

Three tests, the smallest first. A test on a solved puzzle risks nothing: the address of a solved puzzle is empty, so
nothing is signed and nothing is sent.

### 3.1 One machine, a minute

From a checkout of the source, with a C and a C++ compiler:

```sh
make all peer signer          # the first time it builds OpenSSL: minutes
tests/peer/try_solved.sh      # puzzle 48; for another: try_solved.sh 58
```

On Windows the script is for Git Bash, with the programs of the archive:
`PZ_BIN=/c/THEIR/FOLDER tests/peer/try_solved.sh`. It starts two homes in two folders of this machine, each given the
address of the other, one with tame walkers only and one with wild ones (3.2). They meet, prove their pieces of the key
to each other and find nothing to pay; then the script has each home print its piece, joins the two and checks the key
against the puzzle database. It prints the terminal of each home, as in 3.2, and ends with `TRY SOLVED PASSED`. The
two homes take some seconds on puzzle 48 and about a minute on puzzle 58, with one CPU thread each. The chain is read
from the public servers, as in section 2 (a home started in the same folder takes the block headers that check left in
`pzchain/`, and fetches only the new ones); with `PZ_RPC=HOST:PORT:USER:PASSWORD` in front, from your own bitcoind.

### 3.2 Two computers, a solved puzzle

The test to make before real use: two computers behind two different routers find each other with no address given,
search, meet, and end with the two pieces of a key that is public anyway. On one computer with `tame`, on the other with
`wild`:

```sh
PZ_TEST_HERD=tame ./pzpeer run --puzzle 70 --allow-solved
```

On Windows the variable is set first, on a line of its own: `set PZ_TEST_HERD=tame` in cmd, `$env:PZ_TEST_HERD="tame"`
in PowerShell.

**Why the variable.** A home has walkers of two kinds, tame and wild, and a key comes when a tame walk meets a wild one.
`PZ_TEST_HERD`, which pzsolve reads and which is for tests, gives one home only tame walkers and the other only wild
ones: neither finds the key alone, so the two must meet. Without it about one time in two a home finds the key alone
first. That is a valid end too: the home says `pzsolve found the key on its own`, then
`the puzzle address holds no coin worth a payout: nothing is sent`, and shows the key; stop the other one, which keeps
searching. pzsolve keeps the kind its campaign was made with: to run the test again, or with the other kind, first
delete the folder `pznet-p70` on both computers.

**How the two find each other.** No address is needed. A reachable home announces its address under the key of its
network in the BitTorrent DHT (only addresses pass there, and each is checked), and every home looks there, every two
minutes while it has no contact: two homes started within minutes of each other find each other within minutes. On the
real DHT two test nodes got each other's address this way; two homes behind two different routers that then connect and
work together is the test of this section.

- **At least one of the two must be reachable** (section 1): the other dials it.
- Two homes that both only dial out cannot work together by themselves: neither gets a contact, their points wait
  (`network: no contacts, looking for other nodes; this home has N points`, every 10 minutes) and nothing is published. They need a third node of the same network that is reachable, such as
  `./pzpeer node --puzzle 70 --allow-solved` on a rented server: it keeps their points, tells each of the coincidence
  and relays their session, for which the clocks of the two computers must agree within a minute.
- With `--contact HOST:PORT` a home gets the public address of the reachable one directly, when the BitTorrent DHT, which
  needs outgoing UDP, is out of reach. A host name, there or in an `entry=` line of the network file, is looked up through the
  system's DNS, which nothing authenticates: whoever answers it first chooses the node this home talks to first, and a node of its
  own could keep this home among its nodes alone (the records and the identities are proven whatever the node, so it gains the
  points this home publishes, not the key). An IP address, or several contacts, leaves it less.

**Which puzzle.** The two homes make about 2^((N + 1) / 2) steps between them on puzzle N (twice the square root of its
range; a step is one jump of a walker); `pzsolve bench` shows the kangaroo steps per second of a machine. The solved
puzzles are 1 to 70 and every fifth from 75 to 135.

| N | Zero bits | Steps | At 50 M steps/s in all (two CPUs) | At 2 G steps/s in all (two GPUs) |
|---|---|---|---|---|
| 48 | 8 | 24 M | a second | a second |
| 60 | 8 | 1.5 G | 30 seconds | a second |
| 70 | 12 | 49 G | 16 minutes | 24 seconds |
| 80 | 17 | 1.6 T | 9 hours | 13 minutes |
| 90 | 22 | 50 T | 12 days | 7 hours |

It is a search by chance: a third of that time and twice that time are both common. Take a puzzle that your two machines
search for half an hour or more. The network of a solved puzzle N has `max(8, (N - 1) / 2 - 22)` zero bits, which leaves
a home a few million points at most in the whole search. On a search of minutes a home finds its points faster than it
publishes them (it says so), the other home sees its walks late, and the session comes later than the walks met.

**What the terminal shows**, after the lines of the terms, the payout address, the chain and the home seed (puzzle 48,
where the walks meet in seconds):

```
[14:18:14] home 93d583e1 on network p48: 0 contacts, listening
[14:18:14] puzzle 48 is solved: a test, with nothing to win
[14:18:14] pzsolve started; its output is in pznet-p48/pzsolve.out
[14:18:15] network: 1 contact; 0 points of this home, 0 points kept for others;
           the time estimate follows in 10 minutes
[14:18:19] pair 44af4d9a: a coincidence with home 889d9958: the payout starts
[14:18:19] pair 44af4d9a: the partner proved it holds the other piece of the
           key
[14:18:20] pair 44af4d9a: the puzzle address holds no coin worth a payout:
           nothing is paid
[14:18:20] pair 44af4d9a: to publish this home's piece of the key, if you want
           to: pzpeer piece --puzzle 48 --dir pznet-p48
[14:18:20] more coincidences arrive, but the prize is paid or gone: they start
           no payout
[14:18:22] the puzzle address holds no coin worth a payout: pzsolve stops
```

`home 93d583e1` is the name of this home, `pair 44af4d9a` the name of the coincidence, the same on both computers.
`nothing is paid` is the end of the test: the home stays on, keeping points; stop it with Ctrl-C. Then each of the two
can publish its piece (section 5). Any other line: section 6.

### 3.3 The chain: your own bitcoind, or none

A home reads the Bitcoin chain for the coins at the puzzle address and for the blocks of its transactions.

- **Without a bitcoind** (the default) it asks several public Electrum servers, a built-in list of eight
  (`--electrum HOST:PORT` for others), and trusts none of them: a header counts by its proof of work, a coin by its
  Merkle proof, a spend once it is in a block. A server that lies can hide things, which delays a payout and never
  misdirects one. The home fetches the block headers at its first start, into its own folder (the minutes of section 2),
  and then says `chain (Electrum servers): block N, 8 servers`. What this checks and what it does not:
  [NETWORK.md 8.2](NETWORK.md#82-without-a-bitcoind-the-light-chain).
- **With your own bitcoind**, pruned or not, on the same machine or over a link you trust: the stronger choice, as
  bitcoind checks every rule of the chain ([NETWORK.md 8.1](NETWORK.md#81-with-a-bitcoind---rpc)). Give the `.cookie`
  file of its data directory, or its `rpcuser` and `rpcpassword`; the home says `bitcoind is at block N`. The
  same options go with `--puzzle 70 --allow-solved` (3.2).

  ```sh
  ./pzpeer run --rpc 127.0.0.1:8332 --rpc-cookie ~/.bitcoin/.cookie
  ./pzpeer run --rpc 127.0.0.1:8332:USER:PASSWORD
  ```

## 4. Real use

```sh
./pzpeer run                  # the first open puzzle with a public key: 140
./pzpeer run --puzzle 145     # another one
```

The start is that of 3.2. Then, every 10 minutes, one line of the network; on a reachable home it gives the nodes, the
points in all, the steps per second with the share of this home, and the time to the key (here two test homes on one
machine, on a puzzle of 75 bits):

```
[14:46:59] network: about 2 nodes, 1.43 M points in all, 39.3 M steps/s (this
           home 50%: 45% of the prize on average); 50% chance of the key within
           48 minutes, 90% within 1.7 hours
```

Options worth knowing (`./pzpeer --help` has them all):

| Option | |
|---|---|
| `--dir DIR` | the folder of the home (default `pznet-p140`, by the puzzle); one pzpeer per folder |
| `--store-gb N` | disk for the points of others, in GB (default 5) |
| `--listen PORT` | another TCP port than 28140; `--listen 0`: only dial out |
| `--no-portmap` | do not ask the router for the port (it is forwarded by hand, or the computer has a public address) |
| `-- OPTIONS` | what follows `--` goes to pzsolve: `-- -t 4 --no-gpu` (four threads, no GPU), `-- --limit 50` |
| `--debug FILE` | every message, step and answer of the chain, with its time and no secret: the file to read, or to send, when something goes wrong |

**As a service.** A service has no terminal for the two questions of the first start: give
`--payout ADDRESS --accept-terms`, or start the home once by hand. For a home that starts with the computer, add after
that, with the full paths and `--dir`:

- Linux and macOS: `crontab -e`, a line `@reboot /PATH/pzpeer run --dir /PATH/home >> /PATH/home.log 2>&1`;
- Windows: `schtasks /create /tn pzpeer /sc onlogon /tr "C:\PATH\pzpeer.exe run --dir C:\PATH\home"`.

A node without pzsolve, for a small machine that is always on, is `./pzpeer node`:
[a node that stays on](#a-node-that-stays-on), at the end of this section.

**A payout.** Nothing is to be done but to leave the home running. This is a prize of 1 BTC on a test chain with one
block per second; on Bitcoin each transaction waits for its block:

```
[14:20:57] pair 529c0755: a coincidence with home 18dc0e74: the payout starts
[14:20:57] pair 529c0755: the partner proved it holds the other piece of the
           key
[14:21:01] pair 529c0755: first transaction sent, the prize back to the puzzle
           address:
           b00a06d921f566156269c32058f9142aff7a4420a47e8bd1106726441c2b5747
[14:21:03] pair 529c0755: first transaction confirmed
[14:21:03] pair 529c0755: second transaction sent: 0.44994321 BTC to each home,
           0.09998738 BTC (10%) to the author of pzpeer:
           0ddf11847be21ac4345892d3694287c452011447dbbe707000c2d988c6a04635
[14:21:04] pair 529c0755: paid: 0.44994321 BTC to the payout address of this
           home
[14:21:04] the prize is paid: pzsolve stops
```

The first transaction sends the prize back to the puzzle address with a tiny coin for one of the two homes; the second
pays. If the partner holds the second back, the home of the tiny coin cancels it after 3 blocks (`cancelled:`) and the
prize stays at the puzzle address. A session that does not pay (`not paid: REASON`) starts again 10 minutes later. After
`paid` the home stays on, keeping points, and its pair pays out what comes to the address later
([NETWORK.md 7.5](NETWORK.md#75-the-session-of-a-coincidence)).

**A key found alone.** When the pzsolve of the home finds the key by itself, the home sends the coins at once, 90 % to
its payout address and 10 % to the author: `pzsolve found the key on its own`, then `puzzle coins sent`,
with the amounts and the id of the transaction, then `THE KEY OF THE PUZZLE`, which is also in `FOUND.txt` of the
campaign. While the chain does not accept the transaction it says
`puzzle coins not sent: REASON. Next try in a minute`, for an hour, then shows the key: move the coins
with it.

**A puzzle without a public key** (`./pzpeer run --puzzle 71`) is searched key by key, and whoever tries the key sees it
whole: nothing can be split, so there are no terms and no payout address. The network only keeps two homes from
scanning the same keys: a home takes a block of 2^45 keys that nobody claimed (8 days of a computer at 50 M keys/s, an
hour at 10 G keys/s), has pzsolve scan it and meanwhile picks the next one; when the block ends, pzsolve goes on with
the next at once and the home publishes the claim of the block it ended. A pzsolve that fails starts again 10 minutes
later, 3 times at most. The home reads the chain as in 3.3 (the first start fetches the block headers: minutes), for
the coins of the prize only: once they are spent someone has the key, and the home stops its search and stays on as a
node. A key found is the finder's: the home stops and says where it is
([NETWORK.md 11](NETWORK.md#11-the-shared-linear-search)).

**`pzpeer sweep`** moves the coins of a key found by such a search. Do not use a wallet: in the public mempool the
transaction shows the public key, and from it a key this short is found in seconds. `./pzpeer sweep --to ADDRESS` asks
for the key (64 hex digits, zeros in front), signs one transaction with every coin of its address, prints it and sends
nothing; with `--private` it gives it to the Slipstream pool of MARA, which mines it without showing it
(`./pzpeer sweep --help`).

### A node that stays on

`./pzpeer node` runs no pzsolve: it keeps points for others and relays sessions. What a Bitcoin node does is the model.

- **Where.** A machine with no personal data on it (a small rented server, a small computer kept for it) rather than one
  that holds them, such as a NAS: the port is open to everyone, and a fault of pzpeer would give whoever used it what
  pzpeer can reach.
- **How.** `./pzpeer node` (`--puzzle N` for another puzzle than the first open one). Its identity is `DIR/node.seed`,
  made at the first start (as a Bitcoin node keeps its keys in its data folder, never on the command line). Run it as a
  separate user that sees only its folder:
  [`tools/pzpeer-node.service`](https://github.com/boulayo/bitcoin-puzzle-solver/blob/main/tools/pzpeer-node.service) is
  the systemd unit, with the protections of the unit of Bitcoin Core (`systemd-analyze security` rates it 1.3, where 10
  is a service with none).
- **The port.** Only TCP 28140. A rented server has it open already; at home, forward it by hand on the router to that
  machine, and turn the request to the router off (`--no-portmap`). The node shows the others its address and port, as
  every node of the network does, and nothing else.
- **Disk and memory.** As for a home (section 1): `--store-gb N`, 5 by default
  ([NETWORK.md 7.3](NETWORK.md#73-custody-and-coincidences) has the sizes of the index).
- **A VPN such as Tailscale** is for reaching the machine, not for the network: the other nodes reach a custodian only
  at a public address. Bitcoin Core also accepts connections through a Tor onion service, with no open port and no
  address shown; here every node must reach every custodian, so a custodian behind Tor would serve only the nodes that
  have Tor too: not supported.

## 5. Publishing the pieces of the key

After a payout, or at the end of a test on a solved puzzle, each of the two homes still holds its piece of the key. Each
can publish it if it wants to, with the command its terminal gave, which has the `--puzzle` (or `--network`) and
the `--dir` of its run; the home may be running:

```sh
./pzpeer piece --puzzle 48
```

For each pair it prints one line of 149 characters, which an 80-column terminal shows on two,
`pzpiece1:<public key of the puzzle>:<pair>:<piece>`:

```
pzpiece1:0291bee5cf4b14c291c650732faa166040e4c18a14731f9a930c1e87d3ec12debb:44af
4d9a:000000000000000000000000000000000000000000000000000087b1ad9f6bc3
```

Paste it whole, on one line, where the others read it. Alone the line gives the key to the partner, which holds the
other piece, and to any home whose walk meets the walk of this one; once both lines of a pair are public anyone has the
key, and whoever is first takes what is at the address of the puzzle, or comes to it later
([NETWORK.md 7.5](NETWORK.md#75-the-session-of-a-coincidence)). So `pzpeer piece` shows the piece of a pair only once
its payout is in a block, and names the pairs it leaves out: with the piece of an unpaid pair the partner has the key
and takes the whole prize alone. `--unpaid` shows them anyway. Without a bitcoind (no `--rpc`) the block of a payout
is one the servers showed, and a partner able to mine one could fake it: see the coins in your wallet first, as the
terminal says, then publish. On a solved puzzle, which has nothing to protect, every pair is shown.

**The key from two pieces**, for anyone, with no home. The two lines are arguments, or come on the standard input, among
other text or not (`./pzpeer key < page.txt`):

```
$ ./pzpeer key LINE LINE
private key hex: 0xade6d7ce3b9b
WIF compressed:  KwDiBf89QgGbjEhKnhXJuH7LrciVrZi3qYjgdtUGWxHzvDi28MfR
address:         1DFYhaB2J9q1LLZJWKTnscPWos9VBqDHzv
puzzle:          48
```

It says when the two lines are of different puzzles or pairs, when they hold the same piece, and when a digit is wrong.
Without the program: the key is (a + b) mod n, with a and b the last field of the two lines and n the order of the curve
secp256k1, FFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFEBAAEDCE6AF48A03BBFD25E8CD0364141. Above, 87b1ad9f6bc3 + 26352a2ecfd8 =
ade6d7ce3b9b.

## 6. What the messages mean

| Line (N, X, REASON: what varies) | What it means, and what to do |
|---|---|
| `the payout terms are not accepted yet`, `--payout ADDRESS is missing` | No terminal to ask on: run `pzpeer run` once on a terminal, or add `--accept-terms --payout ADDRESS` |
| `cannot run ... Give the path of pzsign with --pzsign PATH` | pzsign is not beside pzpeer: put the three programs in one folder |
| `... is in use by a running pzpeer` | One pzpeer per folder: stop the other one, or give `--dir DIR` (and `--listen PORT`) |
| `chain: fetching the block headers since block 338688 from the servers` | The first start without a bitcoind: wait some minutes |
| `chain (Electrum servers): REASON (a payout waits until it is ready)` | The chain is not ready (no server answers, headers still coming). The home searches; a payout waits. Check that TCP port 50001 goes out, or use `--rpc` |
| `network: no contacts, looking for other nodes` | Nobody found yet. Wait some minutes; then check that one home is reachable, or give `--contact HOST:PORT` |
| `other nodes cannot connect to this one on TCP port 28140` | The home searches and gets paid, but keeps no points for others: forward the port (section 1) |
| `N points of this home wait to be published` | The home finds points faster than it publishes them. Nothing to do; in a test, take a larger puzzle |
| `pair X: a coincidence with home ...: the payout starts` | Two walks met: leave the home running, up to `pair X: paid: N BTC to the payout address of this home` |
| `pair X: not paid: REASON` | This session did not pay; the pair starts again in 10 minutes, for about a day. The reason says what failed |
| `pair X: cancelled: the partner held the second transaction back` | This home took its tiny coin back; the prize is at the puzzle address, and the pair starts again |
| `pair X: the puzzle address holds no coin worth a payout: nothing is paid` | The end of a test on a solved puzzle |
| `the prize has been taken: the search stops, and this home keeps the claims of others` | A linear search: the coins of the prize were spent, so someone has the key. Stop the home when you like |
| `the search misses keys: N near misses in the blocks of this run, X expected. Run pzsolve selftest` | A linear search: a device of this computer skips keys, and the blocks it claims have holes. Stop the home and run `pzsolve selftest` |
| `the prize has been taken: pzsolve stops` | Another pair was paid, or someone has the key: the search is over. Stop the home when you like |
| `no prize is at the puzzle address: pzsolve is not started` | The same, seen on the chain when the home started. On your own network: start the home once the coin of the prize is in a block |
| `pzsolve ended with status N: it starts again in 10 minutes (K of 3)` | pzsolve failed (an error, a crash, too little memory): the home starts it again 10 minutes later, 3 times at most in one run. `pzsolve.out` says why |
| `pzsolve ended with status N: REASON` | The search stopped (pzsolve failed a fourth time) and the home only keeps points: read the reason (and `pzsolve.out`), fix it, start the home again |
| `no memory for the index of the points of this home: it stops, ...` | The home stopped: a point it cannot find in memory could never be paid. Give it more memory, then start it again |

## 7. The files of a home

All in the folder of the home, which only its user may open: pzpeer refuses it otherwise, and also a `home.seed` that
others may read or that is a link (on Windows it gives the folder the rights of this user and of the system alone). A
home is one folder on one computer: to move it, stop it and move the whole folder. One pzpeer runs on a folder at a time:
a second one stops at once, as the two would write over each other's files.

| File | What it is | Back up |
|---|---|---|
| `home.seed` | the secret of the home: its identity, the starts of its walks, the keys of its tiny coins | yes, off the computer, at the first start |
| `campaigns/` | the campaign of pzsolve: its `dp.bin` holds the distances of the points of the home, from which its pieces come | yes, now and then: a coincidence with a point that is missing from it cannot be paid |
| `pairs` | the pairs whose partner proved its piece, with their payouts: `pzpeer piece` reads it | yes, after a coincidence; do not delete it |
| `failed-signings` | the count of the signings and payouts that failed, which the home limits | with the seed |
| `dpbits.txt` | the zero bits of the points of pzsolve | with `campaigns/` |
| `terms`, `payout` | the terms accepted and the payout address (check it after the first start) | no |
| `headers.bin` | the block headers, without a bitcoind | no: fetched again |
| `node/` | the contacts and the points kept for others | no |
| `start.key`, `lock`, `pzsolve.out`, `pzsign.out` | made at each start; what pzsolve and pzsign say | no |

A home of a linear search has `home.seed`, `block` (the block in progress), `own_claims.bin` (the blocks it scanned),
`campaigns/`, where a found key is, and without a bitcoind `headers.bin`. [NETWORK.md](NETWORK.md) has the formats of
`pairs`, `failed-signings`, `dpbits.txt`, `headers.bin` and the files of `node/`, each with the layer that writes it.
