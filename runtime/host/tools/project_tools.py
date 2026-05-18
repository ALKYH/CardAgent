"""Custom project-maintenance tools layered on top of Deep Agents."""

from __future__ import annotations

import json
from pathlib import Path
import re
import shutil
import subprocess
from typing import Iterable

from langchain_core.tools import tool

from runtime.host.config.models import RuntimeConfig
from runtime.host.tools.workspace import (
    clamp_text,
    ensure_workspace_path,
    filter_visible_paths,
    is_protected_path,
    to_display_path,
)


def create_project_tools(config: RuntimeConfig) -> list:
    return [
        create_list_directory_tool(config),
        create_glob_search_tool(config),
        create_rg_search_tool(config),
        create_read_text_file_tool(config),
        create_write_text_file_tool(config),
        create_replace_text_in_file_tool(config),
        create_make_directory_tool(config),
        create_move_path_tool(config),
        create_delete_path_tool(config),
    ]


def create_list_directory_tool(config: RuntimeConfig):
    @tool
    def list_directory(path: str = "/", recursive: bool = False, max_entries: int = 200) -> str:
        """List files and folders inside the workspace."""

        target = resolve_workspace_input_path(path, config.workspace_root)
        if not target.exists():
            raise FileNotFoundError(f"Path does not exist: {to_display_path(target, config.workspace_root)}")
        if not target.is_dir():
            raise NotADirectoryError(f"Path is not a directory: {to_display_path(target, config.workspace_root)}")

        if recursive:
            items = sorted(target.rglob("*"))
        else:
            items = sorted(target.iterdir())
        items = filter_visible_paths(items, config.workspace_root)

        lines = []
        for item in items[:max_entries]:
            suffix = "/" if item.is_dir() else ""
            lines.append(f"{to_display_path(item, config.workspace_root)}{suffix}")

        if len(items) > max_entries:
            lines.append(f"... truncated {len(items) - max_entries} entries")

        return "\n".join(lines) if lines else "(empty directory)"

    return list_directory


def create_glob_search_tool(config: RuntimeConfig):
    @tool
    def glob_search(pattern: str = "**/*", path: str = "/", max_entries: int = 200) -> str:
        """Find workspace files by glob pattern."""

        target = resolve_workspace_input_path(path, config.workspace_root)
        if not target.exists():
            raise FileNotFoundError(f"Path does not exist: {to_display_path(target, config.workspace_root)}")

        matches = filter_visible_paths(sorted(target.glob(pattern)), config.workspace_root)
        lines = []
        for item in matches[:max_entries]:
            suffix = "/" if item.is_dir() else ""
            lines.append(f"{to_display_path(item, config.workspace_root)}{suffix}")

        if len(matches) > max_entries:
            lines.append(f"... truncated {len(matches) - max_entries} matches")

        return "\n".join(lines) if lines else "(no matches)"

    return glob_search


def create_rg_search_tool(config: RuntimeConfig):
    @tool
    def rg_search(
        query: str,
        path: str = "/",
        file_glob: str = "**/*",
        max_results: int = 200,
    ) -> str:
        """Search workspace text content using ripgrep when available, otherwise a Python fallback."""

        target = resolve_workspace_input_path(path, config.workspace_root)
        if not target.exists():
            raise FileNotFoundError(f"Path does not exist: {to_display_path(target, config.workspace_root)}")

        rg_binary = shutil.which("rg")
        if rg_binary:
            command = [rg_binary, "--line-number", "--no-heading", "--color", "never", query]
            if file_glob and file_glob != "**/*":
                command.extend(["-g", file_glob])
            command.append(to_command_target_path(target, config.workspace_root))

            completed = subprocess.run(
                command,
                cwd=str(config.workspace_root),
                capture_output=True,
                text=True,
                encoding="utf-8",
                errors="replace",
                timeout=config.command_timeout_seconds,
                shell=False,
            )
            if completed.returncode not in {0, 1}:
                raise RuntimeError(clamp_text(completed.stderr, config.command_output_limit))
            lines = format_rg_stdout(
                stdout=completed.stdout,
                workspace_root=config.workspace_root,
            )
            if len(lines) > max_results:
                lines = lines[:max_results] + [f"... truncated {len(lines) - max_results} matches"]
            return "\n".join(lines) if lines else "(no matches)"

        lines = python_rg_fallback(
            query=query,
            target=target,
            workspace_root=config.workspace_root,
            file_glob=file_glob,
            max_results=max_results,
        )
        return "\n".join(lines) if lines else "(no matches)"

    return rg_search


def create_read_text_file_tool(config: RuntimeConfig):
    @tool
    def read_text_file(path: str, start_line: int = 1, max_lines: int = 200) -> str:
        """Read a UTF-8 text file from the workspace with line numbers."""

        target = resolve_workspace_input_path(path, config.workspace_root)
        if not target.exists():
            raise FileNotFoundError(f"Path does not exist: {to_display_path(target, config.workspace_root)}")
        if not target.is_file():
            raise IsADirectoryError(f"Path is not a file: {to_display_path(target, config.workspace_root)}")

        content = target.read_text(encoding="utf-8", errors="replace").splitlines()
        start_index = max(start_line - 1, 0)
        end_index = min(start_index + max_lines, len(content))
        numbered = [
            f"{idx + 1:>6}\t{content[idx]}"
            for idx in range(start_index, end_index)
        ]
        return "\n".join(numbered) if numbered else "(empty file or range)"

    return read_text_file


def create_write_text_file_tool(config: RuntimeConfig):
    @tool
    def write_text_file(path: str, content: str, overwrite: bool = True) -> str:
        """Create or overwrite a UTF-8 text file inside the workspace."""

        target = resolve_workspace_input_path(path, config.workspace_root, allow_missing=True)
        existed_before = target.exists()
        if target.exists() and target.is_dir():
            raise IsADirectoryError(f"Path is a directory: {to_display_path(target, config.workspace_root)}")
        if target.exists() and not overwrite:
            raise FileExistsError(f"File already exists: {to_display_path(target, config.workspace_root)}")

        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(content, encoding="utf-8")
        return json.dumps(
            {
                "path": to_display_path(target, config.workspace_root),
                "bytes_written": len(content.encode("utf-8")),
                "created": not existed_before,
                "overwritten": existed_before,
            },
            ensure_ascii=False,
            indent=2,
        )

    return write_text_file


def create_replace_text_in_file_tool(config: RuntimeConfig):
    @tool
    def replace_text_in_file(
        path: str,
        old_text: str,
        new_text: str,
        replace_all: bool = True,
    ) -> str:
        """Replace text inside a UTF-8 workspace file."""

        target = resolve_workspace_input_path(path, config.workspace_root)
        if not target.exists():
            raise FileNotFoundError(f"Path does not exist: {to_display_path(target, config.workspace_root)}")
        if not target.is_file():
            raise IsADirectoryError(f"Path is not a file: {to_display_path(target, config.workspace_root)}")

        original = target.read_text(encoding="utf-8", errors="replace")
        count = original.count(old_text)
        if count == 0:
            raise ValueError("Target text was not found in file.")

        updated = original.replace(old_text, new_text) if replace_all else original.replace(old_text, new_text, 1)
        target.write_text(updated, encoding="utf-8")
        replaced_count = count if replace_all else 1
        return json.dumps(
            {
                "path": to_display_path(target, config.workspace_root),
                "replaced_count": replaced_count,
            },
            ensure_ascii=False,
            indent=2,
        )

    return replace_text_in_file


def create_make_directory_tool(config: RuntimeConfig):
    @tool
    def make_directory(path: str) -> str:
        """Create a directory inside the workspace."""

        target = resolve_workspace_input_path(path, config.workspace_root, allow_missing=True)
        existed_before = target.exists()
        target.mkdir(parents=True, exist_ok=True)
        return json.dumps(
            {
                "path": to_display_path(target, config.workspace_root),
                "created": not existed_before,
                "already_exists": existed_before,
            },
            ensure_ascii=False,
            indent=2,
        )

    return make_directory


def create_move_path_tool(config: RuntimeConfig):
    @tool
    def move_path(source_path: str, destination_path: str, overwrite: bool = False) -> str:
        """Move or rename a file or directory inside the workspace."""

        source = resolve_workspace_input_path(source_path, config.workspace_root)
        destination = resolve_workspace_input_path(
            destination_path,
            config.workspace_root,
            allow_missing=True,
        )

        if not source.exists():
            raise FileNotFoundError(f"Path does not exist: {to_display_path(source, config.workspace_root)}")

        ensure_mutation_safe(source, config.workspace_root)
        ensure_destination_safe_for_write(destination, config.workspace_root)

        if destination.exists():
            if destination.is_dir() and source.is_file():
                raise IsADirectoryError(
                    f"Destination is a directory: {to_display_path(destination, config.workspace_root)}"
                )
            if not overwrite:
                raise FileExistsError(
                    f"Destination already exists: {to_display_path(destination, config.workspace_root)}"
                )
            ensure_mutation_safe(destination, config.workspace_root)
            if destination.is_file():
                destination.unlink()
            elif destination.is_dir():
                shutil.rmtree(destination)

        destination.parent.mkdir(parents=True, exist_ok=True)
        moved = shutil.move(str(source), str(destination))
        moved_path = Path(moved).resolve()
        return json.dumps(
            {
                "source_path": to_display_path(source, config.workspace_root),
                "destination_path": to_display_path(moved_path, config.workspace_root),
                "overwritten": overwrite,
            },
            ensure_ascii=False,
            indent=2,
        )

    return move_path


def create_delete_path_tool(config: RuntimeConfig):
    @tool
    def delete_path(path: str, recursive: bool = False) -> str:
        """Delete a file, or delete a directory when recursive is true."""

        target = resolve_workspace_input_path(path, config.workspace_root)
        if not target.exists():
            raise FileNotFoundError(f"Path does not exist: {to_display_path(target, config.workspace_root)}")

        ensure_mutation_safe(target, config.workspace_root)

        if target.is_file():
            target.unlink()
        elif target.is_dir():
            if not recursive:
                raise IsADirectoryError("Directory deletion requires recursive=true.")
            shutil.rmtree(target)
        else:
            raise ValueError(f"Unsupported path type: {to_display_path(target, config.workspace_root)}")

        return json.dumps(
            {
                "path": to_display_path(target, config.workspace_root),
                "deleted": True,
                "recursive": recursive,
            },
            ensure_ascii=False,
            indent=2,
        )

    return delete_path


def resolve_workspace_input_path(path: str, workspace_root: Path, allow_missing: bool = False) -> Path:
    normalized = path.strip() or "/"
    if normalized.startswith("/"):
        candidate = workspace_root / normalized.lstrip("/")
    else:
        candidate = workspace_root / normalized

    resolved = candidate.expanduser().resolve()
    if allow_missing:
        workspace_root_resolved = workspace_root.expanduser().resolve()
        try:
            resolved.relative_to(workspace_root_resolved)
        except ValueError as exc:
            raise ValueError(
                f"Path {resolved} is outside workspace {workspace_root_resolved}."
            ) from exc
        from runtime.host.tools.workspace import deny_if_protected_path

        deny_if_protected_path(resolved, workspace_root_resolved)
        return resolved

    return ensure_workspace_path(resolved, workspace_root)


def ensure_mutation_safe(path: Path, workspace_root: Path) -> None:
    if path == workspace_root:
        raise ValueError("Mutating the workspace root is not allowed.")

    if path.is_dir():
        for child in path.rglob("*"):
            if is_protected_path(child, workspace_root):
                raise ValueError(
                    f"Protected content prevents mutating directory: {to_display_path(path, workspace_root)}"
                )


def ensure_destination_safe_for_write(path: Path, workspace_root: Path) -> None:
    if path == workspace_root:
        raise ValueError("Writing to the workspace root path is not allowed.")
    if is_protected_path(path, workspace_root):
        raise ValueError(f"Access to protected path is denied: {to_display_path(path, workspace_root)}")


def to_command_target_path(target: Path, workspace_root: Path) -> str:
    if target == workspace_root:
        return "."
    return str(target.relative_to(workspace_root))


def format_rg_stdout(stdout: str, workspace_root: Path) -> list[str]:
    lines: list[str] = []
    for raw_line in stdout.splitlines():
        if not raw_line.strip():
            continue

        parts = raw_line.split(":", 2)
        if len(parts) != 3:
            continue

        raw_path, line_number, text = parts
        path = normalize_rg_match_path(raw_path, workspace_root)
        if path is None:
            continue

        lines.append(f"{to_display_path(path, workspace_root)}:{line_number}:{text}")

    return lines


def normalize_rg_match_path(raw_path: str, workspace_root: Path) -> Path | None:
    candidate = Path(raw_path)
    if not candidate.is_absolute():
        candidate = workspace_root / candidate

    try:
        resolved = ensure_workspace_path(candidate, workspace_root)
    except ValueError:
        return None

    if is_protected_path(resolved, workspace_root):
        return None

    return resolved


def python_rg_fallback(
    query: str,
    target: Path,
    workspace_root: Path,
    file_glob: str,
    max_results: int,
) -> list[str]:
    pattern = re.compile(query)
    paths = iter_candidate_files(target, file_glob)
    results: list[str] = []

    for file_path in paths:
        if len(results) >= max_results:
            break
        try:
            lines = file_path.read_text(encoding="utf-8", errors="replace").splitlines()
        except Exception:
            continue
        for idx, line in enumerate(lines, start=1):
            if pattern.search(line):
                results.append(f"{to_display_path(file_path, workspace_root)}:{idx}:{line}")
                if len(results) >= max_results:
                    break

    return results


def iter_candidate_files(target: Path, file_glob: str) -> Iterable[Path]:
    if target.is_file():
        yield target
        return

    if not file_glob or file_glob == "**/*":
        yield from (path for path in target.rglob("*") if path.is_file())
        return

    yield from (path for path in target.glob(file_glob) if path.is_file())
