#pragma once

#include "update.hpp"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace pq_app::update {

// Pure desktop update helpers (headless-testable without GUI or network).

// Select the desktop release asset for the given platform.
// macOS uses signed+notarized bundle zip: OmniTrade-<version>-macos-<arch>.zip.
// Windows/Linux return std::nullopt (installer opens the GitHub release page).
std::optional<pq::update::ReleaseAsset> select_desktop_asset(
    const std::vector<pq::update::ReleaseAsset>& assets,
    const std::string& version,
    const std::string& os = pq::update::current_platform_os(),
    const std::string& arch = pq::update::current_platform_arch());

// Whether in-app bundle replacement is supported on this platform.
bool platform_supports_in_app_install(const std::string& os = pq::update::current_platform_os());

// Given an executable path, locate the enclosing `.app` bundle on macOS
// (e.g. `/Applications/OmniTrade.app/Contents/MacOS/OmniTrade` -> `/Applications/OmniTrade.app`).
std::optional<std::filesystem::path> find_enclosing_app_bundle(
    const std::filesystem::path& exe_path);

// Rollback path for a macOS `.app` bundle (`<bundle>.previous`).
std::filesystem::path bundle_previous_path(const std::filesystem::path& bundle_path);

// Atomically replace `target_bundle` with `new_bundle`, preserving one `.previous` copy.
bool atomic_replace_bundle(const std::filesystem::path& target_bundle,
                           const std::filesystem::path& new_bundle,
                           std::string* err = nullptr);

// Restore `<target_bundle>.previous` over `target_bundle`.
bool rollback_bundle(const std::filesystem::path& target_bundle,
                     std::string* err = nullptr);

// Remove `<target_bundle>.previous` after the new version has run once or after 7 days.
// Returns true if a `.previous` bundle was removed.
bool cleanup_previous_bundle(const std::filesystem::path& target_bundle,
                             int64_t now_epoch);

// GUI launch check policy: never requires a TTY; honors CI, OMNITRADE_NO_UPDATE_CHECK,
// persisted `disabled` toggle, and the 24h check interval.
bool should_run_launch_check(const pq::update::EnvInfo& env,
                             const pq::update::UpdateState& state,
                             int64_t now_epoch);

// Banner visibility policy: strictly newer stable version, not skipped, not dismissed this session.
bool should_show_banner(const pq::update::UpdateState& state,
                        const std::string& current_version,
                        bool reminded_this_session);

// Pure state transition helpers.
void apply_skip_version(pq::update::UpdateState& state, const std::string& version);
void apply_set_check_automatically(pq::update::UpdateState& state, bool enabled);
void apply_set_auto_install(pq::update::UpdateState& state, bool enabled);

// Testing aid: populate a synthetic release state when OMNITRADE_FAKE_UPDATE=<x.y.z> is set.
bool apply_fake_update(pq::update::UpdateState& state,
                       const std::string& fake_version,
                       int64_t now_epoch);

struct DesktopUpdateSnapshot {
    std::string current_version;
    std::string latest_version;
    std::string release_notes;
    std::string release_url;
    std::string asset_name;
    std::string skipped_version;
    bool check_automatically = true;
    bool auto_install = false;
    bool env_disabled = false;
    bool update_available = false;
    bool show_banner = false;
    bool checking = false;
    bool installing = false;
    bool install_ready = false;
    bool can_in_app_install = false;
    bool fake_mode = false;
    int64_t last_check_epoch = 0;
    std::string status_message;
    std::string last_error;
};

// Build a snapshot from persisted state + runtime flags.
DesktopUpdateSnapshot build_snapshot(const pq::update::UpdateState& state,
                                     const std::string& current_version,
                                     const pq::update::EnvInfo& env,
                                     bool reminded_this_session,
                                     bool checking,
                                     bool installing,
                                     bool install_ready,
                                     bool can_in_app_install,
                                     bool fake_mode,
                                     const std::string& status_message);

// Serialize snapshot to JSON string for the webview JS bridge.
std::string snapshot_to_json(const DesktopUpdateSnapshot& snap);

// Desktop update controller owned by main().
class DesktopUpdater {
public:
    using StateCallback = std::function<void(const DesktopUpdateSnapshot&)>;
    using RelaunchCallback = std::function<void()>;

    DesktopUpdater(std::string current_version,
                   std::filesystem::path exe_path,
                   std::filesystem::path config_dir = pq::update::default_config_dir());
    ~DesktopUpdater();

    DesktopUpdater(const DesktopUpdater&) = delete;
    DesktopUpdater& operator=(const DesktopUpdater&) = delete;

    void set_callbacks(StateCallback on_state_changed, RelaunchCallback on_relaunch_requested);

    // Kick off non-blocking launch check (and clean up stale .previous bundle).
    void start_on_launch();

    // Handle webview JS bridge calls: window.pqUpdate(action, argJson) -> JSON string.
    std::string handle_action(const std::string& action, const std::string& arg_json);

    // Called when the app is quitting: applies any staged auto-update bundle if ready.
    void apply_staged_on_quit();

    DesktopUpdateSnapshot current_snapshot() const;

private:
    void run_check_async(bool force);
    void run_install_async(bool relaunch_now);
    void notify_state_locked();
    DesktopUpdateSnapshot snapshot_locked() const;
    bool open_release_page(const std::string& url, std::string* err);
    bool download_and_stage_macos(const pq::update::UpdateState& st,
                                  std::filesystem::path& staged_temp_dir,
                                  std::filesystem::path& staged_bundle,
                                  std::string* err);
    bool launch_macos_bundle(const std::filesystem::path& bundle_path, std::string* err);

    std::string current_version_;
    std::filesystem::path exe_path_;
    std::optional<std::filesystem::path> app_bundle_path_;
    std::filesystem::path config_dir_;
    std::string fake_version_;

    mutable std::mutex mu_;
    pq::update::UpdateState state_;
    pq::update::EnvInfo env_;
    bool reminded_this_session_ = false;
    bool checking_ = false;
    bool installing_ = false;
    bool install_ready_ = false;
    std::string status_message_;
    std::filesystem::path staged_temp_dir_;
    std::filesystem::path staged_bundle_path_;

    StateCallback on_state_changed_;
    RelaunchCallback on_relaunch_requested_;

    std::atomic<bool> shutting_down_{false};
    std::vector<std::thread> workers_;
};

} // namespace pq_app::update
