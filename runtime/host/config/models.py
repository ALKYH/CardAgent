"""Configuration models for the host runtime."""

from __future__ import annotations

from dataclasses import asdict, dataclass
import json
from pathlib import Path


@dataclass(slots=True)
class RuntimeConfig:
    model: str
    model_provider: str
    model_base_url: str | None
    model_api_key_env: str
    model_timeout_seconds: int
    model_max_retries: int
    use_external_model_fallback: bool
    workspace_root: Path
    audit_dir: Path
    state_dir: Path
    memory_files: list[str]
    command_allowlist: list[str]
    command_blocklist_terms: list[str]
    command_timeout_seconds: int
    command_output_limit: int
    response_summary_max_chars: int
    config_path: Path | None = None

    def to_pretty_json(self) -> str:
        payload = asdict(self)
        normalized = {
            key: str(value) if isinstance(value, Path) else value
            for key, value in payload.items()
        }
        return json.dumps(normalized, ensure_ascii=False, indent=2)
