# Portable Host Runtime PRD

## 1. 文档信息

- 文档名称：Portable Host Runtime PRD
- 当前阶段：MVP 定义
- 适用范围：`CardAgent` 第一阶段
- 关联文档：
  - [Portable Host Runtime 需求分析](./portable-host-runtime-requirements.md)
  - [Portable Host Runtime 实施清单](./portable-host-runtime-checklist.md)
  - [工作包清单与执行顺序](./work-package-breakdown.md)

## 2. 产品摘要

`CardAgent` 的第一阶段产品不是 MCU 固件本身，而是一个**可独立运行、可便携部署、可审计、可恢复的 PC 端 Agent Runtime**。

这个 Runtime 在未来双层架构中承担 `Fast Layer`：

- `Planner`
- `Builder`
- `Executor`

而 MCU 在后续阶段承担 `Slow Layer`：

- `MetaPlanner`
- `Continuity`
- `Reflection`

本 PRD 定义的 MVP 目标是：

**先交付一个不依赖 MCU、可在 PC 上独立运行的最小 Coding Agent Runtime，并为未来 MCU 接入预留清晰接口。**

## 3. 背景与问题定义

### 3.1 背景

项目的长期目标是构建一个双层 Agent 系统：

- PC 负责热路径执行
- MCU 负责低功耗常驻的连续性与长期状态
- BLE 负责摘要热同步
- USB 负责冷同步、归档与快照交换

但如果在第一阶段就把 MCU 纳入关键路径，会导致：

- PC Runtime 无法独立闭环
- 启动与调试复杂度大幅增加
- 协议与固件问题反向阻塞 Agent 主体开发
- 编码、审计、状态恢复等基础能力迟迟无法定型

### 3.2 核心问题

当前需要先解决的问题是：

**如何基于 `deepagents` 实现一个可独立运行、可便携部署、适合 Coding Agent 场景的 Host Runtime MVP。**

这个 MVP 必须：

- 能在没有 MCU 的情况下独立运行
- 能在本地工作区完成最小编码任务闭环
- 能显式控制权限、命令执行和审计
- 能统一处理 `UTF-8`，尤其是中文内容
- 能为后续 MCU 接入保留桥接边界

## 4. 产品目标

### 4.1 MVP 目标

第一阶段 MVP 必须实现：

- 在 Windows 优先的 PC 环境中独立启动
- 指定工作区后运行一个最小 Coding Agent
- 完成 `读代码 -> 制定计划 -> 修改文件 -> 执行验证 -> 输出总结`
- 保存会话状态、审计日志和运行摘要
- 使用便携目录结构部署
- 显式统一 `UTF-8`
- 不依赖 MCU 存在

### 4.2 非目标

以下内容不属于第一阶段 MVP：

- MCU 参与热路径控制
- BLE 热同步
- USB 自动冷同步
- MCU 直接调用 LLM API
- 多设备一致性
- 图形界面
- 多代理复杂编排
- 自动技能市场

## 5. 产品定位

Portable Host Runtime 的产品定位是：

**一个面向本地代码任务的、基于 Deep Agents SDK 的便携式 Agent 执行容器。**

它不是：

- 一个直接运行在 MCU 上的 Agent
- 一个必须联网到特定云平台才能工作的重型服务
- `deepagents` CLI 的简单包装

它是：

- 一个使用 `deepagents` 作为核心引擎的本地执行壳
- 一个未来可放入 MCU 外挂存储携带的便携 Runtime
- 一个对工作区、命令执行、状态与审计有显式约束的产品化宿主层

## 6. 用户与核心场景

### 6.1 目标用户

- 本地开发者
- 需要在不同 PC 上携带 Agent 能力的使用者
- 后续负责 MCU/PC 双层系统联调的开发者

### 6.2 核心场景

#### 场景 A：本地代码任务

用户在某台 PC 上启动 Runtime，指定工作区并输入任务，Agent：

- 读取代码
- 规划步骤
- 修改文件
- 运行构建或测试
- 输出总结与审计

#### 场景 B：便携式运行

用户将 Runtime 目录整体复制到其他机器上，在没有 MCU 的情况下仍可启动和运行。

#### 场景 C：未来接入准备

虽然当前不接 MCU，但 Runtime 的会话状态、运行摘要、桥接接口和审计结构已经为第二阶段接入做准备。

## 7. 需求提炼

以下是对前序需求文档的进一步收敛。

### 7.1 产品级硬约束

1. 第一阶段产品必须能**脱离 MCU 独立运行**。
2. 所有文本输入输出必须统一采用 `UTF-8`。
3. 对中文路径、中文注释、中文日志、中文审计必须稳定。
4. Runtime 必须对写文件和执行命令提供可审计路径。
5. Runtime 必须限制对工作区外部路径的访问。
6. Runtime 必须支持可恢复的会话状态。
7. Runtime 必须以“便携目录”而不是“复杂安装流程”为主要部署模型。

### 7.2 Agent 能力边界

MVP Agent 只解决以下任务：

- 小规模代码修改
- Bug 修复
- 代码解释并局部重构
- 构建与测试验证

MVP Agent 不解决：

- 大规模跨仓库编排
- 长时间后台自主运行
- 自动化发布
- 无约束 Shell 探索

## 8. 为什么基于 Deep Agents SDK，而不是直接使用 Deep Agents Code

参考官方文档，`deepagents` 是一个构建 Agent 的 SDK / harness，提供：

- 任务规划
- 文件系统工具
- 记忆
- 子代理
- Human-in-the-loop
- Durable execution

而 `Deep Agents Code` 是一个终端编码 Agent 产品。  
但官方文档明确说明，`Deep Agents Code` **不官方支持 Windows**。因此本项目第一阶段不应直接依赖该 CLI 作为产品基础，而应基于 **Deep Agents SDK 自建 Runtime 封装层**。

这意味着本产品的技术路线是：

- 使用 `create_deep_agent(...)` 作为引擎入口
- 自己实现 CLI、配置、审计、会话、桥接和打包层
- 不把 `dcode` 当作最终产品内核

## 9. Deep Agents 对 MVP 的直接启发

根据官方文档，以下能力与本 MVP 最相关：

### 9.1 规划与工具调用

Deep Agents 内置了适合复杂任务的工具调用循环与计划能力，适合作为 Coding Agent 的基础执行内核。

### 9.2 文件系统后端

Deep Agents 通过 backend 暴露文件工具，内置：

- `ls`
- `read_file`
- `glob`
- `grep`
- `write_file`
- `edit_file`

这正好适合最小代码修改工作流。

### 9.3 人工审批

Deep Agents 支持通过 `interrupt_on` 配置工具审批。  
官方明确要求 Human-in-the-loop 需要 checkpointer，这与我们对“可恢复、可审计”的要求一致。

### 9.4 记忆与 AGENTS.md

官方推荐通过 `memory=[...]` 加载 `AGENTS.md` 文件为 Agent 提供额外上下文。  
这非常适合作为项目规则、编码规范、UTF-8 约束和中文处理要求的承载体。

### 9.5 Skills

官方指出 `skills` 适合承载可复用流程和专业说明，并采用按需加载。  
但对当前 MVP 来说，skills 不是必需前提，应作为第二层增强而非第一层复杂度来源。

### 9.6 Subagents

官方明确说明，subagents 更适合：

- 多步复杂任务
- 上下文隔离
- 专门化子任务

同时也明确指出，不适合：

- 简单单步任务
- 需要保留中间上下文的场景
- 开销大于收益的场景

因此本项目的 MVP **不引入自定义 subagents**，默认走单 Agent 主流程。是否完全禁用默认 `general-purpose` subagent，可在实现时通过 harness profile 决定，但产品需求层面不把 delegation 作为 MVP 依赖。

## 10. MVP 产品方案

### 10.1 核心策略

MVP 采用“Deep Agents SDK + 本地 Runtime 壳”的实现方式：

- `deepagents` 负责 Agent 核心编排
- Runtime 负责宿主级控制
- Runtime 自己维护配置、审计、状态、打包和桥接抽象

### 10.2 MVP 组成

MVP 包含以下模块：

1. Runtime Shell
2. Agent Orchestrator
3. Workspace File Tools
4. Controlled Command Tool
5. Session / State
6. Audit
7. Bridge Abstraction

## 11. MVP 实现方式

这一部分是本 PRD 对“如何实现 Agent MVP”的正式定义。

### 11.1 Agent 创建方式

MVP 使用 `create_deep_agent(...)` 创建主 Agent。

核心原则：

- 使用官方内置系统 prompt 作为基础，不复制其原文
- 通过自定义 `system_prompt` 叠加本项目约束
- 利用官方 built-in planning / filesystem orchestration

推荐形态：

```python
agent = create_deep_agent(
    model=model_id,
    backend=backend,
    system_prompt=project_system_prompt,
    memory=memory_files,
    tools=custom_tools,
    permissions=permissions,
    interrupt_on=interrupt_policy,
    checkpointer=checkpointer,
)
```

### 11.2 Backend 选择

MVP 不直接依赖 `Deep Agents Code` 的运行方式，而使用 SDK backend。

推荐选择：

- 工作区文件访问：`FilesystemBackend(root_dir=<workspace_abs_path>)`
- 长期 memory：第一阶段默认不启用 agent 自写的跨线程持久 memory
- Scratch / 短期状态：由 Deep Agents 的线程状态与 Runtime 会话层共同承担

#### 关键决策

MVP **不优先使用 `LocalShellBackend` 作为总后端**，原因是官方文档明确指出它直接在宿主机上执行 Shell，且权限规则并不能约束 Shell 执行路径。  
对于本项目而言，我们更需要：

- 工作区边界控制
- 命令白名单或审批
- 超时
- 审计
- Windows 兼容

因此 MVP 采用：

- `FilesystemBackend` 管文件
- 自定义 `run_command` 工具管命令

这是一个更适合产品化 Runtime 的安全收敛方案。

### 11.3 工具策略

MVP 工具分两类：

#### A. Deep Agents 内置文件工具

依赖 backend 提供：

- `ls`
- `read_file`
- `glob`
- `grep`
- `write_file`
- `edit_file`

#### B. Runtime 自定义工具

MVP 至少增加一个自定义工具：

- `run_command`

`run_command` 必须由 Runtime 包装，而不是直接裸暴露宿主 Shell。  
它必须负责：

- cwd 限制在工作区
- 命令 allow-list 或 policy 校验
- 超时控制
- stdout / stderr 采集
- UTF-8 解码
- 审计记录

如后续需要，可扩展：

- `read_runtime_config`
- `write_audit_note`
- `emit_runtime_event`

但不属于 MVP 必需项。

### 11.4 权限策略

官方文档说明，`FilesystemPermission` 仅对 built-in filesystem tools 生效，不覆盖 custom tools 和 shell execution。  
因此 MVP 权限策略必须分两层：

#### 文件层权限

通过 `permissions=` 配置：

- 允许访问工作区
- 拒绝访问工作区外路径
- 拒绝访问敏感文件，如 `.env`

#### 命令层权限

通过 Runtime 自己实现：

- allow-list
- deny-list
- 参数检查
- 人工审批
- 审计

这是一项产品级刚性要求。

### 11.5 Human-in-the-loop 策略

MVP 必须支持人工审批，至少覆盖：

- `write_file`
- `edit_file`
- `run_command`

建议策略：

- `read_file / grep / glob / ls`：默认无需审批
- `write_file / edit_file`：支持 `approve / reject`
- `run_command`：支持 `approve / reject`，必要时允许 `edit`

根据官方文档，HITL 需要 checkpointer，因此 MVP 必须配置可恢复的 checkpointer。  
从产品要求出发，不建议只用纯内存 checkpointer，因为这不满足跨进程恢复目标。

### 11.6 Memory 策略

MVP 对 memory 的策略是“读规则，不放开长期自写”。

#### MVP 必须有

- 项目级 `AGENTS.md`
- Runtime 级 `AGENTS.md` 或等价规则文件

通过 `memory=[...]` 提供给 Agent，用来承载：

- UTF-8 规范
- 中文内容处理规范
- 工作方式
- 修改原则
- 审计要求
- 项目结构说明

#### MVP 暂不做

- 可写的跨线程长期 memory
- 自动记忆沉淀
- 技能自动学习

如果后续要做长期记忆，官方推荐路线是：

- `CompositeBackend`
- `/memories/` 路由到 `StoreBackend`

但这不属于第一阶段 MVP。

### 11.7 Skills 策略

MVP 不把 skills 作为必选能力。  
产品先依赖：

- Deep Agents 的 built-in prompt
- 项目 `AGENTS.md`
- Runtime 自定义 `system_prompt`

只有当流程开始重复、且需要按需注入时，再引入 skills。  
这符合官方“progressive disclosure”的思路，也能控制早期复杂度。

### 11.8 Subagents 策略

MVP 不定义任何自定义 subagents。  
如果实现上需要进一步收敛复杂度，可在 harness profile 中禁用默认 `general-purpose` subagent，使主流程完全单代理化。

产品原因：

- 当前任务范围是单仓库、单工作区、最小闭环
- 不需要 context quarantine 作为第一阶段核心能力
- 过早引入 delegation 会提高调试复杂度

### 11.9 会话与状态策略

MVP 需要两层状态：

#### Agent 执行状态

由 Deep Agents / LangGraph 承担：

- 当前线程
- 当前调用链
- 中断恢复点

#### Runtime 产品状态

由 Runtime 侧承担：

- 会话 ID
- 任务摘要
- 最近审计索引
- 本地恢复信息
- 桥接输出摘要

### 11.10 审计策略

审计不应依赖 Agent 自己“顺便写一份说明”，而必须由 Runtime 主动记录。

MVP 审计至少包括：

- 用户任务输入
- Agent 最终输出
- 工具调用轨迹
- 文件修改摘要
- 命令执行摘要
- 审批决策
- 失败原因

### 11.11 平台策略

虽然官方的 `Deep Agents Code` 对 Windows 不提供正式支持，但本项目第一阶段产品必须 **Windows 优先**。  
因此：

- 实现上使用 Python SDK 自建 Runtime
- 不依赖 `dcode` 的交互模型
- 所有路径、编码、命令执行都按 Windows 现实条件处理

## 12. 功能需求

### 12.1 启动

系统必须支持：

- 从命令行启动
- 指定工作区
- 指定配置文件
- 指定模型
- 指定状态目录与审计目录

### 12.2 任务执行

系统必须支持：

- 接收自然语言任务
- 分析任务并形成最小计划
- 读取相关文件
- 生成修改
- 执行验证命令
- 产出总结

### 12.3 文件操作

系统必须支持：

- 搜索文件
- 读取文件
- 编辑文件
- 写入文件

并必须保证：

- 工作区边界受控
- `UTF-8` 一致
- 中文内容不乱码

### 12.4 命令执行

系统必须支持：

- 在工作区内执行受控命令
- 设置超时
- 采集输出
- 形成审计记录

### 12.5 审批与恢复

系统必须支持：

- 写文件审批
- 命令执行审批
- 中断后恢复

### 12.6 审计与状态

系统必须支持：

- 审计落盘
- 会话状态落盘
- 最近任务恢复

### 12.7 未来桥接准备

系统必须预留：

- `BridgeAdapter`
- `EventEmitter`
- `StateSink`
- `MemorySnapshotProvider`

## 13. 非功能需求

### 13.1 编码

- 所有文本读写统一 `UTF-8`
- 显式验证中文路径和中文文件场景

### 13.2 安全

- 工作区路径限制
- 敏感文件限制
- 命令策略限制
- 审批机制
- 审计留痕

### 13.3 稳定性

- 单次命令失败不丢失整体会话
- 审批中断可恢复
- 小任务闭环稳定

### 13.4 可移植性

- 优先支持 Windows
- 保持便携目录部署能力

## 14. 成功指标

MVP 完成时，至少满足以下结果：

1. 能在无 MCU 情况下独立启动 Runtime。
2. 能对指定工作区执行一个最小编码任务。
3. 能完成文件读取、修改和一次命令验证。
4. 能保存会话状态和审计。
5. 能在中文内容场景下保持 `UTF-8` 正常。
6. 主流程已经存在未来 MCU 接入的桥接抽象，但不依赖其存在。

## 15. 验收标准

满足以下条件即视为 MVP 可验收：

- CLI 可启动
- Agent 可运行
- 工作区文件工具可用
- `run_command` 工具可用
- `write_file` / `edit_file` / `run_command` 支持审批
- 审计可落盘
- 会话状态可恢复
- 中文文件修改不乱码
- Windows 下最小闭环通过

## 16. 后续路线

### 第二阶段

- Bridge 接口落地
- BLE 摘要事件上报
- USB 冷同步格式接入
- MCU 慢层状态容器接入

### 第三阶段

- 可写长期 memory
- 反思任务调度
- 失败模式总结
- workflow 摘要归档

## 17. 结论

`CardAgent` 第一阶段的正确产品切入点，不是直接构建“PC + MCU 联动成品”，而是先把 PC 端做成一个**可独立运行的 Portable Host Runtime**。

从 `deepagents` 官方文档出发，最适合本项目 MVP 的实现路径是：

- 使用 Deep Agents SDK，而不是直接依赖 Deep Agents Code CLI
- 用 `FilesystemBackend` 承载工作区文件能力
- 用 Runtime 自定义 `run_command` 工具承载受控命令执行
- 用 `AGENTS.md + system_prompt` 承载项目规则与 UTF-8 约束
- 用 `interrupt_on + checkpointer` 承载审批与恢复
- 用 Runtime 自己的状态与审计层承载产品级可观测性

这条路径既贴合官方能力边界，也更适合你当前“Windows 优先、便携运行、未来 MCU 接入”的真实目标。

## 18. 参考资料

以下为本 PRD 参考的官方文档：

- Deep Agents Overview  
  https://docs.langchain.com/oss/python/deepagents/overview
- Customize Deep Agents  
  https://docs.langchain.com/oss/python/deepagents/customization
- Backends  
  https://docs.langchain.com/oss/python/deepagents/backends
- Permissions  
  https://docs.langchain.com/oss/python/deepagents/permissions
- Human-in-the-loop  
  https://docs.langchain.com/oss/python/deepagents/human-in-the-loop
- Memory  
  https://docs.langchain.com/oss/python/deepagents/memory
- Subagents  
  https://docs.langchain.com/oss/python/deepagents/subagents
- Deep Agents Code Overview  
  https://docs.langchain.com/oss/python/deepagents/code/overview
