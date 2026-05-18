# CLI 使用指引

## 当前提供的两种启动方式

### 方式 1：标准 Python 模块启动

```powershell
python -m runtime.host.app --workspace e:\Projects\CardAgent --interactive
```

### 方式 2：快速启动脚本

```powershell
.\start-cardagent.ps1 -Interactive
```

## 单次执行

```powershell
python -m runtime.host.app --workspace e:\Projects\CardAgent --prompt "阅读 docs 并总结当前 MVP 范围"
```

或：

```powershell
.\start-cardagent.ps1 -Prompt "阅读 docs 并总结当前 MVP 范围"
```

也可以显式指定输出格式：

```powershell
python -m runtime.host.app --workspace e:\Projects\CardAgent --output-format terminal --prompt "阅读 docs 并总结当前 MVP 范围"
python -m runtime.host.app --workspace e:\Projects\CardAgent --output-format markdown --prompt "阅读 docs 并总结当前 MVP 范围"
python -m runtime.host.app --workspace e:\Projects\CardAgent --output-format plain --prompt "阅读 docs 并总结当前 MVP 范围"
```

## 交互模式

```powershell
python -m runtime.host.app --workspace e:\Projects\CardAgent --interactive
```

说明：

- 交互壳会立即启动
- Runtime 会在你第一次真正发送 prompt 时才初始化
- 你也可以先输入 `/init` 主动初始化
- 这样可以避免外部模型初始化慢时看起来像“卡死”

进入后可用命令：

- `/help`
- `/config`
- `/workspace`
- `/workspace <path>`
- `/thread <id>`
- `/mode`
- `/mode auto`
- `/mode plan`
- `/mode react`
- `/rewrite`
- `/rewrite auto`
- `/rewrite on`
- `/rewrite off`
- `/init`
- `/exit`
- `/quit`

其他任意输入都会作为 prompt 发给 agent。

## 工作区切换

交互模式下现在支持直接切换工作区，无需退出 CLI：

```text
/workspace
/workspace e:\Projects\AnotherProject
```

切换后：

- 当前 `workspace_root` 会更新
- Runtime 会在下一次 prompt 时重新初始化
- 当前 thread id 与模式设置会保留

## 输入提示词改写

当前 CLI 新增了一层输入提示词改写功能，用于在真正发给 agent 之前补充运行上下文，让任务更稳地命中当前工作模式和工作区约束。

支持三种模式：

- `auto`：默认。必要时自动补充 runtime 上下文
- `on`：总是改写
- `off`：完全关闭

交互模式下可以切换：

```text
/rewrite auto
/rewrite on
/rewrite off
```

单次命令模式下可以指定：

```powershell
python -m runtime.host.app --workspace e:\Projects\CardAgent --prompt-rewrite auto --prompt "检查目录"
python -m runtime.host.app --workspace e:\Projects\CardAgent --prompt-rewrite on --prompt "新建一个 test 文件夹"
```

## 写操作审批

当前 CLI 已支持对需要审批的写操作在终端内进行恢复执行。

当任务触发以下工具时，CLI 会先显示审批请求，再等待你输入决定：

- `write_text_file`
- `replace_text_in_file`
- `make_directory`
- `move_path`
- `delete_path`
- `run_command`

当前交互式审批支持：

- `approve`
- `reject`

如果不审批就直接恢复不了，Agent 会停在中断状态；现在这条恢复链路已经在 CLI 中补齐，因此多轮对话下的写操作不会再错误回落到上一轮结果。

## 调用失败兜底与防干扰

当前 CLI 已增加两层保护，用于处理运行中被打断的工具调用：

- 如果检测到类似 `Tool call ... was cancelled - another message came in before it could be completed.` 的结果，Runtime 会把它识别为线程干扰，而不是最终答案
- Runtime 会自动在隔离的重试线程里重跑当前这一轮，尽量避开历史残留消息污染

交互层也增加了运行状态保护：

- 当前轮执行尚未结束时，不会接受新的同会话输入去抢占运行中的线程
- 终端里会显示 `Runtime: detected cancelled tool calls; retrying in isolated turn`

## 命令执行说明

`run_command` 当前支持受控的 Windows 目录前缀写法，例如：

```text
cd runtime && python --version
cd /d E:\Projects\CardAgent && npm run build
```

执行规则：

- 会先解析前置 `cd`
- 会校验目标目录必须仍在当前 workspace 内
- 然后在该目录下执行后续命令

如果命令失败，CLI 现在会优先返回更明确的受控错误，例如：

- 目标目录超出当前 workspace
- 工作目录不存在
- 可执行文件不在 PATH 中

## Windows 路径兜底

当前 Runtime 已对 Windows 绝对路径和扩展路径前缀做统一规范化处理，例如：

- `E:\Projects\webtest\src\styles.css`
- `\\?\E:\Projects\webtest\src\styles.css`

这两种形式现在都会被识别为同一个工作区内路径，避免出现“明明在工作区内却被误判为 outside workspace”的错误。

## 标准工作模式

Runtime 现在支持两种标准 agent 工作模式，并默认通过 `auto` 自动选择：

- `plan-execute`：适用于大任务、复杂任务、多步骤任务。会先规划，再按清单逐步执行，每步执行后输出阶段反思，再继续推进。
- `react`：适用于小任务、局部任务、快速问答或小范围修改。会按上下文循环选择工具，根据工具结果做反思，并判断是否继续。
- `auto`：默认模式。Runtime 会根据任务复杂度在 `plan-execute` 和 `react` 之间自动切换。

在交互模式下可以随时切换：

```text
/mode auto
/mode plan
/mode react
```

在单次命令模式下可以显式指定：

```powershell
python -m runtime.host.app --workspace e:\Projects\CardAgent --mode plan-execute --prompt "先规划并完成这个复杂改造任务"
python -m runtime.host.app --workspace e:\Projects\CardAgent --mode react --prompt "读取这个文件并告诉我问题在哪"
```

## CLI 格式化显示

当前 CLI 为不同工作模式提供了统一的格式化输出：

- `terminal`：默认格式。适合终端直接查看，会把模式、计划、步骤执行、工具调用、反思和最终结果按块状结构输出。
- `markdown`：适合复制到 Markdown 文档、Issue、PR 评论或知识库，会输出 `# / ## / ###` 结构化内容。
- `plain`：只输出最终回答正文，适合脚本调用或重定向。

另外，CLI 现在统一采用更清晰的文本块格式：

- 启动时显示 `Session` 面板
- prompt 改写时显示 `Prompt Rewrite` 面板
- 审批时显示 `Approval Required` 面板
- runtime 初始化时显示 `Runtime` 面板
- 切换工作区时显示 `Workspace Switched` 面板

### 终端格式

在 `terminal` 模式下：

- `Plan+Execute` 会显示模式头、计划清单、每一步执行摘要、反思结果和最终回答
- `ReAct` 会显示迭代序号、当前状态、工具调用、反思摘要和最终回答

### Markdown 格式

在 `markdown` 模式下：

- `Plan+Execute` 会输出 `Plan`、`Execution`、`Final Response`
- `ReAct` 会输出 `ReAct Iterations`、`Final Response`

示例：

```powershell
python -m runtime.host.app --workspace e:\Projects\CardAgent --mode plan-execute --output-format markdown --prompt "先规划并完成这个复杂改造任务"
.\start-cardagent.ps1 -Mode react -OutputFormat markdown -Prompt "读取这个文件并告诉我问题在哪"
```

如果你希望直接生成 Markdown 文本文件，也可以使用重定向：

```powershell
python -m runtime.host.app --workspace e:\Projects\CardAgent --mode plan-execute --output-format markdown --prompt "先规划并完成这个复杂改造任务" > run-report.md
```

## 当前可用的项目维护工具

Runtime 当前除了 `deepagents` 自带文件工具外，还额外提供了一组更偏项目维护的基础工具，方便 agent 参考 `deepagents` 的使用习惯完成增删改查：

- `list_directory`：列出工作区目录，支持递归
- `glob_search`：按 glob 模式查找文件或目录
- `rg_search`：优先使用 `rg` 做内容搜索，回退到 Python 搜索
- `read_text_file`：按 UTF-8 读取文本文件并带行号返回
- `write_text_file`：按 UTF-8 新建或覆盖文本文件
- `replace_text_in_file`：按文本替换文件内容
- `make_directory`：创建目录
- `move_path`：移动或重命名文件、目录
- `delete_path`：删除文件，或递归删除目录
- `run_command`：在工作区内执行受控命令

这些工具都会遵守当前工作区边界，并对 `.env` 一类敏感路径做保护，避免中文内容读写乱码。

## 快速命令入口

如果你已经安装了当前项目的脚本入口，也可以直接使用：

```powershell
cardagent --interactive
```

或：

```powershell
cardagent-runtime --interactive
```

## 推荐用法

### 快速验证配置

```powershell
python -m runtime.host.app --workspace e:\Projects\CardAgent --print-config
```

### 启动交互式 runtime

```powershell
.\start-cardagent.ps1 -Interactive
```

### 执行一次最小任务

```powershell
.\start-cardagent.ps1 -Prompt "Read the docs in this workspace and summarize the current MVP scope of CardAgent runtime in concise Chinese."
```
