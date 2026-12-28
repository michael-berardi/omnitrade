#include "update.hpp"

#include <httplib/httplib.h>
#include <nlohmann/json.hpp>
#include <sodium.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <iostream>
#include <limits>
#include <mutex>
#include <sstream>
#include <thread>

#ifdef _WIN32
#include <io.h>
#include <process.h>
#include <windows.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace pq::update {

namespace {

int64_t now_unix_seconds() {
    return static_cast<int64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch())
            .count());
}

unsigned long current_pid() {
#ifdef _WIN32
    return static_cast<unsigned long>(_getpid());
#else
    return static_cast<unsigned long>(getpid());
#endif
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

bool env_flag_truthy(const char* name) {
    const char* v = std::getenv(name);
    if (!v || *v == '\0') return false;
    std::string s = to_lower_ascii(trim_ascii(v));
    if (s.empty() || s == "0" || s == "false" || s == "no" || s == "off") {
        return false;
    }
    return true;
}

bool parse_non_neg_int_component(const std::string& tok, int& out) {
    if (tok.empty()) return false;
    if (tok.size() > 1 && tok[0] == '0') return false; // strict semver: no leading zeros
    int64_t val = 0;
    for (char c : tok) {
        if (c < '0' || c > '9') return false;
        val = val * 10 + (c - '0');
        if (val > std::numeric_limits<int>::max()) return false;
    }
    out = static_cast<int>(val);
    return true;
}

struct ParsedUrl {
    std::string scheme;
    std::string scheme_host_port;
    std::string path;
};

std::optional<ParsedUrl> parse_url(const std::string& url) {
    size_t pos = url.find("://");
    if (pos == std::string::npos) return std::nullopt;
    ParsedUrl out;
    out.scheme = to_lower_ascii(url.substr(0, pos));
    if (out.scheme != "http" && out.scheme != "https") return std::nullopt;
    size_t host_start = pos + 3;
    if (host_start >= url.size()) return std::nullopt;
    size_t path_start = url.find('/', host_start);
    if (path_start == std::string::npos) {
        out.scheme_host_port = url;
        out.path = "/";
    } else {
        out.scheme_host_port = url.substr(0, path_start);
        out.path = url.substr(path_start);
    }
    return out;
}

std::string httplib_error_to_string(httplib::Error e) {
    switch (e) {
        case httplib::Error::Success: return "success";
        case httplib::Error::Connection: return "connection failed";
        case httplib::Error::BindIPAddress: return "bind failed";
        case httplib::Error::Read: return "read timeout or error";
        case httplib::Error::Write: return "write error";
        case httplib::Error::ExceedRedirectCount: return "too many redirects";
        case httplib::Error::Canceled: return "canceled";
        case httplib::Error::SSLConnection: return "TLS connection failed";
        case httplib::Error::SSLLoadingCerts: return "TLS certificate loading failed";
        case httplib::Error::SSLServerVerification: return "TLS server verification failed";
        case httplib::Error::UnsupportedMultipartBoundaryChars: return "invalid multipart boundary";
        case httplib::Error::Compression: return "compression error";
        default: return "network error";
    }
}

struct TempDirGuard {
    fs::path dir;
    explicit TempDirGuard(fs::path p) : dir(std::move(p)) {}
    ~TempDirGuard() {
        if (!dir.empty()) {
            std::error_code ec;
            fs::remove_all(dir, ec);
        }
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
#ifndef _WIN32
    ::chmod(dir.c_str(), 0700);
#endif
    return dir;
}

bool fetch_latest_release(const std::string& api_url,
                          int timeout_sec,
                          ReleaseInfo& out_release,
                          std::string& out_err) {
    FetchResult res = http_get_text(api_url, timeout_sec);
    if (!res.ok) {
        out_err = res.error;
        return false;
    }
    std::string parse_err;
    auto parsed = parse_github_release_json(res.body, &parse_err);
    if (!parsed) {
        out_err = parse_err.empty() ? "invalid release JSON" : parse_err;
        return false;
    }
    out_release = std::move(*parsed);
    return true;
}

void populate_state_from_release(UpdateState& state,
                                 const ReleaseInfo& rel,
                                 int64_t now_epoch) {
    state.last_check_epoch = now_epoch;
    state.last_error.clear();
    if (!rel.draft && !rel.prerelease && !rel.version.empty()) {
        state.latest_version = rel.version;
        state.release_notes = truncate_release_notes(rel.notes, 20);
        state.release_url = rel.html_url;
        auto asset = select_platform_asset(rel.assets);
        if (asset) {
            state.asset_name = asset->name;
            state.asset_url = asset->download_url;
        } else {
            state.asset_name.clear();
            state.asset_url.clear();
        }
        auto sums = find_sha256sums_asset(rel.assets);
        if (sums) {
            state.sha256sums_url = sums->download_url;
        } else {
            state.sha256sums_url.clear();
        }
    }
}

bool download_verify_and_install(const ReleaseInfo& rel,
                                 const fs::path& exe_path,
                                 std::string& out_err) {
    if (exe_path.empty()) {
        out_err = "cannot determine current executable path";
        return false;
    }
    auto asset = select_platform_asset(rel.assets);
    if (!asset) {
        out_err = "no release asset available for " + current_platform_os() + "/" + current_platform_arch();
        return false;
    }
    auto sums_asset = find_sha256sums_asset(rel.assets);
    if (!sums_asset) {
        out_err = "release is missing SHA256SUMS verification asset";
        return false;
    }

    TempDirGuard tmp(make_unique_temp_dir("omnitrade-update", &out_err));
    if (tmp.dir.empty()) {
        return false;
    }

    FetchResult sums_res = http_get_text(sums_asset->download_url, 15);
    if (!sums_res.ok) {
        out_err = "failed to download SHA256SUMS: " + sums_res.error;
        return false;
    }

    fs::path downloaded = tmp.dir / asset->name;
    if (!http_download_to_file(asset->download_url, downloaded, 60, &out_err)) {
        out_err = "failed to download " + asset->name + ": " + out_err;
        return false;
    }

    if (!verify_file_sha256(downloaded, sums_res.body, asset->name, &out_err)) {
        return false;
    }

    if (!atomic_swap_binary(exe_path, downloaded, &out_err)) {
        return false;
    }
    return true;
}

} // namespace

std::optional<SemVer> parse_stable_semver(const std::string& raw) {
    if (raw.empty()) return std::nullopt;
    std::string s = raw;
    if (s[0] == 'v' || s[0] == 'V') {
        s.erase(0, 1);
    }
    if (s.empty()) return std::nullopt;

    size_t d1 = s.find('.');
    if (d1 == std::string::npos) return std::nullopt;
    size_t d2 = s.find('.', d1 + 1);
    if (d2 == std::string::npos) return std::nullopt;
    if (s.find('.', d2 + 1) != std::string::npos) return std::nullopt;

    SemVer v;
    if (!parse_non_neg_int_component(s.substr(0, d1), v.major)) return std::nullopt;
    if (!parse_non_neg_int_component(s.substr(d1 + 1, d2 - d1 - 1), v.minor)) return std::nullopt;
    if (!parse_non_neg_int_component(s.substr(d2 + 1), v.patch)) return std::nullopt;
    return v;
}

bool is_newer_version(const std::string& current, const std::string& candidate) {
    auto cur = parse_stable_semver(current);
    auto cand = parse_stable_semver(candidate);
    if (!cur || !cand) return false;
    return *cand > *cur;
}

EnvInfo detect_env(bool json_output) {
    EnvInfo env;
    env.json_output = json_output;
#ifdef _WIN32
    env.stdout_is_tty = (_isatty(_fileno(stdout)) != 0);
    env.stderr_is_tty = (_isatty(_fileno(stderr)) != 0);
    env.stdin_is_tty = (_isatty(_fileno(stdin)) != 0);
#else
    env.stdout_is_tty = (::isatty(STDOUT_FILENO) != 0);
    env.stderr_is_tty = (::isatty(STDERR_FILENO) != 0);
    env.stdin_is_tty = (::isatty(STDIN_FILENO) != 0);
#endif
    env.ci = env_flag_truthy("CI");
    env.no_update_check_env = env_flag_truthy("OMNITRADE_NO_UPDATE_CHECK");
    return env;
}

fs::path default_config_dir() {
#ifdef _WIN32
    const char* appdata = std::getenv("APPDATA");
    if (appdata && *appdata) {
        return fs::path(appdata) / "OmniTrade";
    }
    const char* profile = std::getenv("USERPROFILE");
    if (profile && *profile) {
        return fs::path(profile) / "AppData" / "Roaming" / "OmniTrade";
    }
    return fs::temp_directory_path() / "OmniTrade";
#elif defined(__APPLE__)
    const char* home = std::getenv("HOME");
    if (home && *home) {
        return fs::path(home) / "Library" / "Application Support" / "OmniTrade";
    }
    return fs::temp_directory_path() / "OmniTrade";
#else
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    if (xdg && *xdg) {
        return fs::path(xdg) / "omnitrade";
    }
    const char* home = std::getenv("HOME");
    if (home && *home) {
        return fs::path(home) / ".config" / "omnitrade";
    }
    return fs::temp_directory_path() / "omnitrade";
#endif
}

fs::path state_file_path(const fs::path& config_dir) {
    return config_dir / "update.json";
}

fs::path log_file_path(const fs::path& config_dir) {
    return config_dir / "update.log";
}

UpdateState load_state(const fs::path& config_dir) {
    UpdateState st;
    fs::path p = state_file_path(config_dir);
    std::ifstream f(p, std::ios::binary);
    if (!f) return st;
    try {
        json j;
        f >> j;
        if (!j.is_object()) return st;
        st.last_check_epoch = j.value("last_check_epoch", int64_t{0});
        st.last_notified_epoch = j.value("last_notified_epoch", int64_t{0});
        st.last_notified_version = j.value("last_notified_version", std::string{});
        st.latest_version = j.value("latest_version", std::string{});
        st.release_notes = j.value("release_notes", std::string{});
        st.release_url = j.value("release_url", std::string{});
        st.asset_name = j.value("asset_name", std::string{});
        st.asset_url = j.value("asset_url", std::string{});
        st.sha256sums_url = j.value("sha256sums_url", std::string{});
        st.skipped_version = j.value("skipped_version", std::string{});
        st.disabled = j.value("disabled", false);
        st.auto_update = j.value("auto_update", false);
        st.auto_prompted = j.value("auto_prompted", false);
        st.last_error = j.value("last_error", std::string{});
    } catch (...) {
        return UpdateState{};
    }
    return st;
}

bool save_state(const fs::path& config_dir, const UpdateState& state, std::string* err) {
    std::error_code ec;
    fs::create_directories(config_dir, ec);
    if (ec) {
        if (err) *err = "cannot create config dir: " + ec.message();
        return false;
    }
#ifndef _WIN32
    ::chmod(config_dir.c_str(), 0700);
#endif

    json j = {
        {"last_check_epoch", state.last_check_epoch},
        {"last_notified_epoch", state.last_notified_epoch},
        {"last_notified_version", state.last_notified_version},
        {"latest_version", state.latest_version},
        {"release_notes", state.release_notes},
        {"release_url", state.release_url},
        {"asset_name", state.asset_name},
        {"asset_url", state.asset_url},
        {"sha256sums_url", state.sha256sums_url},
        {"skipped_version", state.skipped_version},
        {"disabled", state.disabled},
        {"auto_update", state.auto_update},
        {"auto_prompted", state.auto_prompted},
        {"last_error", state.last_error},
    };

    fs::path dest = state_file_path(config_dir);
    fs::path tmp = config_dir / ("update.json.tmp." + std::to_string(current_pid()));
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) {
            if (err) *err = "cannot open temp state file: " + tmp.string();
            return false;
        }
        f << j.dump(2) << "\n";
        f.flush();
        if (!f.good()) {
            if (err) *err = "failed writing temp state file";
            f.close();
            fs::remove(tmp, ec);
            return false;
        }
    }
#ifndef _WIN32
    ::chmod(tmp.c_str(), 0600);
#endif

#ifdef _WIN32
    if (!MoveFileExW(tmp.c_str(), dest.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        fs::remove(tmp, ec);
        if (err) *err = "failed to replace state file";
        return false;
    }
#else
    fs::rename(tmp, dest, ec);
    if (ec) {
        std::error_code rm_ec;
        fs::remove(tmp, rm_ec);
        if (err) *err = "failed to rename state file: " + ec.message();
        return false;
    }
#endif
    return true;
}

bool forget_state(const fs::path& config_dir, std::string* err) {
    std::error_code ec;
    fs::path st = state_file_path(config_dir);
    if (fs::exists(st, ec)) {
        fs::remove(st, ec);
        if (ec) {
            if (err) *err = "failed to remove state file: " + ec.message();
            return false;
        }
    }
    fs::path lg = log_file_path(config_dir);
    if (fs::exists(lg, ec)) {
        fs::remove(lg, ec);
    }
    // Remove config_dir only if it is now empty.
    if (fs::exists(config_dir, ec) && fs::is_directory(config_dir, ec)) {
        auto it = fs::directory_iterator(config_dir, ec);
        if (!ec && it == fs::directory_iterator()) {
            fs::remove(config_dir, ec);
        }
    }
    return true;
}

void append_bounded_log(const fs::path& config_dir, const std::string& line) {
    std::error_code ec;
    fs::create_directories(config_dir, ec);
    if (ec) return;
    fs::path p = log_file_path(config_dir);

    std::string existing;
    if (fs::exists(p, ec)) {
        std::ifstream in(p, std::ios::binary);
        if (in) {
            std::ostringstream ss;
            ss << in.rdbuf();
            existing = ss.str();
        }
    }

    std::string entry = "[" + std::to_string(now_unix_seconds()) + "] " + line + "\n";
    existing += entry;
    if (existing.size() > kMaxLogBytes) {
        size_t keep_from = existing.size() - kMaxLogBytes;
        size_t nl = existing.find('\n', keep_from);
        if (nl != std::string::npos && nl + 1 < existing.size()) {
            existing.erase(0, nl + 1);
        } else {
            existing.erase(0, keep_from);
        }
    }

    fs::path tmp = config_dir / ("update.log.tmp." + std::to_string(current_pid()));
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return;
        out << existing;
    }
#ifndef _WIN32
    ::chmod(tmp.c_str(), 0600);
#endif
    fs::rename(tmp, p, ec);
    if (ec) {
        fs::remove(tmp, ec);
    }
}

bool should_check_automatically(const EnvInfo& env,
                                const UpdateState& state,
                                int64_t now_epoch) {
    if (!env.stdout_is_tty || !env.stderr_is_tty) return false;
    if (env.ci || env.no_update_check_env || env.json_output) return false;
    if (state.disabled) return false;
    if (state.last_check_epoch > 0 && now_epoch >= state.last_check_epoch) {
        if ((now_epoch - state.last_check_epoch) < kCheckIntervalSeconds) {
            return false;
        }
    }
    return true;
}

bool should_show_notice(const EnvInfo& env,
                        const UpdateState& state,
                        const std::string& current_version,
                        int64_t now_epoch) {
    if (!env.stdout_is_tty || !env.stderr_is_tty) return false;
    if (env.ci || env.no_update_check_env || env.json_output) return false;
    if (state.disabled) return false;
    if (!is_newer_version(current_version, state.latest_version)) return false;
    if (!state.skipped_version.empty() && state.skipped_version == state.latest_version) {
        return false;
    }
    if (state.last_notified_version == state.latest_version &&
        state.last_notified_epoch > 0 &&
        now_epoch >= state.last_notified_epoch &&
        (now_epoch - state.last_notified_epoch) < kCheckIntervalSeconds) {
        return false;
    }
    return true;
}

std::string format_notice(const std::string& current_version,
                          const std::string& new_version,
                          bool use_ansi) {
    std::ostringstream oss;
    oss << "omnitrade " << new_version << " available (you have " << current_version
        << ") · run: omnitrade update\n";
    if (use_ansi) oss << "\033[2m";
    oss << "turn on automatic updates: omnitrade update --auto on · skip: omnitrade update --skip";
    if (use_ansi) oss << "\033[0m";
    oss << "\n";
    return oss.str();
}

std::string truncate_release_notes(const std::string& notes, size_t max_lines) {
    if (notes.empty() || max_lines == 0) return {};
    std::istringstream iss(notes);
    std::ostringstream oss;
    std::string line;
    size_t count = 0;
    bool truncated = false;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (count >= max_lines) {
            truncated = true;
            break;
        }
        if (count > 0) oss << "\n";
        oss << line;
        ++count;
    }
    if (truncated) {
        oss << "\n...";
    }
    return oss.str();
}

std::optional<ReleaseInfo> parse_github_release_json(const std::string& body, std::string* err) {
    try {
        json j = json::parse(body);
        if (!j.is_object()) {
            if (err) *err = "release payload is not a JSON object";
            return std::nullopt;
        }
        ReleaseInfo info;
        info.tag_name = j.value("tag_name", std::string{});
        info.draft = j.value("draft", false);
        info.prerelease = j.value("prerelease", false);
        if (j.contains("body") && j["body"].is_string()) {
            info.notes = j["body"].get<std::string>();
        }
        info.html_url = j.value("html_url", std::string{});

        if (auto sv = parse_stable_semver(info.tag_name)) {
            info.version = std::to_string(sv->major) + "." +
                           std::to_string(sv->minor) + "." +
                           std::to_string(sv->patch);
        }

        if (j.contains("assets") && j["assets"].is_array()) {
            for (const auto& a : j["assets"]) {
                if (!a.is_object()) continue;
                ReleaseAsset ra;
                ra.name = a.value("name", std::string{});
                ra.download_url = a.value("browser_download_url", std::string{});
                if (!ra.name.empty() && !ra.download_url.empty()) {
                    info.assets.push_back(std::move(ra));
                }
            }
        }
        return info;
    } catch (const std::exception& e) {
        if (err) *err = std::string("failed to parse release JSON: ") + e.what();
        return std::nullopt;
    }
}

std::string current_platform_os() {
#if defined(__APPLE__)
    return "macos";
#elif defined(_WIN32)
    return "windows";
#else
    return "linux";
#endif
}

std::string current_platform_arch() {
#if defined(__aarch64__) || defined(_M_ARM64)
    return "arm64";
#elif defined(__x86_64__) || defined(_M_X64)
    return "x86_64";
#else
    return "unknown";
#endif
}

std::optional<ReleaseAsset> select_platform_asset(const std::vector<ReleaseAsset>& assets,
                                                  const std::string& os,
                                                  const std::string& arch) {
    std::vector<std::string> os_tokens;
    if (os == "macos" || os == "darwin") {
        // Canonical macOS CLI asset is `omnitrade-macos-<arch>`; keep `darwin` and
        // `osx` as backward-compatible tokens so older releases still resolve.
        os_tokens = {"macos", "darwin", "osx"};
    } else if (os == "windows") {
        os_tokens = {"windows", "win"};
    } else {
        os_tokens = {"linux"};
    }

    std::vector<std::string> arch_tokens;
    if (arch == "arm64") {
        arch_tokens = {"arm64", "aarch64"};
    } else if (arch == "x86_64") {
        arch_tokens = {"x86_64", "amd64", "x64"};
    } else {
        arch_tokens = {arch};
    }

    for (const auto& a : assets) {
        std::string low = to_lower_ascii(a.name);
        if (low.find("sha256") != std::string::npos ||
            low.find(".sig") != std::string::npos ||
            low.find(".asc") != std::string::npos ||
            low.find(".dmg") != std::string::npos) {
            continue;
        }
        if (low.find("omnitrade") == std::string::npos) continue;

        bool os_ok = false;
        for (const auto& t : os_tokens) {
            if (low.find(t) != std::string::npos) {
                os_ok = true;
                break;
            }
        }
        bool arch_ok = false;
        for (const auto& t : arch_tokens) {
            if (low.find(t) != std::string::npos) {
                arch_ok = true;
                break;
            }
        }
        if (os_ok && arch_ok) {
            return a;
        }
    }
    return std::nullopt;
}

std::optional<ReleaseAsset> find_sha256sums_asset(const std::vector<ReleaseAsset>& assets) {
    for (const auto& a : assets) {
        std::string low = to_lower_ascii(a.name);
        if (low == "sha256sums" || low == "sha256sums.txt") {
            return a;
        }
    }
    return std::nullopt;
}

std::optional<std::string> detect_package_manager_upgrade_cmd(const fs::path& exe_path) {
    std::string s = exe_path.generic_string();
    if (s.find("/Cellar/omnitrade/") != std::string::npos ||
        s.find("/opt/homebrew/") != std::string::npos ||
        s.find("/home/linuxbrew/") != std::string::npos) {
        return std::string("brew upgrade omnitrade");
    }
    return std::nullopt;
}

std::string sha256_bytes_hex(const void* data, size_t len) {
    unsigned char hash[crypto_hash_sha256_BYTES];
    crypto_hash_sha256(hash, static_cast<const unsigned char*>(data), len);
    char hex[crypto_hash_sha256_BYTES * 2 + 1];
    sodium_bin2hex(hex, sizeof(hex), hash, sizeof(hash));
    return std::string(hex);
}

std::optional<std::string> sha256_file_hex(const fs::path& path, std::string* err) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        if (err) *err = "cannot open file for SHA-256: " + path.string();
        return std::nullopt;
    }
    crypto_hash_sha256_state st;
    crypto_hash_sha256_init(&st);
    std::array<unsigned char, 65536> buf{};
    while (f) {
        f.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
        std::streamsize got = f.gcount();
        if (got > 0) {
            crypto_hash_sha256_update(&st, buf.data(), static_cast<unsigned long long>(got));
        }
    }
    if (!f.eof() && f.fail()) {
        if (err) *err = "read error while hashing: " + path.string();
        return std::nullopt;
    }
    unsigned char hash[crypto_hash_sha256_BYTES];
    crypto_hash_sha256_final(&st, hash);
    char hex[crypto_hash_sha256_BYTES * 2 + 1];
    sodium_bin2hex(hex, sizeof(hex), hash, sizeof(hash));
    return std::string(hex);
}

std::optional<std::string> parse_sha256sums_for_asset(const std::string& sums_text,
                                                      const std::string& asset_name) {
    std::istringstream iss(sums_text);
    std::string line;
    while (std::getline(iss, line)) {
        line = trim_ascii(line);
        if (line.empty() || line[0] == '#') continue;

        size_t ws = 0;
        while (ws < line.size() && !std::isspace(static_cast<unsigned char>(line[ws]))) {
            ++ws;
        }
        if (ws != 64) continue;

        std::string hex = to_lower_ascii(line.substr(0, 64));
        bool valid_hex = true;
        for (char c : hex) {
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
                valid_hex = false;
                break;
            }
        }
        if (!valid_hex) continue;

        std::string fname = trim_ascii(line.substr(ws));
        if (!fname.empty() && fname[0] == '*') {
            fname.erase(0, 1);
        }
        if (fname.rfind("./", 0) == 0) {
            fname.erase(0, 2);
        }

        if (fname == asset_name) {
            return hex;
        }
    }
    return std::nullopt;
}

bool verify_file_sha256(const fs::path& file_path,
                        const std::string& sums_text,
                        const std::string& asset_name,
                        std::string* err) {
    auto expected = parse_sha256sums_for_asset(sums_text, asset_name);
    if (!expected) {
        if (err) *err = "SHA256SUMS missing entry for " + asset_name;
        return false;
    }
    auto actual = sha256_file_hex(file_path, err);
    if (!actual) {
        return false;
    }
    if (actual->size() != 64 ||
        sodium_memcmp(expected->data(), actual->data(), 64) != 0) {
        if (err) {
            *err = "SHA-256 checksum mismatch for " + asset_name +
                   " (expected " + *expected + ", got " + *actual + ")";
        }
        return false;
    }
    return true;
}

fs::path current_executable_path() {
    std::error_code ec;
#if defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    if (size == 0) return {};
    std::string buf(size, '\0');
    if (_NSGetExecutablePath(buf.data(), &size) != 0) return {};
    fs::path p(buf.c_str());
    fs::path canon = fs::weakly_canonical(p, ec);
    return ec ? p : canon;
#elif defined(_WIN32)
    std::wstring buf(32768, L'\0');
    DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (len == 0) return {};
    buf.resize(len);
    return fs::path(buf);
#else
    std::array<char, 4096> buf{};
    ssize_t len = ::readlink("/proc/self/exe", buf.data(), buf.size() - 1);
    if (len <= 0) return {};
    buf[static_cast<size_t>(len)] = '\0';
    fs::path p(buf.data());
    fs::path canon = fs::weakly_canonical(p, ec);
    return ec ? p : canon;
#endif
}

fs::path rollback_path_for(const fs::path& exe_path) {
    if (exe_path.empty()) return {};
    std::string base = exe_path.stem().string();
    if (base.empty()) base = exe_path.filename().string();
    return exe_path.parent_path() / (base + ".prev");
}

bool atomic_swap_binary(const fs::path& target_exe,
                        const fs::path& staged_binary,
                        std::string* err) {
    std::error_code ec;
    if (target_exe.empty() || !fs::exists(staged_binary, ec)) {
        if (err) *err = "invalid binary swap paths";
        return false;
    }

    fs::path dir = target_exe.parent_path();
    fs::path prev_path = rollback_path_for(target_exe);
    std::string suffix = std::to_string(current_pid());
    fs::path in_dir_new = dir / (".omnitrade.new." + suffix);
    fs::path in_dir_prev = dir / (".omnitrade.prev." + suffix);

    fs::copy_file(staged_binary, in_dir_new, fs::copy_options::overwrite_existing, ec);
    if (ec) {
        if (err) *err = "failed to stage new binary in target directory: " + ec.message();
        return false;
    }

#ifndef _WIN32
    ::chmod(in_dir_new.c_str(), 0755);

    if (fs::exists(target_exe, ec)) {
        fs::copy_file(target_exe, in_dir_prev, fs::copy_options::overwrite_existing, ec);
        if (ec) {
            fs::remove(in_dir_new, ec);
            if (err) *err = "failed to create rollback backup: " + ec.message();
            return false;
        }
        ::chmod(in_dir_prev.c_str(), 0755);
        fs::rename(in_dir_prev, prev_path, ec);
        if (ec) {
            fs::remove(in_dir_prev, ec);
            fs::remove(in_dir_new, ec);
            if (err) *err = "failed to place rollback backup: " + ec.message();
            return false;
        }
    }

    fs::rename(in_dir_new, target_exe, ec);
    if (ec) {
        fs::remove(in_dir_new, ec);
        if (err) *err = "failed to atomically replace binary: " + ec.message();
        return false;
    }
#else
    if (fs::exists(target_exe, ec)) {
        if (!MoveFileExW(target_exe.c_str(), prev_path.c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            fs::remove(in_dir_new, ec);
            if (err) *err = "failed to move current binary to rollback path";
            return false;
        }
    }
    if (!MoveFileExW(in_dir_new.c_str(), target_exe.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        // Restore previous binary on failure.
        MoveFileExW(prev_path.c_str(), target_exe.c_str(),
                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        fs::remove(in_dir_new, ec);
        if (err) *err = "failed to move new binary into place";
        return false;
    }
#endif
    return true;
}

bool rollback_binary(const fs::path& target_exe, std::string* err) {
    std::error_code ec;
    fs::path prev_path = rollback_path_for(target_exe);
    if (prev_path.empty() || !fs::exists(prev_path, ec)) {
        if (err) *err = "no previous version available for rollback (" + prev_path.string() + ")";
        return false;
    }
#ifdef _WIN32
    fs::path tmp_cur = target_exe.parent_path() / (".omnitrade.rollback." + std::to_string(current_pid()));
    if (fs::exists(target_exe, ec)) {
        if (!MoveFileExW(target_exe.c_str(), tmp_cur.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            if (err) *err = "failed to move current binary aside for rollback";
            return false;
        }
    }
    if (!MoveFileExW(prev_path.c_str(), target_exe.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        MoveFileExW(tmp_cur.c_str(), target_exe.c_str(), MOVEFILE_REPLACE_EXISTING);
        if (err) *err = "failed to restore previous binary";
        return false;
    }
    fs::remove(tmp_cur, ec);
#else
    fs::rename(prev_path, target_exe, ec);
    if (ec) {
        if (err) *err = "failed to restore previous binary: " + ec.message();
        return false;
    }
#endif
    return true;
}

void cleanup_stale_rollback(const fs::path& target_exe, int64_t now_epoch) {
    std::error_code ec;
    fs::path prev_path = rollback_path_for(target_exe);
    if (prev_path.empty() || !fs::exists(prev_path, ec)) return;
    auto ftime = fs::last_write_time(prev_path, ec);
    if (ec) return;
    auto sctp = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
        ftime - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
    int64_t mtime_epoch = static_cast<int64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(sctp.time_since_epoch()).count());
    if (now_epoch >= mtime_epoch && (now_epoch - mtime_epoch) >= kRollbackMaxAgeSeconds) {
        fs::remove(prev_path, ec);
    }
}

bool tls_enabled() {
#ifdef CPPHTTPLIB_OPENSSL_SUPPORT
    return true;
#else
    return false;
#endif
}

std::string no_tls_message() {
    return "update check disabled: no TLS support (rebuild with OpenSSL)";
}

FetchResult http_get_text(const std::string& url, int timeout_sec) {
    FetchResult out;
    auto parsed = parse_url(url);
    if (!parsed) {
        out.error = "invalid URL: " + url;
        return out;
    }
    if (parsed->scheme == "https" && !tls_enabled()) {
        out.error = no_tls_message();
        return out;
    }

    httplib::Client cli(parsed->scheme_host_port);
    cli.set_connection_timeout(timeout_sec, 0);
    cli.set_read_timeout(timeout_sec, 0);
    cli.set_write_timeout(timeout_sec, 0);
    cli.set_follow_location(true);

    httplib::Headers headers = {
        {"User-Agent", kUserAgent},
        {"Accept", "application/vnd.github+json"},
    };

    auto res = cli.Get(parsed->path, headers);
    if (!res) {
        out.error = httplib_error_to_string(res.error());
        return out;
    }
    out.status = res->status;
    out.body = res->body;
    if (res->status >= 200 && res->status < 300) {
        out.ok = true;
    } else {
        out.error = "HTTP " + std::to_string(res->status);
    }
    return out;
}

bool http_download_to_file(const std::string& url,
                           const fs::path& dest,
                           int timeout_sec,
                           std::string* err) {
    auto parsed = parse_url(url);
    if (!parsed) {
        if (err) *err = "invalid download URL";
        return false;
    }
    if (parsed->scheme == "https" && !tls_enabled()) {
        if (err) *err = no_tls_message();
        return false;
    }

    httplib::Client cli(parsed->scheme_host_port);
    cli.set_connection_timeout(kHttpTimeoutSeconds, 0);
    cli.set_read_timeout(timeout_sec, 0);
    cli.set_write_timeout(timeout_sec, 0);
    cli.set_follow_location(true);

    httplib::Headers headers = {
        {"User-Agent", kUserAgent},
    };

    std::ofstream out(dest, std::ios::binary | std::ios::trunc);
    if (!out) {
        if (err) *err = "cannot open destination file: " + dest.string();
        return false;
    }

    bool write_ok = true;
    auto res = cli.Get(
        parsed->path,
        headers,
        [&](const char* data, size_t len) -> bool {
            out.write(data, static_cast<std::streamsize>(len));
            if (!out.good()) {
                write_ok = false;
                return false;
            }
            return true;
        });

    out.flush();
    out.close();

    if (!res) {
        std::error_code ec;
        fs::remove(dest, ec);
        if (err) *err = httplib_error_to_string(res.error());
        return false;
    }
    if (!write_ok) {
        std::error_code ec;
        fs::remove(dest, ec);
        if (err) *err = "disk write error during download";
        return false;
    }
    if (res->status < 200 || res->status >= 300) {
        std::error_code ec;
        fs::remove(dest, ec);
        if (err) *err = "HTTP " + std::to_string(res->status);
        return false;
    }
    return true;
}

struct BackgroundCheck::Impl {
    std::thread worker;
    bool active = false;
    std::string current_version;
    EnvInfo env;
    fs::path config_dir;
    std::mutex mu;
    bool auto_installed = false;
};

BackgroundCheck::BackgroundCheck() : impl_(std::make_shared<Impl>()) {}

BackgroundCheck::~BackgroundCheck() {
    if (impl_ && impl_->worker.joinable()) {
        impl_->worker.join();
    }
}

void BackgroundCheck::start(const std::string& current_version,
                            const EnvInfo& env,
                            const fs::path& config_dir) {
    impl_->current_version = current_version;
    impl_->env = env;
    impl_->config_dir = config_dir;

    if (!env.stdout_is_tty || !env.stderr_is_tty || env.ci || env.no_update_check_env || env.json_output) {
        return;
    }

    // Best-effort cleanup of stale rollback copy (> 7 days).
    cleanup_stale_rollback(current_executable_path(), now_unix_seconds());

    UpdateState state = load_state(config_dir);
    if (state.disabled) return;

    impl_->active = true;
    int64_t now = now_unix_seconds();
    if (!should_check_automatically(env, state, now)) {
        return; // Cache is fresh; finish_and_notify may still show cached notice if due.
    }

    auto impl = impl_;
    impl_->worker = std::thread([impl, current_version, config_dir]() {
        int64_t ts = now_unix_seconds();
        UpdateState st = load_state(config_dir);
        if (!tls_enabled()) {
            st.last_check_epoch = ts;
            st.last_error = no_tls_message();
            save_state(config_dir, st);
            return;
        }

        ReleaseInfo rel;
        std::string err;
        if (!fetch_latest_release(kReleaseApiUrl, kHttpTimeoutSeconds, rel, err)) {
            st.last_check_epoch = ts;
            st.last_error = err;
            save_state(config_dir, st);
            return;
        }

        populate_state_from_release(st, rel, ts);

        // Opt-in automatic install when enabled and a newer unskipped stable version is found.
        if (st.auto_update &&
            is_newer_version(current_version, st.latest_version) &&
            st.skipped_version != st.latest_version) {
            fs::path exe = current_executable_path();
            if (!detect_package_manager_upgrade_cmd(exe).has_value()) {
                std::string install_err;
                if (download_verify_and_install(rel, exe, install_err)) {
                    append_bounded_log(config_dir,
                                       "auto-updated omnitrade " + current_version + " -> " + rel.version);
                    std::lock_guard<std::mutex> lk(impl->mu);
                    impl->auto_installed = true;
                } else {
                    st.last_error = "auto-update failed: " + install_err;
                    append_bounded_log(config_dir, st.last_error);
                }
            }
        }

        save_state(config_dir, st);
    });
}

void BackgroundCheck::finish_and_notify(std::ostream& err_out) {
    if (!impl_ || !impl_->active) return;
    if (impl_->worker.joinable()) {
        impl_->worker.join();
    }
    {
        std::lock_guard<std::mutex> lk(impl_->mu);
        if (impl_->auto_installed) return;
    }

    int64_t now = now_unix_seconds();
    UpdateState st = load_state(impl_->config_dir);
    if (!should_show_notice(impl_->env, st, impl_->current_version, now)) {
        return;
    }

    err_out << "\n" << format_notice(impl_->current_version, st.latest_version, impl_->env.stderr_is_tty);
    st.last_notified_epoch = now;
    st.last_notified_version = st.latest_version;
    save_state(impl_->config_dir, st);
}

int run_update_command(const std::vector<std::string>& args,
                       const std::string& current_version,
                       std::istream& in,
                       std::ostream& out,
                       std::ostream& err_out,
                       const fs::path& config_dir,
                       const fs::path& exe_path) {
    bool flag_check = false;
    bool flag_disable = false;
    bool flag_enable = false;
    bool flag_skip = false;
    bool flag_forget = false;
    bool flag_rollback = false;
    std::string auto_arg;

    for (size_t i = 0; i < args.size(); ++i) {
        const std::string& a = args[i];
        if (a == "--check") flag_check = true;
        else if (a == "--disable") flag_disable = true;
        else if (a == "--enable") flag_enable = true;
        else if (a == "--skip") flag_skip = true;
        else if (a == "--forget") flag_forget = true;
        else if (a == "--rollback") flag_rollback = true;
        else if (a == "--auto") {
            if (i + 1 >= args.size()) {
                err_out << "error: --auto requires on, off, or status\n";
                return 1;
            }
            auto_arg = to_lower_ascii(args[++i]);
        } else if (a == "-h" || a == "--help") {
            out << "Usage:\n"
                << "  omnitrade update [--check|--disable|--enable|--skip|--auto on|off|status|--forget|--rollback]\n";
            return 0;
        } else {
            err_out << "error: unknown update flag: " << a << "\n";
            return 1;
        }
    }

    if (flag_forget) {
        std::string err;
        if (!forget_state(config_dir, &err)) {
            err_out << "error: " << err << "\n";
            return 1;
        }
        out << "Removed update state.\n";
        return 0;
    }

    if (flag_disable) {
        UpdateState st = load_state(config_dir);
        st.disabled = true;
        std::string err;
        if (!save_state(config_dir, st, &err)) {
            err_out << "error: " << err << "\n";
            return 1;
        }
        out << "Update checks disabled.\n";
        return 0;
    }

    if (flag_enable) {
        UpdateState st = load_state(config_dir);
        st.disabled = false;
        std::string err;
        if (!save_state(config_dir, st, &err)) {
            err_out << "error: " << err << "\n";
            return 1;
        }
        out << "Update checks enabled.\n";
        return 0;
    }

    if (!auto_arg.empty()) {
        UpdateState st = load_state(config_dir);
        if (auto_arg == "status") {
            out << "Automatic updates: " << (st.auto_update ? "on" : "off") << "\n";
            out << "Update checks: " << (st.disabled ? "disabled" : "enabled") << "\n";
            return 0;
        }
        if (auto_arg == "on") {
            st.auto_update = true;
            st.auto_prompted = true;
            std::string err;
            if (!save_state(config_dir, st, &err)) {
                err_out << "error: " << err << "\n";
                return 1;
            }
            out << "Automatic updates enabled.\n";
            return 0;
        }
        if (auto_arg == "off") {
            st.auto_update = false;
            std::error_code ec;
            fs::remove(log_file_path(config_dir), ec);
            std::string err;
            if (!save_state(config_dir, st, &err)) {
                err_out << "error: " << err << "\n";
                return 1;
            }
            out << "Automatic updates disabled.\n";
            return 0;
        }
        err_out << "error: --auto expects on, off, or status\n";
        return 1;
    }

    if (flag_rollback) {
        std::string err;
        if (!rollback_binary(exe_path, &err)) {
            err_out << "error: " << err << "\n";
            return 1;
        }
        out << "Rolled back omnitrade to previous version.\n";
        return 0;
    }

    if (flag_skip) {
        UpdateState st = load_state(config_dir);
        std::string target = st.latest_version;
        if (!is_newer_version(current_version, target)) {
            if (!tls_enabled()) {
                err_out << "error: " << no_tls_message() << "\n";
                return 1;
            }
            ReleaseInfo rel;
            std::string err;
            if (fetch_latest_release(kReleaseApiUrl, kHttpTimeoutSeconds, rel, err)) {
                populate_state_from_release(st, rel, now_unix_seconds());
                target = st.latest_version;
            }
        }
        if (!is_newer_version(current_version, target)) {
            out << "No newer version to skip (current: " << current_version << ").\n";
            return 0;
        }
        st.skipped_version = target;
        std::string err;
        if (!save_state(config_dir, st, &err)) {
            err_out << "error: " << err << "\n";
            return 1;
        }
        out << "Skipped omnitrade " << target << ".\n";
        return 0;
    }

    // --check or interactive/explicit update
    UpdateState st = load_state(config_dir);
    int64_t now = now_unix_seconds();
    if (!tls_enabled()) {
        st.last_check_epoch = now;
        st.last_error = no_tls_message();
        save_state(config_dir, st);
        err_out << "error: " << no_tls_message() << "\n";
        return 1;
    }

    ReleaseInfo rel;
    std::string fetch_err;
    if (!fetch_latest_release(kReleaseApiUrl, kHttpTimeoutSeconds, rel, fetch_err)) {
        st.last_check_epoch = now;
        st.last_error = fetch_err;
        save_state(config_dir, st);
        err_out << "error: update check failed: " << fetch_err << "\n";
        return 1;
    }

    populate_state_from_release(st, rel, now);
    save_state(config_dir, st);

    if (rel.draft || rel.prerelease || !is_newer_version(current_version, rel.version)) {
        out << "omnitrade " << current_version << " is up to date.\n";
        return 0;
    }

    out << "omnitrade " << rel.version << " is available (you have " << current_version << ").\n";
    std::string notes = truncate_release_notes(rel.notes, 10);
    if (!notes.empty()) {
        out << "\nRelease notes:\n" << notes << "\n";
    }

    if (flag_check) {
        return 10;
    }

    if (auto pm_cmd = detect_package_manager_upgrade_cmd(exe_path)) {
        out << "\nThis installation is managed by a package manager. Run:\n  "
            << *pm_cmd << "\n";
        return 0;
    }

    EnvInfo env = detect_env(false);
    bool interactive = env.stdin_is_tty && env.stdout_is_tty;
    if (interactive) {
        out << "\n[U]pdate now / [L]ater / [S]kip this version [U/l/s]: " << std::flush;
        std::string ans;
        if (!std::getline(in, ans)) {
            return 0;
        }
        ans = to_lower_ascii(trim_ascii(ans));
        if (ans == "s" || ans == "skip") {
            st.skipped_version = rel.version;
            save_state(config_dir, st);
            out << "Skipped omnitrade " << rel.version << ".\n";
            return 0;
        }
        if (ans == "l" || ans == "later" || ans == "n" || ans == "no") {
            return 0;
        }
        if (!ans.empty() && ans != "u" && ans != "update" && ans != "y" && ans != "yes") {
            out << "Update canceled.\n";
            return 0;
        }
    }

    std::string install_err;
    if (!download_verify_and_install(rel, exe_path, install_err)) {
        st.last_error = install_err;
        save_state(config_dir, st);
        err_out << "error: update failed: " << install_err << "\n";
        return 1;
    }

    out << "Updated omnitrade " << current_version << " -> " << rel.version
        << " (previous saved as " << rollback_path_for(exe_path).filename().string() << ").\n";
    out << "Running instances (such as `omnitrade serve`) are not interrupted; restart to use the new version.\n";

    if (interactive && !st.auto_update && !st.auto_prompted) {
        out << "Install future updates automatically? [y/N]: " << std::flush;
        std::string auto_ans;
        if (std::getline(in, auto_ans)) {
            auto_ans = to_lower_ascii(trim_ascii(auto_ans));
            st.auto_prompted = true;
            if (auto_ans == "y" || auto_ans == "yes") {
                st.auto_update = true;
                out << "Automatic updates enabled.\n";
            }
            save_state(config_dir, st);
        }
    }

    return 0;
}

} // namespace pq::update

namespace pq::update {
// Layout probe used by the ODR regression test: size of httplib::Request as seen by this translation unit.
std::size_t httplib_request_size_update_tu() { return sizeof(httplib::Request); }
}  // namespace pq::update
