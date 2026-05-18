"""Factory helpers for building the Deep Agents runtime."""

from __future__ import annotations

from dataclasses import dataclass
import json
import os
import re
from typing import Any, Callable

from deepagents import FilesystemPermission, create_deep_agent
from deepagents.backends import FilesystemBackend
from langchain_core.messages import AIMessage, BaseMessage
from langchain_openai import ChatOpenAI
from langgraph.checkpoint.memory import MemorySaver

from runtime.host.agent.orchestrator import (
    AUTO_MODE,
    AgentInvocationResult,
    ApprovalHandler,
    run_task_with_mode,
)
from runtime.host.agent.fallbacks import FallbackTrace, try_handle_runtime_error
from runtime.host.agent.prompts import build_system_prompt
from runtime.host.audit.store import (
    create_audit_record,
    mark_audit_failed,
    mark_audit_succeeded,
    save_audit_record,
)
from runtime.host.config.models import RuntimeConfig
from runtime.host.session.store import (
    create_session_record,
    mark_session_failed,
    mark_session_succeeded,
    save_session_record,
)
from runtime.host.tools.command import create_run_command_tool
from runtime.host.tools.project_tools import create_project_tools


@dataclass(slots=True)
class AgentRuntime:
    """Thin wrapper around the compiled Deep Agents graph."""

    graph: Any
    config: RuntimeConfig

    def invoke(
        self,
        prompt: str,
        thread_id: str = "default",
        mode: str = AUTO_MODE,
        reporter: Callable[[str], None] | None = None,
        approval_handler: ApprovalHandler | None = None,
    ) -> AgentInvocationResult:
        session = create_session_record(
            config=self.config,
            prompt=prompt,
            thread_id=thread_id,
        )
        audit = create_audit_record(
            config=self.config,
            session_id=session.session_id,
            thread_id=thread_id,
            prompt=prompt,
            started_at=session.started_at,
        )
        save_session_record(self.config, session)
        save_audit_record(self.config, audit)

        try:
            invocation = run_task_with_mode(
                graph=self.graph,
                prompt=prompt,
                thread_id=thread_id,
                requested_mode=mode,
                extract_text=extract_result_text,
                reporter=reporter,
                approval_handler=approval_handler,
            )
            invocation.summary_text = summarize_text(
                invocation.final_text,
                max_chars=self.config.response_summary_max_chars,
            )
            session.metadata["execution"] = invocation.trace.to_dict()
            session.metadata["response_summary"] = invocation.summary_text
            audit.metadata["execution"] = invocation.trace.to_dict()
            audit.metadata["response_summary"] = invocation.summary_text
            audit.tool_log = invocation.trace.tool_events
            mark_session_succeeded(session, invocation.final_text)
            mark_audit_succeeded(audit, invocation.final_text, session.updated_at)
            save_session_record(self.config, session)
            save_audit_record(self.config, audit)
            return invocation
        except Exception as exc:
            fallback = try_handle_runtime_error(exc, reporter=reporter)
            if fallback is not None:
                trace = FallbackTrace(
                    requested_mode=mode,
                    resolved_mode=mode,
                    category=fallback.category,
                    summary=fallback.summary,
                    tool_events=[],
                )
                invocation = AgentInvocationResult(
                    raw_result={"error": str(exc), "fallback_category": fallback.category},
                    final_text=fallback.user_message,
                    trace=trace,
                    summary_text=summarize_text(
                        fallback.user_message,
                        max_chars=self.config.response_summary_max_chars,
                    ),
                )
                session.metadata["execution"] = invocation.trace.to_dict()
                session.metadata["response_summary"] = invocation.summary_text
                audit.metadata["execution"] = invocation.trace.to_dict()
                audit.metadata["response_summary"] = invocation.summary_text
                mark_session_succeeded(session, invocation.final_text)
                mark_audit_succeeded(audit, invocation.final_text, session.updated_at)
                save_session_record(self.config, session)
                save_audit_record(self.config, audit)
                return invocation

            message = str(exc)
            mark_session_failed(session, message)
            mark_audit_failed(audit, message, session.updated_at)
            save_session_record(self.config, session)
            save_audit_record(self.config, audit)
            raise

    def render_result(self, result: Any) -> str:
        if isinstance(result, AgentInvocationResult):
            return result.final_text
        return extract_result_text(result)


def build_agent_runtime(config: RuntimeConfig) -> AgentRuntime:
    backend = FilesystemBackend(
        root_dir=str(config.workspace_root),
        virtual_mode=True,
    )
    checkpointer = MemorySaver()
    command_tool = create_run_command_tool(config)
    project_tools = create_project_tools(config)
    model = resolve_model(config)

    graph = create_deep_agent(
        model=model,
        backend=backend,
        system_prompt=build_system_prompt(config),
        memory=config.memory_files,
        tools=[command_tool, *project_tools],
        permissions=build_permissions(),
        interrupt_on=build_interrupt_policy(),
        checkpointer=checkpointer,
    )
    return AgentRuntime(graph=graph, config=config)


def build_permissions() -> list[FilesystemPermission]:
    """Restrict built-in filesystem tools to the workspace and deny common secrets."""

    return [
        FilesystemPermission(
            operations=["read", "write"],
            paths=["/.env", "/.env.*", "/**/.env", "/**/.env.*"],
            mode="deny",
        ),
        FilesystemPermission(
            operations=["read", "write"],
            paths=["/**"],
            mode="allow",
        ),
    ]


def build_interrupt_policy() -> dict[str, bool]:
    """Wire built-in file approvals and the controlled shell tool approval."""

    return {
        "read_file": False,
        "glob": False,
        "grep": False,
        "ls": False,
        "write_file": True,
        "edit_file": True,
        "run_command": True,
        "list_directory": False,
        "glob_search": False,
        "rg_search": False,
        "read_text_file": False,
        "write_text_file": True,
        "replace_text_in_file": True,
        "make_directory": True,
        "move_path": True,
        "delete_path": True,
    }


def extract_result_text(result: Any) -> str:
    if isinstance(result, str):
        return result

    extracted = extract_final_ai_message_text(result)
    if extracted is not None:
        return extracted

    if isinstance(result, dict):
        try:
            return json.dumps(result, ensure_ascii=False, indent=2)
        except TypeError:
            return str(result)
    return str(result)


def summarize_text(text: str, max_chars: int = 50) -> str:
    limit = max(1, max_chars)
    normalized = normalize_summary_source(text)
    if not normalized:
        return ""

    sentences = split_summary_sentences(normalized)
    best = ""
    for sentence in sentences:
        candidate = sentence.strip()
        if not candidate:
            continue
        if len(candidate) <= limit:
            best = candidate
            break

    if not best:
        best = sentences[0].strip() if sentences else normalized

    if len(best) <= limit:
        return best

    compact = compact_summary_text(best)
    if len(compact) <= limit:
        return compact

    trimmed = compact[:limit].rstrip()
    return trimmed or compact[:limit]


def normalize_summary_source(text: str) -> str:
    normalized = text.replace("\r\n", "\n").replace("\r", "\n")
    normalized = re.sub(r"```.*?```", " ", normalized, flags=re.DOTALL)
    normalized = re.sub(r"`([^`]*)`", r"\1", normalized)
    normalized = re.sub(r"^\s{0,3}(#{1,6}|\-|\*|\d+\.)\s*", "", normalized, flags=re.MULTILINE)
    normalized = re.sub(r"\s+", " ", normalized)
    return normalized.strip()


def split_summary_sentences(text: str) -> list[str]:
    parts = re.split(r"(?<=[。！？!?；;.\n])\s+", text)
    return [part for part in parts if part.strip()]


def compact_summary_text(text: str) -> str:
    compact = text.strip()
    compact = re.sub(r"\s+", " ", compact)
    compact = re.sub(r"[：:]\s+", ":", compact)
    compact = re.sub(r"\s*([，。！？；,.!?;])\s*", r"\1", compact)
    return compact


def resolve_model(config: RuntimeConfig) -> str | ChatOpenAI:
    if should_use_external_openai_compatible_model(config):
        api_key = os.getenv(config.model_api_key_env)
        if not api_key:
            raise RuntimeError(
                f"External model fallback is enabled but {config.model_api_key_env} is not set."
            )

        return ChatOpenAI(
            model=extract_model_name(config.model),
            api_key=api_key,
            base_url=config.model_base_url,
            timeout=float(config.model_timeout_seconds),
            max_retries=config.model_max_retries,
        )

    return config.model


def should_use_external_openai_compatible_model(config: RuntimeConfig) -> bool:
    if not config.use_external_model_fallback:
        return False
    if not config.model_base_url:
        return False
    return config.model_provider.lower() in {
        "openai",
        "openai_compatible",
        "compatible",
        "deepseek",
    }


def extract_model_name(model: str) -> str:
    if ":" in model:
        return model.split(":", 1)[1]
    return model


def extract_final_ai_message_text(result: Any) -> str | None:
    messages = None

    if isinstance(result, dict):
        candidate = result.get("messages")
        if isinstance(candidate, list):
            messages = candidate
    elif isinstance(result, list):
        messages = result

    if not messages:
        return None

    for message in reversed(messages):
        if not isinstance(message, BaseMessage):
            continue
        if not isinstance(message, AIMessage):
            continue

        text = normalize_message_content(message.content)
        if text:
            return text

    return None


def normalize_message_content(content: Any) -> str:
    if isinstance(content, str):
        return content.strip()

    if isinstance(content, list):
        parts: list[str] = []
        for item in content:
            if isinstance(item, str):
                stripped = item.strip()
                if stripped:
                    parts.append(stripped)
                continue

            if isinstance(item, dict):
                text = item.get("text")
                if isinstance(text, str) and text.strip():
                    parts.append(text.strip())

        return "\n".join(parts).strip()

    return ""
