"""Formatting helpers for CLI and Markdown execution views."""

from __future__ import annotations

from dataclasses import dataclass
import re
from typing import Callable

from runtime.host.agent.orchestrator import AgentInvocationResult, PLAN_EXECUTE_MODE, REACT_MODE


OUTPUT_FORMAT_TERMINAL = "terminal"
OUTPUT_FORMAT_MARKDOWN = "markdown"
OUTPUT_FORMAT_PLAIN = "plain"

MODE_LABELS = {
    "auto": "Auto",
    PLAN_EXECUTE_MODE: "Plan+Execute",
    REACT_MODE: "ReAct",
}

STATUS_LABELS = {
    "done": "Done",
    "needs_followup": "Needs Follow-up",
}


@dataclass(slots=True)
class TerminalProgressReporter:
    """Pretty-print orchestration progress for terminal output."""

    writer: Callable[[str], None] = print

    def __call__(self, line: str) -> None:
        for formatted_line in format_progress_line_for_terminal(line):
            self.writer(formatted_line)


def format_progress_line_for_terminal(line: str) -> list[str]:
    stripped = line.strip()
    if not stripped:
        return [""]

    mode_match = re.match(r"^\[mode\]\s+(.+)$", stripped)
    if mode_match:
        mode = format_mode_label(mode_match.group(1))
        return [
            "",
            "=" * 64,
            f"Mode: {mode}",
            "=" * 64,
        ]

    if stripped == "[plan] Checklist":
        return [
            "",
            "Plan",
            "-" * 64,
        ]

    plan_match = re.match(r"^\[plan:(\d+)\]\s+(.+)$", stripped)
    if plan_match:
        return [f"{plan_match.group(1)}. {plan_match.group(2)}"]

    execute_match = re.match(r"^\[execute:(\d+)\]\s+(.+)$", stripped)
    if execute_match:
        return [
            "",
            f"Step {execute_match.group(1)}",
            f"  Task   : {execute_match.group(2)}",
        ]

    reflect_match = re.match(
        r"^\[reflect:(\d+)\]\s+status=(.+?);\s+summary=(.+?);\s+next=(.+)$",
        stripped,
    )
    if reflect_match:
        return [
            f"  Status : {format_status_label(reflect_match.group(2))}",
            f"  Summary: {reflect_match.group(3)}",
            f"  Next   : {reflect_match.group(4)}",
        ]

    react_iteration_match = re.match(r"^\[react:(\d+)\]\s+(.+)$", stripped)
    if react_iteration_match:
        return [
            "",
            f"Iteration {react_iteration_match.group(1)}",
            f"  State  : {react_iteration_match.group(2)}",
        ]

    react_notice_match = re.match(r"^\[react\]\s+(.+)$", stripped)
    if react_notice_match:
        return [
            "",
            f"ReAct: {react_notice_match.group(1)}",
        ]

    thinking_match = re.match(r"^\[thinking\]\s+calling tools:\s+(.+)$", stripped)
    if thinking_match:
        return [f"  Tools  : {thinking_match.group(1)}"]

    tool_match = re.match(r"^\[tool:([^\]]+)\]\s+(.+)$", stripped)
    if tool_match:
        return [f"  Tool   : {tool_match.group(1)} -> {tool_match.group(2)}"]

    assistant_match = re.match(r"^\[assistant\]\s+(.+)$", stripped)
    if assistant_match:
        return [f"  Note   : {assistant_match.group(1)}"]

    return [stripped]


def render_invocation_result(result: AgentInvocationResult, output_format: str) -> str:
    if output_format == OUTPUT_FORMAT_MARKDOWN:
        return render_markdown_result(result)
    if output_format == OUTPUT_FORMAT_PLAIN:
        return result.final_text
    return render_terminal_result(result)


def render_terminal_result(result: AgentInvocationResult) -> str:
    final_text = normalize_block_text(result.final_text) or "(empty response)"
    lines = [
        "",
        "=" * 64,
        "CardAgent Result",
        "=" * 64,
        f"Requested mode: {format_mode_label(result.trace.requested_mode)}",
        f"Resolved mode : {format_mode_label(result.trace.resolved_mode)}",
    ]

    if result.trace.plan_steps:
        lines.extend(
            [
                "",
                "Plan Summary",
                "-" * 64,
            ]
        )
        for index, step in enumerate(result.trace.plan_steps, start=1):
            lines.append(f"{index}. {step}")

    if result.trace.plan_outcomes:
        lines.extend(
            [
                "",
                "Execution Summary",
                "-" * 64,
            ]
        )
        for item in result.trace.plan_outcomes:
            lines.append(f"Step {item.step_number}: {item.step_text}")
            lines.append(f"  Status : {format_status_label(item.status)}")
            lines.append(f"  Summary: {item.summary}")
            lines.append(f"  Next   : {item.next_focus}")

    if result.trace.react_iterations:
        lines.extend(
            [
                "",
                "ReAct Summary",
                "-" * 64,
            ]
        )
        for item in result.trace.react_iterations:
            continue_text = "yes" if item.continue_running else "no"
            lines.append(f"Iteration {item.iteration}")
            lines.append(f"  Continue: {continue_text}")
            lines.append(f"  Summary : {item.summary}")
            lines.append(f"  Next    : {item.next_focus}")
            if not item.continue_running and normalize_block_text(item.final_response):
                lines.append("  Final   :")
                for final_line in normalize_block_text(item.final_response).splitlines():
                    lines.append(f"    {final_line}")

    lines.extend(
        [
            "",
            "Final Response",
            "-" * 64,
            final_text,
            "=" * 64,
        ]
    )
    return "\n".join(lines)


def render_markdown_result(result: AgentInvocationResult) -> str:
    final_text = normalize_block_text(result.final_text) or "(empty response)"
    lines = [
        "# CardAgent Run",
        "",
        f"- Requested mode: `{result.trace.requested_mode}`",
        f"- Resolved mode: `{result.trace.resolved_mode}`",
    ]

    if result.trace.plan_steps:
        lines.extend(
            [
                "",
                "## Plan",
                "",
            ]
        )
        for index, step in enumerate(result.trace.plan_steps, start=1):
            lines.append(f"{index}. {step}")

    if result.trace.plan_outcomes:
        lines.extend(
            [
                "",
                "## Execution",
                "",
            ]
        )
        for item in result.trace.plan_outcomes:
            lines.extend(
                [
                    f"### Step {item.step_number}",
                    "",
                    f"- Task: {item.step_text}",
                    f"- Status: `{item.status}`",
                    f"- Summary: {item.summary}",
                    f"- Next: {item.next_focus}",
                    "",
                ]
            )

    if result.trace.react_iterations:
        lines.extend(
            [
                "",
                "## ReAct Iterations",
                "",
            ]
        )
        for item in result.trace.react_iterations:
            continue_text = "yes" if item.continue_running else "no"
            final_response = normalize_block_text(item.final_response)
            lines.extend(
                [
                    f"### Iteration {item.iteration}",
                    "",
                    f"- Continue: `{continue_text}`",
                    f"- Summary: {item.summary}",
                    f"- Next: {item.next_focus}",
                ]
            )
            if not item.continue_running and final_response:
                lines.extend(
                    [
                        "- Final:",
                        "",
                    ]
                )
                for final_line in final_response.splitlines():
                    lines.append(f"  {final_line}")
            lines.append("")

    lines.extend(
        [
            "",
            "## Final Response",
            "",
            final_text,
            "",
        ]
    )
    return "\n".join(lines).strip() + "\n"


def format_mode_label(mode: str) -> str:
    return MODE_LABELS.get(mode, mode)


def format_status_label(status: str) -> str:
    return STATUS_LABELS.get(status, status)


def normalize_block_text(text: str) -> str:
    return text.replace("\r\n", "\n").replace("\r", "\n").strip()
