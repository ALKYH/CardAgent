# Agent MVP Bootstrap

## 当前完成范围

当前代码实现已覆盖工作包：

- `PC-WP-02 Runtime 目录骨架`
- `PC-WP-03 配置系统与启动入口`
- `PC-WP-04 DeepAgent 封装层`
- `PC-WP-05 文件工具层`
- `PC-WP-06 Shell 执行工具层`
- `PC-WP-07 Session 状态层`
- `PC-WP-08 Audit 审计层`

当前尚未实现：

- `PC-WP-09 Bridge 抽象层的具体接口`

## 当前结构

```text
AGENTS.md
pyproject.toml
runtime/
  host/
    app/
    agent/
    audit/
    bridge/
    config/
    session/
    tools/
  data/
    sessions/
    memory/
    audit/
    cache/
```

## 当前行为

目前 Runtime 支持：

- 通过 CLI 启动
- 通过交互式 CLI 启动
- 指定工作区
- 解析 UTF-8 JSON 配置
- 选择 LLM API 模型
- 基于 `deepagents` + `FilesystemBackend` 构建主 Agent
- 加载项目级 `AGENTS.md`
- 对 `write_file` / `edit_file` 启用审批策略
- 提供受控 `run_command`
- 保存会话状态到 `runtime/data/sessions`
- 保存审计记录到 `runtime/data/audit`

当前 Runtime 还不支持：

- MCU Bridge 接口实现

## 运行方式

### 打印配置

```powershell
python -m runtime.host.app --workspace e:\Projects\CardAgent --print-config
```

### 使用样例配置

```powershell
python -m runtime.host.app --workspace e:\Projects\CardAgent --config e:\Projects\CardAgent\runtime\host\config\runtime.example.json --print-config
```

### 直接调用 Agent

前提：

- 环境中已安装 `deepagents`
- 已配置对应 LLM API 凭据

示例：

```powershell
python -m runtime.host.app --workspace e:\Projects\CardAgent --prompt "阅读 docs 并总结当前 MVP 范围"
```

### 交互式 CLI

```powershell
python -m runtime.host.app --workspace e:\Projects\CardAgent --interactive
```

### 快速启动

```powershell
.\start-cardagent.ps1 -Interactive
```

## 当前实现决策

- 模型接入走 `LLM API`
- 默认模型字符串为 `openai:gpt-5.4`
- 文件能力走 `FilesystemBackend`
- 不直接依赖 `Deep Agents Code CLI`
- 当前通过自定义工具暴露受控 `run_command`
- 当前使用 `MemorySaver()` 作为最小 checkpointer
- 当前会话与审计由 Runtime 主动落盘

## 下一步建议

下一阶段应优先进入：

1. `PC-WP-09 Bridge 抽象层`
2. `PC-WP-10 最小闭环联调`
3. `PC-WP-11 打包与便携部署`

其中最关键的是把现有状态与审计数据接入后续 Bridge 抽象，为 MCU 第二阶段接入留出稳定边界。
