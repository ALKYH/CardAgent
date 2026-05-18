"""Interactive CLI loop for the portable host runtime."""

from __future__ import annotations

from dataclasses import dataclass
import json
from pathlib import Path

from runtime.host.agent.orchestrator import AUTO_MODE, PLAN_EXECUTE_MODE, REACT_MODE
from runtime.host.agent.factory import AgentRuntime, build_agent_runtime
from runtime.host.app.formatting import (
    TerminalProgressReporter,
    print_cli_banner,
    print_cli_block,
    print_cli_key_values,
    render_terminal_result,
)
from runtime.host.app.prompt_rewrite import (
    PROMPT_REWRITE_AUTO,
    PROMPT_REWRITE_OFF,
    PROMPT_REWRITE_ON,
    normalize_prompt_rewrite_mode,
    rewrite_prompt_for_cli,
)
from runtime.host.config.loader import load_runtime_config
from runtime.host.config.models import RuntimeConfig


HELP_TEXT = """Commands:
  /help                Show this help
  /config              Show active runtime config
  /workspace           Show current workspace
  /workspace <path>    Switch workspace and rebuild runtime
  /thread <id>         Switch the active thread id
  /mode                Show current execution mode
  /mode auto           Auto-select Plan+Execute or ReAct
  /mode plan           Force Plan+Execute mode
  /mode react          Force ReAct mode
  /rewrite             Show current prompt rewrite mode
  /rewrite auto        Auto rewrite input prompts
  /rewrite on          Always rewrite input prompts
  /rewrite off         Disable prompt rewrite
  /init                Force runtime initialization now
  /exit                Exit interactive mode
  /quit                Exit interactive mode

Any other input is sent to the agent as a prompt.
"""


@dataclass(slots=True)
class InteractiveSession:
    config: RuntimeConfig
    thread_id: str
    mode: str = AUTO_MODE
    prompt_rewrite: str = PROMPT_REWRITE_AUTO
    is_running: bool = False
    runtime: AgentRuntime | None = None


def run_interactive_shell(config: RuntimeConfig, thread_id: str) -> int:
    session = InteractiveSession(config=config, thread_id=thread_id)

    print_cli_banner("CardAgent Interactive Shell")
    print_cli_key_values(
        {
            "Workspace": str(config.workspace_root),
            "Model": config.model,
            "Thread": session.thread_id,
            "Mode": session.mode,
            "Rewrite": session.prompt_rewrite,
        }
    )
    print("Type /help for commands.")
    print("Runtime initialization is lazy and will happen on first agent prompt.")

    while True:
        try:
            user_input = input("\ncardagent> ").strip()
        except (EOFError, KeyboardInterrupt):
            print("\nExiting interactive shell.")
            return 0

        if not user_input:
            continue

        if user_input in {"/exit", "/quit"}:
            print("Exiting interactive shell.")
            return 0

        if user_input == "/help":
            print(HELP_TEXT)
            continue

        if user_input == "/config":
            print(config.to_pretty_json())
            continue

        if user_input == "/workspace":
            print(f"Current workspace: {session.config.workspace_root}")
            continue

        if user_input.startswith("/workspace "):
            next_workspace = user_input.split(" ", 1)[1].strip()
            if not next_workspace:
                print("Workspace path cannot be empty.")
                continue
            try:
                switch_workspace(session, Path(next_workspace))
            except Exception as exc:
                print(f"[workspace-error] {exc}")
            continue

        if user_input == "/mode":
            print(f"Current mode: {session.mode}")
            continue

        if user_input.startswith("/mode "):
            next_mode = normalize_mode_command(user_input.split(" ", 1)[1].strip())
            if next_mode is None:
                print("Supported modes: auto, plan, react")
                continue
            session.mode = next_mode
            print(f"Switched mode to: {session.mode}")
            continue

        if user_input == "/rewrite":
            print(f"Current prompt rewrite mode: {session.prompt_rewrite}")
            continue

        if user_input.startswith("/rewrite "):
            next_rewrite = normalize_prompt_rewrite_mode(user_input.split(" ", 1)[1].strip())
            if next_rewrite not in {PROMPT_REWRITE_AUTO, PROMPT_REWRITE_ON, PROMPT_REWRITE_OFF}:
                print("Supported rewrite modes: auto, on, off")
                continue
            session.prompt_rewrite = next_rewrite
            print(f"Switched prompt rewrite mode to: {session.prompt_rewrite}")
            continue

        if user_input == "/init":
            ensure_runtime(session)
            continue

        if user_input.startswith("/thread "):
            next_thread = user_input.split(" ", 1)[1].strip()
            if not next_thread:
                print("Thread id cannot be empty.")
                continue
            session.thread_id = next_thread
            print(f"Switched thread to: {session.thread_id}")
            continue

        try:
            if session.is_running:
                print("[runtime-busy] A run is already in progress for this session.")
                continue
            session.is_running = True
            runtime = ensure_runtime(session)
            rewrite = rewrite_prompt_for_cli(
                prompt=user_input,
                config=session.config,
                mode=session.mode,
                rewrite_mode=session.prompt_rewrite,
            )
            if rewrite.rewrite_applied:
                print_cli_block(
                    "Prompt Rewrite",
                    [
                        f"Mode: {session.prompt_rewrite}",
                        *[f"Note: {note}" for note in rewrite.rewrite_notes],
                        "",
                        rewrite.rewritten_prompt,
                    ],
                )
            result = runtime.invoke(
                prompt=rewrite.rewritten_prompt,
                thread_id=session.thread_id,
                mode=session.mode,
                reporter=TerminalProgressReporter(),
                approval_handler=prompt_for_approval,
            )
            print(render_terminal_result(result))
        except Exception as exc:
            print(f"[agent-error] {exc}")
        finally:
            session.is_running = False


def ensure_runtime(session: InteractiveSession) -> AgentRuntime:
    if session.runtime is not None:
        return session.runtime

    print_cli_block("Runtime", ["Initializing runtime..."])
    session.runtime = build_agent_runtime(config=session.config)
    print_cli_block("Runtime", ["Runtime ready."])
    return session.runtime


def normalize_mode_command(value: str) -> str | None:
    normalized = value.strip().lower()
    if normalized == "auto":
        return AUTO_MODE
    if normalized in {"plan", "plan-execute", "plan_execute"}:
        return PLAN_EXECUTE_MODE
    if normalized == "react":
        return REACT_MODE
    return None


def prompt_for_approval(requests: list[dict[str, object]]) -> list[dict[str, object]]:
    decisions: list[dict[str, object]] = []

    for index, request in enumerate(requests, start=1):
        name = str(request.get("name", "tool"))
        description = str(request.get("description", "")).strip()
        args = request.get("args", {})

        print("")
        print_cli_banner(f"Approval Required: {name} ({index}/{len(requests)})")
        if description:
            print(description)
        if args not in (None, {}):
            print_cli_block(
                "Args",
                json.dumps(args, ensure_ascii=False, indent=2).splitlines(),
            )

        while True:
            user_input = input("Decision [approve/reject]: ").strip().lower()
            if user_input in {"approve", "a"}:
                decisions.append({"type": "approve"})
                break
            if user_input in {"reject", "r"}:
                message = input("Reject reason (optional): ").strip()
                decision: dict[str, object] = {"type": "reject"}
                if message:
                    decision["message"] = message
                decisions.append(decision)
                break
            print("Please enter 'approve' or 'reject'.")

    return decisions


def switch_workspace(session: InteractiveSession, workspace_path: Path) -> None:
    next_config = load_runtime_config(
        workspace_root=workspace_path,
        config_path=session.config.config_path,
        model_override=session.config.model,
    )
    session.config = next_config
    session.runtime = None
    print_cli_block(
        "Workspace Switched",
        [
            f"Workspace: {session.config.workspace_root}",
            f"Model: {session.config.model}",
            "Runtime will be reinitialized on next prompt.",
        ],
    )
