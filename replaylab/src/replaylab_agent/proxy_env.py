"""Normalise the proxy environment before any HTTP client is constructed.

Some proxy tools inject ``NO_PROXY=...,[::1]`` into the process environment. The brackets are
URL syntax for an IPv6 literal, but ``NO_PROXY`` entries are bare addresses; ``httpx`` parses
``:1]`` as a port and raises ``InvalidURL: Invalid port``. That failure surfaces at model
construction, so "get models" and every outbound request die before they start.

Windows also keeps ``NO_PROXY`` and ``no_proxy`` as two distinct entries, which .NET Framework
rejects outright when it copies the block into a child process.

This module is imported from :mod:`replaylab_agent` itself so every entry point — the frozen
AgentHost, the CLI, the test suite — sees the same cleaned environment.
"""

from __future__ import annotations

import os

#: Environment entries that carry a no-proxy or proxy list.
_PROXY_KEYS = (
    "NO_PROXY",
    "no_proxy",
    "HTTP_PROXY",
    "http_proxy",
    "HTTPS_PROXY",
    "https_proxy",
    "ALL_PROXY",
    "all_proxy",
)

_NORMALISED = False


def normalise_proxy_environment() -> None:
    """Strip URL-only syntax and collapse mixed-case duplicates. Idempotent."""
    global _NORMALISED
    if _NORMALISED:
        return
    _NORMALISED = True

    # Windows environment blocks are case-insensitive, so `os.environ["NO_PROXY"]` and
    # `os.environ["no_proxy"]` address the same entry: deleting the "duplicate" would wipe the
    # only copy. Clean the value in place and touch each variable exactly once.
    seen: set[str] = set()
    for key in _PROXY_KEYS:
        upper = key.upper()
        if upper in seen:
            continue
        value = os.environ.get(key)
        if not value:
            continue
        seen.add(upper)

        cleaned = value.replace("[", "").replace("]", "")
        # An IPv6 literal repeats without its brackets; drop the duplicate token.
        parts = [item.strip() for item in cleaned.split(",") if item.strip()]
        deduped: list[str] = []
        for item in parts:
            if item not in deduped:
                deduped.append(item)
        cleaned = ",".join(deduped)

        if cleaned != value:
            os.environ[key] = cleaned


__all__ = ["normalise_proxy_environment"]
