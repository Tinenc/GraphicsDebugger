"""Offline API construction and actual SDK transport boundaries (no network)."""
from __future__ import annotations

import asyncio
import json
from unittest import mock
import httpx
import pytest
from langchain_core.messages import HumanMessage

from replaylab_agent.connectors import langchain_models
from replaylab_agent.connectors import openai_compatibility
from replaylab_agent.connectors import reasoning_shim
from replaylab_agent.errors import ConfigurationError
from replaylab_agent.profiles import Profile
from replaylab_agent.provider_diagnostics import provider_failure_metadata
from replaylab_agent.reasoning_effort import native_reasoning_efforts


@pytest.mark.parametrize("preset,url,options,constructor", [
    ("openai", "", {}, "ChatOpenAI"),
    ("custom-openai", "https://api.invalid/v1", {}, "ChatOpenAI"),
    ("anthropic", "", {}, "ChatAnthropic"),
    ("gemini", "", {}, "ChatGoogleGenerativeAI"),
    ("vertex", "", {}, "ChatVertexAI"),
    ("azure-openai", "https://resource.openai.azure.com", {"api_version": "2025-01-01-preview"}, "AzureChatOpenAI"),
    ("azure-openai", "https://resource.openai.azure.com/openai/v1", {}, "ChatOpenAI"),
])
def test_every_api_constructor_has_bounded_request_defaults(preset, url, options, constructor):
    profile = Profile(id="test", preset=preset, model="fixture-model", base_url=url, options=options)
    with mock.patch.object(langchain_models, "_load") as load, \
         mock.patch.object(reasoning_shim, "install_reasoning_shim", return_value=None):
        langchain_models.build_chat_model(profile, environ={profile.key_env: "synthetic-key"})
    kwargs = getattr(load.return_value, constructor).call_args.kwargs
    assert kwargs["max_retries"] == 2
    assert kwargs["timeout"] == 120.0
    if constructor in {"ChatOpenAI", "AzureChatOpenAI"}:
        assert kwargs["stream_chunk_timeout"] == 600
    assert profile.options == options


def test_explicit_timeout_and_retry_override_remain_exact():
    profile = Profile(id="test", preset="ollama", model="fixture-model", options={"timeout_seconds": 42.5})
    with mock.patch.object(reasoning_shim, "install_reasoning_shim", return_value=dict):
        kwargs = langchain_models.build_chat_model(profile, max_retries=0)
    assert kwargs["max_retries"] == 0 and kwargs["timeout"] == 42.5
    assert kwargs["stream_chunk_timeout"] == 42.5


def test_azure_v1_constructs_real_sdk_without_legacy_version_or_deployment_prefix(monkeypatch):
    from langchain_openai import ChatOpenAI
    monkeypatch.delenv("OPENAI_API_VERSION", raising=False)
    profile = Profile(id="test", preset="azure-openai", model="deployment-name",
                      base_url="https://resource.openai.azure.com/openai/v1",
                      options={"max_output_tokens": 2048})
    model = langchain_models.build_chat_model(profile, environ={profile.key_env: "synthetic-key"})
    try:
        assert isinstance(model,ChatOpenAI)
        assert str(model.root_client.base_url) == profile.base_url + "/"
        assert model.model_name == "deployment-name"
        assert model.max_tokens == 2048
        assert model.root_client.max_retries == 0
        assert model._bread_max_retries == 2
        assert model.root_client.timeout == 120.0
        assert model.stream_chunk_timeout == 600
    finally:
        model.root_client.close()
        asyncio.run(model.root_async_client.close())


def test_vertex_serializes_task_review_tool_before_first_request():
    from replaylab_agent.agent_report import TASK_REVIEW_TOOL_DESCRIPTION, TASK_REVIEW_TOOL_SCHEMA
    from replaylab_agent.deep_engine import _langchain_tool

    profile = Profile("test", "vertex", "gemini-2.5-flash",
                      options={"project": "offline-fixture", "location": "us-central1"})
    model = langchain_models.build_chat_model(profile, environ={})
    tool = _langchain_tool("record_task_review", lambda **kwargs: None,
                           TASK_REVIEW_TOOL_DESCRIPTION, TASK_REVIEW_TOOL_SCHEMA)
    request = model._prepare_request_gemini(
        [HumanMessage(content="fixture")], **model.bind_tools([tool]).kwargs
    )
    declaration = request.tools[0].function_declarations[0]
    assert declaration.name == tool.name
    for name in ("visual_checks", "reviewed_answer", "decision_request"):
        assert name in declaration.parameters.properties
        assert name not in declaration.parameters.required


@pytest.mark.parametrize("options,expected", [
    ({"thinking_budget_tokens": 16384}, 16384),
    ({"thinking_budget_tokens": 0}, 0),
    ({"thinking_budget_tokens": 16384, "stream_thinking": False}, 0),
])
def test_gemini_thinking_budget_reaches_real_request_config(options, expected):
    profile = Profile(id="test", preset="gemini", model="gemini-2.5-flash", options=options)
    model = langchain_models.build_chat_model(profile, environ={profile.key_env: "synthetic-key"})
    try:
        config = model._build_thinking_config()
        assert config.thinking_budget == expected
        assert model.max_retries == 2 and model.timeout == 120.0
        if options.get("stream_thinking") is False:
            assert config.include_thoughts is False
    finally:
        model.client.close()
        asyncio.run(model.client.aio.aclose())


@pytest.mark.parametrize("limit", [None, 512])
def test_gemini_saved_default_endpoint_uses_explicit_output_limit(limit):
    options = {} if limit is None else {"max_output_tokens": limit}
    profile = Profile("test", "gemini", "gemini-3-pro-preview",
                      base_url="https://generativelanguage.googleapis.com/", options=options)
    model = langchain_models.build_chat_model(
        profile, reasoning_effort="low", environ={profile.key_env: "synthetic-key"}
    )
    try:
        assert model._prepare_params(stop=None).max_output_tokens == limit
    finally:
        model.client.close()
        asyncio.run(model.client.aio.aclose())


def test_reasoning_effort_is_model_and_provider_specific():
    assert native_reasoning_efforts(Profile("test", "openai", "gpt-5.4"), "gpt-5.4-2026-03-05") == (
        "none", "low", "medium", "high", "xhigh"
    )
    assert not native_reasoning_efforts(Profile("test", "openai", "gpt-4.1"), "gpt-4.1")
    assert not native_reasoning_efforts(
        Profile("test", "openai", "gpt-5.4", base_url="https://gateway.invalid/v1"), "gpt-5.4"
    )
    assert native_reasoning_efforts(Profile("test", "gemini", "models/gemini-3-pro-preview"),
                                    "models/gemini-3-pro-preview") == ("low", "high")


@pytest.mark.parametrize("surface", ["chat", "responses"])
def test_openai_explicit_reasoning_effort_reaches_request_without_rewriting_legacy_settings(surface):
    profile = Profile("test", "openai", "gpt-5.2", options={"api": surface, "reasoning_effort": "low"})
    model = langchain_models.build_chat_model(
        profile, reasoning_effort="xhigh", environ={profile.key_env: "synthetic-key"}
    )
    try:
        payload = model._get_request_payload([HumanMessage(content="fixture")])
        if surface == "chat":
            assert payload["reasoning_effort"] == "xhigh"
        else:
            assert payload["reasoning"]["effort"] == "xhigh"
            assert "reasoning_effort" not in payload
        assert profile.options["reasoning_effort"] == "low"
    finally:
        model.root_client.close()
        asyncio.run(model.root_async_client.close())


@pytest.mark.parametrize(("surface", "token_field"), [
    ("chat", "max_completion_tokens"),
    ("responses", "max_output_tokens"),
])
@pytest.mark.parametrize("limit", [None, 512])
def test_openai_explicit_output_limit_reaches_request_and_default_omits_it(
    surface, token_field, limit
):
    options = {"api": surface}
    if limit is not None:
        options["max_output_tokens"] = limit
    profile = Profile("test", "openai", "gpt-4.1-mini", options=options)
    model = langchain_models.build_chat_model(profile, environ={profile.key_env: "synthetic-key"})
    try:
        payload = model._get_request_payload([HumanMessage(content="fixture")])
        limits = {key: payload[key] for key in ("max_tokens", "max_completion_tokens", "max_output_tokens")
                  if key in payload}
        assert limits == ({} if limit is None else {token_field: limit})
    finally:
        model.root_client.close()
        asyncio.run(model.root_async_client.close())


@pytest.mark.parametrize(("limit", "expected_limit", "thinking_tokens"), [
    (None, 10048, 8000),
    (512, 512, None),
    (2048, 2048, 1024),
    (16000, 16000, 8000),
])
def test_claude_manual_thinking_respects_output_limit(limit, expected_limit, thinking_tokens):
    options = {} if limit is None else {"max_output_tokens": limit}
    profile = Profile("test", "anthropic", "claude-sonnet-4-6", options=options)
    model = langchain_models.build_chat_model(profile, environ={profile.key_env: "synthetic-key"})
    payload = model._get_request_payload([HumanMessage(content="fixture")])
    assert payload["max_tokens"] == expected_limit
    if thinking_tokens is None:
        assert "thinking" not in payload
    else:
        assert payload["thinking"] == {"type": "enabled", "budget_tokens": thinking_tokens}


def test_claude_explicit_manual_thinking_rejects_an_impossible_output_limit():
    profile = Profile("test", "anthropic", "claude-sonnet-4-6",
                      options={"max_output_tokens": 1024, "thinking_budget_tokens": 8000})
    with pytest.raises(ConfigurationError, match="manual thinking requires a maximum output limit"):
        langchain_models.build_chat_model(profile, environ={profile.key_env: "synthetic-key"})


def test_claude_effort_uses_adaptive_messages_and_default_omits_effort():
    profile = Profile("test", "anthropic", "claude-opus-4-7")
    kwargs = {"environ": {profile.key_env: "synthetic-key"}}
    messages = [HumanMessage(content="fixture")]
    default = langchain_models.build_chat_model(profile, **kwargs)._get_request_payload(messages)
    assert "output_config" not in default and "thinking" not in default
    explicit = langchain_models.build_chat_model(
        profile, reasoning_effort="high", **kwargs
    )._get_request_payload(messages)
    assert explicit["output_config"] == {"effort": "high"}
    assert explicit["thinking"] == {"type": "adaptive", "display": "summarized"}


def test_gemini_effort_reaches_real_thinking_level_config():
    profile = Profile("test", "gemini", "gemini-3-pro-preview", options={"thinking_budget_tokens": 8000})
    model = langchain_models.build_chat_model(
        profile, reasoning_effort="low", environ={profile.key_env: "synthetic-key"}
    )
    try:
        config = model._build_thinking_config()
        assert config.thinking_level.lower() == "low"
        assert config.thinking_budget is None
    finally:
        model.client.close()
        asyncio.run(model.client.aio.aclose())


@pytest.mark.parametrize("preset", ["gemini", "vertex"])
def test_unsupported_google_override_rejected_before_sdk_or_credentials(preset):
    profile = Profile(id="test", preset=preset, model="fixture-model", base_url="https://gateway.invalid")
    with mock.patch.object(langchain_models, "_load") as load, \
         mock.patch.object(Profile, "resolve_api_key", side_effect=AssertionError("must not resolve credential")):
        with pytest.raises(ConfigurationError, match="base URL"):
            langchain_models.build_chat_model(profile)
    load.assert_not_called()


def _chat_response():
    return {"id": "fixture", "object": "chat.completion", "created": 0, "model": "fixture-model",
            "choices": [{"index": 0, "message": {"role": "assistant", "content": "done"},
                         "finish_reason": "stop"}]}


def _transport_model(monkeypatch, handler, *, profile=None, reasoning_effort=""):
    # The shim imports ChatOpenAI independently of _load. Keep its real conversion
    # methods and inject offline clients before any SDK request can run.
    chat_class = reasoning_shim.install_reasoning_shim()
    assert chat_class is not None
    sync = httpx.Client(transport=httpx.MockTransport(lambda request: httpx.Response(500)))
    async_client = httpx.AsyncClient(transport=httpx.MockTransport(handler))
    retry_delay = openai_compatibility._retry_delay
    monkeypatch.setattr(openai_compatibility, "_retry_delay",
                        lambda *args: None if retry_delay(*args) is None else 0)

    class TestChatOpenAI(chat_class):
        def __init__(self, **kwargs):
            super().__init__(**kwargs, http_client=sync, http_async_client=async_client)

    monkeypatch.setattr(reasoning_shim, "install_reasoning_shim", lambda: TestChatOpenAI)
    profile = profile or Profile(id="test", preset="custom-openai", model="fixture-model",
                                 base_url="https://api.invalid/v1", options={"api": "chat"})
    model = langchain_models.build_chat_model(
        profile, environ={profile.key_env: "synthetic-key"}, reasoning_effort=reasoning_effort
    )
    assert isinstance(model, TestChatOpenAI)
    return model


@pytest.mark.asyncio
async def test_chat_preserves_provider_reasoning_separately_from_answer(monkeypatch):
    async def handler(request):
        payload = _chat_response()
        payload["choices"][0]["message"]["reasoning_content"] = "fixture metadata"
        return httpx.Response(200, json=payload)

    model = _transport_model(monkeypatch, handler)
    try:
        answer = await model.ainvoke("fixture request")
        assert answer.content == "done"
        assert answer.additional_kwargs["reasoning_content"] == "fixture metadata"
    finally:
        model.root_client.close()
        await model.root_async_client.close()


@pytest.mark.asyncio
async def test_explicit_reasoning_effort_is_never_silently_dropped(monkeypatch):
    requests = []

    async def handler(request):
        requests.append(json.loads(request.content))
        return httpx.Response(400, json={"error": {
            "code": "unsupported_parameter", "param": "reasoning_effort",
            "message": "Unsupported parameter: reasoning_effort",
        }})

    model = _transport_model(
        monkeypatch, handler, profile=Profile("official", "openai", "gpt-5.4", options={"api": "chat"}),
        reasoning_effort="high",
    )
    try:
        with pytest.raises(Exception, match="Unsupported parameter"):
            await model.ainvoke("fixture request")
        assert len(requests) == 1 and requests[0]["reasoning_effort"] == "high"
    finally:
        model.root_client.close()
        await model.root_async_client.close()


@pytest.mark.asyncio
@pytest.mark.parametrize("status,code,attempts", [
    (401, "invalid_api_key", 1), (403, "permission_denied", 1),
    (400, "invalid_request_error", 1), (429, "insufficient_quota", 1),
    (429, "credit_balance_exhausted", 1), (429, "project_spend_limit_exceeded", 1),
    (429, "rate_limit_exceeded", 3),
    (503, "server_overloaded", 3),
])
async def test_actual_sdk_failure_retry_is_bounded_per_request(monkeypatch, status, code, attempts):
    requests = []
    async def handler(request):
        requests.append(request)
        return httpx.Response(status, json={"error": {"message": "synthetic provider failure", "code": code}})
    model = _transport_model(monkeypatch, handler)
    try:
        with pytest.raises(Exception):
            await model.ainvoke("fixture request")
        assert len(requests) == attempts
    finally:
        model.root_client.close()
        await model.root_async_client.close()


@pytest.mark.asyncio
async def test_transient_request_recovers_without_replaying_an_agent(monkeypatch):
    count = 0
    async def handler(request):
        nonlocal count
        count += 1
        return httpx.Response(503, json={"error": {"message": "overloaded"}}) if count < 3 else httpx.Response(200, json=_chat_response())
    model = _transport_model(monkeypatch, handler)
    try:
        assert (await model.ainvoke("fixture request")).content == "done"
        assert count == 3
    finally:
        model.root_client.close()
        await model.root_async_client.close()


@pytest.mark.asyncio
async def test_timeout_has_bounded_requests_and_preserves_original_failure(monkeypatch):
    request_timeouts = []
    async def handler(request):
        request_timeouts.append(request.extensions["timeout"])
        raise httpx.ReadTimeout("synthetic stalled request", request=request)
    model = _transport_model(monkeypatch, handler)
    try:
        with pytest.raises(Exception) as raised:
            await model.ainvoke("fixture request")
        assert request_timeouts == [httpx.Timeout(120.0).as_dict()] * 3
        assert "Timeout" in type(raised.value).__name__
    finally:
        model.root_client.close()
        await model.root_async_client.close()


@pytest.mark.asyncio
async def test_cancelled_request_exits_without_retry(monkeypatch):
    started = asyncio.Event()
    count = 0
    async def handler(request):
        nonlocal count
        count += 1
        started.set()
        await asyncio.Event().wait()
    model = _transport_model(monkeypatch, handler)
    try:
        task = asyncio.create_task(model.ainvoke("fixture request"))
        await asyncio.wait_for(started.wait(), timeout=1)
        task.cancel()
        with pytest.raises(asyncio.CancelledError):
            await asyncio.wait_for(task, timeout=1)
        assert count == 1
    finally:
        model.root_client.close()
        await model.root_async_client.close()


@pytest.mark.asyncio
async def test_openai_stream_survives_gap_longer_than_sdk_default(monkeypatch):
    monkeypatch.setenv("LANGCHAIN_OPENAI_STREAM_CHUNK_TIMEOUT_S", "0.02")
    monkeypatch.setattr(langchain_models, "DEFAULT_OPENAI_STREAM_IDLE_SECONDS", .5)

    class PausedStream(httpx.AsyncByteStream):
        async def __aiter__(self):
            for index, word in enumerate(("first", " second")):
                if index:
                    yield b": keepalive\n\n"
                    await asyncio.sleep(.06)
                chunk = {"id": "fixture", "object": "chat.completion.chunk", "created": 0,
                         "model": "fixture-model", "choices": [{"index": 0,
                         "delta": {"role": "assistant", "content": word},
                         "finish_reason": "stop" if index else None}]}
                yield ("data: " + json.dumps(chunk) + "\n\n").encode()
            yield b"data: [DONE]\n\n"

    async def handler(request):
        return httpx.Response(200, headers={"content-type": "text/event-stream"}, stream=PausedStream())

    model = _transport_model(monkeypatch, handler)
    try:
        assert "".join([chunk.content async for chunk in model.astream("fixture request")]) == "first second"
    finally:
        model.root_client.close()
        await model.root_async_client.close()


@pytest.mark.asyncio
async def test_stream_failure_after_output_is_not_retried(monkeypatch):
    count = 0
    class PartialStream(httpx.AsyncByteStream):
        async def __aiter__(self):
            chunk = {"id": "fixture", "object": "chat.completion.chunk", "created": 0,
                     "model": "fixture-model", "choices": [{"index": 0,
                     "delta": {"role": "assistant", "content": "partial"}, "finish_reason": None}]}
            yield ("data: " + json.dumps(chunk) + "\n\n").encode()
            raise httpx.ReadError("synthetic stream disconnect")
    async def handler(request):
        nonlocal count
        count += 1
        return httpx.Response(200, headers={"content-type": "text/event-stream"}, stream=PartialStream())
    model = _transport_model(monkeypatch, handler)
    output = []
    try:
        with pytest.raises(httpx.ReadError):
            async for chunk in model.astream("fixture request"):
                output.append(chunk.content)
        assert output == ["partial"] and count == 1
    finally:
        model.root_client.close()
        await model.root_async_client.close()


@pytest.mark.parametrize("status,expected", [
    (401, "provider-authentication"), (403, "provider-permission"),
    (429, "provider-rate-limit"), (503, "provider-unavailable"),
])
def test_actual_gemini_error_shape_keeps_terminal_classification(status, expected):
    from google.genai import errors
    cls = errors.ServerError if status >= 500 else errors.ClientError
    error = cls(status, {"error": {"code": status, "message": "synthetic provider failure"}})
    metadata = provider_failure_metadata(error)
    assert metadata["errorCode"] == expected
    assert "synthetic" not in json.dumps(metadata)


@pytest.mark.parametrize("name,expected", [
    ("ResourceExhausted", "provider-rate-limit"),
    ("Unauthenticated", "provider-authentication"),
])
def test_actual_vertex_error_shape_keeps_terminal_classification(name, expected):
    from google.api_core import exceptions
    error = getattr(exceptions, name)("synthetic provider failure")
    assert provider_failure_metadata(error)["errorCode"] == expected


@pytest.mark.parametrize("error_type", [httpx.ReadError, httpx.WriteError])
def test_stream_network_error_is_distinct_from_provider_rejection(error_type):
    metadata = provider_failure_metadata(error_type("synthetic connection failure"))
    assert metadata["errorCode"] == "provider-transport" and metadata["retryable"] is True
