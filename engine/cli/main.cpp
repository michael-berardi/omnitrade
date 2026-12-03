#include "pq/engine.hpp"
#include "update.hpp"

#include <sodium.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

void print_usage() {
    std::cerr
        << "OmniTrade CLI (omnitrade " << pq::PQ_VERSION << ")\n"
        << "Usage:\n"
        << "  omnitrade pack encrypt <in.json> <out.pqs> [--keyfile <path>]\n"
        << "  omnitrade pack verify  <in.pqs> [--keyfile <path>]\n"
        << "  omnitrade vault encrypt <in.json> <out.pqv> [--keyfile <path>]\n"
        << "  omnitrade vault decrypt <in.pqv> --stdout [--keyfile <path>]\n"
        << "  omnitrade scan     --data <dir> --pack <p.pqs> [--from YYYY-MM-DD] [--to YYYY-MM-DD] [--cost 1] [--json <out.json>] [--keyfile <path>]\n"
        << "  omnitrade backtest --data <dir> --pack <p.pqs> [--signals a,b] [--mode long_bias] [--cost 1] [--from YYYY-MM-DD] [--to YYYY-MM-DD] [--train-frac 0.5] [--json <out.json>] [--keyfile <path>]\n"
        << "  omnitrade trades   --data <dir> --pack <p.pqs> [--from YYYY-MM-DD] [--to YYYY-MM-DD] [--cost 1] [--impact-k 1.0] [--horizon 1] [--aum 1e5,1e6,...] [--json <out.json>] [--keyfile <path>]\n"
        << "  omnitrade learn    --data <dir> --pack <p.pqs> [--method ewic|ridge|equal] [--halflife 126] [--rebalance 21] [--lookback 504] [--min-t 1.0] [--mode long_bias] [--cost 1] [--from YYYY-MM-DD] [--to YYYY-MM-DD] [--json <out.json>] [--save <profile.pqv>] [--keyfile <path>]\n"
        << "  omnitrade serve    --data <dir> --pack <p.pqs> [--web <dir>] [--port 8787] [--keyfile <path>]\n"
        << "  omnitrade bench    [--data <dir> --pack <p.pqs>] [--iters 500] [--keyfile <path>]\n"
        << "  omnitrade update   [--check|--disable|--enable|--skip|--auto on|off|status|--forget|--rollback]\n"
        << "  omnitrade --version\n";
}

struct ZeroString {
    std::string s;
    ~ZeroString() {
        if (!s.empty()) sodium_memzero(&s[0], s.size());
    }
};

std::vector<std::string> split_csv(const std::string& s) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos < s.size()) {
        size_t comma = s.find(',', pos);
        std::string tok = (comma == std::string::npos) ? s.substr(pos) : s.substr(pos, comma - pos);
        if (!tok.empty()) out.push_back(tok);
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    return out;
}

void write_text_file(const std::string& path, const std::string& content) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) throw std::runtime_error("cannot write file: " + path);
    f << content << "\n";
}

void print_scan_table(const std::vector<pq::SignalStats>& rows) {
    std::printf("%-22s %-12s %7s %6s %7s %7s %7s %7s %8s %7s %5s\n",
                "ID", "FAMILY", "IC", "IC_T", "SHARPE", "IS_SR", "OOS_SR", "CAGR%", "MAXDD%", "EXP%", "N");
    std::printf("%s\n", std::string(108, '-').c_str());
    for (const auto& r : rows) {
        std::printf("%-22.22s %-12.12s %7.4f %6.2f %7.2f %7.2f %7.2f %7.2f %8.2f %7.1f %5d\n",
                    r.id.c_str(), r.family.c_str(),
                    r.ic, r.ic_t, r.sharpe, r.is_sharpe, r.oos_sharpe,
                    r.cagr * 100.0, r.maxdd * 100.0, r.exposure * 100.0, r.n);
    }
}

void print_backtest_summary(const pq::BacktestResult& r) {
    const auto& s = r.stats;
    std::printf("Period:       %s -> %s (%zu days, split %s)\n",
                r.dates.empty() ? "-" : r.dates.front().c_str(),
                r.dates.empty() ? "-" : r.dates.back().c_str(),
                r.dates.size(), r.split_date.c_str());
    std::printf("Strategy:     CAGR %6.2f%% | Vol %6.2f%% | Sharpe %5.2f | Sortino %5.2f | MaxDD %6.2f%% | Calmar %5.2f\n",
                s.cagr * 100.0, s.vol * 100.0, s.sharpe, s.sortino, s.maxdd * 100.0, s.calmar);
    std::printf("Benchmark:    CAGR %6.2f%% | Vol %6.2f%% | Sharpe %5.2f | MaxDD %6.2f%%\n",
                s.bench_cagr * 100.0, s.bench_vol * 100.0, s.bench_sharpe, s.bench_maxdd * 100.0);
    std::printf("Attribution:  Alpha %6.2f%% | Beta %5.2f | IR %5.2f | Hit %5.1f%% | Exp %5.1f%% | Turn %.2fx | Trades %d\n",
                s.alpha * 100.0, s.beta, s.info_ratio, s.hit_rate * 100.0, s.exposure * 100.0, s.turnover, s.trades);
    std::printf("Robustness:   IS Sharpe %5.2f | OOS Sharpe %5.2f | DSR %.3f | t-stat %5.2f | elapsed %lld us\n",
                s.is_sharpe, s.oos_sharpe, s.deflated_sharpe, s.t_stat, static_cast<long long>(s.elapsed_us));
}

void print_trades_table(const pq::TradesResult& r) {
    std::printf("Trade Book asof=%s target=%s ADV=$%.2fM daily_vol=%.2f%%\n",
                r.asof.c_str(), r.target.c_str(), r.adv_usd / 1e6, r.daily_vol * 100.0);
    std::printf("%-20s %-6s %6s %15s %8s %6s %5s %10s %10s %10s %9s\n",
                "ID", "DIR", "POS", "CONF [90%]", "EDGE_BP", "EDGE_T", "N", "CAP($M)", "OPT($M)", "E[$/TRD]", "SCORE");
    std::printf("%s\n", std::string(118, '-').c_str());
    for (const auto& row : r.rows) {
        std::printf("%-20.20s %-6s %6.2f %4.0f%%[%2.0f-%2.0f%%] %8.2f %6.2f %5d %10.2f %10.2f %10.2f %9.2f\n",
                    row.id.c_str(), row.direction.c_str(), row.position,
                    row.confidence * 100.0, row.confidence_lo * 100.0, row.confidence_hi * 100.0,
                    row.edge_bps, row.edge_t, row.trades_n,
                    row.capacity_usd / 1e6, row.optimal_usd / 1e6,
                    row.profit_at_optimal_usd, row.score);
    }
}

void print_learn_summary(const pq::LearnResult& r, const std::string& method) {
    std::printf("Learning method=%s rebalances=%zu\n", method.c_str(), r.weights_history.size());
    print_backtest_summary(r.backtest);
    int active = 0, demoted = 0;
    for (const auto& h : r.signal_health) {
        if (h.state == "active") ++active;
        else ++demoted;
    }
    std::printf("Signal Health: active=%d demoted=%d\n", active, demoted);
    std::printf("%-22s %-8s %8s %7s %-12s %8s\n", "ID", "STATE", "EW_IC", "IC_T", "LAST_CHANGE", "WEIGHT");
    std::printf("%s\n", std::string(72, '-').c_str());
    for (size_t i = 0; i < r.signal_health.size(); ++i) {
        const auto& h = r.signal_health[i];
        double w = 0.0;
        if (!r.weights_history.empty() && i < r.weights_history.back().weights.size()) {
            w = r.weights_history.back().weights[i].weight;
        }
        std::printf("%-22.22s %-8s %8.4f %7.2f %-12s %7.1f%%\n",
                    h.id.c_str(), h.state.c_str(), h.ic_trailing, h.ic_t,
                    h.last_change.c_str(), w * 100.0);
    }
}

// Synthetic 1500-day x 100-signal dataset/pack for standalone `omnitrade bench`
std::pair<pq::Dataset, pq::Pack> make_synthetic_bench_fixture(size_t n_days, size_t n_signals) {
    pq::Dataset ds;
    ds.target = "SYN";
    pq::PriceSeries ps;
    ps.symbol = "SYN";
    ps.dates.reserve(n_days);
    ps.open.reserve(n_days);
    ps.high.reserve(n_days);
    ps.low.reserve(n_days);
    ps.close.reserve(n_days);
    ps.volume.reserve(n_days);

    std::string d = "2020-01-02";
    double px = 100.0;
    uint64_t rng = 0x123456789ABCDEF0ULL;
    auto next_u = [&]() {
        rng ^= rng << 13;
        rng ^= rng >> 7;
        rng ^= rng << 17;
        return static_cast<double>(rng & 0xFFFFFFu) / static_cast<double>(0x1000000u) - 0.5;
    };

    for (size_t i = 0; i < n_days; ++i) {
        ps.dates.push_back(d);
        double ret = 0.0004 + 0.02 * next_u();
        px *= (1.0 + ret);
        ps.open.push_back(px * 0.999);
        ps.high.push_back(px * 1.005);
        ps.low.push_back(px * 0.995);
        ps.close.push_back(px);
        ps.volume.push_back(1e6 * (1.0 + 0.5 * std::abs(next_u())));
        d = pq::add_business_days(d, 1);
    }

    ds.dates = ps.dates;
    ds.target_close = ps.close;
    ds.target_returns.assign(n_days, pq::PQ_NAN);
    for (size_t i = 1; i < n_days; ++i) {
        ds.target_returns[i] = ds.target_close[i] / ds.target_close[i - 1] - 1.0;
    }
    ds.prices.emplace("SYN", std::move(ps));

    pq::Pack pack;
    pack.name = "synthetic-bench";
    pack.target = "SYN";
    pack.zwindow = 60;
    pack.trials = static_cast<int>(n_signals);

    for (size_t s = 0; s < n_signals; ++s) {
        std::string sid = "s" + std::to_string(s);
        pq::Series ser;
        ser.id = sid;
        ser.dates = ds.dates;
        ser.values.reserve(n_days);
        double v = 50.0;
        for (size_t i = 0; i < n_days; ++i) {
            v = std::max(1.0, v + next_u() * 2.0);
            ser.values.push_back(v);
        }
        ds.raw_series.emplace(sid, std::move(ser));
        ds.meta.emplace(sid, pq::SeriesMeta{sid, "synthetic", 1});

        pq::SignalDef def;
        def.id = sid;
        def.name = "Synthetic " + sid;
        def.family = (s % 2 == 0) ? "alpha" : "macro";
        def.sign = (s % 3 == 0) ? -1.0 : 1.0;
        def.weight = 1.0;
        def.expr_json = "{\"op\":\"zscore\",\"win\":60,\"x\":{\"op\":\"log\",\"x\":{\"ref\":\"" + sid + "\"}}}";
        def.rule.type = "linear";
        def.rule.cap = 2.0;
        pack.signals.push_back(std::move(def));
    }
    return {std::move(ds), std::move(pack)};
}

} // namespace

int main(int argc, char** argv) {
    try {
        pq::init_crypto();
        if (argc < 2) {
            print_usage();
            return 1;
        }

        std::string cmd = argv[1];
        if (cmd == "--version" || cmd == "-V") {
            std::cout << "omnitrade " << pq::PQ_VERSION << "\n";
            return 0;
        }
        if (cmd == "-h" || cmd == "--help") {
            print_usage();
            return 0;
        }
        if (cmd == "update") {
            std::vector<std::string> update_args;
            for (int i = 2; i < argc; ++i) {
                update_args.emplace_back(argv[i]);
            }
            return pq::update::run_update_command(
                update_args, pq::PQ_VERSION, std::cin, std::cout, std::cerr);
        }

        std::string keyfile;
        std::string data_dir;
        std::string pack_path;
        std::string web_dir;
        std::string from_date;
        std::string to_date;
        std::string json_out;
        std::string save_path;
        std::string signals_arg;
        std::string aum_arg;
        std::string mode = "long_bias";
        std::string method = "ewic";
        double cost_bps = 1.0;
        double train_frac = 0.5;
        double impact_k = 1.0;
        int horizon = 1;
        double halflife = 126.0;
        int rebalance = 21;
        int lookback = 504;
        double min_t = 1.0;
        int port = 8787;
        int iters = 500;
        bool flag_stdout = false;
        std::vector<std::string> pos;

        for (int i = 2; i < argc; ++i) {
            std::string a = argv[i];
            auto next_val = [&](const std::string& flag) -> std::string {
                if (i + 1 >= argc) throw std::runtime_error("missing value for " + flag);
                return argv[++i];
            };
            if (a == "--keyfile") keyfile = next_val(a);
            else if (a == "--data") data_dir = next_val(a);
            else if (a == "--pack") pack_path = next_val(a);
            else if (a == "--web") web_dir = next_val(a);
            else if (a == "--from") from_date = next_val(a);
            else if (a == "--to") to_date = next_val(a);
            else if (a == "--json") json_out = next_val(a);
            else if (a == "--save") save_path = next_val(a);
            else if (a == "--signals") signals_arg = next_val(a);
            else if (a == "--aum") aum_arg = next_val(a);
            else if (a == "--mode") mode = next_val(a);
            else if (a == "--method") method = next_val(a);
            else if (a == "--cost") cost_bps = std::stod(next_val(a));
            else if (a == "--train-frac") train_frac = std::stod(next_val(a));
            else if (a == "--impact-k") impact_k = std::stod(next_val(a));
            else if (a == "--horizon") horizon = std::stoi(next_val(a));
            else if (a == "--halflife") halflife = std::stod(next_val(a));
            else if (a == "--rebalance") rebalance = std::stoi(next_val(a));
            else if (a == "--lookback") lookback = std::stoi(next_val(a));
            else if (a == "--min-t") min_t = std::stod(next_val(a));
            else if (a == "--port") port = std::stoi(next_val(a));
            else if (a == "--iters") iters = std::stoi(next_val(a));
            else if (a == "--stdout") flag_stdout = true;
            else if (a == "-h" || a == "--help") {
                print_usage();
                return 0;
            } else {
                pos.push_back(a);
            }
        }

        pq::update::BackgroundCheck update_check;
        const bool suppress_notice = (cmd == "serve") || !json_out.empty() || flag_stdout;
        if (!suppress_notice) {
            update_check.start(pq::PQ_VERSION, pq::update::detect_env(!json_out.empty() || flag_stdout));
        }
        auto notify_on_success = [&](int rc) -> int {
            if (rc == 0 && !suppress_notice) {
                update_check.finish_and_notify(std::cerr);
            }
            return rc;
        };

        if (cmd == "pack") {
            if (pos.empty()) {
                print_usage();
                return 1;
            }
            std::string sub = pos[0];
            if (sub == "encrypt") {
                if (pos.size() < 3) throw std::runtime_error("usage: omnitrade pack encrypt <in.json> <out.pqs>");
                ZeroString pass{pq::resolve_passphrase(keyfile)};
                pq::encrypt_pack(pos[1], pos[2], pass.s, "PQS1");
                std::cout << "Encrypted pack -> " << pos[2] << "\n";
                return notify_on_success(0);
            }
            if (sub == "verify") {
                if (pos.size() < 2) throw std::runtime_error("usage: omnitrade pack verify <in.pqs>");
                ZeroString pass{pq::resolve_passphrase(keyfile)};
                pq::Pack p = pq::load_pack(pos[1], pass.s);
                std::cout << "OK: pack=\"" << p.name << "\" target=" << p.target
                          << " version=" << p.version << " signals=" << p.signals.size() << "\n";
                return notify_on_success(0);
            }
            throw std::runtime_error("unknown pack subcommand: " + sub);
        }

        if (cmd == "vault") {
            if (pos.empty()) {
                print_usage();
                return 1;
            }
            std::string sub = pos[0];
            if (sub == "encrypt") {
                if (pos.size() < 3) throw std::runtime_error("usage: omnitrade vault encrypt <in.json> <out.pqv>");
                ZeroString pass{pq::resolve_passphrase(keyfile)};
                pq::encrypt_pack(pos[1], pos[2], pass.s, "PQV1");
                std::cout << "Encrypted vault -> " << pos[2] << "\n";
                return notify_on_success(0);
            }
            if (sub == "decrypt") {
                if (pos.size() < 2) throw std::runtime_error("usage: omnitrade vault decrypt <in.pqv> --stdout");
                if (!flag_stdout) {
                    throw std::runtime_error("refusing to print decrypted vault without --stdout");
                }
                ZeroString pass{pq::resolve_passphrase(keyfile)};
                ZeroString plain{pq::decrypt_bytes(pos[1], pass.s, "PQV1")};
                std::cout << plain.s;
                if (plain.s.empty() || plain.s.back() != '\n') std::cout << "\n";
                return 0;
            }
            throw std::runtime_error("unknown vault subcommand: " + sub);
        }

        if (cmd == "scan") {
            if (data_dir.empty() || pack_path.empty()) {
                throw std::runtime_error("omnitrade scan requires --data <dir> and --pack <p.pqs>");
            }
            ZeroString pass{pq::resolve_passphrase(keyfile)};
            pq::Pack pack = pq::load_pack(pack_path, pass.s);
            pq::Dataset ds = pq::load_dataset(data_dir, pack.target);
            pq::EvaluatedPack eval = pq::evaluate_signals(ds, pack);

            pq::ScanRequest req;
            req.from = from_date;
            req.to = to_date;
            req.cost_bps = cost_bps;
            req.train_frac = train_frac;

            auto rows = pq::scan(ds, pack, eval, req);
            print_scan_table(rows);
            if (!json_out.empty()) {
                write_text_file(json_out, pq::to_json(rows));
            }
            return notify_on_success(0);
        }

        if (cmd == "backtest") {
            if (data_dir.empty() || pack_path.empty()) {
                throw std::runtime_error("omnitrade backtest requires --data <dir> and --pack <p.pqs>");
            }
            ZeroString pass{pq::resolve_passphrase(keyfile)};
            pq::Pack pack = pq::load_pack(pack_path, pass.s);
            pq::Dataset ds = pq::load_dataset(data_dir, pack.target);
            pq::EvaluatedPack eval = pq::evaluate_signals(ds, pack);

            pq::BacktestRequest req;
            req.mode = mode;
            req.cost_bps = cost_bps;
            req.from = from_date;
            req.to = to_date;
            req.train_frac = train_frac;
            if (!signals_arg.empty()) {
                for (const auto& id : split_csv(signals_arg)) {
                    req.signals.push_back({id, 1.0});
                }
            }

            auto res = pq::backtest(ds, pack, eval, req);
            print_backtest_summary(res);
            if (!json_out.empty()) {
                write_text_file(json_out, pq::to_json(res));
            }
            return notify_on_success(0);
        }

        if (cmd == "trades") {
            if (data_dir.empty() || pack_path.empty()) {
                throw std::runtime_error("omnitrade trades requires --data <dir> and --pack <p.pqs>");
            }
            ZeroString pass{pq::resolve_passphrase(keyfile)};
            pq::Pack pack = pq::load_pack(pack_path, pass.s);
            pq::Dataset ds = pq::load_dataset(data_dir, pack.target);
            pq::EvaluatedPack eval = pq::evaluate_signals(ds, pack);

            pq::TradesRequest req;
            req.from = from_date;
            req.to = to_date;
            req.cost_bps = cost_bps;
            req.impact_k = impact_k;
            req.horizon = horizon;
            if (!aum_arg.empty()) {
                req.aum.clear();
                for (const auto& tok : split_csv(aum_arg)) {
                    req.aum.push_back(std::stod(tok));
                }
            }

            auto res = pq::trades(ds, pack, eval, req);
            print_trades_table(res);
            if (!json_out.empty()) {
                write_text_file(json_out, pq::to_json(res));
            }
            return notify_on_success(0);
        }

        if (cmd == "learn") {
            if (data_dir.empty() || pack_path.empty()) {
                throw std::runtime_error("omnitrade learn requires --data <dir> and --pack <p.pqs>");
            }
            ZeroString pass{pq::resolve_passphrase(keyfile)};
            pq::Pack pack = pq::load_pack(pack_path, pass.s);
            pq::Dataset ds = pq::load_dataset(data_dir, pack.target);
            pq::EvaluatedPack eval = pq::evaluate_signals(ds, pack);

            pq::LearnRequest req;
            req.from = from_date;
            req.to = to_date;
            req.method = method;
            req.halflife = halflife;
            req.rebalance = rebalance;
            req.lookback = lookback;
            req.min_t = min_t;
            req.cost_bps = cost_bps;
            req.mode = mode;
            req.train_frac = train_frac;

            auto res = pq::learn(ds, pack, eval, req);
            print_learn_summary(res, req.method);
            if (!json_out.empty()) {
                write_text_file(json_out, pq::to_json(res));
            }
            if (!save_path.empty()) {
                pq::save_learned_profile(ds, pack, req, res, save_path, pass.s);
                std::cout << "Saved learned profile (PQV1) -> " << save_path << "\n";
            }
            return notify_on_success(0);
        }

        if (cmd == "serve") {
            if (data_dir.empty() || pack_path.empty()) {
                throw std::runtime_error("omnitrade serve requires --data <dir> and --pack <p.pqs>");
            }
            ZeroString pass{pq::resolve_passphrase(keyfile)};
            pq::Pack pack = pq::load_pack(pack_path, pass.s);
            pq::Dataset ds = pq::load_dataset(data_dir, pack.target);
            pq::EvaluatedPack eval = pq::evaluate_signals(ds, pack);
            pq::set_default_context(&ds, &pack, &eval);
            return pq::serve_http(ds, pack, eval, web_dir, port);
        }

        if (cmd == "bench") {
            pq::Dataset ds;
            pq::Pack pack;
            if (!data_dir.empty() && !pack_path.empty()) {
                ZeroString pass{pq::resolve_passphrase(keyfile)};
                pack = pq::load_pack(pack_path, pass.s);
                ds = pq::load_dataset(data_dir, pack.target);
            } else {
                auto syn = make_synthetic_bench_fixture(1500, 100);
                ds = std::move(syn.first);
                pack = std::move(syn.second);
            }

            auto t0 = std::chrono::steady_clock::now();
            pq::EvaluatedPack eval = pq::evaluate_signals(ds, pack);
            auto t1 = std::chrono::steady_clock::now();
            auto rows = pq::scan(ds, pack, eval, {});
            auto t2 = std::chrono::steady_clock::now();

            double eval_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
            double scan_ms = std::chrono::duration<double, std::milli>(t2 - t1).count();
            double total_scan_ms = std::chrono::duration<double, std::milli>(t2 - t0).count();

            pq::BacktestRequest req;
            req.mode = mode;
            req.cost_bps = cost_bps;
            int n_iter = std::max(1, iters);
            double sink = 0.0;

            auto bt0 = std::chrono::steady_clock::now();
            for (int i = 0; i < n_iter; ++i) {
                auto r = pq::backtest(ds, pack, eval, req);
                sink += r.stats.sharpe;
            }
            auto bt1 = std::chrono::steady_clock::now();
            double bt_sec = std::chrono::duration<double>(bt1 - bt0).count();
            double bt_per_sec = static_cast<double>(n_iter) / std::max(1e-9, bt_sec);
            double us_per_bt = (bt_sec * 1e6) / static_cast<double>(n_iter);

            auto tr0 = std::chrono::steady_clock::now();
            auto tr = pq::trades(ds, pack, eval, {});
            auto tr1 = std::chrono::steady_clock::now();
            double trades_ms = std::chrono::duration<double, std::milli>(tr1 - tr0).count();

            pq::LearnRequest lreq_ewic;
            lreq_ewic.method = "ewic";
            lreq_ewic.cost_bps = cost_bps;
            lreq_ewic.mode = mode;
            auto le0 = std::chrono::steady_clock::now();
            auto le = pq::learn(ds, pack, eval, lreq_ewic);
            auto le1 = std::chrono::steady_clock::now();
            double learn_ewic_ms = std::chrono::duration<double, std::milli>(le1 - le0).count();

            pq::LearnRequest lreq_ridge = lreq_ewic;
            lreq_ridge.method = "ridge";
            auto lr0 = std::chrono::steady_clock::now();
            auto lr = pq::learn(ds, pack, eval, lreq_ridge);
            auto lr1 = std::chrono::steady_clock::now();
            double learn_ridge_ms = std::chrono::duration<double, std::milli>(lr1 - lr0).count();

            std::printf("Bench pack=%s days=%zu signals=%zu (scan_rows=%zu)\n",
                        pack.name.c_str(), ds.dates.size(), pack.signals.size(), rows.size());
            std::printf("  evaluate_signals: %.2f ms\n", eval_ms);
            std::printf("  scan:             %.2f ms (eval+scan total: %.2f ms)\n", scan_ms, total_scan_ms);
            std::printf("  backtest:         %.1f backtests/sec (%.1f us/backtest, %d iters, checksum=%.4f)\n",
                        bt_per_sec, us_per_bt, n_iter, sink);
            std::printf("  trades:           %.2f ms (rows=%zu)\n", trades_ms, tr.rows.size());
            std::printf("  learn (ewic):     %.2f ms (rebalances=%zu)\n", learn_ewic_ms, le.weights_history.size());
            std::printf("  learn (ridge):    %.2f ms (rebalances=%zu)\n", learn_ridge_ms, lr.weights_history.size());
            return notify_on_success(0);
        }

        print_usage();
        return 1;
    } catch (const pq::PackError& e) {
        std::cerr << "error: " << e.what() << "\n";
        return 2;
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        return 1;
    }
}
