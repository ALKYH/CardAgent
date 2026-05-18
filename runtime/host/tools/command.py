"""Controlled shell execution for the host runtime."""

from __future__ import annotations

from dataclasses import asdict, dataclass
import json
from pathlib import Path
import shlex
import shutil
import subprocess
import sys

from langchain_core.tools import tool

from runtime.host.config.models import RuntimeConfig
from runtime.host.tools.workspace import clamp_text
from runtime.host.tools.workspace import ensure_workspace_path, normalize_workspace_path, to_display_path


@dataclass(slots=True)
class CommandResult:
    command: str
    returncode: int
    stdout: str
    stderr: str
    timed_out: bool

    def to_dict(self) -> dict[str, object]:
        return asdict(self)


class CommandExecutionError(RuntimeError):
    """Raised when command policy validation fails."""


def create_run_command_tool(config: RuntimeConfig):
    allowlist = {item.lower() for item in config.command_allowlist}
    blocklist_terms = tuple(item.lower() for item in config.command_blocklist_terms)

    @tool
    def run_command(command: str) -> str:
        """Run an allowed command in the workspace with UTF-8 capture and output limits."""

        cwd_override, executable_command = split_cd_prefixed_command(command, config.workspace_root)
        parsed = shlex.split(executable_command, posix=False)
        if not parsed:
            raise CommandExecutionError("Command cannot be empty.")

        executable = parsed[0].lower()
        if executable == "cd":
            return handle_cd_command(parsed, config)

        if executable not in allowlist:
            allowed = ", ".join(sorted(allowlist))
            raise CommandExecutionError(
                f"Command '{parsed[0]}' is not allowed. Allowed executables: {allowed}"
            )

        enforce_command_sandbox_policy(
            original_command=command,
            parsed=parsed,
            workspace_root=config.workspace_root,
            blocklist_terms=blocklist_terms,
        )

        working_directory = cwd_override or config.workspace_root
        working_directory = normalize_workspace_path(working_directory)
        if not working_directory.exists():
            raise FileNotFoundError(f"Working directory does not exist: {working_directory}")
        if not working_directory.is_dir():
            raise NotADirectoryError(f"Working directory is not a directory: {working_directory}")

        resolved_command = resolve_executable_command(parsed)

        try:
            completed = subprocess.run(
                resolved_command,
                cwd=str(working_directory),
                capture_output=True,
                text=True,
                encoding="utf-8",
                errors="replace",
                timeout=config.command_timeout_seconds,
                shell=False,
            )
            result = CommandResult(
                command=command,
                returncode=completed.returncode,
                stdout=clamp_text(completed.stdout, config.command_output_limit),
                stderr=clamp_text(completed.stderr, config.command_output_limit),
                timed_out=False,
            )
        except subprocess.TimeoutExpired as exc:
            result = CommandResult(
                command=command,
                returncode=-1,
                stdout=clamp_text((exc.stdout or ""), config.command_output_limit),
                stderr=clamp_text((exc.stderr or ""), config.command_output_limit),
                timed_out=True,
            )
        except FileNotFoundError as exc:
            raise CommandExecutionError(build_missing_command_error(parsed[0], working_directory, exc)) from exc

        return json.dumps(result.to_dict(), ensure_ascii=False, indent=2)

    return run_command


def handle_cd_command(parsed: list[str], config: RuntimeConfig) -> str:
    target = resolve_cd_tokens(parsed, config.workspace_root)
    if not target.exists():
        raise FileNotFoundError(f"Path does not exist: {to_display_path(target, config.workspace_root)}")
    if not target.is_dir():
        raise NotADirectoryError(f"Path is not a directory: {to_display_path(target, config.workspace_root)}")

    result = CommandResult(
        command=" ".join(parsed),
        returncode=0,
        stdout=f"Changed directory context to {to_display_path(target, config.workspace_root)}",
        stderr="",
        timed_out=False,
    )
    return json.dumps(result.to_dict(), ensure_ascii=False, indent=2)


def split_cd_prefixed_command(command: str, workspace_root: Path) -> tuple[Path | None, str]:
    before, separator, after = command.partition("&&")
    if not separator:
        return None, command

    parsed_prefix = shlex.split(before.strip(), posix=False)
    if not parsed_prefix:
        return None, command
    if parsed_prefix[0].lower() != "cd":
        return None, command

    target = resolve_cd_tokens(parsed_prefix, workspace_root)
    remainder = after.strip()
    if not remainder:
        raise CommandExecutionError("Command after '&&' cannot be empty.")
    return target, remainder


def resolve_cd_target(raw_target: str, workspace_root: Path) -> Path:
    candidate = Path(raw_target)
    if not candidate.is_absolute():
        candidate = workspace_root / candidate
    try:
        return ensure_workspace_path(candidate, workspace_root)
    except ValueError as exc:
        raise CommandExecutionError(str(exc)) from exc


def resolve_cd_tokens(parsed: list[str], workspace_root: Path) -> Path:
    if len(parsed) == 2:
        return resolve_cd_target(parsed[1], workspace_root)
    if len(parsed) == 3 and parsed[1].lower() == "/d":
        return resolve_cd_target(parsed[2], workspace_root)
    raise CommandExecutionError("Command 'cd' requires exactly one target path.")


def resolve_executable_command(parsed: list[str]) -> list[str]:
    resolved = shutil.which(parsed[0])
    if not resolved:
        return parsed
    return [resolved, *parsed[1:]]


def build_missing_command_error(executable: str, working_directory: Path, exc: FileNotFoundError) -> str:
    resolved = shutil.which(executable)
    if resolved:
        return (
            f"Failed to execute '{executable}' from working directory '{working_directory}'. "
            f"System error: {exc.strerror or exc}."
        )

    return (
        f"Executable '{executable}' was not found in PATH for working directory '{working_directory}'. "
        "On Windows this often means the CLI tool is not installed or not available in the current environment."
    )


def enforce_command_sandbox_policy(
    original_command: str,
    parsed: list[str],
    workspace_root: Path,
    blocklist_terms: tuple[str, ...],
) -> None:
    normalized_command = f" {original_command.strip().lower()} "
    for blocked in blocklist_terms:
        if blocked in normalized_command:
            raise CommandExecutionError(
                f"Command blocked by sandbox policy because it contains high-risk term: {blocked.strip()}"
            )

    for token in parsed[1:]:
        inspect_command_token(token, workspace_root)

    executable = parsed[0].lower()
    current_python = Path(sys.executable).name.lower()
    if executable in {"python", current_python}:
        enforce_python_command_policy(parsed, workspace_root)


def inspect_command_token(token: str, workspace_root: Path) -> None:
    stripped = token.strip().strip("\"'")
    lowered = stripped.lower()
    if lowered.startswith("http://") or lowered.startswith("https://"):
        raise CommandExecutionError("Command blocked by sandbox policy because URL targets are not allowed.")

    if looks_like_path_token(stripped):
        validate_path_token_within_workspace(stripped, workspace_root)


def enforce_python_command_policy(parsed: list[str], workspace_root: Path) -> None:
    joined = " ".join(parsed).lower()
    if "import os" in joined and "os.remove" in joined:
        raise CommandExecutionError("Python command blocked by sandbox policy because it attempts file deletion.")
    if "import shutil" in joined and "rmtree" in joined:
        raise CommandExecutionError("Python command blocked by sandbox policy because it attempts recursive deletion.")
    if "subprocess" in joined:
        raise CommandExecutionError("Python command blocked by sandbox policy because nested subprocess execution is not allowed.")

    for token in parsed[1:]:
        stripped = token.strip().strip("\"'")
        if looks_like_path_token(stripped):
            validate_path_token_within_workspace(stripped, workspace_root)


def looks_like_path_token(token: str) -> bool:
    if not token:
        return False
    if token.startswith("-"):
        return False
    return (
        "\\" in token
        or "/" in token
        or token.startswith(".")
        or (len(token) >= 2 and token[1] == ":")
    )


def validate_path_token_within_workspace(token: str, workspace_root: Path) -> None:
    if token.startswith("\\\\"):
        raise CommandExecutionError("UNC paths are not allowed by sandbox policy.")

    candidate = Path(token)
    if not candidate.is_absolute():
        candidate = workspace_root / candidate
    try:
        ensure_workspace_path(candidate, workspace_root)
    except ValueError as exc:
        raise CommandExecutionError(str(exc)) from exc
