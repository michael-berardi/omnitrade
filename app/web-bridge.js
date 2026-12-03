// OmniTrade desktop bridge — injected via webview::init().
// Intercepts window.fetch() for /api/* requests and routes them in-process
// through window.pqApi(method, path, body) without opening any network port.
(function () {
  "use strict";

  if (window.__pqFetchBridgeInstalled) return;
  window.__pqFetchBridgeInstalled = true;

  var nativeFetch = typeof window.fetch === "function" ? window.fetch.bind(window) : null;

  function extractPath(input) {
    var raw = "";
    if (typeof input === "string") {
      raw = input;
    } else if (input && typeof input.url === "string") {
      raw = input.url;
    } else if (input && typeof input.toString === "function") {
      raw = String(input);
    }
    if (!raw) return null;
    if (raw.indexOf("/api/") === 0 || raw === "/api") {
      return raw;
    }
    try {
      var parsed = new URL(raw, window.location && window.location.origin !== "null" ? window.location.origin : "http://localhost");
      if (parsed.pathname.indexOf("/api/") === 0 || parsed.pathname === "/api") {
        return parsed.pathname + parsed.search;
      }
    } catch (_) {
      // ignore unparseable URLs
    }
    return null;
  }

  function makeAbortError() {
    if (typeof DOMException === "function") {
      return new DOMException("The operation was aborted.", "AbortError");
    }
    var err = new Error("The operation was aborted.");
    err.name = "AbortError";
    return err;
  }

  function makeJsonResponse(payload) {
    var text = typeof payload === "string" ? payload : JSON.stringify(payload);
    var status = 200;
    if (payload && typeof payload === "object" && typeof payload.error === "string") {
      if (payload.error === "not found" || payload.error === "signal not found") {
        status = 404;
      } else {
        status = 400;
      }
    }
    if (typeof Response === "function") {
      return new Response(text, {
        status: status,
        statusText: status === 200 ? "OK" : status === 404 ? "Not Found" : "Bad Request",
        headers: { "Content-Type": "application/json" }
      });
    }
    return {
      ok: status >= 200 && status < 300,
      status: status,
      statusText: status === 200 ? "OK" : "Error",
      headers: { get: function (k) { return String(k).toLowerCase() === "content-type" ? "application/json" : null; } },
      text: function () { return Promise.resolve(text); },
      json: function () { return Promise.resolve(typeof payload === "string" ? JSON.parse(payload) : payload); }
    };
  }

  window.fetch = function pqDesktopFetch(input, init) {
    var apiPath = extractPath(input);
    if (!apiPath || typeof window.pqApi !== "function") {
      if (nativeFetch) return nativeFetch(input, init);
      return Promise.reject(new Error("Network fetch unavailable in offline desktop mode"));
    }

    var opts = init || {};
    var signal = opts.signal || (input && typeof input === "object" ? input.signal : undefined);
    if (signal && signal.aborted) {
      return Promise.reject(makeAbortError());
    }

    var method = (opts.method || (input && typeof input === "object" && input.method) || "GET").toUpperCase();
    var body = "";
    if (opts.body !== undefined && opts.body !== null) {
      body = typeof opts.body === "string" ? opts.body : String(opts.body);
    }

    return new Promise(function (resolve, reject) {
      var settled = false;
      function onAbort() {
        if (settled) return;
        settled = true;
        reject(makeAbortError());
      }
      if (signal && typeof signal.addEventListener === "function") {
        signal.addEventListener("abort", onAbort, { once: true });
      }

      Promise.resolve()
        .then(function () {
          return window.pqApi(method, apiPath, body);
        })
        .then(function (result) {
          if (settled) return;
          settled = true;
          if (signal && typeof signal.removeEventListener === "function") {
            signal.removeEventListener("abort", onAbort);
          }
          resolve(makeJsonResponse(result));
        })
        .catch(function (err) {
          if (settled) return;
          settled = true;
          if (signal && typeof signal.removeEventListener === "function") {
            signal.removeEventListener("abort", onAbort);
          }
          reject(err);
        });
    });
  };

  // /api-free desktop update bridge (dispatches live state snapshots from C++ to UI).
  window.__pqLastUpdateState = null;
  window.__pqEmitUpdateState = function pqEmitUpdateState(snapshot) {
    window.__pqLastUpdateState = snapshot;
    try {
      window.dispatchEvent(new CustomEvent("pq-update-state", { detail: snapshot }));
    } catch (_) {
      // ignore if CustomEvent unavailable
    }
  };

  window.pqUpdateBridge = {
    isAvailable: function () {
      return typeof window.pqUpdate === "function";
    },
    invoke: function (action, arg) {
      if (typeof window.pqUpdate !== "function") {
        return Promise.reject(new Error("Desktop updater unavailable"));
      }
      var payload = arg === undefined || arg === null ? "{}" : JSON.stringify(arg);
      return Promise.resolve().then(function () {
        return window.pqUpdate(String(action), payload);
      });
    },
    subscribe: function (listener) {
      if (typeof listener !== "function") return function () {};
      var handler = function (ev) {
        if (ev && ev.detail) listener(ev.detail);
      };
      window.addEventListener("pq-update-state", handler);
      if (window.__pqLastUpdateState) {
        try {
          listener(window.__pqLastUpdateState);
        } catch (_) {}
      }
      return function () {
        window.removeEventListener("pq-update-state", handler);
      };
    }
  };
})();
