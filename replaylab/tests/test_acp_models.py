from __future__ import annotations

from enum import Enum
from pathlib import Path
import sys
from types import SimpleNamespace

import pytest

from replaylab_agent.acp_session import ACPMainAgentSession
from replaylab_agent.connectors.acp import ACPConnector, _connection_models
from replaylab_agent.errors import ProviderCapabilityError


class Category(Enum):
    MODEL = "model"


def test_connection_models_reads_stable_grouped_config_options() -> None:
    session = {
        "configOptions": [
            {
                "id": "models",
                "category": Category.MODEL,
                "options": [
                    {
                        "name": "Recommended",
                        "options": [
                            {"value": "fast-model"},
                            {"value": "reasoning-model"},
                        ],
                    },
                    {"value": "fast-model"},
                ],
            }
        ]
    }

    assert _connection_models(session) == ["fast-model", "reasoning-model"]


def test_connection_models_reads_legacy_available_models_and_bounds_ids() -> None:
    session = SimpleNamespace(
        models=SimpleNamespace(
            available_models=[
                SimpleNamespace(model_id="legacy-model"),
                SimpleNamespace(model_id="x" * 513),
            ]
        )
    )

    assert _connection_models(session) == ["legacy-model"]


@pytest.mark.asyncio
async def test_catalogued_acp_authentication_method_is_sent_before_session_use(
    tmp_path,
) -> None:
    calls: list[str] = []

    class Connection:
        async def authenticate(self, *, method_id: str):
            calls.append(method_id)

    connector = ACPConnector(
        ["cursor-agent", "acp"],
        cwd=tmp_path,
        timeout=5,
        authentication_method="cursor_login",
    )
    await connector._authenticate(Connection())

    assert calls == ["cursor_login"]


@pytest.mark.asyncio
async def test_cursor_preauth_does_not_reenter_blocking_acp_login(tmp_path) -> None:
    calls: list[str] = []

    class Connection:
        async def authenticate(self, *, method_id: str):
            calls.append(method_id)

    connector = ACPConnector(
        ["cursor-agent", "acp"],
        cwd=tmp_path,
        timeout=5,
        authentication_method="cursor_login",
        provider_id="cursor-acp",
    )
    await connector._authenticate(Connection())

    assert calls == []


@pytest.mark.asyncio
async def test_model_selection_accepts_dict_and_plural_model_option(tmp_path) -> None:
    calls: list[dict] = []

    class Connection:
        async def set_config_option(self, **kwargs):
            calls.append(kwargs)

    session = ACPMainAgentSession(
        command=["agent"], cwd=tmp_path, env=None, allowed_tools=frozenset(), timeout=5
    )
    await session._select_model(
        Connection(),
        {
            "configOptions": [
                {
                    "id": "models",
                    "options": [{"value": "model-a"}],
                }
            ]
        },
        "session-1",
        "model-a",
    )

    assert calls == [
        {"config_id": "models", "session_id": "session-1", "value": "model-a"}
    ]


@pytest.mark.asyncio
async def test_acp_discovers_and_applies_the_selected_models_reasoning_effort(tmp_path):
    fixture = Path(__file__).parent / "fixtures" / "fake_acp_agent.py"
    command = [sys.executable, str(fixture), "no-mcp", "reasoning-options"]
    connector = ACPConnector(command, cwd=tmp_path, timeout=5)
    discovered = await connector.test_connection(authenticate=False, reasoning_for_model="advanced")
    assert discovered["model"] == "advanced"
    assert discovered["efforts"] == ["low", "max"]
    defaults = await connector.test_connection(authenticate=False, reasoning_for_model="")
    assert defaults["model"] == "fast"
    assert defaults["efforts"] == ["low"]

    settings = dict(command=command, cwd=tmp_path, allowed_tools=frozenset(), env=None, timeout=5)
    async with ACPMainAgentSession(**settings, model="advanced", reasoning_effort="max") as session:
        assert (await session.prompt("respond")).final_text == "advanced/max"
    async with ACPMainAgentSession(**settings, model="advanced") as session:
        assert (await session.prompt("respond")).final_text == "advanced/low"
    with pytest.raises(ProviderCapabilityError, match="reasoning effort"):
        await ACPMainAgentSession(**settings, model="fast", reasoning_effort="max").open()


@pytest.mark.asyncio
async def test_acp_preloads_efforts_for_confirmed_models_without_prompting(tmp_path):
    fixture = Path(__file__).parent / "fixtures" / "fake_acp_agent.py"
    command = [sys.executable, str(fixture), "no-mcp", "reasoning-options", "preload-reasoning"]
    connector = ACPConnector(command, cwd=tmp_path, timeout=5)
    details = await connector.test_connection(preload_model_reasoning=True)

    assert details["models"] == ["fast", "unavailable", "unconfirmed", "fixed", "advanced"]
    assert details["modelReasoningEfforts"] == {
        "fast": ["low"], "advanced": ["low", "max"], "fixed": [],
    }


@pytest.mark.asyncio
async def test_acp_preloads_cold_deepseek_account_models_in_the_same_session(tmp_path, monkeypatch):
    import replaylab_agent.connectors.acp as acp

    monkeypatch.setattr(acp, "deepseek_harness_auth_source", lambda _env: "account")
    fixture = Path(__file__).parent / "fixtures" / "fake_acp_agent.py"
    command = [sys.executable, str(fixture), "no-mcp", "reasoning-options", "preload-deepseek"]
    connector = ACPConnector(command, cwd=tmp_path, timeout=5, provider_id="deepseek-harness-acp")
    details = await connector.test_connection(preload_model_reasoning=True)

    official = '["deepseek-official","deepseek-v4-flash"]'
    account = '["deepseek-account","deepseek-flash"]'
    assert details["models"] == [official, account]
    assert details["modelReasoningEfforts"] == {account: ["low"]}
