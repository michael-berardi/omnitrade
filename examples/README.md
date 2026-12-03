# OmniTrade Examples

This directory contains a minimal, generic example pack (`example-pack.json`) for testing the OmniTrade workflow end to end. It defines two simple placeholder signals targeting `SPY` (`spy_ma_gap` from `SPY` adjusted close and `dgs10_zscore` from FRED `DGS10`).

These signals are for demonstration only and are not a trading strategy.

## Run the Example End to End

1. Fetch example data (`SPY` prices and FRED `DGS10` via `ingest/sources.example.toml`):

```bash
uv run --project ingest omnitrade-ingest --out data --from 2022-01-01
```

2. Encrypt the example pack into a `.pqs` file (prompts for a passphrase, or reads `PQ_PASSPHRASE`):

```bash
mkdir -p packs
PQ_PASSPHRASE=test ./build/engine/omnitrade pack encrypt examples/example-pack.json packs/example-pack.pqs
PQ_PASSPHRASE=test ./build/engine/omnitrade pack verify packs/example-pack.pqs
```

3. Scan individual signals and run a composite backtest:

```bash
PQ_PASSPHRASE=test ./build/engine/omnitrade scan --data data --pack packs/example-pack.pqs
PQ_PASSPHRASE=test ./build/engine/omnitrade backtest --data data --pack packs/example-pack.pqs --mode long_bias --cost 1
```

4. Launch the local web UI or desktop app:

```bash
PQ_PASSPHRASE=test ./build/engine/omnitrade serve --data data --pack packs/example-pack.pqs --web web/dist --port 8787
# Open http://127.0.0.1:8787
```

Or on macOS, launch the built desktop app:

```bash
open build/app/OmniTrade.app --args --data data --pack packs/example-pack.pqs --web web/dist
```

See [`../docs/WRITING_SIGNALS.md`](../docs/WRITING_SIGNALS.md) for the full expression reference and signal-design caveats.
