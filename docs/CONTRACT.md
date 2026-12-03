# OmniTrade — component contract (v1)

Open-source platform (this repo, Apache-2.0). Signals, profiles and user data are private and encrypted
at rest; the platform never contains signal definitions.

```
data/prices/<SYM>.csv     date,open,high,low,close,volume   (YYYY-MM-DD, ascending, adjusted)
data/series/<id>.csv      date,value                        (any daily/weekly series; ascending)
data/series/_meta.json    {"<id>": {"name": "...", "source": "...", "lag": 1}}
packs/<name>.pqs          encrypted signal pack (see below)
vault/<profile>.pqv       encrypted profile (same container format, JSON payload)
```

## 1. Encrypted container (.pqs / .pqv)
libsodium only. Layout (little-endian):
```
magic   "PQS1" (4 bytes)   or "PQV1" for profiles
opslim  u64  Argon2id opslimit
memlim  u64  Argon2id memlimit
salt    16 bytes (crypto_pwhash_SALTBYTES)
header  24 bytes (crypto_secretstream_xchacha20poly1305_HEADERBYTES)
chunks  secretstream messages, 64 KiB plaintext each; last chunk tagged TAG_FINAL
```
Key = crypto_pwhash(ARGON2ID13, passphrase, salt, opslim, memlim) (defaults: OPSLIMIT_MODERATE / MEMLIMIT_MODERATE).
Passphrase from env `PQ_PASSPHRASE`, else `--keyfile <path>` (file contents, trimmed), else interactive prompt (no echo).
Plaintext never touches disk; decrypted buffers are `sodium_memzero`'d after parse.
Truncated file, wrong key or missing FINAL tag -> named error (`pack: wrong passphrase or corrupted file`).

## 2. Signal pack JSON (plaintext payload)
```json
{
  "version": 1,
  "name": "example-pack",
  "target": "SPY",
  "zwindow": 252,
  "signals": [
    {
      "id": "example_signal",
      "name": "Example signal",
      "family": "group_a",
      "sign": -1,
      "expr": {"op": "zscore", "win": 60, "x": {"op": "log", "x": {"ref": "example_series"}}},
      "rule": {"type": "linear", "cap": 2.0},
      "weight": 1.0
    }
  ]
}
```
### Expression ops (`expr` tree; every node returns a series aligned to the target's trading days)
- `{"ref": id}` – series from data/series/<id>.csv or prices `{"ref":"SPY","field":"close"}`. Forward-filled onto target
  trading days AFTER shifting by the series `lag` (business days) from _meta.json. Never backfilled.
- `log x`, `diff x n`, `pct x n` (x_t/x_{t-n}-1), `lag x n`, `ema x span`, `sma x win`,
  `zscore x win` (rolling mean/std over trailing `win` obs, needs win/2 obs min),
  `rank x win` (trailing percentile in [0,1]), `ratio a b`, `sub a b`, `add a b`, `mul a b`, `neg x`,
  `clip x lo hi`, `sign x`, `vol x win` (rolling std of x), `corr a b win` (rolling corr), `const v`.
All ops use only data at or before t. NaN propagates; positions with NaN signal are 0.

### Rule -> position p_t in [-1, 1] for each signal (decided at close of t, held close t -> close t+1)
- `linear`:   p = clip(sign * s / cap, -1, 1)
- `threshold`: `{"type":"threshold","enter":1.0,"exit":0.0}` – long when sign*s > enter, flat when sign*s < exit (hysteresis),
  short only if `"short": true`.
- `quantile`: `{"type":"quantile","win":252,"hi":0.8,"lo":0.2}` – trailing rank; long above hi, short/flat below lo.
`s` is the expr output (packs usually z-score inside the expr).

### Composite
p_comp = sum(w_i p_i) / sum(|w_i|) over signals with a valid value; then `mode`:
`long_short` (as is), `long_only` (max(p,0)), `long_bias` (0.5 + 0.5 p: always ≥ 0, 1 = full long).
Strategy return r_{t+1} = p_t * R_{t+1} - cost_bps/1e4 * |p_t - p_{t-1}|, R = close-to-close target return.

## 3. Engine library (C++17, `engine/include/pq/*.hpp`, namespace `omnitrade`)
See `engine/include/pq/engine.hpp` — the single public header shared by CLI, HTTP server and desktop app.

## 4. CLI `omnitrade`
```
omnitrade pack encrypt <in.json> <out.pqs>        omnitrade pack verify <in.pqs>
omnitrade vault encrypt|decrypt ...               (profiles; decrypt prints only with --stdout)
omnitrade scan     --data data --pack p.pqs [--from --to] [--json out.json]   per-signal table
omnitrade backtest --data data --pack p.pqs [--signals a,b] [--mode long_bias] [--cost 1] [--from --to] [--json out.json]
omnitrade serve    --data data --pack p.pqs --web web/dist --port 8787   (binds 127.0.0.1 only)
omnitrade bench    (timing: backtests/sec on the loaded pack)
```

## 5. HTTP API (127.0.0.1 only, JSON)
- `GET  /api/health` -> `{"ok":true,"version":"0.2.0"}`
- `GET  /api/meta` -> `{"target":"SPY","first":"2024-12-02","last":"2026-12-02","pack":"name","signals":[{id,name,family,weight,sign}]}`
  (pack *definitions* — expr trees — are never sent over HTTP.)
- `POST /api/scan` `{from,to,cost_bps}` -> `{"rows":[SignalStats...]}`
- `POST /api/backtest` BacktestRequest -> BacktestResult
- `GET  /api/series/<id>?from&to` -> `{"dates":[],"values":[]}` (signal output series, z-scored; for charts)

BacktestRequest: `{"signals":[{"id":"x","weight":1}], "mode":"long_bias", "cost_bps":1, "from":"2024-12-02", "to":"2026-12-02", "train_frac":0.5}` (signals empty = all pack signals with pack weights)

BacktestResult:
```
{ "dates":[], "equity":[], "bench":[], "position":[], "drawdown":[], "bench_drawdown":[], "rolling_sharpe":[],
  "split_date":"YYYY-MM-DD",
  "stats":{"cagr","vol","sharpe","sortino","maxdd","calmar","hit_rate","turnover","exposure","trades",
           "bench_cagr","bench_vol","bench_sharpe","bench_maxdd","alpha","beta","info_ratio",
           "is_sharpe","oos_sharpe","deflated_sharpe","t_stat","elapsed_us"},
  "monthly":[{"ym":"2025-01","ret":0.0,"bench":0.0}],
  "per_signal":[SignalStats] }
SignalStats = {"id","name","family","ic","ic_t","hit_rate","sharpe","is_sharpe","oos_sharpe","cagr","maxdd",
               "corr_bench","exposure","n"}
```
IC = Spearman corr(s_t, R_{t+1}); `ic_t` = IC * sqrt(n-2)/sqrt(1-IC^2). Sharpe annualised with sqrt(252).
`deflated_sharpe` = Bailey & López de Prado DSR probability given number of signals tried (pack field `trials`, default = #signals).

## 6. v0.2 additions: trades, confidence, capacity, learning (additive; nothing above changes)

### 6.1 Trade book — `POST /api/trades`, CLI `omnitrade trades`
Request: `{"from","to","cost_bps":1,"aum":[1e5,1e6,1e7,1e8,1e9], "impact_k":1.0, "horizon":1}`
For each signal AND the composite, today's call plus its measured track record:
```
{"asof":"YYYY-MM-DD","target":"SPY","adv_usd":..,"daily_vol":..,
 "rows":[{ "id","name","family",
   "signal":z_t, "position":p_t, "direction":"long|short|flat",
   "confidence":0..1,        // calibrated P(sign(next return) == sign(position)) from trailing history of trades at
                             // similar |signal| (bucketed by |z| terciles, Beta(1,1) prior, out-of-sample only)
   "confidence_lo":..,"confidence_hi":..,   // 90% Beta credible interval
   "edge_bps":..,            // mean next-day return * sign(position) for that |z| bucket, net of cost (trailing, OOS)
   "edge_t":..,              // t-stat of that edge
   "trades_n":..,            // number of past trades in the bucket
   "capacity_usd":..,        // break-even notional: edge = impact(Q)
   "optimal_usd":..,         // notional that maximises expected $ profit per trade
   "profit_at_optimal_usd":.., // expected $ per trade at optimal_usd
   "profit_by_aum":[{"aum":1e6,"size_usd":..,"exp_profit_usd":..,"impact_bps":..}],
   "score":..                // ranking = profit_at_optimal_usd * (confidence-0.5 clipped >=0) * min(1, edge_t/2)
 }]}
```
Impact model (square-root law, Almgren/Grinold-Kahn): impact_bps(Q) = 1e4 * impact_k * daily_vol * sqrt(Q / ADV_usd),
ADV_usd = 20-day mean(close*volume) of target. Per-trade expected profit E(Q) = Q*(edge - impact(Q)).
Optimal Q* = ADV*(2*edge/(3*k*vol))^2, capacity Q_be = ADV*(edge/(k*vol))^2; both 0 if edge <= 0. Size at an AUM =
min(aum * |position|, Q*). Rows sorted by `score` desc. Everything computed only from data at or before `asof`.

### 6.2 Learning — `POST /api/learn`, CLI `omnitrade learn`
Walk-forward online weighting of pack signals; nothing is fitted on the future.
Request: `{"from","to","method":"ewic|ridge|equal","halflife":126,"rebalance":21,"lookback":504,"min_t":1.0,"cost_bps":1}`
- `ewic`: weight_i = max(0, EW-IC_i) / sum, using exponentially weighted Spearman IC with `halflife` over the trailing
  `lookback` days; signal is dropped (weight 0) while its trailing IC t-stat < `min_t` (auto-demote), re-admitted when
  it recovers (auto-reinstate).
- `ridge`: trailing ridge regression of next-day return on signal values (lambda chosen by trailing CV), weights clipped >= 0.
- Re-fit every `rebalance` days using only data strictly before the rebalance date.
Response: BacktestResult (same shape as /api/backtest) plus
`"weights_history":[{"date","weights":{id:w}}], "signal_health":[{"id","state":"active|demoted","ic_trailing","ic_t","last_change"}]`.
CLI `omnitrade learn ... --save <profile.pqv>` writes learned weights + health to an encrypted profile (PQV1).

### 6.3 UI
New "Trades" tab: ranked table (direction, confidence with interval bar, edge bps, t, capacity, optimal size,
expected $/trade, $ at the AUM selector), and an AUM selector. Backtest tab gets a "Weighting" selector
(pack / equal / ewic / ridge) that calls /api/learn, and a weights-over-time stacked chart + signal health list.
