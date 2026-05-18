"""Prompt rewrite helpers for the CardAgent CLI."""

from __future__ import annotations

from dataclasses import dataclass
import re

from runtime.host.agent.orchestrator import AUTO_MODE, PLAN_EXECUTE_MODE, REACT_MODE
from runtime.host.config.models import RuntimeConfig


PROMPT_REWRITE_AUTO = "auto"
PROMPT_REWRITE_ON = "on"
PROMPT_REWRITE_OFF = "off"


@dataclass(slots=True)
class PromptRewriteResult:
    original_prompt: str
    rewritten_prompt: str
    rewrite_applied: bool
    rewrite_notes: list[str]


def rewrite_prompt_for_cli(
    prompt: str,
    config: RuntimeConfig,
    mode: str,
    rewrite_mode: str,
) -> PromptRewriteResult:
    normalized_rewrite_mode = normalize_prompt_rewrite_mode(rewrite_mode)
    normalized_mode = normalize_mode(mode)
    notes: list[str] = []

    if normalized_rewrite_mode == PROMPT_REWRITE_OFF:
        return PromptRewriteResult(
            original_prompt=prompt,
            rewritten_prompt=prompt,
            rewrite_applied=False,
            rewrite_notes=[],
        )

    should_rewrite = normalized_rewrite_mode == PROMPT_REWRITE_ON or should_auto_rewrite(prompt)
    if not should_rewrite:
        return PromptRewriteResult(
            original_prompt=prompt,
            rewritten_prompt=prompt,
            rewrite_applied=False,
            rewrite_notes=[],
        )

    lines = [
        prompt.strip(),
        "",
        "Runtime CLI context:",
        f"- Workspace root: {config.workspace_root}",
        f"- Preferred execution mode: {normalized_mode}",
        "- Use UTF-8 for all text IO and preserve Chinese content correctly.",
        "- Keep changes minimal and safe.",
    ]
    notes.append("added runtime CLI context")

    if normalized_mode == PLAN_EXECUTE_MODE:
        lines.append("- This should be handled as a larger task: plan first, then execute step by step.")
        notes.append("reinforced plan-execute preference")
    elif normalized_mode == REACT_MODE:
        lines.append("- This should be handled as a focused task: inspect context, act, reflect, and stop when done.")
        notes.append("reinforced react preference")
    else:
        lines.append("- Automatically choose between Plan+Execute and ReAct based on task complexity.")
        notes.append("reinforced auto mode selection")

    rewritten = "\n".join(lines).strip()
    return PromptRewriteResult(
        original_prompt=prompt,
        rewritten_prompt=rewritten,
        rewrite_applied=rewritten != prompt,
        rewrite_notes=notes,
    )


def normalize_prompt_rewrite_mode(value: str | None) -> str:
    normalized = (value or PROMPT_REWRITE_AUTO).strip().lower()
    if normalized in {PROMPT_REWRITE_ON, PROMPT_REWRITE_OFF, PROMPT_REWRITE_AUTO}:
        return normalized
    return PROMPT_REWRITE_AUTO


def should_auto_rewrite(prompt: str) -> bool:
    stripped = prompt.strip()
    if not stripped:
        return False
    if stripped.startswith("/"):
        return False
    if len(stripped) >= 24:
        return True
    return bool(re.search(r"[\u4e00-\u9fffA-Za-z].*[\s,，。:：].*", stripped))


def normalize_mode(mode: str | None) -> str:
    normalized = (mode or AUTO_MODE).strip().lower()
    if normalized in {"plan", "plan_execute", "plan-execute"}:
        return PLAN_EXECUTE_MODE
    if normalized == REACT_MODE:
        return REACT_MODE
    return AUTO_MODE
