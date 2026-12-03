# Usage guide

To start: `pzsolve puzzle 71` shows a puzzle and how long it takes on this machine, `pzsolve hunt -p 71` starts the search, Ctrl-C
stops it and the same command resumes it. `pzsolve list` shows every campaign. On a computer that someone else controls (a rented
machine), follow [RENTED.md](RENTED.md), a checklist in order; its details are in section 11.

## 1. Commands

| Command | What it does |
|---------|--------------|
| `pzsolve hunt …` | starts or resumes a campaign (sections 2 to 5) |
| `pzsolve list [-d DIR]` | all the campaigns of the folder: state, progress, speed, time left |
| `pzsolve info (-c NAME \| -p N)` | the report of a campaign. Its `State` is the one `list` shows: `FOUND` when `FOUND.txt` exists, `RUNNING` only while a process holds the lock of the campaign (a campaign that was killed is `STOPPED`) |
| `pzsolve where (-c NAME \| -p N) --key HEX` | where a key comes in the visiting order of a linear or BSGS campaign, and whether it was already scanned |
| `pzsolve puzzles [--open\|--solved] [--pubkey]` | the puzzles 1-160: status, public key, address, mean effort |
| `pzsolve puzzle N [--rate R]` | puzzle N (1-256): its data and the time it takes, at the speed of the CPU of this machine or at `--rate` (keys per second: `800M`, `1.5G`) |
| `pzsolve split V1 V2 …` | divides the `--part` shares among computers in proportion to their speeds (`split 800M 120M`; section 8.2) |
| `pzsolve merge (-c NAME \| -p N) -f PATH …` | adds the distinguished points of other computers to a kangaroo campaign (section 8.1) |
| `pzsolve encrypt-keygen [--random]` | makes the public key a campaign encrypts the key it finds to (section 11) |
| `pzsolve decrypt-key [--raw-key] [--address A] [FILE \| -]` | decrypts the key that a campaign found and encrypted (section 11) |
| `pzsolve devices` | the CPU, its engines, the RAM and the GPUs (CUDA and OpenCL) |
| `pzsolve selftest` | the built-in correctness checks (primitives, database, CPU engines, kangaroo, BSGS, GPUs) |
| `pzsolve bench …` | the speed of every CPU engine, of the kangaroo, of BSGS and of the GPUs; `--together`: section 7.9; `--variants`: section 7.5 |
| `pzsolve doctor [-d DIR]` | checks the program, the system, the CPU, the GPUs, the saved tuning, the campaigns, the disk and the `PZ_*` variables, and says what is wrong; paste its output when you ask for help |
| `pzsolve kstat [net] BITS TRIALS [THREADS [R [DP]]]` | the cost of the kangaroo measured on random keys in ranges of 2^BITS keys |
| `pzsolve version` | the version, the build and the license |

`pzsolve help CMD` (or `pzsolve CMD --help`) shows the options of a command. The program writes in English, in lines of at most 80
columns: on a narrower terminal they are wrapped to its width, and a word that cannot be broken (a key, a path) gets a line of its own.

## 2. Quick start: all the puzzles are already inside

`hunt -p N` creates the campaign `pN` in the folder `./campaigns`; the same command **resumes** it (same seed, no work repeated).
For a puzzle with a known public key (140, 145, 150, 155, 160 and the solved ones) the key is used and the program chooses between
BSGS and the kangaroo (section 4).

The database holds the address, the public key (if it ever appeared on the blockchain) and, for the solved puzzles, the private
key, which makes them a test bench: `hunt -p 40` finds a known key in a few seconds. Where the data comes from and how it is checked:
[`data/README.md`](https://github.com/boulayo/bitcoin-puzzle-solver/blob/main/data/README.md).
**The status "solved" or "open" is the one of the day the version was made**: before a long campaign, check on a blockchain explorer
that the funds are still on the address. The program warns when the puzzle is already solved.

### Puzzles 161-256

The 2015 transaction had **256** outputs, one per puzzle. In July 2017 (block 475240) the creator spent outputs 161-256 and used
the funds to raise the prizes of puzzles 1-160: the addresses 161-256 exist but are **empty**: the program calls these puzzles withdrawn. `puzzles` does not list them;
`puzzle 161` shows the address and `hunt -p 161` searches it all the same, with a warning: an exercise, since `2^160` keys cannot
be exhausted. Puzzle 256 stops at `n − 1` (the group order): keys beyond it do not exist.

## 3. `hunt`: options

`pzsolve hunt --help` lists every option in a line or two. Where each one is explained:

| Options | Section |
|---------|---------|
| `-p`, `-r`, `--step`, `-a`, `-k`, `-s`, `--seed-file`, `--mem`, `--chunk-bits`, `--near`, `-t`, `--gpu`, `--dp-bits` | below |
| `-c`, `-d`, the exit status | 5 |
| `-m`, `--table`, `--bsgs-entries` | 4 |
| `--ui`, `-q`, `-v` | 6 |
| `--no-cpu`, `--no-gpu`, `--retune` | 7.3, 7.6 |
| `--limit` | 7.8 |
| `--node` and `merge`; `--part` and `split` | 8.1; 8.2 |
| `--keep-awake`, `--stop-with-input` | 9.2 |
| `--encrypt-pubkey`, `--encrypt-password`, `--on-found` | 11 |
| the environment variables | 7.10 |

* `-p N` takes the range and the target of puzzle N; `-a ADDRESS` and `-k PUBKEY` give another target (`-k` alone is enough: the
  address is the one of the key); `-r S:E` another range, in hexadecimal, both ends included. `-p N -r S:E` searches the target of
  puzzle N in the range of `-r`. The linear search scans exactly the range: a key outside it is not reported, not even when the last
  block reaches it (the engines scan whole lanes). BSGS and the kangaroo solve for the key of the public key, which is the key asked
  for wherever it lies: they also report it when it lies a little outside the range.
* `--step STEP` (hexadecimal) searches only the keys `S, S + STEP, S + 2·STEP, ...` up to `E` of the range: a key whose unknown bits
  are one block in the middle and the others known. A key `0xa5c????12345` with four unknown hex digits is
  `-r a5c000012345:a5cffff12345 --step 100000`, 65 536 keys; with `-p N` the range is the puzzle's. Every method takes it at its full
  speed: the kangaroo and BSGS look for the key of `(pubkey − (S − STEP)·G) / STEP`, which is the index of the key among the steps,
  and the linear engines move from one key to the next by `STEP·G`. The campaign counts, splits (`--part`) and reports the keys of
  the steps, and `where` takes a key of the steps. Unknown bits in several separate groups are not one step: make one campaign for
  each value of the smaller group, when it is small.
* `-s` takes 64 hex digits as they are and hashes any other text; without it the seed is random (not with `--part`: section 8.2).
  `--seed-file FILE` takes the first line of a file as `-s` takes its value, and `--seed-file -` the first line of standard input
  (typed without echo on a terminal; a file named `-` is `./-`): the seed then stays out of the history of the shell and of the list
  of processes.
* `-t N` sets the CPU threads. Without it the program uses all of them, less one for each OpenCL GPU it drives, or what the
  machine profile measured (section 7.6).
* `--gpu LIST` uses only the GPUs listed, by their indices in `devices`, with commas; it also allows an OpenCL device that is a CPU.
* `--mem` is in GiB (`--mem 0.25` is 256 MiB). Without it the kangaroo takes 40 % of the free RAM for the table of distinguished
  points (at least 256 MiB, at most 64 GiB) and BSGS chooses a table that fits in 70 % of it.
* `--dp-bits B` (kangaroo, 0 to 60) sets how rare the distinguished points are, one point in 2^B; 0, the default, lets the program
  choose from the range, the walkers and the memory. A search that is not the kangaroo refuses it, as one that is not BSGS refuses
  `--bsgs-entries`.
* `--chunk-bits B` (linear search, 20 to 40) sets the size of the blocks of the visiting order, 2^B keys. The default makes them as
  large as the range allows while each share keeps 16 of them, at most 2^36 keys. Smaller blocks slow down the CPU and above all
  the GPUs, since a launch cannot cross a block: with blocks of 2^24 keys a GPU loses about a fifth of its speed.
* `--near` (linear search) writes every **near miss** to `near.txt` of the campaign, one key a line: a key whose hash160 has bytes 8
  to 11 of the target's. One key in 2^32 is one, the engines find them on their way at no cost, and only whoever tried every key of
  a range knows them all: they prove, to whoever checks them, that the range was scanned. A block scanned again after a stop writes
  its near misses again. The kangaroo and BSGS do not try every key: with them `--near` is refused. Given for the first time to a
  campaign that has already scanned keys, it warns that those have no near misses in `near.txt`.
* `--jump-seed HEX` and `--start-key FILE` make the kangaroo of the shared network ([NETWORK.md](NETWORK.md)): pzpeer starts
  pzsolve with them, with `-r`, `-k` and `--dp-bits` from the network file. The jumps come from the public seed, so that every
  computer walks the same graph, and the distinguished points are exactly those of `--dp-bits`. The start key is the secret of the
  starting points and stays in memory: `campaign.conf` keeps only its id, and the campaign resumes only with the same key. `-s`,
  `-m` and `--part` are not given with them. The guide to that network is [PZPEER.md](PZPEER.md).

A value that cannot be used stops the command with a message such as `--limit: invalid value '100' (expected an integer between 1 and
99)`, and an unknown option with `unrecognized option '--foo'`, the usage line and `(see 'pzsolve help hunt')`.

Examples:

```sh
# CPU and all the GPUs, linear search (known address, no public key)
pzsolve hunt -p 71

# two computers on the same search: the same seed, each one its half of the blocks (section 8.2)
pzsolve hunt -p 71 -s "a phrase of your own" --part 0/2
pzsolve hunt -p 71 -s "a phrase of your own" --part 1/2

# GPUs 1 and 2 only, in a campaign named p71b
pzsolve hunt -p 71 -c p71b --no-cpu --gpu 1,2

# known public key, BSGS with the table saved on an SSD, to be used again
pzsolve hunt -p 60 --mode bsgs --table /ssd/table-p60.bin

# a range and a target of your own
pzsolve hunt -r 40000000000:7ffffffffff -a <ADDRESS> -c zone1
```

## 4. Which algorithm? (`--mode auto`)

Terms used from here on: **W** is the size of the range (2^(n-1) for puzzle n). A **key** is one candidate of the linear search, a **step**
one kangaroo jump or one BSGS giant step. A **distinguished point** is a point of a kangaroo walk that is stored, about one in 2^dp-bits
(`--dp-bits`). A **work-item** is one GPU thread; with the kangaroo it moves `NK` walkers.

| Situation | Choice |
|-----------|--------|
| address only | `linear`: scan of the whole range (CPU and GPU) |
| known public key, range < 2^20 | `linear` (instantaneous) |
| known public key, a BSGS table that costs no more than the kangaroo, and one of: no usable GPU (or `--no-gpu`), `--bsgs-entries` given, the `--table` file exists, the work lasts only a few seconds | `bsgs`: cost ≈ 1.0·√W, deterministic |
| known public key, otherwise | `kangaroo`: ≈ 1.06·√W, it uses the GPUs as well |

The BSGS table is the one of `--bsgs-entries` or of the existing `--table` file; otherwise the optimal one, or the largest that fits in
70 % of the free RAM (or in `--mem`). A `--table` file that does not exist yet does not count: with `bsgs` it is built and saved.

BSGS uses only CPU and RAM; with a powerful GPU the kangaroo can be faster despite its higher cost: if you know that this is the
case, force `--mode kangaroo`. The mode stays fixed in the campaign (`campaign.conf`). Without a public key only the linear search
applies: `-m kangaroo` or `-m bsgs` stops with `puzzle 71 has no known public key: only -m linear applies`. The kangaroo takes ranges of
2^16 to 2^188 keys (puzzles 190 and above are refused with a message; the exponents of its walkers are 192-bit numbers); a range too
large for BSGS ends with `: use -m kangaroo`.

The BSGS table takes about 5.7 bytes per baby step (cells of 4 bytes, 70 % of them in use); `--bsgs-entries` counts baby steps, not
bytes. `--table FILE` reads the table from FILE or, when there is no such file, builds it and saves it there: the table does not
depend on the target, so it serves any public key in a range of the same size. Which versions read which files:
[`RELEASING.md`](https://github.com/boulayo/bitcoin-puzzle-solver/blob/main/docs/RELEASING.md#compatibility-of-the-files-between-versions).

## 5. The folder of a campaign

```
campaigns/NAME/
  campaign.conf   what defines the campaign and never changes: range, target, mode, seed, block size, baby steps,
                  the public key the found key is encrypted to
  lock            the lock that keeps two processes off the same campaign
  state.dat       linear, BSGS: what was searched so far, with a checksum (state.dat.bak: the one before)
  dp.bin          kangaroo: the distinguished points found so far
  herd.bin        kangaroo: where every walker stood when the run stopped; the next run of this computer goes on from there
  session.txt     total time and number of sessions
  report.txt      the report, rewritten every minute (the first time 2 s after the start) and at the end
  status.json     the same for programs (with the time left and the probabilities)
  log.txt         the events with their time, and the error that ended a run
  near.txt        linear search with --near: the near misses, one key a line (section 3)
  reserve.bin     8 KiB kept for FOUND.txt, given back if the disk is full when the key is found
  FOUND.txt       the key, when it is found (permissions 0600 on Linux and macOS; on Windows the rights of the folder).
                  With --encrypt-pubkey it holds the encrypted line, not the key, and the folder then keeps only this file
                  and campaign.conf without its seed (section 11.5)
```

The folder belongs to its user alone (mode 0700; on Windows an access list of the user and the system).

* **Stopping**: Ctrl-C, `kill` or closing the terminal (SIGHUP; ignored under `nohup`). The state is saved, and a kangaroo saves
  its walkers (the log says `stopping: saving the state and the walkers`; reading back the walkers of a GPU can take seconds). A
  second Ctrl-C after half a second exits at once and loses at most the last minute of work; a kangaroo also loses the steps of
  its walkers since their last distinguished points (section 9.2).
* **Resuming**: the same command. The lines printed at the stop give it (`hunt -p N`, or `hunt -c NAME`, with `-d` and, for a
  kangaroo, `--node`). What defines the search cannot change: with a `-s`, `-r`, `--step`, `-a`, `-k`, `-m`, `--part`,
  `--chunk-bits`, `--bsgs-entries` or `--encrypt-pubkey` other than the campaign's, the program **refuses** with an error. The
  threads, the GPUs, the memory and the display may change at every start. A restart loses at most the work of the blocks in
  progress (a few seconds per worker). In BSGS the table is built again (a few minutes) unless you use `--table`.
* **The name of a campaign** (without `-c`): `pN` for a whole puzzle; `pN-xxxxxxxx` or `custom-xxxxxxxx` for a range, a step or a
  target of your own, where `xxxxxxxx` depends on the puzzle, the range, the step and the target: **the same command always finds
  the same campaign**. For two campaigns on the same range give them names with `-c`. A name is made of letters, digits, `-`, `_`
  and `.` (not at its start or its end), at most 80 characters, and is not a Windows device name (`con`, `prn`, `aux`, `nul`,
  `com0`-`com9`, `lpt0`-`lpt9`, also with an extension): a campaign folder may be copied to any system.
* **A campaign that has found its key** does not start again: `hunt` shows `FOUND.txt`. One that has searched its whole range says
  so.
* **The exit status of `hunt`**: 0 = the key was found (now, or by an earlier run: it is in `FOUND.txt`); 1 = the whole range, or
  the whole `--part`, was searched without the key; 130 = interrupted by Ctrl-C, `kill` or the closing of the terminal (the state is
  saved); 2 = an error: options that cannot be used, a campaign in use, a file that cannot be read, a last save of the state that
  failed, or a stop that nothing asked for (every GPU failed and the CPU is off).
  The other commands exit with 0 when they succeed and 2 on an error. `merge` exits with 0 when it found the key and when there is
  no collision yet, with 2 when a file could not be merged; `selftest` and `doctor` exit with 1 when a check failed, `decrypt-key`
  with 1 when the secret does not open the line or the key is not the key of the address.

## 6. The progress panel

On a terminal the program draws a panel of about ten lines **in place**, once per second; the lines of the log scroll above it.
A linear search on two threads, half a minute after its start (`X.Y.Z` is the version):

```
pzsolve X.Y.Z | campaign p71 | puzzle #71 | linear | RUNNING
Target        1PWo3JeB9jrGwfHDNpdGK54CRas7fsVzXU   range of 2^70 keys
Progress      [....................] 8.833e-11%  (1.04 G / 1.181e+21 keys)
Speed         32.36 M keys/s   (peak 35.82 M, session average 32.11 M)
              CPU x2: 31.41 M  |  GPU[0]: 943.39 k
Time          this session 32.5s | total 32.5s | session no. 1
Time left     50%: 579,466 years | 90%: 1.0 million years
Chance        1h: 9.8e-09% | 24h: 2.4e-07% | 7d: 1.7e-06% | 30d: 7.1e-06%
              provisional (settles in ~34 s)
              random order: blocks of 2^36 keys
Ctrl-C: stop and save progress; run the same command again to resume.
```

A line that does not fit the terminal loses its last fields, never part of one. The second line of `Speed` names every GPU with its
rate while they are at most four and fit; with more cards it gives their sum, the least and the greatest (`GPU x8: 7.21 G (870.12 M
to 912.33 M each)`); `report.txt` and `status.json` list every worker.

* **Progress**: the fraction searched (linear, BSGS). In the kangaroo the line is `Success prob.`: the **estimated probability of
  having already found the key**, with the steps done and the steps expected on average (`1.40 G of ~1.564e+20 steps`).
* **Time left**: the time still needed, at constant speed, to reach a probability of 50 %, 90 % and 100 % (in the kangaroo 99 %:
  100 % does not exist). When less than a year is left, the date and the time are shown too. Past 5 times the expected effort
  without a collision the kangaroo warns once (`kangaroo: 5 times the expected effort without a collision: check the public key (-k)
  and the range`) and the line says `Time left     unknown (beyond the model)`.
* **Provisional**. In the first seconds the speed misleads: a GPU is counted only when its first launch ends, the clocks rise, and
  a laptop slows down after a few minutes under load. So the time left appears only once every engine has produced something
  (until then `Time left     measuring...`, and the speed carries `[starting: not all engines are counted yet]`), and for its first
  minute a line says that it is still settling: `provisional (settles in ~34 s)`.
* **Chance**: the probability of success within the next hour, day, week, month and year at this speed, *if the key is in the
  range* (the formulas: [`ALGORITHMS.md`](ALGORITHMS.md) section 11).
* In BSGS, while the table is built, the panel shows phase 1 of 2 and how many giant steps follow.
* When the key is found the panel ends with `KEY FOUND`, and a box below it gives the key (`key (hex): 0x…`) and the path of
  `FOUND.txt`. Under the box, a few lines give the donation addresses of the [README](../README.md#support-the-project).
* **Before you spend a key found by a linear search** (a puzzle whose public key was not known): do not use a wallet. A transaction
  that waits in the public mempool shows the public key, and programs watch for it: from the public key a key this short is found
  in seconds, and your transaction is replaced with theirs. The box says so when it applies. Give the transaction straight to a
  mining pool that takes private transactions; `pzpeer sweep --to ADDRESS`, with the key on its standard input, makes and signs
  that transaction and sends nothing. With a known public key (the kangaroo and BSGS) there is nothing to hide: any wallet will do.

`--ui full` is the panel, `--ui line` a single line updated in place, `--ui log` one line per minute in the log (for files and
`nohup`), `--ui auto` (the default) the panel on a terminal and the log elsewhere; `-q` shows only warnings, errors and the result,
`-v` more messages and counters. The single line (the name of the campaign takes the place of `#135` for a target of your own):

```
#135 0.0000% 98.72 M steps/s | 50%: 51,772 years 90%: 94,361 years
```

The last line in the log of a session says how it ended, for example `final state: #26 FOUND, 18.3350% covered`. Outside a
terminal no control codes are written. `NO_COLOR=1` removes the bold type.

## 7. GPU: CUDA and OpenCL

### 7.1 Runtimes

The program uses two runtimes, each loaded at startup only if present (with neither it works on the CPU):

* **CUDA** (NVIDIA cards): the CUDA *driver* (`nvcuda.dll` on Windows, `libcuda.so.1` on Linux), installed with the normal
  NVIDIA graphics driver (version **525 or later**). **The CUDA toolkit is not needed**: the kernels are already inside the program as
  PTX (generated by `tools/gen_ptx.py` with NVRTC from the same sources as the OpenCL kernels) and the driver compiles them for your card.
  A Maxwell or newer GPU is required (compute capability ≥ 5.2).
* **OpenCL** (`OpenCL.dll` / `libOpenCL.so.1`): AMD (Adrenalin driver on Windows, ROCm `rocm-opencl-runtime` on Linux), Intel
  (graphics driver / `intel-opencl-icd`); the NVIDIA driver includes OpenCL too. **For tests on CPU only**: `pocl-opencl-icd`; CPU
  devices are not used by default (`PZ_OPENCL_ALL=1 pzsolve selftest` or `--gpu N`).

### 7.2 Declared memory and used memory

`devices` and the startup log show the memory that the driver declares. For a card with its own memory (NVIDIA, discrete AMD) it is the VRAM; for an
**integrated GPU** (Intel UHD/Iris, AMD APUs) the OpenCL driver declares the share of system RAM that the card can address, usually more than half of the RAM
(`59.58 GiB, shared system RAM`): it is neither reserved nor allocated memory. The program uses only as much as its buffers need, and at every
start of the kangaroo it says so (`GPU[0]: 131,072 walkers (1,024 work-items x 128), memory used 72.08 MiB of 1.00 GiB`; on an integrated GPU,
`… MiB of system RAM`). The kangaroo uses ≈ 40 MiB for the buffer of distinguished points plus 256 bytes per walker (state and jump history);
the herd is limited to one sixth of the declared memory. NVIDIA cards have less declared memory but more speed: bandwidth, not capacity, is the limit.

### 7.3 Device selection and self-test

`pzsolve devices` lists everything with an index for `--gpu`; an NVIDIA card appears twice (CUDA and OpenCL) and by default is
used **only once, through CUDA**. If the CUDA path does not pass the self-test, the program tries the same card through OpenCL.
The environment variable `PZ_GPU_API=opencl` forces OpenCL, `PZ_GPU_API=cuda` CUDA only. Every message about a device names it by its index,
`GPU[n]`.

At startup every device runs a **bit-exact self-test against the CPU** (arithmetic, hash160, point addition, linear search in
all its variants, kangaroo steps with distinguished points and restarts); a device that fails is excluded with a message and the program
continues with the others. The devices are started at the same time, one thread each, and each one writes one line when it is ready, in the
order of the list, for example `GPU[0]: NAME via CUDA, 20 SM, 4.00 GiB, window 256, self-test passed`. If the
tests stop on an error of the driver (not on a result that differs from the CPU's: that excludes the device at once) they are repeated, up to
three attempts with a short pause, as a transient error such as a display reset would otherwise cost the whole campaign a card (the log says
`attempt 1 of 3`). Every candidate key is anyway verified again on the CPU.

### 7.4 First run and kernel tuning

The first time a version uses a GPU, the driver compiles the kernels for the card (with CUDA about 10 s per module) and the
program tunes them: it measures the variants of the linear kernel, about a minute (`GPU[0]: tuning the linear kernel, once: 6 variants
(about a minute)...`), and those of the kangaroo kernel the first time a kangaroo runs. The driver keeps what it compiled and the
program what it chose, in `gpu_tune.txt` of the cache folder (`~/.cache/pzsolve` on Linux and macOS, `%LOCALAPPDATA%\pzsolve` on
Windows): the next starts are immediate. With several cards the devices are tuned at the same time, and cards of one type once
(the others say `from earlier tuning`). A new version of the program tunes again; so does a test build (version
`X.Y.Z-test.COMMIT`), which counts as a version of its own.

How a variant is chosen: the device is warmed up for 3 s, the variants are measured in three turns (in order, in the reverse order,
in order again, so that a clock that drifts weighs the same on all of them), each gets the median of its rates, and the default
variant stays unless another one is more than 1 % faster. The log says what was chosen, with the code that `PZ_GPU_HALF` or
`PZ_GPU_NK` takes to force it, for example `GPU[0]: linear kernel: window 512, register cap, code 262656: 850.00 M keys/s, +2.8%
over window 256`.

The tuning also measures how long a launch of the chosen kernel should be. A launch cannot be interrupted: a short one pays its
fixed costs more often, a long one delays the stop, the check of a hit and the panel. The chosen variant is measured with launches
of 0.15, 0.35, 0.7 and 1.4 s, and the shortest length within 1 % of the best is kept and saved next to the variant. With launches of
1.4 s the panel still updates every second: the speed of a GPU is taken between the ends of its launches.

The variants (window, walkers per thread, L2-sized herds) are listed in [`ALGORITHMS.md`](ALGORITHMS.md) section 5. On a **laptop**
CPU and GPU share power and cooling: `bench --together` (section 7.9) finds how many CPU threads and which GPUs pay off.

### 7.5 `bench` and the GPUs

For every GPU `bench` prints the variant in use and its speed in the linear search and in the kangaroo (with the memory used), the
copy bandwidth, the throughput of 32-bit integer instructions and the L2 cache, and for NVIDIA the two ceilings of the kangaroo they
give: how to read them is in [`RESEARCH.md`](https://github.com/boulayo/bitcoin-puzzle-solver/blob/main/docs/RESEARCH.md) section 8.4.

`bench --gpu-only` skips the CPU. `bench --retune` chooses the variants again and replaces the saved tuning: useful after a driver
update.

`bench --variants` measures every variant of both kernels of each GPU as the tuning does (`--turns N` for another number of turns, 1
to 9) and prints one table per kernel: for each variant the code that `PZ_GPU_HALF` or `PZ_GPU_NK` takes (`-` for the wide kangaroo
herds, which no variable forces), its name, the rate of each turn (beyond 3 turns the least and the greatest), the median, the spread
and the median against the default's. Under the table a line names the default variant, the saved one and the fastest, and another
says what the rule of the tuning picks from these medians. A second table gives the rate of the variant in use with launches of each
length, and marks the saved length and the chosen one. Nothing is saved unless `--retune` is given too. About two to three minutes
per GPU.

### 7.6 Automatic machine profile

The first time a version runs `hunt` on a machine with a usable GPU, it measures which number of CPU threads and which GPUs work
best together (the comparison of `bench --together`, section 7.9, about 2 minutes, for the kangaroo or for the linear search as the
campaign needs), saves the result in `machine_profile.txt` of the cache folder and uses it from then on. The profile belongs to
the version of the program, the processor, the number of cores, the engine and the GPUs with their driver: when one of these changes
it is measured again. The log says what was applied (`profile of this machine from 2026-10-22: 11 CPU threads, --gpu 0 (-t and --gpu
override it; --retune measures again)`), or `all threads and all GPUs are the best` when no mix beat them by more than the noise of
the measurement.

* `-t`, `--gpu`, `--no-cpu` and `--no-gpu` replace the profile for that run; `--retune` measures it again; `PZ_NO_PROFILE=1`
  neither measures nor uses it.
* Nothing is measured in BSGS, with `--limit`, or without a cache folder that can be written to (no `HOME` or `XDG_CACHE_HOME`, as
  for a service: one notice says so).
* Ctrl-C during the measurement ends the program at once: the search is not started and nothing is saved.

### 7.7 Priority of the threads that serve the cards

Every GPU is served by a thread that launches the kernels, collects the results and launches again. When all the cores are busy computing, that thread may
wait for its turn while the card sits idle; on laptops the effect is mixed up with the shared power limit. The tuning compares normal and
high priority with all the CPU threads and keeps the high one only if it is measurably faster. The outcome goes into the profile (`prio=1`) and the log says it
(`GPU: the threads that serve the GPUs run at high priority (from the machine profile)`). The environment variable `PZ_PRIO_GPU=yes|no` imposes or
excludes it (it is not measured, and a profile measured that way is an entry of its own), for `bench --together` too; `auto`, or no variable,
is the default. On Windows it is `ABOVE_NORMAL` for the card threads only (which sleep almost all the time
waiting for the kernel: they take no time away from the computation); on Linux it is `nice -5` and needs root or `CAP_SYS_NICE`: without it the
measurement is skipped and `doctor` says so. It is not a promise of speed: if the cause is the power of the laptop and not the wait of the thread,
the measurement will give ~0 % and the priority stays normal.

### 7.8 Using only part of the machine: `--limit X`

Off by default. `hunt -p 71 --limit 50` uses about half of the machine to run cooler and consume less, accepting to go slower. There are no pauses or "work and rest" cycles: the load stays constant, so the fan
does not start and stop in waves. It is achieved with fewer compute units, all at full speed:

* **CPU**: X % of the threads (rounded to the nearest, at least one). With `-t` the X % applies to the threads given. As always (section 8) the threads
  go first on different physical cores: for example on 8 cores and 16 threads, `--limit 50` is 8 threads on 8 cores, `--limit 25` is 4 threads
  on 4 cores, `--limit 75` is 12 threads.
* **GPU**: X % of the work-items of every launch (rounded to blocks of 128, at least one) in both the linear search and the kangaroo: the card works
  all the time, but with fewer blocks in flight. The kangaroo consequently has fewer walkers. The log writes it
  (`limit 40%: CPU 6 of 16 threads, GPUs at 40% of the work-items`, then `GPU[0]: limit 40%: 3328 work-items per launch`).
* **BSGS**: only the CPU threads (the table construction also uses fewer threads and takes longer). The GPUs take no part in BSGS.
* The machine tuning (about 2 minutes at full load) and the profile are neither used nor updated. `--retune` with `--limit` is rejected.
* The limit is not saved in the campaign: every run chooses its own, and resuming without `--limit` goes back to the whole machine. The panel
  writes "limit X%" before the speeds, and `report.txt` and `status.json` (`limit_percent`) report it.

The consumption does not scale exactly like X: with fewer active cores the CPU can raise the frequency of the remaining ones, and part of the consumption (RAM, idle card,
fans) stays. If you want a firmer cap, try lower values and watch temperatures and fan (HWiNFO, `nvidia-smi`). On Windows
the "Maximum processor state" in the power options (set to 99 % it usually disables turbo) also holds back the frequency without touching the program.
GPU tests in this project are done with a simulated driver: the effect on the watts of a real card has not been measured.

### 7.9 `bench --together`

It starts the CPU threads and all the GPUs as a campaign on puzzle 140 does and measures the total speed with several numbers of
CPU threads (all, all but one per CUDA GPU, three quarters, one per physical core, half of those, none), then with each slower GPU
switched off in turn, which gives back to the CPU the core that serves it. Every configuration takes 10 s (2 of settling and 8 of
measurement), and the first one is measured again at the end to estimate the noise. The result is the best configuration, for
example `-t 11 --gpu 0`, if it beats the default one by more than the noise; a GPU whose loss cannot be measured (within 1 %,
confirmed in alternating pairs) is left out, since it costs a core and, on a laptop, power that the others would use. `-t N` tries
only N CPU threads, `--gpu LIST` restricts the GPUs, `--linear` measures the linear search instead of the kangaroo.

### 7.10 Environment variables

The program reads them once, when it starts. Two-state variables (such as `PZ_NO_CUDA`) take effect with any value except empty and `0`; a variable that is
set to the empty string counts as not set. A value that cannot be used (a number that is not a whole decimal number in the range given below, a word that is
not one of those allowed) is reported once, as `NAME=TEXT ignored (...)`, and the program goes on as if the variable were not set.

| Variable | Effect |
|----------|--------|
| `PZ_GPU_API=cuda\|opencl` | the runtime of the GPUs that both CUDA and OpenCL see: `cuda` uses CUDA only, `opencl` OpenCL only (section 7.3); `auto`, or no variable: CUDA for NVIDIA cards (OpenCL as a fallback), OpenCL for the others |
| `PZ_NO_CUDA=1`, `PZ_NO_OPENCL=1` | do not load that runtime |
| `PZ_CUDA_LIB=PATH` | the CUDA driver library to load, by its path, in place of the one of the system (the tests give their simulated driver this way on Windows, where a driver is looked for in the system folder only) |
| `PZ_GPU_HALF=N` | fix the window of the linear kernel (skips the tuning; the values are in ALGORITHMS.md section 5); a number that the device does not offer is reported for each device |
| `PZ_GPU_NK=N` | fix the variant of the kangaroo kernel (skips the tuning): walkers per thread with the suffixes of ALGORITHMS.md section 5, e.g. `128`, `128b`, `128c`, `64l` |
| `PZ_GPU_TUNE=0` | no tuning; `=1` runs it also on the devices that are not GPUs, for tests (any other value is refused) |
| `PZ_OPENCL_ALL=1` | use OpenCL CPU devices too (section 7.1) |
| `PZ_NO_PROFILE=1` | the machine profile is neither measured nor used (all threads and all GPUs, section 7.6) |
| `PZ_ISA=NAME` | the CPU engine of the linear search, instead of the one the micro-benchmark picks: `auto`, `baseline`, `avx2`, `shani` (avx2 with the SHA-256 instructions of the CPU), `avx2v`, `avx512v` (curve arithmetic on the SIMD lanes), `avx512i` (avx512v with AVX-512 IFMA); on arm64 `auto`, `baseline`, `neon`, `neon2`. Unlike the other variables, a name that is not one of these, or one that the CPU cannot run, stops `hunt` with an error before anything is created; the log says `imposed by PZ_ISA` |
| `PZ_PRIO_GPU=auto\|yes\|no` | the priority of the threads that serve the GPUs: `yes` high, `no` normal, both without measuring it; `auto` measured by the tuning (section 7.7) |
| `PZ_NO_LARGE_PAGES=1` | do not use large pages (Windows, section 10) |
| `PZ_BENCH_SCALE=0.2` | shortens the timed measurements of `bench`, of `bench --together` and of the machine profile to a fifth, for tests (a number from 0.01 to 100) |
| `PZ_KANG_MIX=0\|1` | on hyper-threaded cores the first thread can use the vector step of the kangaroo and the other one the scalar BMI2/ADX step, which uses the integer multiplier instead of the vector unit. Without the variable the kangaroo measures both at start-up and uses the mixed one when it is at least 3% faster (a line in the log says so); `=0` never uses it, `=1` always does. `bench` shows the gain and whether it is in use (line "mixed") |
| `XDG_CACHE_HOME` | cache folder (also on Windows); without it `%LOCALAPPDATA%` on Windows, then `HOME` (`~/.cache/pzsolve`) |
| `TMPDIR` | folder of the scratch campaigns of the measurements and of the tests (Linux and macOS; `/tmp` without it) |
| `NO_COLOR` | any value but the empty one: no bold type in the panel |
| `TERM=dumb` | the terminal cannot move the cursor: no panel (`--ui log`) |

The variables for tests and diagnostics (`PZ_KANG_ROUND`, `PZ_BSGS_SCALAR`, `PZ_TEST_*`, `PZ_ASSUME_IFMA`, `PZ_EXPECT_SHANI`
and those of the simulated CUDA driver) are not for campaigns: they are described in [`ARCHITECTURE.md`](https://github.com/boulayo/bitcoin-puzzle-solver/blob/main/docs/ARCHITECTURE.md) section 5b.

## 8. Performance tips

* Run `pzsolve bench` once: it compares the engines and the number of threads; with a GPU also run `pzsolve bench --together` (section 7.9).
  The program picks the fastest engine (`PZ_ISA` imposes one, section 7.10); `bench` shows them all. Every engine, before being used, passes a quick check: a known
  key planted in turn in every window of a step (every lane of the `*v` engines) and at the keys where the code takes its own branches (the
  edges of a window, its centre and the two next to it); an engine that got one wrong would be excluded.
* While a linear search runs, the near misses keep watch (the canary): every key is one with probability 2^-32, so the CPU engine (one count
  for all its threads) and each GPU must find about one in 2^32 of the keys they mark as scanned. Every 2^38 keys of a worker (64 near
  misses expected: about 90 s of a GPU at 3 G keys/s, 45 min of a CPU at 100 M keys/s) the count of those keys and the count of the session
  are compared with what is expected; one so low that a correct worker would get it less than once in 10^9 means that the worker misses
  keys. An error line says so, the worker is no longer used (the GPU is left out, the CPU threads stop) and its keys go back to be scanned
  again: those 2^38, or, when only the whole session gives it away (a worker that misses a small share of its keys), every key scanned in
  the session, since its own cannot be told apart from the others'. A correct worker is practically never caught: less than once in 10^8
  windows. The kangaroo and BSGS have no near misses: the canary covers the linear search only.
* The compute threads go first on different physical cores, one per core, and only beyond the number of cores on the second SMT thread of a
  core (on Windows the assignment is a hint to the system, which may move the threads).
* The kangaroo on the CPU uses the same SIMD lanes as the linear search; the variant is chosen by measuring (three short samples of each,
  taken in turn, the best of each counted: a busy moment of the machine does not decide it), after a bit-by-bit comparison with the
  reference one. `bench` says which one is in use and measures every variant with 1 thread, one thread per physical core and all the
  logical threads. On hyper-threaded cores the **mixed** mode (the lane step on the first thread of each core, the scalar step on its SMT
  sibling) is chosen by itself when it measures faster; `PZ_KANG_MIX=0` or `=1` turns it off or on.
* The kangaroo wastes less with more RAM (a large `--mem` allows lower `dp-bits`); BSGS is limited only by RAM.
* **Large pages**: for BSGS `echo madvise | sudo tee /sys/kernel/mm/transparent_hugepage/enabled` is worth it (often already so).
* **Laptop: the steady speed is lower than the peak.** In the first seconds CPU and GPU run at full power, then the cooling and the
  shared power limit slow them down (on one laptop the GPU went from ~790 M to ~606 M steps/s in 3 minutes); often the integrated GPU
  gives less than it takes away. The measurements last a few seconds per configuration and mostly see the peak: to choose `-t`, judge
  the `Speed` line after 5-10 minutes of campaign, comparing for example `hunt -p 140` and `hunt -p 140 -t 8`.
* Do not use several processes on the same campaign (the lock prevents it: the second one stops with an error).
* For long sessions: `nohup pzsolve hunt -p N --ui log > /dev/null &` and check `pzsolve list` or `report.txt`.
* **Realism**: `pzsolve puzzle N` estimates the time on the CPU of this machine; the GPUs add up. The puzzles 71+ without a public key
  require 10^20…10^40 keys on average: read those numbers before starting a campaign.

### 8.1 Several computers on one kangaroo campaign

The distinguished points of different machines meet like those of the threads of one machine, and the speeds add up. On all the
computers:

* **the same** puzzle (range and public key), **seed** (`-s`: it makes the jump table, and walks with different tables never meet)
  and, for efficiency, `--dp-bits`;
* **a different** `--node N` (0 on the first, 1 on the second, …): it makes the walkers start from different points. Two computers
  with the same seed and the same node would redo the same steps.

```
computer A:  pzsolve hunt -p 140 -s "a phrase of your own" --dp-bits 43 --node 0
computer B:  pzsolve hunt -p 140 -s "a phrase of your own" --dp-bits 43 --node 1
```

With `--node` the start shows the **jump table id** (`kangaroo: jump table id 402ef43c (computers working on the same campaign must
show the same id)`; `log.txt` always has it): it must be the same on all the computers. From time to time carry the `dp.bin` of B to
A and, **with A's campaign stopped**, merge it: `pzsolve merge -p 140 -f /path/to/B/p140` (a `dp.bin` file, or the campaign folder;
several `-f`). The command says how many points are new, and when two of them meet it finds the key, writes it to `FOUND.txt` and
shows it. You can merge the other way round too, or both ways: points already known are recognized. After the merge `hunt` resumes
with the larger table. A file that `merge` refuses is named with the reason (section 9.3).

### 8.2 Several computers on a linear search

The linear search visits the blocks of the range in a random order decided by the seed. With `--part Q/T` that order is divided into `T`
shares, in turn (the block in position 0 to share 0, the one in position 1 to share 1, …, then again from the start), and the computer scans
only the shares `Q` that belong to it: the shares of different computers never overlap and together they cover the whole range, without
the computers communicating. The short block at the end of the range, if any, is counted exactly.

```
computer A:  pzsolve hunt -p 71 -s 5f3a…(64 digits) --part 0/2
computer B:  pzsolve hunt -p 71 -s 5f3a…(same)      --part 1/2
```
* **The same on all**: puzzle or range, seed (`-s` or `--seed-file`: 64 hexadecimal digits or any text you choose; a new campaign with
  `--part` is refused without it, since each computer would draw a seed of its own and their shares would overlap and leave blocks that nobody
  scans) and `--chunk-bits` (without it the block size depends only on the range and on the number of shares, so it is the same on
  computers that run the same version). **Different**: the shares.
* **The split id**: at every start the log says `part Q/T, split id XXXXXXXX (every computer of the split must show this id)`, and
  `report.txt` and `where` say it too. It is a hash of what
  the computers must share: the seed, the target, the range, `--step`, `--chunk-bits` and the number of shares (not the shares, nor the seed
  itself). Every computer of the split must show the same id: one that shows another has another seed or another block size, and its shares do
  not fit with the others; stop it and start its campaign again with the right options and another name (`-c`).
* **Computers of different speeds**: give more shares to the faster one. With `pzsolve split 800M 120M` you get the proportional division
  (here `0-86/100` and `87-99/100`); `--part 0-86/100` is the same as `0,1,2,…,86/100`. One share per computer is enough if they are equal.
* **The part belongs to the campaign**: it is decided at creation and does not change (a different `--part` on an existing campaign is refused, use `-c` for
  another one) and resuming without `--part` it stays the same. The state file remembers it too, so a state
  of another share cannot be loaded by mistake. To let another computer continue a part, just copy the campaign folder.
* **What you see**: the progress is that of *your* part (at 100 % you have finished your shares, not the range). The chances are
  those of the whole range and count only the work of this computer; a time beyond its part is "n/a" (alone it does not get there).
  `where` tells whether a key falls in your part.
* **If a computer stops**, its shares stay stopped: restart its campaign or copy it elsewhere. **When the part ends** the
  program says so and stops; the key, if it is not there, is in one of the other shares.
* Linear search only. The kangaroo has `--node` and `merge` (section 8.1); BSGS cannot be split.
* At least as many blocks as shares are needed (a smaller `--chunk-bits` if the range is short).

## 9. Troubleshooting

### 9.1 First of all: `pzsolve doctor`

It checks in one page the program, the system, the CPU (quick check of every engine with a known
key), the GPUs (opening the device and a bit-by-bit comparison with the CPU), the saved tuning and profile, the campaigns of the folder
(stopped or running, last save, suspensions suffered), disk space and atomic writing, and the `PZ_*` variables.
Lines marked `[XX]` are errors, `[!!]` warnings. `pzsolve selftest` runs the whole self-test; `-d DIR` gives the folder of the campaigns.

### 9.2 Sleep and hibernation

If the computer goes to sleep or hibernates while a campaign is running:
* the program notices the jump in time (the panel does not freeze nor show absurd speeds), does not count the suspended time either in the times
  or in the speeds, writes `system suspension detected (about … without computing): not counted in times and speeds; saving the state` in the
  log and saves the state at once;
* if after waking up the driver has reset the GPU and a launch fails, the GPU is reopened, checked again with the same self-test as at startup
  and put back to work (`GPU[0]: device resumed (…)`; the walkers of the kangaroo on the GPU start from new positions: the path of each since
  its last distinguished point is lost, the points already found are safe). The launches that follow a failure are a quarter of the size they were (a card shared
  with a game or the desktop can be slowed down so much that a launch runs past the 2 s of the watchdog of the system, and would fail again), and grow back
  by themselves; the log says the new size. The wait before a new attempt (up to 30 s) ends at once on Ctrl-C. The GPU is excluded after more than 3
  failures in a row, or more than 40 in all (ten minutes of good launches after a failure reset that count, so that a laptop that sleeps every night
  keeps its card);
* `hunt --keep-awake` prevents Windows (and macOS, through `caffeinate`) from going to sleep while the campaign runs (sleep becomes possible again at the end). On Linux: `systemd-inhibit`.
* `hunt --stop-with-input` stops the campaign as a Ctrl-C does (the state is saved) when standard input ends, and the log says
  `standard input ended: stopping (--stop-with-input)`. It is for a program that starts pzsolve: it gives pzsolve a pipe it never
  writes, and when that program ends, also killed or crashed, the pipe closes and pzsolve ends with it instead of searching on alone
  (`pzpeer run` does so).

The state on disk is never at risk: every write is atomic and the checkpoint is every 60 s. The walkers of a kangaroo are saved in
`herd.bin` when the campaign stops (Ctrl-C, `kill`, the closing of the terminal, the end of the input of `--stop-with-input`), and the next
run goes on from where they stood, also after starts that ended before their walkers moved (no compute device, an interrupted GPU
self-test). A run that ends without stopping (a crash, `kill -9`, a power cut, a battery that runs out during the sleep, a second Ctrl-C)
saves none; nor does a GPU whose device failed and was not recovered before the stop, even when the stop saves the other walkers (a
device that is recovered starts a new herd, above, and saves that one). The next run starts those walkers anew, and their steps since
their last distinguished points are lost, about `walkers × 2^dp-bits` (ALGORITHMS.md section 4.7).

### 9.3 Symptoms

| Symptom | Probable cause |
|---------|----------------|
| `the campaign in … is already running` | another process is using the folder: stop it or use another name (`-c`) |
| `the existing campaign uses mode …` / `--range does not match the keys of the existing campaign` / `the given seed does not match the one of the existing campaign` | you changed, when resuming, a parameter that defines the campaign: remove it (the campaign resumes as it was) or use another name with `-c` |
| `final state save FAILED` | disk full or folder not writable: free some space and run again (the previous checkpoint is intact) |
| `main checkpoint unusable` / `no usable checkpoint` | `state.dat` is damaged: `state.dat.bak` is tried; if that is damaged too, remove both (the search starts over) |
| `the checkpoint belongs to a different split between computers` / `the checkpoint was written by a campaign with another seed` (followed by `the state … is intact but belongs to another campaign, another seed or another part of the range`) | the state is intact but belongs to another `--part`, another seed or another campaign: do not touch it, use the right campaign or another name with `-c` |
| `file … does not belong to this campaign` (`hunt`), `not a log of this campaign` (`merge`) | a `dp.bin` of another range or public key: for `hunt`, move it away |
| `file … was written with another jump table (id …, this campaign: …)` | `dp.bin` of the same range written with another seed (or the setup of another computer): move it away to start the distinguished points again |
| `file … was written by a newer version of pzsolve` | the `dp.bin` of the campaign comes from a later version: it is left as it is; use that version |
| `the BSGS table needs … but only … of RAM are available` | too little RAM for the table of the campaign: free some memory, or start another campaign (`-c`) with a smaller `--bsgs-entries` or with `-m kangaroo` |
| `table … is not usable: …` / `table header corrupted` | a `--table` file that was cut, or is not a table of this version: delete it, it is built again |
| `self-test failed, device excluded` | faulty driver or wrong kernel compiler: update the driver; for an NVIDIA card the program also tries OpenCL; report the case |
| `CUDA: the driver is too old for this PTX` | update the NVIDIA driver (525 or later), or set `PZ_GPU_API=opencl` |
| `CUDA driver not found` (in `devices`) | normal without an NVIDIA card; with an NVIDIA card, reinstall the graphics driver |
| `PZ_ISA=…: the CPU does not support this instruction set` | remove the variable `PZ_ISA` (the program chooses), or set `PZ_ISA=baseline` |
| `NAME=TEXT ignored (…)` | an environment variable has a value the program cannot use and is ignored: correct or remove it (section 7.10) |
| `distinguished-point table full (RAM limit): halving the density of stored points` | not an error: where the memory sets dp-bits it happens in about one run in five with a `--mem` that is a power of two in GiB, more often with other limits (ALGORITHMS.md section 4.4). The search goes on and sees the collision a little later; a larger `--mem` helps only if the RAM is there |
| very low speed | check `devices` (how many lanes/GPUs are used) and that no other process is running |
| slow first BSGS run | the freshly allocated RAM is "touched" for the first time (on some virtual machines this costs seconds per GiB) |

## 10. Windows

`pzsolve.exe` (from the Windows archive of the release) is a 64-bit static executable for Windows 10/11: it uses only system DLLs and needs no installation. It is used from
**PowerShell** or the Command Prompt, with the same commands and options as on Linux (`.\pzsolve.exe hunt -p 71`, etc.). Double-clicking
shows the help and waits for Enter.

* **Folders**: campaigns go in `campaigns\` in the folder from which you launch the command (or in the one given with `-d`); paths
  with spaces in quotation marks work too (`-d "D:\My campaigns"`). Text files (`report.txt`, `status.json`, ...) open with
  Notepad.
* **Stopping**: Ctrl-C (or Ctrl-Break) saves and exits. So does **closing the window**, logging off or shutting down the PC: Windows grants
  a few seconds and the program uses them to save the state (at most the last minute of work may be lost).
* **Long sessions**: leave the PowerShell window open; the panel updates in place (Windows Terminal or the console of
  Windows 10 1607+). To keep the PC from going to sleep overnight: Settings → System → Power (or use `--keep-awake`, section 9.2).
  On laptops keep the charger connected and the "Best performance" mode.
* **Memory**: the limits are computed on the available RAM reported by Windows (as on Linux: BSGS at most 70 %, kangaroo 40 %,
  adjustable with `--mem GiB`). Windows must be able to "commit" the memory: with the paging file disabled or small, a very large BSGS
  table may be refused (the program says so); leave the paging file managed by the system.
* **Large pages** (optional, useful only for BSGS with tables ≥ 1 GiB): they need the "Lock pages in memory" right
  (`secpol.msc` → Local Policies → User Rights Assignment → *Lock pages in memory*: add your user, then log out and
  back in) and PowerShell started as administrator. Without them the program uses normal pages; `PZ_NO_LARGE_PAGES=1` disables them.
* **Antivirus**: a program that uses all the CPU for a long time may look suspicious to some antivirus programs. The source code is in the repository and
  `SHA256SUMS` lets you verify that the exe is the published one; if Windows Defender blocks it you can add an exclusion
  for the folder.
* **Building it yourself**: from Linux with MinGW-w64, `make windows` (result in `build/win/pzsolve.exe`); `make wintest` runs the
  tests of the exe under Wine.

## 11. Encrypting the key (rented computers)

If you run pzsolve on a computer that someone else controls, the key must not be readable by whoever uses that computer after you, or reads its disks, its
backups, its logs, the screen or the scrollback. With `--encrypt-pubkey` (or `--encrypt-password`) the program **encrypts the key to a public key at the
moment it finds it**, and only the ciphertext is shown and saved: a single line `PZENC1:...` that is safe to copy, mail or post anywhere. At home you decrypt
it with the secret that matches the public key. Read the threat model below before you rely on it: it protects the key from what is left behind, not from
someone who controls the machine while it runs.

### 11.1 The workflow

1. **At home, on a computer you trust**: make the public key.

   ```
   pzsolve encrypt-keygen
   ```

   It asks for a password twice (nothing is shown while you type), makes the secret key from it and prints the **public key** (66 hexadecimal digits) and its
   key id (8 digits). Nothing is written to disk. Write the password down on paper, in a place that is not the rented computer. With
   `pzsolve encrypt-keygen --random` there is no password: it prints a random private key (64 digits) as well, which you must store like a secret
   (a password manager, a printed sheet): `decrypt-key --raw-key` reads it.

2. **On the rented computer**: start the campaign with the public key, and with a command that sends you the result.

   ```
   pzsolve hunt -p 71 --encrypt-pubkey 03a1...e9 --on-found 'printf "puzzle %s address %s\n%s\n" "$PZ_FOUND_PUZZLE" "$PZ_FOUND_ADDRESS" "$PZ_FOUND_SEALED" | mail -s "pzsolve found a key" me@example.com'

   ```

   The public key is stored in `campaign.conf`, so resuming the campaign (`hunt -p 71`) encrypts to the same key without repeating the option; a different key is
   refused (the campaign cannot be switched silently). A campaign started without a key can be given one when it is resumed: the key was not found yet.
   `merge` takes the same options. The program turns core dumps off (Linux, macOS), checks that it can encrypt, and says at the start of the session, in the
   log, `the key will be encrypted to the public key with id XXXXXXXX`: compare that id with the one `encrypt-keygen` printed.

3. **When the key is found**, the box on the screen and `FOUND.txt` carry the line `PZENC1:...` and the data that is public anyway (address,
   puzzle, campaign, version, the key id), and **neither the private key nor its public key** (for a puzzle known by its address only, the public key and the
   range would let anyone find the key with a kangaroo in minutes). `--on-found` has run your command once, without waiting for it to delay the search: see 11.3. The
   folder of the campaign then holds `FOUND.txt` and `campaign.conf` without its seed, and nothing else (11.5).

4. **Bring the result home**: copy `FOUND.txt`, or the mail you got.

5. **At home**:

   ```
   pzsolve decrypt-key FOUND.txt
   ```

   It shows the key id that the line was encrypted to, asks for the password (nothing is shown while you type), checks that it is the right one **before**
   it tries anything ("encrypted to the public key with id A, but this password gives id B: wrong password"), and decrypts. A line is self-contained: it opens with
   the secret alone, so a line copied out of a mail is enough, with no address or puzzle next to it. It opens one line per run: in a text with several, the
   first one (and it says so). The command always prints the key in hexadecimal and as a WIF, and
   the two addresses of that key (P2PKH and P2WPKH). Then, if the text has an `address:` line (`FOUND.txt` does) or you give `--address ADDRESS`, it compares the
   key with that address and prints `check: OK` or `check: MISMATCH` (and exits with 1); with no address it says `address not checked: no 'address:' line and no --address`
   and exits with 0. Check by eye, or with `--address`, that the address is the one you were hunting: a line can be made by anyone who knows the public key, so only
   the address check proves that the key is the right one. The exit status is 0 when the key was recovered (and matches the address, if there was one); 1 when the secret
   does not open the line or the address does not match; 2 when the input is not usable (no line, a damaged copy). A line cut or mistyped when it was copied is
   recognized from the four check characters inside it, before any password is asked. A text pasted on the standard input (end it with Ctrl-D) works too, and then
   the password is asked on the terminal.

   The line stays valid for ever: keep it, with the password, until the funds are moved. **If the password or the private key is lost, the key is lost**: there is no
   other way to open it.

### 11.2 Test it before every rental

A mistake in the public key, the command line or the mail command is found only when the key is found, and then it is too late. On a **solved** puzzle the search
ends in seconds, so the whole path can be rehearsed. Do it at home and again on the rented computer, with the same binary and the same command line apart from
the puzzle:

```
pzsolve hunt -p 30 --encrypt-pubkey PUBKEY -c rehearsal --on-found "YOUR MAIL OR UPLOAD COMMAND"
pzsolve decrypt-key campaigns/rehearsal/FOUND.txt
pzsolve puzzle 30                       # its key is public: it must be the one decrypt-key printed
```

Check that: the box and `FOUND.txt` show a `PZENC1:` line and no key (search them for the key shown by `pzsolve puzzle 30`); your command ran and what it sent
reached you (the line `--on-found: the command ended with exit status 0` on the terminal says how it ended); `decrypt-key` gives the key of the puzzle and `check: OK`. Then delete the rehearsal campaign and start the real one.

### 11.3 The options

* `--encrypt-pubkey HEX`: the public key, 66 digits (compressed) or 130 (uncompressed). It is checked at the start; an invalid one stops the command before
  anything is created: the program **never** falls back to showing the key. It applies to every mode (linear, kangaroo, BSGS) and to `merge`. A private key given by
  mistake is not a point and is refused.
* `--encrypt-password`: instead of the public key, type the password on this computer (hidden, twice) and the public key is made from it, exactly as
  `encrypt-keygen` does; the program prints the key id and the public key so that you can compare them with the output of `encrypt-keygen` run on a computer you
  trust. Only the public key is stored. A resumed campaign that already has its key does not ask again. **Use this only on a machine you trust while you
  type:** whatever sees the keyboard, the terminal or the memory of the program at that moment can capture the password and then open the encrypted key. It
  protects what happens after the first step (the machine left alone, its files, its backups, its disk when it is returned), not a hostile machine from the
  start. The safer way is `encrypt-keygen` at home and `--encrypt-pubkey`. The password buffers are locked in memory when the system allows it and wiped as soon
  as the public key is made. Without a terminal (a script) the password is one line of the standard input. Giving both options is an error.
* `--on-found "COMMAND"`: after `FOUND.txt` is written, the command is run once with `/bin/sh -c` (on Windows `cmd.exe /c`), in a thread of its own: it does not
  delay the stop of the search or the box, and the program ends when the command has (at most 120 seconds, then it is stopped). Its exit status, or the timeout, is
  written to the log (on the terminal alone when the campaign encrypts: its log is deleted at the find). Its environment has `PZ_FOUND_SEALED` (the `PZENC1:` line, empty when the campaign does not encrypt), `PZ_FOUND_ADDRESS`, `PZ_FOUND_PUZZLE`
  (0 for none), `PZ_FOUND_CAMPAIGN` and `PZ_FOUND_FILE` (the path of `FOUND.txt`); **never the key**. The address and the puzzle are useful in the text of a mail, but the
  line alone is enough to open the key. Without encryption the command can read `FOUND.txt`, which
  holds the key in plain. The command is not stored in `campaign.conf` and never read from a file: give it again when you resume. The line is safe to send
  anywhere, so on a rented computer this is the way to be sure to receive the result, even if the computer is reclaimed at the moment the key is found. Do not
  put a secret (a password, a token) in the command: the command line of a process can be read by other users of the computer.
* The password is never accepted as an argument (it would reach the shell history and the list of processes): it is read with the echo off, from the terminal
  (the terminal is put back on every way out, Ctrl-C included); when the standard input is not a terminal it is one line of it.

### 11.4 The password

Everything rests on the password: the construction is public, and anyone who sees the public key (the owner of the rented computer sees it on the command line
and in `campaign.conf`) can test passwords against it **offline**, with no limit, on their own computers, for as long as they like. Each test costs them
about a second and 256 MiB of memory on an ordinary CPU (scrypt with N = 2^18, r = 8, p = 1), which slows them down, but not enough to save a weak password.
The program warns when the password has fewer than 12 characters.

| Password | Bits of entropy | Time to try them all at a million tests per second |
|----------|-----------------|-----------------------------------------------------|
| a word, a name, a date | under 30 | seconds to minutes |
| 8 characters, chosen by you | 30 to 40 | minutes to days |
| 8 random characters (letters, digits, symbols) | 52 | 140 years |
| 12 random characters | 79 | 2 times 10^10 years |
| **7 random words** (Diceware, list of 7776 words) | 90 | 4 times 10^13 years |
| **20 random characters** | 130 | much more than the age of the universe |

"Random" means drawn by dice or by a program, not thought up. A million tests per second is more than a large cluster achieves against this cost; the table
is a scale, not a promise. Use 7 or more random words or 20 or more random characters. The password is used as typed (the bytes of your terminal, UTF-8 for
accented letters): type it the same way each time, and test the decryption at home with the real password right after `encrypt-keygen`.

### 11.5 Threat model: what this protects and what it does not

**Protected**: anyone who, after your session, reads the files of the campaign, the screen or its scrollback, the log, a backup or a shared or network disk.
Also the people who read `FOUND.txt` or `log.txt` while the campaign runs.
On Linux and macOS the program turns core dumps off (`setrlimit`) and, on Linux, makes itself non-dumpable (`PR_SET_DUMPABLE`), so that a crash does not write
the memory to a file and another process of the same user cannot attach to it.

What says **where** the key is goes at the find. The state of a search (and the points of a kangaroo) say where it stood when it found the key, and the seed
gives the order of the blocks: together they give the key back in a moment, whatever protects `FOUND.txt`. The reports, `session.txt` and the log say how far
the search got, which with a copy of the seed is the place of the key too. So when an encrypting campaign finds the key, with `hunt` or with `merge`, the program replaces the seed in
`campaign.conf` with zeros, leaves it out of `FOUND.txt`, and deletes **every other file of the campaign folder**: the state and its copy, the points and the
walkers of a kangaroo, the near misses, the statistics, `session.txt`, `report.txt`, `status.json`, `log.txt`, and anything else that is there (keep nothing of
your own in the folder of a campaign: a `--table` file belongs elsewhere). `FOUND.txt` and `campaign.conf` without its seed are all that stays. A file that
cannot be deleted is named in an error on the terminal: delete it by hand. No last report is written and the panel leaves no last frame on the screen.
Afterwards `list` shows the campaign as `FOUND`, without progress or speed, `info` shows its configuration and says that it keeps nothing else, `where` says
that its visit order went with the seed, and `hunt` shows `FOUND.txt` (also when it is given the `-s` of the campaign, which there is no seed left to compare
with). The files go at the end of the session, once the search has stopped (a kangaroo on a GPU reads its walkers back first, which can take seconds): if the
program ends in between (a second Ctrl-C, `kill -9`, a power cut), the next `hunt` or `merge` of the campaign deletes them before it shows `FOUND.txt`. On
Windows a console that is closed at the find waits for the deletion, for the few seconds Windows allows. A key that could not be encrypted is written nowhere,
and then, as when `FOUND.txt` cannot be written, the campaign keeps its files, and its state does not count the place of the key as searched, so that a new
search finds the key again; its reports and `list` say `STOPPED`, not `FOUND`.
The folder of every campaign is its owner's alone (mode 0700; on Windows an access list of the user and the system only, which takes nothing from the folder
above, so the folder must be on a disk that has access lists, NTFS), so that other users of the machine read none of this while the search runs, and the files
of a campaign are never opened through a link (a folder copied from elsewhere could hold one that points at another file of the user).

**Not protected**:

* **The administrator of the machine (root), or the provider of a virtual machine, while the program runs.** The plain key exists in the memory of the program for the
  moment between the discovery and the end of the encryption (microseconds to milliseconds; the copy kept by the run is wiped at once, but the search code
  that found it holds copies of its own, on its stack, until they are overwritten), and whoever can read the memory of the process, or take a snapshot of a virtual
  machine, can read the key then. The same person can read the password you type for `--encrypt-password`.
* **A replaced binary.** Whoever controls the machine can replace `pzsolve` with a program that sends them the key, or change the public key on the command
  line to their own: then the line you receive opens for them, not for you (`decrypt-key` tells you the key id differs, but the key is already theirs). Upload the
  binary yourself, check its `SHA256SUMS` against the published one before you start it, compare the key id in the first lines of the log with the one of
  `encrypt-keygen`, and understand that you cannot prove that what runs is what you uploaded. Rent from someone you can hold to account.
* **Windows**: the program cannot forbid a crash dump from user code, so the memory of the process may end up in a dump if the system is set to write
  dumps (Windows Error Reporting); the message at the start says so. The password and scrypt buffers are locked in memory (`VirtualLock`) when the system allows it.
* **Swap**: the memory of the program can be written to a swap file or a hibernation file by the system. The password buffers and the key-derivation memory are locked
  in RAM when the limits of the system allow it (usually not for the 256 MiB of scrypt without privileges); the plain key is too short-lived to be likely to reach
  swap, but nothing here guarantees it. Use encrypted swap, or none.
* **What a disk keeps of deleted files.** The files are deleted, not overwritten (on an SSD or a file system that copies on write an overwrite
  proves nothing): until the disk uses their blocks again, whoever reads the disk itself, or an image of it, may still find the seed and the state. Use an
  encrypted disk on a machine whose disk you give back.
* **A machine lost at the find.** Between the find and the deletion (seconds) the folder still has what leads to the key (the seed, the state, the points):
  a computer that is taken back, or loses its power, at that moment keeps it until a `hunt` or `merge` of the campaign runs on it.
* **Another copy of the seed.** A copy of the folder made before the find holds it, so does every other computer of a `--part` split (they all need it), and a
  seed given with `-s` is in the history of the shell and, while the program runs, in the list of processes (`--seed-file` keeps it out of both): with a
  copy of what the program wrote while the search ran (a backup of the folder, the progress lines of a run in log mode on a terminal or redirected to a file),
  it leads to the block of the key. Make no backup or snapshot of the folder of an encrypting campaign on a
  machine you do not trust, and split a search only among machines you trust alike. A seed that is a text must be hard to guess: the seed id and the split
  id, which the reports show, let anyone check a guess.
* **A weak password**, as in 11.4; a keylogger or a modified terminal, which see the password as you type.
* **The metadata**: the address, the puzzle, the time and the campaign name stay in the clear (they are public by nature).

If you do not trust the machine at all, do not run the search on it with a key that matters; if you can, prefer a puzzle where the cost of a leak is acceptable.
