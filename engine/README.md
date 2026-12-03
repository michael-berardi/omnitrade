# OmniTrade engine (`omnitrade`)

C++17 quantitative research engine, CLI, and localhost HTTP server for OmniTrade.

## Dependencies

- C++17 compiler (Clang, GCC, or MSVC)
- CMake >= 3.16
- `libsodium` (discovered via `cmake/FindSodium.cmake`)
- Optional `OpenSSL` (used for HTTPS update checks; without OpenSSL the engine compiles in `disabled: no TLS` mode)
- Vendored MIT single-header libraries in `../third_party/` (`nlohmann/json`, `yhirose/cpp-httplib`; see `third_party/VENDORED.md`).

## Building

### macOS (Homebrew)
```bash
brew install cmake libsodium pkg-config
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

### Linux (Debian / Ubuntu)
```bash
sudo apt-get update && sudo apt-get install -y build-essential cmake pkg-config libsodium-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

### Windows (MSVC + vcpkg)
```powershell
vcpkg install libsodium:x64-windows
cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake"
cmake --build build --config Release -j
ctest --test-dir build -C Release --output-on-failure
```

The CLI binary is built at `build/engine/omnitrade` (or `build/engine/Release/pq.exe` on Windows).

## CLI Usage

Passphrase resolution order:
1. Environment variable `PQ_PASSPHRASE`
2. `--keyfile <path>` (file contents, trimmed)
3. Interactive terminal prompt with echo disabled

```bash
# Encrypt and verify signal packs (.pqs)
omnitrade pack encrypt signals.json packs/my-pack.pqs
omnitrade pack verify  packs/my-pack.pqs

# Encrypt and inspect vault profiles (.pqv; decrypt prints only with --stdout)
omnitrade vault encrypt profile.json vault/default.pqv
omnitrade vault decrypt vault/default.pqv --stdout

# Per-signal scan table
omnitrade scan --data data --pack packs/my-pack.pqs [--from YYYY-MM-DD] [--to YYYY-MM-DD] [--cost 1] [--json scan.json]

# Composite backtest
omnitrade backtest --data data --pack packs/my-pack.pqs [--signals id1,id2] [--mode long_bias] [--cost 1] [--from YYYY-MM-DD] [--to YYYY-MM-DD] [--train-frac 0.5] [--json bt.json]

# Trade book (calibrated confidence, edge bps, capacity, optimal sizing, profit by AUM)
omnitrade trades --data data --pack packs/my-pack.pqs [--from YYYY-MM-DD] [--to YYYY-MM-DD] [--cost 1] [--impact-k 1.0] [--horizon 1] [--aum 1e5,1e6,1e7,1e8,1e9] [--json trades.json]

# Walk-forward online learning (ewic | ridge | equal) with optional encrypted PQV1 profile save
omnitrade learn --data data --pack packs/my-pack.pqs [--method ewic|ridge|equal] [--halflife 126] [--rebalance 21] [--lookback 504] [--min-t 1.0] [--mode long_bias] [--cost 1] [--from YYYY-MM-DD] [--to YYYY-MM-DD] [--json learn.json] [--save vault/learned.pqv]

# Localhost HTTP server + static web UI (binds 127.0.0.1 only)
omnitrade serve --data data --pack packs/my-pack.pqs --web web/dist --port 8787

# Performance benchmark (eval, scan, backtest, trades, learn on loaded pack or synthetic 1500d x 100 signals)
omnitrade bench [--data data --pack packs/my-pack.pqs] [--iters 500]

# Check for or install updates, and inspect version
omnitrade update [--check|--disable|--enable|--skip|--auto on|off|status|--forget|--rollback]
omnitrade --version
```

## Updates

`omnitrade` checks for newer stable (`x.y.z`) releases from GitHub (`https://api.github.com/repos/michael-berardi/omnitrade/releases/latest`) by default:

- **Privacy**: a single anonymous `GET` request with fixed `User-Agent: omnitrade-update-check` (no user ID, version, usage, or machine data is sent).
- **Non-blocking & throttled**: runs on a background thread with a short timeout (<= 4 s), at most once per 24 hours, and prints a two-line notice to `stderr` after the command finishes only when attached to an interactive TTY (never inside `--json` output, CI, or non-interactive runs).
- **Opt-out**: set `OMNITRADE_NO_UPDATE_CHECK=1` or run `omnitrade update --disable` (re-enable with `omnitrade update --enable`).
- **Interactive update & auto-update**: `omnitrade update` displays the new version and the first ~10 lines of release notes, and offers **Update now / Later / Skip this version**. Automatic background installs are opt-in and off by default (`omnitrade update --auto on|off|status`).
- **Verification & rollback**: downloads are staged in a temporary directory (cleaned up on success and failure), verified against the release's `SHA256SUMS` asset using libsodium `crypto_hash_sha256`, and swapped atomically while keeping the previous binary as `omnitrade.prev` (`omnitrade update --rollback`). Running `omnitrade serve` instances are never interrupted.
- **State location**: cached timestamp, skipped version, and preferences are stored in a single `update.json` (`0600` on POSIX) under the per-user config directory:
  - macOS: `~/Library/Application Support/OmniTrade`
  - Linux: `$XDG_CONFIG_HOME/omnitrade` (fallback `~/.config/omnitrade`)
  - Windows: `%APPDATA%\OmniTrade`
  Run `omnitrade update --forget` to remove saved update state.
- **TLS builds**: HTTPS requires OpenSSL (`find_package(OpenSSL)`). Builds without OpenSSL compile cleanly in `disabled: no TLS` mode and report that status when `omnitrade update --check` is run.

## Public Library API

The single public header is `engine/include/pq/engine.hpp` (namespace `pq`). Both the CLI, HTTP server, and native desktop app link against `pq::engine` and share `pq::handle_api(method, path, body)` for in-process JSON API dispatch without HTTP overhead.

## Security Model

### What Is Encrypted
- **Signal packs (`.pqs`, magic `PQS1`)**: signal metadata, expression trees (`expr`), rules, weights, and trial counts.
- **Vault profiles (`.pqv`, magic `PQV1`)**: user settings and private profile JSON.
- **What is NOT encrypted**: public market price CSVs (`data/prices/`) and public external series (`data/series/`).

### Container & Cryptography
- **KDF**: Argon2id (`crypto_pwhash_ALG_ARGON2ID13`) with a 16-byte random salt per file. Default parameters: `OPSLIMIT_MODERATE` and `MEMLIMIT_MODERATE` (stored as little-endian `u64` in the container header so future parameter upgrades stay backward-compatible).
- **AEAD stream**: `crypto_secretstream_xchacha20poly1305` with 64 KiB plaintext chunks and an authenticated `TAG_FINAL` marker on the final chunk.
- **Integrity**: Wrong passphrase, wrong magic, bit flips, trailing bytes, or truncation (including truncation at a chunk boundary missing `TAG_FINAL`) all fail authentication and return the named error `pack: wrong passphrase or corrupted file`.
- **Memory & Disk Hygiene**: Decrypted pack plaintext is never written to disk; derived keys, stream states, and plaintext buffers are wiped with `sodium_memzero` via RAII guards immediately after parsing.
- **API & Network Isolation**: `omnitrade serve` binds strictly to `127.0.0.1`, enables CORS only for local Vite dev origins (`http://127.0.0.1:5173` and `http://localhost:5173`), and `/api/meta` never returns `expr` definitions.

### Threat Model Limits
- **In-memory residency**: Parsed `SignalDef` structs remain in process RAM while `pq` or the desktop app is running; a local user with root/debugger privileges on the same machine can inspect live process memory.
- **Passphrase strength**: Offline brute-force resistance depends on passphrase entropy in addition to Argon2id `MODERATE` parameters.
- **Side-channel / output leakage**: Evaluated signal series served on `GET /api/series/<id>` are accessible to any local process able to reach `127.0.0.1:<port>` while `omnitrade serve` is running.
