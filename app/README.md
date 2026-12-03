# OmniTrade Desktop App (`OmniTrade`)

Cross-platform native C++17 desktop host for OmniTrade. Links `pq::engine` in-process and renders the `web/dist` interface inside the OS native webview via the vendored MIT [`webview/webview`](third_party/VENDORED.md) library:

- **macOS:** `WKWebView` (`OmniTrade.app` bundle)
- **Windows:** Edge WebView2 (`OmniTrade.exe`)
- **Linux:** WebKitGTK (`webkit2gtk-4.1` or `webkit2gtk-4.0`)

**Zero network ports:** The desktop app never binds a socket or starts an HTTP server. Local `web/dist` stylesheets and ES modules are inlined into the document passed to `webview::set_html`, and all `/api/*` calls execute directly in-process via `pq::handle_api`.

---

## Usage

```bash
OmniTrade [--data <dir>] [--pack <file.pqs>] [--web <dist>] [--keyfile <file>] [--debug]
```

### Sensible path defaults

When flags are omitted, `OmniTrade` searches in order:
1. Next to the executable (and on macOS, inside `OmniTrade.app/Contents/Resources` and alongside `OmniTrade.app`)
2. Current working directory (`.`)
3. Parent of the current working directory (`..`, useful when launching from `build/`)

Defaults resolved from those bases:
- `--data`: first existing `data/` directory (fallback `./data`)
- `--web`: first existing `web/dist/index.html`, `web/index.html`, or `dist/index.html`
- `--pack`: first `*.pqs` file in `packs/` or the base directory

### Unlock flow

1. If `PQ_PASSPHRASE` is set in the environment (or `--keyfile <path>` is passed), `OmniTrade` decrypts the pack in memory via `pq::load_pack`, evaluates signals, and loads the main dashboard immediately.
2. Otherwise (or if startup decryption fails), `OmniTrade` renders a native-styled in-webview unlock screen prompting for the pack passphrase (with editable pack and data paths). Passphrase buffers are zeroed via `sodium_memzero` immediately after decryption.

---

## Building

From the repository root (`PQ_BUILD_APP` defaults to `ON` when `app/CMakeLists.txt` is present):

### macOS (Apple Clang + Homebrew libsodium)

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target OmniTrade -j
# Output bundle:
#   build/app/OmniTrade.app/Contents/MacOS/OmniTrade
```

Links `-framework WebKit` and `-framework Cocoa` automatically.

### Linux (WebKitGTK 4.1 or 4.0)

Install development packages (Debian/Ubuntu example):

```bash
sudo apt-get install -y libsodium-dev pkg-config libwebkit2gtk-4.1-dev
# (or libwebkit2gtk-4.0-dev on older distros)
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target OmniTrade -j
```

CMake uses `pkg-config` to locate `webkit2gtk-4.1` and falls back to `webkit2gtk-4.0`.

### Windows (MSVC + WebView2 SDK)

`app/CMakeLists.txt` supports both **vcpkg** and **NuGet** for the Microsoft Edge WebView2 SDK:

#### Option A: vcpkg (recommended)
```powershell
vcpkg install libsodium webview2
cmake -S . -B build `
  -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" `
  -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --target OmniTrade
```

#### Option B: NuGet (`Microsoft.Web.WebView2`)
```powershell
nuget install Microsoft.Web.WebView2 -OutputDirectory packages
$wv2 = (Get-ChildItem packages\Microsoft.Web.WebView2.* | Select-Object -First 1).FullName
cmake -S . -B build `
  -DWEBVIEW2_ROOT="$wv2" `
  -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --target OmniTrade
```

You can also pass `-DWEBVIEW2_INCLUDE_DIR=<include>` and `-DWEBVIEW2_LIB_DIR=<lib>` directly if your WebView2 SDK is installed elsewhere.

---

## Web integration

The desktop host exposes an in-process binding on `window`:

```ts
declare global {
  interface Window {
    pqApi?: (method: string, path: string, body?: string) => Promise<unknown>;
  }
}
```

### Automatic bridge (zero web UI changes required)

`app/web-bridge.js` is embedded at build time and injected into every document via `webview::init()`. It monkeypatches `window.fetch` for any `/api/*` request when `window.pqApi` is present, returning a standard `Response` object with `Content-Type: application/json` and full `AbortSignal` support. Existing `fetch("/api/...")` calls in `web/src/api.ts` work unmodified.

### Optional direct shim for the web UI

If the web UI prefers to call `window.pqApi` directly without relying on the `window.fetch` monkeypatch, use this helper in `web/src/api.ts`:

```ts
async function apiRequest<T>(
  method: "GET" | "POST",
  path: string,
  body?: unknown,
  signal?: AbortSignal
): Promise<T> {
  if (typeof window !== "undefined" && typeof window.pqApi === "function") {
    if (signal?.aborted) {
      throw new DOMException("The operation was aborted.", "AbortError");
    }
    const payload = body === undefined ? "" : JSON.stringify(body);
    const data = (await window.pqApi(method, path, payload)) as T & { error?: string };
    if (data && typeof data === "object" && typeof data.error === "string") {
      throw new Error(data.error);
    }
    return data;
  }

  const res = await fetch(path, {
    method,
    headers: body === undefined ? undefined : { "Content-Type": "application/json" },
    body: body === undefined ? undefined : JSON.stringify(body),
    signal,
  });
  if (!res.ok) throw new Error(`${method} ${path} failed (${res.status})`);
  return (await res.json()) as T;
}
```
