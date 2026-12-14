# OmniTrade

[![Latest release](https://img.shields.io/github/v/release/michael-berardi/omnitrade?style=flat-square&label=release)](https://github.com/michael-berardi/omnitrade/releases/latest)
[![License: Apache-2.0](https://img.shields.io/badge/license-Apache--2.0-blue?style=flat-square)](LICENSE)
[![C++](https://img.shields.io/badge/engine-C%2B%2B-00599C?style=flat-square&logo=cplusplus&logoColor=white)](#architecture)
[![Platform](https://img.shields.io/badge/platform-macOS%20%C2%B7%20Linux%20%C2%B7%20Windows-555?style=flat-square)](#building)

**Bring your own encrypted signals — a local, private C++ quant research platform with web UI and desktop app.**

[Quick Start](#quick-start) · [Architecture](#architecture) · [Building](#building) · [Privacy](#privacy) · [Honest Limits](#honest-limits)

OmniTrade ships the research engine, CLI, web UI, native desktop app, and data ingester without any built-in trading strategies. Your signal definitions stay in encrypted `.pqs` packs on your own machine.

## Quick Start

1. **Build the engine, web UI, and desktop app** (macOS example; see [Building](#building) for Linux and Windows):

```bash
brew install cmake libsodium pkg-config
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
(cd web && npm install && npm run build)
```

2. **Fetch example data** using `ingest/sources.example.toml` (`SPY`, `QQQ`, `TLT`, and FRED `DGS10`):

```bash
uv run --project ingest omnitrade-ingest --out data --from 2022-01-01
```

3. **Write a signal pack JSON** (or start from [`examples/example-pack.json`](examples/example-pack.json)) and **encrypt it**:

```bash
mkdir -p packs
./build/engine/omnitrade pack encrypt examples/example-pack.json packs/example-pack.pqs
```

Passphrases are read from `PQ_PASSPHRASE`, `--keyfile <path>`, or an interactive terminal prompt.

4. **Serve the web UI locally** and open `http://127.0.0.1:8787`:

```bash
./build/engine/omnitrade serve --data data --pack packs/example-pack.pqs --web web/dist --port 8787
```

Or launch the **desktop app** (`OmniTrade.app` on macOS, `OmniTrade` on Linux/Windows), which links the C++ engine in-process with zero open network ports:

```bash
open build/app/OmniTrade.app --args --data data --pack packs/example-pack.pqs --web web/dist
```

You can also run scans, backtests, the trade book, learning and benchmarks directly from the CLI:

```bash
./build/engine/omnitrade trades   --data data --pack packs/example-pack.pqs
./build/engine/omnitrade learn    --data data --pack packs/example-pack.pqs --method ewic
./build/engine/omnitrade scan     --data data --pack packs/example-pack.pqs
./build/engine/omnitrade backtest --data data --pack packs/example-pack.pqs --mode long_bias --cost 1
./build/engine/omnitrade bench    --data data --pack packs/example-pack.pqs
```

## Architecture

- **`engine/`**: C++17 core library (`pq::engine`), CLI (`omnitrade`), and localhost-only HTTP server (`127.0.0.1`). Handles Argon2id + XChaCha20-Poly1305 `.pqs`/`.pqv` encryption via `libsodium`, lag-aware series alignment, expression evaluation, walk-forward IS/OOS splits, Spearman IC, and Deflated Sharpe Ratio.
- **`web/`**: Vite + TypeScript + Preact interface with Canvas 2D charts: Today, Trades (confidence, capacity, best size), Signals, Backtest, Learning, Correlation and Data views behind a left sidebar. No external CDN assets.
- **`app/`**: Cross-platform native desktop host (`WKWebView` on macOS, WebView2 on Windows, WebKitGTK on Linux) linking `pq::engine` in-process via `webview/webview` with no HTTP port.
- **`ingest/`**: Python data ingester (`omnitrade-ingest`) writing adjusted daily OHLCV CSVs (`data/prices/`) and external series CSVs with publication lags (`data/series/`).
- **`docs/`**: Component contract ([`docs/CONTRACT.md`](docs/CONTRACT.md)) and signal-writing guide ([`docs/WRITING_SIGNALS.md`](docs/WRITING_SIGNALS.md)).
- **`examples/`**: Minimal generic example pack and walkthrough ([`examples/README.md`](examples/README.md)).

If OmniTrade is useful in your private research workflow, starring the repo helps other independent researchers find it. Rough edges → [open an issue](https://github.com/michael-berardi/omnitrade/issues).

## Building

### macOS

```bash
brew install cmake libsodium pkg-config
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

Outputs `build/engine/omnitrade` and `build/app/OmniTrade.app`.

### Linux (Debian / Ubuntu)

```bash
sudo apt-get update && sudo apt-get install -y build-essential cmake pkg-config libsodium-dev libwebkit2gtk-4.1-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

Pass `-DPQ_BUILD_APP=OFF` if you only want the CLI and server without WebKitGTK.

### Windows (MSVC + vcpkg)

```powershell
vcpkg install libsodium:x64-windows webview2:x64-windows
cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake"
cmake --build build --config Release -j
ctest --test-dir build -C Release --output-on-failure
```

### Web UI and Ingester

```bash
cd web && npm install && npm run build
uv run --project ingest --extra dev pytest
```

## Updates

OmniTrade checks at most once a day for newer stable releases using one anonymous GitHub Releases request (no identifiers, no version, no telemetry). Use `omnitrade update` from the CLI or the in-app banner and **Settings → Updates** in the desktop app; set `OMNITRADE_NO_UPDATE_CHECK=1` to opt out. See [`docs/updates.md`](docs/updates.md) for full details, state file paths, and rollback.

## Privacy

OmniTrade makes network requests only for the data fetches you configure with `omnitrade-ingest` plus one daily anonymous update check (set `OMNITRADE_NO_UPDATE_CHECK=1` to disable). There is no telemetry, no analytics, and no account system. Everything is stored locally on your machine: fetched CSVs in `data/`, your encrypted packs, and a tiny update-check file. To remove it all, delete `data/`, your `.pqs`/`.pqv` files, the update-check file, and the application files. See [`PRIVACY.md`](PRIVACY.md) for full details.

## Honest Limits

- **Research tool, not financial advice**: OmniTrade is software for testing hypotheses on historical data. Nothing in this repository is investment advice or a recommendation to buy or sell any security.
- **Capacity is an estimate**: best size and break-even size come from a square-root impact model on daily data; real fills depend on spread, timing and venue.
- **Backtests overfit**: Historical performance does not predict future results. Multiple testing, parameter tuning, regime changes, revised macro data, and unmodeled slippage can all make a backtest look better than reality.
- **No broker execution yet**: OmniTrade does not connect to brokers, route orders, or manage live portfolios.

## Security & Contributing

- Security model and vulnerability reporting: [`SECURITY.md`](SECURITY.md)
- Contributing guidelines: [`CONTRIBUTING.md`](CONTRIBUTING.md)
- Release history: [`CHANGELOG.md`](CHANGELOG.md)

## License

Apache License 2.0. Copyright 2026 [Pareto Cybernetics](https://paretocybernetics.com). Author: Michael Berardi. See [`LICENSE`](LICENSE) and [`NOTICE`](NOTICE).

---

**More from Pareto Cybernetics** [Carapace](https://github.com/michael-berardi/carapace) (shared Rust app core) · [ParetoBench](https://github.com/michael-berardi/paretobench) (reproducible benchmarks) · [Retex](https://github.com/michael-berardi/retex) (local Markdown vaults) · [All projects →](https://github.com/michael-berardi)

Part of [Pareto Cybernetics](https://paretocybernetics.com/projects/omnitrade/): free, private, open-source software.
