# Versioning and releases

## Rules

* Version numbers are **MAJOR.MINOR.PATCH** ([Semantic Versioning](https://semver.org/)). The single source is the `VERSION` file.
  * **PATCH**: bug fixes, optimizations, documentation.
  * **MINOR**: new features (options, engines, commands, file formats). Before 2.0 a MINOR may also remove options and file formats.
  * **MAJOR**: incompatible changes to the campaign files that existing campaigns cannot survive.
* Whatever a release removes or stops reading (an option, an environment variable, a file format, a way of resuming) is listed in the
  "Removed" section of its `CHANGELOG.md` entry, with what to do instead.
* Every release has an annotated git tag `vX.Y.Z` and an entry in `CHANGELOG.md`.
* The campaign files have their own format numbers (`format=` in `campaign.conf`, `PZSCHED n`, `PZDPn`, `PZBSGSnn`): the program
  refuses a format it does not know instead of misreading it. `campaign.conf` also records the version that created the campaign
  (`created_with`) and, when it has a line that an older version would ignore, the oldest version that may resume it (`requires=`).
* The three programs, pzsolve, pzpeer and pzsign, have one version: `pzsolve version` (and `pzpeer version`, `pzsign version`)
  prints it, with the source commit the binary was built from.
* Only the release of a version reports `X.Y.Z` alone. Any other build is a **test build** and reports `X.Y.Z-test.COMMIT` (for example
  `1.22.0-test.7bc52d6`): `make` of a commit that is not tagged `vX.Y.Z`, and a manual run of the release workflow without "publish",
  whose archives are named with it. `make -s print-version` prints what a build would report; outside a git checkout, as in a source
  archive, it is `X.Y.Z`. pzsolve keeps its GPU tuning (`gpu_tune.txt`) and its machine profile (`machine_profile.txt`) under the
  version it reports, so a test build measures for itself and shares them neither with the release nor with a build of another
  commit. Where a version is compared as a number (`requires=`) only the three numbers count: a test build is its `X.Y.Z` there.
* Until 2.0 the file formats, the protocol and the options of pzpeer and pzsign may change in a MINOR release. Campaign files written
  by a released pzsolve keep working, or the change is in the table at the end.

## Changelog discipline

`CHANGELOG.md` follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/).

* Each release has a section `## [X.Y.Z] — YYYY-MM-DD`, newest first; while a version is in development its section is
  `## [X.Y.Z] — unreleased`. The release script refuses to release a version that has no section.
* The section says what the version is for someone who has the release before it, under the headings Added, Changed, Removed, Fixed
  (bugs that release has) and Security (weaknesses that release has). A thing that was added and then changed before the release has
  one entry, which says what it does now; internal refactors have one line at most.
* Anything that affects existing users goes in: renamed or removed options, changes to the log lines or the output files, any change
  to the campaign file formats (and whether old campaigns still resume).
* Say what was measured and what was not. Performance claims that rest on a model, an estimate or a simulated device are marked as
  such, with the machine and the numbers when they were measured.
* An entry is a few lines: what changed for the user, with the measured effect and its machine in a few words. The measurements and
  the reasoning belong in `RESEARCH.md` or `ALGORITHMS.md`, and what stays open in [`TODO.md`](TODO.md).

## Where things are

```
VERSION                   current version
CHANGELOG.md              history of the changes
tools/release.sh          release script: checks, bumps VERSION, verifies, tags
tools/package_release.sh  builds the Linux and Windows packages locally; --pack packs the programs of a build folder
tools/verify.sh           the full verification run by the release script
tools/check_binary.sh     the checks of a program about to be shipped: the glibc ceiling on Linux, the DLLs on Windows
tools/check_docs.sh       the links of every document
tools/ci_apt_install.sh   installs the packages of the workflows (MinGW-w64, QEMU) with a time limit per try and retries
.github/workflows/        ci.yml (every push and pull request), release.yml (the release), mainnet.yml (the public Electrum
                          servers and the BitTorrent DHT: weekly, by hand, and at each change of that code)
GitHub Releases           the archives of every published version, with SHA256SUMS
```

The repository keeps no binaries in git: those of each version are release assets on GitHub.

Every archive holds the three programs, `pzsolve`, `pzpeer` and `pzsign` (kept in one folder: pzpeer runs the two others), with
`README.md`, `LICENSE`, `NOTICE`, `CHANGELOG.md`, the user documents (`docs/USAGE.md`, `docs/RENTED.md`, `docs/ALGORITHMS.md`,
`docs/PZPEER.md`, `docs/NETWORK.md`, `docs/img`), `BUILD-INFO.txt` and `licenses/` for the code that pzpeer and pzsign hold besides the project's (libsecp256k1, cb-mpc,
OpenSSL: `signer/openssl-LICENSE.txt` is the license of the OpenSSL version that `signer/openssl.sh` builds, to take again with a
new version).

The Makefile always builds with `-g`, so that the binaries in `build/` can be used with gdb, Valgrind and the sanitizers. The programs
in the archives are stripped copies: `tools/package_release.sh` strips them and stops if a stripped copy no longer starts (a
missing strip tool only warns). The Linux package is built on Ubuntu 22.04: pzpeer, pzsign and the OpenSSL and libgcc they hold
take the glibc symbols of the machine that builds them, and the package must need no glibc newer than 2.34.

## How to release

1. Develop and commit the changes. When a puzzle was solved since the last release, update the database first
   ([`data/README.md`](../data/README.md), "Updating the database").
2. Decide the new number by the rules above, give the section of the version in `CHANGELOG.md` its number and its date
   (`## [X.Y.Z] — YYYY-MM-DD`), and commit.
3. Run `tools/release.sh X.Y.Z`. The script:
   * checks that the version is of the form `X.Y.Z` and greater than the current one, that the git tree is clean, that the section
     exists in `CHANGELOG.md` and that the tag does not exist yet;
   * updates `VERSION` and commits;
   * runs `tools/verify.sh quick` (below; `VERIFY_MODE=full` for the complete end-to-end test) and stops when a check fails (the
     commit is not tagged yet, so the build it tests reports `X.Y.Z-test.COMMIT`);
   * creates the annotated tag `vX.Y.Z` on the resulting commit.

   It never builds binaries and never pushes. Without an argument it releases the version already written in `VERSION`. The
   optional environment variable `COMMIT_TRAILERS` adds lines (for example `Signed-off-by: …`) to the message of its commit.
4. Push the commit, `git push origin <branch>`, and wait for its CI to pass.
5. Push the tag: `git push origin vX.Y.Z`. **The CI of the released commit must be green, and the workflow enforces it**: a release
   run (a tag push, or a manual run with "publish") starts with a job that looks up the runs of `ci.yml` for the exact commit and
   fails, before anything is built, when there is none, when the last one has not finished or when none passed. (The command the
   script prints, with `--follow-tags`, pushes the commit and the tag together: the release run then starts before the CI has
   finished and fails at that job; run it again when the CI is green.) A commit that changes only documents does not start the CI by
   itself (`ci.yml` ignores them): run the CI workflow by hand on it (Actions tab, "CI", "Run workflow"), or release a commit the CI
   did run on.
6. The tag starts the release workflow. It builds the three programs for every supported platform (Linux x86-64 and arm64, macOS
   Apple Silicon and Intel, Windows x86-64), runs the self-tests of pzsolve and pzsign and checks the versions they report, checks the
   Linux programs (no glibc symbol newer than 2.34) and the Windows ones (system DLLs only) with `tools/check_binary.sh`, runs the
   Windows package on a Windows machine, and publishes the five archives with `SHA256SUMS` as a GitHub Release for the tag. The
   macOS Intel programs are cross-compiled on the Apple Silicon runner (`make MACOS_ARCH=x86_64`) and self-tested under Rosetta: a
   runner without it fails the job, since an untested program is not published. When the workflow has finished, open the release
   page and check that every archive and the checksum file are present.

The workflow can also be run by hand (Actions tab, "Run workflow"). Without "publish" it only builds the archives and keeps them as
artifacts of the run: a test build, which is not gated on the CI. With "publish" it creates the tag on the selected commit and a
**draft** release (untick "draft" to publish at once). Releases of one version are made one at a time, and a run refuses to create or
replace the files of a release whose tag points to another commit than the one it built. To replace the files of a release on
purpose, for example after a failed upload, run the workflow by hand from the tagged commit; the input "replace" is needed only when
the selected commit is another one, and then the tag and the release notes stay as they are.

## Before every release

`tools/verify.sh` (run by `tools/release.sh`) runs the checks below in independent sections (the table `SECTIONS` of the script),
as many at a time as the machine has processors (`-j N` to choose). The output of a section is printed whole when it ends, and
the exit status is not zero when anything failed. `verify.sh quick` takes about 15 minutes on a 4-core machine. The checks:

0. the puzzle database against the independent implementation (`tools/gen_puzzles.py --check`), and the links of the documents
   (`tools/check_docs.sh`);
1. a build from scratch and `make test` (unit tests and the built-in self-test), the examples and tests of the library, also
   unoptimized (`-O0`) and as C++, and the version a build reports;
2. what needs a particular machine: `tools/check_binary.sh` on the Linux binary; the AVX-512 IFMA engine (run by the CPU if it
   can, under Intel SDE when `PZ_SDE` is set, else with the emulation of `tools/ifma_emul.h`); the CUDA path with a simulated
   driver (self-test, `bench`, the machine profile, `PZ_PRIO_GPU`, two devices, a resume after an error injected into a launch);
   the panel, `doctor`, a suspension (a frozen process), several computers (kangaroo `merge` and linear `--part`), `--limit`;
3. `tests/e2e.sh`, real campaigns on small puzzles (`verify.sh quick`, or `E2E_QUICK=1`, runs the short version);
4. **AddressSanitizer and UndefinedBehaviorSanitizer** (with `float-cast-overflow`): the self-test, the unit tests (those on
   corrupt files and corrupt kernel streams among them), linear, BSGS and kangaroo campaigns, and the GPU paths;
5. **ThreadSanitizer**: linear, BSGS and kangaroo campaigns and an interruption with Ctrl-C;
6. **Valgrind** (memcheck with full leak checking) on a linear, a BSGS and a kangaroo campaign, on the portable code (Valgrind does
   not know AVX-512 and ADX);
7. the **aarch64** build, cross-compiled and run under QEMU (the NEON and SHA-256 code of the library and of the engines);
8. the **Windows** programs (static MinGW-w64) under Wine: `check_binary.sh windows` on `pzsolve.exe` and `pzpeer.exe`, the unit
   tests of both, the self-test and campaigns of pzsolve with the simulated driver as `nvcuda.dll`, and three `pzpeer.exe` nodes
   that find each other;
9. **pzpeer and pzsign** on this machine: the unit tests of `src/peer` (`make peer-test`) and, where `make signer` was run
   before (it builds OpenSSL into `build/openssl`, which `verify.sh` keeps), the self-test of pzsign, two sessions of it, and the
   two-party signing in the tests of pzpeer.

A step whose tools are not installed (Valgrind, QEMU, MinGW-w64, Wine, an OpenCL device) is skipped with a message. If the machine
has a GPU (CUDA or OpenCL), also run `pzsolve selftest` and `pzsolve bench` and check that the GPU self-test passes.

**The CI tests pzpeer and pzsign further than `verify.sh`**: one more reason why a release needs a green CI. Besides the build and
the self-test of pzsolve on the five platforms and its unit tests, `ci.yml` runs `make peer-test` with the real pzsign, the unit
tests of pzpeer and its fuzzer under ASAN, UBSAN and TSAN, pzsign under TSAN, and on a Bitcoin Core in regtest the session of two
homes, the whole network with a bitcoind and with the light chain, `pzpeer sweep` and the shared linear search
(`tests/peer/e2e_*.sh`); also `tools/check_binary.sh`, `tools/gen_puzzles.py --check`, `tools/check_docs.sh` and `make test-shani`
(the SHA-extension code under QEMU).

Two checks that no workflow gates a release on:

* **The PTX modules.** That the committed modules (`src/kernels/ptx/`) are what the kernels (`src/kernels/*.cl`) generate is checked
  by `verify.sh` only when `PZ_NVRTC` is the path of `libnvrtc.so.12` (NVRTC 12.0 from pip,
  `pip download nvidia-cuda-nvrtc-cu12==12.0.140`; it runs `python3 -I tools/gen_ptx.py --nvrtc "$PZ_NVRTC" --check`, about a
  minute). For a release that changed a kernel, run `PZ_NVRTC=/path/to/libnvrtc.so.12 tools/release.sh X.Y.Z`, or `verify.sh` by
  itself, so that a stale module cannot ship.
* **The public Electrum servers and the BitTorrent DHT.** `mainnet.yml` runs weekly, by hand, and at each change of that code.
  `tests/peer/mainnet.sh`, on Linux, macOS and Windows: the block headers fetched, the coins of puzzles 140 and 71 proven, a sweep
  built, nothing sent. `tests/peer/meet_mainnet.sh`, on Linux and macOS: two nodes that look for each other's address in the
  BitTorrent DHT. Its result depends on servers this project does not run, so it is apart from the CI: look at its last run before
  a release.

## Compatibility of the files between versions

The public versions start at 1.8.0.

| Version | What changes |
|---------|--------------|
| 1.9.1 | a `dp.bin` of 1.8.x and 1.9.0 written with fewer than 256 walkers (small ranges; `PZDP1` to `PZDP3`) cannot be used: up to 1.23.4 `hunt` set it aside and started a new one, from 1.24.0 it refuses it (move the file away); `merge` refuses it. Other campaigns resume. `--no-progress` is gone (use `--ui log`) |
| 1.11.0 | BSGS tables are saved as `PZBSGS02`, which earlier versions cannot read. The Italian spellings of the options are gone: use those of `--help` |
| 1.12.0 | a new `dp.bin` is `PZDP5` (with the jump table id in its header), which earlier versions cannot read; a `PZDP4` file of 1.9.1 to 1.11.0 is read and continued as it is. `--limit 100` is refused (it meant no limit: leave `--limit` out) |
| 1.14.0 | BSGS tables are saved as `PZBSGS03` (4-byte cells), which 1.13.0 and earlier cannot read |
| 1.21.0 | `campaign.conf` may have `encrypt_pubkey=`. An earlier version ignores the line and would write the key in plain: do not resume an encrypting campaign with one (`requires=` cannot stop it: those versions do not read that line either) |
| 1.24.0 | BSGS tables of 1.13.0 and earlier (`PZBSGS01`, `PZBSGS02`) are refused: delete the file, and the next run builds the table again as `PZBSGS03`, in half the RAM. A campaign with `--step`, or of the shared network, has `requires=1.24.0` |

To continue a campaign with a specific version, use the binary of that version from the GitHub Releases page, or build the tag
`vX.Y.Z` from source.
