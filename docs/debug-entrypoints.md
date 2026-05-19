# CardAgent Debug Entrypoints

本文档汇总当前 `CardAgent` 项目可用于调试的命令入口、参数入口以及常用启动方式。

所有文本文件示例均按 `UTF-8` 处理。

## 1. 安装后统一入口

安装项目后：

```bash
python -m pip install -e .
```

可直接使用统一命令：

```bash
cardagent-debug
```

它的实现入口是：

- `runtime.host.bridge.debug_cli:main`

## 2. `cardagent-debug` 总入口参数

基础形式：

```bash
cardagent-debug --service <service-name> [options]
```

通用参数：

- `--workspace <path>`：工作区根目录，默认当前目录
- `--service <name>`：要启动的服务
- `--model <name>`：覆盖 ASR / TTS / BLE-ASR 使用的模型
- `--device-name <name>`：BLE 设备名提示，默认 `CardAgent`
- `--device-address <addr>`：显式指定 BLE 地址
- `--scan-timeout <seconds>`：BLE 扫描超时，默认 `8`
- `--runtime-seconds <seconds>`：BLE 服务自动停止时间，默认 `0`，表示持续运行

## 3. `cardagent-debug --service` 列表

### 3.1 `runtime`

启动本地 agent runtime。

额外参数：

- `--interactive`
- `--prompt <text>`
- `--mode auto|plan-execute|react`
- `--output-format terminal|markdown|plain`
- `--prompt-rewrite auto|on|off`

示例：

```bash
cardagent-debug --service runtime --interactive
cardagent-debug --service runtime --prompt "检查当前工作区"
cardagent-debug --service runtime --mode react --prompt "读取 docs 并总结"
```

### 3.2 `tts`

调用 Groq TTS 生成音频文件。

额外参数：

- `--text <text>`：要合成的文本
- `--output-path <path>`：输出音频文件路径
- `--voice <voice>`：覆盖默认 voice
- `--model <model>`：覆盖默认 TTS 模型

示例：

```bash
cardagent-debug --service tts
cardagent-debug --service tts --text "Hello from CardAgent"
cardagent-debug --service tts --output-path runtime/data/cache/demo.wav
```

### 3.3 `asr`

调用 Groq ASR 转写本地音频。

额外参数：

- `--audio-path <path>`：必填，本地音频文件
- `--language <code>`：可选，如 `zh`、`en`
- `--model <model>`：覆盖默认 ASR 模型

示例：

```bash
cardagent-debug --service asr --audio-path demo.wav
cardagent-debug --service asr --audio-path demo.wav --language zh
```

### 3.4 `ble-handshake-test`

最小 BLE 自动配对与握手验证入口。

用途：

- 自动扫描 `CardAgent`
- 自动连接
- 尝试配对
- 建立应用层握手
- 发送一条最小文本探针

额外参数：

- `--device-name <name>`
- `--device-address <addr>`
- `--scan-timeout <seconds>`
- `--prompt <text>`：作为握手后发送的探针文本
- `--list-devices`：只列出当前扫描到的 BLE 设备，不发起连接

示例：

```bash
cardagent-debug --service ble-handshake-test
cardagent-debug --service ble-handshake-test --prompt "hello-card"
cardagent-debug --service ble-handshake-test --list-devices
```

### 3.5 `ble-echo`

最小 BLE 文本回环测试。

额外参数：

- `--device-name <name>`
- `--device-address <addr>`
- `--scan-timeout <seconds>`
- `--runtime-seconds <seconds>`

示例：

```bash
cardagent-debug --service ble-echo
```

### 3.6 `ble-voice-bridge`

真实 BLE 双向语音桥。

用途：

- 接收 Card 端 PTT 语音
- 自动保存为本地 WAV
- 可选自动在 PC 端播放
- 可选调用 Groq ASR 将 Card 语音转成文本
- 可选把 ASR 文本结果通过 BLE 文本消息回发给 Card
- 可选把本地 `wav` / `pcm` / `ulaw` 语音文件发回 Card 自动播放
- 可选调用 Groq TTS 把文本合成为语音并下发给 Card 播放

额外参数：

- `--device-name <name>`
- `--device-address <addr>`
- `--scan-timeout <seconds>`
- `--runtime-seconds <seconds>`
- `--audio-path <path>`：连接后自动发给 Card 的本地音频文件
- `--tts-text <text>`：连接后调用 TTS 并发给 Card
- `--language <code>`：ASR 语言提示
- `--prompt <text>`：ASR 提示词

示例：

```bash
cardagent-debug --service ble-voice-bridge
cardagent-debug --service ble-voice-bridge --audio-path runtime/data/cache/demo.wav
cardagent-debug --service ble-voice-bridge --tts-text "你好，这里是 CardAgent。"
```

说明：

- 默认使用较轻量的 `G.711 μ-law, 8kHz, mono` 作为 BLE 语音负载
- 接收到的语音会保存到 `runtime/data/cache/ble_voice`
- 默认会对 Card 上行语音调用 Groq ASR，并把结果文本回发到 Card

### 3.7 `ble-asr-sim`

本地模拟“语音帧经 BLE 协议发送并触发 ASR”的过程，不要求真实 BLE 设备。

额外参数：

- `--audio-path <path>`：必填
- `--language <code>`
- `--model <model>`

示例：

```bash
cardagent-debug --service ble-asr-sim --audio-path demo.wav
```

### 3.8 `ble-asr-bridge`

真实 BLE ASR bridge，接收 BLE 音频帧，调用 Groq ASR，再把文本通过 BLE 回发。

额外参数：

- `--device-name <name>`
- `--device-address <addr>`
- `--scan-timeout <seconds>`
- `--runtime-seconds <seconds>`
- `--model <model>`

示例：

```bash
cardagent-debug --service ble-asr-bridge
```

## 4. 独立命令入口

除统一入口外，项目还暴露了以下独立 console scripts：

- `cardagent`
- `cardagent-runtime`
- `cardagent-debug`
- `cardagent-ble-handshake-test`
- `cardagent-ble-echo`
- `cardagent-ble-voice-bridge`
- `cardagent-groq-asr-test`
- `cardagent-groq-tts-test`
- `cardagent-ble-asr-sim`
- `cardagent-ble-asr-bridge`

## 5. 独立命令示例

### 5.1 Runtime

```bash
cardagent-runtime --workspace e:\Projects\CardAgent --interactive
cardagent --workspace e:\Projects\CardAgent --prompt "检查目录"
```

### 5.2 TTS

```bash
cardagent-groq-tts-test --text "Hello from CardAgent" --output runtime/data/cache/tts.wav
```

### 5.3 ASR

```bash
cardagent-groq-asr-test demo.wav
cardagent-groq-asr-test demo.wav --language zh
```

### 5.4 BLE 握手验证

```bash
cardagent-ble-handshake-test
cardagent-ble-handshake-test --name CardAgent
cardagent-ble-handshake-test --list-devices
```

## 6. BLE 调试注意事项

- 当前 Windows 侧 BLE 发现逻辑依赖设备名或广播中的 `service_uuids`
- 若设备已刷入新固件但无法被发现，可先确认设备正在广播
- 若配对流程异常，可先在系统蓝牙设置里删除旧配对记录后重试
- 若终端提示找不到命令，请确认安装后的 `Scripts` 目录已加入 `PATH`

## 7. 环境变量

常用环境变量：

- `OPENAI_API_KEY`
- `CARDAGENT_MODEL`
- `CARDAGENT_MODEL_PROVIDER`
- `CARDAGENT_MODEL_BASE_URL`
- `GROQ_API_KEY`
- `CARDAGENT_GROQ_ASR_MODEL`
- `CARDAGENT_GROQ_TTS_MODEL`
- `CARDAGENT_GROQ_TTS_VOICE`

建议把这些变量写入工作区根目录 `.env`。
