# Contributing

Bug reports, benchmark results from your hardware, documentation fixes and patches are welcome. For anything larger than a small fix,
open an issue first so we can agree on the approach. A weakness that could cost someone a key or a prize does not go in a public
issue: see [SECURITY.md](SECURITY.md).

* **Tests.** `pzsolve selftest` and `make test` must pass; after a change to pzpeer also `make peer-test`, after one to pzsign
  `make signer-test`. New behavior needs a test, and a fix a test that fails without it.
* **Three systems.** The code builds without warnings on Linux, macOS and Windows (`make windows` cross-compiles pzsolve and pzpeer
  with MinGW-w64).
* **The full battery** is `tools/verify.sh` (`docs/RELEASING.md` lists what it runs): the sanitizers, Valgrind, a re-check of the
  puzzle database, the end-to-end tests, the aarch64 build under QEMU, the Windows programs under Wine, and the GPU code through a
  simulated CUDA driver (`tests/mock_cuda`). The CI adds pzpeer and pzsign under the sanitizers and a network on a Bitcoin Core in
  regtest.
* **Code.** C11 in the style of the code around it, with short comments in plain English that say why. Of two versions that do
  the same, the shorter and clearer one. pzsolve needs libc only; pzpeer adds the copy of libsecp256k1 in `lib/secp256k1`; pzsign
  is C++ on the copy of cb-mpc in `signer/vendor`.
* **Texts.** Everything is in English. A message says what happened and, when the user must act, what to do; on a terminal the
  program wraps it to 80 columns. Explanations belong in the documents.
* **Documents.** They say what the program does now, not how it got there. A change that a user sees gets an entry in the
  unreleased section of `CHANGELOG.md`, and what a change leaves open goes to `docs/TODO.md`. `tools/check_docs.sh` must pass: every
  relative link of every `.md` file resolves.
* One topic per pull request.
* Do not copy code you cannot license under the terms below, nor code from other puzzle tools unless its license allows it.

## License of contributions

pzsolve is released under `AGPL-3.0-or-later` and is also offered under a paid commercial license (see the README). So that both
are possible, by opening a pull request or sending a patch you confirm that you wrote the contribution, or have the right to submit
it, and you agree that:

1. it is licensed under `AGPL-3.0-or-later`, like the rest of the project; and
2. the maintainer may also license it under other terms, including proprietary ones.
