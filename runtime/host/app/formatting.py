"""Formatting helpers for CLI and Markdown execution views."""

from __future__ import annotations

from dataclasses import dataclass
import json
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

BLOCK_WIDTH = 72


@dataclass(slots=True)
class TerminalProgressReporter:
    """Pretty-print orchestration progress for terminal output."""

    writer: Callable[[str], None] = print

    def __call__(self, line: str) -> None:
        for formatted_line in format_progress_line_for_terminal(line):
            self.writer(formatted_line)


def print_cli_banner(title: str, writer: Callable[[str], None] = print) -> None:
    writer("")
    writer("=" * BLOCK_WIDTH)
    writer(title)
    writer("=" * BLOCK_WIDTH)


def print_cli_block(title: str, lines: list[str], writer: Callable[[str], None] = print) -> None:
    writer("")
    writer("+" + "-" * (BLOCK_WIDTH - 2) + "+")
    writer(f"| {title}")
    writer("|" + "-" * (BLOCK_WIDTH - 2))
    for line in lines:
        if not line:
            writer("|")
            continue
        if should_preserve_block_line(line):
            writer(f"| {line}")
            continue
        for wrapped in wrap_text_block(line, width=BLOCK_WIDTH - 4):
            writer(f"| {wrapped}")
    writer("+" + "-" * (BLOCK_WIDTH - 2) + "+")


def print_cli_key_values(items: dict[str, str], writer: Callable[[str], None] = print) -> None:
    lines = [f"{key}: {value}" for key, value in items.items()]
    print_cli_block("Session", lines, writer=writer)


def format_progress_line_for_terminal(line: str) -> list[str]:
    stripped = line.strip()
    if not stripped:
        return [""]

    mode_match = re.match(r"^\[mode\]\s+(.+)$", stripped)
    if mode_match:
        mode = format_mode_label(mode_match.group(1))
        return [
            "",
            "=" * BLOCK_WIDTH,
            f"Mode: {mode}",
            "=" * BLOCK_WIDTH,
        ]

    if stripped == "[plan] Checklist":
        return [
            "",
            "Plan",
            "-" * BLOCK_WIDTH,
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

    runtime_match = re.match(r"^\[runtime\]\s+(.+)$", stripped)
    if runtime_match:
        return [
            "",
            f"Runtime: {runtime_match.group(1)}",
        ]

    thinking_match = re.match(r"^\[thinking\]\s+calling tools:\s+(.+)$", stripped)
    if thinking_match:
        return [f"  Tools  : {thinking_match.group(1)}"]

    tool_block_match = re.match(r"^\[tool:([^\]]+)\]\s*\n?(.*)$", line, re.DOTALL)
    if tool_block_match:
        tool_name = tool_block_match.group(1)
        tool_content = normalize_block_text(tool_block_match.group(2))
        return format_tool_display_for_terminal(tool_name, tool_content)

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
    fallback = None
    if hasattr(result.trace, "to_dict"):
        try:
            fallback = result.trace.to_dict().get("fallback")
        except Exception:
            fallback = None

    lines = [
        "",
        "=" * BLOCK_WIDTH,
        "CardAgent Result",
        "=" * BLOCK_WIDTH,
        f"Requested mode: {format_mode_label(result.trace.requested_mode)}",
        f"Resolved mode : {format_mode_label(result.trace.resolved_mode)}",
    ]

    if isinstance(fallback, dict):
        lines.extend(
            [
                "",
                "Fallback",
                "-" * BLOCK_WIDTH,
                f"Category: {fallback.get('category', '')}",
                f"Summary : {fallback.get('summary', '')}",
            ]
        )

    if result.trace.plan_steps:
        lines.extend(
            [
                "",
                "Plan Summary",
                "-" * BLOCK_WIDTH,
            ]
        )
        for index, step in enumerate(result.trace.plan_steps, start=1):
            lines.append(f"{index}. {step}")

    if result.trace.plan_outcomes:
        lines.extend(
            [
                "",
                "Execution Summary",
                "-" * BLOCK_WIDTH,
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
                "-" * BLOCK_WIDTH,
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
            "-" * BLOCK_WIDTH,
            final_text,
            "=" * BLOCK_WIDTH,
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


def wrap_text_block(text: str, width: int) -> list[str]:
    text = str(text)
    if len(text) <= width:
        return [text]

    chunks: list[str] = []
    current = text
    while len(current) > width:
        split_at = current.rfind(" ", 0, width + 1)
        if split_at <= 0:
            split_at = width
        chunks.append(current[:split_at].rstrip())
        current = current[split_at:].lstrip()
    if current:
        chunks.append(current)
    return chunks


def format_tool_display_for_terminal(tool_name: str, tool_content: str) -> list[str]:
    normalized_tool = tool_name.strip()
    normalized_content = normalize_block_text(tool_content)

    if normalized_tool in {"read_text_file", "read_file"}:
        preview_lines = [f"  Tool   : {normalized_tool}", "  Result : file content"]
        for line in normalized_content.splitlines():
            preview_lines.append(format_preserved_content_line(line))
        return preview_lines

    if normalized_tool in {
        "write_text_file",
        "write_file",
        "replace_text_in_file",
        "edit_file",
        "make_directory",
        "move_path",
        "delete_path",
        "run_command",
    }:
        parsed = try_parse_json_object(normalized_content)
        if parsed is not None:
            lines = [f"  Tool   : {normalized_tool}", "  Result : operation summary"]
            for key, value in parsed.items():
                lines.append(f"    {key}: {render_json_scalar(value)}")
            return lines

    return [f"  Tool   : {normalized_tool} -> {normalized_content}"]


def try_parse_json_object(text: str) -> dict[str, object] | None:
    try:
        parsed = json.loads(text)
    except Exception:
        return None
    if isinstance(parsed, dict):
        return parsed
    return None


def render_json_scalar(value: object) -> str:
    if isinstance(value, (str, int, float, bool)) or value is None:
        return str(value)
    return json.dumps(value, ensure_ascii=False)


def should_preserve_block_line(line: str) -> bool:
    return bool(line[:1].isspace())


def format_preserved_content_line(line: str) -> str:
    expanded = line.replace("\t", "    ")
    return f"    {expanded}" if expanded else "    "
