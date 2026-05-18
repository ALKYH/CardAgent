# 手动 E2E 操作指引

## 目标

本文档用于手动执行 `CardAgent` Runtime 的 E2E 测试，验证以下主逻辑：

- 自动读取环境变量
- 启动 CLI
- 创建 Deep Agents Runtime
- 调用 LLM API
- 读取工作区文档
- 返回总结结果

## 重要说明

当前 Runtime **已经支持自动加载项目根目录的 `.env` 文件**。  
也就是说，只要你在工作区根目录放置 `.env`，直接执行 CLI 时就会自动读取其中的环境变量。

## 推荐的两条测试路径

### 路径 A：OpenAI / OpenAI-compatible API

适用于：

- 官方 OpenAI API
- 第三方 OpenAI-compatible API
- 自建 OpenAI-compatible 网关
- `deepseek + base_url` 这种兼容 OpenAI API 的接入方式

### 路径 B：DeepSeek provider

适用于：

- 你希望直接通过 `deepseek:*` provider 接入

注意：

如果走这条路径，当前 Python 环境必须安装：

```powershell
pip install langchain-deepseek
```

否则 Runtime 会在初始化模型阶段失败。

## 第一步：检查 `.env` 的模型路线

先打开 `.env`，看你当前走的是哪条路线。

### 如果你看到类似：

```text
CARDAGENT_MODEL=openai:gpt-4o-mini
CARDAGENT_MODEL_PROVIDER=openai
CARDAGENT_MODEL_BASE_URL=https://example.com/v1
```

这属于 `OpenAI-compatible` 路线。

### 如果你看到类似：

```text
CARDAGENT_MODEL=deepseek-v4-flash
CARDAGENT_MODEL_PROVIDER=deepseek
CARDAGENT_MODEL_BASE_URL=https://api.deepseek.com
```

这也可以作为 `OpenAI-compatible` 路线使用。  
当前 Runtime 已支持在存在 `model_base_url` 时，把这类配置按兼容 OpenAI API 的方式处理。

### 如果你看到类似：

```text
CARDAGENT_MODEL=deepseek:deepseek-chat
CARDAGENT_MODEL_PROVIDER=deepseek
```

这属于 `DeepSeek provider` 原生路线。

## 第二步：打印当前 Runtime 配置

直接执行：

```powershell
python -m runtime.host.app --workspace e:\Projects\CardAgent --print-config
```

你应重点确认：

- `model`
- `model_provider`
- `model_base_url`
- `use_external_model_fallback`
- `model_api_key_env`

如果这些字段与你 `.env` 一致，就说明自动加载成功。

## 第三步：执行 E2E 测试

推荐的最小 E2E 测试命令：

```powershell
python -m runtime.host.app --workspace e:\Projects\CardAgent --thread-id e2e-manual-run --prompt "Read the docs in this workspace and summarize the current MVP scope of CardAgent runtime in concise Chinese. Do not modify files. Do not run commands unless absolutely necessary."
```

## 保留：手动注入 `.env` 的方式

如果你想在某个 PowerShell 窗口里显式覆盖或调试环境变量，也可以手动注入：

```powershell
$lines = Get-Content '.env' -Encoding UTF8
foreach ($line in $lines) {
  if ($line -match '^[A-Za-z_][A-Za-z0-9_]*=') {
    $parts = $line -split '=', 2
    [System.Environment]::SetEnvironmentVariable($parts[0], $parts[1], 'Process')
  }
}
```

执行完后，这些环境变量只在当前 PowerShell 窗口中生效。

## 按路线分别说明

### 路线 A：OpenAI-compatible API

推荐 `.env` 至少包含：

```text
OPENAI_API_KEY=your-key
CARDAGENT_MODEL=openai:gpt-4o-mini
CARDAGENT_MODEL_PROVIDER=openai
CARDAGENT_USE_EXTERNAL_MODEL_FALLBACK=true
CARDAGENT_MODEL_BASE_URL=https://your-compatible-endpoint/v1
```

如果你走的是官方 OpenAI，可把：

```text
CARDAGENT_MODEL_BASE_URL=
```

留空。

### 路线 B：DeepSeek provider

推荐 `.env` 至少包含：

```text
CARDAGENT_MODEL=deepseek:deepseek-chat
CARDAGENT_MODEL_PROVIDER=deepseek
DEEPSEEK_API_KEY=your-key
```

但在运行前，必须先安装：

```powershell
pip install langchain-deepseek
```

否则会报错：

```text
ImportError: Initializing ChatDeepSeek requires the langchain-deepseek package.
```

## 你当前这次测试发生了什么

本次我在自动读取 `.env` 后实际执行了一次 E2E，结果是：

- Runtime 自动读取 `.env` 成功
- Runtime 已成功进入真实模型调用阶段
- Session / Audit 已成功落盘
- 失败点是外部兼容 API 返回 `401`

错误摘要：

```text
openai.AuthenticationError: Error code: 401
```

这说明：

1. `.env` 自动加载已经生效。
2. 当前 `deepseek + base_url` 已被当作 OpenAI-compatible 外部 API 路线处理。
3. 当前阻塞点是 API Key 无效，而不是本地 Runtime 逻辑错误。

## 建议的最短成功路径

如果你的目标是“先尽快跑通一次 E2E”，建议这样做：

1. 保持当前 `.env` 路线不变
2. 修正 `.env` 中对应的 API Key
3. 执行 `--print-config`
4. 再执行 E2E 命令

推荐参考：

```text
OPENAI_API_KEY=your-valid-key
CARDAGENT_MODEL=deepseek-v4-flash
CARDAGENT_MODEL_PROVIDER=deepseek
CARDAGENT_USE_EXTERNAL_MODEL_FALLBACK=true
CARDAGENT_MODEL_BASE_URL=https://api.deepseek.com
CARDAGENT_MODEL_TIMEOUT_SECONDS=90
CARDAGENT_MODEL_MAX_RETRIES=1
```

## 成功后的预期

如果测试成功，你应该看到：

- CLI 输出一段中文总结
- `runtime/data/sessions/` 下出现新的 session 文件
- `runtime/data/audit/` 下出现新的 audit 文件

## 失败时先看什么

### 如果报 provider 依赖缺失

说明当前 provider 对应的 LangChain 集成包没装。

### 如果报 API 超时

优先检查：

- Base URL 是否可达
- API Key 是否正确
- 当前网络是否能访问目标服务

### 如果报 `401`

优先检查：

- `.env` 中的 `OPENAI_API_KEY`
- 该 key 是否对应 `CARDAGENT_MODEL_BASE_URL` 指向的服务
- 当前服务是否真的接受 OpenAI-compatible Bearer Token

### 如果 `--print-config` 和 `.env` 内容不一致

说明：

- 你可能没有从项目根目录运行命令
- 或 `.env` 不在工作区根目录
