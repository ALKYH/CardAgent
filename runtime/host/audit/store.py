"""Audit persistence helpers."""

from __future__ import annotations

from pathlib import Path

from runtime.host.audit.models import AuditRecord
from runtime.host.config.models import RuntimeConfig
from runtime.host.tools.workspace import clamp_text


def create_audit_record(
    config: RuntimeConfig,
    session_id: str,
    thread_id: str,
    prompt: str,
    started_at: str,
) -> AuditRecord:
    return AuditRecord(
        session_id=session_id,
        thread_id=thread_id,
        prompt=prompt,
        status="started",
        started_at=started_at,
        updated_at=started_at,
        workspace_root=str(config.workspace_root),
        model=config.model,
    )


def save_audit_record(config: RuntimeConfig, record: AuditRecord) -> Path:
    path = config.audit_dir / f"{record.session_id}.json"
    record.write_to(path)
    return path


def mark_audit_succeeded(record: AuditRecord, result: str, updated_at: str) -> None:
    record.status = "completed"
    record.result = clamp_text(result, 12000)
    record.updated_at = updated_at


def mark_audit_failed(record: AuditRecord, error: str, updated_at: str) -> None:
    record.status = "failed"
    record.error = error
    record.updated_at = updated_at
