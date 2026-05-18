"""CLI entrypoint for the portable host runtime."""

from __future__ import annotations

import argparse
from pathlib import Path
from typing import Sequence

from runtime.host.app.formatting import (
    OUTPUT_FORMAT_MARKDOWN,
    OUTPUT_FORMAT_PLAIN,
    OUTPUT_FORMAT_TERMINAL,
    TerminalProgressReporter,
    print_cli_block,
    render_invocation_result,
)
from runtime.host.app.interactive import prompt_for_approval
from runtime.host.app.prompt_rewrite import (
    PROMPT_REWRITE_AUTO,
    PROMPT_REWRITE_OFF,
    PROMPT_REWRITE_ON,
    rewrite_prompt_for_cli,
)
from runtime.host.config.loader import load_runtime_config


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="cardagent-runtime",
        description="Portable Host Runtime for CardAgent",
    )
    parser.add_argument(
        "--workspace",
        type=Path,
        default=Path.cwd(),
        help="Workspace root for the runtime and Deep Agents backend.",
    )
    parser.add_argument(
        "--config",
        type=Path,
        default=None,
        help="Path to a UTF-8 JSON config file.",
    )
    parser.add_argument(
        "--model",
        type=str,
        default=None,
        help="Override the configured LLM model, for example openai:gpt-5.4.",
    )
    parser.add_argument(
        "--model-base-url",
        type=str,
        default=None,
        help="Optional override for an OpenAI-compatible external API base URL.",
    )
    parser.add_argument(
        "--thread-id",
        type=str,
        default="default",
        help="Thread identifier used by the agent runtime.",
    )
    parser.add_argument(
        "--prompt",
        type=str,
        default=None,
        help="Optional user prompt to invoke immediately after startup.",
    )
    parser.add_argument(
        "--interactive",
        action="store_true",
        help="Start an interactive shell on top of the runtime.",
    )
    parser.add_argument(
        "--mode",
        type=str,
        choices=["auto", "plan-execute", "react"],
        default="auto",
        help="Execution mode: auto, plan-execute, or react.",
    )
    parser.add_argument(
        "--print-config",
        action="store_true",
        help="Print the resolved runtime configuration and exit.",
    )
    parser.add_argument(
        "--output-format",
        type=str,
        choices=[OUTPUT_FORMAT_TERMINAL, OUTPUT_FORMAT_MARKDOWN, OUTPUT_FORMAT_PLAIN],
        default=OUTPUT_FORMAT_TERMINAL,
        help="Render final output as terminal, markdown, or plain text.",
    )
    parser.add_argument(
        "--prompt-rewrite",
        type=str,
        choices=[PROMPT_REWRITE_AUTO, PROMPT_REWRITE_ON, PROMPT_REWRITE_OFF],
        default=PROMPT_REWRITE_AUTO,
        help="Rewrite input prompts before execution: auto, on, or off.",
    )
    return parser


def main(argv: Sequence[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)

    config = load_runtime_config(
        workspace_root=args.workspace,
        config_path=args.config,
        model_override=args.model,
    )
    if args.model_base_url:
        config.model_base_url = args.model_base_url
        config.use_external_model_fallback = True

    if args.print_config:
        print(config.to_pretty_json())
        return 0

    from runtime.host.app.interactive import run_interactive_shell

    if args.interactive:
        return run_interactive_shell(
            config=config,
            thread_id=args.thread_id,
        )

    if not args.prompt:
        print("Runtime bootstrap complete.")
        print(f"Workspace: {config.workspace_root}")
        print(f"Model: {config.model}")
        print("Pass --prompt to invoke the agent, or use --interactive.")
        return 0

    from runtime.host.agent.factory import build_agent_runtime

    runtime = build_agent_runtime(config=config)
    rewrite = rewrite_prompt_for_cli(
        prompt=args.prompt,
        config=config,
        mode=args.mode,
        rewrite_mode=args.prompt_rewrite,
    )
    if args.output_format == OUTPUT_FORMAT_TERMINAL and rewrite.rewrite_applied:
        print_cli_block(
            "Prompt Rewrite",
            [
                f"Mode: {args.prompt_rewrite}",
                *[f"Note: {note}" for note in rewrite.rewrite_notes],
                "",
                rewrite.rewritten_prompt,
            ],
        )
    result = runtime.invoke(
        prompt=rewrite.rewritten_prompt,
        thread_id=args.thread_id,
        mode=args.mode,
        reporter=TerminalProgressReporter() if args.output_format == OUTPUT_FORMAT_TERMINAL else None,
        approval_handler=prompt_for_approval,
    )
    print(render_invocation_result(result, args.output_format))
    return 0
