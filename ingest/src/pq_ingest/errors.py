"""Named error hierarchy for omnitrade-ingest."""

from __future__ import annotations


class IngestError(Exception):
    """Base class for all named ingestion errors."""

    error_name: str = "IngestError"

    def __init__(self, message: str, *, source: str = "", item: str = "") -> None:
        self.source = source
        self.item = item
        super().__init__(message)

    def format_short(self) -> str:
        prefix = f"{self.source}/{self.item}" if self.item else self.source
        if prefix:
            return f"{self.error_name}({prefix}): {self}"
        return f"{self.error_name}: {self}"


class HttpFetchError(IngestError):
    """Network, timeout, or non-2xx HTTP response error."""

    error_name = "HttpFetchError"

    def __init__(
        self,
        message: str,
        *,
        status_code: int | None = None,
        url: str = "",
        source: str = "",
        item: str = "",
    ) -> None:
        self.status_code = status_code
        self.url = url
        super().__init__(message, source=source, item=item)


class RateLimitError(HttpFetchError):
    """HTTP 429 or explicit upstream rate-limit rejection after retries."""

    error_name = "RateLimitError"


class NotFoundError(HttpFetchError):
    """HTTP 404 resource not found (e.g., holiday file or delisted series)."""

    error_name = "NotFoundError"


class SourceBlockedError(HttpFetchError):
    """Upstream endpoint actively blocks automated access (e.g., Google Trends)."""

    error_name = "SourceBlockedError"


class ParseError(IngestError):
    """Malformed or unexpected payload format from upstream source."""

    error_name = "ParseError"


class ValidationError(IngestError):
    """Invalid date, ordering, or numeric data encountered during write."""

    error_name = "ValidationError"
