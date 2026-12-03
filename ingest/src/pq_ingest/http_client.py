"""Disk-cached HTTP client with bounded retry/backoff and per-host pacing."""

from __future__ import annotations

import hashlib
import json
import os
import random
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
from dataclasses import dataclass
from pathlib import Path
from typing import Any

from pq_ingest.errors import (
    HttpFetchError,
    NotFoundError,
    RateLimitError,
    SourceBlockedError,
)

try:
    from curl_cffi import requests as cffi_requests

    HAS_CURL_CFFI = True
except ImportError:
    cffi_requests = None
    HAS_CURL_CFFI = False


BROWSER_UA = (
    "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) "
    "AppleWebKit/537.36 (KHTML, like Gecko) "
    "Chrome/131.0.0.0 Safari/537.36"
)

WIKIMEDIA_UA = (
    "OmniTradeIngest/0.1 "
    "(https://github.com/pareto-quant; open-source research ingester)"
)

# Minimum spacing (seconds) between live requests per hostname
DEFAULT_HOST_DELAYS: dict[str, float] = {
    "query1.finance.yahoo.com": 0.25,
    "query2.finance.yahoo.com": 0.25,
    "wikimedia.org": 0.12,
    "fred.stlouisfed.org": 0.20,
    "cdn.finra.org": 0.03,
    "www.tsa.gov": 0.30,
    "cdn.cboe.com": 0.15,
    "api.alternative.me": 0.25,
    "api.blockchain.info": 0.25,
    "api.fiscaldata.treasury.gov": 0.15,
    "markets.newyorkfed.org": 0.15,
}


@dataclass(frozen=True)
class FetchResult:
    text: str
    from_cache: bool
    status_code: int
    url: str


class CachedHttpClient:
    """Thread-safe HTTP client with disk cache, bounded exponential backoff, and pacing."""

    def __init__(
        self,
        cache_dir: Path,
        *,
        use_cache: bool = True,
        default_ttl_seconds: float = 12 * 3600,
        max_retries: int = 3,
        base_backoff: float = 1.0,
        max_backoff: float = 12.0,
        timeout: float = 25.0,
    ) -> None:
        self.cache_dir = cache_dir
        self.use_cache = use_cache
        self.default_ttl_seconds = default_ttl_seconds
        self.max_retries = max_retries
        self.base_backoff = base_backoff
        self.max_backoff = max_backoff
        self.timeout = timeout

        self._host_locks: dict[str, threading.Lock] = {}
        self._host_last_ts: dict[str, float] = {}
        self._meta_lock = threading.Lock()
        self._thread_local = threading.local()

        if self.use_cache:
            self.cache_dir.mkdir(parents=True, exist_ok=True)

    def _get_session(self) -> Any:
        if not HAS_CURL_CFFI:
            return None
        sess = getattr(self._thread_local, "session", None)
        if sess is None:
            sess = cffi_requests.Session(impersonate="chrome")
            self._thread_local.session = sess
        return sess

    def _pace_host(self, url: str) -> None:
        host = urllib.parse.urlparse(url).hostname or ""
        delay = DEFAULT_HOST_DELAYS.get(host, 0.10)
        if delay <= 0:
            return
        with self._meta_lock:
            lock = self._host_locks.setdefault(host, threading.Lock())
        with lock:
            now = time.monotonic()
            last = self._host_last_ts.get(host, 0.0)
            wait = delay - (now - last)
            if wait > 0:
                time.sleep(wait)
            self._host_last_ts[host] = time.monotonic()

    def _cache_paths(self, url: str) -> tuple[Path, Path]:
        digest = hashlib.sha256(url.encode("utf-8")).hexdigest()
        sub = self.cache_dir / digest[:2]
        return sub / f"{digest}.body", sub / f"{digest}.meta.json"

    def _read_cache(self, url: str, ttl_seconds: float | None) -> FetchResult | None:
        if not self.use_cache:
            return None
        body_path, meta_path = self._cache_paths(url)
        if not body_path.exists() or not meta_path.exists():
            return None
        try:
            meta = json.loads(meta_path.read_text(encoding="utf-8"))
            fetched_at = float(meta.get("fetched_at", 0.0))
            status_code = int(meta.get("status_code", 200))
            eff_ttl = self.default_ttl_seconds if ttl_seconds is None else ttl_seconds
            # eff_ttl <= 0 means immutable cache entry (never expires unless --no-cache)
            if eff_ttl > 0 and (time.time() - fetched_at) > eff_ttl:
                return None
            text = body_path.read_text(encoding="utf-8", errors="replace")
            return FetchResult(
                text=text,
                from_cache=True,
                status_code=status_code,
                url=url,
            )
        except OSError:
            return None

    def _write_cache(self, url: str, status_code: int, text: str) -> None:
        if not self.use_cache:
            return
        body_path, meta_path = self._cache_paths(url)
        body_path.parent.mkdir(parents=True, exist_ok=True)
        tmp_body = body_path.with_suffix(f".{os.getpid()}.{threading.get_ident()}.tmp")
        tmp_meta = meta_path.with_suffix(f".{os.getpid()}.{threading.get_ident()}.tmp")
        try:
            tmp_body.write_text(text, encoding="utf-8")
            tmp_meta.write_text(
                json.dumps(
                    {
                        "url": url,
                        "status_code": status_code,
                        "fetched_at": time.time(),
                    }
                ),
                encoding="utf-8",
            )
            os.replace(tmp_body, body_path)
            os.replace(tmp_meta, meta_path)
        finally:
            for p in (tmp_body, tmp_meta):
                if p.exists():
                    try:
                        p.unlink()
                    except OSError:
                        pass

    def _do_request(self, url: str, headers: dict[str, str], use_cffi: bool) -> tuple[int, str, str | None]:
        """Perform a single HTTP GET. Returns (status_code, text, retry_after)."""
        if use_cffi and HAS_CURL_CFFI:
            sess = self._get_session()
            resp = sess.get(url, headers=headers, timeout=self.timeout)
            retry_after = resp.headers.get("retry-after") or resp.headers.get("Retry-After")
            return int(resp.status_code), resp.text, retry_after

        req = urllib.request.Request(url, headers=headers)
        try:
            with urllib.request.urlopen(req, timeout=self.timeout) as resp:
                raw = resp.read()
                retry_after = resp.headers.get("Retry-After")
                return int(resp.status), raw.decode("utf-8", errors="replace"), retry_after
        except urllib.error.HTTPError as exc:
            body = ""
            try:
                body = exc.read().decode("utf-8", errors="replace")
            except Exception:
                pass
            retry_after = exc.headers.get("Retry-After") if exc.headers else None
            return int(exc.code), body, retry_after

    def get_text(
        self,
        url: str,
        *,
        headers: dict[str, str] | None = None,
        ttl_seconds: float | None = None,
        cache_404: bool = False,
        cache_403: bool = False,
        use_cffi: bool = True,
        max_retries: int | None = None,
        source: str = "",
        item: str = "",
    ) -> FetchResult:
        """Fetch URL text with cache + bounded retries + named errors."""
        cached = self._read_cache(url, ttl_seconds)
        if cached is not None:
            if cached.status_code == 404:
                raise NotFoundError(
                    "HTTP 404 (cached)",
                    status_code=404,
                    url=url,
                    source=source,
                    item=item,
                )
            if cached.status_code == 403:
                raise SourceBlockedError(
                    "HTTP 403 (cached)",
                    status_code=403,
                    url=url,
                    source=source,
                    item=item,
                )
            return cached

        req_headers = {"User-Agent": BROWSER_UA}
        if headers:
            req_headers.update(headers)

        retries = self.max_retries if max_retries is None else max_retries
        last_exc: Exception | None = None

        for attempt in range(retries + 1):
            self._pace_host(url)
            try:
                status, text, retry_after = self._do_request(url, req_headers, use_cffi)
            except Exception as exc:
                last_exc = exc
                if attempt < retries:
                    sleep_s = min(
                        self.max_backoff,
                        self.base_backoff * (2**attempt) + random.uniform(0.0, 0.4),
                    )
                    time.sleep(sleep_s)
                    continue
                raise HttpFetchError(
                    f"request failed after {retries + 1} attempts: {type(exc).__name__}: {exc}",
                    url=url,
                    source=source,
                    item=item,
                ) from exc

            if 200 <= status < 300:
                self._write_cache(url, status, text)
                return FetchResult(text=text, from_cache=False, status_code=status, url=url)

            if status == 404:
                if cache_404:
                    self._write_cache(url, 404, "")
                raise NotFoundError(
                    "HTTP 404 Not Found",
                    status_code=404,
                    url=url,
                    source=source,
                    item=item,
                )

            if status == 403:
                if cache_403:
                    self._write_cache(url, 403, "")
                raise SourceBlockedError(
                    "HTTP 403 Forbidden",
                    status_code=403,
                    url=url,
                    source=source,
                    item=item,
                )

            if status in (429, 500, 502, 503, 504):
                if attempt < retries:
                    sleep_s = min(
                        self.max_backoff,
                        self.base_backoff * (2**attempt) + random.uniform(0.1, 0.5),
                    )
                    if retry_after:
                        try:
                            sleep_s = min(self.max_backoff, max(sleep_s, float(retry_after)))
                        except ValueError:
                            pass
                    time.sleep(sleep_s)
                    continue
                if status == 429:
                    raise RateLimitError(
                        f"HTTP 429 Too Many Requests after {retries + 1} attempts",
                        status_code=429,
                        url=url,
                        source=source,
                        item=item,
                    )
                raise HttpFetchError(
                    f"HTTP {status} after {retries + 1} attempts",
                    status_code=status,
                    url=url,
                    source=source,
                    item=item,
                )

            raise HttpFetchError(
                f"HTTP {status}",
                status_code=status,
                url=url,
                source=source,
                item=item,
            )

        raise HttpFetchError(
            f"request failed: {last_exc}",
            url=url,
            source=source,
            item=item,
        )
