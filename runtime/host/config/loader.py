"""UTF-8 aware config loading for the host runtime."""

from __future__ import annotations

import json
import os
from pathlib import Path
from typing import Any

from runtime.host.config.models import RuntimeConfig


def load_runtime_config(
    workspace_root: Path,
    config_path: Path | None = None,
    model_override: str | None = None,
) -> RuntimeConfig:
    resolved_workspace = workspace_root.expanduser().resolve()
    load_dotenv_file(resolved_workspace / ".env")
    raw = _load_json_file(config_path) if config_path else {}

    model = (
        model_override
        or os.getenv("CARDAGENT_MODEL")
        or raw.get("model")
        or "openai:gpt-5.4"
    )
    model_provider = (
        os.getenv("CARDAGENT_MODEL_PROVIDER")
        or raw.get("model_provider")
        or infer_provider_from_model(model)
    )
    model_base_url = (
        os.getenv("CARDAGENT_MODEL_BASE_URL")
        or raw.get("model_base_url")
        or None
    )
    model_api_key_env = (
        os.getenv("CARDAGENT_MODEL_API_KEY_ENV")
        or raw.get("model_api_key_env")
        or "OPENAI_API_KEY"
    )
    model_timeout_seconds = int(
        os.getenv("CARDAGENT_MODEL_TIMEOUT_SECONDS")
        or raw.get("model_timeout_seconds")
        or 90
    )
    model_max_retries = int(
        os.getenv("CARDAGENT_MODEL_MAX_RETRIES")
        or raw.get("model_max_retries")
        or 1
    )
    use_external_model_fallback = parse_bool(
        os.getenv("CARDAGENT_USE_EXTERNAL_MODEL_FALLBACK"),
        raw.get("use_external_model_fallback"),
        default=True,
    )

    audit_dir = _resolve_path(
        raw.get("audit_dir"),
        fallback=resolved_workspace / "runtime" / "data" / "audit",
        workspace_root=resolved_workspace,
    )
    state_dir = _resolve_path(
        raw.get("state_dir"),
        fallback=resolved_workspace / "runtime" / "data" / "sessions",
        workspace_root=resolved_workspace,
    )
    memory_files = raw.get("memory_files") or ["./AGENTS.md"]
    command_allowlist = raw.get("command_allowlist") or [
        "python",
        "pytest",
        "rg",
        "uv",
        "pip",
        "git",
        "dotnet",
        "npm",
        "pnpm",
        "node",
        "cargo",
        "go",
    ]
    command_blocklist_terms = raw.get("command_blocklist_terms") or [
        "..\\",
        "../",
        "\\\\?\\",
        "\\??\\",
        " del ",
        " rmdir ",
        " rd ",
        " format ",
        " mklink ",
        " subst ",
        " robocopy ",
        " xcopy ",
        " move-item ",
        " remove-item ",
        " powershell ",
        " pwsh ",
        " cmd /c",
        " start-process ",
        " invoke-expression",
        " iex ",
        " set-location ",
        " push-location ",
        " pop-location ",
        "copy-item ",
        "copy ",
        "move ",
        "ren ",
    ]
    command_timeout_seconds = int(raw.get("command_timeout_seconds") or 120)
    command_output_limit = int(raw.get("command_output_limit") or 12000)
    response_summary_max_chars = int(
        os.getenv("CARDAGENT_RESPONSE_SUMMARY_MAX_CHARS")
        or raw.get("response_summary_max_chars")
        or 50
    )

    return RuntimeConfig(
        model=model,
        model_provider=model_provider,
        model_base_url=model_base_url,
        model_api_key_env=model_api_key_env,
        model_timeout_seconds=model_timeout_seconds,
        model_max_retries=model_max_retries,
        use_external_model_fallback=use_external_model_fallback,
        workspace_root=resolved_workspace,
        audit_dir=audit_dir,
        state_dir=state_dir,
        memory_files=memory_files,
        command_allowlist=command_allowlist,
        command_blocklist_terms=command_blocklist_terms,
        command_timeout_seconds=command_timeout_seconds,
        command_output_limit=command_output_limit,
        response_summary_max_chars=response_summary_max_chars,
        config_path=config_path.expanduser().resolve() if config_path else None,
    )


def _load_json_file(config_path: Path) -> dict[str, Any]:
    resolved = config_path.expanduser().resolve()
    with resolved.open("r", encoding="utf-8") as handle:
        data = json.load(handle)
    if not isinstance(data, dict):
        raise ValueError("Runtime config must be a JSON object.")
    return data


def _resolve_path(value: str | None, fallback: Path, workspace_root: Path) -> Path:
    if not value:
        return fallback.resolve()
    candidate = Path(value).expanduser()
    if not candidate.is_absolute():
        candidate = workspace_root / candidate
    return candidate.resolve()


def infer_provider_from_model(model: str) -> str:
    if ":" in model:
        return model.split(":", 1)[0]
    return "openai"


def parse_bool(env_value: str | None, raw_value: Any, default: bool) -> bool:
    value = env_value if env_value is not None else raw_value
    if value is None:
        return default
    if isinstance(value, bool):
        return value
    normalized = str(value).strip().lower()
    if normalized in {"1", "true", "yes", "on"}:
        return True
    if normalized in {"0", "false", "no", "off"}:
        return False
    return default


def load_dotenv_file(dotenv_path: Path) -> None:
    if not dotenv_path.exists():
        return

    for raw_line in dotenv_path.read_text(encoding="utf-8").splitlines():
        line = raw_line.strip()
        if not line or line.startswith("#") or "=" not in line:
            continue

        key, value = line.split("=", 1)
        key = key.strip()
        value = value.strip()

        if not key or key in os.environ:
            continue

        if (
            len(value) >= 2
            and value[0] == value[-1]
            and value[0] in {"'", '"'}
        ):
            value = value[1:-1]

        os.environ[key] = value
