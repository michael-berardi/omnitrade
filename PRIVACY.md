# Privacy

OmniTrade runs locally on your machine and does not collect telemetry, analytics, or crash reports.

## Network Activity

OmniTrade makes network requests in only two situations:

1. **Data ingestion (`omnitrade-ingest`)**: When you run the ingester, it fetches the public price and series endpoints you configured in your sources TOML file (such as Yahoo Finance or FRED). Nothing is fetched automatically in the background.
2. **Daily update check**: At most once every 24 hours, OmniTrade performs a single anonymous HTTPS `GET` to `https://api.github.com/repos/michael-berardi/omnitrade/releases/latest` with fixed header `User-Agent: omnitrade-update-check`. It sends no user identifiers, machine IDs, current version, pack names, signal data, or usage telemetry. Set `OMNITRADE_NO_UPDATE_CHECK=1` or disable **Settings → Updates → Check for updates automatically** to turn this check off completely. See [`docs/updates.md`](docs/updates.md) for state file paths and rollback details.

The web UI loads no external fonts, scripts, or trackers. `omnitrade serve` binds only to `127.0.0.1`, and the desktop app (`OmniTrade`) opens no network ports at all.

## Local Storage

OmniTrade stores files only on your local machine:

- `data/` (or your chosen `--out` directory): fetched price CSVs, external series CSVs, `series/_meta.json`, and an HTTP response cache in `data/.cache/`.
- Encrypted signal packs (`.pqs`) and vault profiles (`.pqv`) at the paths you choose.
- A small local update-check cache file recording the last check timestamp/version.
- Browser `localStorage` entries for UI display preferences (such as the color-blind palette toggle).

## How to Remove

To remove all local OmniTrade data:

1. Delete your `data/` directory (including `data/.cache/`).
2. Delete your encrypted `.pqs` and `.pqv` files if you no longer need them.
3. Delete the local update-check file (if present in your user cache/config directory) and clear `localStorage` for `http://127.0.0.1:8787` if you used the web UI.
4. Remove the `omnitrade` binary, `OmniTrade.app` / desktop binary, and repository directory.
