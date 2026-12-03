#pragma once

#include <cstdint>
#include <filesystem>
#include <iosfwd>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace pq::update {

constexpr const char* kReleaseApiUrl =
    "https://api.github.com/repos/michael-berardi/omnitrade/releases/latest";
constexpr const char* kUserAgent = "omnitrade-update-check";
constexpr int64_t kCheckIntervalSeconds = 24 * 60 * 60;
constexpr int64_t kRollbackMaxAgeSeconds = 7 * 24 * 60 * 60;
constexpr size_t kMaxLogBytes = 256 * 1024;
constexpr int kHttpTimeoutSeconds = 3; // <= 4 s per update contract

struct SemVer {
    int major = 0;
    int minor = 0;
    int patch = 0;

    bool operator==(const SemVer& o) const {
        return major == o.major && minor == o.minor && patch == o.patch;
    }
    bool operator!=(const SemVer& o) const { return !(*this == o); }
    bool operator<(const SemVer& o) const {
        if (major != o.major) return major < o.major;
        if (minor != o.minor) return minor < o.minor;
        return patch < o.patch;
    }
    bool operator>(const SemVer& o) const { return o < *this; }
};

// Parse strict stable semver "x.y.z" or "vx.y.z". Rejects prereleases, build metadata, and garbage.
std::optional<SemVer> parse_stable_semver(const std::string& raw);

// Returns true iff candidate is a valid stable semver strictly newer than current.
bool is_newer_version(const std::string& current, const std::string& candidate);

struct ReleaseAsset {
    std::string name;
    std::string download_url;
};

struct ReleaseInfo {
    std::string version;  // normalized "x.y.z" (empty if tag is not stable semver)
    std::string tag_name;
    std::string notes;
    std::string html_url;
    bool draft = false;
    bool prerelease = false;
    std::vector<ReleaseAsset> assets;
};

struct UpdateState {
    int64_t last_check_epoch = 0;
    int64_t last_notified_epoch = 0;
    std::string last_notified_version;
    std::string latest_version;
    std::string release_notes;
    std::string release_url;
    std::string asset_name;
    std::string asset_url;
    std::string sha256sums_url;
    std::string skipped_version;
    bool disabled = false;
    bool auto_update = false;
    bool auto_prompted = false;
    std::string last_error;
};

struct EnvInfo {
    bool stdout_is_tty = false;
    bool stderr_is_tty = false;
    bool stdin_is_tty = false;
    bool ci = false;
    bool no_update_check_env = false;
    bool json_output = false;
};

// Inspect current process environment and TTY state.
EnvInfo detect_env(bool json_output = false);

// Per-user config directory:
//   macOS:   ~/Library/Application Support/OmniTrade
//   Linux:   $XDG_CONFIG_HOME/omnitrade (fallback ~/.config/omnitrade)
//   Windows: %APPDATA%\OmniTrade
std::filesystem::path default_config_dir();
std::filesystem::path state_file_path(const std::filesystem::path& config_dir);
std::filesystem::path log_file_path(const std::filesystem::path& config_dir);

// State persistence (atomic write, 0600 on POSIX).
UpdateState load_state(const std::filesystem::path& config_dir);
bool save_state(const std::filesystem::path& config_dir,
                const UpdateState& state,
                std::string* err = nullptr);
bool forget_state(const std::filesystem::path& config_dir, std::string* err = nullptr);

// Append to bounded update log (<= kMaxLogBytes).
void append_bounded_log(const std::filesystem::path& config_dir, const std::string& line);

// Pure policy helpers (unit-testable without network or TTY).
bool should_check_automatically(const EnvInfo& env,
                                const UpdateState& state,
                                int64_t now_epoch);
bool should_show_notice(const EnvInfo& env,
                        const UpdateState& state,
                        const std::string& current_version,
                        int64_t now_epoch);
std::string format_notice(const std::string& current_version,
                          const std::string& new_version,
                          bool use_ansi);
std::string truncate_release_notes(const std::string& notes, size_t max_lines = 10);

// Parse GitHub /releases/latest JSON payload.
std::optional<ReleaseInfo> parse_github_release_json(const std::string& body,
                                                     std::string* err = nullptr);

// Platform asset selection.
std::string current_platform_os();
std::string current_platform_arch();
std::optional<ReleaseAsset> select_platform_asset(const std::vector<ReleaseAsset>& assets,
                                                  const std::string& os = current_platform_os(),
                                                  const std::string& arch = current_platform_arch());
std::optional<ReleaseAsset> find_sha256sums_asset(const std::vector<ReleaseAsset>& assets);

// Package manager detection (returns upgrade command such as "brew upgrade omnitrade").
std::optional<std::string> detect_package_manager_upgrade_cmd(const std::filesystem::path& exe_path);

// SHA-256 helpers backed by libsodium crypto_hash_sha256.
std::string sha256_bytes_hex(const void* data, size_t len);
std::optional<std::string> sha256_file_hex(const std::filesystem::path& path,
                                           std::string* err = nullptr);
std::optional<std::string> parse_sha256sums_for_asset(const std::string& sums_text,
                                                      const std::string& asset_name);
bool verify_file_sha256(const std::filesystem::path& file_path,
                        const std::string& sums_text,
                        const std::string& asset_name,
                        std::string* err = nullptr);

// Binary location, atomic swap, and rollback (`omnitrade.prev`).
std::filesystem::path current_executable_path();
std::filesystem::path rollback_path_for(const std::filesystem::path& exe_path);
bool atomic_swap_binary(const std::filesystem::path& target_exe,
                        const std::filesystem::path& staged_binary,
                        std::string* err = nullptr);
bool rollback_binary(const std::filesystem::path& target_exe, std::string* err = nullptr);
void cleanup_stale_rollback(const std::filesystem::path& target_exe, int64_t now_epoch);

// TLS capability query.
bool tls_enabled();
std::string no_tls_message();

// Anonymous HTTP GET (no IDs, no version, fixed User-Agent).
struct FetchResult {
    bool ok = false;
    int status = 0;
    std::string body;
    std::string error;
};

FetchResult http_get_text(const std::string& url, int timeout_sec = kHttpTimeoutSeconds);
bool http_download_to_file(const std::string& url,
                           const std::filesystem::path& dest,
                           int timeout_sec = 30,
                           std::string* err = nullptr);

// Non-blocking background update check for normal CLI commands.
class BackgroundCheck {
public:
    BackgroundCheck();
    ~BackgroundCheck();
    BackgroundCheck(const BackgroundCheck&) = delete;
    BackgroundCheck& operator=(const BackgroundCheck&) = delete;

    void start(const std::string& current_version,
               const EnvInfo& env,
               const std::filesystem::path& config_dir = default_config_dir());

    void finish_and_notify(std::ostream& err_out);

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

// Execute `omnitrade update [flags]`.
// For --check: exit 0 = up to date, 10 = update available, 1 = check failed.
int run_update_command(const std::vector<std::string>& args,
                       const std::string& current_version,
                       std::istream& in,
                       std::ostream& out,
                       std::ostream& err_out,
                       const std::filesystem::path& config_dir = default_config_dir(),
                       const std::filesystem::path& exe_path = current_executable_path());

} // namespace pq::update
