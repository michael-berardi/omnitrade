# Changelog

All notable changes to OmniTrade are documented in this file.

## 0.2.2 (2026-12-28)

### Changed
- Renamed the macOS (Apple Silicon) CLI release asset from `omnitrade-darwin-arm64` to `omnitrade-macos-arm64` (keeping legacy `darwin` token matching in the updater for older releases).
- Clarified macOS (Apple Silicon) labels across documentation and copy.

## [0.2.1] - 2026-12-03

### Fixed
- `omnitrade update` and the background update check crashed (segmentation fault) because the HTTPS client was built
  with two different layouts in one binary. All parts now share one build setting, and a test fails if they diverge.

## [0.2.0] - 2026-12-03

First public release.

### Added
- Trade book (`omnitrade trades`, `POST /api/trades`): today's call per signal and for the composite, with calibrated
  confidence and a 90% interval, net edge per trade, evidence (t-stat), break-even capacity, best size and expected
  profit per trade under a square-root market-impact model, plus profit at your portfolio size.
- Self-learning weights (`omnitrade learn`, `POST /api/learn`): walk-forward EW-IC, ridge or equal weighting that pauses
  signals whose evidence fades and reinstates them when it returns; learned weights save to an encrypted profile.
- `GET /api/summary` and `GET /api/families` for the overview screen and family-level zoom.
- Redesigned interface: left sidebar, Today / Trades / Signals / Backtest / Learning / Correlation / Data views,
  signal detail drawer with capacity curve, command palette (Cmd/Ctrl+K), plain-English tooltips.
- Update check with opt-in automatic install, SHA-256 verification and rollback (`omnitrade update`); the desktop app
  shows an update banner and Settings > Updates, and only installs bundles signed by the official team and notarized.
- Ingester reads your own sources file (`--sources-file` / `OMNITRADE_SOURCES`) and skips in-session partial bars.

### Fixed
- Data freshness flags series by their own release cadence, so monthly and weekly series are not reported stale.
- Packs without a `target` fail with a named error instead of defaulting to a symbol.

## [0.1.0] - 2026-12-03 (unreleased)

### Added
- C++17 quantitative research engine and `omnitrade` CLI (`pack`, `vault`, `scan`, `backtest`, `serve`, `bench`).
- Encrypted signal pack (`.pqs`) and vault profile (`.pqv`) containers using libsodium Argon2id and XChaCha20-Poly1305 (`crypto_secretstream_xchacha20poly1305`).
- Expression tree evaluator with lag-aware series alignment, forward-fill without backfill, and linear, threshold, and quantile position rules.
- Walk-forward IS/OOS split metrics, Spearman IC / t-stat, transaction cost modeling, and Bailey & López de Prado Deflated Sharpe Ratio.
- Localhost-only HTTP API (`127.0.0.1`) and zero-dependency Canvas 2D web UI (`web/`) with Signals, Backtest, and Correlation views.
- Cross-platform native desktop app (`OmniTrade.app` on macOS, `OmniTrade` on Linux/Windows) linking the engine in-process with zero open network ports.
- Python data ingester (`omnitrade-ingest`) with example sources configuration (`ingest/sources.example.toml`) and conservative publication lags.
- Public documentation, security and privacy guides, signal-writing reference, and generic example pack (`examples/example-pack.json`).
