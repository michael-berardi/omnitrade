# Security Policy

## Threat Model

OmniTrade encrypts signal packs (`.pqs`) and vault profiles (`.pqv`) at rest using `libsodium`:

- **Key derivation**: Argon2id (`crypto_pwhash_ALG_ARGON2ID13`) with a 16-byte random salt per file and default `OPSLIMIT_MODERATE` / `MEMLIMIT_MODERATE` parameters stored in the container header.
- **Authenticated encryption**: `crypto_secretstream_xchacha20poly1305` in 64 KiB plaintext chunks with an authenticated `TAG_FINAL` marker on the last chunk.
- **Tamper detection**: Wrong passphrase, invalid magic header, bit flips, truncation (including at a chunk boundary), or trailing bytes fail authentication with a named error (`pack: wrong passphrase or corrupted file`).
- **Memory hygiene**: Decrypted pack plaintext is never written to disk. Derived keys, stream state, and raw plaintext buffers are wiped with `sodium_memzero` immediately after parsing.
- **API exposure**: `omnitrade serve` binds only to `127.0.0.1` and never returns signal expression definitions (`expr`) over HTTP. The desktop app (`OmniTrade`) links the engine in-process and opens no network ports.

### What This Does Not Protect Against

- **A compromised machine while unlocked**: Once a pack is decrypted, parsed signal definitions and evaluated series reside in process RAM. A local user with root or debugger privileges on the same host can inspect live process memory.
- **Local processes on `127.0.0.1`**: While `omnitrade serve` is running, any local process on the machine can query `http://127.0.0.1:<port>/api/*` (for example, evaluated signal series via `/api/series/<id>`). Use the desktop app if you want zero local listening sockets.
- **Weak passphrases**: Offline brute-force resistance depends on passphrase entropy in addition to Argon2id parameters.
- **Public market data**: CSV files under `data/prices/` and `data/series/` are stored in plaintext.

## Reporting a Vulnerability

Do not open a public GitHub issue for security vulnerabilities. Report them privately through **GitHub Private Vulnerability Reporting** (Security -> Advisories -> Report a vulnerability) on this repository.

Please include:
- A description of the issue and the affected component (`engine`, `app`, `web`, or `ingest`).
- Minimal steps to reproduce.
- Any suggested fix or mitigation, if you have one.
