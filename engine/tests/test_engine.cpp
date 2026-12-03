#include "pq/engine.hpp"

#include <nlohmann/json.hpp>
#include <sodium.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

int g_failures = 0;

void fail(const std::string& msg, const char* file, int line) {
    std::cerr << "FAIL [" << file << ":" << line << "]: " << msg << "\n";
    ++g_failures;
}

#define CHECK(cond) do { if (!(cond)) fail(#cond, __FILE__, __LINE__); } while (0)
#define CHECK_NEAR(a, b, eps) do { \
    double _a = (a), _b = (b); \
    if (!std::isfinite(_a) || !std::isfinite(_b) || std::abs(_a - _b) > (eps)) { \
        fail(std::string(#a) + " (" + std::to_string(_a) + ") != " + #b + " (" + std::to_string(_b) + ")", __FILE__, __LINE__); \
    } \
} while (0)

pq::Dataset make_tiny_dataset(size_t n) {
    pq::Dataset ds;
    ds.target = "TST";
    pq::PriceSeries ps;
    ps.symbol = "TST";
    std::string d = "2025-01-02";
    for (size_t i = 0; i < n; ++i) {
        ps.dates.push_back(d);
        double c = 100.0 + static_cast<double>(i);
        ps.open.push_back(c - 0.5);
        ps.high.push_back(c + 1.0);
        ps.low.push_back(c - 1.0);
        ps.close.push_back(c);
        ps.volume.push_back(1000.0);
        d = pq::add_business_days(d, 1);
    }
    ds.dates = ps.dates;
    ds.target_close = ps.close;
    ds.target_returns.assign(n, pq::PQ_NAN);
    for (size_t i = 1; i < n; ++i) {
        ds.target_returns[i] = ds.target_close[i] / ds.target_close[i - 1] - 1.0;
    }
    ds.prices.emplace("TST", std::move(ps));
    return ds;
}

void test_crypto_roundtrip_and_errors() {
    std::cout << "[test] crypto roundtrip, wrong passphrase, truncated files\n";
    fs::path tmp = fs::temp_directory_path() / "pq_test_crypto";
    fs::create_directories(tmp);

    // Use interactive limits in unit tests for speed while still exercising real Argon2id13 + XChaCha20-Poly1305
    const uint64_t ops = crypto_pwhash_OPSLIMIT_INTERACTIVE;
    const uint64_t mem = crypto_pwhash_MEMLIMIT_INTERACTIVE;

    // 1. Small pack roundtrip (PQS1)
    fs::path pqs_path = tmp / "small.pqs";
    fs::path fixture_pack = fs::path(PQ_FIXTURE_DIR) / "pack.json";
    pq::encrypt_pack(fixture_pack.string(), pqs_path.string(), "correct-horse-battery", "PQS1", ops, mem);

    pq::Pack loaded = pq::load_pack(pqs_path.string(), "correct-horse-battery");
    CHECK(loaded.name == "fixture-pack");
    CHECK(loaded.target == "IDX");
    CHECK(loaded.signals.size() == 3);

    // 2. Wrong passphrase -> named PackError
    bool caught_wrong = false;
    try {
        (void)pq::load_pack(pqs_path.string(), "wrong-passphrase");
    } catch (const pq::PackError& e) {
        caught_wrong = (std::string(e.what()) == "pack: wrong passphrase or corrupted file");
    }
    CHECK(caught_wrong);

    // 3. Multi-chunk (> 64 KiB) roundtrip (PQV1)
    std::string big_payload(150000, 'A');
    for (size_t i = 0; i < big_payload.size(); ++i) {
        big_payload[i] = static_cast<char>('A' + (i % 26));
    }
    fs::path pqv_path = tmp / "big.pqv";
    pq::encrypt_bytes(big_payload.data(), big_payload.size(), pqv_path.string(), "secret-vault", "PQV1", ops, mem);
    std::string dec_big = pq::decrypt_bytes(pqv_path.string(), "secret-vault", "PQV1");
    CHECK(dec_big == big_payload);

    // Wrong magic -> PackError
    bool caught_magic = false;
    try {
        (void)pq::decrypt_bytes(pqv_path.string(), "secret-vault", "PQS1");
    } catch (const pq::PackError& e) {
        caught_magic = (std::string(e.what()) == "pack: wrong passphrase or corrupted file");
    }
    CHECK(caught_magic);

    // 4. Truncated file (mid-stream) -> named PackError
    std::ifstream in(pqv_path, std::ios::binary);
    std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    fs::path trunc_mid = tmp / "trunc_mid.pqv";
    {
        std::ofstream out(trunc_mid, std::ios::binary);
        out.write(raw.data(), static_cast<std::streamsize>(raw.size() - 500));
    }
    bool caught_trunc_mid = false;
    try {
        (void)pq::decrypt_bytes(trunc_mid.string(), "secret-vault", "PQV1");
    } catch (const pq::PackError& e) {
        caught_trunc_mid = (std::string(e.what()) == "pack: wrong passphrase or corrupted file");
    }
    CHECK(caught_trunc_mid);

    // 5. Truncated at exact chunk boundary (missing TAG_FINAL) -> named PackError
    // Fixed header is 4+8+8+16+24 = 60 bytes; first chunk is 65536 + 17 bytes
    const size_t first_chunk_end = 60 + 65536 + crypto_secretstream_xchacha20poly1305_ABYTES;
    fs::path trunc_boundary = tmp / "trunc_boundary.pqv";
    {
        std::ofstream out(trunc_boundary, std::ios::binary);
        out.write(raw.data(), static_cast<std::streamsize>(first_chunk_end));
    }
    bool caught_trunc_bnd = false;
    try {
        (void)pq::decrypt_bytes(trunc_boundary.string(), "secret-vault", "PQV1");
    } catch (const pq::PackError& e) {
        caught_trunc_bnd = (std::string(e.what()) == "pack: wrong passphrase or corrupted file");
    }
    CHECK(caught_trunc_bnd);

    // 6. Truncated header (< 60 bytes) -> named PackError
    fs::path trunc_hdr = tmp / "trunc_hdr.pqs";
    {
        std::ofstream out(trunc_hdr, std::ios::binary);
        out.write(raw.data(), 30);
    }
    bool caught_hdr = false;
    try {
        (void)pq::decrypt_bytes(trunc_hdr.string(), "secret-vault", "PQV1");
    } catch (const pq::PackError& e) {
        caught_hdr = (std::string(e.what()) == "pack: wrong passphrase or corrupted file");
    }
    CHECK(caught_hdr);

    fs::remove_all(tmp);
}

void test_lag_shifting_and_alignment() {
    std::cout << "[test] lag shifting and forward-fill alignment (no backfill)\n";
    // 2025-01-03 is Friday; +1 bday = Monday 2025-01-06; +2 bdays = Tuesday 2025-01-07
    CHECK(pq::add_business_days("2025-01-03", 1) == "2025-01-06");
    CHECK(pq::add_business_days("2025-01-03", 2) == "2025-01-07");
    CHECK(pq::add_business_days("2025-01-02", 0) == "2025-01-02");

    pq::Dataset ds = make_tiny_dataset(6);
    // ds.dates: 2025-01-02 (Thu), 03 (Fri), 06 (Mon), 07 (Tue), 08 (Wed), 09 (Thu)
    pq::Series s;
    s.id = "x";
    s.dates = {"2025-01-03", "2025-01-07"}; // Fri and Tue
    s.values = {10.0, 20.0};
    ds.raw_series.emplace("x", s);
    ds.meta.emplace("x", pq::SeriesMeta{"X", "test", 2}); // lag = 2 business days

    // Shifted dates: 2025-01-03 + 2 bdays = 2025-01-07 (idx 3); 2025-01-07 + 2 bdays = 2025-01-09 (idx 5)
    const auto& aligned = ds.get_aligned("x");
    CHECK(std::isnan(aligned[0])); // never backfilled
    CHECK(std::isnan(aligned[1]));
    CHECK(std::isnan(aligned[2]));
    CHECK_NEAR(aligned[3], 10.0, 1e-12);
    CHECK_NEAR(aligned[4], 10.0, 1e-12); // forward-filled
    CHECK_NEAR(aligned[5], 20.0, 1e-12);
}

void test_all_expr_ops_and_no_lookahead() {
    std::cout << "[test] all expr ops + no-lookahead invariance\n";
    pq::Dataset ds = make_tiny_dataset(10);
    pq::Series sa{"a", ds.dates, {1.0, 2.0, 4.0, 8.0, 4.0, 2.0, 6.0, 10.0, 12.0, 14.0}};
    pq::Series sb{"b", ds.dates, {2.0, 2.0, 4.0, 4.0, 8.0, 8.0, 6.0, 5.0, 6.0, 7.0}};
    ds.raw_series.emplace("a", sa);
    ds.raw_series.emplace("b", sb);

    // const
    auto c = pq::evaluate_expr(ds, R"({"op":"const","v":3.5})");
    CHECK_NEAR(c[0], 3.5, 1e-12);
    CHECK_NEAR(c[9], 3.5, 1e-12);

    // log
    auto lg = pq::evaluate_expr(ds, R"({"op":"log","x":{"ref":"a"}})");
    CHECK_NEAR(lg[0], 0.0, 1e-12);
    CHECK_NEAR(lg[2], std::log(4.0), 1e-12);

    // diff
    auto df = pq::evaluate_expr(ds, R"({"op":"diff","n":2,"x":{"ref":"a"}})");
    CHECK(std::isnan(df[0]));
    CHECK(std::isnan(df[1]));
    CHECK_NEAR(df[2], 3.0, 1e-12);
    CHECK_NEAR(df[4], 0.0, 1e-12);

    // pct
    auto pc = pq::evaluate_expr(ds, R"({"op":"pct","n":1,"x":{"ref":"a"}})");
    CHECK(std::isnan(pc[0]));
    CHECK_NEAR(pc[1], 1.0, 1e-12);
    CHECK_NEAR(pc[4], -0.5, 1e-12);

    // lag
    auto la = pq::evaluate_expr(ds, R"({"op":"lag","n":2,"x":{"ref":"a"}})");
    CHECK(std::isnan(la[1]));
    CHECK_NEAR(la[2], 1.0, 1e-12);

    // ema (span=3 => alpha=0.5)
    auto em = pq::evaluate_expr(ds, R"({"op":"ema","span":3,"x":{"ref":"a"}})");
    CHECK_NEAR(em[0], 1.0, 1e-12);
    CHECK_NEAR(em[1], 1.5, 1e-12);
    CHECK_NEAR(em[2], 2.75, 1e-12);

    // sma (win=4, min_obs=2)
    auto sm = pq::evaluate_expr(ds, R"({"op":"sma","win":4,"x":{"ref":"a"}})");
    CHECK(std::isnan(sm[0]));
    CHECK_NEAR(sm[1], 1.5, 1e-12);
    CHECK_NEAR(sm[3], (1.0 + 2.0 + 4.0 + 8.0) / 4.0, 1e-12);
    CHECK_NEAR(sm[4], (2.0 + 4.0 + 8.0 + 4.0) / 4.0, 1e-12);

    // vol & zscore (win=4, at idx=3 values are [1,2,4,8], mean=3.75, var=((2.75^2+1.75^2+0.25^2+4.25^2)/3)=9.5833333)
    auto vo = pq::evaluate_expr(ds, R"({"op":"vol","win":4,"x":{"ref":"a"}})");
    double exp_sd = std::sqrt((2.75*2.75 + 1.75*1.75 + 0.25*0.25 + 4.25*4.25) / 3.0);
    CHECK_NEAR(vo[3], exp_sd, 1e-9);
    auto zs = pq::evaluate_expr(ds, R"({"op":"zscore","win":4,"x":{"ref":"a"}})");
    CHECK_NEAR(zs[3], (8.0 - 3.75) / exp_sd, 1e-9);

    // rank (win=4, at idx=3 values [1,2,4,8], 8 is max => 1.0; at idx=5 values [4,8,4,2], 2 is min => 0.0)
    auto rk = pq::evaluate_expr(ds, R"({"op":"rank","win":4,"x":{"ref":"a"}})");
    CHECK_NEAR(rk[3], 1.0, 1e-12);
    CHECK_NEAR(rk[5], 0.0, 1e-12);

    // binary ops: add, sub, mul, ratio
    auto ad = pq::evaluate_expr(ds, R"({"op":"add","a":{"ref":"a"},"b":{"ref":"b"}})");
    CHECK_NEAR(ad[2], 8.0, 1e-12);
    auto su = pq::evaluate_expr(ds, R"({"op":"sub","a":{"ref":"a"},"b":{"ref":"b"}})");
    CHECK_NEAR(su[3], 4.0, 1e-12);
    auto mu = pq::evaluate_expr(ds, R"({"op":"mul","a":{"ref":"a"},"b":{"ref":"b"}})");
    CHECK_NEAR(mu[2], 16.0, 1e-12);
    auto ra = pq::evaluate_expr(ds, R"({"op":"ratio","a":{"ref":"a"},"b":{"ref":"b"}})");
    CHECK_NEAR(ra[3], 2.0, 1e-12);

    // unary ops: neg, clip, sign
    auto ng = pq::evaluate_expr(ds, R"({"op":"neg","x":{"ref":"a"}})");
    CHECK_NEAR(ng[2], -4.0, 1e-12);
    auto cl = pq::evaluate_expr(ds, R"({"op":"clip","lo":3.0,"hi":7.0,"x":{"ref":"a"}})");
    CHECK_NEAR(cl[0], 3.0, 1e-12);
    CHECK_NEAR(cl[3], 7.0, 1e-12);
    CHECK_NEAR(cl[4], 4.0, 1e-12);
    auto sg = pq::evaluate_expr(ds, R"({"op":"sign","x":{"op":"sub","a":{"ref":"a"},"b":{"ref":"b"}}})");
    CHECK_NEAR(sg[0], -1.0, 1e-12);
    CHECK_NEAR(sg[1], 0.0, 1e-12);
    CHECK_NEAR(sg[3], 1.0, 1e-12);

    // corr (a and 2*a should have corr == +1.0)
    auto co = pq::evaluate_expr(ds, R"({"op":"corr","win":4,"a":{"ref":"a"},"b":{"op":"mul","a":{"ref":"a"},"b":{"op":"const","v":2.0}}})");
    CHECK_NEAR(co[3], 1.0, 1e-9);
    CHECK_NEAR(co[9], 1.0, 1e-9);

    // NO-LOOKAHEAD CHECK: mutate future values at t >= 7 and confirm outputs at t < 7 never change!
    const std::vector<std::string> exprs = {
        R"({"op":"zscore","win":4,"x":{"ref":"a"}})",
        R"({"op":"sma","win":4,"x":{"ref":"a"}})",
        R"({"op":"ema","span":4,"x":{"ref":"a"}})",
        R"({"op":"vol","win":4,"x":{"ref":"a"}})",
        R"({"op":"rank","win":4,"x":{"ref":"a"}})",
        R"({"op":"corr","win":4,"a":{"ref":"a"},"b":{"ref":"b"}})",
        R"({"op":"pct","n":2,"x":{"ref":"a"}})",
        R"({"op":"diff","n":2,"x":{"ref":"a"}})"
    };
    std::vector<std::vector<double>> before;
    for (const auto& e : exprs) before.push_back(pq::evaluate_expr(ds, e));

    ds.raw_series["a"].values[7] = 99999.0;
    ds.raw_series["a"].values[8] = -55555.0;
    ds.raw_series["b"].values[7] = -12345.0;
    ds.clear_cache();

    for (size_t ei = 0; ei < exprs.size(); ++ei) {
        auto after = pq::evaluate_expr(ds, exprs[ei]);
        for (size_t t = 0; t < 7; ++t) {
            if (std::isnan(before[ei][t])) {
                CHECK(std::isnan(after[t]));
            } else {
                CHECK_NEAR(before[ei][t], after[t], 1e-12);
            }
        }
    }
}

void test_rules_and_composite_modes() {
    std::cout << "[test] rules (linear, threshold, quantile) and composite modes\n";
    pq::Dataset ds = make_tiny_dataset(8);
    // Series values for testing rules
    pq::Series s{"sig", ds.dates, {0.0, 1.5, 0.5, -0.2, -1.5, -0.5, 0.2, 2.0}};
    ds.raw_series.emplace("sig", s);

    pq::Pack pack;
    pack.name = "rules-test";
    pack.target = "TST";
    pack.zwindow = 4;

    // 1. linear (cap=2.0, sign=+1)
    pq::SignalDef d_lin;
    d_lin.id = "lin";
    d_lin.sign = 1.0;
    d_lin.expr_json = R"({"ref":"sig"})";
    d_lin.rule.type = "linear";
    d_lin.rule.cap = 2.0;
    pack.signals.push_back(d_lin);

    // 2. threshold (enter=1.0, exit=0.0, short=true)
    pq::SignalDef d_thr;
    d_thr.id = "thr";
    d_thr.sign = 1.0;
    d_thr.expr_json = R"({"ref":"sig"})";
    d_thr.rule.type = "threshold";
    d_thr.rule.enter = 1.0;
    d_thr.rule.exit = 0.0;
    d_thr.rule.allow_short = true;
    pack.signals.push_back(d_thr);

    // 3. quantile (win=4, hi=0.8, lo=0.2, short=true)
    pq::SignalDef d_qnt;
    d_qnt.id = "qnt";
    d_qnt.sign = 1.0;
    d_qnt.expr_json = R"({"ref":"sig"})";
    d_qnt.rule.type = "quantile";
    d_qnt.rule.win = 4;
    d_qnt.rule.hi = 0.8;
    d_qnt.rule.lo = 0.2;
    d_qnt.rule.allow_short = true;
    pack.signals.push_back(d_qnt);

    auto eval = pq::evaluate_signals(ds, pack);

    // Linear check
    CHECK_NEAR(eval.signals[0].positions[1], 0.75, 1e-12);
    CHECK_NEAR(eval.signals[0].positions[4], -0.75, 1e-12);
    CHECK_NEAR(eval.signals[0].positions[7], 1.0, 1e-12);

    // Threshold hysteresis check on [0.0, 1.5, 0.5, -0.2, -1.5, -0.5, 0.2, 2.0]
    // t=0: 0 -> 0; t=1: 1.5>1 -> +1; t=2: 0.5>=0 -> stays +1; t=3: -0.2<0 -> 0;
    // t=4: -1.5<-1 -> -1; t=5: -0.5<=0 -> stays -1; t=6: 0.2>0 -> 0; t=7: 2.0>1 -> +1
    const std::vector<double> exp_thr = {0.0, 1.0, 1.0, 0.0, -1.0, -1.0, 0.0, 1.0};
    for (size_t i = 0; i < exp_thr.size(); ++i) {
        CHECK_NEAR(eval.signals[1].positions[i], exp_thr[i], 1e-12);
    }

    // Quantile check at t=7 (window [-1.5, -0.5, 0.2, 2.0], 2.0 has rank 1.0 > 0.8 => +1.0)
    CHECK_NEAR(eval.signals[2].positions[7], 1.0, 1e-12);
    // At t=4 (window [1.5, 0.5, -0.2, -1.5], -1.5 has rank 0.0 < 0.2 => -1.0)
    CHECK_NEAR(eval.signals[2].positions[4], -1.0, 1e-12);

    // Composite modes using just "lin"
    pq::BacktestRequest req;
    req.signals = {{"lin", 1.0}};
    req.cost_bps = 0.0;

    req.mode = "long_short";
    auto r_ls = pq::backtest(ds, pack, eval, req);
    CHECK_NEAR(r_ls.position[4], -0.75, 1e-12);

    req.mode = "long_only";
    auto r_lo = pq::backtest(ds, pack, eval, req);
    CHECK_NEAR(r_lo.position[4], 0.0, 1e-12);
    CHECK_NEAR(r_lo.position[1], 0.75, 1e-12);

    req.mode = "long_bias";
    auto r_lb = pq::backtest(ds, pack, eval, req);
    CHECK_NEAR(r_lb.position[4], 0.5 + 0.5 * (-0.75), 1e-12); // 0.125
    CHECK_NEAR(r_lb.position[7], 1.0, 1e-12);
}

void test_known_equity_curve_stats() {
    std::cout << "[test] stats on known equity curve\n";
    // Build a 11-day dataset with alternating returns: +2%, -1%, +2%, -1%, ...
    pq::Dataset ds;
    ds.target = "EQ";
    pq::PriceSeries ps;
    ps.symbol = "EQ";
    std::string d = "2025-01-02";
    double px = 100.0;
    const std::vector<double> rets = {0.02, -0.01, 0.02, -0.01, 0.02, -0.01, 0.02, -0.01, 0.02, -0.01};
    ps.dates.push_back(d);
    ps.close.push_back(px);
    for (double r : rets) {
        d = pq::add_business_days(d, 1);
        px *= (1.0 + r);
        ps.dates.push_back(d);
        ps.close.push_back(px);
    }
    ps.open = ps.high = ps.low = ps.close;
    ps.volume.assign(ps.dates.size(), 1000.0);
    ds.dates = ps.dates;
    ds.target_close = ps.close;
    ds.target_returns.assign(ps.dates.size(), pq::PQ_NAN);
    for (size_t i = 1; i < ps.dates.size(); ++i) {
        ds.target_returns[i] = ps.close[i] / ps.close[i - 1] - 1.0;
    }
    ds.prices.emplace("EQ", std::move(ps));

    // Constant +1.0 signal => position = +1.0 every day, 0 cost => strategy == benchmark
    pq::Pack pack;
    pack.name = "const-long";
    pack.target = "EQ";
    pack.trials = 1;
    pq::SignalDef sig;
    sig.id = "always_long";
    sig.name = "Always Long";
    sig.family = "test";
    sig.sign = 1.0;
    sig.expr_json = R"({"op":"const","v":2.0})";
    sig.rule.type = "linear";
    sig.rule.cap = 2.0;
    pack.signals.push_back(sig);

    auto eval = pq::evaluate_signals(ds, pack);
    pq::BacktestRequest req;
    req.mode = "long_short";
    req.cost_bps = 0.0;
    req.train_frac = 0.5;

    auto res = pq::backtest(ds, pack, eval, req);
    CHECK(res.equity.size() == 11);
    double expected_final = std::pow(1.02 * 0.99, 5);
    CHECK_NEAR(res.equity.back(), expected_final, 1e-12);
    CHECK_NEAR(res.bench.back(), expected_final, 1e-12);
    CHECK_NEAR(res.stats.maxdd, -0.01, 1e-12);
    CHECK_NEAR(res.stats.hit_rate, 0.5, 1e-12);
    CHECK_NEAR(res.stats.exposure, 1.0, 1e-12);
    CHECK_NEAR(res.stats.beta, 1.0, 1e-9);
    CHECK_NEAR(res.stats.alpha, 0.0, 1e-9);
    double expected_cagr = std::pow(expected_final, 252.0 / 10.0) - 1.0;
    CHECK_NEAR(res.stats.cagr, expected_cagr, 1e-9);
    CHECK_NEAR(res.stats.calmar, expected_cagr / 0.01, 1e-6);
    CHECK(res.stats.sharpe > 5.0);
    CHECK(res.stats.deflated_sharpe > 0.5 && res.stats.deflated_sharpe <= 1.0);
}

void test_fixture_and_inprocess_api() {
    std::cout << "[test] fixture dataset + in-process handle_api (no expr leak)\n";
    pq::Dataset ds = pq::load_dataset(PQ_FIXTURE_DIR, "IDX");
    CHECK(ds.dates.size() == 120);

    std::ifstream pf(fs::path(PQ_FIXTURE_DIR) / "pack.json");
    std::string pjson((std::istreambuf_iterator<char>(pf)), std::istreambuf_iterator<char>());
    pq::Pack pack = pq::parse_pack_json(pjson);
    auto eval = pq::evaluate_signals(ds, pack);
    pq::set_default_context(&ds, &pack, &eval);

    auto health = nlohmann::json::parse(pq::handle_api("GET", "/api/health", ""));
    CHECK(health["ok"] == true);
    CHECK(health["version"] == "0.2.1");

    std::string meta_str = pq::handle_api("GET", "/api/meta", "");
    // CRITICAL: expr definitions must NEVER be leaked over API
    CHECK(meta_str.find("\"expr\"") == std::string::npos);
    auto meta = nlohmann::json::parse(meta_str);
    CHECK(meta["target"] == "IDX");
    CHECK(meta["signals"].size() == 3);

    auto scan_j = nlohmann::json::parse(pq::handle_api("POST", "/api/scan", R"({"cost_bps":1.0})"));
    CHECK(scan_j["rows"].size() == 3);

    auto bt_j = nlohmann::json::parse(pq::handle_api("POST", "/api/backtest", R"({"mode":"long_bias","cost_bps":1.0})"));
    CHECK(bt_j["dates"].size() == 120);
    CHECK(bt_j["equity"].size() == 120);
    CHECK(bt_j["rolling_sharpe"].size() == 120);
    CHECK(bt_j["monthly"].size() >= 5);
    CHECK(bt_j["per_signal"].size() == 3);
    CHECK(bt_j["stats"].contains("deflated_sharpe"));

    auto ser_j = nlohmann::json::parse(pq::handle_api("GET", "/api/series/sig_a_z?from=2025-02-01&to=2025-03-31", ""));
    CHECK(ser_j["dates"].size() == ser_j["values"].size());
    CHECK(ser_j["dates"].size() > 30 && ser_j["dates"].size() < 50);

    // v0.2 endpoints via handle_api (also verify zero expr leaks)
    std::string trades_str = pq::handle_api("POST", "/api/trades", R"({"cost_bps":1.0,"impact_k":1.0,"horizon":1})");
    CHECK(trades_str.find("\"expr\"") == std::string::npos);
    auto trades_j = nlohmann::json::parse(trades_str);
    CHECK(trades_j["target"] == "IDX");
    CHECK(trades_j["asof"] == ds.dates.back());
    CHECK(trades_j["adv_usd"].get<double>() > 0.0);
    CHECK(trades_j["daily_vol"].get<double>() > 0.0);
    CHECK(trades_j["rows"].size() == 4); // 3 signals + composite

    std::string learn_str = pq::handle_api("POST", "/api/learn", R"({"method":"ewic","halflife":30,"rebalance":10,"lookback":60,"min_t":1.0})");
    CHECK(learn_str.find("\"expr\"") == std::string::npos);
    auto learn_j = nlohmann::json::parse(learn_str);
    CHECK(learn_j["dates"].size() == 120);
    CHECK(learn_j["weights_history"].size() >= 10);
    CHECK(learn_j["signal_health"].size() == 3);

    std::string summary_str = pq::handle_api("GET", "/api/summary", "");
    CHECK(summary_str.find("\"expr\"") == std::string::npos);
    auto sum_j = nlohmann::json::parse(summary_str);
    CHECK(sum_j["target"] == "IDX");
    CHECK(sum_j["asof"] == ds.dates.back());
    CHECK(sum_j["composite"].contains("direction"));
    CHECK(sum_j["composite"].contains("confidence"));
    CHECK(sum_j["composite"].contains("expected_edge_bps"));
    CHECK(sum_j["composite"].contains("optimal_usd"));
    CHECK(sum_j["top_trades"].size() <= 5 && sum_j["top_trades"].size() == 4);
    CHECK(sum_j["health"]["active"].get<int>() + sum_j["health"]["demoted"].get<int>() == 3);
    CHECK(sum_j["data"]["first"] == ds.dates.front());
    CHECK(sum_j["data"]["last"] == ds.dates.back());
    CHECK(sum_j["data"]["stale_series"].is_array());

    std::string fam_str = pq::handle_api("GET", "/api/families", "");
    CHECK(fam_str.find("\"expr\"") == std::string::npos);
    auto fam_j = nlohmann::json::parse(fam_str);
    CHECK(fam_j["families"].size() == 3); // group_a, group_b, price
    for (const auto& f : fam_j["families"]) {
        CHECK(f["count"].get<int>() == 1);
        CHECK(f.contains("mean_ic"));
        CHECK(f["best_signal"].contains("id"));
    }

    // Stale series detection (> 5 business days before asof)
    pq::Dataset ds_stale = ds;
    pq::Series stale_s{"old_series", {ds.dates[0], ds.dates[5]}, {1.0, 2.0}};
    ds_stale.raw_series.emplace("old_series", stale_s);
    auto sum_stale = pq::summary(ds_stale, pack, eval);
    bool found_stale = false;
    for (const auto& id : sum_stale.data.stale_series) {
        if (id == "old_series") found_stale = true;
    }
    CHECK(found_stale);
}

void test_impact_capacity_hand_computed() {
    std::cout << "[test] v0.2 impact/capacity/optimal/score against hand-computed values\n";
    // Build a 100-day dataset with alternating returns (+1.5%, -0.5%, +1.5%, -0.5%...) so daily_vol > 0
    // and constant dollar volume = close * volume = 100,000,000 ($100M) on every day.
    const size_t n = 100;
    pq::Dataset ds;
    ds.target = "TST";
    pq::PriceSeries ps;
    ps.symbol = "TST";
    std::string d = "2024-01-02";
    double px = 100.0;
    const double target_dv = 1e8; // $100M ADV exact
    for (size_t i = 0; i < n; ++i) {
        ps.dates.push_back(d);
        if (i > 0) {
            double r = (i % 2 == 1) ? 0.015 : -0.005; // mean = +0.5% (50 bps), std > 0
            px *= (1.0 + r);
        }
        ps.open.push_back(px);
        ps.high.push_back(px);
        ps.low.push_back(px);
        ps.close.push_back(px);
        ps.volume.push_back(target_dv / px);
        d = pq::add_business_days(d, 1);
    }
    ds.dates = ps.dates;
    ds.target_close = ps.close;
    ds.target_returns.assign(n, pq::PQ_NAN);
    for (size_t i = 1; i < n; ++i) {
        ds.target_returns[i] = ds.target_close[i] / ds.target_close[i - 1] - 1.0;
    }
    ds.prices.emplace("TST", std::move(ps));

    // Constant signal s_t = +1.0 => linear cap=2.0 => position = +0.5 every day
    pq::Series ser{"s1", ds.dates, std::vector<double>(n, 1.0)};
    ds.raw_series.emplace("s1", ser);

    pq::Pack pack;
    pack.name = "hand-pack";
    pack.target = "TST";
    pq::SignalDef def;
    def.id = "sig1";
    def.name = "Sig 1";
    def.family = "test";
    def.sign = 1.0;
    def.expr_json = R"({"ref":"s1"})";
    def.rule.type = "linear";
    def.rule.cap = 2.0;
    pack.signals.push_back(def);

    auto eval = pq::evaluate_signals(ds, pack);
    pq::TradesRequest req;
    req.cost_bps = 10.0; // 10 bps cost -> net edge = 50 - 10 = 40 bps (0.004)
    req.impact_k = 1.5;
    req.aum = {1e6, 1e8, 1e10};
    auto res = pq::trades(ds, pack, eval, req);

    CHECK_NEAR(res.adv_usd, 1e8, 1e-2);
    // Trailing 20-day returns: 10 of +0.015 and 10 of -0.005 => mean=0.005, var = 20 * 0.01^2 / 19
    double expected_vol = std::sqrt(20.0 * 0.01 * 0.01 / 19.0);
    CHECK_NEAR(res.daily_vol, expected_vol, 1e-12);

    const pq::TradeRow* row = nullptr;
    for (const auto& r : res.rows) {
        if (r.id == "sig1") { row = &r; break; }
    }
    CHECK(row != nullptr);
    if (!row) return;

    CHECK(row->direction == "long");
    CHECK_NEAR(row->position, 0.5, 1e-12);
    CHECK(row->trades_n == 99);

    // Hand-compute exact formulas from row->edge_bps, res.adv_usd, res.daily_vol, req.impact_k
    double edge = row->edge_bps / 1e4;
    double k_vol = req.impact_k * res.daily_vol;
    double exp_cap = res.adv_usd * std::pow(edge / k_vol, 2);
    double exp_opt = res.adv_usd * std::pow((2.0 * edge) / (3.0 * k_vol), 2);
    double exp_prof = exp_opt * (edge / 3.0);

    CHECK_NEAR(row->capacity_usd, exp_cap, 1e-3);
    CHECK_NEAR(row->optimal_usd, exp_opt, 1e-3);
    CHECK_NEAR(row->optimal_usd / row->capacity_usd, 4.0 / 9.0, 1e-12);
    CHECK_NEAR(row->profit_at_optimal_usd, exp_prof, 1e-4);

    // Verify profit_by_aum
    CHECK(row->profit_by_aum.size() == 3);
    for (const auto& ap : row->profit_by_aum) {
        double exp_sz = std::min(ap.aum * 0.5, exp_opt);
        double exp_imp = k_vol * std::sqrt(exp_sz / res.adv_usd);
        CHECK_NEAR(ap.size_usd, exp_sz, 1e-3);
        CHECK_NEAR(ap.impact_bps, exp_imp * 1e4, 1e-6);
        CHECK_NEAR(ap.exp_profit_usd, exp_sz * (edge - exp_imp), 1e-4);
    }

    // Verify score formula
    double exp_score = exp_prof * std::max(0.0, row->confidence - 0.5) * std::clamp(row->edge_t / 2.0, 0.0, 1.0);
    CHECK_NEAR(row->score, exp_score, 1e-6);
}

void test_confidence_calibration_60pct() {
    std::cout << "[test] v0.2 confidence calibration recovers 60% hit rate within 90% Beta interval\n";
    const size_t n = 301; // 300 past trades: exact 3 up, 2 down repeating => 180 hits / 300 = 60.0%
    pq::Dataset ds;
    ds.target = "CAL";
    pq::PriceSeries ps;
    ps.symbol = "CAL";
    std::string d = "2024-01-02";
    double px = 100.0;
    for (size_t i = 0; i < n; ++i) {
        ps.dates.push_back(d);
        if (i > 0) {
            double r = ((i - 1) % 5 < 3) ? 0.01 : -0.01;
            px *= (1.0 + r);
        }
        ps.open.push_back(px);
        ps.high.push_back(px);
        ps.low.push_back(px);
        ps.close.push_back(px);
        ps.volume.push_back(1e6);
        d = pq::add_business_days(d, 1);
    }
    ds.dates = ps.dates;
    ds.target_close = ps.close;
    ds.target_returns.assign(n, pq::PQ_NAN);
    for (size_t i = 1; i < n; ++i) {
        ds.target_returns[i] = ds.target_close[i] / ds.target_close[i - 1] - 1.0;
    }
    ds.prices.emplace("CAL", std::move(ps));

    pq::Series ser{"s_cal", ds.dates, std::vector<double>(n, 1.5)};
    ds.raw_series.emplace("s_cal", ser);

    pq::Pack pack;
    pack.name = "cal-pack";
    pack.target = "CAL";
    pq::SignalDef def;
    def.id = "cal_sig";
    def.name = "Cal Signal";
    def.family = "cal";
    def.sign = 1.0;
    def.expr_json = R"({"ref":"s_cal"})";
    def.rule.type = "linear";
    def.rule.cap = 2.0;
    pack.signals.push_back(def);

    auto eval = pq::evaluate_signals(ds, pack);
    auto res = pq::trades(ds, pack, eval, {});

    const pq::TradeRow* row = nullptr;
    for (const auto& r : res.rows) {
        if (r.id == "cal_sig") { row = &r; break; }
    }
    CHECK(row != nullptr);
    if (!row) return;

    CHECK(row->trades_n == 300);
    // Beta(181, 121): mean = 181/302 = 0.5993377
    CHECK_NEAR(row->confidence, 181.0 / 302.0, 1e-6);
    CHECK(row->confidence_lo < 0.60 && 0.60 < row->confidence_hi);
    CHECK(row->confidence_lo > 0.50 && row->confidence_hi < 0.70);
}

void test_v2_no_lookahead() {
    std::cout << "[test] v0.2 no-lookahead: mutating future data never changes past trades or learned weights\n";
    const size_t n = 300;
    pq::Dataset ds = make_tiny_dataset(n);

    // Give target realistic varying returns & volumes
    uint64_t rng = 0x55AA123456789ULL;
    auto next_u = [&]() {
        rng ^= rng << 13;
        rng ^= rng >> 7;
        rng ^= rng << 17;
        return static_cast<double>(rng & 0xFFFFu) / 65536.0 - 0.5;
    };
    double px = 100.0;
    auto& ps = ds.prices["TST"];
    for (size_t i = 0; i < n; ++i) {
        if (i > 0) px *= (1.0 + 0.02 * next_u());
        ps.close[i] = px;
        ps.volume[i] = 1e6 * (1.0 + std::abs(next_u()));
        ds.target_close[i] = px;
        if (i > 0) ds.target_returns[i] = ds.target_close[i] / ds.target_close[i - 1] - 1.0;
    }

    pq::Pack pack;
    pack.name = "nl-pack";
    pack.target = "TST";
    for (int s = 0; s < 3; ++s) {
        std::string sid = "s" + std::to_string(s);
        pq::Series ser{sid, ds.dates, {}};
        double v = 50.0;
        for (size_t i = 0; i < n; ++i) {
            v = std::max(1.0, v + next_u() * 2.0);
            ser.values.push_back(v);
        }
        ds.raw_series.emplace(sid, std::move(ser));

        pq::SignalDef def;
        def.id = sid;
        def.name = sid;
        def.family = "nl";
        def.sign = 1.0;
        def.expr_json = "{\"op\":\"zscore\",\"win\":20,\"x\":{\"ref\":\"" + sid + "\"}}";
        def.rule.type = "linear";
        def.rule.cap = 2.0;
        pack.signals.push_back(def);
    }

    const size_t cut = 200;
    const std::string cut_date = ds.dates[cut];

    auto eval_before = pq::evaluate_signals(ds, pack);
    pq::TradesRequest treq;
    treq.to = cut_date;
    auto tr_before = pq::trades(ds, pack, eval_before, treq);

    pq::LearnRequest lreq_ewic;
    lreq_ewic.to = cut_date;
    lreq_ewic.method = "ewic";
    lreq_ewic.rebalance = 15;
    lreq_ewic.lookback = 100;
    auto le_before = pq::learn(ds, pack, eval_before, lreq_ewic);

    pq::LearnRequest lreq_ridge = lreq_ewic;
    lreq_ridge.method = "ridge";
    auto lr_before = pq::learn(ds, pack, eval_before, lreq_ridge);

    // Mutate ALL future data strictly after cut (including cut + 1!)
    for (size_t i = cut + 1; i < n; ++i) {
        double spike = (i % 2 == 0) ? 5000.0 : 10.0;
        ds.prices["TST"].close[i] = spike;
        ds.prices["TST"].volume[i] = 9e9;
        ds.target_close[i] = spike;
        ds.target_returns[i] = ds.target_close[i] / ds.target_close[i - 1] - 1.0;
        for (auto& [k, ser] : ds.raw_series) {
            ser.values[i] = (i % 2 == 0) ? 99999.0 : -88888.0;
        }
    }
    ds.clear_cache();

    auto eval_after = pq::evaluate_signals(ds, pack);
    auto tr_after = pq::trades(ds, pack, eval_after, treq);
    auto le_after = pq::learn(ds, pack, eval_after, lreq_ewic);
    auto lr_after = pq::learn(ds, pack, eval_after, lreq_ridge);

    CHECK_NEAR(tr_before.adv_usd, tr_after.adv_usd, 1e-12);
    CHECK_NEAR(tr_before.daily_vol, tr_after.daily_vol, 1e-12);
    CHECK(tr_before.rows.size() == tr_after.rows.size());
    for (size_t i = 0; i < tr_before.rows.size(); ++i) {
        CHECK(tr_before.rows[i].id == tr_after.rows[i].id);
        CHECK_NEAR(tr_before.rows[i].confidence, tr_after.rows[i].confidence, 1e-12);
        CHECK_NEAR(tr_before.rows[i].confidence_lo, tr_after.rows[i].confidence_lo, 1e-12);
        CHECK_NEAR(tr_before.rows[i].confidence_hi, tr_after.rows[i].confidence_hi, 1e-12);
        CHECK_NEAR(tr_before.rows[i].edge_bps, tr_after.rows[i].edge_bps, 1e-12);
        CHECK_NEAR(tr_before.rows[i].score, tr_after.rows[i].score, 1e-12);
    }

    CHECK(le_before.weights_history.size() == le_after.weights_history.size());
    for (size_t r = 0; r < le_before.weights_history.size(); ++r) {
        for (size_t s = 0; s < le_before.weights_history[r].weights.size(); ++s) {
            CHECK_NEAR(le_before.weights_history[r].weights[s].weight,
                       le_after.weights_history[r].weights[s].weight, 1e-12);
        }
    }
    CHECK(lr_before.weights_history.size() == lr_after.weights_history.size());
    for (size_t r = 0; r < lr_before.weights_history.size(); ++r) {
        for (size_t s = 0; s < lr_before.weights_history[r].weights.size(); ++s) {
            CHECK_NEAR(lr_before.weights_history[r].weights[s].weight,
                       lr_after.weights_history[r].weights[s].weight, 1e-12);
        }
    }
}

void test_auto_demote_and_pqv1_roundtrip() {
    std::cout << "[test] v0.2 auto-demote on decaying signal + PQV1 learned profile round-trip\n";
    const size_t n = 400;
    pq::Dataset ds = make_tiny_dataset(n);

    uint64_t rng = 0xCAFEBABE12345ULL;
    auto next_u = [&]() {
        rng ^= rng << 13;
        rng ^= rng >> 7;
        rng ^= rng << 17;
        return static_cast<double>(rng & 0xFFFFu) / 65536.0 - 0.5;
    };

    // Generate target returns
    std::vector<double> rets(n, 0.0);
    double px = 100.0;
    auto& ps = ds.prices["TST"];
    for (size_t i = 0; i < n; ++i) {
        if (i > 0) {
            rets[i] = 0.02 * next_u();
            px *= (1.0 + rets[i]);
        }
        ps.close[i] = px;
        ds.target_close[i] = px;
        if (i > 0) ds.target_returns[i] = rets[i];
    }

    // sig_good: predicts rets[t+1] strongly throughout all 400 days
    // sig_decay: predicts rets[t+1] strongly for t < 150, then turns to pure noise for t >= 150
    pq::Series s_good{"good", ds.dates, std::vector<double>(n, 0.0)};
    pq::Series s_decay{"decay", ds.dates, std::vector<double>(n, 0.0)};
    for (size_t t = 0; t + 1 < n; ++t) {
        double true_sig = rets[t + 1] * 100.0;
        s_good.values[t] = true_sig + 0.3 * next_u();
        if (t < 150) {
            s_decay.values[t] = true_sig + 0.3 * next_u();
        } else {
            s_decay.values[t] = -0.2 * true_sig + 2.0 * next_u(); // turns to noise / slight decay
        }
    }
    ds.raw_series.emplace("good", std::move(s_good));
    ds.raw_series.emplace("decay", std::move(s_decay));

    pq::Pack pack;
    pack.name = "demote-pack";
    pack.target = "TST";
    for (const std::string& sid : {"good", "decay"}) {
        pq::SignalDef def;
        def.id = sid;
        def.name = sid;
        def.family = "alpha";
        def.sign = 1.0;
        def.expr_json = "{\"ref\":\"" + sid + "\"}";
        def.rule.type = "linear";
        def.rule.cap = 2.0;
        pack.signals.push_back(def);
    }

    auto eval = pq::evaluate_signals(ds, pack);
    pq::LearnRequest req;
    req.method = "ewic";
    req.halflife = 30.0;
    req.rebalance = 10;
    req.lookback = 120;
    req.min_t = 1.0;

    auto res = pq::learn(ds, pack, eval, req);
    CHECK(res.signal_health.size() == 2);

    // Early (around rebalance #10 = day 100): both signals should have positive weight
    CHECK(res.weights_history.size() > 15);
    double early_decay_w = res.weights_history[10].weights[1].weight;
    CHECK(early_decay_w > 0.2);

    // At the end (day 399): sig_good active (~1.0 weight), sig_decay demoted (0.0 weight)
    CHECK(res.signal_health[0].state == "active");
    CHECK(res.signal_health[1].state == "demoted");
    CHECK(res.signal_health[1].last_change > ds.dates[150]);
    CHECK_NEAR(res.weights_history.back().weights[0].weight, 1.0, 1e-9);
    CHECK_NEAR(res.weights_history.back().weights[1].weight, 0.0, 1e-9);

    // PQV1 learned profile round-trip
    fs::path tmp = fs::temp_directory_path() / "pq_test_learn_pqv1";
    fs::create_directories(tmp);
    fs::path prof_path = tmp / "learned.pqv";

    const uint64_t ops = crypto_pwhash_OPSLIMIT_INTERACTIVE;
    const uint64_t mem = crypto_pwhash_MEMLIMIT_INTERACTIVE;
    pq::save_learned_profile(ds, pack, req, res, prof_path.string(), "learn-pass-123", ops, mem);

    std::string plain = pq::decrypt_bytes(prof_path.string(), "learn-pass-123", "PQV1");
    CHECK(plain.find("\"expr\"") == std::string::npos);
    auto pj = nlohmann::json::parse(plain);
    CHECK(pj["type"] == "learned_profile");
    CHECK(pj["method"] == "ewic");
    CHECK(pj["target"] == "TST");
    CHECK_NEAR(pj["weights"]["good"].get<double>(), 1.0, 1e-9);
    CHECK_NEAR(pj["weights"]["decay"].get<double>(), 0.0, 1e-9);
    CHECK(pj["signal_health"].size() == 2);

    // Wrong passphrase must fail
    bool wrong_caught = false;
    try {
        (void)pq::decrypt_bytes(prof_path.string(), "wrong-pass", "PQV1");
    } catch (const pq::PackError&) {
        wrong_caught = true;
    }
    CHECK(wrong_caught);

    fs::remove_all(tmp);
}

void test_performance_1500x100() {
    std::cout << "[test] performance: 1500 days x 100 signals scan < 100 ms\n";
    const size_t n_days = 1500;
    const size_t n_sigs = 100;

    pq::Dataset ds = make_tiny_dataset(n_days);
    pq::Pack pack;
    pack.name = "perf-pack";
    pack.target = "TST";
    pack.zwindow = 60;

    uint64_t rng = 0xDEADBEEFCAFEBABEULL;
    auto next_u = [&]() {
        rng ^= rng << 13;
        rng ^= rng >> 7;
        rng ^= rng << 17;
        return static_cast<double>(rng & 0xFFFFu) / 65536.0;
    };

    for (size_t s = 0; s < n_sigs; ++s) {
        std::string sid = "f" + std::to_string(s);
        pq::Series ser{sid, ds.dates, {}};
        ser.values.reserve(n_days);
        double v = 100.0;
        for (size_t i = 0; i < n_days; ++i) {
            v = std::max(1.0, v + (next_u() - 0.5) * 3.0);
            ser.values.push_back(v);
        }
        ds.raw_series.emplace(sid, std::move(ser));

        pq::SignalDef def;
        def.id = sid;
        def.name = sid;
        def.family = "perf";
        def.sign = 1.0;
        def.expr_json = "{\"op\":\"zscore\",\"win\":60,\"x\":{\"op\":\"log\",\"x\":{\"ref\":\"" + sid + "\"}}}";
        def.rule.type = "linear";
        def.rule.cap = 2.0;
        pack.signals.push_back(std::move(def));
    }

    auto t0 = std::chrono::steady_clock::now();
    auto eval = pq::evaluate_signals(ds, pack);
    auto rows = pq::scan(ds, pack, eval, {});
    auto t1 = std::chrono::steady_clock::now();
    double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    std::cout << "  1500 days x 100 signals eval+scan: " << ms << " ms\n";
    CHECK(rows.size() == n_sigs);
    CHECK(ms < 100.0);

    // v0.2 performance budgets: /api/trades < 50 ms; /api/learn < 300 ms
    auto tt0 = std::chrono::steady_clock::now();
    auto tr = pq::trades(ds, pack, eval, {});
    auto tt1 = std::chrono::steady_clock::now();
    double trades_ms = std::chrono::duration<double, std::milli>(tt1 - tt0).count();
    std::cout << "  1500 days x 100 signals trades:    " << trades_ms << " ms\n";
    CHECK(tr.rows.size() == n_sigs + 1);
    CHECK(trades_ms < 50.0);

    pq::LearnRequest lreq;
    lreq.method = "ewic";
    auto le0 = std::chrono::steady_clock::now();
    auto le = pq::learn(ds, pack, eval, lreq);
    auto le1 = std::chrono::steady_clock::now();
    double ewic_ms = std::chrono::duration<double, std::milli>(le1 - le0).count();
    std::cout << "  1500 days x 100 signals learn(ewic):  " << ewic_ms << " ms\n";
    CHECK(le.signal_health.size() == n_sigs);
    CHECK(ewic_ms < 300.0);

    lreq.method = "ridge";
    auto lr0 = std::chrono::steady_clock::now();
    auto lr = pq::learn(ds, pack, eval, lreq);
    auto lr1 = std::chrono::steady_clock::now();
    double ridge_ms = std::chrono::duration<double, std::milli>(lr1 - lr0).count();
    std::cout << "  1500 days x 100 signals learn(ridge): " << ridge_ms << " ms\n";
    CHECK(lr.signal_health.size() == n_sigs);
    CHECK(ridge_ms < 300.0);
}

} // namespace

int main() {
    try {
        pq::init_crypto();
        test_crypto_roundtrip_and_errors();
        test_lag_shifting_and_alignment();
        test_all_expr_ops_and_no_lookahead();
        test_rules_and_composite_modes();
        test_known_equity_curve_stats();
        test_fixture_and_inprocess_api();
        test_impact_capacity_hand_computed();
        test_confidence_calibration_60pct();
        test_v2_no_lookahead();
        test_auto_demote_and_pqv1_roundtrip();
        test_performance_1500x100();
    } catch (const std::exception& e) {
        std::cerr << "UNCAUGHT EXCEPTION: " << e.what() << "\n";
        return 1;
    }

    if (g_failures > 0) {
        std::cerr << "FAILED: " << g_failures << " check(s) failed.\n";
        return 1;
    }
    std::cout << "ALL TESTS PASSED\n";
    return 0;
}
