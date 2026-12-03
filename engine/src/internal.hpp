#pragma once

#include "pq/engine.hpp"
#include <vector>

namespace pq::detail {

// O(n) rolling ops with periodic exact recompute
std::vector<double> rolling_sma(const std::vector<double>& x, int win);
std::vector<double> rolling_vol(const std::vector<double>& x, int win);
std::vector<double> rolling_zscore(const std::vector<double>& x, int win);
std::vector<double> rolling_rank(const std::vector<double>& x, int win);
std::vector<double> rolling_corr(const std::vector<double>& a, const std::vector<double>& b, int win);

// Shared backtest/statistics helpers
std::pair<size_t, size_t> resolve_date_range(const std::vector<std::string>& dates,
                                             const std::string& from, const std::string& to);

void compute_ranks(const std::vector<double>& vals, std::vector<double>& ranks);
double pearson_corr(const std::vector<double>& a, const std::vector<double>& b);
std::pair<double, int> spearman_ic(const std::vector<double>& s, double sign,
                                   const std::vector<double>& fwd_ret,
                                   size_t start, size_t end);

SignalStats compute_single_signal_stats(const Dataset& ds, const SignalDef& def,
                                        const EvaluatedSignal& es,
                                        size_t start, size_t end,
                                        double cost_bps, double train_frac);

// Run full backtest metrics given precomputed composite positions over [start, end).
BacktestResult run_backtest_from_positions(const Dataset& ds, const Pack& pack,
                                           const EvaluatedPack& eval,
                                           const std::vector<size_t>& active_indices,
                                           std::vector<double> positions,
                                           size_t start, size_t end,
                                           double cost_bps, double train_frac,
                                           int64_t elapsed_us_start_ns = 0);

// Exponentially weighted Spearman IC and t-stat over [win_start, win_end) (uses s[t] vs R[t+1] for t < win_end).
struct EwIcStats {
    double ic = 0.0;
    double ic_t = 0.0;
    int n = 0;
};

EwIcStats compute_ew_spearman_ic(const std::vector<double>& s, double sign,
                                 const std::vector<double>& fwd_ret,
                                 size_t win_start, size_t win_end,
                                 double halflife);

} // namespace pq::detail
