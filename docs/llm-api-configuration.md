# LLM API 配置与外部 API 降级指引

## 目标

当前 Runtime 默认使用模型字符串方式接入 LLM，例如：

- `openai:gpt-5.4`

为了在默认 OpenAI 官方链路不可用、超时、或需要接入第三方 OpenAI-compatible 服务时保持可用性，Runtime 现在支持：

- 从环境变量读取 LLM API 配置
- 自动切换到外部 OpenAI-compatible API
- 通过 CLI 显式覆盖外部 API Base URL

## 当前支持的两种模式

### 模式 A：默认模式

直接使用模型字符串：

```text
openai:gpt-5.4
```

在这种模式下，Runtime 会把模型配置直接交给 `deepagents`。

### 模式 B：外部 API 降级模式

当你提供了外部 OpenAI-compatible API 配置时，Runtime 会构造 `ChatOpenAI(...)` 实例并直接传给 `create_deep_agent(...)`。

这适合：

- 官方 OpenAI API 网络不稳定
- 使用 Azure OpenAI 兼容网关
- 使用第三方 OpenAI-compatible 服务
- 使用自建代理或网关

## 环境变量

### 基本变量

- `CARDAGENT_MODEL`
- `CARDAGENT_MODEL_PROVIDER`
- `CARDAGENT_MODEL_BASE_URL`
- `CARDAGENT_MODEL_API_KEY_ENV`
- `CARDAGENT_MODEL_TIMEOUT_SECONDS`
- `CARDAGENT_MODEL_MAX_RETRIES`
- `CARDAGENT_USE_EXTERNAL_MODEL_FALLBACK`

### API Key 变量

Runtime 默认读取：

- `OPENAI_API_KEY`

如果你希望改成其他环境变量名，可设置：

- `CARDAGENT_MODEL_API_KEY_ENV`

例如：

```powershell
$env:CARDAGENT_MODEL_API_KEY_ENV="MY_LLM_API_KEY"
$env:MY_LLM_API_KEY="your-token"
```

## 推荐配置方式

### 方式 1：继续使用默认 OpenAI

```powershell
$env:OPENAI_API_KEY="your-openai-key"
python -m runtime.host.app --workspace e:\Projects\CardAgent --print-config
```

### 方式 2：切到外部 OpenAI-compatible API

```powershell
$env:CARDAGENT_MODEL="openai:gpt-4o-mini"
$env:CARDAGENT_MODEL_PROVIDER="openai"
$env:CARDAGENT_MODEL_BASE_URL="https://your-compatible-endpoint/v1"
$env:OPENAI_API_KEY="your-external-api-key"
$env:CARDAGENT_USE_EXTERNAL_MODEL_FALLBACK="true"
python -m runtime.host.app --workspace e:\Projects\CardAgent --print-config
```

### 方式 3：命令行临时覆盖 Base URL

```powershell
$env:OPENAI_API_KEY="your-external-api-key"
python -m runtime.host.app --workspace e:\Projects\CardAgent --model openai:gpt-4o-mini --model-base-url https://your-compatible-endpoint/v1 --print-config
```

## 配置优先级

优先级从高到低如下：

1. CLI 显式参数
2. `CARDAGENT_*` 环境变量
3. JSON 配置文件
4. 代码默认值

## 外部 API 降级触发条件

当前 Runtime 会在以下条件同时满足时，启用外部 API 降级模式：

1. `use_external_model_fallback = true`
2. `model_base_url` 已配置
3. `model_provider` 为：
   - `openai`
   - `openai_compatible`
   - `compatible`

一旦触发，Runtime 将：

- 从 `model` 中提取真实模型名
- 从 `model_api_key_env` 指向的环境变量读取 API Key
- 构造 `ChatOpenAI(...)`
- 把这个模型实例传给 `create_deep_agent(...)`

## 示例

如果你有一个兼容 OpenAI API 的外部服务：

```powershell
$env:CARDAGENT_MODEL="openai:gpt-4o-mini"
$env:CARDAGENT_MODEL_PROVIDER="openai"
$env:CARDAGENT_MODEL_BASE_URL="https://example.com/v1"
$env:OPENAI_API_KEY="sk-example"
$env:CARDAGENT_MODEL_TIMEOUT_SECONDS="60"
$env:CARDAGENT_MODEL_MAX_RETRIES="2"
$env:CARDAGENT_USE_EXTERNAL_MODEL_FALLBACK="true"

python -m runtime.host.app --workspace e:\Projects\CardAgent --prompt "Summarize the current runtime MVP."
```

## 故障排查

### 情况 1：提示缺少 API Key

检查：

- `OPENAI_API_KEY` 是否存在
- 或 `CARDAGENT_MODEL_API_KEY_ENV` 指向的环境变量是否存在

### 情况 2：仍然走默认模式

检查：

- `CARDAGENT_MODEL_BASE_URL` 是否设置
- `CARDAGENT_USE_EXTERNAL_MODEL_FALLBACK` 是否为 `true`
- `CARDAGENT_MODEL_PROVIDER` 是否为 `openai` / `openai_compatible` / `compatible`

### 情况 3：外部 API 超时

可尝试：

- 调大 `CARDAGENT_MODEL_TIMEOUT_SECONDS`
- 调整 `CARDAGENT_MODEL_MAX_RETRIES`
- 更换更稳定的兼容服务地址

## 结论

现在 Runtime 已支持：

- 从环境变量读取 LLM API 设置
- 在默认链路不理想时切换到外部 OpenAI-compatible API
- 用最小改动保持现有 `deepagents` 主流程不变
