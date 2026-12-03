#include "desktop_update.hpp"

#include <nlohmann/json.hpp>
#include <sodium.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

int g_failures = 0;

void expect(bool cond, const std::string& msg) {
    if (!cond) {
        std::cerr << "FAIL: " << msg << "\n";
        ++g_failures;
    }
}

fs::path make_temp_dir(const std::string& tag) {
    uint64_t r = 0;
    randombytes_buf(&r, sizeof(r));
    std::ostringstream oss;
    oss << "omnitrade-app-test-" << tag << "-" << std::hex << r;
    fs::path dir = fs::temp_directory_path() / oss.str();
    fs::create_directories(dir);
    return dir;
}

void write_file(const fs::path& p, const std::string& content) {
    fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary);
    f << content;
}

std::string read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

void test_asset_selection() {
    std::vector<pq::update::ReleaseAsset> assets = {
        {"omnitrade-0.3.0-darwin-arm64", "https://example.invalid/cli"},
        {"OmniTrade-0.3.0-macos-arm64.zip", "https://example.invalid/app-arm64.zip"},
        {"OmniTrade-0.3.0-macos-x86_64.zip", "https://example.invalid/app-x64.zip"},
        {"SHA256SUMS", "https://example.invalid/SHA256SUMS"},
    };

    auto mac_arm = pq_app::update::select_desktop_asset(assets, "0.3.0", "macos", "arm64");
    expect(mac_arm.has_value() && mac_arm->name == "OmniTrade-0.3.0-macos-arm64.zip",
           "selects exact macOS arm64 desktop zip");

    auto mac_x64 = pq_app::update::select_desktop_asset(assets, "v0.3.0", "macos", "x86_64");
    expect(mac_x64.has_value() && mac_x64->name == "OmniTrade-0.3.0-macos-x86_64.zip",
           "selects exact macOS x86_64 desktop zip with leading v");

    auto fallback = pq_app::update::select_desktop_asset(assets, "", "macos", "arm64");
    expect(fallback.has_value() && fallback->name == "OmniTrade-0.3.0-macos-arm64.zip",
           "fallback matches OmniTrade-*-macos-arm64.zip");

    auto lin = pq_app::update::select_desktop_asset(assets, "0.3.0", "linux", "x86_64");
    expect(!lin.has_value(), "linux desktop returns nullopt (opens release page)");

    auto win = pq_app::update::select_desktop_asset(assets, "0.3.0", "windows", "x86_64");
    expect(!win.has_value(), "windows desktop returns nullopt (opens release page)");

    expect(pq_app::update::platform_supports_in_app_install("macos"), "macOS supports in-app install");
    expect(!pq_app::update::platform_supports_in_app_install("linux"), "Linux opens release page");
    expect(!pq_app::update::platform_supports_in_app_install("windows"), "Windows opens release page");
}

void test_bundle_path_detection() {
    auto found = pq_app::update::find_enclosing_app_bundle(
        "/Applications/OmniTrade.app/Contents/MacOS/OmniTrade");
    expect(found.has_value() && *found == fs::path("/Applications/OmniTrade.app"),
           "detects enclosing .app bundle");

    auto not_bundle = pq_app::update::find_enclosing_app_bundle("/usr/local/bin/OmniTrade");
    expect(!not_bundle.has_value(), "non-bundle executable returns nullopt");

    auto prev = pq_app::update::bundle_previous_path("/Applications/OmniTrade.app");
    expect(prev == fs::path("/Applications/OmniTrade.app.previous"),
           "previous bundle path appends .previous");
}

void test_launch_check_and_banner_policy() {
    pq::update::EnvInfo env;
    env.stdout_is_tty = false;
    env.stderr_is_tty = false;
    env.ci = false;
    env.no_update_check_env = false;

    pq::update::UpdateState st;
    const int64_t t0 = 1700000000;

    expect(pq_app::update::should_run_launch_check(env, st, t0),
           "GUI launch check runs even without TTY");

    st.last_check_epoch = t0 - 100;
    expect(!pq_app::update::should_run_launch_check(env, st, t0),
           "respects 24h check interval");

    st.last_check_epoch = t0 - pq::update::kCheckIntervalSeconds - 1;
    expect(pq_app::update::should_run_launch_check(env, st, t0),
           "checks again after 24h");

    pq_app::update::apply_set_check_automatically(st, false);
    expect(st.disabled, "apply_set_check_automatically(false) sets disabled");
    expect(!pq_app::update::should_run_launch_check(env, st, t0),
           "disabled toggle suppresses launch check");

    pq_app::update::apply_set_check_automatically(st, true);
    env.no_update_check_env = true;
    expect(!pq_app::update::should_run_launch_check(env, st, t0),
           "OMNITRADE_NO_UPDATE_CHECK suppresses launch check");

    env.no_update_check_env = false;
    env.ci = true;
    expect(!pq_app::update::should_run_launch_check(env, st, t0),
           "CI env suppresses launch check");

    // Banner visibility transitions
    st.latest_version = "0.2.0";
    expect(!pq_app::update::should_show_banner(st, "0.2.0", false),
           "no banner when equal version");

    st.latest_version = "0.3.0-rc1";
    expect(!pq_app::update::should_show_banner(st, "0.2.0", false),
           "no banner for prerelease");

    st.latest_version = "0.3.0";
    expect(pq_app::update::should_show_banner(st, "0.2.0", false),
           "shows banner when newer stable release exists");

    expect(!pq_app::update::should_show_banner(st, "0.2.0", true),
           "hides banner after Remind Me Later in current session");

    pq_app::update::apply_skip_version(st, "0.3.0");
    expect(!pq_app::update::should_show_banner(st, "0.2.0", false),
           "hides banner for skipped version");

    st.latest_version = "0.4.0";
    expect(pq_app::update::should_show_banner(st, "0.2.0", false),
           "shows banner again for a newer version than skipped");

    pq_app::update::apply_set_auto_install(st, true);
    expect(st.auto_update, "apply_set_auto_install(true) enables auto_update");
}

void test_fake_update_and_snapshot() {
    pq::update::UpdateState st;
    expect(!pq_app::update::apply_fake_update(st, "not-a-version", 1000),
           "fake update rejects invalid semver");
    expect(!pq_app::update::apply_fake_update(st, "1.0.0-beta.1", 1000),
           "fake update rejects prerelease");
    expect(pq_app::update::apply_fake_update(st, "9.9.9", 1000),
           "fake update accepts valid stable semver");
    expect(st.latest_version == "9.9.9", "fake update sets latest_version");

    pq::update::EnvInfo env;
    auto snap = pq_app::update::build_snapshot(
        st, "0.2.0", env, false, false, false, false, true, true, "");
    expect(snap.update_available && snap.show_banner, "snapshot marks update available and banner visible");

    auto parsed = json::parse(pq_app::update::snapshot_to_json(snap));
    expect(parsed["latest_version"] == "9.9.9", "snapshot JSON encodes latest_version");
    expect(parsed["current_version"] == "0.2.0", "snapshot JSON encodes current_version");
    expect(parsed["show_banner"] == true, "snapshot JSON encodes show_banner");
}

void test_atomic_bundle_replace_rollback_and_cleanup() {
    fs::path tmp = make_temp_dir("bundle");
    fs::path current_app = tmp / "OmniTrade.app";
    fs::path staged_app = tmp / "staged" / "OmniTrade.app";
    write_file(current_app / "Contents" / "version.txt", "0.2.0");
    write_file(staged_app / "Contents" / "version.txt", "0.3.0");

    std::string err;
    expect(pq_app::update::atomic_replace_bundle(current_app, staged_app, &err),
           "atomic_replace_bundle succeeds: " + err);
    expect(read_file(current_app / "Contents" / "version.txt") == "0.3.0",
           "new bundle is active at target path");
    fs::path prev = pq_app::update::bundle_previous_path(current_app);
    expect(read_file(prev / "Contents" / "version.txt") == "0.2.0",
           "old bundle preserved at .previous");

    // Rollback restores 0.2.0
    expect(pq_app::update::rollback_bundle(current_app, &err),
           "rollback_bundle succeeds: " + err);
    expect(read_file(current_app / "Contents" / "version.txt") == "0.2.0",
           "rollback restored previous bundle");
    expect(!fs::exists(prev), "rollback removed .previous after restoring");

    // Replace again and verify cleanup removes .previous
    fs::path staged2 = tmp / "staged2" / "OmniTrade.app";
    write_file(staged2 / "Contents" / "version.txt", "0.3.1");
    expect(pq_app::update::atomic_replace_bundle(current_app, staged2, &err),
           "second atomic_replace_bundle succeeds");
    expect(fs::exists(prev), ".previous exists after second swap");
    expect(pq_app::update::cleanup_previous_bundle(current_app, 1700000000),
           "cleanup_previous_bundle removes .previous");
    expect(!fs::exists(prev), ".previous is gone after cleanup");

    std::error_code ec;
    fs::remove_all(tmp, ec);
}

void test_updater_actions_persist_state() {
    fs::path cfg_dir = make_temp_dir("cfg");
    pq::update::UpdateState init;
    init.latest_version = "0.3.0";
    init.release_notes = "- Note 1";
    pq::update::save_state(cfg_dir, init);

    {
        pq_app::update::DesktopUpdater updater("0.2.0", "/Applications/OmniTrade.app/Contents/MacOS/OmniTrade", cfg_dir);

        auto s1 = json::parse(updater.handle_action("status", "{}"));
        expect(s1["check_automatically"] == true, "default check_automatically is true");
        expect(s1["auto_install"] == false, "default auto_install is false");
        expect(s1["show_banner"] == true, "banner shown for newer cached version");

        auto s2 = json::parse(updater.handle_action("setCheckAuto", R"({"enabled":false})"));
        expect(s2["check_automatically"] == false, "setCheckAuto updates snapshot");

        auto s3 = json::parse(updater.handle_action("setAutoInstall", R"({"enabled":true})"));
        expect(s3["auto_install"] == true, "setAutoInstall updates snapshot");

        auto s4 = json::parse(updater.handle_action("remindLater", "{}"));
        expect(s4["show_banner"] == false, "remindLater hides banner");

        auto s5 = json::parse(updater.handle_action("skip", R"({"version":"0.3.0"})"));
        expect(s5["skipped_version"] == "0.3.0", "skip persists skipped version");
    }

    auto reloaded = pq::update::load_state(cfg_dir);
    expect(reloaded.disabled == true, "disabled persisted to update.json");
    expect(reloaded.auto_update == true, "auto_update persisted to update.json");
    expect(reloaded.skipped_version == "0.3.0", "skipped_version persisted to update.json");

    std::error_code ec;
    fs::remove_all(cfg_dir, ec);
}

} // namespace

int main() {
    if (sodium_init() < 0) {
        std::cerr << "sodium_init failed\n";
        return 1;
    }

    test_asset_selection();
    test_bundle_path_detection();
    test_launch_check_and_banner_policy();
    test_fake_update_and_snapshot();
    test_atomic_bundle_replace_rollback_and_cleanup();
    test_updater_actions_persist_state();

    if (g_failures == 0) {
        std::cout << "All desktop update tests passed.\n";
        return 0;
    }
    std::cerr << g_failures << " desktop update test(s) failed.\n";
    return 1;
}
