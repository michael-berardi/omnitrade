#include "internal.hpp"
#include "pq/engine.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <vector>

namespace pq {

namespace detail {

constexpr size_t RECOMPUTE_STRIDE = 256;

std::vector<double> rolling_sma(const std::vector<double>& x, int win) {
    const size_t n = x.size();
    std::vector<double> out(n, PQ_NAN);
    if (n == 0 || win <= 0) return out;
    const size_t w = static_cast<size_t>(win);
    const size_t min_obs = static_cast<size_t>(std::max(1, win / 2));

    double sum = 0.0;
    size_t cnt = 0;
    size_t steps_since_recompute = 0;

    for (size_t i = 0; i < n; ++i) {
        if (steps_since_recompute >= RECOMPUTE_STRIDE) {
            sum = 0.0;
            cnt = 0;
            size_t start = (i + 1 > w) ? (i + 1 - w) : 0;
            for (size_t k = start; k <= i; ++k) {
                if (std::isfinite(x[k])) {
                    sum += x[k];
                    ++cnt;
                }
            }
            steps_since_recompute = 0;
        } else {
            if (std::isfinite(x[i])) {
                sum += x[i];
                ++cnt;
            }
            if (i >= w && std::isfinite(x[i - w])) {
                sum -= x[i - w];
                --cnt;
            }
            ++steps_since_recompute;
        }
        if (std::isfinite(x[i]) && cnt >= min_obs) {
            out[i] = sum / static_cast<double>(cnt);
        }
    }
    return out;
}

static void rolling_mean_std(const std::vector<double>& x, int win,
                             std::vector<double>* out_mean,
                             std::vector<double>* out_std) {
    const size_t n = x.size();
    if (out_mean) out_mean->assign(n, PQ_NAN);
    if (out_std) out_std->assign(n, PQ_NAN);
    if (n == 0 || win <= 1) return;

    const size_t w = static_cast<size_t>(win);
    const size_t min_obs = static_cast<size_t>(std::max(2, win / 2));

    double anchor = 0.0;
    bool has_anchor = false;
    double sum = 0.0;
    double sum_sq = 0.0;
    size_t cnt = 0;
    size_t steps_since_recompute = 0;

    for (size_t i = 0; i < n; ++i) {
        if (steps_since_recompute >= RECOMPUTE_STRIDE || (!has_anchor && std::isfinite(x[i]))) {
            size_t start = (i + 1 > w) ? (i + 1 - w) : 0;
            double mean_est = 0.0;
            size_t c = 0;
            for (size_t k = start; k <= i; ++k) {
                if (std::isfinite(x[k])) {
                    mean_est += x[k];
                    ++c;
                }
            }
            anchor = (c > 0) ? (mean_est / static_cast<double>(c)) : 0.0;
            has_anchor = (c > 0);
            sum = 0.0;
            sum_sq = 0.0;
            cnt = 0;
            for (size_t k = start; k <= i; ++k) {
                if (std::isfinite(x[k])) {
                    double d = x[k] - anchor;
                    sum += d;
                    sum_sq += d * d;
                    ++cnt;
                }
            }
            steps_since_recompute = 0;
        } else {
            if (std::isfinite(x[i])) {
                double d = x[i] - anchor;
                sum += d;
                sum_sq += d * d;
                ++cnt;
            }
            if (i >= w && std::isfinite(x[i - w])) {
                double d = x[i - w] - anchor;
                sum -= d;
                sum_sq -= d * d;
                --cnt;
            }
            ++steps_since_recompute;
        }

        if (std::isfinite(x[i]) && cnt >= min_obs) {
            double dc = static_cast<double>(cnt);
            double mean_shift = sum / dc;
            double var = (sum_sq - sum * mean_shift) / (dc - 1.0);
            if (var < 0.0 && var > -1e-12) var = 0.0;
            if (var >= 0.0) {
                if (out_mean) (*out_mean)[i] = anchor + mean_shift;
                if (out_std) (*out_std)[i] = std::sqrt(var);
            }
        }
    }
}

std::vector<double> rolling_vol(const std::vector<double>& x, int win) {
    std::vector<double> sd;
    rolling_mean_std(x, win, nullptr, &sd);
    return sd;
}

std::vector<double> rolling_zscore(const std::vector<double>& x, int win) {
    const size_t n = x.size();
    std::vector<double> mean, sd;
    rolling_mean_std(x, win, &mean, &sd);
    std::vector<double> out(n, PQ_NAN);
    for (size_t i = 0; i < n; ++i) {
        if (std::isfinite(x[i]) && std::isfinite(mean[i]) && std::isfinite(sd[i]) && sd[i] > 1e-12) {
            out[i] = (x[i] - mean[i]) / sd[i];
        }
    }
    return out;
}

std::vector<double> rolling_rank(const std::vector<double>& x, int win) {
    const size_t n = x.size();
    std::vector<double> out(n, PQ_NAN);
    if (n == 0 || win <= 1) return out;
    const size_t w = static_cast<size_t>(win);
    const size_t min_obs = static_cast<size_t>(std::max(2, win / 2));

    std::vector<double> sorted;
    sorted.reserve(w + 1);

    for (size_t i = 0; i < n; ++i) {
        if (i >= w && std::isfinite(x[i - w])) {
            double old_v = x[i - w];
            auto it = std::lower_bound(sorted.begin(), sorted.end(), old_v);
            if (it != sorted.end()) {
                sorted.erase(it);
            }
        }
        if (std::isfinite(x[i])) {
            double v = x[i];
            auto it = std::lower_bound(sorted.begin(), sorted.end(), v);
            sorted.insert(it, v);

            if (sorted.size() >= min_obs) {
                auto lo = std::lower_bound(sorted.begin(), sorted.end(), v);
                auto hi = std::upper_bound(sorted.begin(), sorted.end(), v);
                double less = static_cast<double>(lo - sorted.begin());
                double eq = static_cast<double>(hi - lo);
                double denom = static_cast<double>(sorted.size() - 1);
                out[i] = (less + 0.5 * (eq - 1.0)) / denom;
            }
        }
    }
    return out;
}

std::vector<double> rolling_corr(const std::vector<double>& a, const std::vector<double>& b, int win) {
    const size_t n = std::min(a.size(), b.size());
    std::vector<double> out(n, PQ_NAN);
    if (n == 0 || win <= 1) return out;

    const size_t w = static_cast<size_t>(win);
    const size_t min_obs = static_cast<size_t>(std::max(2, win / 2));

    double anc_a = 0.0, anc_b = 0.0;
    bool has_anc = false;
    double sa = 0.0, sb = 0.0, saa = 0.0, sbb = 0.0, sab = 0.0;
    size_t cnt = 0;
    size_t steps = 0;

    for (size_t i = 0; i < n; ++i) {
        bool valid_i = std::isfinite(a[i]) && std::isfinite(b[i]);
        if (steps >= RECOMPUTE_STRIDE || (!has_anc && valid_i)) {
            size_t start = (i + 1 > w) ? (i + 1 - w) : 0;
            double ma = 0.0, mb = 0.0;
            size_t c = 0;
            for (size_t k = start; k <= i; ++k) {
                if (std::isfinite(a[k]) && std::isfinite(b[k])) {
                    ma += a[k];
                    mb += b[k];
                    ++c;
                }
            }
            anc_a = (c > 0) ? (ma / static_cast<double>(c)) : 0.0;
            anc_b = (c > 0) ? (mb / static_cast<double>(c)) : 0.0;
            has_anc = (c > 0);
            sa = sb = saa = sbb = sab = 0.0;
            cnt = 0;
            for (size_t k = start; k <= i; ++k) {
                if (std::isfinite(a[k]) && std::isfinite(b[k])) {
                    double da = a[k] - anc_a;
                    double db = b[k] - anc_b;
                    sa += da;
                    sb += db;
                    saa += da * da;
                    sbb += db * db;
                    sab += da * db;
                    ++cnt;
                }
            }
            steps = 0;
        } else {
            if (valid_i) {
                double da = a[i] - anc_a;
                double db = b[i] - anc_b;
                sa += da;
                sb += db;
                saa += da * da;
                sbb += db * db;
                sab += da * db;
                ++cnt;
            }
            if (i >= w && std::isfinite(a[i - w]) && std::isfinite(b[i - w])) {
                double da = a[i - w] - anc_a;
                double db = b[i - w] - anc_b;
                sa -= da;
                sb -= db;
                saa -= da * da;
                sbb -= db * db;
                sab -= da * db;
                --cnt;
            }
            ++steps;
        }

        if (valid_i && cnt >= min_obs) {
            double dc = static_cast<double>(cnt);
            double cov = sab - (sa * sb) / dc;
            double va = saa - (sa * sa) / dc;
            double vb = sbb - (sb * sb) / dc;
            if (va > 1e-18 && vb > 1e-18) {
                double r = cov / std::sqrt(va * vb);
                out[i] = std::clamp(r, -1.0, 1.0);
            }
        }
    }
    return out;
}

} // namespace detail

namespace {

std::vector<double> eval_node(const Dataset& ds, const nlohmann::json& node) {
    const size_t n = ds.dates.size();
    if (!node.is_object()) {
        throw std::runtime_error("expr node must be a JSON object");
    }

    if (node.contains("ref")) {
        std::string id = node.at("ref").get<std::string>();
        std::string field = node.value("field", "");
        return ds.get_aligned(id, field);
    }

    std::string op = node.at("op").get<std::string>();

    if (op == "const") {
        double v = node.contains("v") ? node.at("v").get<double>() : node.at("value").get<double>();
        return std::vector<double>(n, v);
    }

    if (op == "log") {
        auto x = eval_node(ds, node.at("x"));
        std::vector<double> out(n, PQ_NAN);
        for (size_t i = 0; i < n; ++i) {
            if (std::isfinite(x[i]) && x[i] > 0.0) out[i] = std::log(x[i]);
        }
        return out;
    }

    if (op == "neg") {
        auto x = eval_node(ds, node.at("x"));
        for (size_t i = 0; i < n; ++i) {
            if (std::isfinite(x[i])) x[i] = -x[i];
        }
        return x;
    }

    if (op == "sign") {
        auto x = eval_node(ds, node.at("x"));
        std::vector<double> out(n, PQ_NAN);
        for (size_t i = 0; i < n; ++i) {
            if (std::isfinite(x[i])) {
                out[i] = (x[i] > 0.0) ? 1.0 : ((x[i] < 0.0) ? -1.0 : 0.0);
            }
        }
        return out;
    }

    if (op == "clip") {
        auto x = eval_node(ds, node.at("x"));
        double lo = node.at("lo").get<double>();
        double hi = node.at("hi").get<double>();
        for (size_t i = 0; i < n; ++i) {
            if (std::isfinite(x[i])) x[i] = std::clamp(x[i], lo, hi);
        }
        return x;
    }

    if (op == "lag") {
        auto x = eval_node(ds, node.at("x"));
        int k = node.value("n", 1);
        if (k < 0) throw std::runtime_error("lag n must be >= 0 (no lookahead)");
        std::vector<double> out(n, PQ_NAN);
        size_t uk = static_cast<size_t>(k);
        for (size_t i = uk; i < n; ++i) {
            out[i] = x[i - uk];
        }
        return out;
    }

    if (op == "diff") {
        auto x = eval_node(ds, node.at("x"));
        int k = node.value("n", 1);
        if (k <= 0) throw std::runtime_error("diff n must be > 0");
        std::vector<double> out(n, PQ_NAN);
        size_t uk = static_cast<size_t>(k);
        for (size_t i = uk; i < n; ++i) {
            if (std::isfinite(x[i]) && std::isfinite(x[i - uk])) {
                out[i] = x[i] - x[i - uk];
            }
        }
        return out;
    }

    if (op == "pct") {
        auto x = eval_node(ds, node.at("x"));
        int k = node.value("n", 1);
        if (k <= 0) throw std::runtime_error("pct n must be > 0");
        std::vector<double> out(n, PQ_NAN);
        size_t uk = static_cast<size_t>(k);
        for (size_t i = uk; i < n; ++i) {
            if (std::isfinite(x[i]) && std::isfinite(x[i - uk]) && x[i - uk] != 0.0) {
                out[i] = x[i] / x[i - uk] - 1.0;
            }
        }
        return out;
    }

    if (op == "ema") {
        auto x = eval_node(ds, node.at("x"));
        double span = node.at("span").get<double>();
        if (span <= 0.0) throw std::runtime_error("ema span must be > 0");
        double alpha = 2.0 / (span + 1.0);
        std::vector<double> out(n, PQ_NAN);
        bool init = false;
        double ema = 0.0;
        for (size_t i = 0; i < n; ++i) {
            if (std::isfinite(x[i])) {
                if (!init) {
                    ema = x[i];
                    init = true;
                } else {
                    ema = alpha * x[i] + (1.0 - alpha) * ema;
                }
                out[i] = ema;
            }
        }
        return out;
    }

    if (op == "sma") {
        auto x = eval_node(ds, node.at("x"));
        int win = node.at("win").get<int>();
        return detail::rolling_sma(x, win);
    }

    if (op == "vol") {
        auto x = eval_node(ds, node.at("x"));
        int win = node.at("win").get<int>();
        return detail::rolling_vol(x, win);
    }

    if (op == "zscore") {
        auto x = eval_node(ds, node.at("x"));
        int win = node.at("win").get<int>();
        return detail::rolling_zscore(x, win);
    }

    if (op == "rank") {
        auto x = eval_node(ds, node.at("x"));
        int win = node.at("win").get<int>();
        return detail::rolling_rank(x, win);
    }

    if (op == "corr") {
        auto a = eval_node(ds, node.at("a"));
        auto b = eval_node(ds, node.at("b"));
        int win = node.at("win").get<int>();
        return detail::rolling_corr(a, b, win);
    }

    if (op == "add" || op == "sub" || op == "mul" || op == "ratio") {
        auto a = eval_node(ds, node.at("a"));
        auto b = eval_node(ds, node.at("b"));
        std::vector<double> out(n, PQ_NAN);
        for (size_t i = 0; i < n; ++i) {
            if (!std::isfinite(a[i]) || !std::isfinite(b[i])) continue;
            if (op == "add") out[i] = a[i] + b[i];
            else if (op == "sub") out[i] = a[i] - b[i];
            else if (op == "mul") out[i] = a[i] * b[i];
            else if (op == "ratio") {
                if (b[i] != 0.0) out[i] = a[i] / b[i];
            }
        }
        return out;
    }

    throw std::runtime_error("unknown expr op: " + op);
}

} // namespace

std::vector<double> evaluate_expr(const Dataset& ds, const std::string& expr_json) {
    auto node = nlohmann::json::parse(expr_json);
    return eval_node(ds, node);
}

} // namespace pq
