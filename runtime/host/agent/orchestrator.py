"""Task-mode orchestration for Plan+Execute and ReAct flows."""

from __future__ import annotations

from dataclasses import asdict, dataclass, field
import re
from typing import Any, Callable
import uuid

from langchain_core.messages import AIMessage, BaseMessage, ToolMessage


Reporter = Callable[[str], None]
ExtractText = Callable[[Any], str]
ApprovalHandler = Callable[[list[dict[str, Any]]], list[dict[str, Any]]]

AUTO_MODE = "auto"
PLAN_EXECUTE_MODE = "plan-execute"
REACT_MODE = "react"

STATUS_CONTINUE_DEFAULT = "no"
STEP_STATUS_DONE = "done"
STEP_STATUS_NEEDS_FOLLOWUP = "needs_followup"
TOOL_CANCELLED_MARKER = "was cancelled - another message came in before it could be completed."


@dataclass(slots=True)
class StepOutcome:
    step_number: int
    step_text: str
    status: str
    summary: str
    next_focus: str
    response: str

    def to_dict(self) -> dict[str, Any]:
        return asdict(self)


@dataclass(slots=True)
class ReactIteration:
    iteration: int
    continue_running: bool
    summary: str
    next_focus: str
    final_response: str
    response: str

    def to_dict(self) -> dict[str, Any]:
        return asdict(self)


@dataclass(slots=True)
class ExecutionTrace:
    requested_mode: str
    resolved_mode: str
    planner_response: str = ""
    plan_steps: list[str] = field(default_factory=list)
    plan_outcomes: list[StepOutcome] = field(default_factory=list)
    react_iterations: list[ReactIteration] = field(default_factory=list)
    progress_log: list[str] = field(default_factory=list)
    tool_events: list[dict[str, str]] = field(default_factory=list)

    def to_dict(self) -> dict[str, Any]:
        payload = asdict(self)
        payload["plan_outcomes"] = [item.to_dict() for item in self.plan_outcomes]
        payload["react_iterations"] = [item.to_dict() for item in self.react_iterations]
        return payload


@dataclass(slots=True)
class AgentInvocationResult:
    raw_result: Any
    final_text: str
    trace: ExecutionTrace
    summary_text: str = ""


def run_task_with_mode(
    graph: Any,
    prompt: str,
    thread_id: str,
    requested_mode: str,
    extract_text: ExtractText,
    reporter: Reporter | None = None,
    approval_handler: ApprovalHandler | None = None,
) -> AgentInvocationResult:
    resolved_mode = resolve_mode(prompt, requested_mode)
    trace = ExecutionTrace(
        requested_mode=normalize_mode(requested_mode),
        resolved_mode=resolved_mode,
    )

    emit_progress(trace, reporter, f"[mode] {resolved_mode}")

    if resolved_mode == PLAN_EXECUTE_MODE:
        return run_plan_execute_mode(
            graph=graph,
            prompt=prompt,
            thread_id=thread_id,
            extract_text=extract_text,
            trace=trace,
            reporter=reporter,
            approval_handler=approval_handler,
        )

    return run_react_mode(
        graph=graph,
        prompt=prompt,
        thread_id=thread_id,
        extract_text=extract_text,
        trace=trace,
        reporter=reporter,
        approval_handler=approval_handler,
    )


def normalize_mode(mode: str | None) -> str:
    normalized = (mode or AUTO_MODE).strip().lower()
    if normalized in {"plan", "plan_execute", "plan-execute"}:
        return PLAN_EXECUTE_MODE
    if normalized == REACT_MODE:
        return REACT_MODE
    return AUTO_MODE


def resolve_mode(prompt: str, requested_mode: str | None) -> str:
    normalized = normalize_mode(requested_mode)
    if normalized != AUTO_MODE:
        return normalized

    lowered = prompt.lower()
    complex_keywords = (
        "规划",
        "计划",
        "步骤",
        "分步",
        "大型",
        "复杂",
        "重构",
        "设计",
        "迁移",
        "实现",
        "workflow",
        "architecture",
        "refactor",
        "multi-step",
        "end-to-end",
        "first",
        "then",
    )
    keyword_hits = sum(1 for item in complex_keywords if item in lowered)
    line_count = len([line for line in prompt.splitlines() if line.strip()])
    has_enumeration = bool(re.search(r"(^|\n)\s*(?:\d+[.)]|[-*])\s+", prompt))

    if len(prompt) >= 180 or keyword_hits >= 2 or line_count >= 4 or has_enumeration:
        return PLAN_EXECUTE_MODE
    return REACT_MODE


def run_plan_execute_mode(
    graph: Any,
    prompt: str,
    thread_id: str,
    extract_text: ExtractText,
    trace: ExecutionTrace,
    reporter: Reporter | None,
    approval_handler: ApprovalHandler | None,
) -> AgentInvocationResult:
    plan_prompt = build_plan_prompt(prompt)
    planner_raw, planner_response, planner_events = run_graph_turn(
        graph=graph,
        prompt=plan_prompt,
        thread_id=thread_id,
        extract_text=extract_text,
        reporter=reporter,
        approval_handler=approval_handler,
    )
    trace.planner_response = planner_response
    trace.tool_events.extend(planner_events)
    trace.plan_steps = parse_plan_steps(planner_response)
    if not trace.plan_steps:
        trace.plan_steps = [prompt.strip()]

    emit_progress(trace, reporter, "[plan] Checklist")
    for index, step in enumerate(trace.plan_steps, start=1):
        emit_progress(trace, reporter, f"[plan:{index}] {step}")

    completed_summaries: list[str] = []
    last_raw_result: Any = planner_raw

    for index, step in enumerate(trace.plan_steps, start=1):
        emit_progress(trace, reporter, f"[execute:{index}] {step}")
        execution_prompt = build_plan_execution_prompt(
            original_task=prompt,
            plan_steps=trace.plan_steps,
            current_step_index=index,
            completed_summaries=completed_summaries,
        )
        step_raw, step_response, step_events = run_graph_turn(
            graph=graph,
            prompt=execution_prompt,
            thread_id=thread_id,
            extract_text=extract_text,
            reporter=reporter,
            approval_handler=approval_handler,
        )
        last_raw_result = step_raw
        trace.tool_events.extend(step_events)
        parsed_status = parse_keyed_block(
            text=step_response,
            block_header="STEP_STATUS",
            keys=("STEP_STATUS", "STEP_SUMMARY", "STEP_NEXT"),
        )
        summary = parsed_status.get("STEP_SUMMARY") or strip_keyed_block(step_response, "STEP_STATUS")
        next_focus = parsed_status.get("STEP_NEXT") or "none"
        status = parsed_status.get("STEP_STATUS") or STEP_STATUS_DONE
        outcome = StepOutcome(
            step_number=index,
            step_text=step,
            status=status,
            summary=summary.strip(),
            next_focus=next_focus.strip(),
            response=step_response,
        )
        trace.plan_outcomes.append(outcome)
        completed_summaries.append(f"{index}. {outcome.summary}")
        emit_progress(
            trace,
            reporter,
            f"[reflect:{index}] status={outcome.status}; summary={outcome.summary}; next={outcome.next_focus}",
        )

    final_prompt = build_plan_summary_prompt(
        original_task=prompt,
        plan_steps=trace.plan_steps,
        completed_summaries=completed_summaries,
    )
    final_raw, final_text, final_events = run_graph_turn(
        graph=graph,
        prompt=final_prompt,
        thread_id=thread_id,
        extract_text=extract_text,
        reporter=reporter,
        approval_handler=approval_handler,
    )
    trace.tool_events.extend(final_events)
    return AgentInvocationResult(
        raw_result=final_raw if final_raw is not None else last_raw_result,
        final_text=final_text,
        trace=trace,
    )


def run_react_mode(
    graph: Any,
    prompt: str,
    thread_id: str,
    extract_text: ExtractText,
    trace: ExecutionTrace,
    reporter: Reporter | None,
    approval_handler: ApprovalHandler | None,
    max_iterations: int = 6,
) -> AgentInvocationResult:
    prior_summaries: list[str] = []
    last_raw_result: Any = None
    last_final_text = ""

    for iteration in range(1, max_iterations + 1):
        emit_progress(trace, reporter, f"[react:{iteration}] deciding next action")
        react_prompt = build_react_prompt(
            original_task=prompt,
            prior_summaries=prior_summaries,
            iteration=iteration,
            max_iterations=max_iterations,
        )
        raw_result, response, tool_events = run_graph_turn(
            graph=graph,
            prompt=react_prompt,
            thread_id=thread_id,
            extract_text=extract_text,
            reporter=reporter,
            approval_handler=approval_handler,
        )
        trace.tool_events.extend(tool_events)
        last_raw_result = raw_result
        parsed_status = parse_keyed_block(
            text=response,
            block_header="STATUS:",
            keys=("continue", "summary", "next", "final"),
        )
        continue_value = parsed_status.get("continue", STATUS_CONTINUE_DEFAULT).strip().lower()
        continue_running = continue_value in {"yes", "true", "continue"}
        summary = parsed_status.get("summary") or strip_keyed_block(response, "STATUS:")
        next_focus = parsed_status.get("next") or "none"
        final_response = parsed_status.get("final") or strip_keyed_block(response, "STATUS:")
        trace_item = ReactIteration(
            iteration=iteration,
            continue_running=continue_running,
            summary=summary.strip(),
            next_focus=next_focus.strip(),
            final_response=final_response.strip(),
            response=response,
        )
        trace.react_iterations.append(trace_item)
        last_final_text = trace_item.final_response or summary
        prior_summaries.append(f"{iteration}. {trace_item.summary}")
        emit_progress(
            trace,
            reporter,
            f"[reflect:{iteration}] continue={trace_item.continue_running}; summary={trace_item.summary}; next={trace_item.next_focus}",
        )
        if not continue_running:
            break
    else:
        emit_progress(trace, reporter, "[react] reached max iterations; forcing final summary")
        summary_prompt = build_react_summary_prompt(
            original_task=prompt,
            prior_summaries=prior_summaries,
        )
        raw_result, response, tool_events = run_graph_turn(
            graph=graph,
            prompt=summary_prompt,
            thread_id=thread_id,
            extract_text=extract_text,
            reporter=reporter,
            approval_handler=approval_handler,
        )
        trace.tool_events.extend(tool_events)
        last_raw_result = raw_result
        last_final_text = response

    return AgentInvocationResult(
        raw_result=last_raw_result,
        final_text=last_final_text,
        trace=trace,
    )


def run_graph_turn(
    graph: Any,
    prompt: str,
    thread_id: str,
    extract_text: ExtractText,
    reporter: Reporter | None,
    approval_handler: ApprovalHandler | None,
) -> tuple[Any, str, list[dict[str, str]]]:
    from langgraph.types import Command

    for attempt in range(2):
        active_thread_id = thread_id if attempt == 0 else build_retry_thread_id(thread_id)
        current_input: Any = {
            "messages": [
                {
                    "role": "user",
                    "content": prompt,
                }
            ]
        }

        final_chunk = None
        messages_seen = get_existing_message_count(graph=graph, thread_id=active_thread_id)
        tool_events: list[dict[str, str]] = []
        loops = 0

        while True:
            loops += 1
            if loops > 12:
                raise RuntimeError("Graph execution exceeded interrupt resume limit.")

            iterator = graph.stream(
                current_input,
                config={"configurable": {"thread_id": active_thread_id}},
                stream_mode="values",
            )

            interrupted_payloads: list[Any] = []
            for chunk in iterator:
                final_chunk = chunk
                messages = chunk.get("messages") if isinstance(chunk, dict) else None
                if isinstance(chunk, dict):
                    interrupts = chunk.get("interrupts")
                    if isinstance(interrupts, tuple):
                        interrupted_payloads.extend(interrupts)

                if not isinstance(messages, list):
                    continue

                new_messages = messages[messages_seen:]
                messages_seen = len(messages)
                for message in new_messages:
                    event = format_runtime_event(message)
                    if event is None:
                        continue
                    tool_events.append(event)
                    if reporter is not None:
                        reporter(event["display"])

            interrupts = collect_pending_interrupts(graph=graph, thread_id=active_thread_id)
            if not interrupts and not interrupted_payloads:
                break

            pending_interrupts = normalize_interrupt_requests(interrupts or interrupted_payloads)
            if not pending_interrupts:
                break
            if approval_handler is None:
                raise RuntimeError("Execution paused for approval, but no approval handler is configured.")

            decisions = approval_handler(pending_interrupts)
            current_input = Command(resume={"decisions": decisions})

        if final_chunk is None:
            raise RuntimeError("Graph execution produced no result.")

        final_text = extract_text(final_chunk)
        if contains_cancellation_signal(tool_events, final_text):
            if attempt == 0:
                if reporter is not None:
                    reporter("[runtime] detected cancelled tool calls; retrying in isolated turn")
                continue
            raise RuntimeError("Tool calls were cancelled repeatedly due to message interference.")

        return final_chunk, final_text, tool_events

    raise RuntimeError("Graph execution failed after retry.")


def get_existing_message_count(graph: Any, thread_id: str) -> int:
    try:
        state = graph.get_state(config={"configurable": {"thread_id": thread_id}})
    except Exception:
        return 0

    values = getattr(state, "values", None)
    if not isinstance(values, dict):
        return 0

    messages = values.get("messages")
    if not isinstance(messages, list):
        return 0

    return len(messages)


def collect_pending_interrupts(graph: Any, thread_id: str) -> tuple[Any, ...]:
    try:
        state = graph.get_state(config={"configurable": {"thread_id": thread_id}})
    except Exception:
        return ()

    interrupts = getattr(state, "interrupts", ())
    if isinstance(interrupts, tuple):
        return interrupts
    return ()


def normalize_interrupt_requests(interrupts: tuple[Any, ...] | list[Any]) -> list[dict[str, Any]]:
    normalized: list[dict[str, Any]] = []
    for item in interrupts:
        value = getattr(item, "value", item)
        if not isinstance(value, dict):
            continue
        action_requests = value.get("action_requests")
        review_configs = value.get("review_configs")
        if not isinstance(action_requests, list) or not isinstance(review_configs, list):
            continue

        for action, config in zip(action_requests, review_configs, strict=False):
            if not isinstance(action, dict):
                continue
            normalized.append(
                {
                    "name": str(action.get("name", "")),
                    "args": action.get("args", {}),
                    "description": str(action.get("description", "")).strip(),
                    "allowed_decisions": config.get("allowed_decisions", []) if isinstance(config, dict) else [],
                }
            )

    return normalized


def build_retry_thread_id(thread_id: str) -> str:
    return f"{thread_id}::retry::{uuid.uuid4().hex[:8]}"


def contains_cancellation_signal(tool_events: list[dict[str, str]], final_text: str) -> bool:
    if TOOL_CANCELLED_MARKER in final_text:
        return True

    for event in tool_events:
        content = str(event.get("content", ""))
        if TOOL_CANCELLED_MARKER in content:
            return True

    return False


def format_runtime_event(message: Any) -> dict[str, str] | None:
    if not isinstance(message, BaseMessage):
        return None

    if isinstance(message, ToolMessage):
        preview = summarize_tool_output(message.name or "tool", message.content)
        return {
            "type": "tool",
            "name": message.name or "tool",
            "content": preview,
            "display": f"[tool:{message.name or 'tool'}]\n{preview}",
        }

    if isinstance(message, AIMessage):
        text = extract_message_text(message)
        if text:
            preview = summarize_text(text)
            return {
                "type": "assistant",
                "name": "assistant",
                "content": preview,
                "display": f"[assistant] {preview}",
            }
        if message.tool_calls:
            tool_names = ", ".join(call.get("name", "tool") for call in message.tool_calls)
            return {
                "type": "tool_call",
                "name": tool_names,
                "content": tool_names,
                "display": f"[thinking] calling tools: {tool_names}",
            }

    return None


def extract_message_text(message: AIMessage) -> str:
    content = message.content
    if isinstance(content, str):
        return content.strip()
    if isinstance(content, list):
        parts: list[str] = []
        for item in content:
            if isinstance(item, str) and item.strip():
                parts.append(item.strip())
                continue
            if isinstance(item, dict):
                text = item.get("text")
                if isinstance(text, str) and text.strip():
                    parts.append(text.strip())
        return "\n".join(parts).strip()
    return ""


def summarize_text(text: Any, limit: int = 240) -> str:
    rendered = str(text).replace("\r\n", "\n").replace("\r", "\n").strip()
    rendered = re.sub(r"\n+", " | ", rendered)
    if len(rendered) <= limit:
        return rendered
    omitted = len(rendered) - limit
    return f"{rendered[:limit]}...[truncated {omitted} chars]"


def summarize_tool_output(tool_name: str, content: Any) -> str:
    normalized_name = tool_name.strip()
    rendered = str(content).replace("\r\n", "\n").replace("\r", "\n").strip()

    if TOOL_CANCELLED_MARKER in rendered:
        return rendered

    if normalized_name in {"read_text_file", "read_file"}:
        lines = rendered.splitlines()
        if len(lines) <= 24:
            return "\n".join(lines)
        omitted = len(lines) - 24
        return "\n".join(lines[:24] + [f"...[truncated {omitted} lines]"])

    if normalized_name in {
        "write_text_file",
        "write_file",
        "replace_text_in_file",
        "edit_file",
        "make_directory",
        "move_path",
        "delete_path",
    }:
        return rendered

    return summarize_text(rendered)


def build_plan_prompt(original_task: str) -> str:
    return (
        "You are in Plan+Execute planning mode.\n"
        "Analyze the task, inspect relevant files if needed, but do not modify files and do not run commands.\n"
        "Produce a concise execution checklist for the task.\n"
        "Format:\n"
        "PLAN:\n"
        "1. ...\n"
        "2. ...\n"
        "ASSUMPTIONS:\n"
        "- ...\n"
        "DONE_CRITERIA:\n"
        "- ...\n"
        f"\nOriginal task:\n{original_task}"
    )


def build_plan_execution_prompt(
    original_task: str,
    plan_steps: list[str],
    current_step_index: int,
    completed_summaries: list[str],
) -> str:
    plan_lines = "\n".join(f"{index}. {item}" for index, item in enumerate(plan_steps, start=1))
    completed_block = "\n".join(completed_summaries) if completed_summaries else "(none yet)"
    return (
        "You are in Plan+Execute execution mode.\n"
        "Execute only the current plan step while keeping the full task in mind.\n"
        "You may read, search, edit files, and run allowed commands when necessary.\n"
        "After execution, append exactly these lines:\n"
        "STEP_STATUS: done|needs_followup\n"
        "STEP_SUMMARY: <brief reflection of what happened>\n"
        "STEP_NEXT: <what the next step should focus on>\n"
        f"\nOriginal task:\n{original_task}\n"
        f"\nPlan:\n{plan_lines}\n"
        f"\nCurrent step: {current_step_index}. {plan_steps[current_step_index - 1]}\n"
        f"\nCompleted step summaries:\n{completed_block}"
    )


def build_plan_summary_prompt(
    original_task: str,
    plan_steps: list[str],
    completed_summaries: list[str],
) -> str:
    plan_lines = "\n".join(f"{index}. {item}" for index, item in enumerate(plan_steps, start=1))
    completed_block = "\n".join(completed_summaries) if completed_summaries else "(none)"
    return (
        "Summarize the completed work for the user.\n"
        "Do not make further modifications.\n"
        "Mention what was completed, what was verified, and any remaining gaps.\n"
        f"\nOriginal task:\n{original_task}\n"
        f"\nPlan:\n{plan_lines}\n"
        f"\nExecution results:\n{completed_block}"
    )


def build_react_prompt(
    original_task: str,
    prior_summaries: list[str],
    iteration: int,
    max_iterations: int,
) -> str:
    prior_block = "\n".join(prior_summaries) if prior_summaries else "(none yet)"
    return (
        "You are in ReAct mode for a focused task.\n"
        "Use the current context and tool outputs to decide the single best next action.\n"
        "After acting, reflect briefly and append exactly this block:\n"
        "STATUS:\n"
        "continue: yes|no\n"
        "summary: <what you learned or completed>\n"
        "next: <the next focus if continue=yes, otherwise none>\n"
        "final: <the user-facing answer if continue=no, otherwise a short placeholder>\n"
        f"\nOriginal task:\n{original_task}\n"
        f"\nPrior iteration summaries:\n{prior_block}\n"
        f"\nCurrent iteration: {iteration}/{max_iterations}"
    )


def build_react_summary_prompt(original_task: str, prior_summaries: list[str]) -> str:
    prior_block = "\n".join(prior_summaries) if prior_summaries else "(none)"
    return (
        "Summarize the work completed so far for the user.\n"
        "Do not make further modifications.\n"
        f"\nOriginal task:\n{original_task}\n"
        f"\nIteration summaries:\n{prior_block}"
    )


def parse_plan_steps(text: str) -> list[str]:
    lines = text.splitlines()
    steps: list[str] = []
    in_plan_block = False

    for line in lines:
        stripped = line.strip()
        if not stripped:
            continue
        if stripped.upper().startswith("PLAN:"):
            in_plan_block = True
            continue
        if in_plan_block and stripped.upper().endswith(":") and not re.match(r"^\d+[.)]", stripped):
            break
        if not in_plan_block and not re.match(r"^\d+[.)]\s+", stripped):
            continue
        if re.match(r"^\d+[.)]\s+", stripped):
            cleaned = re.sub(r"^\d+[.)]\s+", "", stripped).strip()
            if cleaned:
                steps.append(cleaned)

    return steps


def parse_keyed_block(text: str, block_header: str, keys: tuple[str, ...]) -> dict[str, str]:
    normalized_text = text.replace("\r\n", "\n").replace("\r", "\n")
    index = normalized_text.rfind(block_header)
    if index == -1:
        return {}

    block = normalized_text[index:]
    parsed: dict[str, str] = {}
    active_key: str | None = None
    buffer: list[str] = []
    expected_keys = set(keys)

    for raw_line in block.splitlines():
        if ":" in raw_line:
            key, value = raw_line.split(":", 1)
            normalized_key = key.strip()
            if normalized_key in expected_keys:
                if active_key is not None:
                    parsed[active_key] = "\n".join(buffer).strip()
                active_key = normalized_key
                buffer = [value.strip()]
                continue

        if active_key is not None:
            buffer.append(raw_line.rstrip())

    if active_key is not None:
        parsed[active_key] = "\n".join(buffer).strip()

    return parsed


def strip_keyed_block(text: str, block_header: str) -> str:
    normalized_text = text.replace("\r\n", "\n").replace("\r", "\n")
    index = normalized_text.rfind(block_header)
    if index == -1:
        return normalized_text.strip()
    return normalized_text[:index].strip()


def emit_progress(trace: ExecutionTrace, reporter: Reporter | None, line: str) -> None:
    trace.progress_log.append(line)
    if reporter is not None:
        reporter(line)
