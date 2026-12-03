#include "desktop_update.hpp"
#include "pq/engine.hpp"
#include "web_bridge_embed.hpp"
#include "webview/webview.h"

#include <nlohmann/json.hpp>
#include <sodium.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

#if defined(__APPLE__)
#include <mach-o/dyld.h>
namespace pq_app {
void macos_schedule_snapshot(void* wkwebview_ptr,
                             const std::string& out_path,
                             int delay_ms,
                             std::function<void(bool)> on_done);
} // namespace pq_app
#elif defined(_WIN32)
#include <windows.h>
#endif

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

struct SecretGuard {
    std::string& s;
    ~SecretGuard() {
        if (!s.empty()) {
            sodium_memzero(s.data(), s.size());
            s.clear();
        }
    }
};

struct AppConfig {
    std::string data_dir;
    std::string pack_path;
    std::string web_dir;
    std::string keyfile;
    std::string screenshot_path;
    std::string initial_view;
    bool debug = false;
};

struct EngineState {
    std::mutex mu;
    bool unlocked = false;
    pq::Dataset ds;
    pq::Pack pack;
    pq::EvaluatedPack eval;
    std::string pack_path;
    std::string data_dir;
    std::string initial_error;
};

fs::path get_executable_dir(const char* argv0) {
    try {
#if defined(__APPLE__)
        uint32_t size = 0;
        _NSGetExecutablePath(nullptr, &size);
        if (size > 0) {
            std::string buf(size, '\0');
            if (_NSGetExecutablePath(buf.data(), &size) == 0) {
                return fs::weakly_canonical(fs::path(buf.c_str())).parent_path();
            }
        }
#elif defined(_WIN32)
        wchar_t buf[MAX_PATH];
        DWORD len = GetModuleFileNameW(nullptr, buf, MAX_PATH);
        if (len > 0 && len < MAX_PATH) {
            return fs::weakly_canonical(fs::path(buf)).parent_path();
        }
#elif defined(__linux__)
        std::error_code ec;
        auto p = fs::read_symlink("/proc/self/exe", ec);
        if (!ec && !p.empty()) {
            return fs::weakly_canonical(p).parent_path();
        }
#endif
        if (argv0 && argv0[0] != '\0') {
            return fs::weakly_canonical(fs::path(argv0)).parent_path();
        }
    } catch (...) {
    }
    return fs::current_path();
}

std::vector<fs::path> candidate_bases(const fs::path& exe_dir) {
    std::vector<fs::path> bases;
    auto push_unique = [&](const fs::path& p) {
        std::error_code ec;
        fs::path norm = fs::weakly_canonical(p, ec);
        if (ec) norm = p;
        for (const auto& existing : bases) {
            if (existing == norm) return;
        }
        bases.push_back(norm);
    };

    push_unique(exe_dir);
#if defined(__APPLE__)
    // Inside Foo.app/Contents/MacOS -> check Contents/Resources and directory containing Foo.app
    if (exe_dir.filename() == "MacOS" && exe_dir.parent_path().filename() == "Contents") {
        push_unique(exe_dir.parent_path() / "Resources");
        push_unique(exe_dir.parent_path().parent_path().parent_path());
    }
#endif
    push_unique(fs::current_path());
    if (fs::current_path().has_parent_path()) {
        push_unique(fs::current_path().parent_path());
    }
    return bases;
}

std::string find_default_data_dir(const std::vector<fs::path>& bases) {
    for (const auto& base : bases) {
        std::error_code ec;
        fs::path d = base / "data";
        if (fs::is_directory(d, ec)) {
            return d.string();
        }
    }
    return (fs::current_path() / "data").string();
}

std::string find_default_web_dir(const std::vector<fs::path>& bases) {
    const std::vector<fs::path> rels = {
        fs::path("web") / "dist",
        fs::path("web"),
        fs::path("dist")
    };
    for (const auto& base : bases) {
        for (const auto& rel : rels) {
            std::error_code ec;
            fs::path candidate = base / rel;
            if (fs::is_regular_file(candidate / "index.html", ec)) {
                return candidate.string();
            }
        }
    }
    return (fs::current_path() / "web" / "dist").string();
}

std::string find_default_pack_path(const std::vector<fs::path>& bases) {
    for (const auto& base : bases) {
        for (const auto& sub : {base / "packs", base}) {
            std::error_code ec;
            if (!fs::is_directory(sub, ec)) continue;
            std::vector<fs::path> found;
            for (const auto& entry : fs::directory_iterator(sub, ec)) {
                if (entry.is_regular_file(ec) && entry.path().extension() == ".pqs") {
                    found.push_back(entry.path());
                }
            }
            if (!found.empty()) {
                std::sort(found.begin(), found.end());
                return found.front().string();
            }
        }
    }
    return "";
}

bool read_file_to_string(const fs::path& p, std::string& out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

std::string escape_closing_script(const std::string& js) {
    std::string out;
    out.reserve(js.size() + 64);
    for (size_t i = 0; i < js.size(); ++i) {
        if (js[i] == '<' && i + 8 <= js.size()) {
            std::string slice = js.substr(i, 8);
            std::string lower = slice;
            for (char& c : lower) {
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            }
            if (lower == "</script") {
                out += "<\\/script";
                i += 7;
                continue;
            }
        }
        out.push_back(js[i]);
    }
    return out;
}

fs::path resolve_web_asset(const fs::path& web_dir, const std::string& url) {
    if (url.empty()) return {};
    if (url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0 || url.rfind("//", 0) == 0) {
        return {};
    }
    std::string rel = url;
    auto q = rel.find_first_of("?#");
    if (q != std::string::npos) rel = rel.substr(0, q);
    while (!rel.empty() && rel.front() == '/') rel.erase(rel.begin());
    if (rel.rfind("./", 0) == 0) rel = rel.substr(2);
    fs::path p = web_dir / rel;
    std::error_code ec;
    if (fs::is_regular_file(p, ec)) return p;
    return {};
}

// Inline local <link rel="stylesheet" href="..."> and <script ... src="..."></script>
// into a single self-contained HTML document so the desktop app needs no HTTP server
// and hits zero file:// CORS restrictions in WKWebView / WebView2 / WebKitGTK.
bool load_and_inline_web_ui(const fs::path& web_dir, std::string& out_html, std::string& out_err) {
    fs::path index_path = web_dir / "index.html";
    std::string html;
    if (!read_file_to_string(index_path, html)) {
        out_err = "Web UI bundle not found at " + index_path.string() +
                  " (build web/ first or pass --web <dist>)";
        return false;
    }

    // Inline stylesheets
    {
        static const std::regex link_re(
            R"(<link\b[^>]*\brel=["']stylesheet["'][^>]*\bhref=["']([^"']+)["'][^>]*>|<link\b[^>]*\bhref=["']([^"']+)["'][^>]*\brel=["']stylesheet["'][^>]*>)",
            std::regex::icase);
        std::string result;
        auto begin = std::sregex_iterator(html.begin(), html.end(), link_re);
        auto end = std::sregex_iterator();
        size_t last_pos = 0;
        for (auto it = begin; it != end; ++it) {
            const auto& m = *it;
            result.append(html, last_pos, static_cast<size_t>(m.position()) - last_pos);
            std::string href = m[1].matched ? m[1].str() : m[2].str();
            fs::path asset = resolve_web_asset(web_dir, href);
            std::string css;
            if (!asset.empty() && read_file_to_string(asset, css)) {
                result += "<style>\n" + css + "\n</style>";
            } else {
                result += m.str();
            }
            last_pos = static_cast<size_t>(m.position() + m.length());
        }
        result.append(html, last_pos, std::string::npos);
        html = std::move(result);
    }

    // Inline scripts
    {
        static const std::regex script_re(
            R"(<script\b([^>]*)\bsrc=["']([^"']+)["']([^>]*)>\s*</script>)",
            std::regex::icase);
        std::string result;
        auto begin = std::sregex_iterator(html.begin(), html.end(), script_re);
        auto end = std::sregex_iterator();
        size_t last_pos = 0;
        for (auto it = begin; it != end; ++it) {
            const auto& m = *it;
            result.append(html, last_pos, static_cast<size_t>(m.position()) - last_pos);
            std::string attrs = m[1].str() + " " + m[3].str();
            std::string src = m[2].str();
            fs::path asset = resolve_web_asset(web_dir, src);
            std::string js;
            if (!asset.empty() && read_file_to_string(asset, js)) {
                bool is_module = (attrs.find("module") != std::string::npos);
                result += is_module ? "<script type=\"module\">\n" : "<script>\n";
                result += escape_closing_script(js);
                result += "\n</script>";
            } else {
                result += m.str();
            }
            last_pos = static_cast<size_t>(m.position() + m.length());
        }
        result.append(html, last_pos, std::string::npos);
        html = std::move(result);
    }

    out_html = std::move(html);
    return true;
}

bool unlock_engine(EngineState& state,
                   const std::string& pack_path,
                   const std::string& data_dir,
                   const std::string& passphrase,
                   std::string& err_out) {
    if (pack_path.empty()) {
        err_out = "No signal pack specified. Pass --pack <file.pqs> or enter a pack path.";
        return false;
    }
    if (data_dir.empty()) {
        err_out = "No data directory specified. Pass --data <dir> or enter a data directory.";
        return false;
    }
    try {
        pq::Pack pack = pq::load_pack(pack_path, passphrase);
        pq::Dataset ds = pq::load_dataset(data_dir, pack.target);
        pq::EvaluatedPack eval = pq::evaluate_signals(ds, pack);

        std::lock_guard<std::mutex> lock(state.mu);
        state.pack = std::move(pack);
        state.ds = std::move(ds);
        state.eval = std::move(eval);
        state.pack_path = pack_path;
        state.data_dir = data_dir;
        state.unlocked = true;
        pq::set_default_context(&state.ds, &state.pack, &state.eval);
        return true;
    } catch (const std::exception& e) {
        err_out = e.what();
        return false;
    }
}

std::string build_unlock_html() {
    return R"HTML(<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8" />
<meta name="viewport" content="width=device-width, initial-scale=1.0" />
<title>OmniTrade — Unlock Signal Pack</title>
<style>
  :root {
    color-scheme: dark;
    --bg: #0b0e13;
    --panel: #121720;
    --border: #232c3b;
    --border-focus: #4f8cff;
    --text: #e6edf3;
    --muted: #8b96a8;
    --accent: #3b82f6;
    --accent-hover: #2563eb;
    --danger: #f87171;
    --danger-bg: rgba(248, 113, 113, 0.1);
  }
  * { box-sizing: border-box; }
  html, body {
    margin: 0;
    padding: 0;
    height: 100%;
    background: radial-gradient(circle at 50% 0%, #151c28 0%, var(--bg) 65%);
    color: var(--text);
    font-family: -apple-system, BlinkMacSystemFont, "SF Pro Text", "Segoe UI", Roboto, sans-serif;
    -webkit-font-smoothing: antialiased;
    user-select: none;
  }
  .wrap {
    min-height: 100%;
    display: flex;
    align-items: center;
    justify-content: center;
    padding: 24px;
  }
  .card {
    width: 100%;
    max-width: 440px;
    background: var(--panel);
    border: 1px solid var(--border);
    border-radius: 14px;
    padding: 28px 28px 24px;
    box-shadow: 0 24px 64px rgba(0, 0, 0, 0.55);
  }
  .brand {
    display: flex;
    align-items: center;
    gap: 10px;
    margin-bottom: 6px;
  }
  .badge {
    width: 30px;
    height: 30px;
    border-radius: 8px;
    background: linear-gradient(135deg, #2563eb, #06b6d4);
    display: flex;
    align-items: center;
    justify-content: center;
    font-weight: 700;
    font-size: 13px;
    letter-spacing: 0.04em;
    color: #fff;
  }
  h1 {
    margin: 0;
    font-size: 18px;
    font-weight: 600;
    letter-spacing: -0.01em;
  }
  .subtitle {
    margin: 0 0 20px;
    font-size: 13px;
    color: var(--muted);
    line-height: 1.45;
  }
  .field {
    margin-bottom: 14px;
  }
  label {
    display: block;
    font-size: 11px;
    font-weight: 600;
    text-transform: uppercase;
    letter-spacing: 0.06em;
    color: var(--muted);
    margin-bottom: 6px;
  }
  input {
    width: 100%;
    padding: 10px 12px;
    border-radius: 8px;
    border: 1px solid var(--border);
    background: #0d1118;
    color: var(--text);
    font-size: 13px;
    font-family: inherit;
    outline: none;
    transition: border-color 0.15s ease, box-shadow 0.15s ease;
  }
  input.mono {
    font-family: ui-monospace, SFMono-Regular, Menlo, Consolas, monospace;
    font-size: 12px;
  }
  input:focus {
    border-color: var(--border-focus);
    box-shadow: 0 0 0 3px rgba(79, 140, 255, 0.16);
  }
  .err {
    display: none;
    margin: 12px 0 0;
    padding: 10px 12px;
    border-radius: 8px;
    border: 1px solid rgba(248, 113, 113, 0.35);
    background: var(--danger-bg);
    color: var(--danger);
    font-size: 12.5px;
    line-height: 1.4;
    user-select: text;
    word-break: break-word;
  }
  .err.visible { display: block; }
  button {
    width: 100%;
    margin-top: 16px;
    padding: 10px 14px;
    border: none;
    border-radius: 8px;
    background: var(--accent);
    color: #fff;
    font-size: 13.5px;
    font-weight: 600;
    cursor: pointer;
    transition: background 0.15s ease, opacity 0.15s ease;
  }
  button:hover:not(:disabled) { background: var(--accent-hover); }
  button:disabled { opacity: 0.6; cursor: default; }
  .foot {
    margin-top: 16px;
    font-size: 11.5px;
    color: var(--muted);
    text-align: center;
  }
</style>
</head>
<body>
  <div class="wrap">
    <form class="card" id="unlockForm">
      <div class="brand">
        <div class="badge">OT</div>
        <h1>OmniTrade</h1>
      </div>
      <p class="subtitle">Decrypt your local signal pack in memory. Plaintext definitions never touch disk and no network port is opened.</p>

      <div class="field">
        <label for="packInput">Signal Pack (.pqs)</label>
        <input id="packInput" class="mono" type="text" autocomplete="off" spellcheck="false" />
      </div>

      <div class="field">
        <label for="dataInput">Data Directory</label>
        <input id="dataInput" class="mono" type="text" autocomplete="off" spellcheck="false" />
      </div>

      <div class="field">
        <label for="passInput">Passphrase</label>
        <input id="passInput" type="password" placeholder="Enter pack passphrase" autocomplete="current-password" autofocus />
      </div>

      <div id="errBox" class="err" role="alert"></div>

      <button id="submitBtn" type="submit">Unlock &amp; Load</button>

      <div class="foot">In-process C++17 engine &middot; libsodium Argon2id + XChaCha20-Poly1305</div>
    </form>
  </div>

  <script>
    (function () {
      var form = document.getElementById("unlockForm");
      var packInput = document.getElementById("packInput");
      var dataInput = document.getElementById("dataInput");
      var passInput = document.getElementById("passInput");
      var errBox = document.getElementById("errBox");
      var submitBtn = document.getElementById("submitBtn");

      function showError(msg) {
        if (msg) {
          errBox.textContent = msg;
          errBox.classList.add("visible");
        } else {
          errBox.textContent = "";
          errBox.classList.remove("visible");
        }
      }

      if (typeof window.pqUnlockMeta === "function") {
        window.pqUnlockMeta().then(function (meta) {
          if (meta && meta.pack_path) packInput.value = meta.pack_path;
          if (meta && meta.data_dir) dataInput.value = meta.data_dir;
          if (meta && meta.error) showError(meta.error);
          passInput.focus();
        }).catch(function () {});
      }

      form.addEventListener("submit", function (ev) {
        ev.preventDefault();
        showError("");
        var pass = passInput.value;
        if (!pass) {
          showError("Please enter the signal pack passphrase.");
          passInput.focus();
          return;
        }
        submitBtn.disabled = true;
        submitBtn.textContent = "Decrypting\u2026";
        window.pqUnlock(pass, packInput.value.trim(), dataInput.value.trim())
          .then(function (res) {
            if (!res || !res.ok) {
              showError((res && res.error) ? res.error : "Failed to unlock signal pack.");
              submitBtn.disabled = false;
              submitBtn.textContent = "Unlock & Load";
              passInput.select();
              passInput.focus();
            }
          })
          .catch(function (err) {
            showError(err && err.message ? err.message : String(err));
            submitBtn.disabled = false;
            submitBtn.textContent = "Unlock & Load";
          });
      });
    })();
  </script>
</body>
</html>)HTML";
}

void print_usage() {
    std::cout
        << "OmniTrade Desktop (" << pq::PQ_VERSION << ")\n"
        << "Usage: OmniTrade [options]\n"
        << "  --data <dir>       Data directory containing prices/ and series/ (default: <app>/data or ./data)\n"
        << "  --pack <file.pqs>  Encrypted signal pack file (default: first .pqs in <app>/packs or ./packs)\n"
        << "  --web <dist>       Built web UI dist directory (default: <app>/web/dist or ./web/dist)\n"
        << "  --keyfile <file>   Optional passphrase file (else PQ_PASSPHRASE env, else unlock UI)\n"
        << "  --view <name>      Optional initial view (e.g. today, settings)\n"
        << "  --debug            Enable webview developer tools\n"
        << "  -h, --help         Show this help\n";
}

bool parse_args(int argc, char** argv, AppConfig& cfg, bool& want_help) {
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "-h" || a == "--help") {
            want_help = true;
            return true;
        } else if (a == "--data" && i + 1 < argc) {
            cfg.data_dir = argv[++i];
        } else if (a == "--pack" && i + 1 < argc) {
            cfg.pack_path = argv[++i];
        } else if (a == "--web" && i + 1 < argc) {
            cfg.web_dir = argv[++i];
        } else if (a == "--keyfile" && i + 1 < argc) {
            cfg.keyfile = argv[++i];
        } else if (a == "--screenshot" && i + 1 < argc) {
            cfg.screenshot_path = argv[++i];
        } else if (a == "--view" && i + 1 < argc) {
            cfg.initial_view = argv[++i];
        } else if (a == "--debug") {
            cfg.debug = true;
        } else if (a.rfind("-psn_", 0) == 0) {
            // macOS LaunchServices process serial number argument — ignore.
            continue;
        } else {
            std::cerr << "Unknown or incomplete argument: " << a << "\n";
            return false;
        }
    }
    return true;
}

} // namespace

int main(int argc, char** argv) {
    AppConfig cfg;
    bool want_help = false;
    if (!parse_args(argc, argv, cfg, want_help)) {
        print_usage();
        return 2;
    }
    if (want_help) {
        print_usage();
        return 0;
    }

    pq::init_crypto();

    fs::path exe_dir = get_executable_dir(argc > 0 ? argv[0] : nullptr);
    auto bases = candidate_bases(exe_dir);
    if (cfg.data_dir.empty()) cfg.data_dir = find_default_data_dir(bases);
    if (cfg.web_dir.empty()) cfg.web_dir = find_default_web_dir(bases);
    if (cfg.pack_path.empty()) cfg.pack_path = find_default_pack_path(bases);

    std::string ui_html;
    std::string ui_err;
    if (!load_and_inline_web_ui(cfg.web_dir, ui_html, ui_err)) {
        std::cerr << "Error: " << ui_err << "\n";
        return 1;
    }

    EngineState state;
    state.pack_path = cfg.pack_path;
    state.data_dir = cfg.data_dir;

    // Attempt non-interactive unlock if PQ_PASSPHRASE or --keyfile is provided.
    bool has_env_pass = (std::getenv("PQ_PASSPHRASE") != nullptr && std::getenv("PQ_PASSPHRASE")[0] != '\0');
    if (has_env_pass || !cfg.keyfile.empty()) {
        std::string pass;
        SecretGuard guard{pass};
        try {
            pass = pq::resolve_passphrase(cfg.keyfile, /*allow_prompt=*/false);
            std::string unlock_err;
            if (!unlock_engine(state, cfg.pack_path, cfg.data_dir, pass, unlock_err)) {
                state.initial_error = unlock_err;
                std::cerr << "Startup unlock failed: " << unlock_err << "\n";
            }
        } catch (const std::exception& e) {
            state.initial_error = e.what();
            std::cerr << "Passphrase resolution failed: " << e.what() << "\n";
        }
    }

    try {
        webview::webview w(cfg.debug, nullptr);
        w.set_title("OmniTrade");
        w.set_size(1360, 860, WEBVIEW_HINT_NONE);
        w.set_size(960, 620, WEBVIEW_HINT_MIN);

        // Bind in-process API bridge: window.pqApi(method, path, body) -> Promise<object>
        w.bind("pqApi", [&state](const std::string& req_json) -> std::string {
            try {
                auto args = json::parse(req_json);
                if (!args.is_array() || args.size() < 2) {
                    return json{{"error", "pqApi requires (method, path, [body])"}}.dump();
                }
                std::string method = args[0].is_string() ? args[0].get<std::string>() : "GET";
                std::string path = args[1].is_string() ? args[1].get<std::string>() : "";
                std::string body;
                if (args.size() >= 3 && !args[2].is_null()) {
                    body = args[2].is_string() ? args[2].get<std::string>() : args[2].dump();
                }

                std::lock_guard<std::mutex> lock(state.mu);
                if (!state.unlocked) {
                    if (method == "GET" && path == "/api/health") {
                        return json{{"ok", true}, {"version", pq::PQ_VERSION}, {"locked", true}}.dump();
                    }
                    return json{{"error", "pack is locked"}}.dump();
                }
                return pq::handle_api(method, path, body);
            } catch (const std::exception& e) {
                return json{{"error", e.what()}}.dump();
            }
        });

        // Unlock screen metadata helper
        w.bind("pqUnlockMeta", [&state](const std::string&) -> std::string {
            std::lock_guard<std::mutex> lock(state.mu);
            return json{
                {"pack_path", state.pack_path},
                {"data_dir", state.data_dir},
                {"error", state.initial_error}
            }.dump();
        });

        // Unlock handler called from the native-styled unlock screen
        w.bind("pqUnlock", [&state, &w, &ui_html](const std::string& req_json) -> std::string {
            std::string pass;
            SecretGuard guard{pass};
            try {
                auto args = json::parse(req_json);
                if (!args.is_array() || args.empty() || !args[0].is_string()) {
                    return json{{"ok", false}, {"error", "Missing passphrase"}}.dump();
                }
                pass = args[0].get<std::string>();
                std::string pack_path;
                std::string data_dir;
                {
                    std::lock_guard<std::mutex> lock(state.mu);
                    pack_path = state.pack_path;
                    data_dir = state.data_dir;
                }
                if (args.size() >= 2 && args[1].is_string() && !args[1].get<std::string>().empty()) {
                    pack_path = args[1].get<std::string>();
                }
                if (args.size() >= 3 && args[2].is_string() && !args[2].get<std::string>().empty()) {
                    data_dir = args[2].get<std::string>();
                }

                std::string err;
                if (!unlock_engine(state, pack_path, data_dir, pass, err)) {
                    return json{{"ok", false}, {"error", err}}.dump();
                }

                w.dispatch([&w, &ui_html]() {
                    w.set_html(ui_html);
                });
                return json{{"ok", true}}.dump();
            } catch (const std::exception& e) {
                return json{{"ok", false}, {"error", e.what()}}.dump();
            }
        });

        // Inject self-contained fetch() + update bridge for /api/* -> window.pqApi(...)
        w.init(pq_app::kWebBridgeJs);

        if (!cfg.initial_view.empty()) {
            std::string safe_view;
            for (char c : cfg.initial_view) {
                if (std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_') {
                    safe_view.push_back(c);
                }
            }
            if (!safe_view.empty()) {
                w.init("window.__pqInitialView = " + json(safe_view).dump() + ";");
            }
        }

        // Desktop updater (reuses pq::update from pq::engine)
        pq_app::update::DesktopUpdater updater(
            pq::PQ_VERSION,
            pq::update::current_executable_path());

        updater.set_callbacks(
            [&w](const pq_app::update::DesktopUpdateSnapshot& snap) {
                std::string payload = pq_app::update::snapshot_to_json(snap);
                w.dispatch([&w, payload]() {
                    w.eval("if (typeof window.__pqEmitUpdateState === 'function') { "
                           "window.__pqEmitUpdateState(" + payload + "); }");
                });
            },
            [&w]() {
                w.dispatch([&w]() {
                    w.terminate();
                });
            });

        // Bind /api-free desktop update bridge: window.pqUpdate(action, argJson) -> Promise<object>
        w.bind("pqUpdate", [&updater](const std::string& req_json) -> std::string {
            try {
                auto args = json::parse(req_json);
                if (!args.is_array() || args.empty() || !args[0].is_string()) {
                    return json{{"error", "pqUpdate requires (action, [arg])"}}.dump();
                }
                std::string action = args[0].get<std::string>();
                std::string arg_json;
                if (args.size() >= 2 && !args[1].is_null()) {
                    arg_json = args[1].is_string() ? args[1].get<std::string>() : args[1].dump();
                }
                return updater.handle_action(action, arg_json);
            } catch (const std::exception& e) {
                return json{{"error", e.what()}}.dump();
            }
        });

        updater.start_on_launch();

        if (state.unlocked) {
            w.set_html(ui_html);
        } else {
            w.set_html(build_unlock_html());
        }

#if defined(__APPLE__)
        int exit_code = 0;
        if (!cfg.screenshot_path.empty()) {
            auto widget_res = w.widget();
            if (widget_res.ok()) {
                pq_app::macos_schedule_snapshot(
                    widget_res.value(), cfg.screenshot_path, 2500,
                    [&w, &exit_code](bool ok) {
                        if (!ok) exit_code = 1;
                        w.terminate();
                    });
            }
        }
        w.run();
        updater.apply_staged_on_quit();
        return exit_code;
#else
        w.run();
        updater.apply_staged_on_quit();
#endif
    } catch (const webview::exception& e) {
        std::cerr << "Webview error: " << e.what() << "\n";
        return 1;
    }

    return 0;
}
