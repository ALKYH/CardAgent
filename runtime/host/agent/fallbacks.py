"""Common fallback and recovery strategies for runtime errors."""

from __future__ import annotations

from dataclasses import dataclass
import re
from typing import Callable


FallbackReporter = Callable[[str], None]


@dataclass(slots=True)
class ErrorRecoveryResult:
    recovered: bool
    user_message: str
    summary: str
    category: str


@dataclass(slots=True)
class FallbackTrace:
    requested_mode: str
    resolved_mode: str
    category: str
    summary: str
    tool_events: list[dict[str, str]]

    def to_dict(self) -> dict[str, object]:
        return {
            "requested_mode": self.requested_mode,
            "resolved_mode": self.resolved_mode,
            "fallback": {
                "category": self.category,
                "summary": self.summary,
            },
            "tool_events": self.tool_events,
        }


def try_handle_runtime_error(
    exc: Exception,
    reporter: FallbackReporter | None = None,
) -> ErrorRecoveryResult | None:
    message = str(exc).strip()
    normalized = message.lower()

    if "outside workspace" in normalized:
        result = ErrorRecoveryResult(
            recovered=True,
            category="workspace_boundary",
            summary="Request was blocked by workspace boundary protection.",
            user_message=(
                "This action was blocked because the target path is outside the current workspace.\n"
                "Fallback suggestion:\n"
                "1. Switch workspace first with `/workspace <path>` if you really want to work in another project.\n"
                "2. Or rewrite the request so it only touches files under the current workspace."
            ),
        )
        emit_fallback(result, reporter)
        return result

    if "was cancelled - another message came in before it could be completed." in message:
        result = ErrorRecoveryResult(
            recovered=True,
            category="tool_call_cancelled",
            summary="Detected cancelled tool call caused by thread interference.",
            user_message=(
                "A tool call was cancelled because another message interfered with the same thread.\n"
                "Runtime fallback has already attempted an isolated retry.\n"
                "If this keeps happening, wait for the current run to finish before sending the next prompt."
            ),
        )
        emit_fallback(result, reporter)
        return result

    if "execution paused for approval" in normalized:
        result = ErrorRecoveryResult(
            recovered=True,
            category="approval_required",
            summary="Execution paused because an approval handler was missing.",
            user_message=(
                "This action requires approval before the tool can run.\n"
                "Use the interactive CLI or a caller that supports approval prompts."
            ),
        )
        emit_fallback(result, reporter)
        return result

    if "executable '" in normalized and "was not found in path" in normalized:
        result = ErrorRecoveryResult(
            recovered=True,
            category="missing_executable",
            summary="Executable was not found in PATH.",
            user_message=(
                "The requested command-line tool was not found in PATH.\n"
                "Fallback suggestion:\n"
                "1. Confirm the tool is installed in the current environment.\n"
                "2. If you switched projects, switch workspace first so the command runs in the correct repo.\n"
                "3. Retry with a tool that exists in the allowlist and current PATH."
            ),
        )
        emit_fallback(result, reporter)
        return result

    if "[winerror 2]" in normalized or "系统找不到指定的文件" in message:
        result = ErrorRecoveryResult(
            recovered=True,
            category="windows_missing_path",
            summary="Windows reported a missing file or executable.",
            user_message=(
                "Windows could not find the requested file, directory, or executable.\n"
                "Fallback suggestion:\n"
                "1. Check whether the working directory exists.\n"
                "2. Check whether the command exists in PATH.\n"
                "3. If the command targets another project, switch workspace first."
            ),
        )
        emit_fallback(result, reporter)
        return result

    if re.search(r"path .* does not exist", normalized):
        result = ErrorRecoveryResult(
            recovered=True,
            category="missing_path",
            summary="Target path does not exist.",
            user_message=(
                "The target path does not exist.\n"
                "Fallback suggestion:\n"
                "1. Read the parent directory first.\n"
                "2. Create the missing directory if that was intended.\n"
                "3. Retry with a normalized workspace-relative path."
            ),
        )
        emit_fallback(result, reporter)
        return result

    return None


def emit_fallback(result: ErrorRecoveryResult, reporter: FallbackReporter | None) -> None:
    if reporter is None:
        return
    reporter(f"[fallback] {result.summary}")
