"""Interactive CLI loop for the portable host runtime."""

from __future__ import annotations

from dataclasses import dataclass
import json

from runtime.host.agent.orchestrator import AUTO_MODE, PLAN_EXECUTE_MODE, REACT_MODE
from runtime.host.agent.factory import AgentRuntime, build_agent_runtime
from runtime.host.app.formatting import TerminalProgressReporter, render_terminal_result
from runtime.host.config.models import RuntimeConfig


HELP_TEXT = """Commands:
  /help                Show this help
  /config              Show active runtime config
  /thread <id>         Switch the active thread id
  /mode                Show current execution mode
  /mode auto           Auto-select Plan+Execute or ReAct
  /mode plan           Force Plan+Execute mode
  /mode react          Force ReAct mode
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
    runtime: AgentRuntime | None = None


def run_interactive_shell(config: RuntimeConfig, thread_id: str) -> int:
    session = InteractiveSession(config=config, thread_id=thread_id)

    print("CardAgent interactive shell")
    print(f"Workspace: {config.workspace_root}")
    print(f"Model: {config.model}")
    print(f"Thread: {session.thread_id}")
    print(f"Mode: {session.mode}")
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
            runtime = ensure_runtime(session)
            result = runtime.invoke(
                prompt=user_input,
                thread_id=session.thread_id,
                mode=session.mode,
                reporter=TerminalProgressReporter(),
                approval_handler=prompt_for_approval,
            )
            print(render_terminal_result(result))
        except Exception as exc:
            print(f"[agent-error] {exc}")


def ensure_runtime(session: InteractiveSession) -> AgentRuntime:
    if session.runtime is not None:
        return session.runtime

    print("Initializing runtime...")
    session.runtime = build_agent_runtime(config=session.config)
    print("Runtime ready.")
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
        print("=" * 64)
        print(f"Approval Required: {name} ({index}/{len(requests)})")
        print("=" * 64)
        if description:
            print(description)
        if args not in (None, {}):
            print("Args:")
            print(json.dumps(args, ensure_ascii=False, indent=2))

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
