"""Fetch a bounded read-only resource history for a frozen annotation."""

from __future__ import annotations

import re
import time
from typing import Any, Mapping

from .bridge import BridgeClient
from .conversation import ConversationEnvelope
from .errors import BridgeError


_USAGE_TIMEOUT = 4.0
_CANDIDATES_PER_OBSERVATION = 24
_WRITES = frozenset({
    "ColorTarget", "DepthStencilTarget", "StreamOut", "GenMips",
    "Clear", "Discard", "Copy", "CopyDst", "Resolve", "ResolveDst", "CPUWrite",
})


def annotation_replay_evidence(
    envelope: ConversationEnvelope, capture: Mapping[str, Any], instance_id: str
) -> str:
    """Resolve candidate events without querying shaders or changing the selected EID."""

    bindings = {}
    session = str(capture.get("captureSessionId", "")).lower()
    for item in envelope.request.attachments:
        context = item.context
        if (context is None or context.annotation is None or context.capture is None
                or context.resource is None or context.annotation.image_role != "annotated"):
            continue
        resource_text = context.resource.resource_id.removeprefix("ResourceId::")
        if re.fullmatch(r"[0-9]{1,20}", resource_text) is None:
            continue
        resource_id = int(resource_text)
        if not 1 <= resource_id <= 0xFFFFFFFFFFFFFFFF:
            continue
        observation = context.capture
        bindings[context.annotation.pair_id] = (observation, context.resource, resource_id)
    if not bindings:
        return ""

    client = BridgeClient(timeout=_USAGE_TIMEOUT)
    deadline = time.monotonic() + _USAGE_TIMEOUT
    observed: dict[int, list[Any] | None] = {}
    lines = []
    for observation, resource, resource_id in bindings.values():
        event_id = observation.event_id
        label = (f"EID {event_id}, RT {resource_id}, MIP {resource.mip}, "
                 f"slice {resource.slice}, sample {resource.sample}")
        annotation_capture_id = observation.capture_id.lower()
        if (not instance_id or re.fullmatch(r"[0-9a-f]{32}", session) is None
                or session != observation.capture_session_id.lower()
                or (annotation_capture_id and annotation_capture_id !=
                    str(capture.get("captureId", "")).lower())):
            lines.append(f"- {label}: its capture session is not bound to this task. Treat its "
                         "images as historical and do not use another session's tool results "
                         "as proof for it.")
            continue
        if resource_id not in observed:
            remaining = deadline - time.monotonic()
            result = None
            if remaining > 0:
                try:
                    result = client.call(
                        "find_by_resource",
                        {"resource_id": resource_id, "__replaylab_expected_capture_session_id": session},
                        instance_id=instance_id,
                        timeout=remaining,
                    )
                except (BridgeError, OSError):
                    pass
            candidates = result.get("candidates") if isinstance(result, dict) and (
                result.get("schema") == "renderdoc-resource-usage/v1" and
                result.get("resourceId") == resource_id
            ) else None
            observed[resource_id] = candidates if isinstance(candidates, list) else None
        candidates = observed[resource_id]
        if candidates is None:
            lines.append(f"- {label}: the initial resource lookup did not complete. Use "
                         "find_draws_by_resource in the bound capture for a targeted retry.")
            continue
        writers: dict[int, bool] = {}
        for candidate in candidates:
            if not isinstance(candidate, dict):
                continue
            event = candidate.get("eventId")
            usage = str(candidate.get("usage", "")).rsplit(".", 1)[-1]
            if type(event) is int and 0 < event <= event_id and (
                usage in _WRITES or usage.endswith("_RWResource")
            ):
                writers[event] = writers.get(event, False) or candidate.get("isDrawDispatch") is True
        latest_writers = sorted(writers)[-_CANDIDATES_PER_OBSERVATION:]
        summary = ", ".join(str(event) for event in latest_writers)
        if summary:
            lines.append(f"- {label}: {len(writers)} candidate write event(s) "
                         f"({sum(writers.values())} draw/dispatch); most recent EIDs "
                         f"{summary}. Inspect their actual bindings and matching pixel evidence.")
        else:
            lines.append(f"- {label}: no earlier writer is classified by resource usage. "
                         "Check the observation operation and the resource's recorded inputs.")

    return ("Bread replay usage for the attached observations (candidates only, not pixel "
            "coverage or material ownership):\n" + "\n".join(lines) + "\n\n")
