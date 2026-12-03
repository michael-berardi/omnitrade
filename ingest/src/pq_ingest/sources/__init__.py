"""Source ingesters for OmniTrade."""

from __future__ import annotations

from dataclasses import dataclass, field


@dataclass
class SourceSummary:
    source: str
    kind: str  # "prices" or "series"
    succeeded: int = 0
    cached: int = 0
    skipped: int = 0
    failed: int = 0
    errors: list[str] = field(default_factory=list)
    meta_updates: dict[str, dict[str, object]] = field(default_factory=dict)
