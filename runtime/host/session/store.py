"""Session persistence for the host runtime."""

from __future__ import annotations

from datetime import datetime, timezone
from pathlib import Path
import uuid

from runtime.host.config.models import RuntimeConfig
from runtime.host.session.models import SessionRecord
from runtime.host.tools.workspace import clamp_text


def create_session_record(
    config: RuntimeConfig,
    prompt: str,
    thread_id: str,
) -> SessionRecord:
    now = utc_now_iso()
    return SessionRecord(
        session_id=uuid.uuid4().hex,
        thread_id=thread_id,
        prompt=prompt,
        status="started",
        workspace_root=str(config.workspace_root),
        model=config.model,
        started_at=now,
        updated_at=now,
    )


def save_session_record(config: RuntimeConfig, record: SessionRecord) -> Path:
    path = config.state_dir / f"{record.session_id}.json"
    record.write_to(path)
    return path


def mark_session_succeeded(record: SessionRecord, result_preview: str) -> None:
    record.status = "completed"
    record.result_preview = clamp_text(result_preview, 4000)
    record.updated_at = utc_now_iso()


def mark_session_failed(record: SessionRecord, error: str) -> None:
    record.status = "failed"
    record.error = error
    record.updated_at = utc_now_iso()


def utc_now_iso() -> str:
    return datetime.now(timezone.utc).isoformat()

