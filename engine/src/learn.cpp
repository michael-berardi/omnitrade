#include "internal.hpp"
#include "pq/engine.hpp"

#include <nlohmann/json.hpp>
#include <sodium.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <numeric>
#include <string>
#include <vector>

namespace pq {

namespace {

// Weighted Pearson correlation of already-ranked vectors rx, ry with positive weights w.
double weighted_pearson(const std::vector<double>& rx,
                        const std::vector<double>& ry,
                        const std::vector<double>& w,
                        double& out_n_eff) {
    const size_t n = rx.size();
    if (n < 3) {
        out_n_eff = static_cast<double>(n);
        return 0.0;
    }
    double sum_w = 0.0, sum_w2 = 0.0;
    double mean_x = 0.0, mean_y = 0.0;
    for (size_t i = 0; i < n; ++i) {
        double wi = w[i];
        sum_w += wi;
        sum_w2 += wi * wi;
        mean_x += wi * rx[i];
        mean_y += wi * ry[i];
    }
    if (sum_w <= 1e-18 || sum_w2 <= 1e-18) {
        out_n_eff = 0.0;
        return 0.0;
    }
    out_n_eff = (sum_w * sum_w) / sum_w2;
    mean_x /= sum_w;
    mean_y /= sum_w;

    double cov = 0.0, vx = 0.0, vy = 0.0;
    for (size_t i = 0; i < n; ++i) {
        double wi = w[i];
        double dx = rx[i] - mean_x;
        double dy = ry[i] - mean_y;
        cov += wi * dx * dy;
        vx += wi * dx * dx;
        vy += wi * dy * dy;
    }
    if (vx <= 1e-18 || vy <= 1e-18) return 0.0;
    return std::clamp(cov / std::sqrt(vx * vy), -1.0, 1.0);
}

// Fast scratch-reusing ranks computation
void compute_ranks_buf(const std::vector<double>& vals,
                       std::vector<double>& ranks,
                       std::vector<size_t>& idx) {
    const size_t n = vals.size();
    ranks.resize(n);
    idx.resize(n);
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

// In-place Cholesky decomposition L * L^T = A (n x n row-major, lower triangle written to L)
// and solve (L * L^T) x = b. Returns false if not positive definite.
bool solve_cholesky(const std::vector<double>& A,
                    const std::vector<double>& b,
                    std::vector<double>& x,
                    std::vector<double>& L,
                    size_t n) {
    L.assign(n * n, 0.0);
    for (size_t i = 0; i < n; ++i) {
        for (size_t j = 0; j <= i; ++j) {
            double sum = A[i * n + j];
            const double* Li = &L[i * n];
            const double* Lj = &L[j * n];
            for (size_t k = 0; k < j; ++k) {
                sum -= Li[k] * Lj[k];
            }
            if (i == j) {
                if (sum <= 1e-15 || !std::isfinite(sum)) return false;
                L[i * n + j] = std::sqrt(sum);
            } else {
                L[i * n + j] = sum / L[j * n + j];
            }
        }
    }

    // Forward substitution: L y = b
    x.resize(n);
    for (size_t i = 0; i < n; ++i) {
        double sum = b[i];
        const double* Li = &L[i * n];
        for (size_t k = 0; k < i; ++k) {
            sum -= Li[k] * x[k];
        }
        x[i] = sum / Li[i];
    }

    // Backward substitution: L^T x = y
    for (size_t ii = n; ii > 0; --ii) {
        size_t i = ii - 1;
        double sum = x[i];
        for (size_t k = i + 1; k < n; ++k) {
            sum -= L[k * n + i] * x[k];
        }
        x[i] = sum / L[i * n + i];
    }
    return true;
}

// Trailing ridge regression with 3-fold contiguous time-block CV over [win_start, win_end).
// Uses s[t] predicting R[t+1] for t in [win_start, win_end) (so t + 1 <= win_end = t_reb).
void fit_ridge_cv(const Dataset& ds,
                  const Pack& pack,
                  const EvaluatedPack& eval,
                  size_t win_start,
                  size_t win_end,
                  std::vector<double>& out_weights) {
    const size_t S = pack.signals.size();
    out_weights.assign(S, 0.0);
    if (S == 0 || win_end <= win_start + 10) {
        if (S > 0) out_weights.assign(S, 1.0 / static_cast<double>(S));
        return;
    }

    // Collect valid time indices where target_returns[t + 1] is finite
    std::vector<size_t> valid_ts;
    valid_ts.reserve(win_end - win_start);
    for (size_t t = win_start; t < win_end; ++t) {
        if (t + 1 < ds.target_returns.size() && std::isfinite(ds.target_returns[t + 1])) {
            valid_ts.push_back(t);
        }
    }
    const size_t N = valid_ts.size();
    if (N < 15) {
        out_weights.assign(S, 1.0 / static_cast<double>(S));
        return;
    }

    // Build contiguous row-major X (N x S) and y (N), imputing NaN signal values with 0.0
    std::vector<double> X(N * S, 0.0);
    std::vector<double> y(N, 0.0);
    for (size_t r = 0; r < N; ++r) {
        size_t t = valid_ts[r];
        y[r] = ds.target_returns[t + 1];
        double* row = &X[r * S];
        for (size_t j = 0; j < S; ++j) {
            if (eval.signals[j].valid[t] && std::isfinite(eval.signals[j].values[t])) {
                row[j] = pack.signals[j].sign * eval.signals[j].values[t];
            }
        }
    }

    // 3 contiguous folds
    constexpr size_t K = 3;
    std::vector<std::vector<double>> G_fold(K, std::vector<double>(S * S, 0.0));
    std::vector<std::vector<double>> b_fold(K, std::vector<double>(S, 0.0));
    std::vector<size_t> fold_lo(K), fold_hi(K);

    for (size_t f = 0; f < K; ++f) {
        fold_lo[f] = (f * N) / K;
        fold_hi[f] = ((f + 1) * N) / K;
        auto& Gf = G_fold[f];
        auto& bf = b_fold[f];
        for (size_t r = fold_lo[f]; r < fold_hi[f]; ++r) {
            const double* xr = &X[r * S];
            const double yr = y[r];
            for (size_t i = 0; i < S; ++i) {
                double xi = xr[i];
                if (xi == 0.0) continue;
                bf[i] += xi * yr;
                double* Gfi = &Gf[i * S];
                for (size_t j = i; j < S; ++j) {
                    Gfi[j] += xi * xr[j];
                }
            }
        }
        // Symmetrize lower triangle
        for (size_t i = 0; i < S; ++i) {
            for (size_t j = 0; j < i; ++j) {
                Gf[i * S + j] = Gf[j * S + i];
            }
        }
    }

    std::vector<double> G_all(S * S, 0.0);
    std::vector<double> b_all(S, 0.0);
    for (size_t f = 0; f < K; ++f) {
        for (size_t idx = 0; idx < S * S; ++idx) G_all[idx] += G_fold[f][idx];
        for (size_t i = 0; i < S; ++i) b_all[i] += b_fold[f][i];
    }

    double trace = 0.0;
    for (size_t i = 0; i < S; ++i) trace += G_all[i * S + i];
    double scale = std::max(1e-6, trace / static_cast<double>(S));

    static constexpr double LAM_MULTS[] = {0.1, 1.0, 10.0, 100.0};
    double best_lambda = LAM_MULTS[1] * scale;
    double best_mse = std::numeric_limits<double>::infinity();

    std::vector<double> G_tr(S * S);
    std::vector<double> b_tr(S);
    std::vector<double> beta(S);
    std::vector<double> L_buf(S * S);

    for (double mult : LAM_MULTS) {
        double lam = mult * scale;
        double mse_sum = 0.0;
        size_t val_cnt = 0;
        bool ok = true;

        for (size_t f = 0; f < K; ++f) {
            for (size_t idx = 0; idx < S * S; ++idx) G_tr[idx] = G_all[idx] - G_fold[f][idx];
            for (size_t i = 0; i < S; ++i) {
                G_tr[i * S + i] += lam;
                b_tr[i] = b_all[i] - b_fold[f][i];
            }
            if (!solve_cholesky(G_tr, b_tr, beta, L_buf, S)) {
                ok = false;
                break;
            }
            for (size_t r = fold_lo[f]; r < fold_hi[f]; ++r) {
                const double* xr = &X[r * S];
                double pred = 0.0;
                for (size_t j = 0; j < S; ++j) pred += xr[j] * beta[j];
                double err = y[r] - pred;
                mse_sum += err * err;
                ++val_cnt;
            }
        }
        if (ok && val_cnt > 0) {
            double mse = mse_sum / static_cast<double>(val_cnt);
            if (mse < best_mse) {
                best_mse = mse;
                best_lambda = lam;
            }
        }
    }

    // Final refit on full trailing window with best_lambda
    G_tr = G_all;
    for (size_t i = 0; i < S; ++i) G_tr[i * S + i] += best_lambda;
    if (!solve_cholesky(G_tr, b_all, beta, L_buf, S)) {
        out_weights.assign(S, 1.0 / static_cast<double>(S));
        return;
    }

    // Clip weights >= 0 and normalize
    double w_sum = 0.0;
    for (size_t i = 0; i < S; ++i) {
        double w = (std::isfinite(beta[i]) && beta[i] > 0.0) ? beta[i] : 0.0;
        out_weights[i] = w;
        w_sum += w;
    }
    if (w_sum > 1e-12) {
        for (double& w : out_weights) w /= w_sum;
    }
}

} // namespace

namespace detail {

EwIcStats compute_ew_spearman_ic(const std::vector<double>& s, double sign,
                                 const std::vector<double>& fwd_ret,
                                 size_t win_start, size_t win_end,
                                 double halflife) {
    EwIcStats out;
    if (win_end <= win_start + 2) return out;

    const double decay = std::exp(-std::log(2.0) / std::max(1.0, halflife));
    std::vector<double> xs, ys, ws;
    xs.reserve(win_end - win_start);
    ys.reserve(win_end - win_start);
    ws.reserve(win_end - win_start);

    for (size_t t = win_start; t < win_end; ++t) {
        if (t + 1 < fwd_ret.size() && std::isfinite(s[t]) && std::isfinite(fwd_ret[t + 1])) {
            xs.push_back(sign * s[t]);
            ys.push_back(fwd_ret[t + 1]);
            double age = static_cast<double>((win_end - 1) - t);
            ws.push_back(std::pow(decay, age));
        }
    }

    out.n = static_cast<int>(xs.size());
    if (out.n < 3) return out;

    std::vector<double> rx, ry;
    std::vector<size_t> idx;
    compute_ranks_buf(xs, rx, idx);
    compute_ranks_buf(ys, ry, idx);

    double n_eff = 0.0;
    out.ic = weighted_pearson(rx, ry, ws, n_eff);
    if (n_eff > 2.0 && std::abs(out.ic) < 1.0 - 1e-12) {
        out.ic_t = out.ic * std::sqrt(n_eff - 2.0) / std::sqrt(1.0 - out.ic * out.ic);
    }
    return out;
}

} // namespace detail

LearnResult learn(const Dataset& ds, const Pack& pack, const EvaluatedPack& eval,
                  const LearnRequest& req) {
    const auto t0_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();

    LearnResult out;
    auto [start, end] = detail::resolve_date_range(ds.dates, req.from, req.to);
    if (end <= start) return out;

    const size_t m = end - start;
    const size_t S = pack.signals.size();
    const int rebalance = std::max(1, req.rebalance);
    const size_t lookback = static_cast<size_t>(std::max(10, req.lookback));
    const double halflife = std::max(1.0, req.halflife);
    const double min_t = req.min_t;
    const double decay = std::exp(-std::log(2.0) / halflife);

    const bool is_equal = (req.method == "equal");
    const bool is_ridge = (req.method == "ridge");

    // Initialize state tracking per signal
    std::vector<std::string> state(S, "active");
    std::vector<std::string> last_change(S, ds.dates[start]);
    std::vector<double> last_ic(S, 0.0);
    std::vector<double> last_ic_t(S, 0.0);
    std::vector<double> cur_w(S, S > 0 ? (1.0 / static_cast<double>(S)) : 0.0);

    // Scratch buffers for fast EW-IC evaluation
    std::vector<double> xs, ys, ws, rx, ry;
    std::vector<size_t> idx_buf;
    std::vector<double> full_y, full_ry, full_w;
    std::vector<uint8_t> full_y_valid;

    std::vector<double> positions(m, 0.0);
    const bool mode_long_only = (req.mode == "long_only");
    const bool mode_long_bias = (req.mode == "long_bias");

    for (size_t k = 0; k < m; ++k) {
        const size_t t = start + k;

        // Rebalance on k == 0, rebalance, 2*rebalance, ... using ONLY data strictly before t (t_obs + 1 <= t)
        if (k % static_cast<size_t>(rebalance) == 0 && S > 0) {
            const size_t win_end = t; // observations t_obs in [win_start, win_end) => t_obs + 1 <= t
            const size_t win_start = (win_end > lookback) ? (win_end - lookback) : 0;
            const size_t win_len = (win_end > win_start) ? (win_end - win_start) : 0;

            // Precompute return ranks + decay weights once per rebalance for the common all-valid fast path
            bool all_y_finite = (win_len >= 10);
            if (win_len > 0) {
                full_y.resize(win_len);
                full_w.resize(win_len);
                full_y_valid.resize(win_len);
                double w_cur = 1.0;
                for (size_t j = win_len; j > 0; --j) {
                    size_t off = j - 1;
                    full_w[off] = w_cur;
                    w_cur *= decay;
                    size_t t_obs = win_start + off;
                    double r = (t_obs + 1 < ds.target_returns.size()) ? ds.target_returns[t_obs + 1] : PQ_NAN;
                    if (std::isfinite(r)) {
                        full_y[off] = r;
                        full_y_valid[off] = 1;
                    } else {
                        full_y[off] = 0.0;
                        full_y_valid[off] = 0;
                        all_y_finite = false;
                    }
                }
                if (all_y_finite) {
                    compute_ranks_buf(full_y, full_ry, idx_buf);
                }
            }

            // Compute trailing EW-IC & t-stat for every signal (needed for health & ewic)
            std::vector<double> raw_ew_w(S, 0.0);
            for (size_t i = 0; i < S; ++i) {
                const auto& sv = eval.signals[i].values;
                const auto& vf = eval.signals[i].valid;
                const double sgn = pack.signals[i].sign;

                double ic = 0.0;
                double ic_t = 0.0;
                int n_obs = 0;

                if (win_len >= 3) {
                    bool all_s_valid = all_y_finite;
                    if (all_s_valid) {
                        for (size_t off = 0; off < win_len; ++off) {
                            if (!vf[win_start + off]) {
                                all_s_valid = false;
                                break;
                            }
                        }
                    }

                    if (all_s_valid) {
                        // Fast path: reuse precomputed full_ry and full_w
                        xs.resize(win_len);
                        for (size_t off = 0; off < win_len; ++off) {
                            xs[off] = sgn * sv[win_start + off];
                        }
                        n_obs = static_cast<int>(win_len);
                        compute_ranks_buf(xs, rx, idx_buf);
                        double n_eff = 0.0;
                        ic = weighted_pearson(rx, full_ry, full_w, n_eff);
                        if (n_eff > 2.0 && std::abs(ic) < 1.0 - 1e-12) {
                            ic_t = ic * std::sqrt(n_eff - 2.0) / std::sqrt(1.0 - ic * ic);
                        }
                    } else {
                        xs.clear();
                        ys.clear();
                        ws.clear();
                        for (size_t off = 0; off < win_len; ++off) {
                            size_t t_obs = win_start + off;
                            if (full_y_valid[off] && vf[t_obs] && std::isfinite(sv[t_obs])) {
                                xs.push_back(sgn * sv[t_obs]);
                                ys.push_back(full_y[off]);
                                ws.push_back(full_w[off]);
                            }
                        }
                        n_obs = static_cast<int>(xs.size());
                        if (n_obs >= 3) {
                            compute_ranks_buf(xs, rx, idx_buf);
                            compute_ranks_buf(ys, ry, idx_buf);
                            double n_eff = 0.0;
                            ic = weighted_pearson(rx, ry, ws, n_eff);
                            if (n_eff > 2.0 && std::abs(ic) < 1.0 - 1e-12) {
                                ic_t = ic * std::sqrt(n_eff - 2.0) / std::sqrt(1.0 - ic * ic);
                            }
                        }
                    }
                }

                last_ic[i] = ic;
                last_ic_t[i] = ic_t;

                // Auto-demote / auto-reinstate logic once sufficient history exists
                std::string next_state = state[i];
                if (n_obs < 10) {
                    next_state = "active";
                    raw_ew_w[i] = 1.0;
                } else if (ic > 0.0 && ic_t >= min_t) {
                    next_state = "active";
                    raw_ew_w[i] = ic;
                } else {
                    next_state = "demoted";
                    raw_ew_w[i] = 0.0;
                }

                if (next_state != state[i]) {
                    state[i] = next_state;
                    last_change[i] = ds.dates[t];
                }
            }

            // Compute rebalance weights according to method
            if (is_equal) {
                cur_w.assign(S, 1.0 / static_cast<double>(S));
            } else if (is_ridge) {
                fit_ridge_cv(ds, pack, eval, win_start, win_end, cur_w);
            } else {
                // ewic
                double sum_w = 0.0;
                for (double w : raw_ew_w) sum_w += w;
                if (sum_w > 1e-12) {
                    for (size_t i = 0; i < S; ++i) cur_w[i] = raw_ew_w[i] / sum_w;
                } else {
                    cur_w.assign(S, 0.0);
                }
            }

            // Record snapshot in weights_history
            WeightSnapshot snap;
            snap.date = ds.dates[t];
            snap.weights.reserve(S);
            for (size_t i = 0; i < S; ++i) {
                snap.weights.push_back({pack.signals[i].id, cur_w[i]});
            }
            out.weights_history.push_back(std::move(snap));
        }

        // Compute composite position for day t using cur_w
        double num = 0.0;
        double den = 0.0;
        for (size_t i = 0; i < S; ++i) {
            double w = cur_w[i];
            if (std::abs(w) > 1e-12 && eval.signals[i].valid[t]) {
                num += w * eval.signals[i].positions[t];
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

    // Populate signal_health
    out.signal_health.reserve(S);
    for (size_t i = 0; i < S; ++i) {
        SignalHealth h;
        h.id = pack.signals[i].id;
        h.state = state[i];
        h.ic_trailing = last_ic[i];
        h.ic_t = last_ic_t[i];
        h.last_change = last_change[i];
        out.signal_health.push_back(std::move(h));
    }

    std::vector<size_t> all_indices(S);
    std::iota(all_indices.begin(), all_indices.end(), 0);
    out.backtest = detail::run_backtest_from_positions(
        ds, pack, eval, all_indices, std::move(positions),
        start, end, req.cost_bps, req.train_frac, t0_ns);

    return out;
}

void save_learned_profile(const Dataset& ds, const Pack& pack, const LearnRequest& req,
                          const LearnResult& res, const std::string& out_path,
                          const std::string& passphrase, uint64_t opslim, uint64_t memlim) {
    using json = nlohmann::json;

    json weights_obj = json::object();
    if (!res.weights_history.empty()) {
        for (const auto& sw : res.weights_history.back().weights) {
            weights_obj[sw.id] = sw.weight;
        }
    }

    json health_arr = json::array();
    for (const auto& h : res.signal_health) {
        health_arr.push_back(json{
            {"id", h.id},
            {"state", h.state},
            {"ic_trailing", std::isfinite(h.ic_trailing) ? json(h.ic_trailing) : json(nullptr)},
            {"ic_t", std::isfinite(h.ic_t) ? json(h.ic_t) : json(nullptr)},
            {"last_change", h.last_change}
        });
    }

    json profile{
        {"version", 1},
        {"type", "learned_profile"},
        {"pack", pack.name},
        {"target", ds.target},
        {"asof", res.backtest.dates.empty() ? "" : res.backtest.dates.back()},
        {"method", req.method},
        {"halflife", req.halflife},
        {"rebalance", req.rebalance},
        {"lookback", req.lookback},
        {"min_t", req.min_t},
        {"weights", weights_obj},
        {"signal_health", health_arr}
    };

    std::string plain = profile.dump(2);
    struct WipeGuard {
        std::string& s;
        ~WipeGuard() {
            if (!s.empty()) sodium_memzero(&s[0], s.size());
        }
    } guard{plain};

    encrypt_bytes(plain.data(), plain.size(), out_path, passphrase, "PQV1", opslim, memlim);
}

} // namespace pq
