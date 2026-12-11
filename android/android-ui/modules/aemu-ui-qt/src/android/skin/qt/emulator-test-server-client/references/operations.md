# 状态与 UI 操作

以下示例省略必需的 `version` 和 `requestId`。Agent 使用可用的 TCP 能力按协议补齐并发送；`client.py` 仅是可选参考实现。

## 状态与能力

```json
{"op":"get_state"}
```

优先使用结构化字段：

| 响应位置 | 内容 |
| --- | --- |
| `data.uiControlEnabled` | UI 门禁是否启用 |
| `data.port` | 服务端配置端口 |
| `data.capabilities` | `schemaVersion` 和各 capability descriptor |
| `data.state.window.width/height` | Qt 视口 logical 尺寸 |
| `data.hmd`、`data.fov` | HMD 向量及视场角 |
| `data.interaction` | mode、trackingModeName、onlineHand、keyboardInputOpen、controllerKeyOpen 等 |
| `data.scene` | Host 最近请求的场景、场景面板状态和沉浸度 |
| `data.graphicsLevel` | 当前已应用图形等级的 level 和 levelIndex |
| `data.inputAction` | 最近或当前输入动作；尚未执行时为 `idle`、ID 0 |
| `data.handInput` | 合成手输入、活动轨迹和最近 hand action 状态 |
| `data.handModel` | 系统手模临时显示模式、有效许可及保存的手追配置 |
| `data.gazeInput` | 独立或序列 gaze 的目标、模式、租约和 Host 分发状态 |
| `data.language` | `locale` 与 `stableLabel` |

`data.window` 是兼容字符串 `"width,height"`，不是尺寸对象。旧 `camera` 内的向量和 FOV 也是字符串。不要混用旧字段与结构化字段。

每个能力 descriptor 包含 `supported`、`version`，不支持时通常有 `reason`。当前源码声明：

| 能力 | 支持情况与含义 |
| --- | --- |
| `scene_control_v1` | 支持直接请求切换场景并记录 Host 状态 |
| `advanced_settings_control_v1` | 支持设置高级图形等级并按需重启模拟器 |
| `interaction_mode_control_v1` | 支持 Host 模式切换 |
| `hmd_pose_control_v1` | 完整 HMD 位姿读取、绝对设置、相对运动及动作查询/停止 |
| `hand_model_visibility_control_v1` | 动态；独立的系统手模显示许可，不启动摄像头追踪 |
| `guest_pointer_tap_v1` | 支持 Host 点击输入 |
| `guest_pointer_drag_v1` | 支持 Host 连续拖动输入 |
| `audio_output_metrics_v1` | 支持 Host PCM 输出统计 |
| `guest_audio_config_ack_v1` | 支持 Guest 音频配置 ACK 探针 |
| `spatial_hand_input_v1` | 构建支持 Hand Tracking 时可用，支持持续手势、原始关键帧及常用几何预设生成完整 26 关节帧 |
| `hand_joint_keyframes_v1` | 构建支持 Hand Tracking 时可用，允许关键帧提供完整26关节位置和旋转，需额外检查此能力 |
| `hand_root_transform_v1` | 定姿、序列和时间线的整体平移、旋转和参考关节 |
| `hand_playback_rate_v1` | 序列和时间线的 `playbackRate` 倍率控制 |
| `hand_pose_reference_v1` | `poseId` 命名姿态及引用 |
| `hand_pose_preview_v1` | 时间线取样、批量投影、额外局部点和可复用坐标上下文 |
| `hand_bimanual_pose_v1` | 双手一次校验、共用租约和 actionId |
| `hand_skeleton_constraint_v1` | 显式引用同手别参考姿态，固定声明骨长 |
| `hand_plan_checks_v1` | 时间线 dry-run、采样质量检查和显式拒绝策略 |
| `hand_send_diagnostics_v1` | 单调时钟发送统计与可选有界明细 |
| `hand_action_stop_v1` | 按 actionId 停止合成手动作，不抢占其他动作 |
| `gaze_input_v1` | 构建支持 Hand Tracking 时可用，支持独立注视点及眼手同步关键帧，需额外检查此能力 |
| `language_state_v1` | 动态；当前 locale 可用时支持 |
| `recording_info_v1`、`immersive_test_mode_v1`、`input_result_v1` | 不支持 |
| `camera_frame_marker_v1`、`camera_record_marker_v1` | 不支持 |
| `safe_process_identity_v1`、`frame_health_probe_v1` | 不支持 |
| `vst_control_v1` | 不支持 |

运行时能力表优先于此快照。`spatial_audio_state_v1` 不在能力表中；不要生成该探针请求。

## 完整操作表

`get_state`、`get_widget`、`get_graphics_level`、`get_scene`、`get_hmd_pose`、`get_hmd_action`、`get_hand_model_visibility`、`get_hand_catalog`、`project_hand_pose`、`hand_timeline/commit(dryRun=true)` 及录屏状态查询 `invoke_cmd/TOOL_GET_RECORDING_STATE` 可在只读门禁下使用，其余规范操作要求 `uiControlEnabled=true`。新增手部能力依赖支持 Hand Tracking 的构建，HMD 位姿控制不受此编译开关限制。

| op | 主要参数 | 成功 `data` |
| --- | --- | --- |
| `get_state` | 无 | 完整状态 |
| `get_widget` | target，可选 scopeObjectName/className | 对象描述 |
| `get_graphics_level` | 无 | level：low/medium/high/custom、levelIndex：0..3 |
| `get_scene` | 无 | currentScene、currentName、guestAcknowledged=false |
| `get_hmd_pose` | 无 | positionMeters、rotation、方向向量、眼位、FOV、poseVersion |
| `get_hand_model_visibility` | 无 | requestedMode、effectiveVisible、配置开关、guestAcknowledged=false |
| `set_hand_model_visibility` | mode：auto/show/hide | 同查询；具体语义见 [系统手模显示](hand-model-visibility.md) |
| `set_hmd_pose` | positionMeters[3]、rotation[4] | 立即设置后的 actionId、stage 和位姿 |
| `move_hmd` | translationMeters[3] 或 rotationDegrees[3]；可选 space、durationMs、easing | accepted、actionId、stage、起点和终点 |
| `get_hmd_action` | 可选 actionId | 当前或保留历史中的 HMD 动作 |
| `stop_hmd_action` | actionId | stopped 或已有终态，不影响其他动作 |
| `get_hand_catalog` | 无 | catalogVersion、运行时 hand/gaze capability、全部 raw/semantic 手部 op、动作目录、profile 和时序限制 |
| `open_pane` | pane | accepted、pane |
| `close_pane` | pane，仅 camera | accepted、pane |
| `click` | 对象定位字段 | accepted、widget |
| `set_checked` | 对象定位字段、checked 布尔值 | accepted、widget |
| `set_slider` | 对象定位字段、value 整数 | accepted、widget |
| `set_combo` | 对象定位字段、index 或 text 二选一 | accepted、widget |
| `invoke_cmd` | cmd、按命令要求填写 extra | accepted、cmd；截图和录屏额外返回文件结果，见对应章节 |
| `set_scene` | scene；自定义场景额外传 imagePath | 预制场景返回 accepted、scene、sceneIndex、guestAcknowledged=false；自定义场景额外返回 imagePath、pending=true |
| `set_graphics_level` | level：low/medium/high | accepted、level、levelIndex、restartRequired |
| `set_gaze` | x、y，可选 depthMeters/leaseMs | gaze 当前状态、accepted、guestAcknowledged=false |
| `release_gaze` | 无；活动手结束后调用 | gaze inactive、accepted、guestAcknowledged=false |
| `set_hand_gesture` | hand、gesture，可选位置/深度/租约 | 合成手当前状态 |
| `set_synthetic_hand_frame` | 单手 hand＋joints/poseId，或互斥的 hands=[left,right]；可选 rootTransform、leaseMs | 单手保持旧租约状态；双手返回 actionId |
| `project_hand_pose` | joints/poseId、poses 批量，或 timelineId＋sampleTimesMs；可选 context、extraPoints | 只读姿态、有效投影、画面内外状态、坐标上下文 |
| `hand_pose/put` | joints，可选 poseId、hand | 姿态 ID、内容版本、缓存计数 |
| `hand_pose/get` | poseId | 26关节与版本、缓存使用信息 |
| `hand_pose/list` | 无 | 缓存姿态元数据 |
| `hand_pose/delete` | poseId | deleted；已解析计划保留不可变姿态 |
| `hand_timeline/create` | 可选 playbackRate | timelineId、缓存及单计划限额 |
| `hand_timeline/append` | timelineId、tracks；每轨每次1..64帧 | 全量成功后原子追加；planId、各手及总帧数 |
| `hand_timeline/commit` | timelineId；可选 dryRun、checks、context、playbackRate、recordDiagnostics | dry-run 返回计划与检查且不消耗缓存；执行返回 actionId、plan |
| `hand_timeline/discard` | timelineId | discarded |
| `inject_hand_sequence` | 1..2 条 hand/keyframes track；每帧可提供 joints；可选顶层 gaze.keyframes，或单手 `gazeFollow=index_tip` | accepted、actionId、state、时长、trackCount、customJoints、gaze、gazeFollow |
| `inject_hand_trajectory` | trajectory；支持 line/circle/spiral/push_pull/two_hand_scale；可选顶层 gaze.keyframes，或单手预设 `gazeFollow=index_tip` | accepted、actionId、trajectory、generatedKeyframes、gaze、gazeFollow |
| `get_hand_action` | 可选 actionId、diagnostics、maxDetails | 动作状态、结束原因、清理错误及所请求的发送统计 |
| `stop_hand_action` | actionId | 指定动作的状态；终态重复停止不影响其他动作 |
| `run_hand_action` | action.type 和动作目标/profile/options；可选 `modePolicy=require_current|ensure_eye_hand` | accepted、整数 actionId、state、canonicalOp、compiledPlan，以及底层 hand action 状态 |
| `set_interaction_mode` | mode | accepted、mode、trackingModeName、onlineHand、guestAcknowledged=false |
| `inject_guest_tap` | source、hand、x、y，可选 holdMs | accepted 及动作状态 |
| `inject_guest_drag` | source、hand、path，可选前后 hold | accepted 及动作状态 |
| `get_input_action` | 可选 actionId | 当前或缓存的动作状态 |
| `run_probe` | capability、action、探针专用参数 | 各探针结果 |
| `close_emulator` | 无 | accepted、target=native_window_close |

输入与探针的完整参数分别见 Skill 入口链接的 pointer-actions、hand-tracking 和 audio-probes 参考。
HMD 坐标约定、限额及恢复示例见 [hmd-control.md](hmd-control.md)。

## 截图

```bash
python3 client.py screenshot
python3 client.py screenshot --file-path /absolute/path/screenshot.png
python3 client.py screenshot --force-16-by-9
python3 client.py screenshot --no-force-16-by-9
```

SDK：`client.capture_screenshot(file_path=None, force_16_by_9=None)`。

```json
{"op":"invoke_cmd","cmd":"TOOL_SCREENSHOT"}
{"op":"invoke_cmd","cmd":"TOOL_SCREENSHOT","extra":"/absolute/path/screenshot.png"}
{"op":"invoke_cmd","cmd":"TOOL_SCREENSHOT","extra":{"filePath":"/absolute/path/screenshot.png","force16By9":false}}
```

`extra` 可以是兼容的路径字符串，也可以是包含可选 `filePath` 和 `force16By9`
的对象。非空路径使用宿主机绝对路径，后缀为小写 `.png`，父目录须已存在且可写；
已有文件会被覆盖。无效路径返回错误，不创建目录或回退路径。

省略 `extra` 或传空字符串时，使用启动配置 `save_path` 或全局 `set/savePath`；目录不可写时回退 Qt Pictures。默认文件名为宿主机本地时间 `Screenshot_yyyyMMddHHmmss.png`，同秒请求可能覆盖。

成功 `data`：

```json
{"accepted":true,"cmd":"TOOL_SCREENSHOT","saved":true,"filePath":"/absolute/path/screenshot.png","format":"png"}
```

未传 `force16By9` 时使用共享 16:9 设置。显式值只影响本次截图，不修改共享设置。
开启时尝试居中裁剪并保存原图可容纳的最大 16:9 区域，不额外缩放；
后处理失败时保留原始 PNG。
`saved=true` 证明 Host 保存了文件，失败返回 `ok=false` 和字符串 `error`。
协议不传图片字节，读取图片需共享文件系统或文件传输。截图要求 UI 控制开启，
受活动合成输入互斥限制，超时后不自动重发。

## 录屏

```bash
python3 client.py recording start
python3 client.py recording start --file-path /absolute/path/video.mp4
python3 client.py recording start --force-16-by-9
python3 client.py recording start --no-force-16-by-9
python3 client.py recording start --capture-cursor
python3 client.py recording start --no-capture-cursor
python3 client.py recording stop
python3 client.py recording status
```

SDK：`client.start_recording(file_path=None, force_16_by_9=None, capture_cursor=None)`、
`client.stop_recording()`、`client.get_recording_state()`。

```json
{"op":"invoke_cmd","cmd":"TOOL_RECORD_SCREEN","extra":"/absolute/path/video.mp4"}
{"op":"invoke_cmd","cmd":"TOOL_RECORD_SCREEN","extra":{"filePath":"/absolute/path/video.mp4","force16By9":false,"captureCursor":true}}
{"op":"invoke_cmd","cmd":"TOOL_STOP_RECORD"}
{"op":"invoke_cmd","cmd":"TOOL_GET_RECORDING_STATE"}
```

开始时省略 `extra` 或传空字符串，使用 `<AVD目录>/tmp.mp4`，覆盖上次临时录屏，可在录屏页预览和导出，退出时清理。指定同一临时路径也遵循此规则。

指定其他路径时，使用宿主机绝对路径和小写 `.mp4` 后缀；父目录须已存在且可写，允许覆盖，不创建目录或修改保存设置。停止和状态查询忽略 `extra`。

未传 `force16By9` 时使用共享 16:9 设置。显式值在开始请求通过忙碌和路径检查后
更新共享设置，并用于本次录屏；后续未指定该参数的截图和录屏继续使用更新后的值。
开启时根据 framebuffer 尺寸计算最大 16:9；高度为奇数时减 1，以满足视频编码的偶数尺寸
要求。输出不固定为 1920×1080，稳定分辨率下不额外缩放。

`captureCursor` 使用同一规则：未传时使用共享光标设置，显式值在开始请求通过检查后
更新共享设置，并决定本次录屏是否包含宿主机鼠标光标。

开始/停止成功 `data`：

```json
{"accepted":true,"cmd":"TOOL_RECORD_SCREEN","recording":true,"filePath":"/absolute/path/video.mp4","format":"mp4"}
{"accepted":true,"cmd":"TOOL_STOP_RECORD","recording":false,"filePath":"/absolute/path/video.mp4","format":"mp4"}
```

开始/停止响应只表示请求已受理，不等待真正开始或文件收尾，也不返回 `saved=true`。这里的 `recording` 表示请求方向，实际状态使用 `recording status` 查询，不用受理响应判断文件已保存。

查询成功 `data`：

```json
{"accepted":true,"cmd":"TOOL_GET_RECORDING_STATE","state":"Recording","recording":true,"filePath":"/absolute/path/video.mp4","source":"Ui","format":"mp4"}
{"accepted":true,"cmd":"TOOL_GET_RECORDING_STATE","state":"Idle","recording":false,"filePath":"","source":"","format":"mp4"}
```

| state | recording | filePath / source |
| --- | --- | --- |
| `Starting`、`Recording`、`Stopping` | true | 当前目标路径；发起方为 `Ui` 或 `Command` |
| `Idle` | false | 最近一次成功且仍存在的非空录屏文件，否则为空；source 为空 |

新录屏覆盖上次文件后若失败，查询不会将残留文件当作上次成功结果。状态查询只读，无需 UI 控制权限，也不受手部或 HMD 输入互斥限制。

| 操作时机 | 行为 |
| --- | --- |
| 已有录屏、正在开始/停止、录屏页播放或导出时 start | 返回 `Recorder is busy` |
| `Starting` 或 `Recording` 时 stop | 停止当前会话，工具栏、页面和命令均可停止 |
| `Stopping` 时再次 stop | 返回正在停止错误 |
| `Idle` 时 stop，已有命令录屏缓存 | 返回上次命令会话的成功或失败结果，不再次停止 |
| `Idle` 时 stop，没有命令录屏缓存 | 返回 `No command recording session`，`accepted=false`、`filePath=""` |

空闲时 stop 的缓存只记录命令发起的录屏；仅有 UI 录屏记录不构成命令缓存。缓存成功时返回 `accepted=true` 和上次路径，失败时返回上次路径及错误。查询状态的最近成功路径与 stop 的命令缓存分别使用，不应相互替代。

失败 envelope 的 `data/result` 保留 `accepted=false` 和相关路径：开始为请求或默认路径，停止为当前或缓存路径，无会话时为空。SDK 的原始失败响应保存在 `ClientError.details["response"]`。

录屏来源始终记录发起方。UI 发起的录屏成功结束后打开录屏页，命令发起的录屏不自动打开；默认临时路径可更新页面预览。开始/停止要求 UI 控制权限并受合成输入互斥限制。断连或超时不取消录屏，不自动重试。

## 场景切换

查询当前场景：

```json
{"op":"get_scene"}
```

预制场景返回 `currentName=bedroom_day` 等稳定名称和 `0..5` 场景码；
自定义场景返回 `currentName=custom` 和 `10000` 及以上场景码。该接口只读取
`SceneDataManager` 状态，不依赖场景面板是否创建。

```json
{"op":"set_scene","scene":"livingroom_day"}
```

预制场景的 `scene` 必须是下列稳定名称之一：

| scene | 内部索引 |
| --- | --- |
| `bedroom_day` | 0 |
| `bedroom_night` | 1 |
| `livingroom_day` | 2 |
| `livingroom_night` | 3 |
| `museum_day` | 4 |
| `museum_night` | 5 |

自定义场景传入 Test Server 所在主机可访问的图片路径：

```json
{
  "op": "set_scene",
  "scene": "custom",
  "imagePath": "/absolute/path/to/skybox.png"
}
```

支持 PNG、JPG、JPEG、HDR 和 EXR。服务端同步校验并转换图片，成功后返回
`accepted=true`、`pending=true`，随后异步 ADB push；推送成功后才切换 Guest
场景并更新 `get_state.data.scene`。图片路径无效或同步准备失败时直接返回错误；
同一时间只接受一个来自 Test Server 的自定义场景请求。

预制场景通过 `PicoUiCommandHandle::switchEmulatorScene()` 调用统一的
`SceneDataManager`，不打开场景面板，也不模拟用户点击。切换时会重置 Camera Pose，
再由管理类向 Guest 发送 `SWITCH_MR_SCENE`。

自定义场景通过 `PicoUiCommandHandle::setCustomScene()` 依次调用
`SceneDataManager::prepareCustomScene()` 和 `startCustomScenePush()`，Test Server
不直接调用 UI 或管理类操作接口。

Test Server 查询时经 `PicoUiCommandHandle` 直接读取 `SceneDataManager` 当前状态。
`get_state.data.scene.currentScene` 返回场景码，预制场景为 `0..5`，自定义场景为
`10000` 及以上；`currentName` 对自定义场景返回 `custom`。

## 图形等级

查询当前已应用等级：

```json
{"op":"get_graphics_level"}
```

CLI 简写：

```bash
python3 "$CLIENT" graphics-level
```

查询结果中的 `level` 为 `low`、`medium`、`high` 或 `custom`。`custom`
仅作为查询结果，当前不返回其详细图形参数，也不能传给设置接口。
`get_state.data.graphicsLevel` 返回相同状态。

设置等级：

```json
{"op":"set_graphics_level","level":"high"}
```

CLI 简写：

```bash
python3 "$CLIENT" set-graphics-level high
```

`level` 支持 `low`、`medium`、`high`，分别复用高级设置中的低、中、高
枚举映射。接口不依赖高级设置页面。实际图形参数变化时，服务端先返回成功
响应，随后清理快照并退出模拟器；调用方需要重新启动模拟器。

`accepted=true` 和状态记录仅证明 Host 已处理并发送命令；当前没有 Guest ACK，因此 `guestAcknowledged=false`。场景面板的 `created/visible` 只描述 Qt 面板生命周期，不影响直接切换，也不作为当前场景的真值。直接调用不会强制打开面板或刷新已打开面板中的选中样式。

场景切换会重置相机，因此活动点击或拖动期间会被拒绝。连接中断后不得盲目重发；先读取 Host 记录并结合 Guest 侧证据判断。

## 面板与控件

```json
{"op":"open_pane","pane":"debugging"}
```

可打开 `scene`、`advanced`、`debugging`（别名 `debug`）、`experimental`、`battery`、`record`（别名 `recording`）、`bugreport`、`camera`。服务端会去除 pane 两端空白并转小写，但规范客户端要求表中的精确拼写。`close_pane` 当前只接受 `camera`；不要假设所有可打开面板均可关闭。

先打开对应面板，再定位懒创建的对象。使用服务端已知对象名或实际 UI 源码确定的对象名，不根据控件显示文本猜 objectName。

```json
{"op":"get_widget","target":"audioCheckBox","scopeObjectName":"pageDebugging"}
```

`target` 匹配 Qt objectName。`scopeObjectName` 限定对象本身或其祖先范围，`className` 按 Qt `inherits()` 过滤。无匹配返回 `widget not found`；多匹配返回歧义错误，必须增加 scope/class，不能选第一个。

控件描述随类型提供 objectName、className、可见/启用状态、checked、value、当前索引或文本等信息。调用方应检查实际返回字段；接口不提供任意对象树枚举或按桌面坐标搜索控件。

服务端提供的别名包括：

| 别名 | 目标 |
| --- | --- |
| `ScreenShotWindow` | 截图窗口 |
| `controllerModeLeftAction` | 左手柄模式 QAction |
| `controllerModeRightAction` | 右手柄模式 QAction |
| `controllerModeEyeAction` | 眼手模式 QAction |

切换模式优先使用 `set_interaction_mode`，以获得专门的互斥和状态核对。

```json
{"op":"set_checked","target":"audioCheckBox","scopeObjectName":"pageDebugging","checked":true}
```

`checked` 必须是 JSON 布尔值，目标必须可勾选。写操作要求 widget/action 可见且启用。`click` 对 QAction 执行 trigger，对按钮执行 click，对其他 QWidget 向控件中心发送点击；它操作的是 Host Qt 对象，Guest 视口点击应使用 `inject_guest_tap`。

`set_slider.value` 必须在客户端支持的 signed 32-bit 整数范围内；具体控件仍可能钳制到自身范围，调用后检查返回值。`set_combo` 的 index 从 0 开始，或使用精确 text。查询只返回 currentIndex、currentText 和 count，不列出全部选项；目标选项需要从实际 UI 或源码确定。文本会随 locale 变化。

## UI 命令

仅以下命令受支持：

| cmd | extra |
| --- | --- |
| `TOOL_SCREENSHOT` | 可选路径字符串或 `{filePath, force16By9}`；16:9 值只对本次截图生效 |
| `TOOL_RECORD_SCREEN` | 可选路径字符串或 `{filePath, force16By9, captureCursor}`；显式设置更新共享值 |
| `TOOL_STOP_RECORD` | 忽略，停止当前会话或返回上次命令会话结果 |
| `TOOL_GET_RECORDING_STATE` | 忽略，只读状态查询 |
| `TOOL_HOME` | 字符串 `On` 或 `Off` |
| `TOOL_CONTROLLER` | 字符串 `On` 或 `Off` |
| `TOOL_KEYBOARD` | 字符串 `On` 或 `Off` |

文件参数和完成结果见[截图](#截图)及[录屏](#录屏)。
其他命令的 `accepted` 表示命令已分发到 Host handler，不保证 Guest 已收到按键或业务页面已经切换。使用 HOME 按下/释放时，上层应编排 On/Off 两个请求，尤其不能在丢失响应时盲目重复按下。CONTROLLER/KEYBOARD 的 On/Off 用于相应输入开关，不应当作 Guest 点击手势。

## 退出模拟器

```json
{"op":"close_emulator"}
```

仅在任务要求关闭当前模拟器时发送。服务端接受请求后，尽量先 flush 响应，再调用原生窗口关闭处理；断开或约 1 秒 flush 期限也可能触发关闭。客户端不会把超时自动重试为第二次退出。

成功响应不证明进程已退出或数据已保存。需要进程级验证时由启动器或独立进程管理机制提供依据；能力表不提供安全 PID 身份。不要用该操作模拟输入取消。
