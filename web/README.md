# OmniTrade Web UI

Local trading research terminal for OmniTrade (`omnitrade serve`). Built with Vite, TypeScript, Preact, and zero-dependency high-DPI Canvas 2D charts. No external CDN fonts, no third-party telemetry, no network calls outside the local `/api/*` server.

## Quick Start

```bash
cd web
npm install
npm run dev      # http://127.0.0.1:5173 (proxies /api -> http://127.0.0.1:8787)
```

If `/api/health` is unreachable in dev mode (or whenever `?mock=1` is present in the URL), the UI automatically switches to the deterministic client-side mock engine (`src/mock.ts`) implementing all `docs/CONTRACT.md` endpoints (including Section 6 v0.2 endpoints) with generic sample signals (`signal_01..signal_12`, `family_a..family_d`, target `SPY`).

## Production Build

```bash
cd web
npm run build    # outputs static bundle to web/dist/
```

Serve the built bundle with the C++ engine:

```bash
omnitrade serve --data data --pack packs/<name>.pqs --web web/dist --port 8787
```

## Layout & Zoom Levels

Inspired by UltraTerm, the workspace uses a collapsible left sidebar (`260px` expanded, `64px` icon rail via `Cmd/Ctrl+B`; top header + slide-over drawer on mobile) containing the brand wordmark, pack/target/as-of metadata, navigation, collapsible **Signal families** filter, and a bottom **System** status block (engine mode, last compute time, data freshness & stale-series count, color-blind palette toggle).

- **Zoom Level 0 — Today (`1`)**: Plain-English one-sentence verdict (`Model leans LONG SPY today · confidence · expected edge · best size`), Top 5 ranked trades, composite equity sparkline, signal health & data freshness cards, and signal families overview.
- **Zoom Level 1 — Family Focus**: Clicking any family in the sidebar or on Today filters views to that family with a clear focus banner.
- **Zoom Level 2 — Signal Detail Drawer**: Clicking any signal or trade row opens a right-side detail drawer with its signal-vs-price chart, 90% confidence interval bar, capacity curve (expected dollar profit vs position size with optimal `Q*` and break-even `Q_be` marked), and full track record.
- **Zoom Level 3 — Chart Date Inspection**: Clicking any point on a time-series or stacked weights chart pins that date's crosshair and values across the panel.

## Views

1. **Today (`1`)**: Level 0 summary, top 5 trades, equity sparkline, family overview (`GET /api/summary`, `GET /api/families`).
2. **Trades (`2`)**: Ranked trade book (`POST /api/trades`) with plain-English headers, 90% confidence interval bars, edge, evidence, optimal size, break-even capacity, expected profit per trade, and an interactive portfolio size selector (`$100k`–`$1B`).
3. **Signals (`3`)**: Sortable standalone signal scan (`POST /api/scan`) with search, composite membership checkboxes, presets, and inline weight editing.
4. **Backtest (`4`)**: Synchronized 4-panel chart stack (equity vs benchmark with log-scale toggle, drawdown, daily position, rolling 63d Sharpe), **Weighting** selector (`Pack` / `Equal` / `Adaptive EW-IC` / `Ridge` via `POST /api/backtest` and `POST /api/learn`), performance ledger, weight editor, and monthly returns heatmap.
5. **Learning (`5`)**: Walk-forward online weighting (`POST /api/learn`) with method & parameter controls, weights-over-time stacked area chart, learned equity curve, and active/demoted signal health table.
6. **Correlation (`6`)**: Client-side Pearson/Spearman overlap matrix from `GET /api/series/<id>` with diversification metrics and interactive pair overlay.
7. **Data (`7`)**: Data freshness, stale-series count, target liquidity (`ADV` & daily volatility), pack summary, and family coverage.

## Keyboard Shortcuts & Accessibility

- `Cmd/Ctrl+K`: Open Command Palette to jump to any view, family, signal detail drawer, or action
- `Cmd/Ctrl+B`: Collapse / expand left sidebar rail
- `1`–`7`: Switch between Today, Trades, Signals, Backtest, Learning, Correlation, and Data
- `C`: Toggle color-blind-safe Blue/Orange palette (persisted in `localStorage`)
- `L`: Toggle logarithmic equity scale on Backtest
- `Esc`: Close Command Palette, Signal Detail Drawer, or mobile navigation drawer
- Plain-English tooltips on hover and keyboard focus for every metric
