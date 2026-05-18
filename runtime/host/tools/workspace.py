"""Workspace-scoped utility helpers."""

from __future__ import annotations

from collections.abc import Iterable
import os
from pathlib import Path


DENIED_BASENAMES = {".env"}
DENIED_PREFIXES = (".env.",)


def ensure_workspace_path(path: Path, workspace_root: Path) -> Path:
    resolved = normalize_workspace_path(path)
    workspace = normalize_workspace_path(workspace_root)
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
    path = normalize_workspace_path(path)
    workspace_root = normalize_workspace_path(workspace_root)
    try:
        relative = path.relative_to(workspace_root)
    except ValueError:
        return str(path)
    normalized = relative.as_posix()
    return "/" if normalized in {"", "."} else f"/{normalized}"


def normalize_workspace_path(path: Path) -> Path:
    resolved = path.expanduser().resolve()
    normalized = strip_windows_extended_prefix(str(resolved))
    normalized = os.path.normpath(normalized)
    return Path(normalized)


def strip_windows_extended_prefix(raw_path: str) -> str:
    if raw_path.startswith("\\\\?\\UNC\\"):
        return "\\" + raw_path[7:]
    if raw_path.startswith("\\\\?\\") or raw_path.startswith("\\??\\"):
        return raw_path[4:]
    return raw_path
