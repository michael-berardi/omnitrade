# OmniTrade

OmniTrade tests trading ideas on past market data, privately, on your own computer.

[Website](https://paretocybernetics.com/projects/omnitrade/) · [Guide](docs/guide.md) · [Writing signals](docs/WRITING_SIGNALS.md) · [Releases](https://github.com/michael-berardi/omnitrade/releases) · [Changelog](CHANGELOG.md)

Many trading ideas look good until you count the costs, or try them on data they were not made for. It is better to find that out before you risk money.

You write down a rule for when to buy or sell, called a signal. OmniTrade shows how it would have done, how sure that result is, and how much money you could put in before trading costs eat the gain. It comes with no strategies of its own.

It is a research tool, not financial advice. It does not connect to a broker or place trades.

## Install

These steps are for a Mac with [Homebrew](https://brew.sh), Node.js and [uv](https://docs.astral.sh/uv/). There are separate steps for [Linux and Windows](docs/guide.md#building).

```sh
git clone https://github.com/michael-berardi/omnitrade.git
cd omnitrade
brew install cmake libsodium pkg-config
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
(cd web && npm install && npm run build)
```

A ready-made Mac app is on the [releases page](https://github.com/michael-berardi/omnitrade/releases/latest).

## First use

Download example prices, encrypt the example signals with a passphrase you choose, and start the app with the same passphrase:

```sh
uv run --project ingest omnitrade-ingest --out data --from 2022-01-01
mkdir -p packs
./build/engine/omnitrade pack encrypt examples/example-pack.json packs/example-pack.pqs
./build/engine/omnitrade serve --data data --pack packs/example-pack.pqs --web web/dist
```

Then go to `http://127.0.0.1:8787`. You can also run tests [from the command line](docs/guide.md#quick-start).

## What it shows

- **Today:** what your signals say for the newest prices you downloaded.
- **Trades:** each idea with its confidence, how much it could carry and the best size.
- **Backtest:** how an idea would have done, including on data it was not tuned on.
- **Learning:** which signals have earned more weight.
- **Correlation:** which signals tend to move together.

## Good to know

- A good result on past data can be luck, and it does not tell you what will happen next.
- Encrypting makes a copy. The file you wrote your signals in stays readable, so keep it somewhere private.
- The amount an idea can carry is an estimate from daily prices. Real trades will differ.

## Privacy

- No telemetry and no account. Your data and signals stay on your computer.
- OmniTrade downloads only the market data you ask for, and makes at most one anonymous update check a day. Set `OMNITRADE_NO_UPDATE_CHECK=1` to turn that off.
- [PRIVACY.md](PRIVACY.md) lists what is stored and how to remove it.

## License

[Apache 2.0](LICENSE). See [NOTICE](NOTICE), [Contributing](CONTRIBUTING.md) and [Security](SECURITY.md). OmniTrade is part of [Pareto Cybernetics](https://paretocybernetics.com/projects/omnitrade/).
