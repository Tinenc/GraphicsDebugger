"""Reasoning levels offered by verified model API and agent contracts."""

from __future__ import annotations

import re
from collections.abc import Iterable, Mapping
from typing import TYPE_CHECKING, Any
from urllib.parse import urlsplit

if TYPE_CHECKING:
    from .profiles import Profile

_EFFORT_ID = re.compile(r"[^\x00-\x1f\x7f]{1,128}")
_LEVELS = ("low", "medium", "high")
_OPENAI_EXTENDED = ("none", *_LEVELS, "xhigh")
_CLAUDE_EXTENDED = (*_LEVELS, "xhigh", "max")
_CLAUDE_BUDGET_MODELS = ("claude-opus-4-5", "claude-opus-4-6", "claude-sonnet-4-6")

# The OpenAI, Anthropic and Gemini API model guides specify model-specific
# levels. A similarly named deployment on a custom gateway need not match.
_OPENAI_EFFORTS = {
    **dict.fromkeys(("o1", "o3", "o3-mini", "o4-mini"), _LEVELS),
    **dict.fromkeys(("gpt-5", "gpt-5-mini", "gpt-5-nano"), ("minimal", *_LEVELS)),
    "gpt-5.1": ("none", *_LEVELS),
    **dict.fromkeys(
        ("gpt-5.2", "gpt-5.4", "gpt-5.4-mini", "gpt-5.4-nano", "gpt-5.5"),
        _OPENAI_EXTENDED,
    ),
    **dict.fromkeys((
        "gpt-5.6", "gpt-5.6-sol", "gpt-5.6-terra", "gpt-5.6-luna", "gpt-6.1-terra", "gpt-6-luna",
    ), (*_OPENAI_EXTENDED, "max")),
    **dict.fromkeys((
        "gpt-6-astra", "gpt-6.1-sol", "gpt-6.2-astra", "gpt-6.2-sol",
    ), (*_LEVELS, "xhigh", "max")),
}
_CLAUDE_EFFORTS = {
    "claude-opus-4-5": _LEVELS,
    "claude-opus-4-6": (*_LEVELS, "max"),
    "claude-sonnet-4-6": (*_LEVELS, "max"),
    **dict.fromkeys((
        "claude-opus-4-7", "claude-opus-4-8", "claude-opus-5", "claude-opus-5-5",
        "claude-sonnet-5", "claude-sonnet-5-5", "claude-haiku-5-5",
        "claude-fable-5", "claude-fable-5-1", "claude-fable-5-2",
        "claude-mythos-5", "claude-mythos-5-1", "claude-mythos-5-2",
    ), _CLAUDE_EXTENDED),
    "claude-mythos-preview": (*_LEVELS, "max"),
}
_GEMINI_EFFORTS = {
    "gemini-3-pro-preview": ("low", "high"),
    "gemini-3.1-pro-preview": _LEVELS,
    "gemini-3.1-pro-preview-customtools": _LEVELS,
    **dict.fromkeys((
        "gemini-3-flash-preview", "gemini-3.1-flash-lite", "gemini-3.1-flash-lite-preview",
        "gemini-3.5-flash", "gemini-3.5-flash-lite", "gemini-3.6-flash",
    ), ("minimal", *_LEVELS)),
    **dict.fromkeys(("gemini-3.7-flash", "gemini-3.8-flash"), _LEVELS),
}


def native_reasoning_efforts(profile: Profile, model: str) -> tuple[str, ...]:
    name = re.sub(r"-(?:20\d{2}-\d{2}-\d{2}|20\d{6})$", "", model.lower())
    endpoint = urlsplit(profile.endpoint)
    if endpoint.scheme == "https" and endpoint.hostname == "api.openai.com" and profile.provider.protocol in {
        "openai-chat", "openai-responses",
    }:
        return _OPENAI_EFFORTS.get(name, ())
    if endpoint.scheme == "https" and endpoint.hostname == "api.anthropic.com" and profile.provider.protocol == "anthropic-messages":
        return _CLAUDE_EFFORTS.get(name, ())
    if (profile.provider.protocol == "google-genai"
            and profile.endpoint == profile.provider.base_url.rstrip("/")):
        return _GEMINI_EFFORTS.get(name.removeprefix("models/"), ())
    return ()


def claude_uses_adaptive_thinking(profile: Profile, model: str, *, explicit_effort: bool) -> bool:
    """Use adaptive for an explicit effort where supported, or when required."""
    if not native_reasoning_efforts(profile, model):
        return False
    if model.lower().startswith("claude-opus-4-5"):
        return False
    return explicit_effort or not model.lower().startswith(_CLAUDE_BUDGET_MODELS)


def valid_reasoning_effort(value: object) -> bool:
    return isinstance(value, str) and value == value.strip() and bool(_EFFORT_ID.fullmatch(value))


def advertised_reasoning_efforts(values: Iterable[object]) -> list[str]:
    # Agents own the IDs. Validate shape without case-folding or rewriting them.
    return list(dict.fromkeys(value for value in values if valid_reasoning_effort(value)))


def codex_reasoning_efforts(model: Mapping[str, Any]) -> list[str] | None:
    """Read a catalog row's levels, preserving the difference between absent and empty."""
    choices = model.get("supportedReasoningEfforts")
    if not isinstance(choices, list):
        return None
    efforts = advertised_reasoning_efforts(
        choice.get("reasoningEffort") for choice in choices if isinstance(choice, dict)
    )
    return efforts if efforts or not choices else None


def codex_model_reasoning_efforts(details: object, models: Iterable[str]) -> dict[str, list[str]]:
    """Reuse one app-server model/list catalog for the models exposed to the picker."""
    result: dict[str, list[str]] = {}
    if not isinstance(details, list):
        return result
    included = set(models)
    for item in details:
        if not isinstance(item, dict):
            continue
        model = item.get("id", item.get("model"))
        if isinstance(model, str) and model in included and model not in result:
            efforts = codex_reasoning_efforts(item)
            if efforts is not None:
                result[model] = efforts
    return result
