# Security

## Reporting a weakness

Write to leonardo@boulayo.it, not in a public issue, when what you found could cost someone a key, a prize or a secret: a way to
steal a key or learn a piece of one, to send a payout elsewhere, to make an engine miss keys, to lose a found key, to leave a seed
or a key behind, or to stop a real coincidence at little cost. Say which program and version (`pzsolve version`, `pzpeer version`),
what the attacker needs, and how to reproduce it. Everything else is a bug: open an issue.

Fixes go into the next release, and only the latest release is supported. Its archives come with `SHA256SUMS`: check what you
download ([docs/RENTED.md](docs/RENTED.md) starts there).

## What the programs promise

- **pzsolve**, a campaign that encrypts the key it finds: [docs/USAGE.md](docs/USAGE.md), section 11.5, says what that protects and
  what it does not.
- **pzpeer and pzsign**: [docs/NETWORK.md](docs/NETWORK.md) says what another node, a custodian, a partner and a chain server can
  and cannot do. They are new and have had no outside review, and no two homes on two different connections have yet paid a prize
  on the main chain: [docs/TODO.md](docs/TODO.md) lists what is still open.
