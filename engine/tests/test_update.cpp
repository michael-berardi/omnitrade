#include "pq/engine.hpp"
#include "update.hpp"

#include <sodium.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>
#endif

namespace fs = std::filesystem;
namespace upd = pq::update;

namespace {

int g_failures = 0;

void fail(const std::string& msg, const char* file, int line) {
    std::cerr << "FAIL [" << file << ":" << line << "]: " << msg << "\n";
    ++g_failures;
}

#define CHECK(cond) do { if (!(cond)) fail(#cond, __FILE__, __LINE__); } while (0)

struct TempDir {
    fs::path path;
    explicit TempDir(const std::string& name) {
        path = fs::temp_directory_path() / ("omnitrade_test_update_" + name);
        std::error_code ec;
        fs::remove_all(path, ec);
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

std::string read_file_str(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

void write_file_str(const fs::path& p, const std::string& data) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f << data;
}

void test_semver_parse_and_compare() {
    std::cout << "[test] semver parse and compare\n";
    auto v1 = upd::parse_stable_semver("0.1.0");
    CHECK(v1.has_value());
    CHECK(v1->major == 0 && v1->minor == 1 && v1->patch == 0);

    auto v2 = upd::parse_stable_semver("v1.2.3");
    CHECK(v2.has_value());
    CHECK(v2->major == 1 && v2->minor == 2 && v2->patch == 3);

    // Reject prereleases, build metadata, leading zeros, garbage
    CHECK(!upd::parse_stable_semver("").has_value());
    CHECK(!upd::parse_stable_semver("abc").has_value());
    CHECK(!upd::parse_stable_semver("1.2").has_value());
    CHECK(!upd::parse_stable_semver("1.2.3.4").has_value());
    CHECK(!upd::parse_stable_semver("1.2.3-rc1").has_value());
    CHECK(!upd::parse_stable_semver("0.2.0-beta.1").has_value());
    CHECK(!upd::parse_stable_semver("1.2.3+build42").has_value());
    CHECK(!upd::parse_stable_semver("01.2.3").has_value());
    CHECK(!upd::parse_stable_semver("-1.0.0").has_value());

    // Comparison
    CHECK(upd::is_newer_version("0.1.0", "0.1.1"));
    CHECK(upd::is_newer_version("0.1.0", "0.2.0"));
    CHECK(upd::is_newer_version("0.1.0", "1.0.0"));
    CHECK(upd::is_newer_version("0.1.0", "v0.2.0"));
    CHECK(!upd::is_newer_version("0.1.0", "0.1.0"));
    CHECK(!upd::is_newer_version("0.2.0", "0.1.9"));
    CHECK(!upd::is_newer_version("1.0.0", "0.9.9"));
    CHECK(!upd::is_newer_version("0.1.0", "0.2.0-rc1"));
    CHECK(!upd::is_newer_version("0.1.0", "not-a-version"));
}

void test_github_release_json_and_assets() {
    std::cout << "[test] GitHub release JSON parsing and asset selection\n";
    const std::string payload = R"({
        "tag_name": "v0.3.0",
        "draft": false,
        "prerelease": false,
        "html_url": "https://github.com/michael-berardi/omnitrade/releases/tag/v0.3.0",
        "body": "Line 1\nLine 2\nLine 3",
        "assets": [
            {"name": "omnitrade-macos-arm64", "browser_download_url": "https://example.invalid/macos-arm64"},
            {"name": "omnitrade-linux-x86_64", "browser_download_url": "https://example.invalid/linux-x86_64"},
            {"name": "omnitrade-windows-x86_64.exe", "browser_download_url": "https://example.invalid/win-x64.exe"},
            {"name": "SHA256SUMS", "browser_download_url": "https://example.invalid/SHA256SUMS"}
        ]
    })";

    std::string err;
    auto rel = upd::parse_github_release_json(payload, &err);
    CHECK(rel.has_value());
    CHECK(rel->version == "0.3.0");
    CHECK(!rel->draft && !rel->prerelease);
    CHECK(rel->assets.size() == 4);

    auto mac_asset = upd::select_platform_asset(rel->assets, "macos", "arm64");
    CHECK(mac_asset.has_value() && mac_asset->name == "omnitrade-macos-arm64");

    // Backward compatibility: legacy `darwin` asset names still resolve on macOS.
    std::vector<upd::ReleaseAsset> legacy_assets = {
        {"omnitrade-darwin-arm64", "https://example.invalid/darwin-arm64"},
    };
    auto legacy_mac = upd::select_platform_asset(legacy_assets, "macos", "arm64");
    CHECK(legacy_mac.has_value() && legacy_mac->name == "omnitrade-darwin-arm64");

    auto lin_asset = upd::select_platform_asset(rel->assets, "linux", "x86_64");
    CHECK(lin_asset.has_value() && lin_asset->name == "omnitrade-linux-x86_64");

    auto win_asset = upd::select_platform_asset(rel->assets, "windows", "x86_64");
    CHECK(win_asset.has_value() && win_asset->name == "omnitrade-windows-x86_64.exe");

    auto sums = upd::find_sha256sums_asset(rel->assets);
    CHECK(sums.has_value() && sums->name == "SHA256SUMS");

    // Draft / prerelease flags preserved and prerelease tag rejected as stable
    auto pre = upd::parse_github_release_json(R"({"tag_name":"v0.4.0-rc1","draft":false,"prerelease":true})");
    CHECK(pre.has_value());
    CHECK(pre->prerelease);
    CHECK(pre->version.empty());
}

void test_throttle_skip_and_opt_out() {
    std::cout << "[test] 24h throttle, skip-version, CI/env/non-TTY/JSON opt-out\n";
    upd::EnvInfo tty_env;
    tty_env.stdout_is_tty = true;
    tty_env.stderr_is_tty = true;
    tty_env.stdin_is_tty = true;

    upd::UpdateState st;
    const int64_t t0 = 1700000000;

    // Fresh empty state -> should check
    CHECK(upd::should_check_automatically(tty_env, st, t0));

    // Checked 1 hour ago -> throttled (24h window)
    st.last_check_epoch = t0 - 3600;
    CHECK(!upd::should_check_automatically(tty_env, st, t0));

    // Checked 24h + 1s ago -> check again
    st.last_check_epoch = t0 - upd::kCheckIntervalSeconds - 1;
    CHECK(upd::should_check_automatically(tty_env, st, t0));

    // Disabled -> never checks
    st.disabled = true;
    CHECK(!upd::should_check_automatically(tty_env, st, t0));
    st.disabled = false;

    // CI, OMNITRADE_NO_UPDATE_CHECK, non-TTY, JSON output -> all silent
    {
        upd::EnvInfo e = tty_env;
        e.ci = true;
        CHECK(!upd::should_check_automatically(e, st, t0));
    }
    {
        upd::EnvInfo e = tty_env;
        e.no_update_check_env = true;
        CHECK(!upd::should_check_automatically(e, st, t0));
    }
    {
        upd::EnvInfo e = tty_env;
        e.stdout_is_tty = false;
        CHECK(!upd::should_check_automatically(e, st, t0));
    }
    {
        upd::EnvInfo e = tty_env;
        e.stderr_is_tty = false;
        CHECK(!upd::should_check_automatically(e, st, t0));
    }
    {
        upd::EnvInfo e = tty_env;
        e.json_output = true;
        CHECK(!upd::should_check_automatically(e, st, t0));
    }

    // Notice display + skip-version + 24h per-version notice throttle
    st.latest_version = "0.2.0";
    CHECK(upd::should_show_notice(tty_env, st, "0.1.0", t0));

    // Silent in CI / JSON / non-TTY
    {
        upd::EnvInfo e = tty_env;
        e.json_output = true;
        CHECK(!upd::should_show_notice(e, st, "0.1.0", t0));
    }
    {
        upd::EnvInfo e = tty_env;
        e.ci = true;
        CHECK(!upd::should_show_notice(e, st, "0.1.0", t0));
    }

    // Skip 0.2.0 -> suppressed for 0.2.0, notified again for 0.3.0
    st.skipped_version = "0.2.0";
    CHECK(!upd::should_show_notice(tty_env, st, "0.1.0", t0));
    st.latest_version = "0.3.0";
    CHECK(upd::should_show_notice(tty_env, st, "0.1.0", t0));

    // Already notified for 0.3.0 within 24h -> suppressed until 24h elapses
    st.last_notified_version = "0.3.0";
    st.last_notified_epoch = t0 - 100;
    CHECK(!upd::should_show_notice(tty_env, st, "0.1.0", t0));
    CHECK(upd::should_show_notice(tty_env, st, "0.1.0", t0 + upd::kCheckIntervalSeconds));
}

void test_state_persistence_and_cli_flags() {
    std::cout << "[test] state persistence, permissions, CLI flags (--disable/--enable/--auto/--skip/--forget)\n";
    TempDir tmp("state");

    upd::UpdateState st;
    st.last_check_epoch = 1700000123;
    st.latest_version = "0.2.5";
    st.skipped_version = "0.2.0";
    st.disabled = false;
    st.auto_update = true;
    st.last_error = "network timeout";

    std::string err;
    CHECK(upd::save_state(tmp.path, st, &err));

#ifndef _WIN32
    struct stat sb {};
    CHECK(::stat(upd::state_file_path(tmp.path).c_str(), &sb) == 0);
    CHECK((sb.st_mode & 0777) == 0600);
#endif

    upd::UpdateState loaded = upd::load_state(tmp.path);
    CHECK(loaded.last_check_epoch == 1700000123);
    CHECK(loaded.latest_version == "0.2.5");
    CHECK(loaded.skipped_version == "0.2.0");
    CHECK(loaded.auto_update == true);
    CHECK(loaded.last_error == "network timeout");

    // CLI subcommand flags (no network)
    std::istringstream in;
    std::ostringstream out, errout;

    CHECK(upd::run_update_command({"--disable"}, "0.1.0", in, out, errout, tmp.path, tmp.path / "omnitrade") == 0);
    CHECK(upd::load_state(tmp.path).disabled == true);

    CHECK(upd::run_update_command({"--enable"}, "0.1.0", in, out, errout, tmp.path, tmp.path / "omnitrade") == 0);
    CHECK(upd::load_state(tmp.path).disabled == false);

    CHECK(upd::run_update_command({"--auto", "off"}, "0.1.0", in, out, errout, tmp.path, tmp.path / "omnitrade") == 0);
    CHECK(upd::load_state(tmp.path).auto_update == false);

    CHECK(upd::run_update_command({"--auto", "on"}, "0.1.0", in, out, errout, tmp.path, tmp.path / "omnitrade") == 0);
    CHECK(upd::load_state(tmp.path).auto_update == true);

    out.str("");
    CHECK(upd::run_update_command({"--auto", "status"}, "0.1.0", in, out, errout, tmp.path, tmp.path / "omnitrade") == 0);
    CHECK(out.str().find("Automatic updates: on") != std::string::npos);

    // --skip uses cached latest_version (0.2.5) without network
    CHECK(upd::run_update_command({"--skip"}, "0.1.0", in, out, errout, tmp.path, tmp.path / "omnitrade") == 0);
    CHECK(upd::load_state(tmp.path).skipped_version == "0.2.5");

    // --forget removes state file
    CHECK(upd::run_update_command({"--forget"}, "0.1.0", in, out, errout, tmp.path, tmp.path / "omnitrade") == 0);
    CHECK(!fs::exists(upd::state_file_path(tmp.path)));
}

void test_sha256sums_parse_and_verify() {
    std::cout << "[test] SHA256SUMS parse and libsodium crypto_hash_sha256 verify\n";
    // NIST test vector for "abc"
    const std::string abc_hash = upd::sha256_bytes_hex("abc", 3);
    CHECK(abc_hash == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");

    TempDir tmp("sha256");
    fs::path bin_path = tmp.path / "omnitrade-macos-arm64";
    write_file_str(bin_path, "abc");

    const std::string sums =
        "# release checksums\n"
        "0000000000000000000000000000000000000000000000000000000000000000  omnitrade-linux-x86_64\n"
        "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD *./omnitrade-macos-arm64\n";

    auto parsed = upd::parse_sha256sums_for_asset(sums, "omnitrade-macos-arm64");
    CHECK(parsed.has_value() && *parsed == abc_hash);

    std::string err;
    CHECK(upd::verify_file_sha256(bin_path, sums, "omnitrade-macos-arm64", &err));

    // Missing entry refuses
    err.clear();
    CHECK(!upd::verify_file_sha256(bin_path, sums, "omnitrade-missing", &err));
    CHECK(err.find("missing") != std::string::npos);

    // Tampered file refuses
    write_file_str(bin_path, "abd");
    err.clear();
    CHECK(!upd::verify_file_sha256(bin_path, sums, "omnitrade-macos-arm64", &err));
    CHECK(err.find("mismatch") != std::string::npos);
}

void test_atomic_swap_and_rollback() {
    std::cout << "[test] atomic binary swap, omnitrade.prev, and --rollback\n";
    TempDir tmp("swap");
    fs::path exe = tmp.path / "omnitrade";
    fs::path staged = tmp.path / "downloaded_new";
    write_file_str(exe, "OLD_BINARY_V1");
    write_file_str(staged, "NEW_BINARY_V2");

    std::string err;
    CHECK(upd::atomic_swap_binary(exe, staged, &err));
    CHECK(read_file_str(exe) == "NEW_BINARY_V2");

    fs::path prev = upd::rollback_path_for(exe);
    CHECK(prev.filename() == "omnitrade.prev");
    CHECK(fs::exists(prev));
    CHECK(read_file_str(prev) == "OLD_BINARY_V1");

    // Rollback via CLI subcommand restores OLD_BINARY_V1
    std::istringstream in;
    std::ostringstream out, errout;
    CHECK(upd::run_update_command({"--rollback"}, "0.2.0", in, out, errout, tmp.path, exe) == 0);
    CHECK(read_file_str(exe) == "OLD_BINARY_V1");
    CHECK(!fs::exists(prev));

    // Second rollback fails cleanly with message
    errout.str("");
    CHECK(upd::run_update_command({"--rollback"}, "0.1.0", in, out, errout, tmp.path, exe) == 1);
    CHECK(errout.str().find("no previous version") != std::string::npos);
}

void test_notice_notes_log_and_pkgmgr() {
    std::cout << "[test] notice text, 10-line notes truncation, bounded log, package-manager detection\n";
    std::string notice = upd::format_notice("0.1.0", "0.2.0", false);
    CHECK(notice.find("omnitrade 0.2.0 available (you have 0.1.0)") != std::string::npos);
    CHECK(notice.find("omnitrade update --auto on") != std::string::npos);
    CHECK(notice.find("omnitrade update --skip") != std::string::npos);

    std::ostringstream many_lines;
    for (int i = 1; i <= 15; ++i) {
        many_lines << "Change " << i << "\n";
    }
    std::string trunc = upd::truncate_release_notes(many_lines.str(), 10);
    CHECK(trunc.find("Change 10") != std::string::npos);
    CHECK(trunc.find("Change 11") == std::string::npos);
    CHECK(trunc.find("...") != std::string::npos);

    // Bounded log stays <= kMaxLogBytes (256 KB)
    TempDir tmp("log");
    std::string chunk(40000, 'x');
    for (int i = 0; i < 10; ++i) {
        upd::append_bounded_log(tmp.path, chunk);
    }
    CHECK(fs::file_size(upd::log_file_path(tmp.path)) <= upd::kMaxLogBytes);

    // Package manager detection
    auto brew = upd::detect_package_manager_upgrade_cmd("/opt/homebrew/Cellar/omnitrade/0.1.0/bin/omnitrade");
    CHECK(brew.has_value() && *brew == "brew upgrade omnitrade");
    auto local = upd::detect_package_manager_upgrade_cmd("/usr/local/bin/omnitrade");
    CHECK(!local.has_value());
}

} // namespace

namespace pq::update {
std::size_t httplib_request_size_update_tu();
std::size_t httplib_request_size_api_tu();
}

int main() {
    // Regression (0.2.0 segfault): all TUs must agree on httplib layouts (CPPHTTPLIB_OPENSSL_SUPPORT set everywhere).
    if (pq::update::httplib_request_size_update_tu() != pq::update::httplib_request_size_api_tu()) {
        std::cerr << "FAIL: httplib::Request layout differs between translation units (ODR violation)\n";
        return 1;
    }
    pq::init_crypto();
    test_semver_parse_and_compare();
    test_github_release_json_and_assets();
    test_throttle_skip_and_opt_out();
    test_state_persistence_and_cli_flags();
    test_sha256sums_parse_and_verify();
    test_atomic_swap_and_rollback();
    test_notice_notes_log_and_pkgmgr();

    if (g_failures > 0) {
        std::cerr << g_failures << " test(s) FAILED.\n";
        return 1;
    }
    std::cout << "All update tests PASSED.\n";
    return 0;
}
