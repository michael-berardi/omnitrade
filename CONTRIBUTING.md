# Contributing to OmniTrade

Contributions are welcome. Keep pull requests small, focused, and aligned with [`docs/CONTRACT.md`](docs/CONTRACT.md).

## Keep the Repository Public-Safe

This repository is public and ships no real trading strategies. Never commit:
- Signal packs (`.pqs`), vault profiles (`.pqv`), or decrypted strategy JSON
- Private source lists (`sources.private.toml`, `*.private.*`)
- Fetched datasets under `data/prices/` or `data/series/`
- Real signal names, tuned parameters, or personal paths

Run the repository guard before committing:

```bash
./scripts/check-no-private.sh
```

## Development Checks

Build and test the components you touch:

```bash
# C++17 engine and desktop app
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure

# Web UI
cd web && npm install && npm run build

# Python ingester
uv run --project ingest --extra dev pytest
```

## License

By submitting a pull request, you agree that your contributions are licensed under the [Apache License, Version 2.0](LICENSE).
