#include "pq/engine.hpp"

#include <httplib/httplib.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <sstream>

namespace fs = std::filesystem;

namespace pq {

namespace {

using json = nlohmann::json;

json num_or_null(double v) {
    if (std::isfinite(v)) return v;
    return nullptr;
}

json vec_to_json(const std::vector<double>& v) {
    json arr = json::array();
    for (double x : v) {
        if (std::isfinite(x)) arr.push_back(x);
        else arr.push_back(nullptr);
    }
    return arr;
}

json signal_stats_to_json(const SignalStats& s) {
    return json{
        {"id", s.id},
        {"name", s.name},
        {"family", s.family},
        {"ic", num_or_null(s.ic)},
        {"ic_t", num_or_null(s.ic_t)},
        {"hit_rate", num_or_null(s.hit_rate)},
        {"sharpe", num_or_null(s.sharpe)},
        {"is_sharpe", num_or_null(s.is_sharpe)},
        {"oos_sharpe", num_or_null(s.oos_sharpe)},
        {"cagr", num_or_null(s.cagr)},
        {"maxdd", num_or_null(s.maxdd)},
        {"corr_bench", num_or_null(s.corr_bench)},
        {"exposure", num_or_null(s.exposure)},
        {"n", s.n}
    };
}

json backtest_result_to_json(const BacktestResult& r) {
    json monthly = json::array();
    for (const auto& m : r.monthly) {
        monthly.push_back(json{
            {"ym", m.ym},
            {"ret", num_or_null(m.ret)},
            {"bench", num_or_null(m.bench)}
        });
    }
    json per_sig = json::array();
    for (const auto& s : r.per_signal) {
        per_sig.push_back(signal_stats_to_json(s));
    }
    const auto& st = r.stats;
    return json{
        {"dates", r.dates},
        {"equity", vec_to_json(r.equity)},
        {"bench", vec_to_json(r.bench)},
        {"position", vec_to_json(r.position)},
        {"drawdown", vec_to_json(r.drawdown)},
        {"bench_drawdown", vec_to_json(r.bench_drawdown)},
        {"rolling_sharpe", vec_to_json(r.rolling_sharpe)},
        {"split_date", r.split_date},
        {"stats", json{
            {"cagr", num_or_null(st.cagr)},
            {"vol", num_or_null(st.vol)},
            {"sharpe", num_or_null(st.sharpe)},
            {"sortino", num_or_null(st.sortino)},
            {"maxdd", num_or_null(st.maxdd)},
            {"calmar", num_or_null(st.calmar)},
            {"hit_rate", num_or_null(st.hit_rate)},
            {"turnover", num_or_null(st.turnover)},
            {"exposure", num_or_null(st.exposure)},
            {"trades", st.trades},
            {"bench_cagr", num_or_null(st.bench_cagr)},
            {"bench_vol", num_or_null(st.bench_vol)},
            {"bench_sharpe", num_or_null(st.bench_sharpe)},
            {"bench_maxdd", num_or_null(st.bench_maxdd)},
            {"alpha", num_or_null(st.alpha)},
            {"beta", num_or_null(st.beta)},
            {"info_ratio", num_or_null(st.info_ratio)},
            {"is_sharpe", num_or_null(st.is_sharpe)},
            {"oos_sharpe", num_or_null(st.oos_sharpe)},
            {"deflated_sharpe", num_or_null(st.deflated_sharpe)},
            {"t_stat", num_or_null(st.t_stat)},
            {"elapsed_us", st.elapsed_us}
        }},
        {"monthly", monthly},
        {"per_signal", per_sig}
    };
}

json trade_row_to_json(const TradeRow& r) {
    json pba = json::array();
    for (const auto& ap : r.profit_by_aum) {
        pba.push_back(json{
            {"aum", num_or_null(ap.aum)},
            {"size_usd", num_or_null(ap.size_usd)},
            {"exp_profit_usd", num_or_null(ap.exp_profit_usd)},
            {"impact_bps", num_or_null(ap.impact_bps)}
        });
    }
    return json{
        {"id", r.id},
        {"name", r.name},
        {"family", r.family},
        {"signal", num_or_null(r.signal)},
        {"position", num_or_null(r.position)},
        {"direction", r.direction},
        {"confidence", num_or_null(r.confidence)},
        {"confidence_lo", num_or_null(r.confidence_lo)},
        {"confidence_hi", num_or_null(r.confidence_hi)},
        {"edge_bps", num_or_null(r.edge_bps)},
        {"edge_t", num_or_null(r.edge_t)},
        {"trades_n", r.trades_n},
        {"capacity_usd", num_or_null(r.capacity_usd)},
        {"optimal_usd", num_or_null(r.optimal_usd)},
        {"profit_at_optimal_usd", num_or_null(r.profit_at_optimal_usd)},
        {"profit_by_aum", pba},
        {"score", num_or_null(r.score)}
    };
}

json trades_result_to_json(const TradesResult& r) {
    json rows = json::array();
    for (const auto& row : r.rows) {
        rows.push_back(trade_row_to_json(row));
    }
    return json{
        {"asof", r.asof},
        {"target", r.target},
        {"adv_usd", num_or_null(r.adv_usd)},
        {"daily_vol", num_or_null(r.daily_vol)},
        {"rows", rows}
    };
}

json learn_result_to_json(const LearnResult& r) {
    json j = backtest_result_to_json(r.backtest);
    json wh = json::array();
    for (const auto& snap : r.weights_history) {
        json wobj = json::object();
        for (const auto& sw : snap.weights) {
            wobj[sw.id] = num_or_null(sw.weight);
        }
        wh.push_back(json{
            {"date", snap.date},
            {"weights", wobj}
        });
    }
    json sh = json::array();
    for (const auto& h : r.signal_health) {
        sh.push_back(json{
            {"id", h.id},
            {"state", h.state},
            {"ic_trailing", num_or_null(h.ic_trailing)},
            {"ic_t", num_or_null(h.ic_t)},
            {"last_change", h.last_change}
        });
    }
    j["weights_history"] = std::move(wh);
    j["signal_health"] = std::move(sh);
    return j;
}

json summary_result_to_json(const SummaryResult& s) {
    json top = json::array();
    for (const auto& r : s.top_trades) {
        top.push_back(trade_row_to_json(r));
    }
    return json{
        {"asof", s.asof},
        {"target", s.target},
        {"composite", json{
            {"direction", s.composite.direction},
            {"confidence", num_or_null(s.composite.confidence)},
            {"expected_edge_bps", num_or_null(s.composite.expected_edge_bps)},
            {"optimal_usd", num_or_null(s.composite.optimal_usd)}
        }},
        {"top_trades", top},
        {"health", json{
            {"active", s.health.active},
            {"demoted", s.health.demoted}
        }},
        {"data", json{
            {"first", s.data.first},
            {"last", s.data.last},
            {"stale_series", s.data.stale_series}
        }}
    };
}

json families_to_json(const std::vector<FamilyAggregate>& rows) {
    json arr = json::array();
    for (const auto& f : rows) {
        arr.push_back(json{
            {"family", f.family},
            {"count", f.count},
            {"mean_ic", num_or_null(f.mean_ic)},
            {"mean_sharpe", num_or_null(f.mean_sharpe)},
            {"best_signal", json{
                {"id", f.best_signal_id},
                {"name", f.best_signal_name},
                {"ic", num_or_null(f.best_signal_ic)},
                {"sharpe", num_or_null(f.best_signal_sharpe)}
            }}
        });
    }
    return json{{"families", arr}};
}

std::unordered_map<std::string, std::string> parse_query(const std::string& query) {
    std::unordered_map<std::string, std::string> out;
    size_t pos = 0;
    while (pos < query.size()) {
        size_t amp = query.find('&', pos);
        std::string part = (amp == std::string::npos) ? query.substr(pos) : query.substr(pos, amp - pos);
        size_t eq = part.find('=');
        if (eq != std::string::npos) {
            out[part.substr(0, eq)] = part.substr(eq + 1);
        } else if (!part.empty()) {
            out[part] = "";
        }
        if (amp == std::string::npos) break;
        pos = amp + 1;
    }
    return out;
}

std::mutex g_ctx_mu;
const Dataset* g_ds = nullptr;
const Pack* g_pack = nullptr;
const EvaluatedPack* g_eval = nullptr;

std::atomic<httplib::Server*> g_active_server{nullptr};

void handle_signal(int) {
    auto* srv = g_active_server.load();
    if (srv) srv->stop();
}

bool is_allowed_cors_origin(const std::string& origin) {
    return origin == "http://127.0.0.1:5173" || origin == "http://localhost:5173";
}

void apply_cors(const httplib::Request& req, httplib::Response& res) {
    auto it = req.headers.find("Origin");
    if (it != req.headers.end() && is_allowed_cors_origin(it->second)) {
        res.set_header("Access-Control-Allow-Origin", it->second);
        res.set_header("Vary", "Origin");
        res.set_header("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
        res.set_header("Access-Control-Allow-Headers", "Content-Type");
    }
}

} // namespace

std::string to_json(const SignalStats& s) {
    return signal_stats_to_json(s).dump();
}

std::string to_json(const std::vector<SignalStats>& rows) {
    json arr = json::array();
    for (const auto& s : rows) {
        arr.push_back(signal_stats_to_json(s));
    }
    return json{{"rows", arr}}.dump();
}

std::string to_json(const BacktestResult& r) {
    return backtest_result_to_json(r).dump();
}

std::string to_json(const TradesResult& r) {
    return trades_result_to_json(r).dump();
}

std::string to_json(const LearnResult& r) {
    return learn_result_to_json(r).dump();
}

std::string to_json(const SummaryResult& r) {
    return summary_result_to_json(r).dump();
}

std::string to_json(const std::vector<FamilyAggregate>& rows) {
    return families_to_json(rows).dump();
}

BacktestRequest parse_backtest_request(const std::string& json_str) {
    BacktestRequest req;
    if (json_str.empty()) return req;
    auto j = json::parse(json_str);
    if (!j.is_object()) return req;

    if (j.contains("signals") && j["signals"].is_array()) {
        for (const auto& item : j["signals"]) {
            if (item.is_object() && item.contains("id")) {
                req.signals.push_back({item.at("id").get<std::string>(), item.value("weight", 1.0)});
            } else if (item.is_string()) {
                req.signals.push_back({item.get<std::string>(), 1.0});
            }
        }
    }
    if (j.contains("mode") && j["mode"].is_string()) req.mode = j["mode"].get<std::string>();
    if (j.contains("cost_bps") && j["cost_bps"].is_number()) req.cost_bps = j["cost_bps"].get<double>();
    if (j.contains("from") && j["from"].is_string()) req.from = j["from"].get<std::string>();
    if (j.contains("to") && j["to"].is_string()) req.to = j["to"].get<std::string>();
    if (j.contains("train_frac") && j["train_frac"].is_number()) req.train_frac = j["train_frac"].get<double>();
    return req;
}

ScanRequest parse_scan_request(const std::string& json_str) {
    ScanRequest req;
    if (json_str.empty()) return req;
    auto j = json::parse(json_str);
    if (!j.is_object()) return req;
    if (j.contains("from") && j["from"].is_string()) req.from = j["from"].get<std::string>();
    if (j.contains("to") && j["to"].is_string()) req.to = j["to"].get<std::string>();
    if (j.contains("cost_bps") && j["cost_bps"].is_number()) req.cost_bps = j["cost_bps"].get<double>();
    if (j.contains("train_frac") && j["train_frac"].is_number()) req.train_frac = j["train_frac"].get<double>();
    return req;
}

TradesRequest parse_trades_request(const std::string& json_str) {
    TradesRequest req;
    if (json_str.empty()) return req;
    auto j = json::parse(json_str);
    if (!j.is_object()) return req;
    if (j.contains("from") && j["from"].is_string()) req.from = j["from"].get<std::string>();
    if (j.contains("to") && j["to"].is_string()) req.to = j["to"].get<std::string>();
    if (j.contains("cost_bps") && j["cost_bps"].is_number()) req.cost_bps = j["cost_bps"].get<double>();
    if (j.contains("impact_k") && j["impact_k"].is_number()) req.impact_k = j["impact_k"].get<double>();
    if (j.contains("horizon") && j["horizon"].is_number_integer()) req.horizon = j["horizon"].get<int>();
    if (j.contains("aum") && j["aum"].is_array()) {
        req.aum.clear();
        for (const auto& item : j["aum"]) {
            if (item.is_number()) req.aum.push_back(item.get<double>());
        }
    }
    return req;
}

LearnRequest parse_learn_request(const std::string& json_str) {
    LearnRequest req;
    if (json_str.empty()) return req;
    auto j = json::parse(json_str);
    if (!j.is_object()) return req;
    if (j.contains("from") && j["from"].is_string()) req.from = j["from"].get<std::string>();
    if (j.contains("to") && j["to"].is_string()) req.to = j["to"].get<std::string>();
    if (j.contains("method") && j["method"].is_string()) req.method = j["method"].get<std::string>();
    if (j.contains("halflife") && j["halflife"].is_number()) req.halflife = j["halflife"].get<double>();
    if (j.contains("rebalance") && j["rebalance"].is_number_integer()) req.rebalance = j["rebalance"].get<int>();
    if (j.contains("lookback") && j["lookback"].is_number_integer()) req.lookback = j["lookback"].get<int>();
    if (j.contains("min_t") && j["min_t"].is_number()) req.min_t = j["min_t"].get<double>();
    if (j.contains("cost_bps") && j["cost_bps"].is_number()) req.cost_bps = j["cost_bps"].get<double>();
    if (j.contains("mode") && j["mode"].is_string()) req.mode = j["mode"].get<std::string>();
    if (j.contains("train_frac") && j["train_frac"].is_number()) req.train_frac = j["train_frac"].get<double>();
    return req;
}

void set_default_context(const Dataset* ds, const Pack* pack, const EvaluatedPack* eval) {
    std::lock_guard<std::mutex> lk(g_ctx_mu);
    g_ds = ds;
    g_pack = pack;
    g_eval = eval;
}

std::string handle_api(const std::string& method, const std::string& path, const std::string& body) {
    const Dataset* ds = nullptr;
    const Pack* pack = nullptr;
    const EvaluatedPack* eval = nullptr;
    {
        std::lock_guard<std::mutex> lk(g_ctx_mu);
        ds = g_ds;
        pack = g_pack;
        eval = g_eval;
    }
    if (!ds || !pack || !eval) {
        if (method == "GET" && (path == "/api/health" || path.rfind("/api/health?", 0) == 0)) {
            return json{{"ok", true}, {"version", PQ_VERSION}}.dump();
        }
        return json{{"error", "engine context not initialized"}}.dump();
    }
    return handle_api(*ds, *pack, *eval, method, path, body);
}

std::string handle_api(const Dataset& ds, const Pack& pack, const EvaluatedPack& eval,
                       const std::string& method, const std::string& full_path, const std::string& body) {
    try {
        std::string path = full_path;
        std::string query;
        size_t qpos = full_path.find('?');
        if (qpos != std::string::npos) {
            path = full_path.substr(0, qpos);
            query = full_path.substr(qpos + 1);
        }

        if (method == "GET" && path == "/api/health") {
            return json{{"ok", true}, {"version", PQ_VERSION}}.dump();
        }

        if (method == "GET" && path == "/api/meta") {
            json sigs = json::array();
            for (const auto& s : pack.signals) {
                // Intentionally omit expr_json: pack definitions are NEVER sent over HTTP.
                sigs.push_back(json{
                    {"id", s.id},
                    {"name", s.name},
                    {"family", s.family},
                    {"weight", s.weight},
                    {"sign", s.sign}
                });
            }
            return json{
                {"target", ds.target},
                {"first", ds.dates.empty() ? "" : ds.dates.front()},
                {"last", ds.dates.empty() ? "" : ds.dates.back()},
                {"pack", pack.name},
                {"signals", sigs}
            }.dump();
        }

        if (method == "POST" && path == "/api/scan") {
            ScanRequest req = parse_scan_request(body);
            auto rows = scan(ds, pack, eval, req);
            return to_json(rows);
        }

        if (method == "POST" && path == "/api/backtest") {
            BacktestRequest req = parse_backtest_request(body);
            auto res = backtest(ds, pack, eval, req);
            return to_json(res);
        }

        if (method == "POST" && path == "/api/trades") {
            TradesRequest req = parse_trades_request(body);
            auto res = trades(ds, pack, eval, req);
            return to_json(res);
        }

        if (method == "POST" && path == "/api/learn") {
            LearnRequest req = parse_learn_request(body);
            auto res = learn(ds, pack, eval, req);
            return to_json(res);
        }

        if (method == "GET" && path == "/api/summary") {
            auto res = summary(ds, pack, eval);
            return to_json(res);
        }

        if (method == "GET" && path == "/api/families") {
            auto params = parse_query(query);
            ScanRequest req;
            if (params.count("from")) req.from = params["from"];
            if (params.count("to")) req.to = params["to"];
            if (params.count("cost_bps") && !params["cost_bps"].empty()) {
                req.cost_bps = std::stod(params["cost_bps"]);
            }
            auto res = families(ds, pack, eval, req);
            return to_json(res);
        }

        const std::string series_prefix = "/api/series/";
        if (method == "GET" && path.rfind(series_prefix, 0) == 0) {
            std::string id = path.substr(series_prefix.size());
            auto it = eval.index_by_id.find(id);
            if (it == eval.index_by_id.end()) {
                return json{{"error", "signal not found"}}.dump();
            }
            auto params = parse_query(query);
            std::string from = params.count("from") ? params["from"] : "";
            std::string to = params.count("to") ? params["to"] : "";

            size_t start = 0, end = ds.dates.size();
            if (!from.empty()) {
                start = static_cast<size_t>(std::lower_bound(ds.dates.begin(), ds.dates.end(), from) - ds.dates.begin());
            }
            if (!to.empty()) {
                end = static_cast<size_t>(std::upper_bound(ds.dates.begin(), ds.dates.end(), to) - ds.dates.begin());
            }
            if (start > end) start = end;

            const auto& vals = eval.signals[it->second].values;
            json jdates = json::array();
            json jvals = json::array();
            for (size_t i = start; i < end; ++i) {
                jdates.push_back(ds.dates[i]);
                if (std::isfinite(vals[i])) jvals.push_back(vals[i]);
                else jvals.push_back(nullptr);
            }
            return json{{"dates", jdates}, {"values", jvals}}.dump();
        }

        return json{{"error", "not found"}}.dump();
    } catch (const std::exception& e) {
        return json{{"error", e.what()}}.dump();
    }
}

int serve_http(const Dataset& ds, const Pack& pack, const EvaluatedPack& eval,
               const std::string& web_dir, int port) {
    httplib::Server svr;

    svr.Options(R"(/api/.*)", [](const httplib::Request& req, httplib::Response& res) {
        apply_cors(req, res);
        res.status = 204;
    });

    auto dispatch_api = [&](const httplib::Request& req, httplib::Response& res) {
        apply_cors(req, res);
        std::string full_path = req.path;
        if (!req.params.empty()) {
            full_path += "?";
            bool first = true;
            for (const auto& [k, v] : req.params) {
                if (!first) full_path += "&";
                full_path += k + "=" + v;
                first = false;
            }
        }
        std::string out = handle_api(ds, pack, eval, req.method, full_path, req.body);
        res.set_content(out, "application/json");
    };

    svr.Get("/api/health", dispatch_api);
    svr.Get("/api/meta", dispatch_api);
    svr.Get("/api/summary", dispatch_api);
    svr.Get("/api/families", dispatch_api);
    svr.Post("/api/scan", dispatch_api);
    svr.Post("/api/backtest", dispatch_api);
    svr.Post("/api/trades", dispatch_api);
    svr.Post("/api/learn", dispatch_api);
    svr.Get(R"(/api/series/(.+))", dispatch_api);

    if (!web_dir.empty() && fs::exists(web_dir)) {
        svr.set_mount_point("/", web_dir);
        fs::path index_html = fs::path(web_dir) / "index.html";
        if (fs::exists(index_html)) {
            svr.set_error_handler([index_html](const httplib::Request& req, httplib::Response& res) {
                if (res.status == 404 && req.path.rfind("/api/", 0) != 0) {
                    std::ifstream f(index_html, std::ios::binary);
                    if (f) {
                        std::string html((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
                        res.status = 200;
                        res.set_content(html, "text/html; charset=utf-8");
                    }
                }
            });
        }
    }

    g_active_server.store(&svr);
    std::signal(SIGINT, handle_signal);
    std::signal(SIGTERM, handle_signal);

    std::cerr << "omnitrade serve listening on http://127.0.0.1:" << port << " (target=" << ds.target
              << ", pack=" << pack.name << ", signals=" << pack.signals.size() << ")\n";

    bool ok = svr.listen("127.0.0.1", port);
    g_active_server.store(nullptr);
    return ok ? 0 : 1;
}

} // namespace pq

namespace pq::update {
std::size_t httplib_request_size_api_tu() { return sizeof(httplib::Request); }
}  // namespace pq::update
