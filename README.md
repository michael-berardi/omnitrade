# OmniTrade

Would your trading strategy still work after costs? Backtest it privately and estimate how much capital it can handle before its edge disappears.

**See estimated net edge after costs, a 90% interval, break-even capacity and suggested position size for each trade idea.**

[Website](https://paretocybernetics.com/projects/omnitrade/) · [Guide](docs/guide.md) · [Writing signals](docs/WRITING_SIGNALS.md) · [Releases](https://github.com/michael-berardi/omnitrade/releases) · [Changelog](CHANGELOG.md)

## Why OmniTrade

- **A good backtest has to survive more than a chart.** Test on data the idea was not tuned on, and see a Sharpe ratio adjusted for how many variations you tried.
- **Costs and size are part of the answer.** A square-root market-impact model estimates where trading costs eat the gain.
- **Your strategies stay yours.** Keep signals in passphrase-encrypted packs on your machine, with no account and no upload.
- **Weak signals step aside.** Walk-forward learning pauses signals whose evidence fades and brings them back when it returns.

## Install

The [latest release](https://github.com/michael-berardi/omnitrade/releases/latest) has a ready-made desktop app and command-line tool for macOS (Apple Silicon). To build from source on macOS, you need [Homebrew](https://brew.sh), Node.js and [uv](https://docs.astral.sh/uv/). There are separate steps for [Linux and Windows](docs/guide.md#building).

```sh
git clone https://github.com/michael-berardi/omnitrade.git
cd omnitrade
brew install cmake libsodium pkg-config
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
(cd web && npm install && npm run build)
```

## First use

Download example prices, encrypt the example signals with a passphrase you choose, and start the app with the same passphrase:

```sh
uv run --project ingest omnitrade-ingest --out data --from 2022-01-01
mkdir -p packs
./build/engine/omnitrade pack encrypt examples/example-pack.json packs/example-pack.pqs
./build/engine/omnitrade serve --data data --pack packs/example-pack.pqs --web web/dist
```

Then go to `http://127.0.0.1:8787` to see today's calls and backtests for the example signals. You can also run them [from the command line](docs/guide.md#quick-start).

## What you can do

- **See today's call** for each signal and the combined view, on the newest prices you downloaded.
- **Size a trade idea** from its confidence, evidence and capacity, at your portfolio size.
- **Backtest** with transaction costs and a split between tuning data and fresh data.
- **Find duplicates:** see which signals move together before you count them twice.
- **Bring your own data** from the price and series sources you list.

## Compatibility and limitations

- A research tool, not financial advice. It does not connect to a broker or place trades.
- No strategies come bundled. The example signals only show how the parts fit.
- Capacity and best size are estimates from daily prices, and past results do not predict future ones.
- Encrypting makes a copy. The file you wrote your signals in stays readable, so keep it private.

## Privacy

- No telemetry and no account. Your data and signals stay on your computer.
- OmniTrade downloads only the market data you ask for, and checks for updates at most once a day. Set `OMNITRADE_NO_UPDATE_CHECK=1` to turn that off.
- [PRIVACY.md](PRIVACY.md) lists what is stored and how to remove it.

## License

[Apache 2.0](LICENSE). See [NOTICE](NOTICE), [Contributing](CONTRIBUTING.md) and [Security](SECURITY.md). OmniTrade is part of [Pareto Cybernetics](https://paretocybernetics.com/projects/omnitrade/).
