#pragma once

#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace pq {

constexpr const char* PQ_VERSION = "0.2.0";
constexpr double PQ_NAN = std::numeric_limits<double>::quiet_NaN();

class PackError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

struct Series {
    std::string id;
    std::vector<std::string> dates; // YYYY-MM-DD ascending (empty if already aligned to Dataset::dates)
    std::vector<double> values;
};

struct PriceSeries {
    std::string symbol;
    std::vector<std::string> dates;
    std::vector<double> open;
    std::vector<double> high;
    std::vector<double> low;
    std::vector<double> close;
    std::vector<double> volume;
};

struct SeriesMeta {
    std::string name;
    std::string source;
    int lag = 0; // publication lag in business days
};

struct Dataset {
    std::string target;
    std::vector<std::string> dates;          // target trading days (YYYY-MM-DD ascending)
    std::vector<double> target_close;        // target close prices aligned to dates
    std::vector<double> target_returns;      // close[t]/close[t-1] - 1, target_returns[0] = NaN
    std::unordered_map<std::string, PriceSeries> prices;
    std::unordered_map<std::string, Series> raw_series;
    std::unordered_map<std::string, SeriesMeta> meta;
    mutable std::unordered_map<std::string, std::vector<double>> aligned_cache;

    // Resolve series or price field aligned to target trading days (lag-shifted, forward-filled, never backfilled).
    const std::vector<double>& get_aligned(const std::string& id, const std::string& field = "") const;
    void clear_cache() const { aligned_cache.clear(); }
};

struct RuleDef {
    std::string type = "linear"; // "linear", "threshold", "quantile"
    double cap = 2.0;            // linear
    double enter = 1.0;          // threshold
    double exit = 0.0;           // threshold
    bool allow_short = false;    // threshold / quantile ("short")
    int win = 252;               // quantile
    double hi = 0.8;             // quantile
    double lo = 0.2;             // quantile
};

struct SignalDef {
    std::string id;
    std::string name;
    std::string family;
    double sign = 1.0;
    std::string expr_json; // JSON string for expr tree (never sent over HTTP)
    RuleDef rule;
    double weight = 1.0;
};

struct Pack {
    int version = 1;
    std::string name;
    std::string target;
    int zwindow = 252;
    int trials = 0; // for Deflated Sharpe Ratio; defaults to signals.size() if <= 0
    std::vector<SignalDef> signals;
};

struct EvaluatedSignal {
    std::string id;
    std::vector<double> values;    // raw expr output s_t aligned to Dataset::dates
    std::vector<double> positions; // rule position p_t in [-1, 1] aligned to Dataset::dates
    std::vector<uint8_t> valid;    // 1 if signal has a valid observation at t, 0 if NaN
};

struct EvaluatedPack {
    std::vector<EvaluatedSignal> signals;
    std::unordered_map<std::string, size_t> index_by_id;
};

struct SignalStats {
    std::string id;
    std::string name;
    std::string family;
    double ic = 0.0;
    double ic_t = 0.0;
    double hit_rate = 0.0;
    double sharpe = 0.0;
    double is_sharpe = 0.0;
    double oos_sharpe = 0.0;
    double cagr = 0.0;
    double maxdd = 0.0;
    double corr_bench = 0.0;
    double exposure = 0.0;
    int n = 0;
};

struct SignalWeight {
    std::string id;
    double weight = 1.0;
};

struct BacktestRequest {
    std::vector<SignalWeight> signals; // empty => all pack signals with pack weights
    std::string mode = "long_bias";    // "long_short", "long_only", "long_bias"
    double cost_bps = 1.0;
    std::string from;                  // YYYY-MM-DD (empty => first date)
    std::string to;                    // YYYY-MM-DD (empty => last date)
    double train_frac = 0.5;
};

struct ScanRequest {
    std::string from;
    std::string to;
    double cost_bps = 1.0;
    double train_frac = 0.5;
};

struct MonthlyReturn {
    std::string ym; // YYYY-MM
    double ret = 0.0;
    double bench = 0.0;
};

struct BacktestStats {
    double cagr = 0.0;
    double vol = 0.0;
    double sharpe = 0.0;
    double sortino = 0.0;
    double maxdd = 0.0;
    double calmar = 0.0;
    double hit_rate = 0.0;
    double turnover = 0.0;
    double exposure = 0.0;
    int trades = 0;
    double bench_cagr = 0.0;
    double bench_vol = 0.0;
    double bench_sharpe = 0.0;
    double bench_maxdd = 0.0;
    double alpha = 0.0;
    double beta = 0.0;
    double info_ratio = 0.0;
    double is_sharpe = 0.0;
    double oos_sharpe = 0.0;
    double deflated_sharpe = 0.0;
    double t_stat = 0.0;
    int64_t elapsed_us = 0;
};

struct BacktestResult {
    std::vector<std::string> dates;
    std::vector<double> equity;
    std::vector<double> bench;
    std::vector<double> position;
    std::vector<double> drawdown;
    std::vector<double> bench_drawdown;
    std::vector<double> rolling_sharpe;
    std::string split_date;
    BacktestStats stats;
    std::vector<MonthlyReturn> monthly;
    std::vector<SignalStats> per_signal;
};

// --- Crypto & Pack I/O ---

void init_crypto();

// Passphrase resolution per CONTRACT.md: PQ_PASSPHRASE env -> keyfile (trimmed) -> interactive no-echo prompt.
std::string resolve_passphrase(const std::string& keyfile = "", bool allow_prompt = true);

// Low-level container encryption/decryption (magic: "PQS1" or "PQV1").
// opslim/memlim == 0 uses crypto_pwhash_OPSLIMIT_MODERATE / MEMLIMIT_MODERATE.
void encrypt_bytes(const void* data, size_t len, const std::string& out_path,
                   const std::string& passphrase, const std::string& magic = "PQS1",
                   uint64_t opslim = 0, uint64_t memlim = 0);

std::string decrypt_bytes(const std::string& in_path, const std::string& passphrase,
                          const std::string& expected_magic = "PQS1");

// Encrypt JSON file at json_in_path into encrypted container out_path.
void encrypt_pack(const std::string& json_in_path, const std::string& out_path,
                  const std::string& passphrase, const std::string& magic = "PQS1",
                  uint64_t opslim = 0, uint64_t memlim = 0);

// Decrypt and parse encrypted .pqs signal pack (zeroes plaintext buffer via sodium_memzero after parse).
Pack load_pack(const std::string& path, const std::string& passphrase);

// Parse plaintext pack JSON (for tests / internal use).
Pack parse_pack_json(const std::string& json_str);

// --- Dataset & Expression Evaluation ---

Dataset load_dataset(const std::string& data_dir, const std::string& target);

// Utility: shift YYYY-MM-DD forward by `lag` business days (Mon-Fri).
std::string add_business_days(const std::string& ymd, int lag);

// Evaluate a single expression JSON string on Dataset.
std::vector<double> evaluate_expr(const Dataset& ds, const std::string& expr_json);

// Evaluate all signals in Pack on Dataset (cached columnar vectors).
EvaluatedPack evaluate_signals(const Dataset& ds, const Pack& pack);

// --- v0.2: Trade Book, Learning, Summary, Families ---

struct TradesRequest {
    std::string from;
    std::string to;
    double cost_bps = 1.0;
    std::vector<double> aum = {1e5, 1e6, 1e7, 1e8, 1e9};
    double impact_k = 1.0;
    int horizon = 1;
};

struct AumProfit {
    double aum = 0.0;
    double size_usd = 0.0;
    double exp_profit_usd = 0.0;
    double impact_bps = 0.0;
};

struct TradeRow {
    std::string id;
    std::string name;
    std::string family;
    double signal = 0.0;
    double position = 0.0;
    std::string direction = "flat"; // "long", "short", "flat"
    double confidence = 0.5;
    double confidence_lo = 0.05;
    double confidence_hi = 0.95;
    double edge_bps = 0.0;
    double edge_t = 0.0;
    int trades_n = 0;
    double capacity_usd = 0.0;
    double optimal_usd = 0.0;
    double profit_at_optimal_usd = 0.0;
    std::vector<AumProfit> profit_by_aum;
    double score = 0.0;
};

struct TradesResult {
    std::string asof;
    std::string target;
    double adv_usd = 0.0;
    double daily_vol = 0.0;
    std::vector<TradeRow> rows;
};

struct LearnRequest {
    std::string from;
    std::string to;
    std::string method = "ewic"; // "ewic", "ridge", "equal"
    double halflife = 126.0;
    int rebalance = 21;
    int lookback = 504;
    double min_t = 1.0;
    double cost_bps = 1.0;
    std::string mode = "long_bias";
    double train_frac = 0.5;
};

struct WeightSnapshot {
    std::string date;
    std::vector<SignalWeight> weights;
};

struct SignalHealth {
    std::string id;
    std::string state = "active"; // "active", "demoted"
    double ic_trailing = 0.0;
    double ic_t = 0.0;
    std::string last_change;
};

struct LearnResult {
    BacktestResult backtest;
    std::vector<WeightSnapshot> weights_history;
    std::vector<SignalHealth> signal_health;
};

struct SummaryComposite {
    std::string direction = "flat";
    double confidence = 0.5;
    double expected_edge_bps = 0.0;
    double optimal_usd = 0.0;
};

struct SummaryHealth {
    int active = 0;
    int demoted = 0;
};

struct SummaryDataStatus {
    std::string first;
    std::string last;
    std::vector<std::string> stale_series;
};

struct SummaryResult {
    std::string asof;
    std::string target;
    SummaryComposite composite;
    std::vector<TradeRow> top_trades;
    SummaryHealth health;
    SummaryDataStatus data;
};

struct FamilyAggregate {
    std::string family;
    int count = 0;
    double mean_ic = 0.0;
    double mean_sharpe = 0.0;
    std::string best_signal_id;
    std::string best_signal_name;
    double best_signal_ic = 0.0;
    double best_signal_sharpe = 0.0;
};

// --- Scan, Backtest, Trades, Learn, Summary, Families ---

std::vector<SignalStats> scan(const Dataset& ds, const Pack& pack, const EvaluatedPack& eval,
                              const ScanRequest& req = {});

BacktestResult backtest(const Dataset& ds, const Pack& pack, const EvaluatedPack& eval,
                        const BacktestRequest& req = {});

TradesResult trades(const Dataset& ds, const Pack& pack, const EvaluatedPack& eval,
                    const TradesRequest& req = {});

LearnResult learn(const Dataset& ds, const Pack& pack, const EvaluatedPack& eval,
                  const LearnRequest& req = {});

SummaryResult summary(const Dataset& ds, const Pack& pack, const EvaluatedPack& eval);

std::vector<FamilyAggregate> families(const Dataset& ds, const Pack& pack, const EvaluatedPack& eval,
                                      const ScanRequest& req = {});

// Save learned weights + signal health to an encrypted PQV1 profile (plaintext zeroed after encryption).
void save_learned_profile(const Dataset& ds, const Pack& pack, const LearnRequest& req,
                          const LearnResult& res, const std::string& out_path,
                          const std::string& passphrase, uint64_t opslim = 0, uint64_t memlim = 0);

// --- Serialization ---

std::string to_json(const SignalStats& s);
std::string to_json(const std::vector<SignalStats>& rows);
std::string to_json(const BacktestResult& r);
std::string to_json(const TradesResult& r);
std::string to_json(const LearnResult& r);
std::string to_json(const SummaryResult& r);
std::string to_json(const std::vector<FamilyAggregate>& rows);
BacktestRequest parse_backtest_request(const std::string& json_str);
ScanRequest parse_scan_request(const std::string& json_str);
TradesRequest parse_trades_request(const std::string& json_str);
LearnRequest parse_learn_request(const std::string& json_str);

// --- In-process & HTTP API ---

// Set process-default context for 3-arg handle_api (used by desktop app).
void set_default_context(const Dataset* ds, const Pack* pack, const EvaluatedPack* eval);

// Handle an API request in-process without HTTP; returns JSON response string.
std::string handle_api(const std::string& method, const std::string& path, const std::string& body);
std::string handle_api(const Dataset& ds, const Pack& pack, const EvaluatedPack& eval,
                       const std::string& method, const std::string& path, const std::string& body);

// Start localhost-only (127.0.0.1) HTTP server serving --web static files and /api/*.
int serve_http(const Dataset& ds, const Pack& pack, const EvaluatedPack& eval,
               const std::string& web_dir, int port);

} // namespace pq
