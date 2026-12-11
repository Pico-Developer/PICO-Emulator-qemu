---
name: emulator-test-server-client
description: 通过 AEMU Test Server TCP 协议查询状态、调整 HMD 位姿、控制 Qt UI、截图录屏、切换场景和图形等级、注入指针、gaze、合成手势、26关节位置旋转及眼手同步轨迹并采集探针。当用户要求模拟器自动化、Test Server 接入、手部数据注入与任务澄清、自定义关节姿态、手部轨迹编排、双手协同、手势 JSON 回放、视角调整、截图录屏、图形质量设置或输入验证时使用。不用于编译启动模拟器或通用桌面控制。
---

# AEMU Test Server TCP Integration

通过 TCP 协议访问已运行的模拟器。调用方可使用任意语言、Agent 工具、CLI、测试框架或网络库实现协议；不要将接入方式绑定到 Python、特定客户端架构、IDE 或 MCP。

## 发布与加载

将整个 `emulator-test-server-client/` 目录作为一个包分发，保留 `SKILL.md`、`client.py`、`protocol.schema.json`、`references/` 和 `scripts/` 的相对位置。此目录与服务端源码同级，是对外发布源。

支持 Agent Skills 的宿主可将整个目录安装到其技能目录；不支持自动发现的 Agent 应显式读取本文件。普通 CLI、程序和测试框架直接依据 TCP 分帧、JSON Schema 与语义文档实现调用。文件存在本身不代表所有 Agent 或 CLI 会自动发现它。

## 手部任务入口

接到手部任务后，先按 [hand-task-intake.md](references/hand-task-intake.md) 收集约束。接受开发者用自然语言描述效果，不要求其先提供关节坐标或完整协议参数。先从应用源码和当前状态获取事实，再对影响结果的缺项主动提问，每轮聚焦1～3个问题；已明确的信息不重复询问。目标、执行范围或关键验收条件未明确时，不提交实际输入。

需要帮助开发者写 Prompt 时，先给 [hand-prompts.md](references/hand-prompts.md) 中的最简模板或引导式模板。约束齐备后，简要说明任务理解，按已授权范围继续，不增加例行确认环节。优先通过源码、计算和不注入的预览补齐条件；实际校准遵守授权并单独记录，不承诺仅凭 Prompt 一次执行成功。

按 [hand-app-conditions.md](references/hand-app-conditions.md) 从输入路径、初态、触发、保持到释放提取条件，将每个关键效果对应到动作阶段和检查方法。应用实现与目标语义分别核对，不能只用生成动作的同一个公式证明效果正确。再读 [hand-workflow.md](references/hand-workflow.md)，确定控制点、坐标来源并选择接口：

| 要完成的动作 | 入口 |
| --- | --- |
| 点击、长按、拖动、指向、常规双手缩放加旋转 | `get_hand_catalog` → `run_hand_action` |
| 圆、螺旋、往返推拉、对称缩放 | `inject_hand_trajectory` |
| 自定义手型、关节位置和朝向、整体变换与骨长约束 | 完整26关节或 `poseId`，见 [hand-recipes.md](references/hand-recipes.md) |
| 较长动作、重复手型、完整关节超过单请求限额 | 姿态库＋`hand_timeline/*`；可选 [JSON 回放工具](references/hand-plan-replay.md) |
| 独立注视、注视轨迹、注视跟随食指 | 原始 sequence/trajectory 的 `gaze` 或 `gazeFollow`；时间线接口不接收 gaze |

按引导结果整理控制点、坐标来源、时序和验收条件；开发者未指定的技术参数由 Agent 查阅或校准。动作顺序、方向与旋转轴、手型、阈值、次数、节奏、视觉条件和录屏范围均由当前任务、应用实现及环境确定。示例数值只演示协议，不作为应用默认参数；接口自身的默认值和限额仍按契约执行，其业务适用性另行核对。按任务要求交付计划、执行记录及所需证据；Host 状态与应用证据分别记录。用户只要求设计时，完成离线产物，不实际注入。

执行前检查入场、插值过程、实际播放时序及已有失败反例；执行后同时核对应用结果和必要视觉条件。按 [hand-execution-record.md](references/hand-execution-record.md) 区分准备、探索性注入和完整尝试，保留首次结果；多次试跑后的通过不能改写为首次成功。这些应用条件由 Agent 分析核验，现有预览与回放工具不会自动完成应用验收。

## 执行顺序

1. 读取 [TCP 协议与机器契约](references/protocol.md)，确认端口、分帧、JSON envelope、超时和结果不确定性。默认地址为 `127.0.0.1:20178`；模拟器启动时可通过 `AEMU_TEST_SERVER_PORT` 指定端口。
2. 使用调用环境可用的 TCP 能力连接服务端。JSON 请求帧为大端 `uint32(command=2)`、大端 `uint32(payloadBytes)` 和 UTF-8 JSON；响应帧为大端 `uint32(payloadBytes)` 和 UTF-8 JSON，没有 command 字段。读取 header 和 payload 时必须循环直到读满或总期限结束。
3. 首先发送规范 `get_state` 请求。检查响应 `protocolVersion`、`data.uiControlEnabled` 及 `data.capabilities`。使用功能前检查对应 descriptor 的 `supported == true`、`version == 1`，不要仅根据本地 Schema 推断运行中的版本。
4. `get_state`、`get_widget`、`get_graphics_level`、`get_scene`、`get_hmd_pose`、`get_hmd_action`、`get_hand_model_visibility`、`get_hand_catalog`、`project_hand_pose`、`hand_timeline/commit(dryRun=true)` 及录屏状态查询 `invoke_cmd/TOOL_GET_RECORDING_STATE` 可在只读门禁下使用。其余请求要求 `uiControlEnabled=true`。调用方必须在写操作前预检，但不替用户启动或重启模拟器。
5. 按任务读取下表对应参考，并使用调用方自己的传输实现发送经 `protocol.schema.json` 校验的规范请求。使用规范 `op`，不要猜测接口、控件名或 capability。
6. 点击、拖动和合成手轨迹必须记录返回的 `actionId`，使用各自的 action 查询接口串行等待 `completed` 或 `failed`。持续合成手势必须遵守租约并显式发送 release。以服务端拒绝为准处理其他客户端的竞争。不要用多个 Agent 并发控制同一个模拟器。
7. 报告请求参数、`requestId`、必要时 `actionId`、Host 结果及独立的 Guest 证据。`accepted` 只表示接受；`completed` 只表示 Host 输入流程结束。没有 Guest 证据时明确标记 Guest 结果不可判定。

| 任务 | 先读取 |
| --- | --- |
| TCP 分帧、JSON envelope、Schema 和实现约束 | [protocol.md](references/protocol.md) |
| 状态、截图、录屏、面板、控件、场景、图形等级、UI 命令和退出 | [operations.md](references/operations.md) |
| HMD 保存/恢复、低头、局部或空间轴移动、动作查询和停止 | [hmd-control.md](references/hmd-control.md) |
| 独立显示系统手模、隐藏或恢复保存的设置，不开启摄像头追踪 | [hand-model-visibility.md](references/hand-model-visibility.md) |
| 手柄/眼手模式、点击、连续拖动 | [pointer-actions.md](references/pointer-actions.md) |
| 效果描述不完整、推荐 Prompt、逐步提问与执行前约束检查 | [hand-task-intake.md](references/hand-task-intake.md) |
| 从应用源码提取条件、检查生成动作、独立核对语义和结果 | [hand-app-conditions.md](references/hand-app-conditions.md) |
| 手部任务选型、坐标、预览与应用验收 | [hand-workflow.md](references/hand-workflow.md) |
| 手型、整体变换、控制点对齐、多轨道与最小协议示例 | [hand-recipes.md](references/hand-recipes.md) |
| 可复制任务 Prompt 和交付要求 | [hand-prompts.md](references/hand-prompts.md) |
| 自包含 plan 文件、离线校验、dry-run、回放及异常恢复 | [hand-plan-replay.md](references/hand-plan-replay.md) |
| 探索与完整尝试计数、首次结果、失败反例和交付检查 | [hand-execution-record.md](references/hand-execution-record.md) |
| Agent 语义手部动作、catalog、完整合成手、26关节位置/旋转、独立 gaze、眼手同步、几何预设 | [hand-tracking.md](references/hand-tracking.md) |
| 姿态库、分块时间线、整体位姿、预览、骨长约束、双手定姿、停止和发送诊断 | [hand-authoring.md](references/hand-authoring.md) |
| 音频输出指标、Guest 配置 ACK、语言 | [audio-probes.md](references/audio-probes.md) |
| 连接失败、超时、能力缺失、结果未知 | [troubleshooting.md](references/troubleshooting.md) |

## 协议入口

先发送状态请求：

```json
{"version":1,"requestId":"state-001","op":"get_state"}
```

成功响应是包含 `protocolVersion`、`requestId`、`ok=true`、`data` 和兼容镜像 `result` 的 JSON envelope。失败响应包含 `ok=false` 和字符串 `error`。必须核对 requestId 和协议版本，不要把 TCP 连接成功等同于请求成功。

按操作文档构造后续请求。执行点击和拖动前确认目标及视口坐标；眼手模式必须按实际 `onlineHand` 选择 hand，不默认右手。

## 必须保留的边界

- 视口锚点 x/y 是归一化 Qt logical coordinates，范围 `[0,1]`，不要额外乘 Retina/DPI 比例。自定义 joints.position 使用相对锚点的米制坐标，joints.rotation 使用 `[x,y,z,w]` 四元数。
- HMD 调整先检查 `hmd_pose_control_v1`，使用直接位姿接口。`move_hmd` 返回的 `actionId` 用 `get_hmd_action` 查询 `stage`，等待 `completed/stopped/failed`，需要提前停止时调用 `stop_hmd_action`。HMD 与手部、gaze、指针输入互斥；先完成视角调整，再重新预览并执行手部轨迹。低头 8° 使用 `rotationDegrees=[-8,0,0]`，不是鼠标拖拽。
- 连接中断不会取消已接受的输入。合成手序列、轨迹和双手定姿支持按 `actionId` 调用 `stop_hand_action`；点击、拖动仍没有取消接口。超时后不得重发结果不明的写请求。已知 `actionId` 时查询对应动作；未知时读取状态并保留结果不确定性。
- 持续合成手势由租约保护，但连接断开不会立即释放。任务结束时显式发送 `release`，并确认 `data.handInput.active == false` 后再发起新手势。所有合成手和 gaze 事务都会独占宿主输入，结束后才归还。
- 合成手和 gaze 只要求对应 capability、Guest 就绪及 `eye_hand` 模式，不依赖 Experimental 页面中的摄像头/MediaPipe Hand Tracking 开关。
- 不要在模拟器视口发生宿主鼠标点击或拖动后立即启动合成手或 gaze。Pico 对短按 release 可能保留 50 ms 延迟回调，Test Server 无法拦截接管前已排队的回调；若刚操作过视口，应先松开鼠标按键和修饰键，保持至少 100 ms 无输入，再通过 `get_state` 确认 `data.handInput.active == false`、`data.gazeInput.active == false` 后提交。合成事务期间不得操作模拟器视口。
- 原始 `inject_hand_sequence` 必须一次提交完整关键帧；时间线可分块上传缓存，再以一次 commit 启动。两者都由服务端定时采样，不能由调用方按显示帧率发送 TCP；每手最终关键帧必须显式为 `release`。
- 自定义关节先检查 `hand_joint_keyframes_v1`。每帧使用完整26关节或已注册的 `poseId`，两种来源可在同一轨道混用。默认位置线性插值、旋转SLERP；整体运动可用 `rootTransform`，固定骨长须显式开启约束并检查相应能力。按压语义由 gesture 指定，请求仍限64 KiB。
- 携带 `playbackRate` 须检查 `hand_playback_rate_v1`，携带 `poseId` 须检查 `hand_pose_reference_v1`；旧服务端可能忽略这些字段。无新字段的旧序列继续使用原能力要求。
- `project_hand_pose` 和时间线 dry-run 不注入输入、不续期缓存。先用同一 `context` 比较预览；执行仍使用当前 HMD，不锁定相机。检查和发送统计都不能证明 Android 已消费或显示。
- gaze 先检查 `gaze_input_v1`。`set_gaze` 保持独立目标；原始序列和预设可使用顶层 `gaze.keyframes` 表达注视轨迹，或在单手动作中使用 `gazeFollow=index_tip` 跟随服务端实际生成的 OpenXR 食指尖。两者互斥，`gazeFollow` 只支持单手动作，不得用 hand anchor 近似食指尖。单独 gaze 用 `release_gaze` 结束；与手组合时先释放手，gaze 随之结束。执行期间宿主输入会被拦截。
- 常用几何动作优先使用 `inject_hand_trajectory`，由服务端生成最终 release；只有预设无法表达时才提交原始 tracks。
- Agent 或工具框架可以先调用 `get_hand_catalog` 获取当前实例的完整 raw/semantic 接口清单；标准点击、长按、拖动、指向、双手缩放和双手缩放加旋转可使用 `run_hand_action`。该 facade 是可选增量层，不替代 `inject_hand_sequence`、`inject_hand_trajectory` 或 26 关节原始路径。
- `requestId` 只做响应关联，不提供去重或幂等。新连接和复用相同 ID 都不能防止重复输入。
- `capabilities` 描述接口支持，不保证视口可见、模式匹配、Guest 就绪或资源可用。
- 查询或设置图形等级前检查 `advanced_settings_control_v1`。`get_graphics_level` 返回 `low`、`medium`、`high` 或 `custom`；`set_graphics_level` 仍只接受 `low`、`medium`、`high`。实际参数发生变化时，服务端返回成功响应后会清理快照并退出模拟器。不得因连接断开或进程退出自动重发，重启模拟器由调用方单独处理。
- 自定义场景使用 `set_scene` 的 `scene=custom` 和 `imagePath`。成功响应只表示图片已准备并开始异步 ADB push，必须继续查询 `get_state.data.scene.currentName == custom` 确认 Host 已完成切换；连接中断或超时后不得自动重发。
- 查询场景优先使用只读 `get_scene`；`currentScene` 是场景码，`currentName` 是预制稳定名称或 `custom`。
- 截图使用 `invoke_cmd/TOOL_SCREENSHOT` 或 CLI `screenshot [--file-path PATH] [--force-16-by-9|--no-force-16-by-9]`。省略路径时使用默认目录；16:9 参数只覆盖本次截图；成功返回 `saved=true` 和 `filePath`。
- 录屏使用 `invoke_cmd` 的 `TOOL_RECORD_SCREEN`、`TOOL_STOP_RECORD`、`TOOL_GET_RECORDING_STATE`，对应 CLI `recording start [--file-path PATH] [--force-16-by-9|--no-force-16-by-9] [--capture-cursor|--no-capture-cursor]`、`recording stop`、`recording status`。录屏显式 16:9 或光标值会更新共享设置；开始/停止返回受理结果，实际状态用 status 查询；状态查询只读，无需 UI 控制权限。详细用法分别见[截图](references/operations.md#截图)和[录屏](references/operations.md#录屏)。
- `input_result_v1` 当前不支持。不得把 Host 状态、UI checkbox 或 PCM 指标当作 Guest 命中目标、空间化音频或渲染成功的证明。
- 只有任务明确需要退出时才调用 `close_emulator`。操作前读取其语义；响应成功不证明进程已经退出。

## 可选参考实现

`client.py` 是可选的 Python 参考实现和诊断工具，不属于线协议要求。接入方无需执行、导入或复用它，也不需要采用它的一请求一连接、锁、命令行结构或错误对象设计。

只有在执行环境具备 Python 3.9+ 且使用现成参考工具有助于任务时，才选择它。它仅依赖标准库，可用于协议试通、请求校验、本地自测和源码契约检查：

```text
python3 client.py self-test
python3 client.py check-contract
python3 client.py validate @request.json
```

在 Windows 可将 `python3` 替换为 `py -3`。不要因为参考实现存在，就假设 Agent 必须通过它调用 Test Server；调用方自己的实现只需遵循相同线协议和行为边界。

`self-test` 只使用本机临时 TCP 服务，不连接模拟器。`check-contract` 检查相邻服务端源码中的操作名、能力声明及关键常量；单独分发后可用 `--source-dir` 指定源码目录，没有源码时明确失败。此检查不是完整语义等价证明，也不证明运行中的二进制包含这些能力。

服务端接口变化时先更新 TCP 契约、Schema 和语义文档，再同步维护可选参考实现。参考实现的行为不能反向定义或限制协议。
