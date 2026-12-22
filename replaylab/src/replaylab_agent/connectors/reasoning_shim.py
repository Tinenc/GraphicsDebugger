"""Preserve a provider's chain-of-thought when ChatOpenAI would drop it.

`langchain_openai` documents that it targets the official OpenAI specification only and that
non-standard fields such as ``reasoning_content`` are "not extracted or preserved". DeepSeek,
stepfun, Moonshot, SiliconFlow and most other OpenAI-compatible endpoints put their chain of
thought in exactly that field, so a plain ``ChatOpenAI`` silently loses it and the operator never
sees any reasoning.

This subclass keeps the field by reading it from the raw chunk before LangChain's own conversion
drops it, and re-attaches it to ``additional_kwargs`` where :func:`replaylab_agent.deep_engine._chunk_parts`
already looks for it.
"""

from __future__ import annotations

from typing import Any

#: Field names providers use for the chain of thought alongside `content`.
REASONING_FIELDS = ("reasoning_content", "reasoning", "thinking", "reasoning_text")


def _pick_reasoning(payload: Any) -> str:
    """Return the first non-empty reasoning string in a delta or message mapping."""
    if not isinstance(payload, dict):
        return ""
    for name in REASONING_FIELDS:
        value = payload.get(name)
        if isinstance(value, str) and value:
            return value
    # Some providers nest the text one level deeper.
    details = payload.get("reasoning_details")
    if isinstance(details, list):
        parts = [
            item.get("text")
            for item in details
            if isinstance(item, dict) and isinstance(item.get("text"), str)
        ]
        if parts:
            return "".join(parts)
    return ""


#: Built once per process; rebuilding the class on every request would defeat its isinstance
#: identity and repeat the metaclass work for no gain.
_SHIM_CLASS: type | None = None


def install_reasoning_shim() -> type | None:
    """Return a ChatOpenAI subclass that keeps provider reasoning text.

    Imported lazily so a build without ``langchain_openai`` still works.
    """
    global _SHIM_CLASS
    if _SHIM_CLASS is not None:
        return _SHIM_CLASS

    try:
        from langchain_openai import ChatOpenAI
    except Exception:  # noqa: BLE001 - optional dependency
        return None

    class ReasonableChatOpenAI(ChatOpenAI):
        """ChatOpenAI that carries `reasoning_content` into additional_kwargs."""

        _bread_reasoning_shim = True

        def _convert_chunk_to_generation_chunk(
            self,
            chunk: dict,
            default_chunk_class: type,
            base_generation_info: dict | None,
        ) -> Any:
            result = super()._convert_chunk_to_generation_chunk(
                chunk, default_chunk_class, base_generation_info
            )
            if result is None:
                return result
            try:
                for choice in chunk.get("choices") or []:
                    if not isinstance(choice, dict):
                        continue
                    text = _pick_reasoning(choice.get("delta") or {})
                    if text:
                        result.message.additional_kwargs["reasoning_content"] = text
                        break
            except Exception:  # noqa: BLE001 - never break streaming over a diagnostic field
                pass
            return result

        def _create_chat_result(self, response: Any, generation_info: dict | None = None) -> Any:
            result = super()._create_chat_result(response, generation_info)
            try:
                raw = response if isinstance(response, dict) else response.model_dump()
                for choice in raw.get("choices") or []:
                    if not isinstance(choice, dict):
                        continue
                    text = _pick_reasoning(choice.get("message") or {})
                    if not text:
                        continue
                    index = choice.get("index") or 0
                    if 0 <= index < len(result.generations):
                        result.generations[index].message.additional_kwargs[
                            "reasoning_content"
                        ] = text
            except Exception:  # noqa: BLE001
                pass
            return result

    _SHIM_CLASS = ReasonableChatOpenAI
    return _SHIM_CLASS


__all__ = ["REASONING_FIELDS", "install_reasoning_shim"]
