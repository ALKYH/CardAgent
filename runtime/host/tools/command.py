"""Controlled shell execution for the host runtime."""

from __future__ import annotations

from dataclasses import asdict, dataclass
import json
import shlex
import subprocess

from langchain_core.tools import tool

from runtime.host.config.models import RuntimeConfig
from runtime.host.tools.workspace import clamp_text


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

    @tool
    def run_command(command: str) -> str:
        """Run an allowed command in the workspace with UTF-8 capture and output limits."""

        parsed = shlex.split(command, posix=False)
        if not parsed:
            raise CommandExecutionError("Command cannot be empty.")

        executable = parsed[0].lower()
        if executable not in allowlist:
            allowed = ", ".join(sorted(allowlist))
            raise CommandExecutionError(
                f"Command '{parsed[0]}' is not allowed. Allowed executables: {allowed}"
            )

        try:
            completed = subprocess.run(
                parsed,
                cwd=str(config.workspace_root),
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

        return json.dumps(result.to_dict(), ensure_ascii=False, indent=2)

    return run_command

