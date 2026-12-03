#include "internal.hpp"
#include "pq/engine.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <string>
#include <vector>

namespace pq {

namespace {

// Continued fraction for regularized incomplete beta function I_x(a, b) (Numerical Recipes / Lentz).
double betacf(double a, double b, double x) {
    constexpr int MAXIT = 200;
    constexpr double EPS = 3.0e-12;
    constexpr double FPMIN = 1.0e-300;

    double qab = a + b;
    double qap = a + 1.0;
    double qam = a - 1.0;
    double c = 1.0;
    double d = 1.0 - qab * x / qap;
    if (std::abs(d) < FPMIN) d = FPMIN;
    d = 1.0 / d;
    double h = d;

    for (int m = 1; m <= MAXIT; ++m) {
        double m2 = 2.0 * m;
        double aa = m * (b - m) * x / ((qam + m2) * (a + m2));
        d = 1.0 + aa * d;
        if (std::abs(d) < FPMIN) d = FPMIN;
        c = 1.0 + aa / c;
        if (std::abs(c) < FPMIN) c = FPMIN;
        d = 1.0 / d;
        h *= d * c;

        aa = -(a + m) * (qab + m) * x / ((a + m2) * (qap + m2));
        d = 1.0 + aa * d;
        if (std::abs(d) < FPMIN) d = FPMIN;
        c = 1.0 + aa / c;
        if (std::abs(c) < FPMIN) c = FPMIN;
        d = 1.0 / d;
        double del = d * c;
        h *= del;
        if (std::abs(del - 1.0) < EPS) break;
    }
    return h;
}

double beta_cdf(double x, double a, double b) {
    if (x <= 0.0) return 0.0;
    if (x >= 1.0) return 1.0;
    double ln_bt = std::lgamma(a + b) - std::lgamma(a) - std::lgamma(b)
                   + a * std::log(x) + b * std::log(1.0 - x);
    double bt = std::exp(ln_bt);
    if (x < (a + 1.0) / (a + b + 2.0)) {
        return bt * betacf(a, b, x) / a;
    }
    return 1.0 - bt * betacf(b, a, 1.0 - x) / b;
}

// Invert Beta(a, b) CDF at probability p in (0, 1) via bracketed Newton-bisection.
double beta_quantile(double p, double a, double b) {
    if (p <= 0.0) return 0.0;
    if (p >= 1.0) return 1.0;
    // Closed form for Beta(1, 1) = Uniform(0, 1)
    if (std::abs(a - 1.0) < 1e-12 && std::abs(b - 1.0) < 1e-12) return p;

    double lo = 0.0;
    double hi = 1.0;
    double x = a / (a + b);
    double ln_norm = std::lgamma(a + b) - std::lgamma(a) - std::lgamma(b);

    for (int iter = 0; iter < 64; ++iter) {
        double f = beta_cdf(x, a, b) - p;
        if (std::abs(f) < 1e-10) break;
        if (f < 0.0) lo = x;
        else hi = x;

        // Try Newton step using Beta PDF; fall back to bisection if out of bracket
        double pdf = 0.0;
        if (x > 1e-15 && x < 1.0 - 1e-15) {
            pdf = std::exp(ln_norm + (a - 1.0) * std::log(x) + (b - 1.0) * std::log(1.0 - x));
        }
        double next_x = (pdf > 1e-15) ? (x - f / pdf) : (0.5 * (lo + hi));
        if (next_x <= lo || next_x >= hi || !std::isfinite(next_x)) {
            next_x = 0.5 * (lo + hi);
        }
        if (std::abs(next_x - x) < 1e-10) {
            x = next_x;
            break;
        }
        x = next_x;
    }
    return std::clamp(x, 0.0, 1.0);
}

struct PastTrade {
    double abs_z;
    double net_ret;
    uint8_t hit;
};

TradeRow build_trade_row(const std::string& id,
                         const std::string& name,
                         const std::string& family,
                         const std::vector<double>& z_vals,
                         const std::vector<double>& pos_vals,
                         const std::vector<uint8_t>& valid_flags,
                         const std::vector<double>& fwd_ret,
                         size_t start,
                         size_t asof_idx,
                         size_t horizon,
                         double cost_dec,
                         double adv_usd,
                         double daily_vol,
                         double impact_k,
                         const std::vector<double>& aum_list,
                         std::vector<PastTrade>& scratch_trades,
                         std::vector<double>& scratch_az) {
    TradeRow row;
    row.id = id;
    row.name = name;
    row.family = family;

    double z_now = (valid_flags[asof_idx] && std::isfinite(z_vals[asof_idx])) ? z_vals[asof_idx] : 0.0;
    double p_now = valid_flags[asof_idx] ? pos_vals[asof_idx] : 0.0;
    if (!std::isfinite(p_now)) p_now = 0.0;
    row.signal = z_now;
    row.position = p_now;

    if (p_now > 1e-9) row.direction = "long";
    else if (p_now < -1e-9) row.direction = "short";
    else row.direction = "flat";

    // Collect strictly out-of-sample past trades whose horizon outcome is realized at or before asof_idx.
    scratch_trades.clear();
    scratch_az.clear();
    if (asof_idx >= start + horizon) {
        const size_t last_past = asof_idx - horizon;
        for (size_t t = start; t <= last_past; ++t) {
            if (!valid_flags[t]) continue;
            double pt = pos_vals[t];
            if (!std::isfinite(pt) || std::abs(pt) <= 1e-9) continue;
            double r = fwd_ret[t];
            if (!std::isfinite(r)) continue;
            double zt = z_vals[t];
            if (!std::isfinite(zt)) continue;

            double dir_sign = (pt > 0.0) ? 1.0 : -1.0;
            double signed_r = dir_sign * r;
            double az = std::abs(zt);
            scratch_trades.push_back({az, signed_r - cost_dec, static_cast<uint8_t>(signed_r > 0.0 ? 1 : 0)});
            scratch_az.push_back(az);
        }
    }

    const size_t total_past = scratch_trades.size();
    double az_now = std::abs(z_now);

    int bucket = -1; // -1 => use all past trades
    double q33 = 0.0, q67 = 0.0;
    if (total_past >= 3) {
        size_t i33 = total_past / 3;
        size_t i67 = (2 * total_past) / 3;
        std::nth_element(scratch_az.begin(), scratch_az.begin() + static_cast<ptrdiff_t>(i33), scratch_az.end());
        q33 = scratch_az[i33];
        std::nth_element(scratch_az.begin() + static_cast<ptrdiff_t>(i33),
                         scratch_az.begin() + static_cast<ptrdiff_t>(i67), scratch_az.end());
        q67 = scratch_az[i67];

        if (q67 > q33 + 1e-12) {
            if (az_now < q33) bucket = 0;
            else if (az_now < q67) bucket = 1;
            else bucket = 2;
        }
    }

    int n_bucket = 0;
    int hits = 0;
    double sum_net = 0.0;
    double sum_sq_net = 0.0;

    auto accumulate = [&](const PastTrade& tr) {
        ++n_bucket;
        hits += tr.hit;
        sum_net += tr.net_ret;
        sum_sq_net += tr.net_ret * tr.net_ret;
    };

    for (const auto& tr : scratch_trades) {
        if (bucket == -1) {
            accumulate(tr);
        } else if (bucket == 0 && tr.abs_z < q33) {
            accumulate(tr);
        } else if (bucket == 1 && tr.abs_z >= q33 && tr.abs_z < q67) {
            accumulate(tr);
        } else if (bucket == 2 && tr.abs_z >= q67) {
            accumulate(tr);
        }
    }

    // Fallback to all past trades if the selected tercile bucket happened to be empty
    if (n_bucket == 0 && total_past > 0) {
        for (const auto& tr : scratch_trades) {
            accumulate(tr);
        }
    }

    row.trades_n = n_bucket;
    double alpha = 1.0 + static_cast<double>(hits);
    double beta = 1.0 + static_cast<double>(n_bucket - hits);
    row.confidence = alpha / (alpha + beta);
    row.confidence_lo = beta_quantile(0.05, alpha, beta);
    row.confidence_hi = beta_quantile(0.95, alpha, beta);

    double mean_net = (n_bucket > 0) ? (sum_net / static_cast<double>(n_bucket)) : 0.0;
    row.edge_bps = mean_net * 1e4;
    if (n_bucket >= 2) {
        double dn = static_cast<double>(n_bucket);
        double var = (sum_sq_net - sum_net * mean_net) / (dn - 1.0);
        if (var > 1e-18) {
            double se = std::sqrt(var / dn);
            row.edge_t = mean_net / se;
        }
    }

    // Impact, capacity, optimal notional, profit_by_aum, score
    const bool is_flat = (row.direction == "flat");
    const double edge = mean_net; // decimal
    const double k_vol = impact_k * daily_vol;

    if (!is_flat && edge > 0.0 && adv_usd > 0.0 && k_vol > 1e-12) {
        double ratio_be = edge / k_vol;
        row.capacity_usd = adv_usd * ratio_be * ratio_be;
        double ratio_opt = (2.0 * edge) / (3.0 * k_vol);
        row.optimal_usd = adv_usd * ratio_opt * ratio_opt;
        double imp_opt = k_vol * std::sqrt(row.optimal_usd / adv_usd);
        row.profit_at_optimal_usd = row.optimal_usd * (edge - imp_opt);
    } else {
        row.capacity_usd = 0.0;
        row.optimal_usd = 0.0;
        row.profit_at_optimal_usd = 0.0;
    }

    row.profit_by_aum.reserve(aum_list.size());
    double abs_p = std::abs(p_now);
    for (double aum : aum_list) {
        AumProfit ap;
        ap.aum = aum;
        if (!is_flat && row.optimal_usd > 0.0 && aum > 0.0) {
            ap.size_usd = std::min(aum * abs_p, row.optimal_usd);
            double imp = (adv_usd > 0.0) ? (k_vol * std::sqrt(ap.size_usd / adv_usd)) : 0.0;
            ap.impact_bps = imp * 1e4;
            ap.exp_profit_usd = ap.size_usd * (edge - imp);
        }
        row.profit_by_aum.push_back(ap);
    }

    if (!is_flat && row.profit_at_optimal_usd > 0.0) {
        double conf_excess = std::max(0.0, row.confidence - 0.5);
        double t_factor = std::clamp(row.edge_t / 2.0, 0.0, 1.0);
        row.score = row.profit_at_optimal_usd * conf_excess * t_factor;
    } else {
        row.score = 0.0;
    }

    return row;
}

} // namespace

TradesResult trades(const Dataset& ds, const Pack& pack, const EvaluatedPack& eval,
                    const TradesRequest& req) {
    TradesResult res;
    res.target = ds.target;

    auto [start, end] = detail::resolve_date_range(ds.dates, req.from, req.to);
    if (end <= start) return res;

    const size_t asof_idx = end - 1;
    res.asof = ds.dates[asof_idx];

    const size_t horizon = static_cast<size_t>(std::max(1, req.horizon));
    const double cost_dec = req.cost_bps / 1e4;
    const double impact_k = (req.impact_k > 0.0) ? req.impact_k : 1.0;

    // 20-day ADV_usd = mean(close * volume) of target up to asof_idx (no lookahead)
    auto pit = ds.prices.find(ds.target);
    if (pit != ds.prices.end()) {
        const PriceSeries& tps = pit->second;
        const size_t win_start = (asof_idx >= 19) ? (asof_idx - 19) : 0;
        double dv_sum = 0.0;
        int dv_cnt = 0;
        for (size_t i = win_start; i <= asof_idx && i < tps.close.size() && i < tps.volume.size(); ++i) {
            double c = tps.close[i];
            double v = tps.volume[i];
            if (std::isfinite(c) && std::isfinite(v) && c > 0.0 && v > 0.0) {
                dv_sum += c * v;
                ++dv_cnt;
            }
        }
        if (dv_cnt > 0) res.adv_usd = dv_sum / static_cast<double>(dv_cnt);
    }

    // 20-day daily_vol = trailing sample std of target returns up to asof_idx (no lookahead)
    {
        const size_t vol_start = (asof_idx >= 19) ? (asof_idx - 19) : 1;
        double sum = 0.0, sum_sq = 0.0;
        int cnt = 0;
        for (size_t i = vol_start; i <= asof_idx && i < ds.target_returns.size(); ++i) {
            double r = ds.target_returns[i];
            if (std::isfinite(r)) {
                sum += r;
                sum_sq += r * r;
                ++cnt;
            }
        }
        if (cnt >= 2) {
            double dc = static_cast<double>(cnt);
            double mean = sum / dc;
            double var = (sum_sq - sum * mean) / (dc - 1.0);
            if (var > 0.0) res.daily_vol = std::sqrt(var);
        }
    }

    // Precompute horizon-day forward returns strictly up to asof_idx: fwd_ret[t] = close[t+h]/close[t] - 1
    const size_t n_dates = ds.dates.size();
    std::vector<double> fwd_ret(n_dates, PQ_NAN);
    if (asof_idx >= horizon) {
        const size_t last_past = asof_idx - horizon;
        for (size_t t = start; t <= last_past; ++t) {
            double c0 = ds.target_close[t];
            double c1 = ds.target_close[t + horizon];
            if (std::isfinite(c0) && std::isfinite(c1) && c0 != 0.0) {
                fwd_ret[t] = c1 / c0 - 1.0;
            }
        }
    }

    std::vector<double> aum_list = req.aum;
    if (aum_list.empty()) {
        aum_list = {1e5, 1e6, 1e7, 1e8, 1e9};
    }

    std::vector<PastTrade> scratch_trades;
    std::vector<double> scratch_az;
    scratch_trades.reserve(end - start);
    scratch_az.reserve(end - start);

    res.rows.reserve(pack.signals.size() + 1);

    // Individual signals
    for (size_t i = 0; i < pack.signals.size(); ++i) {
        const SignalDef& def = pack.signals[i];
        const EvaluatedSignal& es = eval.signals[i];
        res.rows.push_back(build_trade_row(
            def.id, def.name, def.family,
            es.values, es.positions, es.valid,
            fwd_ret, start, asof_idx, horizon,
            cost_dec, res.adv_usd, res.daily_vol, impact_k, aum_list,
            scratch_trades, scratch_az));
    }

    // Composite row (pack-weighted across valid signals)
    {
        std::vector<double> comp_z(n_dates, PQ_NAN);
        std::vector<double> comp_p(n_dates, 0.0);
        std::vector<uint8_t> comp_valid(n_dates, 0);

        for (size_t t = start; t <= asof_idx; ++t) {
            double p_num = 0.0, z_num = 0.0, den = 0.0;
            for (size_t i = 0; i < pack.signals.size(); ++i) {
                if (eval.signals[i].valid[t]) {
                    double w = pack.signals[i].weight;
                    p_num += w * eval.signals[i].positions[t];
                    if (std::isfinite(eval.signals[i].values[t])) {
                        z_num += w * pack.signals[i].sign * eval.signals[i].values[t];
                    }
                    den += std::abs(w);
                }
            }
            if (den > 1e-12) {
                comp_valid[t] = 1;
                comp_p[t] = std::clamp(p_num / den, -1.0, 1.0);
                comp_z[t] = z_num / den;
            }
        }

        res.rows.push_back(build_trade_row(
            "composite", "Composite", "composite",
            comp_z, comp_p, comp_valid,
            fwd_ret, start, asof_idx, horizon,
            cost_dec, res.adv_usd, res.daily_vol, impact_k, aum_list,
            scratch_trades, scratch_az));
    }

    // Sort rows by score descending (tie-break: edge_bps desc, id asc)
    std::sort(res.rows.begin(), res.rows.end(), [](const TradeRow& a, const TradeRow& b) {
        if (a.score != b.score) return a.score > b.score;
        if (a.edge_bps != b.edge_bps) return a.edge_bps > b.edge_bps;
        return a.id < b.id;
    });

    return res;
}

SummaryResult summary(const Dataset& ds, const Pack& pack, const EvaluatedPack& eval) {
    SummaryResult out;
    out.target = ds.target;
    if (!ds.dates.empty()) {
        out.asof = ds.dates.back();
        out.data.first = ds.dates.front();
        out.data.last = ds.dates.back();
    }

    // Trade book for composite + top 5 rows
    TradesResult tr = trades(ds, pack, eval, {});
    for (const auto& r : tr.rows) {
        if (r.id == "composite") {
            out.composite.direction = r.direction;
            out.composite.confidence = r.confidence;
            out.composite.expected_edge_bps = r.edge_bps;
            out.composite.optimal_usd = r.optimal_usd;
            break;
        }
    }
    const size_t top_n = std::min<size_t>(5, tr.rows.size());
    out.top_trades.assign(tr.rows.begin(), tr.rows.begin() + static_cast<ptrdiff_t>(top_n));

    // Signal health counts (trailing 504d EW-IC with halflife 126, min_t 1.0)
    if (!ds.dates.empty()) {
        const size_t n = ds.dates.size();
        const size_t win_end = (n > 0) ? (n - 1) : 0; // last usable t has t+1 < n
        const size_t win_start = (win_end > 504) ? (win_end - 504) : 0;
        for (size_t i = 0; i < pack.signals.size(); ++i) {
            auto st = detail::compute_ew_spearman_ic(
                eval.signals[i].values, pack.signals[i].sign, ds.target_returns,
                win_start, win_end, 126.0);
            if (st.n < 10 || (st.ic > 0.0 && st.ic_t >= 1.0)) {
                ++out.health.active;
            } else {
                ++out.health.demoted;
            }
        }
    }

    // Stale series: late relative to the series' own release cadence. Cadence = median calendar-day gap between
    // its last observations (daily ~1, weekly 7, monthly ~30). Stale when the gap since the last observation exceeds
    // 2x cadence + publication lag + 5 business days of slack.
    if (!out.asof.empty()) {
        auto days_between = [](const std::string& a, const std::string& b) -> int {
            auto to_days = [](const std::string& d) -> long {
                int y = std::stoi(d.substr(0, 4)), m = std::stoi(d.substr(5, 2)), dd = std::stoi(d.substr(8, 2));
                y -= m <= 2;
                long era = (y >= 0 ? y : y - 399) / 400;
                long yoe = y - era * 400;
                long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + dd - 1;
                long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
                return era * 146097 + doe;
            };
            return static_cast<int>(to_days(b) - to_days(a));
        };
        for (const auto& [sid, ser] : ds.raw_series) {
            std::vector<std::string> obs;
            for (size_t i = ser.dates.size(); i > 0 && obs.size() < 13; --i) {
                if (i - 1 < ser.values.size() && std::isfinite(ser.values[i - 1])) obs.push_back(ser.dates[i - 1]);
            }
            if (obs.empty()) { out.data.stale_series.push_back(sid); continue; }
            std::vector<int> gaps;
            for (size_t k = 0; k + 1 < obs.size(); ++k) gaps.push_back(days_between(obs[k + 1], obs[k]));
            int cadence = 1;
            if (!gaps.empty()) {
                std::nth_element(gaps.begin(), gaps.begin() + gaps.size() / 2, gaps.end());
                cadence = std::max(1, gaps[gaps.size() / 2]);
            }
            int lag = 0;
            if (auto it = ds.meta.find(sid); it != ds.meta.end()) lag = it->second.lag;
            int allowed = 2 * cadence + (lag * 7) / 5 + 7;
            if (days_between(obs.front(), out.asof) > allowed) {
                out.data.stale_series.push_back(sid);
            }
        }
        std::sort(out.data.stale_series.begin(), out.data.stale_series.end());
    }

    return out;
}

std::vector<FamilyAggregate> families(const Dataset& ds, const Pack& pack, const EvaluatedPack& eval,
                                      const ScanRequest& req) {
    auto rows = scan(ds, pack, eval, req);
    std::map<std::string, std::vector<const SignalStats*>> grouped;
    for (const auto& r : rows) {
        std::string fam = r.family.empty() ? "uncategorized" : r.family;
        grouped[fam].push_back(&r);
    }

    std::vector<FamilyAggregate> out;
    out.reserve(grouped.size());
    for (const auto& [fam, items] : grouped) {
        FamilyAggregate agg;
        agg.family = fam;
        agg.count = static_cast<int>(items.size());
        double ic_sum = 0.0, sr_sum = 0.0;
        const SignalStats* best = items.front();
        for (const SignalStats* s : items) {
            ic_sum += s->ic;
            sr_sum += s->sharpe;
            if (s->ic > best->ic || (s->ic == best->ic && s->sharpe > best->sharpe)) {
                best = s;
            }
        }
        agg.mean_ic = ic_sum / static_cast<double>(items.size());
        agg.mean_sharpe = sr_sum / static_cast<double>(items.size());
        agg.best_signal_id = best->id;
        agg.best_signal_name = best->name;
        agg.best_signal_ic = best->ic;
        agg.best_signal_sharpe = best->sharpe;
        out.push_back(std::move(agg));
    }

    std::sort(out.begin(), out.end(), [](const FamilyAggregate& a, const FamilyAggregate& b) {
        if (a.mean_ic != b.mean_ic) return a.mean_ic > b.mean_ic;
        return a.family < b.family;
    });
    return out;
}

} // namespace pq
