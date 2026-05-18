"""Workspace-scoped utility helpers."""

from __future__ import annotations

from collections.abc import Iterable
from pathlib import Path


DENIED_BASENAMES = {".env"}
DENIED_PREFIXES = (".env.",)


def ensure_workspace_path(path: Path, workspace_root: Path) -> Path:
    resolved = path.expanduser().resolve()
    workspace = workspace_root.expanduser().resolve()
    try:
        resolved.relative_to(workspace)
    except ValueError as exc:
        raise ValueError(f"Path {resolved} is outside workspace {workspace}.") from exc
    deny_if_protected_path(resolved, workspace)
    return resolved


def clamp_text(text: str, limit: int) -> str:
    if len(text) <= limit:
        return text
    omitted = len(text) - limit
    return f"{text[:limit]}\n...[truncated {omitted} chars]"


def deny_if_protected_path(path: Path, workspace_root: Path) -> None:
    relative_parts = path.relative_to(workspace_root).parts
    for part in relative_parts:
        lowered = part.lower()
        if lowered in DENIED_BASENAMES or lowered.startswith(DENIED_PREFIXES):
            raise ValueError(f"Access to protected path is denied: {to_display_path(path, workspace_root)}")


def is_protected_path(path: Path, workspace_root: Path) -> bool:
    try:
        deny_if_protected_path(path, workspace_root)
    except ValueError:
        return True
    return False


def filter_visible_paths(paths: Iterable[Path], workspace_root: Path) -> list[Path]:
    visible: list[Path] = []
    for path in paths:
        if is_protected_path(path, workspace_root):
            continue
        visible.append(path)
    return visible


def to_display_path(path: Path, workspace_root: Path) -> str:
    try:
        relative = path.relative_to(workspace_root)
    except ValueError:
        return str(path)
    normalized = relative.as_posix()
    return "/" if normalized in {"", "."} else f"/{normalized}"
