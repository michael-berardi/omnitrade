#include "pq/engine.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace fs = std::filesystem;

namespace pq {

namespace {

// Howard Hinnant's civil calendar algorithms (exact, timezone-independent)
int64_t days_from_civil(int y, unsigned m, unsigned d) {
    y -= (m <= 2) ? 1 : 0;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

void civil_from_days(int64_t z, int& y, unsigned& m, unsigned& d) {
    z += 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    y = static_cast<int>(yoe) + static_cast<int>(era) * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    d = doy - (153 * mp + 2) / 5 + 1;
    m = mp + (mp < 10 ? 3 : -9);
    y += (m <= 2) ? 1 : 0;
}

double parse_double_or_nan(const std::string& tok) {
    if (tok.empty()) return PQ_NAN;
    char* end = nullptr;
    double v = std::strtod(tok.c_str(), &end);
    if (end == tok.c_str() || !std::isfinite(v)) return PQ_NAN;
    return v;
}

std::string strip_cr(std::string s) {
    if (!s.empty() && s.back() == '\r') s.pop_back();
    return s;
}

PriceSeries load_price_csv(const fs::path& path, const std::string& symbol) {
    std::ifstream f(path);
    if (!f) throw std::runtime_error("cannot open price file: " + path.string());

    PriceSeries ps;
    ps.symbol = symbol;
    std::string line;
    bool header_skipped = false;

    while (std::getline(f, line)) {
        line = strip_cr(std::move(line));
        if (line.empty()) continue;
        if (!header_skipped) {
            header_skipped = true;
            if (line.rfind("date", 0) == 0 || line.rfind("Date", 0) == 0) {
                continue;
            }
        }
        std::string cols[6];
        size_t pos = 0;
        int c = 0;
        while (c < 6) {
            size_t comma = line.find(',', pos);
            if (comma == std::string::npos) {
                cols[c++] = line.substr(pos);
                break;
            }
            cols[c++] = line.substr(pos, comma - pos);
            pos = comma + 1;
        }
        if (c < 5 || cols[0].empty()) continue;
        ps.dates.push_back(std::move(cols[0]));
        ps.open.push_back(parse_double_or_nan(cols[1]));
        ps.high.push_back(parse_double_or_nan(cols[2]));
        ps.low.push_back(parse_double_or_nan(cols[3]));
        ps.close.push_back(parse_double_or_nan(cols[4]));
        ps.volume.push_back(c >= 6 ? parse_double_or_nan(cols[5]) : PQ_NAN);
    }
    return ps;
}

Series load_series_csv(const fs::path& path, const std::string& id) {
    std::ifstream f(path);
    if (!f) throw std::runtime_error("cannot open series file: " + path.string());

    Series s;
    s.id = id;
    std::string line;
    bool header_skipped = false;

    while (std::getline(f, line)) {
        line = strip_cr(std::move(line));
        if (line.empty()) continue;
        if (!header_skipped) {
            header_skipped = true;
            if (line.rfind("date", 0) == 0 || line.rfind("Date", 0) == 0) {
                continue;
            }
        }
        size_t comma = line.find(',');
        if (comma == std::string::npos) continue;
        std::string dt = line.substr(0, comma);
        std::string val = line.substr(comma + 1);
        if (dt.empty()) continue;
        s.dates.push_back(std::move(dt));
        s.values.push_back(parse_double_or_nan(val));
    }
    return s;
}

std::vector<double> align_and_ffill(const std::vector<std::string>& target_dates,
                                    const std::vector<std::string>& src_dates,
                                    const std::vector<double>& src_values,
                                    int lag_bdays) {
    const size_t n = target_dates.size();
    const size_t m = src_dates.size();
    std::vector<double> out(n, PQ_NAN);
    if (n == 0 || m == 0) return out;

    // Shift source dates forward by lag_bdays (business days)
    std::vector<std::string> shifted;
    if (lag_bdays > 0) {
        shifted.reserve(m);
        for (const auto& d : src_dates) {
            shifted.push_back(add_business_days(d, lag_bdays));
        }
    }
    const auto& eff_dates = (lag_bdays > 0) ? shifted : src_dates;

    size_t j = 0;
    double last_val = PQ_NAN;
    bool have_val = false;
    for (size_t i = 0; i < n; ++i) {
        while (j < m && eff_dates[j] <= target_dates[i]) {
            if (std::isfinite(src_values[j])) {
                last_val = src_values[j];
                have_val = true;
            }
            ++j;
        }
        if (have_val) {
            out[i] = last_val;
        }
    }
    return out;
}

} // namespace

std::string add_business_days(const std::string& ymd, int lag) {
    if (lag <= 0 || ymd.size() < 10) return ymd;
    int y = 0;
    unsigned m = 0, d = 0;
    if (std::sscanf(ymd.c_str(), "%d-%u-%u", &y, &m, &d) != 3) {
        return ymd;
    }
    int64_t days = days_from_civil(y, m, d);
    int rem = lag;
    while (rem > 0) {
        ++days;
        int wd = static_cast<int>(((days + 4) % 7 + 7) % 7); // 0=Sun, 6=Sat
        if (wd != 0 && wd != 6) {
            --rem;
        }
    }
    civil_from_days(days, y, m, d);
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%04d-%02u-%02u", y, m, d);
    return std::string(buf);
}

const std::vector<double>& Dataset::get_aligned(const std::string& id, const std::string& field) const {
    std::string key = field.empty() ? id : (id + "\x1f" + field);
    auto it = aligned_cache.find(key);
    if (it != aligned_cache.end()) {
        return it->second;
    }

    int lag = 0;
    auto mit = meta.find(id);
    if (mit != meta.end()) {
        lag = std::max(0, mit->second.lag);
    }

    std::vector<double> aligned;
    bool use_price = !field.empty() || (raw_series.find(id) == raw_series.end() && prices.find(id) != prices.end());

    if (use_price) {
        auto pit = prices.find(id);
        if (pit == prices.end()) {
            aligned.assign(dates.size(), PQ_NAN);
        } else {
            const PriceSeries& ps = pit->second;
            const std::vector<double>* col = &ps.close;
            if (field == "open") col = &ps.open;
            else if (field == "high") col = &ps.high;
            else if (field == "low") col = &ps.low;
            else if (field == "volume") col = &ps.volume;

            if (id == target && lag == 0 && ps.dates.size() == dates.size()) {
                aligned = *col;
            } else {
                aligned = align_and_ffill(dates, ps.dates, *col, lag);
            }
        }
    } else {
        auto sit = raw_series.find(id);
        if (sit == raw_series.end()) {
            aligned.assign(dates.size(), PQ_NAN);
        } else {
            aligned = align_and_ffill(dates, sit->second.dates, sit->second.values, lag);
        }
    }

    auto [inserted, _] = aligned_cache.emplace(std::move(key), std::move(aligned));
    return inserted->second;
}

Dataset load_dataset(const std::string& data_dir, const std::string& target) {
    Dataset ds;
    ds.target = target;

    fs::path root(data_dir);
    fs::path prices_dir = root / "prices";
    fs::path series_dir = root / "series";

    if (!fs::exists(prices_dir)) {
        throw std::runtime_error("prices directory not found: " + prices_dir.string());
    }

    for (const auto& entry : fs::directory_iterator(prices_dir)) {
        if (!entry.is_regular_file()) continue;
        if (entry.path().extension() != ".csv") continue;
        std::string sym = entry.path().stem().string();
        ds.prices.emplace(sym, load_price_csv(entry.path(), sym));
    }

    auto tit = ds.prices.find(target);
    if (tit == ds.prices.end()) {
        throw std::runtime_error("target price series not found: " + target);
    }

    const PriceSeries& tps = tit->second;
    ds.dates = tps.dates;
    ds.target_close = tps.close;
    ds.target_returns.assign(ds.dates.size(), PQ_NAN);
    for (size_t i = 1; i < ds.dates.size(); ++i) {
        if (std::isfinite(ds.target_close[i]) && std::isfinite(ds.target_close[i - 1]) &&
            ds.target_close[i - 1] != 0.0) {
            ds.target_returns[i] = ds.target_close[i] / ds.target_close[i - 1] - 1.0;
        }
    }

    if (fs::exists(series_dir)) {
        fs::path meta_path = series_dir / "_meta.json";
        if (fs::exists(meta_path)) {
            std::ifstream mf(meta_path);
            if (mf) {
                auto mj = nlohmann::json::parse(mf);
                if (mj.is_object()) {
                    for (auto& [k, v] : mj.items()) {
                        if (!v.is_object()) continue;
                        SeriesMeta sm;
                        sm.name = v.value("name", k);
                        sm.source = v.value("source", "");
                        sm.lag = v.value("lag", 0);
                        ds.meta.emplace(k, std::move(sm));
                    }
                }
            }
        }

        for (const auto& entry : fs::directory_iterator(series_dir)) {
            if (!entry.is_regular_file()) continue;
            if (entry.path().extension() != ".csv") continue;
            std::string id = entry.path().stem().string();
            ds.raw_series.emplace(id, load_series_csv(entry.path(), id));
        }
    }

    return ds;
}

} // namespace pq
