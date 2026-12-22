from __future__ import annotations

import json
import os
from pathlib import Path
from typing import Any

import deepagents
import pytest
from langchain_core.messages import AIMessage, HumanMessage, ToolMessage

from replaylab_agent.acp_session import PromptResult
from replaylab_agent.agent_context import ProviderContext
from replaylab_agent.agent_contracts import OrchestratorConfig, RunRequest
from replaylab_agent.agent_report import TaskReportStore
from replaylab_agent.conversation import ConversationTurn, render_conversation_prompt
from replaylab_agent.deep_engine import DeepAgentsEngine
from replaylab_agent.native_engine import NativeAgentEngine
from replaylab_agent.native_mcp import build_native_mcp_route
from replaylab_agent.profiles import Profile
from replaylab_agent.task_review import requests_effect_explanation, requests_visual_explanation
from test_deepagents_framework_integration import ToolCallingFakeModel, _catalog, _message
from test_rt_annotation import envelope as annotation_envelope


def assessment(verdict="complete"):
    return {"verdict": verdict, "criteria": [{"requirement": "Answer the user's question", "status": "satisfied", "evidence": "The answer contains the requested explanation."}],
            "findings": [], "next_actions": [], "blocker": ""}


@pytest.mark.asyncio
async def test_native_visual_review_continues_with_real_inventory_without_replaying_work(tmp_path,monkeypatch):
    task_id='native-visual-presentation'
    store=TaskReportStore(task_id,tmp_path/'events');prompts=[]
    class Session:
        def __init__(self,*args,**kwargs):pass
        async def __aenter__(self):return self
        async def __aexit__(self,*args):pass
        async def close(self):pass
        async def prompt(self,text,**kwargs):
            prompts.append(text)
            if len(prompts)==1:
                store.record_task_review(**assessment())
                store.register_reply_visual('a'*64,presentation=dict(cards=[dict(type='diagram',title='Flow',nodes=[
                    dict(id='calculation',imageCount=0,codeBlockCount=1,hasDetails=True)])]))
                return PromptResult('First answer',[],'end_turn',0)
            assert 'visual_review' in text and 'imageCount' in text
            store.record_task_review(**assessment(),visual_review='Reviewed the diagram and key code against the question.')
            return PromptResult('Reviewed visual explanation',[],'end_turn',0)
    monkeypatch.setattr('replaylab_agent.native_engine.build_native_mcp_route',lambda *args,**kwargs:None)
    monkeypatch.setattr(ProviderContext,'agent_argv',lambda self:['fake-agent'])
    engine=NativeAgentEngine(catalog=_catalog(tmp_path),config=OrchestratorConfig(event_root=tmp_path/'events',
        workspace_base=tmp_path/'turns',log_root=tmp_path/'logs'),acp_session_factory=Session)
    result=await engine.run(RunRequest(prompt='Explain this result.',task_id=task_id,
        profile=Profile(id='native',preset='claude-code-acp',options={'allow_unsandboxed_agent':True})))
    assert result.terminal_status=='completed' and result.text=='Reviewed visual explanation'
    assert len(prompts)==2


@pytest.mark.asyncio
async def test_api_accepts_current_visual_assessment_without_mandatory_extra_views(tmp_path,monkeypatch):
    begin=TaskReportStore.begin_task_review
    def begin_with_publication(self,*args,**kwargs):
        result=begin(self,*args,**kwargs)
        self.register_reply_visual('a'*64,presentation=dict(cards=[dict(type='image',title='One requested image',nodes=[])]))
        return result
    monkeypatch.setattr(TaskReportStore,'begin_task_review',begin_with_publication)
    model=ToolCallingFakeModel(responses=[_message('record_task_review',dict(assessment(),
        visual_review='The requested image and caption are sufficient; no geometry or code is relevant.'),'review'),
        AIMessage(content='Reviewed image answer')])
    engine=DeepAgentsEngine(catalog=_catalog(tmp_path),config=OrchestratorConfig(event_root=tmp_path/'events',
        workspace_base=tmp_path/'turns',log_root=tmp_path/'logs'),deepagents_module=deepagents,model_factory=lambda *args:model)
    result=await engine.run(RunRequest(prompt='Show that image.',task_id='api-visual',
        profile=Profile(id='offline',preset='openai',model='offline',api_key_env='UNUSED')))
    assert result.terminal_status=='completed'and result.text=='Reviewed image answer'
    state=TaskReportStore('api-visual',tmp_path/'events').task_review_state()
    assert state['fresh']and state['review']['visualReview']['visualId']=='a'*64


@pytest.mark.asyncio
@pytest.mark.parametrize('transport', ['api', 'native'])
async def test_transports_forward_the_full_layered_visual_review(tmp_path, monkeypatch, transport):
    from src.task_completion_review import VISUAL_CHECKS

    begin = TaskReportStore.begin_task_review

    def begin_with_layered_publication(self, fingerprint, **_):
        result = begin(self, fingerprint, marked_render_target=True)
        self.register_reply_visual('a'*64, dict(cards=[dict(type='diagram')], shaderCodeGaps=[],
            markedEffect=dict(needsFinalReplay=[], needsDiagram=False, missingLayerViews=[],
                              missingFinalLayerComparisons=[], missingInputTextures=[],
                              relatedEvents=[21, 22], combinedBaselineMismatch=False)))
        return result

    monkeypatch.setattr(TaskReportStore, 'begin_task_review', begin_with_layered_publication)
    checks = {key: f'Reviewed {key} evidence' for key in VISUAL_CHECKS}
    answer = dict(overview='Two layers create the effect in this capture.',
                  steps=[dict(text='The first layer defines the shape.',events=[21]),
                         dict(text='The second adds a soft veil.',events=[22])],
                  combined='Both blend over the same background.')
    review = dict(assessment(), visual_review='Checked the complete layered answer',
                  visual_checks=checks, reviewed_answer=answer)
    status = 'The final review is complete.'
    task_id = transport + '-layered'
    config = OrchestratorConfig(event_root=tmp_path/'events', workspace_base=tmp_path/'turns',
                               log_root=tmp_path/'logs')
    store = TaskReportStore(task_id, config.event_root)
    if transport == 'api':
        model = ToolCallingFakeModel(responses=[_message('record_task_review', review, 'review'),
                                                AIMessage(content=status)])
        engine = DeepAgentsEngine(catalog=_catalog(tmp_path), config=config,
                                  deepagents_module=deepagents, model_factory=lambda *args: model)
        profile = Profile(id='offline', preset='openai', model='offline', api_key_env='UNUSED')
    else:
        class Session:
            def __init__(self, *args, **kwargs):
                pass

            async def __aenter__(self):
                return self

            async def __aexit__(self, *args):
                pass

            async def close(self):
                pass

            async def prompt(self, text, **kwargs):
                store.record_task_review(**review)
                return PromptResult(status, [], 'end_turn', 0)

        monkeypatch.setattr('replaylab_agent.native_engine.build_native_mcp_route', lambda *args, **kwargs: None)
        monkeypatch.setattr(ProviderContext, 'agent_argv', lambda self: ['fake-agent'])
        engine = NativeAgentEngine(catalog=_catalog(tmp_path), config=config, acp_session_factory=Session)
        profile = Profile(id='native', preset='claude-code-acp', options={'allow_unsandboxed_agent': True})
    result = await engine.run(RunRequest(prompt='How is this effect made?', task_id=task_id, profile=profile))
    assert result.terminal_status == 'completed', result.error
    assert result.text.startswith(answer['overview']) and '2. The second' in result.text
    assert 'final review is complete' not in result.text
    state = store.task_review_state()
    assert state['fresh'] and state['review']['visualReview']['checks'] == checks


@pytest.mark.asyncio
@pytest.mark.parametrize("protocol", ["api", "acp", "codex"])
@pytest.mark.parametrize("follow_up", [False, True], ids=["annotation", "follow-up"])
async def test_missing_marked_implementation_code_is_repaired_in_same_turn(tmp_path, monkeypatch, protocol, follow_up):
    from src.task_completion_review import VISUAL_CHECKS
    from src.task_report import task_report_state_path

    task_id = "marked-code-delivery"
    config = OrchestratorConfig(event_root=tmp_path / "events", workspace_base=tmp_path / "turns",
                                log_root=tmp_path / "logs")
    store = TaskReportStore(task_id, config.event_root)
    source = annotation_envelope()
    source.request.content = "How is this marked effect calculated?"
    if follow_up:
        source.messages = [source.request, ConversationTurn(role="assistant", content="This is a shader effect.")]
        source.request = ConversationTurn(role="user", content="Where is the implementation code for this effect?")
    question = source.request.content
    prompt = render_conversation_prompt(source)
    checks = {key: f"Reviewed {key} against the published evidence" for key in VISUAL_CHECKS}
    answer = {"overview": "Two layers create the marked wet surface.",
              "steps": [{"text": "The first pass calculates a droplet mask.", "events": [21]},
                        {"text": "The second pass modulates the final highlight.", "events": [22]}],
              "combined": "The masks and roughness changes combine over the same baseline."}
    review = dict(assessment(), visual_review="Reviewed the comparison, flow and implementation evidence.",
                  visual_checks=checks, reviewed_answer=answer)
    comparison_titles = ["Captured baseline", "Droplets", "Streaks", "Combined result"]
    initial_visual = "a" * 64
    repaired_visual = "b" * 64
    initial_work = []
    continuation_prompts = []

    def publish_visual(implementation: bool) -> None:
        # Simulate a Host-validated report inventory. All rendering analysis and
        # comparisons already passed before the first completion attempt.
        cards = [{"type": "compare", "title": title} for title in comparison_titles]
        cards.append({"type": "diagram", "title": "Captured shader flow", "nodes": [
            {"id": f"stage-{index}", "imageCount": int(index >= 4),
             "codeBlockCount": int(implementation and index == 2)}
            for index in range(6)
        ]})
        presentation = {
            "cards": cards,
            "shaderCodeGaps": [],
            "shaderImplementationCodeCount": int(implementation),
        }
        if not follow_up:
            presentation["markedEffect"] = {"needsFinalReplay": [], "needsDiagram": False, "missingLayerViews": [],
                                            "missingFinalLayerComparisons": [], "missingInputTextures": [],
                                            "relatedEvents": [21, 22], "combinedBaselineMismatch": False}
        store.register_reply_visual(repaired_visual if implementation else initial_visual, presentation)

    def produce_first_draft() -> None:
        initial_work.append("controlled replay and capture shader analysis")
        publish_visual(implementation=False)

    def repair_draft(continuation: str) -> None:
        continuation_prompts.append(continuation)
        rejected = store.task_review_state()
        assert not rejected["fresh"] and rejected["review"] is None
        assert "implementation" in rejected["reviewError"].lower()
        assert rejected["visualPublication"]["id"] == initial_visual
        assert rejected["effectDeliveryGaps"] == ["shader-implementation"]
        assert "implementation" in continuation.lower()
        assert "same task" in continuation
        publish_visual(implementation=True)

    if protocol == "api":
        class Model(ToolCallingFakeModel):
            def _generate(self, messages, *args, **kwargs):
                if not self.seen_messages:
                    produce_first_draft()
                latest = messages[-1]
                if isinstance(latest, HumanMessage) and "completion self-review" in str(latest.content):
                    repair_draft(str(latest.content))
                return super()._generate(messages, *args, **kwargs)

        model = Model(responses=[_message("record_task_review", review, "premature"),
                                 AIMessage(content="First draft with visual comparisons and a flowchart."),
                                 _message("record_task_review", review, "complete"),
                                 AIMessage(content="Final review completed.")])
        engine = DeepAgentsEngine(catalog=_catalog(tmp_path), config=config, deepagents_module=deepagents,
                                  model_factory=lambda *args: model)
        profile = Profile(id="offline", preset="openai", model="offline", api_key_env="UNUSED")
    else:
        instances = []

        class Session:
            def __init__(self, *args, **kwargs):
                instances.append(self)

            async def __aenter__(self):
                return self

            async def __aexit__(self, *args):
                pass

            async def close(self):
                pass

            async def prompt(self, text, **kwargs):
                if not initial_work:
                    assert question in text
                    produce_first_draft()
                    with pytest.raises(ValueError, match="(?i)implementation"):
                        store.record_task_review(**review)
                    return PromptResult("First draft with visual comparisons and a flowchart.", [], "end_turn", 0)
                repair_draft(text)
                store.record_task_review(**review)
                return PromptResult("Final review completed.", [], "end_turn", 0)

            async def run(self, text, **kwargs):
                assert kwargs["keep_thread"] is True
                return await self.prompt(text, **kwargs)

        monkeypatch.setattr("replaylab_agent.native_engine.build_native_mcp_route", lambda *args, **kwargs: None)
        monkeypatch.setattr(ProviderContext, "agent_argv", lambda self: ["fake", "app-server"])
        engine = NativeAgentEngine(catalog=_catalog(tmp_path), config=config, acp_session_factory=Session,
                                   codex_connector_factory=Session)
        profile = (Profile(id="native", preset="codex") if protocol == "codex" else
                   Profile(id="native", preset="claude-code-acp", options={"allow_unsandboxed_agent": True}))

    context = {"capture": {"loaded": True, "captureSessionId": "a" * 32, "capturePath": "offline.rdc"}}
    result = await engine.run(RunRequest(prompt=prompt, task_id=task_id, profile=profile, context=context))
    assert result.terminal_status == "completed", result.error
    assert result.text.startswith(answer["overview"]) and "Final review completed." not in result.text
    assert initial_work == ["controlled replay and capture shader analysis"]
    assert len(continuation_prompts) == 1
    if protocol == "api":
        messages = model.seen_messages[-1]
        assert sum(isinstance(item, HumanMessage) and question in str(item.content) for item in messages) == 1
        assert sum(isinstance(item, ToolMessage) and item.tool_call_id == "premature" for item in messages) == 1
    else:
        assert len(instances) == 1
    state = store.task_review_state()
    assert state["fresh"] and state["review"]["visualReview"]["visualId"] == repaired_visual
    assert not state.get("effectDeliveryGaps")
    publication = state["visualPublication"]
    assert publication["shaderImplementationCodeCount"] == 1
    assert [card["title"] for card in publication["cards"] if card["type"] == "compare"] == comparison_titles
    sidecar = json.loads(task_report_state_path(config.event_root, task_id).read_text(encoding="utf-8"))
    assert sidecar["replyVisuals"] == [{"id": repaired_visual}]


def test_effect_review_rejects_no_publication_and_no_optional_review_fields(tmp_path):
    store = TaskReportStore("unpublished-effect", tmp_path / "events")
    store.begin_task_review("a" * 64, effect_explanation=True)
    with pytest.raises(ValueError, match="Captured effect explanation is missing"):
        store.record_task_review(**assessment())
    state = store.task_review_state()
    assert not state["fresh"] and state["review"] is None
    assert set(state["effectDeliveryGaps"]) == {"comparison", "diagram", "shader-implementation"}


@pytest.mark.parametrize(("question", "marked", "has_capture", "required"), [
    pytest.param("How many draw calls render this captured effect?", True, True, False, id="draw-count"),
    pytest.param("Which EID writes this texture?", True, True, False, id="lookup"),
    pytest.param("这个水滴怎么计算的？", False, True, True, id="current-capture-mechanism"),
    pytest.param("这个水滴怎么计算的？", False, False, False, id="no-capture"),
    pytest.param("这个水滴怎么计算的？只回答文字。", True, True, False, id="text-only"),
    pytest.param("How would I recreate this effect in Unity?", True, True, False, id="unity"),
])
def test_effect_delivery_scope_respects_requested_output(question, marked, has_capture, required):
    source = annotation_envelope()
    source.request.content = question
    if not marked:
        source.request.attachments.clear()
    capture = {"loaded": has_capture, "captureSessionId": "a" * 32 if has_capture else ""}
    assert requests_effect_explanation(source, None, marked_render_target=marked, capture=capture) is required


@pytest.mark.parametrize(("question", "intent", "session", "required"), [
    ("为什么这里的颜色比旁边暗？", None, "a" * 32, True),
    ("Where did the marked region disappear?", None, "a" * 32, True),
    ("查看当前事件", {"kind": "explain-current-event"}, "a" * 32, True),
    ("1?", {"kind": "explain-current-event"}, "a" * 32, False),
    ("为什么这个阶段的颜色变了？不用代码。", None, "a" * 32, True),
    ("Which EID writes this texture?", None, "a" * 32, False),
    ("为什么这里的颜色比旁边暗？只回答文字。", None, "a" * 32, False),
    ("为什么这里的颜色比旁边暗？只需要文字。", None, "a" * 32, False),
    ("Why is this area darker? No visuals.", None, "a" * 32, False),
    ("Why is this area darker?", None, "", False),
    ("How would I recreate this effect in Unity?", None, "a" * 32, False),
    ("Generate the whole-frame rendering flow", None, "a" * 32, False),
])
def test_automatic_visual_scope_preserves_factual_and_separate_workflows(question, intent, session, required):
    source = annotation_envelope()
    source.request.content = question
    capture = {"loaded": True, "captureSessionId": session}
    assert requests_visual_explanation(source, intent, marked_render_target=False, capture=capture) is required


@pytest.mark.parametrize("card", [{"type": "code"}, {"type": "diagram", "edgeCount": 0}])
def test_visual_explanation_cannot_complete_with_only_code_or_an_unconnected_node(tmp_path, card):
    store = TaskReportStore("incomplete-visual", tmp_path / "events")
    store.begin_task_review("a" * 64, visual_explanation=True)
    store.register_reply_visual("c" * 64, {"cards": [card]})
    with pytest.raises(ValueError, match="needs a published visual"):
        store.record_task_review(**assessment(), visual_review="Reviewed the preliminary card.")
    assert store.task_review_state()["visualExplanationMissing"]


@pytest.mark.asyncio
@pytest.mark.parametrize("protocol", ["api", "acp", "codex"])
async def test_capture_explanation_publishes_visual_without_a_follow_up(tmp_path, monkeypatch, protocol):
    from src.visual_replies import publish

    task_id = "automatic-visual"
    question = "Why is this area darker after the composite pass?"
    answer = "The composite pass attenuates the lit result with the mask."
    context = {"capture": {"loaded": True, "captureSessionId": "a" * 32}}
    config = OrchestratorConfig(event_root=tmp_path / "events", workspace_base=tmp_path / "turns",
                                log_root=tmp_path / "logs")
    store = TaskReportStore(task_id, config.event_root)
    review = dict(assessment(), visual_review="The connected mask and composite clarify the dark region.")
    continuations = []

    def publish_explanation(prompt):
        assert "Include a useful visual explanation in this answer" in prompt
        assert store.task_review_state()["visualExplanationMissing"]
        continuations.append(prompt)
        publication = publish(
            "Why the region darkens", [{"type": "diagram", "title": "Composite inputs", "nodes": [
                {"id": "mask", "text": "Mask", "eventId": 20},
                {"id": "composite", "text": "Composite", "eventId": 21},
            ], "edges": [["mask", "composite"]]}], context,
            capture_image=lambda *_: None, capture_mesh=lambda *_: None, authorize_file=Path,
            root=tmp_path / "visuals",
        )
        store.register_reply_visual(publication["id"], publication["presentation"])

    if protocol == "api":
        class Model(ToolCallingFakeModel):
            def _generate(self, messages, *args, **kwargs):
                if not self.seen_messages:
                    assert any("Include a useful visual explanation in this answer" in str(m.content) for m in messages)
                latest = messages[-1]
                if isinstance(latest, HumanMessage) and "completion self-review" in str(latest.content):
                    publish_explanation(str(latest.content))
                return super()._generate(messages, *args, **kwargs)

        model = Model(responses=[_message("record_task_review", assessment(), "premature"),
                                 AIMessage(content=answer),
                                 _message("record_task_review", review, "complete"),
                                 AIMessage(content=answer)])
        engine = DeepAgentsEngine(catalog=_catalog(tmp_path), config=config, deepagents_module=deepagents,
                                  model_factory=lambda *args: model)
        profile = Profile(id="offline", preset="openai", model="offline", api_key_env="UNUSED")
    else:
        class Session:
            def __init__(self, *args, **kwargs):
                self.drafted = False

            async def __aenter__(self):
                return self

            async def __aexit__(self, *args):
                pass

            async def close(self):
                pass

            async def prompt(self, text, **kwargs):
                if not self.drafted:
                    self.drafted = True
                    assert question in text and "Include a useful visual explanation" in text
                    with pytest.raises(ValueError, match="needs a published visual"):
                        store.record_task_review(**assessment())
                else:
                    publish_explanation(text)
                    store.record_task_review(**review)
                return PromptResult(answer, [], "end_turn", 0)

            async def run(self, text, **kwargs):
                assert kwargs["keep_thread"]
                return await self.prompt(text, **kwargs)

        monkeypatch.setattr("replaylab_agent.native_engine.build_native_mcp_route", lambda *args, **kwargs: None)
        monkeypatch.setattr(ProviderContext, "agent_argv", lambda self: ["fake", "app-server"])
        engine = NativeAgentEngine(catalog=_catalog(tmp_path), config=config, acp_session_factory=Session,
                                   codex_connector_factory=Session)
        profile = (Profile(id="native", preset="codex") if protocol == "codex" else
                   Profile(id="native", preset="claude-code-acp", options={"allow_unsandboxed_agent": True}))

    result = await engine.run(RunRequest(prompt=question, task_id=task_id, profile=profile, context=context))
    assert result.terminal_status == "completed" and result.text == answer
    assert len(continuations) == 1
    state = store.task_review_state()
    assert state["fresh"] and not state["visualExplanationMissing"]
    assert state["visualPublication"]["cards"][0]["edgeCount"] == 1
    assert state["visualPublication"]["shaderImplementationCodeCount"] == 0


@pytest.mark.asyncio
@pytest.mark.parametrize("missing_first", [False, True])
async def test_plain_api_answer_uses_local_review_without_host_or_extra_work(tmp_path, missing_first):
    script = ([AIMessage(content="Initial answer")] if missing_first else []) + [
        _message("record_task_review", assessment(), "review"), AIMessage(content="Reviewed answer")]
    model = ToolCallingFakeModel(responses=script)
    engine = DeepAgentsEngine(catalog=_catalog(tmp_path),
        config=OrchestratorConfig(event_root=tmp_path / "events", workspace_base=tmp_path / "turns", log_root=tmp_path / "logs"),
        deepagents_module=deepagents, model_factory=lambda *args: model)
    result = await engine.run(RunRequest(prompt="Explain a simple concept.", task_id="generic-api",
        profile=Profile(id="offline", preset="openai", model="offline", api_key_env="UNUSED")))
    assert result.terminal_status == "completed", result.error
    assert result.text == "Reviewed answer"
    assert len(model.seen_messages) == (3 if missing_first else 2)
    final = model.seen_messages[-1]
    assert sum(isinstance(item, ToolMessage) for item in final) == 1
    assert sum(isinstance(item, HumanMessage) and "completion self-review" in str(item.content) for item in final) == int(missing_first)


@pytest.mark.asyncio
async def test_api_operation_after_review_requires_fresh_review_without_repeating_operation(tmp_path):
    model = ToolCallingFakeModel(responses=[
        _message("record_task_review", assessment(), "too-early"),
        _message("write_file", {"file_path": "/note.txt", "content": "ONE WRITE"}, "write-once"),
        AIMessage(content="Done"),
        _message("record_task_review", assessment(), "current"), AIMessage(content="Current reviewed answer"),
    ])
    engine = DeepAgentsEngine(catalog=_catalog(tmp_path),
        config=OrchestratorConfig(event_root=tmp_path / "events", workspace_base=tmp_path / "turns", log_root=tmp_path / "logs"),
        deepagents_module=deepagents, model_factory=lambda *args: model)
    result = await engine.run(RunRequest(prompt="Write a temporary note.", task_id="generic-after-write",
        profile=Profile(id="offline", preset="openai", model="offline", api_key_env="UNUSED")))
    assert result.terminal_status == "completed", result.error
    retained = list((tmp_path / "turns").glob("*/agent-workspace/note.txt"))
    assert len(retained) == 1 and retained[0].read_text(encoding="utf-8") == "ONE WRITE"
    assert "Local task outputs are retained" not in result.text and "Shader draft" not in result.text
    final = model.seen_messages[-1]
    assert sum(isinstance(item, ToolMessage) and item.tool_call_id == "write-once" for item in final) == 1
    assert any(isinstance(item, HumanMessage) and "completion self-review" in str(item.content) for item in final)


@pytest.mark.asyncio
async def test_native_completed_report_survives_cleanup_and_has_output_location(tmp_path, monkeypatch):
    task_id = "native-report"
    store = TaskReportStore(task_id, tmp_path / "events")
    paths = []

    class Session:
        def __init__(self, *args, **kwargs):
            self.cwd = Path(kwargs["cwd"])
        async def __aenter__(self):
            return self
        async def __aexit__(self, *args):
            pass
        async def close(self):
            pass
        async def prompt(self, text, **kwargs):
            report = self.cwd / "report.md"
            report.write_text("Completed report", encoding="utf-8")
            paths.append(report)
            store.record_task_review(**assessment())
            return PromptResult("Saved report: " + str(report), [], "end_turn", 0)

    monkeypatch.setattr("replaylab_agent.native_engine.build_native_mcp_route", lambda *args, **kwargs: None)
    monkeypatch.setattr(ProviderContext, "agent_argv", lambda self: ["fake-agent"])
    engine = NativeAgentEngine(catalog=_catalog(tmp_path),
        config=OrchestratorConfig(event_root=tmp_path / "events", workspace_base=tmp_path / "turns", log_root=tmp_path / "logs"),
        acp_session_factory=Session)
    result = await engine.run(RunRequest(prompt="Create a report.", task_id=task_id,
        profile=Profile(id="native", preset="claude-code-acp", options={"allow_unsandboxed_agent": True})))
    assert result.terminal_status == "completed", result.error
    assert len(paths) == 1 and paths[0].read_text(encoding="utf-8") == "Completed report"
    assert str(paths[0]) in result.text and "Local task outputs are retained" not in result.text
    assert "Shader draft" not in result.text


@pytest.mark.asyncio
@pytest.mark.parametrize("invalid", [{"extra": True}, {"verdict": "complete"}])
async def test_api_malformed_review_revokes_earlier_pass_and_can_be_repaired(tmp_path, invalid):
    payload = {**assessment(), **invalid} if "extra" in invalid else invalid
    model = ToolCallingFakeModel(responses=[
        _message("record_task_review", assessment(), "earlier-pass"),
        _message("record_task_review", payload, "malformed"), AIMessage(content="Unreviewed answer"),
        _message("record_task_review", assessment(), "repaired"), AIMessage(content="Repaired review"),
    ])
    engine = DeepAgentsEngine(catalog=_catalog(tmp_path),
        config=OrchestratorConfig(event_root=tmp_path / "events", workspace_base=tmp_path / "turns", log_root=tmp_path / "logs"),
        deepagents_module=deepagents, model_factory=lambda *args: model)
    result = await engine.run(RunRequest(prompt="Explain a concept.", task_id="malformed-api",
        profile=Profile(id="offline", preset="openai", model="offline", api_key_env="UNUSED")))
    assert result.terminal_status == "completed" and result.text == "Repaired review", result.error
    assert any(isinstance(item, HumanMessage) and "completion self-review" in str(item.content) for item in model.seen_messages[-1])


@pytest.mark.asyncio
async def test_plain_text_needs_work_is_repaired_without_inventing_work_tools(tmp_path):
    initial = assessment("needs_work")
    initial.update(findings=["Missing the example"], next_actions=["Add the example to the answer"])
    model = ToolCallingFakeModel(responses=[
        _message("record_task_review", initial, "gap"), AIMessage(content="Initial explanation"),
        _message("record_task_review", assessment(), "repaired"), AIMessage(content="Explanation and example"),
    ])
    engine = DeepAgentsEngine(catalog=_catalog(tmp_path),
        config=OrchestratorConfig(event_root=tmp_path / "events", workspace_base=tmp_path / "turns", log_root=tmp_path / "logs"),
        deepagents_module=deepagents, model_factory=lambda *args: model)
    result = await engine.run(RunRequest(prompt="Explain with an example.", task_id="plain-repair",
        profile=Profile(id="offline", preset="openai", model="offline", api_key_env="UNUSED")))
    assert result.terminal_status == "completed" and result.text == "Explanation and example", result.error
    assert {item.name for item in model.seen_messages[-1] if isinstance(item, ToolMessage)} == {"record_task_review"}


@pytest.mark.asyncio
async def test_api_blocked_review_continues_same_graph_to_untried_recovery(tmp_path):
    initial = assessment("blocked")
    initial.update(blocker="An alternate evidence path has not been checked", next_actions=["Use the available alternate path"])
    model = ToolCallingFakeModel(responses=[
        _message("record_task_review", initial, "initial-blocked"), AIMessage(content="Incomplete result"),
        _message("write_file", {"file_path": "/recovered.md", "content": "Recovered delivery"}, "recovery-once"),
        _message("record_task_review", assessment(), "recovered-review"), AIMessage(content="Recovered completed result"),
    ])
    engine = DeepAgentsEngine(catalog=_catalog(tmp_path),
        config=OrchestratorConfig(event_root=tmp_path / "events", workspace_base=tmp_path / "turns", log_root=tmp_path / "logs"),
        deepagents_module=deepagents, model_factory=lambda *args: model)
    result = await engine.run(RunRequest(prompt="Create the requested delivery.", task_id="api-blocker-recovery",
        profile=Profile(id="offline", preset="openai", model="offline", api_key_env="UNUSED")))
    assert result.terminal_status == "completed" and "Recovered completed result" in result.text, result.error
    messages = model.seen_messages[-1]
    assert sum(isinstance(item, ToolMessage) and item.tool_call_id == "recovery-once" for item in messages) == 1
    assert sum(isinstance(item, HumanMessage) and "Reassess the reported blocker" in str(item.content) for item in messages) == 1
    assert sum(isinstance(item, HumanMessage) and "Create the requested delivery." in str(item.content) for item in messages) == 1


@pytest.mark.asyncio
@pytest.mark.parametrize("protocol", ["acp", "codex"])
async def test_native_blocked_review_recovers_without_restarting_agent(tmp_path, monkeypatch, protocol):
    task_id = "native-recovery"
    store = TaskReportStore(task_id, tmp_path / "events")
    prompts, instances = [], []

    class Session:
        def __init__(self, *args, **kwargs):
            instances.append(self)
        async def __aenter__(self):
            return self
        async def __aexit__(self, *args):
            pass
        async def close(self):
            pass
        async def prompt(self, text, **kwargs):
            prompts.append(text)
            if len(prompts) == 1:
                payload = assessment("blocked")
                payload.update(blocker="Untried authorized alternative", next_actions=["Inspect alternate evidence"])
                store.record_task_review(**payload)
            else:
                assert "Reassess the reported blocker" in text
                kwargs["on_timeline"]({"activityId": "recovery-work", "activityKind": "commandExecution",
                    "status": "completed", "workIdentity": "b" * 64})
                store.record_task_review(**assessment())
            return PromptResult("Recovered answer", ["Recovered answer"], "end_turn", 0)
        async def run(self, text, **kwargs):
            assert kwargs["keep_thread"] is True
            return await self.prompt(text, **kwargs)

    monkeypatch.setattr("replaylab_agent.native_engine.build_native_mcp_route", lambda *args, **kwargs: None)
    monkeypatch.setattr(ProviderContext, "agent_argv", lambda self: ["fake", "app-server"])
    engine = NativeAgentEngine(catalog=_catalog(tmp_path),
        config=OrchestratorConfig(event_root=tmp_path / "events", workspace_base=tmp_path / "turns", log_root=tmp_path / "logs"),
        acp_session_factory=Session, codex_connector_factory=Session)
    result = await engine.run(RunRequest(prompt="Complete this task.", task_id=task_id,
        profile=Profile(id="native", preset="codex" if protocol == "codex" else "claude-code-acp",
                        options={} if protocol == "codex" else {"allow_unsandboxed_agent": True})))
    assert result.terminal_status == "completed", result.error
    assert len(instances) == 1 and len(prompts) == 2


@pytest.mark.asyncio
@pytest.mark.parametrize("protocol", ["acp", "codex"])
async def test_native_complete_source_continues_only_missing_panel_publication(tmp_path, monkeypatch, protocol):
    task_id = "native-semantic-delivery"
    store = TaskReportStore(task_id, tmp_path / "events")
    prompts, instances, publications = [], [], []
    target = {"workspacePath": "shader", "sourceSha256": "a" * 64,
              "changed": True, "fresh": True, "saved": True,
              "review": {"verdict": "complete"},
              "cbufferSemanticDelivery": {"required": True, "status": "pending", "sourceSha256": "a" * 64,
                  "bindingCoverage": {"bindingCount": 5, "reviewedBindingCount": 1},
                  "resourceNamingDelivery": {"required": True, "status": "pending", "sourceSha256": "a" * 64}}}

    class Session:
        def __init__(self, *args, **kwargs):
            instances.append(self)
        async def __aenter__(self):
            return self
        async def __aexit__(self, *args):
            pass
        async def close(self):
            pass
        async def prompt(self, text, **kwargs):
            prompts.append(text)
            if len(prompts) > 1:
                assert "publish_cbuffer_aliases" in text
                assert "do not rewrite source, repeat source review, compile" in text
                assert "record_shader_resource_naming_review" in text
                publications.append("a" * 64)
                target["cbufferSemanticDelivery"]["bindingCoverage"]["reviewedBindingCount"] = min(5, len(prompts) * 2 - 1)
                if len(prompts) == 4:
                    target["cbufferSemanticDelivery"]["status"] = "complete"
                    target["cbufferSemanticDelivery"]["resourceNamingDelivery"]["status"] = "complete"
            store.record_task_review(**assessment())
            return PromptResult("Source and panel delivery complete", [], "end_turn", 0)
        async def run(self, text, **kwargs):
            assert kwargs["keep_thread"] is True
            return await self.prompt(text, **kwargs)

    monkeypatch.setattr("replaylab_agent.native_engine.review_state", lambda _store: {"targets": [target]})
    monkeypatch.setattr("replaylab_agent.native_engine.build_native_mcp_route", lambda *args, **kwargs: None)
    monkeypatch.setattr(ProviderContext, "agent_argv", lambda self: ["fake", "app-server"])
    engine = NativeAgentEngine(catalog=_catalog(tmp_path),
        config=OrchestratorConfig(event_root=tmp_path / "events", workspace_base=tmp_path / "turns", log_root=tmp_path / "logs"),
        acp_session_factory=Session, codex_connector_factory=Session)
    result = await engine.run(RunRequest(prompt="Organize this Shader.", task_id=task_id,
        profile=Profile(id="native", preset="codex" if protocol == "codex" else "claude-code-acp",
                        options={} if protocol == "codex" else {"allow_unsandboxed_agent": True})))
    assert result.terminal_status == "completed", result.error
    assert len(instances) == 1 and len(prompts) == 4
    assert publications == ["a" * 64] * 3


@pytest.mark.asyncio
async def test_api_same_graph_finishes_all_binding_naming_without_replaying_source(tmp_path, monkeypatch):
    target = {"workspacePath": "shader", "sourceSha256": "a" * 64, "changed": True,
              "fresh": True, "saved": True, "review": {"verdict": "complete"}}
    pending_counts = iter([1, 3, 5, 5])
    reads = []

    def current_state(_store):
        count = next(pending_counts)
        reads.append(count)
        complete = len(reads) == 4
        return {"targets": [{**target, "cbufferSemanticDelivery": {
            "required": True, "status": "complete" if complete else "pending", "sourceSha256": "a" * 64,
            "bindingCoverage": {"bindingCount": 5, "reviewedBindingCount": count},
            "resourceNamingDelivery": {"required": True, "status": "complete" if complete else "pending",
                                       "sourceSha256": "a" * 64}}}]}

    monkeypatch.setattr("replaylab_agent.deep_engine.review_state", current_state)
    model = ToolCallingFakeModel(responses=[item for index in range(4) for item in (
        _message("record_task_review", assessment(), "review-" + str(index)), AIMessage(content="Delivery updated"))])
    engine = DeepAgentsEngine(catalog=_catalog(tmp_path),
        config=OrchestratorConfig(event_root=tmp_path / "events", workspace_base=tmp_path / "turns", log_root=tmp_path / "logs"),
        deepagents_module=deepagents, model_factory=lambda *args: model)
    result = await engine.run(RunRequest(prompt="整理 shader", task_id="api-all-binding-naming",
        profile=Profile(id="offline", preset="openai", model="offline", api_key_env="UNUSED")))
    assert result.terminal_status == "completed", result.error
    assert reads == [1, 3, 5, 5]
    final = model.seen_messages[-1]
    continuations = [str(item.content) for item in final if isinstance(item, HumanMessage)
                     and "record_shader_resource_naming_review" in str(item.content)]
    assert len(continuations) == 3
    assert all("do not rewrite source, repeat source review, compile" in text for text in continuations)
    assert {item.name for item in final if isinstance(item, ToolMessage)} == {"record_task_review"}


@pytest.mark.asyncio
@pytest.mark.parametrize("protocol", ["acp", "codex"])
@pytest.mark.parametrize("mode", ["complete", "missing", "stale", "blocked"])
async def test_native_generic_review_reuses_session_and_reports_honest_outcome(tmp_path, monkeypatch, protocol, mode):
    task_id = "native-general"
    calls = []
    instances = []
    store = TaskReportStore(task_id, tmp_path / "events")

    class Session:
        def __init__(self, *args, **kwargs):
            instances.append(self)
        async def __aenter__(self):
            return self
        async def __aexit__(self, *args):
            pass
        async def close(self):
            pass
        async def prompt(self, text, **kwargs):
            calls.append(text)
            if len(calls) == 1 and mode == "stale":
                store.record_task_review(**assessment())
                kwargs["on_timeline"]({"activityId": "actual-work", "activityKind": "commandExecution", "status": "completed", "workIdentity": "a" * 64})
            if len(calls) == 2 and mode != "missing":
                payload = assessment()
                if mode == "blocked":
                    payload.update(verdict="blocked", blocker="Required user input is unavailable")
                store.record_task_review(**payload)
            return PromptResult("Provider answer", ["Provider answer"], "end_turn", 0)
        async def run(self, text, **kwargs):
            assert kwargs["keep_thread"] is True
            return await self.prompt(text, **kwargs)

    monkeypatch.setattr("replaylab_agent.native_engine.build_native_mcp_route", lambda *args, **kwargs: None)
    monkeypatch.setattr(ProviderContext, "agent_argv", lambda self: ["fake", "app-server"])
    engine = NativeAgentEngine(catalog=_catalog(tmp_path),
        config=OrchestratorConfig(event_root=tmp_path / "events", workspace_base=tmp_path / "turns", log_root=tmp_path / "logs"),
        acp_session_factory=Session, codex_connector_factory=Session)
    result = await engine.run(RunRequest(prompt="Answer this question.", task_id=task_id,
        profile=Profile(id="native", preset="codex" if protocol == "codex" else "claude-code-acp", options={} if protocol == "codex" else {"allow_unsandboxed_agent": True})))
    assert len(instances) == 1 and len(calls) == (3 if mode == "blocked" else 2), result.error
    assert result.terminal_status == ("partial" if mode in {"missing", "blocked"} else "completed"), result.error
    if mode == "blocked":
        # The public answer keeps the honest status, provider answer and cause;
        # the review evidence stays in the record instead of becoming a second
        # generated answer in both native transports.
        assert result.text == (
            "The task is incomplete.\n\nProvider answer\n\n"
            "Reason: Required user input is unavailable"
        )
        state = store.task_review_state()
        assert state["fresh"] is True
        assert state["review"]["verdict"] == "blocked"
        assert state["review"]["blocker"] == "Required user input is unavailable"
        assert state["review"]["criteria"] == assessment()["criteria"]
        assert "requested explanation" not in result.text


@pytest.mark.asyncio
@pytest.mark.parametrize("invalid", [{"extra": True}, {"verdict": "complete"}])
async def test_native_local_only_proxy_exposes_and_records_review_without_capture(tmp_path, invalid):
    from mcp import ClientSession, StdioServerParameters
    from mcp.client.stdio import stdio_client
    task_id = "proxy-general"
    store = TaskReportStore(task_id, tmp_path / "events")
    store.begin_task_review("a" * 64)
    workspace = tmp_path / "workspace"
    workspace.mkdir()
    context = ProviderContext(profile=Profile(id="native", preset="codex"), task_id=task_id,
                              model="", instance_id="", context={}, intent=None)
    route = build_native_mcp_route(context, workspace=workspace, event_root=tmp_path / "events", allowed_effects=())
    assert route is not None and "--host" not in route.args
    assert "record_task_review" in route.visible_tools
    async with stdio_client(StdioServerParameters(command=route.command, args=list(route.args), env={**os.environ, **route.env})) as streams:
        async with ClientSession(*streams) as client:
            await client.initialize()
            assert "record_task_review" in {tool.name for tool in (await client.list_tools()).tools}
            result = await client.call_tool("record_task_review", assessment())
            assert not result.isError, result
            assert store.task_review_state()["fresh"] is True
            payload = {**assessment(), **invalid} if "extra" in invalid else invalid
            failed = await client.call_tool("record_task_review", payload)
            assert failed.isError
            invalidated = store.task_review_state()
            assert not invalidated["fresh"] and invalidated["review"] is None
            assert invalidated["reviewError"]
            repaired = await client.call_tool("record_task_review", assessment())
            assert not repaired.isError
    state = store.task_review_state()
    assert state["fresh"] is True and state["review"]["verdict"] == "complete"
