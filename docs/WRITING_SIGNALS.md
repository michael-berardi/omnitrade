# Writing Signals

OmniTrade reads signal definitions from an encrypted `.pqs` pack created from a plaintext JSON file via `omnitrade pack encrypt`. Keep your real pack JSON files and `.pqs` packs outside this public repository.

## Pack Schema

```json
{
  "version": 1,
  "name": "example-pack",
  "target": "SPY",
  "zwindow": 252,
  "trials": 2,
  "signals": [
    {
      "id": "signal_01",
      "name": "Signal 01",
      "family": "group_a",
      "sign": 1,
      "expr": { "op": "zscore", "win": 60, "x": { "ref": "example_series" } },
      "rule": { "type": "linear", "cap": 2.0 },
      "weight": 1.0
    }
  ]
}
```

- `version`: Pack format version (`1`).
- `name`: Display name for the pack.
- `target`: Required price symbol in `data/prices/<SYM>.csv` that signals trade against (for example, `SPY`).
- `zwindow`: Default lookback window in trading days (default `252`).
- `trials`: Total number of signal variations you tested while researching this pack (default `0`, which falls back to the number of signals in the pack). Used to compute the Deflated Sharpe Ratio.
- `signals`: Array of signal objects:
  - `id` (required): Unique identifier for the signal.
  - `name`: Human-readable label (defaults to `id`).
  - `family`: Category label used for filtering in the UI (defaults to `"general"`).
  - `sign`: Direction multiplier (`1` or `-1`, default `1`).
  - `expr` (required): Expression tree evaluated on the target's trading calendar.
  - `rule`: Position-sizing rule mapping the evaluated series `s` to a daily position `p_t` in `[-1, 1]`.
  - `weight`: Relative weight in composite backtests (default `1.0`).

## Expression Operations

Every expression node returns a series aligned to the target's trading days. All operations are strictly causal (they use only observations at or before day `t`). `NaN` propagates through operations, and days with a `NaN` signal take position `0`.

### Data References & Constants

| Node | Description |
| --- | --- |
| `{"ref": "<id>"}` | External series from `data/series/<id>.csv`, shifted forward by its `lag` (business days) from `data/series/_meta.json` and forward-filled onto target trading days. Never backfilled. |
| `{"ref": "<SYM>", "field": "close"}` | Price series column from `data/prices/<SYM>.csv` (`open`, `high`, `low`, `close`, `volume`). |
| `{"op": "const", "v": 1.0}` | Constant series of value `v` (also accepts `"value"`). |

### Unary & Lag Operations

| Op | Fields | Description |
| --- | --- | --- |
| `log` | `x` | Natural logarithm (`NaN` where `x <= 0`). |
| `neg` | `x` | Negation (`-x`). |
| `sign` | `x` | `-1`, `0`, or `1`. |
| `clip` | `x`, `lo`, `hi` | Clamps `x` to `[lo, hi]`. |
| `lag` | `x`, `n` (default `1`) | Shifts `x` backward by `n` trading days (`x_{t-n}`). Negative `n` is rejected to prevent lookahead. |
| `diff` | `x`, `n` (default `1`) | Difference `x_t - x_{t-n}` (`n > 0`). |
| `pct` | `x`, `n` (default `1`) | Percentage change `x_t / x_{t-n} - 1` (`n > 0`). |

### Rolling Window Operations

Rolling ops require at least `win / 2` finite observations in the trailing window (minimum 1 for `sma`, minimum 2 for `vol`, `zscore`, `rank`, `corr`).

| Op | Fields | Description |
| --- | --- | --- |
| `ema` | `x`, `span` | Exponential moving average with `alpha = 2 / (span + 1)`. |
| `sma` | `x`, `win` | Trailing simple moving average over `win` observations. |
| `vol` | `x`, `win` | Trailing sample standard deviation over `win` observations. |
| `zscore` | `x`, `win` | Trailing `(x - mean) / std` over `win` observations. |
| `rank` | `x`, `win` | Trailing percentile rank in `[0, 1]` over `win` observations. |
| `corr` | `a`, `b`, `win` | Trailing Pearson correlation between `a` and `b` over `win` observations. |

### Binary Operations

| Op | Fields | Description |
| --- | --- | --- |
| `add` | `a`, `b` | `a + b` |
| `sub` | `a`, `b` | `a - b` |
| `mul` | `a`, `b` | `a * b` |
| `ratio` | `a`, `b` | `a / b` (`NaN` when `b == 0`). |

## Position Rules & Composites

A signal's position `p_t` in `[-1, 1]` is decided at close `t` and held from close `t` to close `t+1`:

- `linear` (default): `{"type": "linear", "cap": 2.0}` -> `p = clip(sign * s / cap, -1, 1)`.
- `threshold`: `{"type": "threshold", "enter": 1.0, "exit": 0.0, "short": false}` -> enters long when `sign * s > enter`, exits to flat when `sign * s < exit` (hysteresis); enters short only if `"short": true`.
- `quantile`: `{"type": "quantile", "win": 252, "hi": 0.8, "lo": 0.2, "short": false}` -> trailing rank of `sign * s`; long above `hi`, short (or flat if `"short": false`) below `lo`.

When combining multiple signals into a composite:

```
p_comp = sum(w_i * p_i) / sum(|w_i|)   (over signals with a finite value on day t)
```

The composite `mode` then maps `p_comp`:
- `long_short`: uses `p_comp` as is (`[-1, 1]`).
- `long_only`: `max(p_comp, 0)` (`[0, 1]`).
- `long_bias`: `0.5 + 0.5 * p_comp` (`[0, 1]`, where `0` is flat and `1` is full long).

Strategy return on day `t+1` is `p_t * R_{t+1} - (cost_bps / 10000) * |p_t - p_{t-1}|`, where `R_{t+1}` is the close-to-close target return.

## Generic Examples

### 1. Moving-Average Gap on `SPY`

Computes `(SPY_close / SMA_50(SPY_close)) - 1` and standardizes it with a trailing 60-day z-score:

```json
{
  "id": "spy_ma_gap",
  "name": "SPY 50d MA Gap",
  "family": "price",
  "sign": 1,
  "expr": {
    "op": "zscore",
    "win": 60,
    "x": {
      "op": "sub",
      "a": {
        "op": "ratio",
        "a": { "ref": "SPY", "field": "close" },
        "b": {
          "op": "sma",
          "win": 50,
          "x": { "ref": "SPY", "field": "close" }
        }
      },
      "b": { "op": "const", "v": 1.0 }
    }
  },
  "rule": { "type": "linear", "cap": 2.0 },
  "weight": 1.0
}
```

### 2. Z-Score of FRED `DGS10`

Standardizes the 10-Year Treasury Constant Maturity Rate (`fred_DGS10`, written by `omnitrade-ingest` for FRED series `DGS10`) over a trailing 60-day window with `sign: -1` (higher yields relative to recent history reduce exposure):

```json
{
  "id": "dgs10_zscore",
  "name": "10Y Treasury Yield Z-Score",
  "family": "rates",
  "sign": -1,
  "expr": {
    "op": "zscore",
    "win": 60,
    "x": { "ref": "fred_DGS10" }
  },
  "rule": { "type": "linear", "cap": 2.0 },
  "weight": 1.0
}
```

Both examples are bundled in [`../examples/example-pack.json`](../examples/example-pack.json).

## Avoiding Lookahead Bias

Lookahead bias makes a backtest appear strong on historical data while failing immediately in live use. Check these points whenever you add a series or expression:

- **Publication lag (`_meta.json`)**: External series are rarely available on the exact date they measure. Set `"lag"` in `data/series/_meta.json` to the number of business days after the observation date before the number is actually published (for example, `1` for next-morning daily releases, `5` for weekly releases, `25` for monthly releases). The engine shifts each series forward by `lag` business days before aligning it to target trading days.
- **No backfilling**: Before a series' first available (post-lag) observation, its value is `NaN` and the signal stays flat (`0`). Do not pre-fill missing early dates in your CSVs.
- **Revisions**: Many macroeconomic series are revised weeks or months after initial release. Public CSV endpoints often serve revised history rather than point-in-time vintages; treat macro backtests accordingly.
- **Close-to-close timing**: Positions computed from data available at close `t` earn the return from close `t` to close `t+1`. If a series is published after US market close on day `t`, it must have `lag >= 1`.

## Multiple Testing and Overfitting

If you test dozens or hundreds of signals, windows, signs, or rules on the same history, some will look strong purely by chance.

- **Record `trials` honestly**: Set the top-level `"trials"` field in your pack JSON to the total number of candidate signals and parameter variations you evaluated during research, not just the few that survived into the final pack.
- **Check Deflated Sharpe Ratio (`deflated_sharpe`)**: OmniTrade reports the Bailey & López de Prado Deflated Sharpe Ratio probability, which adjusts the observed Sharpe ratio for the number of `trials`, sample length, skewness, and kurtosis. A high headline Sharpe with a low `deflated_sharpe` is likely selection bias.
- **Use the IS/OOS split**: Compare `is_sharpe` and `oos_sharpe` (controlled by `--train-frac` / `train_frac`). Repeatedly tuning on the out-of-sample window turns it into an in-sample window.
- **Include realistic costs**: Test sensitivity to `--cost` (basis points per unit of turnover) before drawing conclusions from high-turnover signals.
