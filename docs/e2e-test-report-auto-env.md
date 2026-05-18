# E2E 测试记录：自动读取 `.env`

## 测试目标

验证 Runtime 在自动读取项目根目录 `.env` 后，是否能够完成主链路启动并进入真实模型调用。

## 测试时间

- 日期：2026-05-18

## 测试命令

```powershell
python -m runtime.host.app --workspace e:\Projects\CardAgent --thread-id e2e-auto-env-compat --prompt "Read the docs in this workspace and summarize the current MVP scope of CardAgent runtime in concise Chinese. Do not modify files. Do not run commands unless absolutely necessary."
```

## 自动加载结果

通过 `--print-config` 已确认 `.env` 自动生效，关键字段如下：

- `model = deepseek-v4-flash`
- `model_provider = deepseek`
- `model_base_url = https://api.deepseek.com`
- `model_api_key_env = OPENAI_API_KEY`

## 测试结果

结果：**部分通过**

通过部分：

- Runtime 自动读取 `.env` 成功
- 配置解析成功
- 兼容 API 路线模型构造成功
- Deep Agents 主流程成功进入执行
- Session 成功落盘
- Audit 成功落盘

失败部分：

- 外部兼容 API 返回认证失败

## 错误摘要

```text
openai.AuthenticationError: Error code: 401
Authentication Fails, Your api key is invalid
```

## 证据

本次生成了新的状态和审计文件：

- `runtime/data/sessions/3c417fbe2f1049b8ae510ed7500f8b59.json`
- `runtime/data/audit/3c417fbe2f1049b8ae510ed7500f8b59.json`

## 结论

当前已经可以确认：

1. Runtime 自动读取 `.env` 的能力正常。
2. `deepseek + base_url` 的兼容 API 降级路线已成功接入。
3. 本地主逻辑已经跑通到真实外部 API 调用。
4. 当前唯一阻塞点是 `.env` 中使用的 API Key 无效。

## 下一步建议

1. 修正 `.env` 中对应的 API Key。
2. 再次执行同一条 E2E 命令。
3. 如果仍失败，优先检查：
   - `CARDAGENT_MODEL_BASE_URL`
   - `OPENAI_API_KEY`
   - 目标服务是否确实兼容 OpenAI API
