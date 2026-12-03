# `omnitrade-ingest` — OmniTrade data ingester

Open-source, no-API-key, local-first data ingester for OmniTrade. It fetches adjusted daily OHLCV prices and
public time series from a set of source adapters and writes them in the CSV layout the engine reads.

**What to fetch is your choice.** The repo ships only `sources.example.toml` (a handful of neutral symbols).
Write your own sources file and keep it private:

```bash
uv run --project ingest omnitrade-ingest --out data --from 2021-01-01                          # example list
uv run --project ingest omnitrade-ingest --out data --sources-file ~/my-sources.toml            # your list
OMNITRADE_SOURCES=~/my-sources.toml uv run --project ingest omnitrade-ingest --out data --prune # env + prune
```

Files named `sources.private.toml` or `*.private.*` are git-ignored.

## What it writes

Only inside `--out` (default `data/`): `prices/<SYM>.csv`, `series/<id>.csv`, `series/_meta.json` (name, source,
publication lag) and an HTTP cache in `.cache/` (remove any time). All data is yours and git-ignored. Nothing is
deleted unless you pass `--prune`, which removes files no longer in your sources file. No telemetry, accounts, API keys
or background processes.

## Source adapters, lags and terms

Every series gets a conservative publication `lag` in business days; the engine shifts it forward before use, so a
backtest never sees data before it was published.

| Source | Kind | Lag (bdays) | Lag Rationale | License / Terms Note |
| --- | --- | ---: | --- | --- |
| **Yahoo Finance Chart API** (`query1.finance.yahoo.com/v8/finance/chart/`) | Prices (any Yahoo symbol) | N/A (aligned close) | Close-to-close adjusted OHLCV (`adjclose / close` applied to O/H/L); signals decided at close $t$ earn $t \to t+1$. | Public market data for personal/research use; subject to Yahoo Terms of Service. |
| **Wikimedia REST Pageviews** (`wikimedia.org/api/rest_v1/metrics/pageviews/`) | Series (any article) | `1` | Daily UTC counts finalize after 00:00 UTC the next day, available prior to the next US equity close. | CC0 / Wikimedia REST API terms; identifies itself via explicit `User-Agent`. |
| **FINRA Reg SHO Daily Short Sale Volume** (`cdn.finra.org/equity/regsho/daily/CNMSshvolYYYYMMDD.txt`) | Series (short-sale volume ratio per symbol; first symbol also gets a short-exempt ratio) | `1` | Consolidated NMS short-volume files are published after US market close; usable starting next trading day. | Public FINRA regulatory data; subject to FINRA Terms of Use. |
| **FRED Public CSV** (`fred.stlouisfed.org/graph/fredgraph.csv`) | Series (any FRED id; lag set per series) | `1` / `5` / `25` | Daily market/rate series: `1` bday. Weekly releases: `5` bdays. Monthly releases: `25` bdays to reflect release calendar lag. | Federal Reserve Bank of St. Louis; public domain / FRED Terms of Use (some third-party series such as ICE BofA OAS carry attribution requirements). |
| **Local Calendar & Astronomy** (computed locally) | Series (6: lunar phase, lunar illumination, days-to-month-end, FOMC meeting proximity, OPEX week, NYC daylight hours) | `0` | Deterministic functions of calendar date and published Federal Reserve FOMC meeting schedules; known in advance with zero lookahead. | Apache-2.0 (computed locally; FOMC dates from public federalreserve.gov calendar). |
| **GFZ Potsdam Geomagnetic & Solar** (`kp.gfz-potsdam.de/app/files/Kp_ap_Ap_SN_F107_since_1932.txt`) | Series (5: daily mean Kp, max 3h Kp, Ap amplitude, Sunspot Number SN, F10.7 solar radio flux) | `1` | Daily UT geomagnetic and solar tables update after UT day close. | CC BY 4.0 — Matzka et al. (2021), GFZ German Research Centre for Geosciences (`doi:10.5880/Kp.0001`). |
| **TSA Checkpoint Travel Numbers** (`www.tsa.gov/travel/passenger-volumes`) | Series (1: daily US airport checkpoint passenger throughput) | `1` | TSA posts prior-day nationwide screening totals the following morning. | US Government public domain (Transportation Security Administration). |
| **CBOE Daily Index History** (`cdn.cboe.com/api/global/us_indices/daily_prices/`) | Series (any CBOE daily index CSV) | `1` | Daily settlement CSVs publish after US options close. | Public CBOE historical CSVs; subject to Cboe Website Terms & Conditions. |
| **Alternative.me Crypto Fear & Greed** (`api.alternative.me/fng/`) | Series (1: daily 0–100 crypto sentiment index) | `1` | Published once per UTC day. | Free public API (Alternative.me). |
| **Blockchain.info On-Chain Charts** (`api.blockchain.info/charts/`) | Series (any blockchain.info chart slug) | `1` | Daily UTC network aggregates finalize after UTC midnight. | Free public Blockchain.com Charts API. |
| **US Treasury Fiscal Data** (`api.fiscaldata.treasury.gov`) | Series (1: Debt to the Penny total public debt outstanding, trillions USD) | `2` | Daily Treasury accounting figures publish with a 1–2 business day reporting lag. | US Government public domain (US Department of the Treasury). |
| **NY Fed Markets API** (`markets.newyorkfed.org/api/rp/reverserepo/`) | Series (1: Overnight Reverse Repo total accepted, billions USD) | `1` | Daily RRP operation results publish after midday ET; shifted 1 bday for conservative close-to-close alignment. | Federal Reserve Bank of New York public market operations data. |
| **Google Trends** (`trends.google.com`) | Probed once | N/A | Probed once per run; skipped gracefully with a named `SourceBlockedError` when blocked/unavailable. | Subject to Google Terms of Service. |

## Tests

```bash
uv run --project ingest --extra dev pytest
```
