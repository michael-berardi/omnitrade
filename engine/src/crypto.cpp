#include "pq/engine.hpp"

#include <nlohmann/json.hpp>
#include <sodium.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <mutex>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <termios.h>
#include <unistd.h>
#endif

namespace pq {

namespace {

constexpr size_t CHUNK_SIZE = 65536; // 64 KiB plaintext per chunk
constexpr size_t HEADER_FIXED_SIZE =
    4 + 8 + 8 + crypto_pwhash_SALTBYTES + crypto_secretstream_xchacha20poly1305_HEADERBYTES;
constexpr const char* kPackErrMsg = "pack: wrong passphrase or corrupted file";

struct MemZeroGuard {
    void* ptr;
    size_t len;
    ~MemZeroGuard() {
        if (ptr && len > 0) {
            sodium_memzero(ptr, len);
        }
    }
};

struct StringZeroGuard {
    std::string& s;
    ~StringZeroGuard() {
        if (!s.empty()) {
            sodium_memzero(&s[0], s.size());
        }
    }
};

void write_u64_le(uint8_t* dst, uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        dst[i] = static_cast<uint8_t>((v >> (8 * i)) & 0xFFu);
    }
}

uint64_t read_u64_le(const uint8_t* src) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) {
        v |= static_cast<uint64_t>(src[i]) << (8 * i);
    }
    return v;
}

std::string trim_ws(std::string s) {
    auto is_ws = [](unsigned char c) {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n';
    };
    while (!s.empty() && is_ws(static_cast<unsigned char>(s.back()))) s.pop_back();
    size_t start = 0;
    while (start < s.size() && is_ws(static_cast<unsigned char>(s[start]))) ++start;
    if (start > 0) s.erase(0, start);
    return s;
}

} // namespace

void init_crypto() {
    static std::once_flag flag;
    std::call_once(flag, []() {
        if (sodium_init() < 0) {
            throw std::runtime_error("libsodium initialization failed");
        }
    });
}

std::string resolve_passphrase(const std::string& keyfile, bool allow_prompt) {
    if (const char* env = std::getenv("PQ_PASSPHRASE")) {
        if (env[0] != '\0') {
            return std::string(env);
        }
    }
    if (!keyfile.empty()) {
        std::ifstream f(keyfile, std::ios::binary);
        if (!f) {
            throw std::runtime_error("cannot open keyfile: " + keyfile);
        }
        std::string content((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        return trim_ws(std::move(content));
    }
    if (!allow_prompt) {
        throw std::runtime_error("passphrase required (set PQ_PASSPHRASE or --keyfile)");
    }

    std::cerr << "Passphrase: " << std::flush;
    std::string pass;
#ifdef _WIN32
    HANDLE hStdin = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0;
    bool restore = GetConsoleMode(hStdin, &mode) != 0;
    if (restore) {
        SetConsoleMode(hStdin, mode & ~ENABLE_ECHO_INPUT);
    }
    std::getline(std::cin, pass);
    if (restore) {
        SetConsoleMode(hStdin, mode);
    }
#else
    termios oldt{};
    bool restore = (isatty(STDIN_FILENO) != 0) && (tcgetattr(STDIN_FILENO, &oldt) == 0);
    if (restore) {
        termios newt = oldt;
        newt.c_lflag &= ~static_cast<tcflag_t>(ECHO);
        tcsetattr(STDIN_FILENO, TCSANOW, &newt);
    }
    std::getline(std::cin, pass);
    if (restore) {
        tcsetattr(STDIN_FILENO, TCSANOW, &oldt);
    }
#endif
    std::cerr << "\n";
    return trim_ws(std::move(pass));
}

void encrypt_bytes(const void* data, size_t len, const std::string& out_path,
                   const std::string& passphrase, const std::string& magic,
                   uint64_t opslim, uint64_t memlim) {
    init_crypto();
    if (magic.size() != 4) {
        throw std::invalid_argument("magic must be exactly 4 bytes");
    }
    if (opslim == 0) opslim = crypto_pwhash_OPSLIMIT_MODERATE;
    if (memlim == 0) memlim = crypto_pwhash_MEMLIMIT_MODERATE;

    std::array<uint8_t, crypto_pwhash_SALTBYTES> salt{};
    randombytes_buf(salt.data(), salt.size());

    std::array<uint8_t, crypto_secretstream_xchacha20poly1305_KEYBYTES> key{};
    MemZeroGuard key_guard{key.data(), key.size()};

    if (crypto_pwhash(key.data(), key.size(),
                      passphrase.data(), passphrase.size(),
                      salt.data(),
                      static_cast<unsigned long long>(opslim),
                      static_cast<size_t>(memlim),
                      crypto_pwhash_ALG_ARGON2ID13) != 0) {
        throw std::runtime_error("Argon2id key derivation failed");
    }

    crypto_secretstream_xchacha20poly1305_state state{};
    MemZeroGuard state_guard{&state, sizeof(state)};
    std::array<uint8_t, crypto_secretstream_xchacha20poly1305_HEADERBYTES> stream_header{};

    if (crypto_secretstream_xchacha20poly1305_init_push(&state, stream_header.data(), key.data()) != 0) {
        throw std::runtime_error("secretstream init_push failed");
    }

    std::ofstream out(out_path, std::ios::binary | std::ios::trunc);
    if (!out) {
        throw std::runtime_error("cannot open output file: " + out_path);
    }

    uint8_t fixed_hdr[HEADER_FIXED_SIZE];
    std::memcpy(fixed_hdr, magic.data(), 4);
    write_u64_le(fixed_hdr + 4, opslim);
    write_u64_le(fixed_hdr + 12, memlim);
    std::memcpy(fixed_hdr + 20, salt.data(), salt.size());
    std::memcpy(fixed_hdr + 20 + salt.size(), stream_header.data(), stream_header.size());

    out.write(reinterpret_cast<const char*>(fixed_hdr), static_cast<std::streamsize>(HEADER_FIXED_SIZE));

    const auto* src = static_cast<const uint8_t*>(data);
    std::vector<uint8_t> cipher_buf(CHUNK_SIZE + crypto_secretstream_xchacha20poly1305_ABYTES);

    size_t offset = 0;
    do {
        size_t chunk_len = std::min(CHUNK_SIZE, len - offset);
        bool is_final = (offset + chunk_len >= len);
        uint8_t tag = is_final ? crypto_secretstream_xchacha20poly1305_TAG_FINAL
                               : crypto_secretstream_xchacha20poly1305_TAG_MESSAGE;

        unsigned long long clen = 0;
        if (crypto_secretstream_xchacha20poly1305_push(
                &state,
                cipher_buf.data(), &clen,
                src ? (src + offset) : nullptr, chunk_len,
                nullptr, 0, tag) != 0) {
            throw std::runtime_error("secretstream push failed");
        }
        out.write(reinterpret_cast<const char*>(cipher_buf.data()), static_cast<std::streamsize>(clen));
        offset += chunk_len;
    } while (offset < len);

    if (!out) {
        throw std::runtime_error("write error on: " + out_path);
    }
}

std::string decrypt_bytes(const std::string& in_path, const std::string& passphrase,
                          const std::string& expected_magic) {
    init_crypto();
    if (expected_magic.size() != 4) {
        throw std::invalid_argument("expected_magic must be exactly 4 bytes");
    }

    std::ifstream in(in_path, std::ios::binary | std::ios::ate);
    if (!in) {
        throw PackError(kPackErrMsg);
    }
    std::streamsize fsize = in.tellg();
    if (fsize < static_cast<std::streamsize>(HEADER_FIXED_SIZE + crypto_secretstream_xchacha20poly1305_ABYTES)) {
        throw PackError(kPackErrMsg);
    }
    in.seekg(0, std::ios::beg);

    std::vector<uint8_t> raw(static_cast<size_t>(fsize));
    if (!in.read(reinterpret_cast<char*>(raw.data()), fsize)) {
        throw PackError(kPackErrMsg);
    }

    if (std::memcmp(raw.data(), expected_magic.data(), 4) != 0) {
        throw PackError(kPackErrMsg);
    }

    uint64_t opslim = read_u64_le(raw.data() + 4);
    uint64_t memlim = read_u64_le(raw.data() + 12);

    // Guard against corrupted header parameters causing OOM or invalid Argon2id args
    constexpr uint64_t MAX_SAFE_MEMLIM = 2ULL * 1024ULL * 1024ULL * 1024ULL; // 2 GiB
    if (opslim < crypto_pwhash_OPSLIMIT_MIN || opslim > crypto_pwhash_OPSLIMIT_MAX ||
        memlim < crypto_pwhash_MEMLIMIT_MIN || memlim > MAX_SAFE_MEMLIM) {
        throw PackError(kPackErrMsg);
    }

    const uint8_t* salt = raw.data() + 20;
    const uint8_t* stream_header = raw.data() + 20 + crypto_pwhash_SALTBYTES;

    std::array<uint8_t, crypto_secretstream_xchacha20poly1305_KEYBYTES> key{};
    MemZeroGuard key_guard{key.data(), key.size()};

    if (crypto_pwhash(key.data(), key.size(),
                      passphrase.data(), passphrase.size(),
                      salt,
                      static_cast<unsigned long long>(opslim),
                      static_cast<size_t>(memlim),
                      crypto_pwhash_ALG_ARGON2ID13) != 0) {
        throw PackError(kPackErrMsg);
    }

    crypto_secretstream_xchacha20poly1305_state state{};
    MemZeroGuard state_guard{&state, sizeof(state)};

    if (crypto_secretstream_xchacha20poly1305_init_pull(&state, stream_header, key.data()) != 0) {
        throw PackError(kPackErrMsg);
    }

    const size_t max_cipher_chunk = CHUNK_SIZE + crypto_secretstream_xchacha20poly1305_ABYTES;
    std::vector<uint8_t> plain_buf(CHUNK_SIZE);
    MemZeroGuard plain_buf_guard{plain_buf.data(), plain_buf.size()};

    std::string plaintext;
    size_t pos = HEADER_FIXED_SIZE;
    bool seen_final = false;

    while (pos < raw.size()) {
        if (seen_final) {
            // Trailing data after TAG_FINAL -> corrupted
            if (!plaintext.empty()) sodium_memzero(&plaintext[0], plaintext.size());
            throw PackError(kPackErrMsg);
        }
        size_t clen = std::min(max_cipher_chunk, raw.size() - pos);
        if (clen < crypto_secretstream_xchacha20poly1305_ABYTES) {
            if (!plaintext.empty()) sodium_memzero(&plaintext[0], plaintext.size());
            throw PackError(kPackErrMsg);
        }
        unsigned long long mlen = 0;
        uint8_t tag = 0;
        if (crypto_secretstream_xchacha20poly1305_pull(
                &state,
                plain_buf.data(), &mlen, &tag,
                raw.data() + pos, clen,
                nullptr, 0) != 0) {
            if (!plaintext.empty()) sodium_memzero(&plaintext[0], plaintext.size());
            throw PackError(kPackErrMsg);
        }
        plaintext.append(reinterpret_cast<const char*>(plain_buf.data()), static_cast<size_t>(mlen));
        pos += clen;
        if (tag == crypto_secretstream_xchacha20poly1305_TAG_FINAL) {
            seen_final = true;
        }
    }

    if (!seen_final) {
        if (!plaintext.empty()) sodium_memzero(&plaintext[0], plaintext.size());
        throw PackError(kPackErrMsg);
    }

    return plaintext;
}

void encrypt_pack(const std::string& json_in_path, const std::string& out_path,
                  const std::string& passphrase, const std::string& magic,
                  uint64_t opslim, uint64_t memlim) {
    std::ifstream in(json_in_path, std::ios::binary);
    if (!in) {
        throw std::runtime_error("cannot open input file: " + json_in_path);
    }
    std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    StringZeroGuard guard{content};

    // Validate JSON before encrypting
    try {
        auto parsed = nlohmann::json::parse(content);
        if (magic == "PQS1") {
            (void)parse_pack_json(content);
        }
    } catch (const std::exception& e) {
        throw std::runtime_error(std::string("invalid JSON in ") + json_in_path + ": " + e.what());
    }

    encrypt_bytes(content.data(), content.size(), out_path, passphrase, magic, opslim, memlim);
}

Pack parse_pack_json(const std::string& json_str) {
    auto j = nlohmann::json::parse(json_str);
    Pack p;
    p.version = j.value("version", 1);
    p.name = j.value("name", "unnamed");
    if (!j.contains("target") || !j["target"].is_string() || j["target"].get<std::string>().empty())
        throw std::runtime_error("pack: missing required field 'target' (the price symbol signals are traded against)");
    p.target = j["target"].get<std::string>();
    p.zwindow = j.value("zwindow", 252);
    p.trials = j.value("trials", 0);

    if (j.contains("signals") && j["signals"].is_array()) {
        for (const auto& s : j["signals"]) {
            SignalDef def;
            def.id = s.at("id").get<std::string>();
            def.name = s.value("name", def.id);
            def.family = s.value("family", "general");
            def.sign = s.value("sign", 1.0);
            def.expr_json = s.at("expr").dump();
            def.weight = s.value("weight", 1.0);

            if (s.contains("rule") && s["rule"].is_object()) {
                const auto& r = s["rule"];
                def.rule.type = r.value("type", "linear");
                def.rule.cap = r.value("cap", 2.0);
                def.rule.enter = r.value("enter", 1.0);
                def.rule.exit = r.value("exit", 0.0);
                def.rule.allow_short = r.value("short", false);
                def.rule.win = r.value("win", p.zwindow);
                def.rule.hi = r.value("hi", 0.8);
                def.rule.lo = r.value("lo", 0.2);
            }
            p.signals.push_back(std::move(def));
        }
    }
    return p;
}

Pack load_pack(const std::string& path, const std::string& passphrase) {
    std::string plaintext = decrypt_bytes(path, passphrase, "PQS1");
    StringZeroGuard zero_guard{plaintext};
    return parse_pack_json(plaintext);
}

} // namespace pq
