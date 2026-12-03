#include "internal.hpp"
#include "pq/engine.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <numeric>
#include <stdexcept>
#include <vector>

namespace pq {

namespace {

constexpr double SQRT_252 = 15.874507866387544; // std::sqrt(252.0)
constexpr double EULER_GAMMA = 0.5772156649015328606;
constexpr double E_CONST = 2.71828182845904523536;

double normal_cdf(double z) {
    return 0.5 * std::erfc(-z / std::sqrt(2.0));
}

// Acklam's inverse normal CDF approximation (error < 1.15e-9)
double normal_inv_cdf(double p) {
    if (p <= 0.0) return -8.0;
    if (p >= 1.0) return 8.0;
    static constexpr double a[] = {
        -3.969683028665376e+01,  2.209460984245205e+02, -2.759285104469687e+02,
         1.383577518672690e+02, -3.066479806614716e+01,  2.506628277459239e+00
    };
    static constexpr double b[] = {
        -5.447609879822406e+01,  1.615858368580409e+02, -1.556989798598866e+02,
         6.680131188771972e+01, -1.328068155288572e+01
    };
    static constexpr double c[] = {
        -7.784894002430293e-03, -3.223964580411365e-01, -2.400758277161838e+00,
        -2.549732539343734e+00,  4.374664141464968e+00,  2.938163982698783e+00
    };
    static constexpr double d[] = {
         7.784695709041462e-03,  3.224671290700398e-01,  2.445134137142996e+00,
         3.754408661907416e+00
    };

    const double plow = 0.02425;
    const double phigh = 1.0 - plow;
    double q = 0.0, r = 0.0;
    if (p < plow) {
        q = std::sqrt(-2.0 * std::log(p));
        return (((((c[0] * q + c[1]) * q + c[2]) * q + c[3]) * q + c[4]) * q + c[5]) /
               ((((d[0] * q + d[1]) * q + d[2]) * q + d[3]) * q + 1.0);
    } else if (p <= phigh) {
        q = p - 0.5;
        r = q * q;
        return (((((a[0] * r + a[1]) * r + a[2]) * r + a[3]) * r + a[4]) * r + a[5]) * q /
               (((((b[0] * r + b[1]) * r + b[2]) * r + b[3]) * r + b[4]) * r + 1.0);
    } else {
        q = std::sqrt(-2.0 * std::log(1.0 - p));
        return -(((((c[0] * q + c[1]) * q + c[2]) * q + c[3]) * q + c[4]) * q + c[5]) /
                ((((d[0] * q + d[1]) * q + d[2]) * q + d[3]) * q + 1.0);
    }
}

} // namespace

namespace detail {

void compute_ranks(const std::vector<double>& vals, std::vector<double>& ranks) {
    const size_t n = vals.size();
    ranks.resize(n);
    std::vector<size_t> idx(n);
    std::iota(idx.begin(), idx.end(), 0);
    std::sort(idx.begin(), idx.end(), [&](size_t a, size_t b) { return vals[a] < vals[b]; });

    size_t i = 0;
    while (i < n) {
        size_t j = i + 1;
        while (j < n && vals[idx[j]] == vals[idx[i]]) ++j;
        double avg_rank = 0.5 * static_cast<double>(i + j - 1);
        for (size_t k = i; k < j; ++k) {
            ranks[idx[k]] = avg_rank;
        }
        i = j;
    }
}

double pearson_corr(const std::vector<double>& a, const std::vector<double>& b) {
    const size_t n = std::min(a.size(), b.size());
    if (n < 2) return 0.0;
    double ma = 0.0, mb = 0.0;
    for (size_t i = 0; i < n; ++i) {
        ma += a[i];
        mb += b[i];
    }
    ma /= static_cast<double>(n);
    mb /= static_cast<double>(n);
    double cov = 0.0, va = 0.0, vb = 0.0;
    for (size_t i = 0; i < n; ++i) {
        double da = a[i] - ma;
        double db = b[i] - mb;
        cov += da * db;
        va += da * da;
        vb += db * db;
    }
    if (va <= 1e-18 || vb <= 1e-18) return 0.0;
    return std::clamp(cov / std::sqrt(va * vb), -1.0, 1.0);
}

std::pair<double, int> spearman_ic(const std::vector<double>& s, double sign,
                                   const std::vector<double>& fwd_ret,
                                   size_t start, size_t end) {
    if (end <= start + 1) return {0.0, 0};
    std::vector<double> xs, ys;
    xs.reserve(end - start);
    ys.reserve(end - start);
    for (size_t t = start; t + 1 < end; ++t) {
        if (std::isfinite(s[t]) && std::isfinite(fwd_ret[t + 1])) {
            xs.push_back(sign * s[t]);
            ys.push_back(fwd_ret[t + 1]);
        }
    }
    int n = static_cast<int>(xs.size());
    if (n < 3) return {0.0, n};
    std::vector<double> rx, ry;
    compute_ranks(xs, rx);
    compute_ranks(ys, ry);
    return {pearson_corr(rx, ry), n};
}

} // namespace detail

namespace {

double slice_sharpe(const std::vector<double>& rets, size_t lo, size_t hi) {
    if (hi <= lo + 1) return 0.0;
    const size_t n = hi - lo;
    double mean = 0.0;
    for (size_t i = lo; i < hi; ++i) mean += rets[i];
    mean /= static_cast<double>(n);
    double var = 0.0;
    for (size_t i = lo; i < hi; ++i) {
        double d = rets[i] - mean;
        var += d * d;
    }
    var /= static_cast<double>(n - 1);
    if (var <= 1e-18) return 0.0;
    return (mean / std::sqrt(var)) * SQRT_252;
}

double compute_dsr(const std::vector<double>& rets, int trials, double trial_sr_var) {
    const size_t n = rets.size();
    if (n < 3) return 0.0;

    double mean = 0.0;
    for (double r : rets) mean += r;
    mean /= static_cast<double>(n);

    double m2 = 0.0, m3 = 0.0, m4 = 0.0;
    for (double r : rets) {
        double d = r - mean;
        double d2 = d * d;
        m2 += d2;
        m3 += d2 * d;
        m4 += d2 * d2;
    }
    double var = m2 / static_cast<double>(n - 1);
    if (var <= 1e-18) return 0.0;
    double sd = std::sqrt(var);
    double sr_hat = mean / sd; // non-annualized Sharpe

    double pop_var = m2 / static_cast<double>(n);
    double pop_sd = std::sqrt(pop_var);
    double gamma3 = (pop_sd > 1e-18) ? ((m3 / static_cast<double>(n)) / (pop_sd * pop_sd * pop_sd)) : 0.0;
    double gamma4 = (pop_sd > 1e-18) ? ((m4 / static_cast<double>(n)) / (pop_var * pop_var)) : 3.0;

    double sr0 = 0.0;
    if (trials > 1) {
        double dn = static_cast<double>(trials);
        double z1 = normal_inv_cdf(1.0 - 1.0 / dn);
        double z2 = normal_inv_cdf(1.0 - 1.0 / (dn * E_CONST));
        double emax = (1.0 - EULER_GAMMA) * z1 + EULER_GAMMA * z2;
        double v_sr = (trial_sr_var > 1e-12) ? trial_sr_var : (1.0 / static_cast<double>(n));
        sr0 = std::sqrt(v_sr) * emax;
    }

    double numer_var = 1.0 - gamma3 * sr_hat + ((gamma4 - 1.0) / 4.0) * sr_hat * sr_hat;
    double denom = std::sqrt(std::max(1e-12, numer_var / static_cast<double>(n - 1)));
    return normal_cdf((sr_hat - sr0) / denom);
}

} // namespace

namespace detail {

std::pair<size_t, size_t> resolve_date_range(const std::vector<std::string>& dates,
                                             const std::string& from,
                                             const std::string& to) {
    const size_t n = dates.size();
    if (n == 0) return {0, 0};
    size_t start = 0;
    size_t end = n;
    if (!from.empty()) {
        auto it = std::lower_bound(dates.begin(), dates.end(), from);
        start = static_cast<size_t>(it - dates.begin());
    }
    if (!to.empty()) {
        auto it = std::upper_bound(dates.begin(), dates.end(), to);
        end = static_cast<size_t>(it - dates.begin());
    }
    if (start > end) start = end;
    return {start, end};
}

SignalStats compute_single_signal_stats(const Dataset& ds, const SignalDef& def,
                                        const EvaluatedSignal& es,
                                        size_t start, size_t end,
                                        double cost_bps, double train_frac) {
    SignalStats st;
    st.id = def.id;
    st.name = def.name;
    st.family = def.family;

    if (end <= start + 1) return st;
    const size_t m = end - start;
    const size_t n_ret = m - 1;

    auto [ic, ic_n] = spearman_ic(es.values, def.sign, ds.target_returns, start, end);
    st.ic = ic;
    st.n = ic_n;
    if (ic_n > 2 && std::abs(ic) < 1.0 - 1e-12) {
        st.ic_t = ic * std::sqrt(static_cast<double>(ic_n - 2)) / std::sqrt(1.0 - ic * ic);
    }

    std::vector<double> rets(n_ret, 0.0);
    std::vector<double> brets(n_ret, 0.0);
    double eq = 1.0, peak = 1.0, maxdd = 0.0;
    double exp_sum = 0.0;
    int active_days = 0, hit_days = 0;
    const double cost_mult = cost_bps / 1e4;

    for (size_t k = 0; k < m; ++k) {
        exp_sum += std::abs(es.positions[start + k]);
    }
    st.exposure = exp_sum / static_cast<double>(m);

    for (size_t k = 1; k < m; ++k) {
        double p_prev = es.positions[start + k - 1];
        double p_prev2 = (k >= 2) ? es.positions[start + k - 2] : 0.0;
        double R = ds.target_returns[start + k];
        if (!std::isfinite(R)) R = 0.0;
        double r = p_prev * R - cost_mult * std::abs(p_prev - p_prev2);
        rets[k - 1] = r;
        brets[k - 1] = R;

        if (std::abs(p_prev) > 1e-12) {
            ++active_days;
            if (r > 0.0) ++hit_days;
        }
        eq *= (1.0 + r);
        if (eq > peak) peak = eq;
        double dd = (peak > 0.0) ? (eq / peak - 1.0) : 0.0;
        if (dd < maxdd) maxdd = dd;
    }

    st.hit_rate = (active_days > 0) ? (static_cast<double>(hit_days) / static_cast<double>(active_days)) : 0.0;
    st.maxdd = maxdd;
    if (eq > 0.0 && n_ret > 0) {
        st.cagr = std::pow(eq, 252.0 / static_cast<double>(n_ret)) - 1.0;
    }
    st.sharpe = slice_sharpe(rets, 0, n_ret);

    double tf = std::clamp(train_frac, 0.0, 1.0);
    size_t split = static_cast<size_t>(std::floor(static_cast<double>(n_ret) * tf));
    st.is_sharpe = slice_sharpe(rets, 0, split);
    st.oos_sharpe = slice_sharpe(rets, split, n_ret);
    st.corr_bench = pearson_corr(rets, brets);

    return st;
}

BacktestResult run_backtest_from_positions(const Dataset& ds, const Pack& pack,
                                           const EvaluatedPack& eval,
                                           const std::vector<size_t>& active_indices,
                                           std::vector<double> positions,
                                           size_t start, size_t end,
                                           double cost_bps, double train_frac,
                                           int64_t elapsed_us_start_ns) {
    const auto t0 = std::chrono::steady_clock::now();
    BacktestResult res;
    if (end <= start) {
        res.stats.elapsed_us = 0;
        return res;
    }

    const size_t m = end - start;
    res.dates.assign(ds.dates.begin() + static_cast<ptrdiff_t>(start),
                     ds.dates.begin() + static_cast<ptrdiff_t>(end));
    res.position = std::move(positions);
    res.position.resize(m, 0.0);
    res.equity.assign(m, 1.0);
    res.bench.assign(m, 1.0);
    res.drawdown.assign(m, 0.0);
    res.bench_drawdown.assign(m, 0.0);
    res.rolling_sharpe.assign(m, PQ_NAN);

    const size_t n_ret = (m > 1) ? (m - 1) : 0;
    std::vector<double> strat_ret(n_ret, 0.0);
    std::vector<double> bench_ret(n_ret, 0.0);

    double eq = 1.0, b_eq = 1.0;
    double eq_peak = 1.0, b_peak = 1.0;
    double maxdd = 0.0, b_maxdd = 0.0;
    double turn_sum = 0.0;
    double exp_sum = std::abs(res.position[0]);
    int trades = 0;
    int active_days = 0, hit_days = 0;
    const double cost_mult = cost_bps / 1e4;

    std::string cur_ym = res.dates[0].size() >= 7 ? res.dates[0].substr(0, 7) : res.dates[0];
    double m_strat_eq = 1.0, m_bench_eq = 1.0;

    for (size_t k = 1; k < m; ++k) {
        double p_prev = res.position[k - 1];
        double p_prev2 = (k >= 2) ? res.position[k - 2] : 0.0;
        double turn = std::abs(p_prev - p_prev2);
        turn_sum += turn;
        if (turn > 1e-6) ++trades;
        exp_sum += std::abs(res.position[k]);

        double R = ds.target_returns[start + k];
        if (!std::isfinite(R)) R = 0.0;
        double r = p_prev * R - cost_mult * turn;

        strat_ret[k - 1] = r;
        bench_ret[k - 1] = R;

        if (std::abs(p_prev) > 1e-12) {
            ++active_days;
            if (r > 0.0) ++hit_days;
        }

        eq *= (1.0 + r);
        b_eq *= (1.0 + R);
        res.equity[k] = eq;
        res.bench[k] = b_eq;

        if (eq > eq_peak) eq_peak = eq;
        if (b_eq > b_peak) b_peak = b_eq;
        double dd = (eq_peak > 0.0) ? (eq / eq_peak - 1.0) : 0.0;
        double bdd = (b_peak > 0.0) ? (b_eq / b_peak - 1.0) : 0.0;
        res.drawdown[k] = dd;
        res.bench_drawdown[k] = bdd;
        if (dd < maxdd) maxdd = dd;
        if (bdd < b_maxdd) b_maxdd = bdd;

        std::string ym = res.dates[k].size() >= 7 ? res.dates[k].substr(0, 7) : res.dates[k];
        if (ym != cur_ym) {
            res.monthly.push_back({cur_ym, m_strat_eq - 1.0, m_bench_eq - 1.0});
            cur_ym = ym;
            m_strat_eq = 1.0 + r;
            m_bench_eq = 1.0 + R;
        } else {
            m_strat_eq *= (1.0 + r);
            m_bench_eq *= (1.0 + R);
        }
    }
    res.monthly.push_back({cur_ym, m_strat_eq - 1.0, m_bench_eq - 1.0});

    if (n_ret > 0) {
        constexpr size_t RWIN = 63;
        constexpr size_t RMIN = 32;
        double sum = 0.0, sum_sq = 0.0;
        for (size_t i = 0; i < n_ret; ++i) {
            sum += strat_ret[i];
            sum_sq += strat_ret[i] * strat_ret[i];
            if (i >= RWIN) {
                double old = strat_ret[i - RWIN];
                sum -= old;
                sum_sq -= old * old;
            }
            size_t cnt = std::min(i + 1, RWIN);
            if (cnt >= RMIN) {
                double dc = static_cast<double>(cnt);
                double mean = sum / dc;
                double var = (sum_sq - sum * mean) / (dc - 1.0);
                if (var > 1e-18) {
                    res.rolling_sharpe[i + 1] = (mean / std::sqrt(var)) * SQRT_252;
                }
            }
        }
    }

    double tf = std::clamp(train_frac, 0.0, 1.0);
    size_t split_day = std::min(m - 1, static_cast<size_t>(std::floor(static_cast<double>(m) * tf)));
    res.split_date = res.dates[split_day];

    BacktestStats& st = res.stats;
    st.maxdd = maxdd;
    st.bench_maxdd = b_maxdd;
    st.exposure = exp_sum / static_cast<double>(m);
    st.trades = trades;
    st.hit_rate = (active_days > 0) ? (static_cast<double>(hit_days) / static_cast<double>(active_days)) : 0.0;

    if (n_ret > 0) {
        st.turnover = (turn_sum / static_cast<double>(n_ret)) * 252.0;
        if (eq > 0.0) st.cagr = std::pow(eq, 252.0 / static_cast<double>(n_ret)) - 1.0;
        if (b_eq > 0.0) st.bench_cagr = std::pow(b_eq, 252.0 / static_cast<double>(n_ret)) - 1.0;
        if (maxdd < -1e-12) st.calmar = st.cagr / (-maxdd);
    }

    if (n_ret >= 2) {
        double mean_r = 0.0, mean_b = 0.0;
        for (size_t i = 0; i < n_ret; ++i) {
            mean_r += strat_ret[i];
            mean_b += bench_ret[i];
        }
        mean_r /= static_cast<double>(n_ret);
        mean_b /= static_cast<double>(n_ret);

        double var_r = 0.0, var_b = 0.0, cov_rb = 0.0;
        double down_sq = 0.0;
        double mean_diff = mean_r - mean_b;
        double var_diff = 0.0;

        for (size_t i = 0; i < n_ret; ++i) {
            double dr = strat_ret[i] - mean_r;
            double db = bench_ret[i] - mean_b;
            var_r += dr * dr;
            var_b += db * db;
            cov_rb += dr * db;
            if (strat_ret[i] < 0.0) down_sq += strat_ret[i] * strat_ret[i];
            double dd = (strat_ret[i] - bench_ret[i]) - mean_diff;
            var_diff += dd * dd;
        }
        double dn1 = static_cast<double>(n_ret - 1);
        var_r /= dn1;
        var_b /= dn1;
        cov_rb /= dn1;
        var_diff /= dn1;

        double sd_r = std::sqrt(std::max(0.0, var_r));
        double sd_b = std::sqrt(std::max(0.0, var_b));
        double sd_diff = std::sqrt(std::max(0.0, var_diff));
        double down_dev = std::sqrt(down_sq / static_cast<double>(n_ret));

        st.vol = sd_r * SQRT_252;
        st.bench_vol = sd_b * SQRT_252;
        if (sd_r > 1e-12) {
            st.sharpe = (mean_r / sd_r) * SQRT_252;
            st.t_stat = (mean_r / sd_r) * std::sqrt(static_cast<double>(n_ret));
        }
        if (sd_b > 1e-12) {
            st.bench_sharpe = (mean_b / sd_b) * SQRT_252;
        }
        if (down_dev > 1e-12) {
            st.sortino = (mean_r / down_dev) * SQRT_252;
        }
        if (var_b > 1e-18) {
            st.beta = cov_rb / var_b;
            st.alpha = (mean_r - st.beta * mean_b) * 252.0;
        }
        if (sd_diff > 1e-12) {
            st.info_ratio = (mean_diff / sd_diff) * SQRT_252;
        }

        size_t split_ret = static_cast<size_t>(std::floor(static_cast<double>(n_ret) * tf));
        st.is_sharpe = slice_sharpe(strat_ret, 0, split_ret);
        st.oos_sharpe = slice_sharpe(strat_ret, split_ret, n_ret);
    }

    res.per_signal.reserve(active_indices.size());
    std::vector<double> trial_non_ann_srs;
    trial_non_ann_srs.reserve(active_indices.size());
    for (size_t idx : active_indices) {
        auto ss = compute_single_signal_stats(
            ds, pack.signals[idx], eval.signals[idx], start, end, cost_bps, train_frac);
        trial_non_ann_srs.push_back(ss.sharpe / SQRT_252);
        res.per_signal.push_back(std::move(ss));
    }

    double trial_sr_var = 0.0;
    if (trial_non_ann_srs.size() >= 2) {
        double m_sr = 0.0;
        for (double v : trial_non_ann_srs) m_sr += v;
        m_sr /= static_cast<double>(trial_non_ann_srs.size());
        for (double v : trial_non_ann_srs) {
            double d = v - m_sr;
            trial_sr_var += d * d;
        }
        trial_sr_var /= static_cast<double>(trial_non_ann_srs.size() - 1);
    }

    int trials = (pack.trials > 0) ? pack.trials : std::max(1, static_cast<int>(pack.signals.size()));
    st.deflated_sharpe = compute_dsr(strat_ret, trials, trial_sr_var);

    if (elapsed_us_start_ns > 0) {
        auto now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        st.elapsed_us = (now_ns - elapsed_us_start_ns) / 1000;
    } else {
        st.elapsed_us = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - t0).count();
    }

    return res;
}

} // namespace detail

EvaluatedPack evaluate_signals(const Dataset& ds, const Pack& pack) {
    EvaluatedPack ep;
    ep.signals.reserve(pack.signals.size());
    const size_t n = ds.dates.size();

    for (size_t idx = 0; idx < pack.signals.size(); ++idx) {
        const SignalDef& def = pack.signals[idx];
        EvaluatedSignal es;
        es.id = def.id;
        es.values = evaluate_expr(ds, def.expr_json);
        es.positions.assign(n, 0.0);
        es.valid.assign(n, 0);

        const RuleDef& rule = def.rule;
        if (rule.type == "linear") {
            double cap = (rule.cap > 1e-12) ? rule.cap : 2.0;
            for (size_t i = 0; i < n; ++i) {
                if (std::isfinite(es.values[i])) {
                    es.valid[i] = 1;
                    es.positions[i] = std::clamp(def.sign * es.values[i] / cap, -1.0, 1.0);
                }
            }
        } else if (rule.type == "threshold") {
            double state = 0.0;
            for (size_t i = 0; i < n; ++i) {
                if (!std::isfinite(es.values[i])) {
                    es.positions[i] = 0.0;
                    es.valid[i] = 0;
                    continue;
                }
                es.valid[i] = 1;
                double v = def.sign * es.values[i];
                if (state == 0.0) {
                    if (v > rule.enter) state = 1.0;
                    else if (rule.allow_short && v < -rule.enter) state = -1.0;
                } else if (state > 0.0) {
                    if (rule.allow_short && v < -rule.enter) state = -1.0;
                    else if (v < rule.exit) state = 0.0;
                } else { // state < 0.0
                    if (v > rule.enter) state = 1.0;
                    else if (v > -rule.exit) state = 0.0;
                }
                es.positions[i] = state;
            }
        } else if (rule.type == "quantile") {
            std::vector<double> oriented(n, PQ_NAN);
            for (size_t i = 0; i < n; ++i) {
                if (std::isfinite(es.values[i])) {
                    oriented[i] = def.sign * es.values[i];
                }
            }
            int win = (rule.win > 1) ? rule.win : pack.zwindow;
            auto rk = detail::rolling_rank(oriented, win);
            for (size_t i = 0; i < n; ++i) {
                if (std::isfinite(rk[i])) {
                    es.valid[i] = 1;
                    if (rk[i] > rule.hi) {
                        es.positions[i] = 1.0;
                    } else if (rk[i] < rule.lo) {
                        es.positions[i] = rule.allow_short ? -1.0 : 0.0;
                    } else {
                        es.positions[i] = 0.0;
                    }
                }
            }
        } else {
            throw std::runtime_error("unknown rule type: " + rule.type);
        }

        ep.index_by_id.emplace(def.id, idx);
        ep.signals.push_back(std::move(es));
    }

    return ep;
}

std::vector<SignalStats> scan(const Dataset& ds, const Pack& pack, const EvaluatedPack& eval,
                              const ScanRequest& req) {
    auto [start, end] = detail::resolve_date_range(ds.dates, req.from, req.to);
    std::vector<SignalStats> rows;
    rows.reserve(pack.signals.size());
    for (size_t i = 0; i < pack.signals.size(); ++i) {
        rows.push_back(detail::compute_single_signal_stats(
            ds, pack.signals[i], eval.signals[i], start, end, req.cost_bps, req.train_frac));
    }
    return rows;
}

BacktestResult backtest(const Dataset& ds, const Pack& pack, const EvaluatedPack& eval,
                        const BacktestRequest& req) {
    const auto t0_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();

    auto [start, end] = detail::resolve_date_range(ds.dates, req.from, req.to);
    if (end <= start) {
        BacktestResult res;
        res.stats.elapsed_us = 0;
        return res;
    }

    const size_t m = end - start;

    std::vector<std::pair<size_t, double>> active;
    std::vector<size_t> active_indices;
    if (req.signals.empty()) {
        active.reserve(pack.signals.size());
        active_indices.reserve(pack.signals.size());
        for (size_t i = 0; i < pack.signals.size(); ++i) {
            active.emplace_back(i, pack.signals[i].weight);
            active_indices.push_back(i);
        }
    } else {
        active.reserve(req.signals.size());
        active_indices.reserve(req.signals.size());
        for (const auto& sw : req.signals) {
            auto it = eval.index_by_id.find(sw.id);
            if (it != eval.index_by_id.end()) {
                active.emplace_back(it->second, sw.weight);
                active_indices.push_back(it->second);
            }
        }
    }

    std::vector<double> positions(m, 0.0);
    const bool mode_long_only = (req.mode == "long_only");
    const bool mode_long_bias = (req.mode == "long_bias");

    for (size_t k = 0; k < m; ++k) {
        const size_t t = start + k;
        double num = 0.0;
        double den = 0.0;
        for (const auto& [idx, w] : active) {
            if (eval.signals[idx].valid[t]) {
                num += w * eval.signals[idx].positions[t];
                den += std::abs(w);
            }
        }
        double p_comp = (den > 1e-12) ? (num / den) : 0.0;
        p_comp = std::clamp(p_comp, -1.0, 1.0);
        if (mode_long_only) {
            positions[k] = std::max(p_comp, 0.0);
        } else if (mode_long_bias) {
            positions[k] = 0.5 + 0.5 * p_comp;
        } else {
            positions[k] = p_comp;
        }
    }

    return detail::run_backtest_from_positions(
        ds, pack, eval, active_indices, std::move(positions),
        start, end, req.cost_bps, req.train_frac, t0_ns);
}

} // namespace pq
