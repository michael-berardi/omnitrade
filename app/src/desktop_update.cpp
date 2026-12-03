#include "desktop_update.hpp"

#include <nlohmann/json.hpp>
#include <sodium.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <sstream>

#if defined(_WIN32)
#include <process.h>
#include <shellapi.h>
#include <windows.h>
#else
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace pq_app::update {

namespace {

int64_t now_unix_seconds() {
    return static_cast<int64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch())
            .count());
}

std::string to_lower_ascii(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

std::string trim_ascii(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) {
        --end;
    }
    return s.substr(start, end - start);
}

unsigned long current_pid() {
#if defined(_WIN32)
    return static_cast<unsigned long>(_getpid());
#else
    return static_cast<unsigned long>(getpid());
#endif
}

struct TempDirGuard {
    fs::path dir;
    explicit TempDirGuard(fs::path p) : dir(std::move(p)) {}
    ~TempDirGuard() { reset(); }
    void reset() {
        if (!dir.empty()) {
            std::error_code ec;
            fs::remove_all(dir, ec);
            dir.clear();
        }
    }
    fs::path release() {
        fs::path out = std::move(dir);
        dir.clear();
        return out;
    }
    TempDirGuard(const TempDirGuard&) = delete;
    TempDirGuard& operator=(const TempDirGuard&) = delete;
};

fs::path make_unique_temp_dir(const std::string& prefix, std::string* err) {
    std::error_code ec;
    fs::path base = fs::temp_directory_path(ec);
    if (ec) {
        if (err) *err = "cannot resolve temp directory: " + ec.message();
        return {};
    }
    uint64_t rnd = 0;
    randombytes_buf(&rnd, sizeof(rnd));
    std::ostringstream oss;
    oss << prefix << "-" << current_pid() << "-" << std::hex << rnd;
    fs::path dir = base / oss.str();
    fs::create_directories(dir, ec);
    if (ec) {
        if (err) *err = "cannot create temp directory: " + ec.message();
        return {};
    }
    return dir;
}

#if !defined(_WIN32)
bool run_exec_wait(const std::string& program,
                   const std::vector<std::string>& args,
                   std::string* err) {
    pid_t pid = ::fork();
    if (pid < 0) {
        if (err) *err = "fork failed";
        return false;
    }
    if (pid == 0) {
        std::vector<char*> argv;
        argv.reserve(args.size() + 2);
        argv.push_back(const_cast<char*>(program.c_str()));
        for (const auto& a : args) {
            argv.push_back(const_cast<char*>(a.c_str()));
        }
        argv.push_back(nullptr);
        if (program.find('/') != std::string::npos) {
            ::execv(program.c_str(), argv.data());
        } else {
            ::execvp(program.c_str(), argv.data());
        }
        ::_exit(127);
    }

    int status = 0;
    while (::waitpid(pid, &status, 0) < 0) {
        if (errno == EINTR) continue;
        if (err) *err = "waitpid failed";
        return false;
    }
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
        return true;
    }
    if (err) {
        *err = program + " exited with status " +
               std::to_string(WIFEXITED(status) ? WEXITSTATUS(status) : -1);
    }
    return false;
}

bool spawn_detached(const std::string& program,
                    const std::vector<std::string>& args,
                    std::string* err) {
    pid_t pid = ::fork();
    if (pid < 0) {
        if (err) *err = "fork failed";
        return false;
    }
    if (pid == 0) {
        ::setsid();
        pid_t grandchild = ::fork();
        if (grandchild == 0) {
            std::vector<char*> argv;
            argv.reserve(args.size() + 2);
            argv.push_back(const_cast<char*>(program.c_str()));
            for (const auto& a : args) {
                argv.push_back(const_cast<char*>(a.c_str()));
            }
            argv.push_back(nullptr);
            if (program.find('/') != std::string::npos) {
                ::execv(program.c_str(), argv.data());
            } else {
                ::execvp(program.c_str(), argv.data());
            }
            ::_exit(127);
        }
        ::_exit(0);
    }
    int status = 0;
    ::waitpid(pid, &status, 0);
    return true;
}
#endif

std::optional<fs::path> find_app_bundle_in_dir(const fs::path& dir) {
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return std::nullopt;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (entry.is_directory(ec) && entry.path().extension() == ".app") {
            return entry.path();
        }
    }
    return std::nullopt;
}

} // namespace

std::optional<pq::update::ReleaseAsset> select_desktop_asset(
    const std::vector<pq::update::ReleaseAsset>& assets,
    const std::string& version,
    const std::string& os,
    const std::string& arch) {
    if (to_lower_ascii(os) != "macos") {
        // Windows and Linux desktop installs direct the user to the GitHub release page.
        return std::nullopt;
    }

    const std::string norm_arch = to_lower_ascii(arch);
    std::string exact_name;
    if (!version.empty()) {
        std::string v = version;
        if (!v.empty() && (v[0] == 'v' || v[0] == 'V')) {
            v.erase(0, 1);
        }
        exact_name = to_lower_ascii("OmniTrade-" + v + "-macos-" + norm_arch + ".zip");
    }

    if (!exact_name.empty()) {
        for (const auto& a : assets) {
            if (to_lower_ascii(a.name) == exact_name) {
                return a;
            }
        }
    }

    // Fallback: match OmniTrade-*-macos-<arch>.zip
    const std::string suffix = "-macos-" + norm_arch + ".zip";
    for (const auto& a : assets) {
        std::string lower = to_lower_ascii(a.name);
        if (lower.rfind("omnitrade-", 0) == 0 &&
            lower.size() > suffix.size() &&
            lower.compare(lower.size() - suffix.size(), suffix.size(), suffix) == 0) {
            return a;
        }
    }
    return std::nullopt;
}

bool platform_supports_in_app_install(const std::string& os) {
    return to_lower_ascii(os) == "macos";
}

std::optional<fs::path> find_enclosing_app_bundle(const fs::path& exe_path) {
    if (exe_path.empty()) return std::nullopt;
    fs::path cur = exe_path;
    if (cur.has_parent_path()) {
        fs::path macos_dir = cur.parent_path();
        fs::path contents_dir = macos_dir.parent_path();
        fs::path bundle_dir = contents_dir.parent_path();
        if (macos_dir.filename() == "MacOS" &&
            contents_dir.filename() == "Contents" &&
            bundle_dir.extension() == ".app") {
            return bundle_dir;
        }
    }
    return std::nullopt;
}

fs::path bundle_previous_path(const fs::path& bundle_path) {
    if (bundle_path.empty()) return {};
    return bundle_path.parent_path() / (bundle_path.filename().string() + ".previous");
}

bool atomic_replace_bundle(const fs::path& target_bundle,
                           const fs::path& new_bundle,
                           std::string* err) {
    if (target_bundle.empty() || new_bundle.empty()) {
        if (err) *err = "invalid bundle path";
        return false;
    }
    std::error_code ec;
    if (!fs::is_directory(new_bundle, ec)) {
        if (err) *err = "staged app bundle does not exist";
        return false;
    }

    fs::path prev = bundle_previous_path(target_bundle);
    if (fs::exists(prev, ec)) {
        fs::remove_all(prev, ec);
        if (ec) {
            if (err) *err = "cannot remove old .previous bundle: " + ec.message();
            return false;
        }
    }

    bool had_target = fs::exists(target_bundle, ec);
    if (had_target) {
        fs::rename(target_bundle, prev, ec);
        if (ec) {
            if (err) *err = "cannot move current bundle aside: " + ec.message();
            return false;
        }
    }

    // Move staged bundle into place (fall back to copy+remove if across filesystems).
    fs::rename(new_bundle, target_bundle, ec);
    if (ec) {
        std::error_code copy_ec;
        fs::path sibling_tmp = target_bundle.parent_path() /
            (target_bundle.filename().string() + ".staging");
        fs::remove_all(sibling_tmp, copy_ec);
        copy_ec.clear();
        fs::copy(new_bundle, sibling_tmp,
                 fs::copy_options::recursive | fs::copy_options::copy_symlinks,
                 copy_ec);
        if (!copy_ec) {
            fs::rename(sibling_tmp, target_bundle, copy_ec);
        }
        if (copy_ec) {
            std::error_code rm_ec;
            fs::remove_all(sibling_tmp, rm_ec);
            if (had_target) {
                std::error_code restore_ec;
                fs::rename(prev, target_bundle, restore_ec);
            }
            if (err) *err = "cannot install new bundle: " + copy_ec.message();
            return false;
        }
    }
    return true;
}

bool rollback_bundle(const fs::path& target_bundle, std::string* err) {
    if (target_bundle.empty()) {
        if (err) *err = "invalid bundle path";
        return false;
    }
    std::error_code ec;
    fs::path prev = bundle_previous_path(target_bundle);
    if (!fs::is_directory(prev, ec)) {
        if (err) *err = "no previous bundle available for rollback";
        return false;
    }
    fs::path failed = target_bundle.parent_path() /
        (target_bundle.filename().string() + ".rollback-tmp");
    fs::remove_all(failed, ec);
    ec.clear();

    bool had_target = fs::exists(target_bundle, ec);
    if (had_target) {
        fs::rename(target_bundle, failed, ec);
        if (ec) {
            if (err) *err = "cannot move current bundle aside during rollback: " + ec.message();
            return false;
        }
    }
    fs::rename(prev, target_bundle, ec);
    if (ec) {
        if (had_target) {
            std::error_code restore_ec;
            fs::rename(failed, target_bundle, restore_ec);
        }
        if (err) *err = "cannot restore previous bundle: " + ec.message();
        return false;
    }
    std::error_code rm_ec;
    fs::remove_all(failed, rm_ec);
    return true;
}

bool cleanup_previous_bundle(const fs::path& target_bundle, int64_t now_epoch) {
    if (target_bundle.empty()) return false;
    std::error_code ec;
    fs::path prev = bundle_previous_path(target_bundle);
    if (!fs::exists(prev, ec)) return false;

    // Remove if older than 7 days OR if the new bundle has already launched (this function
    // is invoked at startup of the running bundle).
    bool remove_now = true;
    auto ftime = fs::last_write_time(prev, ec);
    if (!ec) {
        auto sctp = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
            ftime - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
        int64_t mtime_epoch = std::chrono::duration_cast<std::chrono::seconds>(
            sctp.time_since_epoch()).count();
        if (now_epoch - mtime_epoch >= pq::update::kRollbackMaxAgeSeconds) {
            remove_now = true;
        }
    }
    if (remove_now) {
        fs::remove_all(prev, ec);
        return !ec;
    }
    return false;
}

bool should_run_launch_check(const pq::update::EnvInfo& env,
                             const pq::update::UpdateState& state,
                             int64_t now_epoch) {
    if (env.ci || env.no_update_check_env || state.disabled) {
        return false;
    }
    if (state.last_check_epoch > 0 &&
        now_epoch >= state.last_check_epoch &&
        (now_epoch - state.last_check_epoch) < pq::update::kCheckIntervalSeconds) {
        return false;
    }
    return true;
}

bool should_show_banner(const pq::update::UpdateState& state,
                        const std::string& current_version,
                        bool reminded_this_session) {
    if (reminded_this_session) return false;
    if (!pq::update::is_newer_version(current_version, state.latest_version)) {
        return false;
    }
    if (!state.skipped_version.empty() && state.skipped_version == state.latest_version) {
        return false;
    }
    return true;
}

void apply_skip_version(pq::update::UpdateState& state, const std::string& version) {
    if (!version.empty()) {
        state.skipped_version = version;
    } else if (!state.latest_version.empty()) {
        state.skipped_version = state.latest_version;
    }
}

void apply_set_check_automatically(pq::update::UpdateState& state, bool enabled) {
    state.disabled = !enabled;
}

void apply_set_auto_install(pq::update::UpdateState& state, bool enabled) {
    state.auto_update = enabled;
}

bool apply_fake_update(pq::update::UpdateState& state,
                       const std::string& fake_version,
                       int64_t now_epoch) {
    auto parsed = pq::update::parse_stable_semver(fake_version);
    if (!parsed) return false;
    std::string norm = std::to_string(parsed->major) + "." +
                       std::to_string(parsed->minor) + "." +
                       std::to_string(parsed->patch);
    state.last_check_epoch = now_epoch;
    state.last_error.clear();
    state.latest_version = norm;
    state.release_notes =
        "- Faster walk-forward backtests and signal evaluation\n"
        "- Improved trade book capacity sizing and stability\n"
        "- Signed macOS desktop bundle updates with automatic rollback";
    state.release_url = "https://github.com/michael-berardi/omnitrade/releases/tag/v" + norm;
    state.asset_name = "OmniTrade-" + norm + "-macos-" + pq::update::current_platform_arch() + ".zip";
    state.asset_url.clear();
    state.sha256sums_url.clear();
    return true;
}

DesktopUpdateSnapshot build_snapshot(const pq::update::UpdateState& state,
                                     const std::string& current_version,
                                     const pq::update::EnvInfo& env,
                                     bool reminded_this_session,
                                     bool checking,
                                     bool installing,
                                     bool install_ready,
                                     bool can_in_app_install,
                                     bool fake_mode,
                                     const std::string& status_message) {
    DesktopUpdateSnapshot snap;
    snap.current_version = current_version;
    snap.latest_version = state.latest_version;
    snap.release_notes = state.release_notes;
    snap.release_url = state.release_url;
    snap.asset_name = state.asset_name;
    snap.skipped_version = state.skipped_version;
    snap.check_automatically = !state.disabled;
    snap.auto_install = state.auto_update;
    snap.env_disabled = env.no_update_check_env || env.ci;
    snap.update_available = pq::update::is_newer_version(current_version, state.latest_version);
    snap.show_banner = should_show_banner(state, current_version, reminded_this_session);
    snap.checking = checking;
    snap.installing = installing;
    snap.install_ready = install_ready;
    snap.can_in_app_install = can_in_app_install;
    snap.fake_mode = fake_mode;
    snap.last_check_epoch = state.last_check_epoch;
    snap.status_message = status_message;
    snap.last_error = state.last_error;
    return snap;
}

std::string snapshot_to_json(const DesktopUpdateSnapshot& snap) {
    return json{
        {"current_version", snap.current_version},
        {"latest_version", snap.latest_version},
        {"release_notes", snap.release_notes},
        {"release_url", snap.release_url},
        {"asset_name", snap.asset_name},
        {"skipped_version", snap.skipped_version},
        {"check_automatically", snap.check_automatically},
        {"auto_install", snap.auto_install},
        {"env_disabled", snap.env_disabled},
        {"update_available", snap.update_available},
        {"show_banner", snap.show_banner},
        {"checking", snap.checking},
        {"installing", snap.installing},
        {"install_ready", snap.install_ready},
        {"can_in_app_install", snap.can_in_app_install},
        {"fake_mode", snap.fake_mode},
        {"last_check_epoch", snap.last_check_epoch},
        {"status_message", snap.status_message},
        {"last_error", snap.last_error}
    }.dump();
}

DesktopUpdater::DesktopUpdater(std::string current_version,
                               fs::path exe_path,
                               fs::path config_dir)
    : current_version_(std::move(current_version)),
      exe_path_(std::move(exe_path)),
      app_bundle_path_(find_enclosing_app_bundle(exe_path_)),
      config_dir_(std::move(config_dir)) {
    env_ = pq::update::detect_env(false);
    state_ = pq::update::load_state(config_dir_);

    if (const char* fake = std::getenv("OMNITRADE_FAKE_UPDATE"); fake && *fake) {
        std::string trimmed = trim_ascii(fake);
        if (pq::update::parse_stable_semver(trimmed).has_value()) {
            fake_version_ = trimmed;
            apply_fake_update(state_, fake_version_, now_unix_seconds());
        }
    }
}

DesktopUpdater::~DesktopUpdater() {
    shutting_down_.store(true);
    for (auto& t : workers_) {
        if (t.joinable()) t.join();
    }
    if (!staged_temp_dir_.empty()) {
        std::error_code ec;
        fs::remove_all(staged_temp_dir_, ec);
        staged_temp_dir_.clear();
    }
}

void DesktopUpdater::set_callbacks(StateCallback on_state_changed,
                                   RelaunchCallback on_relaunch_requested) {
    std::lock_guard<std::mutex> lock(mu_);
    on_state_changed_ = std::move(on_state_changed);
    on_relaunch_requested_ = std::move(on_relaunch_requested);
}

void DesktopUpdater::start_on_launch() {
    // Clean up any .previous bundle left by a prior update now that the new version ran.
    if (app_bundle_path_) {
        if (cleanup_previous_bundle(*app_bundle_path_, now_unix_seconds())) {
            pq::update::append_bounded_log(config_dir_, "Removed previous app bundle after launch.");
        }
    }

    if (!fake_version_.empty()) {
        std::lock_guard<std::mutex> lock(mu_);
        notify_state_locked();
        return;
    }

    bool do_check = false;
    {
        std::lock_guard<std::mutex> lock(mu_);
        do_check = should_run_launch_check(env_, state_, now_unix_seconds());
    }
    if (do_check) {
        run_check_async(/*force=*/false);
    }
}

DesktopUpdateSnapshot DesktopUpdater::snapshot_locked() const {
    bool can_install = platform_supports_in_app_install() && app_bundle_path_.has_value();
    return build_snapshot(state_,
                          current_version_,
                          env_,
                          reminded_this_session_,
                          checking_,
                          installing_,
                          install_ready_,
                          can_install,
                          !fake_version_.empty(),
                          status_message_);
}

DesktopUpdateSnapshot DesktopUpdater::current_snapshot() const {
    std::lock_guard<std::mutex> lock(mu_);
    return snapshot_locked();
}

void DesktopUpdater::notify_state_locked() {
    if (!on_state_changed_ || shutting_down_.load()) return;
    DesktopUpdateSnapshot snap = snapshot_locked();
    auto cb = on_state_changed_;
    cb(snap);
}

void DesktopUpdater::run_check_async(bool force) {
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (checking_) return;
        checking_ = true;
        status_message_.clear();
        notify_state_locked();
    }

    workers_.emplace_back([this, force]() {
        int64_t now = now_unix_seconds();

        if (!fake_version_.empty()) {
            std::lock_guard<std::mutex> lock(mu_);
            apply_fake_update(state_, fake_version_, now);
            reminded_this_session_ = false;
            checking_ = false;
            status_message_ = "OmniTrade " + state_.latest_version + " available";
            notify_state_locked();
            return;
        }

        if (!pq::update::tls_enabled()) {
            std::lock_guard<std::mutex> lock(mu_);
            state_.last_check_epoch = now;
            state_.last_error = pq::update::no_tls_message();
            pq::update::save_state(config_dir_, state_);
            checking_ = false;
            status_message_ = "Check failed";
            notify_state_locked();
            return;
        }

        pq::update::FetchResult res = pq::update::http_get_text(
            pq::update::kReleaseApiUrl, pq::update::kHttpTimeoutSeconds);
        if (shutting_down_.load()) return;

        if (!res.ok) {
            std::lock_guard<std::mutex> lock(mu_);
            state_.last_check_epoch = now;
            state_.last_error = res.error;
            pq::update::save_state(config_dir_, state_);
            pq::update::append_bounded_log(config_dir_, "Desktop check failed: " + res.error);
            checking_ = false;
            status_message_ = "Check failed";
            notify_state_locked();
            return;
        }

        std::string parse_err;
        auto rel = pq::update::parse_github_release_json(res.body, &parse_err);
        if (!rel) {
            std::lock_guard<std::mutex> lock(mu_);
            state_.last_check_epoch = now;
            state_.last_error = parse_err.empty() ? "invalid release JSON" : parse_err;
            pq::update::save_state(config_dir_, state_);
            checking_ = false;
            status_message_ = "Check failed";
            notify_state_locked();
            return;
        }

        bool trigger_auto_install = false;
        {
            std::lock_guard<std::mutex> lock(mu_);
            state_.last_check_epoch = now;
            state_.last_error.clear();
            if (!rel->draft && !rel->prerelease && !rel->version.empty()) {
                state_.latest_version = rel->version;
                state_.release_notes = pq::update::truncate_release_notes(rel->notes, 16);
                state_.release_url = rel->html_url;
                auto asset = select_desktop_asset(rel->assets, rel->version);
                if (asset) {
                    state_.asset_name = asset->name;
                    state_.asset_url = asset->download_url;
                } else {
                    state_.asset_name.clear();
                    state_.asset_url.clear();
                }
                auto sums = pq::update::find_sha256sums_asset(rel->assets);
                state_.sha256sums_url = sums ? sums->download_url : "";
            }
            pq::update::save_state(config_dir_, state_);
            checking_ = false;

            bool newer = pq::update::is_newer_version(current_version_, state_.latest_version);
            if (force && newer) {
                reminded_this_session_ = false;
                if (state_.skipped_version == state_.latest_version) {
                    state_.skipped_version.clear();
                    pq::update::save_state(config_dir_, state_);
                }
            }
            status_message_ = newer ? ("OmniTrade " + state_.latest_version + " available")
                                    : "Up to date";

            if (newer &&
                state_.auto_update &&
                !install_ready_ &&
                !installing_ &&
                platform_supports_in_app_install() &&
                app_bundle_path_.has_value() &&
                !state_.asset_url.empty() &&
                !state_.sha256sums_url.empty()) {
                trigger_auto_install = true;
            }
            notify_state_locked();
        }

        if (trigger_auto_install && !shutting_down_.load()) {
            run_install_async(/*relaunch_now=*/false);
        }
    });
}

bool DesktopUpdater::open_release_page(const std::string& url, std::string* err) {
    std::string target = url.empty()
        ? "https://github.com/michael-berardi/omnitrade/releases/latest"
        : url;
#if defined(__APPLE__)
    return spawn_detached("/usr/bin/open", {target}, err);
#elif defined(_WIN32)
    HINSTANCE res = ShellExecuteA(nullptr, "open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<intptr_t>(res) <= 32) {
        if (err) *err = "failed to open release page";
        return false;
    }
    return true;
#else
    return spawn_detached("xdg-open", {target}, err);
#endif
}

bool DesktopUpdater::download_and_stage_macos(const pq::update::UpdateState& st,
                                              fs::path& staged_temp_dir,
                                              fs::path& staged_bundle,
                                              std::string* err) {
#if !defined(__APPLE__)
    (void)st;
    (void)staged_temp_dir;
    (void)staged_bundle;
    if (err) *err = "in-app bundle install is only supported on macOS";
    return false;
#else
    if (!app_bundle_path_) {
        if (err) *err = "not running from a macOS .app bundle";
        return false;
    }
    if (st.asset_url.empty() || st.asset_name.empty()) {
        if (err) *err = "release is missing macOS app bundle archive";
        return false;
    }
    if (st.sha256sums_url.empty()) {
        if (err) *err = "release is missing SHA256SUMS verification asset";
        return false;
    }

    TempDirGuard tmp(make_unique_temp_dir("omnitrade-app-update", err));
    if (tmp.dir.empty()) return false;

    pq::update::FetchResult sums = pq::update::http_get_text(st.sha256sums_url, 15);
    if (!sums.ok) {
        if (err) *err = "failed to download SHA256SUMS: " + sums.error;
        return false;
    }

    fs::path zip_path = tmp.dir / st.asset_name;
    std::string dl_err;
    if (!pq::update::http_download_to_file(st.asset_url, zip_path, 120, &dl_err)) {
        if (err) *err = "failed to download " + st.asset_name + ": " + dl_err;
        return false;
    }

    std::string verify_err;
    if (!pq::update::verify_file_sha256(zip_path, sums.body, st.asset_name, &verify_err)) {
        if (err) *err = verify_err;
        return false;
    }

    fs::path extract_dir = tmp.dir / "extracted";
    std::error_code ec;
    fs::create_directories(extract_dir, ec);
    if (ec) {
        if (err) *err = "failed to create extraction dir: " + ec.message();
        return false;
    }

    std::string unzip_err;
    if (!run_exec_wait("/usr/bin/ditto", {"-xk", zip_path.string(), extract_dir.string()}, &unzip_err)) {
        if (err) *err = "failed to extract update archive: " + unzip_err;
        return false;
    }

    auto extracted_app = find_app_bundle_in_dir(extract_dir);
    if (!extracted_app) {
        if (err) *err = "archive does not contain an OmniTrade .app bundle";
        return false;
    }

    // The new bundle must be signed by the same Developer ID team as the running app (not merely "validly signed"),
    // and must pass Gatekeeper (notarized). OMNITRADE_UPDATE_TEAM_ID is set at build time for official releases.
#ifdef OMNITRADE_UPDATE_TEAM_ID
    const std::string requirement = std::string("=anchor apple generic and certificate leaf[subject.OU] = \"") +
                                    OMNITRADE_UPDATE_TEAM_ID + "\"";
#else
    const std::string requirement;
#endif
    std::string sign_err;
    std::vector<std::string> cs_args = {"--verify", "--deep", "--strict"};
    if (!requirement.empty()) {
        cs_args.push_back("-R");
        cs_args.push_back(requirement);
    }
    cs_args.push_back(extracted_app->string());
    if (!run_exec_wait("/usr/bin/codesign", cs_args, &sign_err)) {
        if (err) *err = "code signature verification failed (wrong signer or tampered bundle): " + sign_err;
        return false;
    }
    std::string gk_err;
    if (!run_exec_wait("/usr/sbin/spctl", {"--assess", "--type", "execute", extracted_app->string()}, &gk_err)) {
        if (err) *err = "Gatekeeper rejected the update (not notarized): " + gk_err;
        return false;
    }

    staged_temp_dir = tmp.release();
    staged_bundle = *extracted_app;
    return true;
#endif
}

bool DesktopUpdater::launch_macos_bundle(const fs::path& bundle_path, std::string* err) {
#if defined(__APPLE__)
    return spawn_detached("/usr/bin/open", {"-n", bundle_path.string()}, err);
#else
    (void)bundle_path;
    if (err) *err = "relaunch is only supported on macOS";
    return false;
#endif
}

void DesktopUpdater::run_install_async(bool relaunch_now) {
    pq::update::UpdateState st_copy;
    bool fake_mode = false;
    bool can_macos_install = false;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (installing_) return;
        installing_ = true;
        state_.last_error.clear();
        status_message_ = "Installing update…";
        st_copy = state_;
        fake_mode = !fake_version_.empty();
        can_macos_install = platform_supports_in_app_install() && app_bundle_path_.has_value();
        notify_state_locked();
    }

    workers_.emplace_back([this, relaunch_now, st_copy, fake_mode, can_macos_install]() {
        if (fake_mode) {
            std::lock_guard<std::mutex> lock(mu_);
            installing_ = false;
            status_message_ = "Test mode (OMNITRADE_FAKE_UPDATE): install skipped";
            notify_state_locked();
            return;
        }

        if (!can_macos_install) {
            std::string open_err;
            bool ok = open_release_page(st_copy.release_url, &open_err);
            std::lock_guard<std::mutex> lock(mu_);
            installing_ = false;
            if (!ok) {
                state_.last_error = open_err;
                status_message_ = "Could not open release page";
            } else {
                status_message_ = "Opened release page";
            }
            notify_state_locked();
            return;
        }

        fs::path tmp_dir;
        fs::path staged_bundle;
        std::string stage_err;
        if (!download_and_stage_macos(st_copy, tmp_dir, staged_bundle, &stage_err)) {
            pq::update::append_bounded_log(config_dir_, "Desktop update failed: " + stage_err);
            std::lock_guard<std::mutex> lock(mu_);
            installing_ = false;
            state_.last_error = stage_err;
            pq::update::save_state(config_dir_, state_);
            status_message_ = "Update failed";
            notify_state_locked();
            return;
        }

        if (!relaunch_now) {
            // Auto-update path: keep staged bundle until the user quits (never interrupt work).
            std::lock_guard<std::mutex> lock(mu_);
            if (!staged_temp_dir_.empty()) {
                std::error_code ec;
                fs::remove_all(staged_temp_dir_, ec);
            }
            staged_temp_dir_ = tmp_dir;
            staged_bundle_path_ = staged_bundle;
            installing_ = false;
            install_ready_ = true;
            status_message_ = "Update ready — will apply on quit";
            pq::update::append_bounded_log(config_dir_,
                "Staged OmniTrade " + st_copy.latest_version + " for install on quit.");
            notify_state_locked();
            return;
        }

        // Explicit Install click: swap atomically now, clean temp dir, and relaunch.
        TempDirGuard cleanup_tmp(tmp_dir);
        std::string swap_err;
        if (!atomic_replace_bundle(*app_bundle_path_, staged_bundle, &swap_err)) {
            pq::update::append_bounded_log(config_dir_, "Bundle swap failed: " + swap_err);
            std::lock_guard<std::mutex> lock(mu_);
            installing_ = false;
            state_.last_error = swap_err;
            pq::update::save_state(config_dir_, state_);
            status_message_ = "Update failed";
            notify_state_locked();
            return;
        }

        pq::update::append_bounded_log(config_dir_,
            "Installed OmniTrade " + st_copy.latest_version + "; relaunching.");

        std::string launch_err;
        launch_macos_bundle(*app_bundle_path_, &launch_err);

        RelaunchCallback relaunch_cb;
        {
            std::lock_guard<std::mutex> lock(mu_);
            installing_ = false;
            install_ready_ = true;
            status_message_ = "Relaunching…";
            relaunch_cb = on_relaunch_requested_;
            notify_state_locked();
        }
        if (relaunch_cb) {
            relaunch_cb();
        }
    });
}

void DesktopUpdater::apply_staged_on_quit() {
    fs::path tmp_dir;
    fs::path staged_bundle;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (!install_ready_ || staged_bundle_path_.empty() || !app_bundle_path_) {
            return;
        }
        tmp_dir = std::move(staged_temp_dir_);
        staged_bundle = std::move(staged_bundle_path_);
    }

    TempDirGuard cleanup_tmp(tmp_dir);
    std::string swap_err;
    if (atomic_replace_bundle(*app_bundle_path_, staged_bundle, &swap_err)) {
        pq::update::append_bounded_log(config_dir_, "Applied staged update on quit.");
    } else {
        pq::update::append_bounded_log(config_dir_, "Failed to apply staged update on quit: " + swap_err);
    }
}

std::string DesktopUpdater::handle_action(const std::string& action, const std::string& arg_json) {
    json arg = json::object();
    if (!arg_json.empty()) {
        try {
            auto parsed = json::parse(arg_json);
            if (parsed.is_object()) arg = std::move(parsed);
        } catch (...) {
        }
    }

    if (action == "status") {
        return snapshot_to_json(current_snapshot());
    }

    if (action == "check") {
        run_check_async(/*force=*/true);
        return snapshot_to_json(current_snapshot());
    }

    if (action == "remindLater") {
        std::lock_guard<std::mutex> lock(mu_);
        reminded_this_session_ = true;
        auto snap = snapshot_locked();
        notify_state_locked();
        return snapshot_to_json(snap);
    }

    if (action == "skip") {
        std::lock_guard<std::mutex> lock(mu_);
        std::string version = arg.value("version", state_.latest_version);
        apply_skip_version(state_, version);
        if (fake_version_.empty()) {
            pq::update::save_state(config_dir_, state_);
        }
        auto snap = snapshot_locked();
        notify_state_locked();
        return snapshot_to_json(snap);
    }

    if (action == "setCheckAuto") {
        std::lock_guard<std::mutex> lock(mu_);
        bool enabled = arg.value("enabled", true);
        apply_set_check_automatically(state_, enabled);
        if (fake_version_.empty()) {
            pq::update::save_state(config_dir_, state_);
        }
        auto snap = snapshot_locked();
        notify_state_locked();
        return snapshot_to_json(snap);
    }

    if (action == "setAutoInstall") {
        std::lock_guard<std::mutex> lock(mu_);
        bool enabled = arg.value("enabled", false);
        apply_set_auto_install(state_, enabled);
        if (fake_version_.empty()) {
            pq::update::save_state(config_dir_, state_);
        }
        auto snap = snapshot_locked();
        notify_state_locked();
        return snapshot_to_json(snap);
    }

    if (action == "install") {
        bool want_auto = arg.value("autoInstall", false);
        if (want_auto) {
            std::lock_guard<std::mutex> lock(mu_);
            apply_set_auto_install(state_, true);
            if (fake_version_.empty()) {
                pq::update::save_state(config_dir_, state_);
            }
        }
        run_install_async(/*relaunch_now=*/true);
        return snapshot_to_json(current_snapshot());
    }

    return json{{"error", "unknown update action: " + action}}.dump();
}

} // namespace pq_app::update
