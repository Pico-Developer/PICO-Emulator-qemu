# 合成 Hand Tracking 与 Gaze

`set_hand_gesture`、`inject_hand_sequence` 和 `inject_hand_trajectory` 在 QEMU 内生成完整的 `HandFrameWire`，并通过 `handstrack` pipe 发送给 Guest。该路径不读取摄像头、不调用 MediaPipe，也不运行 HandDataProcessor。调用方只提交语义手势和空间参数，不传输平台相关的二进制结构。

姿态库、长时间线、`rootTransform`、只读预览、骨长约束、双手定姿、停止和诊断见 [手部动作编排与预览](hand-authoring.md)。未传新参数时保留原有插值和执行语义。

## Agent 接口分层

Test Server 保留上述全部原始 op，同时提供两个增量 op，方便 Agent 或工具框架选择更高层的抽象。原始关键帧、26 关节、gaze 和轨迹预设仍然是受支持的一级接口，不会被 semantic facade 替代。

| 接口 | 作用 |
| --- | --- |
| `get_hand_catalog` | 只读返回 catalog 版本、当前 hand/gaze capability、raw/semantic op 清单、支持的 action、profile 和时序限制。该 op 放在 UI 控制门禁之前，便于 Agent 先发现能力。 |
| `run_hand_action` | 提交一个版本化语义动作。Test Server 在进程内把它编译成现有 `inject_hand_sequence` 或 `inject_hand_trajectory` 请求，再复用原有校验、互斥、定时器、action 状态和 Release/no-hand 路径。 |

`run_hand_action` 请求的公共字段：

| 字段 | 约束 |
| --- | --- |
| `action.type` | 必填：`point`、`pinch_click`、`long_pinch`、`pinch_drag`、`two_hand_scale` 或 `two_hand_transform`。 |
| `action.hand` | 单手动作可选 `left`/`right`，缺省为 `right`；双手动作忽略该字段并生成 left/right 两条 track。 |
| `action.profile` | 可选版本化 profile 名；当前内置 `point-default`、`p0-default`、`system_long_press`、`linear_slow_drag` 和 `bimanual_smooth`。 |
| `modePolicy` | `require_current`（默认）要求已经是 `eye_hand`；`ensure_eye_hand` 允许 facade 在提交前复用 `set_interaction_mode` 路径切换模式。 |
| `action.options` | 单手语义动作的时序覆盖项，具体字段见下表；服务端继续执行范围校验。 |

当前编译器支持的动作：

| `action.type` | 目标字段 | 编译结果和关键参数 |
| --- | --- | --- |
| `point` | `target={x,y,depthMeters?}` | 生成 open 稳定帧和最终 release；`options.dwellMs` 控制保持时间，默认 200 ms。 |
| `pinch_click` | `target` | 生成 open、pinch、release 时间轴；默认按压保持 132 ms。可覆盖 `options.settleMs`、`pressHoldMs`、`releaseHoldMs`。 |
| `long_pinch` | `target` | 与 `pinch_click` 相同的字段；默认按压保持 594 ms。应用的长按阈值与所需采样余量须另行核对，按需覆盖时序；该默认值不保证所有应用都识别为长按。 |
| `pinch_drag` | `startTarget`、`endTarget` | 生成起点稳定、pinch down、按压稳定、直线移动和释放；可覆盖 `settleMs`、`pressSettleMs`、`durationMs`、`releaseHoldMs`。 |
| `two_hand_scale` | `center`、`startSpan`、`endSpan`，可选 `angleDegrees`、`startDepthMeters`、`endDepthMeters`、`durationMs` | 直接映射到现有 `inject_hand_trajectory` 的 `type=two_hand_scale`，继续使用已验证的双手对称轨迹生成器。 |
| `two_hand_transform` | `center`、`startSpan`、`endSpan`，可选起止角度、深度、入场、抓取保持、变换时长、释放保持、分段数和入场偏移 | 一次生成双手“入场 → 同步 pinch → 缩放加旋转 → 释放”的完整 sequence。默认 12 个变换分段；服务端校验所有生成点位于归一化视口和深度范围内。 |

提交成功后仍返回整数 `actionId`。使用原有 `get_hand_action` 轮询 `running`、`releasing`、`completed` 或 `failed`；facade 额外在提交响应的 `data` 中返回 `canonicalOp` 和 `compiledPlan`，用于确认实际复用的底层 op、关键帧数量和计划时长。

读取 catalog：

```bash
python3 client.py hand-catalog
```

提交并等待一个完整的双手缩放加旋转动作：

```bash
python3 client.py validate @references/agent-two-hand-transform.json
python3 client.py call @references/agent-two-hand-transform.json
python3 client.py hand-action --id <actionId> --wait --wait-timeout 30
```

也可以在 Python Agent 中直接使用参考 client：

```python
action = {
    "type": "pinch_click",
    "hand": "right",
    "target": {"x": 0.72, "y": 0.46, "depthMeters": 0.5},
}
submit = client.run_hand_action(action, mode_policy="ensure_eye_hand")
final = client.wait_hand_action(submit["data"]["actionId"], timeout=20.0)
```

facade 不改变开环边界：它只保证 Host 侧计划、派发和安全清理；目标按钮、表面位姿、业务命中和 Guest/Runtime 识别仍需调用方通过截图、UI 树、logcat 或 Guest Probe 验证。需要完整 26 关节、自定义手型、gaze 轨迹或更底层的时间轴时，继续直接使用下文的 `inject_hand_sequence` 和 `inject_hand_trajectory`。

## 前提

1. `data.capabilities.spatial_hand_input_v1.supported` 必须为 true。未启用 Hand Tracking 的构建会报告 false。
2. `data.uiControlEnabled` 必须为 true。
3. 交互模式必须先通过 `set_interaction_mode` 切换为 `eye_hand`。
4. Guest 必须启动完成。Experimental 页面中的 Hand Tracking 运行时开关只控制摄像头/MediaPipe，不是合成输入的前提。
5. 合成手与 `inject_guest_tap`、`inject_guest_drag` 互斥。活动输入结束前不能切换交互模式或场景。

## 独立注视点

使用 gaze 前额外检查 `capabilities.gaze_input_v1.supported=true`、`version=1`。此能力与合成手使用相同的构建、Guest 就绪和 eye_hand 模式前提，也不依赖 Experimental Hand Tracking 开关。

```json
{"op":"set_gaze","x":0.6,"y":0.35,"depthMeters":2.0,"leaseMs":2000}
```

`x/y` 必填，是 `[0,1]` 归一化 Qt 逻辑坐标；`coordinateSpace` 可选且只能为 `normalized`。`depthMeters` 范围 0.05..10 米，默认 2 米，独立于手的位置和深度。每次 `set_gaze` 的省略字段使用默认值。`leaseMs` 范围 100..10000 毫秒，默认 2000；成功更新会刷新租约。

QEMU 将目标投影为空间点，生成双眼与合成眼方向，通过 `emueyetrack` 发送，不改变手部骨架，也不自动产生 pinch。目标随当前 HMD/视口投影计算，并非固定世界坐标。

仅 gaze 活动时，可提前归还控制：

```json
{"op":"release_gaze"}
```

该请求不接受位置等附加参数；没有活动 gaze 时成功返回 inactive。gaze 可以与 `set_hand_gesture` 组合，此时两者共享输入所有权；手势正常 release、任一租约到期或运行时失败都会先释放手，再结束 gaze。有活动手时不允许单独 `release_gaze`，应先 release 手。序列中不允许 `set_gaze` 或 `release_gaze` 改写时间轴。

## 眼手同步

`inject_hand_sequence` 和 `inject_hand_trajectory` 均可在请求顶层提供 `gaze`，格式为 `{"keyframes":[...]}`。gaze 属于整个动作，左右手共用一条注视轨迹。每帧必须包含 `atMs/x/y/depthMeters`，不接受 hand 或关节字段。

- gaze 关键帧数量为 1..128；首点时间为 0，后续严格递增。
- 末点不得晚于最长手部 track；预设的时长取 `trajectory.durationMs`，默认 1000 毫秒。
- 单帧表示固定注视；多帧对 x/y/depthMeters 线性插值，末点之后保持目标，直到双手 release/no-hand 完成。
- gaze 与双手使用同一单调时钟和 Qt 定时器，每个采样周期先发 gaze 再发手部帧。两个 Guest pipe 不提供原子提交或消费顺序 ACK。
- 未提供 gaze 且当前无独立 gaze 时，沿用原有仅手输入行为，不推断或自动跟随手的位置。
- 若已有独立 gaze，手部序列会接管其固定目标直至序列结束；原租约被序列时长替代，结束后不恢复旧租约。显式 gaze 轨迹覆盖该固定目标。

单手动作还可使用顶层 `"gazeFollow":"index_tip"`，让 gaze 每帧跟随服务端实际生成的 OpenXR 食指尖：

- `gazeFollow` 与显式 `gaze` 互斥；
- 当前唯一允许值是 `index_tip`；
- 原始序列必须正好包含一条 hand track；
- `two_hand_scale` 会生成两条 hand track，因此不支持 gazeFollow；
- 服务端先插值并构造 hand frame，再读取
  `XR_HAND_JOINT_INDEX_TIP_EXT` 的空间位置，先发送对应 gaze frame，最后发送
  同一 hand frame；
- 模板骨架和自定义 26 关节都使用最终生成帧中的食指尖，不从 hand anchor
  近似推导。
- 若自定义食指尖与任一所需眼位重合或过近，动作失败并执行安全释放，不发送
  全零 gaze 方向。

动作状态返回 `gaze=true` 和 `gazeFollow=index_tip`。活动期间
`get_state.data.gazeInput.mode=follow`，并返回同一 `gazeFollow` 值。
完整请求见
[gaze-follow-hand-sequence.json](gaze-follow-hand-sequence.json)。

固定看向上方，同时右手从下方移动并捏合：

```json
{
  "op": "inject_hand_sequence",
  "gaze": {
    "keyframes": [
      {"atMs":0,"x":0.6,"y":0.25,"depthMeters":2.0}
    ]
  },
  "tracks": [
    {
      "hand":"right",
      "keyframes":[
        {"atMs":0,"x":0.3,"y":0.7,"depthMeters":0.5,"gesture":"open"},
        {"atMs":300,"x":0.4,"y":0.7,"depthMeters":0.5,"gesture":"pinch"},
        {"atMs":800,"x":0.7,"y":0.7,"depthMeters":0.4,"gesture":"release"}
      ]
    }
  ]
}
```

完整示例 [gaze-hand-sequence.json](gaze-hand-sequence.json) 包含移动注视点和独立的手部动作，可直接交给 `client.py validate/call`。顶层 gaze 同样可与26关节 joints 混用，请求仍受64 KiB上限约束。

任何合成手或 gaze 事务活动期间，Test Server 都会暂停摄像头/MediaPipe，并阻止该模拟器 Qt 应用中的鼠标、键盘按下、触摸、手势、数位板和滚轮输入，避免正常 UI 事件路径产生 `emuhandstate`、宿主 gaze 与 `handstrack` 交错。键盘抬起仍放行，以配对接管前的按下。接管前须松开宿主鼠标按键和修饰键；已有 HMD 键盘移动会停止。动作退出后移除输入拦截；若事务包含 gaze、仍为 eye_hand 且 Guest 可用，则恢复由最近宿主鼠标位置计算的 gaze，再恢复 runtime hand tracking。协议没有 gaze-invalid 帧，不发送全零方向来模拟失效。租约和恢复均不依赖 TCP 连接存活。

`get_state.data.gazeInput` 返回 supported、active、mode（idle/fixed/sequence/follow）、x/y、depthMeters、leaseRemainingMs、guestPipe 和可能的 error。序列的 `get_hand_action` 与历史结果额外返回 `gaze` 布尔值。这里记录的是 Host 目标和分发状态，不证明 Guest 命中或识别。

## 持续手势

显示一只张开的右手：

```json
{
  "op": "set_hand_gesture",
  "hand": "right",
  "gesture": "open",
  "coordinateSpace": "normalized",
  "x": 0.5,
  "y": 0.5,
  "depthMeters": 0.5,
  "leaseMs": 2000
}
```

将同一只手切换为捏合：

```json
{
  "op": "set_hand_gesture",
  "hand": "right",
  "gesture": "pinch",
  "x": 0.5,
  "y": 0.5,
  "depthMeters": 0.5,
  "leaseMs": 2000
}
```

释放并结束合成输入：

```json
{"op":"set_hand_gesture","hand":"right","gesture":"release"}
```

| 字段 | 约束 |
| --- | --- |
| hand | 必填，`left` 或 `right` |
| gesture | 必填，`open`、`pinch` 或 `release` |
| coordinateSpace | open/pinch 可选，唯一支持 `normalized` |
| x、y | open/pinch 可选，范围 0..1；新事务默认 0.5，活动事务省略时沿用上次值 |
| depthMeters | open/pinch 可选，0.05..2.0；新事务默认 0.5，活动事务省略时沿用上次值 |
| leaseMs | open/pinch 可选，100..10000 ms，默认 2000 |

`release` 只接受 hand 和 gesture，并要求相同手的持续手势处于活动状态。服务端完成两帧 release 和最终 no-hand 前，不接受新的 open/pinch。响应成功后继续查询 `get_state`，直到 `data.handInput.active=false`；切换左右手时也须先完成这一步。轨迹事务活动期间不能用 `set_hand_gesture` 修改或取消轨迹。

## 关键帧轨迹

`inject_hand_sequence` 一次提交完整轨迹。QEMU 负责定时采样和发送帧，调用方不能按显示帧率连续发送 TCP 请求。

```json
{
  "op": "inject_hand_sequence",
  "coordinateSpace": "normalized",
  "tracks": [
    {
      "hand": "right",
      "keyframes": [
        {
          "atMs": 0,
          "x": 0.25,
          "y": 0.50,
          "depthMeters": 0.55,
          "gesture": "open"
        },
        {
          "atMs": 400,
          "x": 0.50,
          "y": 0.25,
          "depthMeters": 0.40
        },
        {
          "atMs": 800,
          "x": 0.75,
          "y": 0.50,
          "depthMeters": 0.30,
          "gesture": "pinch"
        },
        {
          "atMs": 1200,
          "x": 0.25,
          "y": 0.50,
          "depthMeters": 0.55,
          "gesture": "release"
        }
      ]
    }
  ]
}
```

同一请求可包含左右手各一条 track。两条 track 共享起点和时钟，可以具有不同关键帧数量和结束时间；先结束的手完成 release 后变为 no-hand，另一只手继续执行。

| 字段 | 约束 |
| --- | --- |
| coordinateSpace | 可选，唯一支持 `normalized` |
| tracks | 必填，1..2 条，hand 必须唯一 |
| track.hand | 必填，`left` 或 `right` |
| track.keyframes | 必填，2..128 个 |
| keyframe.atMs | 必填整数；首点为 0，严格递增，末点在 60..30000 ms |
| keyframe.x、y | 必填，归一化 Qt logical coordinates，范围 0..1 |
| keyframe.depthMeters | 必填，0.05..2.0 米 |
| keyframe.gesture | `open`、`pinch` 或 `release`；首点必须显式 open/pinch，末点必须显式 release，中间省略时继承前值 |
| keyframe.joints / poseId | 可选，OpenXR 顺序的完整26关节或已注册姿态引用；同轨若使用自定义手型，每帧必须提供其中一种，两种来源可混用，同帧不能并存 |

位置的 x、y、depthMeters 在相邻关键帧之间线性插值。gesture 使用阶梯保持：到达下一关键帧之前保持前一关键帧的手势，在关键帧边界切换。该规则允许构造平面圆轨迹、空间曲线、靠近/远离以及中途 open/pinch/release 切换。

成功提交返回 `actionId` 和 `state=running`。按 ID 查询：

```json
{"op":"get_hand_action","actionId":41}
```

action 状态为 `running`、`releasing`、`completed` 或 `failed`。`running` 和 `releasing` 是活动态；终态缓存最近 16 条。省略 actionId 只返回最近动作，不能替代提交响应中的 ID。支持 `hand_action_stop_v1` 的实例可按 ID 调用 `stop_hand_action`；主动中止返回 `failed`、`endReason=stopped`。

## 自定义 26 关节

使用前额外确认 `capabilities.hand_joint_keyframes_v1.supported=true`、`version=1`。旧版可能忽略未知字段，仅检查 `spatial_hand_input_v1` 不足以确认 joints 支持。

在 `inject_hand_sequence.tracks[].keyframes[]` 中提供 `joints` 数组。每项只有两个字段：

| 字段 | 格式 |
| --- | --- |
| position | `[x,y,z]`，相对手部锚点的米制位置，各分量 -2..2 |
| rotation | `[x,y,z,w]` 四元数，各分量 -1..1，模长至少 1e-6；服务端归一化 |

所有值必须有限；不接受零四元数、缺失关节、额外关节或部分关节更新。数组顺序与 OpenXR `XrHandJointEXT` 一致：

| 索引 | 关节 |
| --- | --- |
| 0、1 | palm、wrist |
| 2..5 | thumb metacarpal、proximal、distal、tip |
| 6..10 | index metacarpal、proximal、intermediate、distal、tip |
| 11..15 | middle metacarpal、proximal、intermediate、distal、tip |
| 16..20 | ring metacarpal、proximal、intermediate、distal、tip |
| 21..25 | little metacarpal、proximal、intermediate、distal、tip |

`x/y/depthMeters` 继续定义视口中的锚点，只有 joints.position 使用米制局部坐标。26 个关节共用同一锚点坐标系，均不是相对父关节；旋转也不是父子累乘。每帧使用当前 HMD 旋转 Q 转换：`worldPosition = anchor + Q.rotate(position)`，`worldRotation = Q * rotation`。自定义左手不会自动镜像，客户端应提交左手自身的姿态。

默认关节位置逐项线性插值，关节旋转使用最短路径 SLERP。两端 q 和 -q 表示相同旋转，不产生整圈转动；超过 180° 的转动应增加中间关键帧。默认不约束骨长，也不做碰撞或逆运动学。整体刚性运动可通过 `rootTransform` 同时变换关节位置和朝向；需要固定骨长时，显式指定 `skeletonConstraint`。

自定义骨架与动作语义分开：`open` 表示无按压，`pinch` 设置食指按压字段，均不会覆盖提交的关节。`release` 清除按压、设置 ReleaseGesture 并保留当前自定义骨架，再结束为 no-hand。不会根据拇指和食指距离自动识别 pinch；握拳、指向、OK 等形状由关节表达，应用是否识别由 Guest 决定。

Palm 决定 RootPose、Pointer/Aim 和 Grip；食指 tip 决定 Poke；食指 pinch pose 的位置取拇指 tip 和食指 tip 的中点、旋转取食指 tip。两手可混用自定义和模板 track。

完整可提交示例见 [joint-sequence.json](joint-sequence.json)：两帧分别给出原始手型及绕局部 Z 轴旋转 90° 的终点姿态，中间位置按直线插值。

```text
python3 client.py validate @references/joint-sequence.json
python3 client.py call @references/joint-sequence.json
```

请求仍受 65536 UTF-8 字节上限约束。128 帧是数量上限，不保证任意精度的 26 关节数据都能装入一帧请求；超限时减小帧数或数值精度。SDK 的 `hand_sequence(tracks)`、CLI 的 `hand-sequence --tracks @file` 和任意 TCP 实现使用相同字段。

## 预设轨迹

`inject_hand_trajectory` 将常用几何动作展开为关键帧，并复用 `inject_hand_sequence` 的执行、释放和 action 查询语义。`coordinateSpace` 固定为 `normalized`，`trajectory.durationMs` 范围 60..30000，默认 1000。

直线支持同时改变 x、y 和深度：

```json
{
  "op": "inject_hand_trajectory",
  "trajectory": {
    "type": "line",
    "hand": "right",
    "gesture": "pinch",
    "durationMs": 1000,
    "start": {"x": 0.2, "y": 0.5, "depthMeters": 0.6},
    "end": {"x": 0.8, "y": 0.5, "depthMeters": 0.3}
  }
}
```

圆轨迹：

```json
{
  "op": "inject_hand_trajectory",
  "trajectory": {
    "type": "circle",
    "hand": "right",
    "center": {"x": 0.5, "y": 0.5},
    "radius": 0.2,
    "depthMeters": 0.5,
    "turns": 1,
    "startAngleDegrees": 0,
    "clockwise": true,
    "durationMs": 1200
  }
}
```

螺旋轨迹可同时改变半径和深度：

```json
{
  "op": "inject_hand_trajectory",
  "trajectory": {
    "type": "spiral",
    "hand": "right",
    "center": {"x": 0.5, "y": 0.5},
    "startRadius": 0.05,
    "endRadius": 0.3,
    "startDepthMeters": 0.7,
    "endDepthMeters": 0.25,
    "turns": 2,
    "clockwise": true,
    "durationMs": 1800
  }
}
```

推拉在固定 x/y 上按 near/far 深度往返；一轮为起点到另一端再回到起点：

```json
{
  "op": "inject_hand_trajectory",
  "trajectory": {
    "type": "push_pull",
    "hand": "right",
    "x": 0.5,
    "y": 0.5,
    "nearDepthMeters": 0.2,
    "farDepthMeters": 0.8,
    "startAt": "far",
    "cycles": 2,
    "durationMs": 1600
  }
}
```

双手缩放会生成左右两条对称 pinch track。span 是两手中心之间的总归一化距离，`angleDegrees=0` 表示水平轴：

```json
{
  "op": "inject_hand_trajectory",
  "trajectory": {
    "type": "two_hand_scale",
    "center": {"x": 0.5, "y": 0.5},
    "startSpan": 0.2,
    "endSpan": 0.7,
    "angleDegrees": 0,
    "startDepthMeters": 0.5,
    "endDepthMeters": 0.5,
    "durationMs": 1200
  }
}
```

| type | 参数与语义 |
| --- | --- |
| line | hand、start、end 必填；start/end 均包含 x、y、depthMeters |
| circle | hand、center、radius、depthMeters 必填；turns 为 1..8 整数 |
| spiral | hand、center、startRadius/endRadius、startDepthMeters/endDepthMeters 必填；turns 为 0.25..8 |
| push_pull | hand、x、y、nearDepthMeters、farDepthMeters 必填；near 必须小于 far，cycles 为 1..8 |
| two_hand_scale | center、startSpan、endSpan 必填；span 为 0.01..1 且必须变化；固定使用双手 pinch |

单手预设的 gesture 可选 `open` 或 `pinch`，默认 `pinch`。圆和螺旋每圈目标采样 24 段，并受单轨最多 128 个关键帧及整数毫秒时间轴限制；各段之间仍使用线性插值。所有生成点必须落在 x/y 0..1、depthMeters 0.05..2.0 内，否则整个请求在启动动作前被拒绝。normalized x/y 使用同一数值半径，因此非正方形视口中的实际像素轨迹会受宽高比影响。

预设提交响应和 `get_hand_action` 会返回 `type=hand_trajectory` 及具体 `trajectory` 名称。`generatedKeyframes` 只在提交响应中返回，表示展开后的全部左右手关键帧总数。

## 帧语义

持续手势会立即发送一帧，随后约每 33 ms 刷新。轨迹也立即发送 atMs=0 的帧，此后使用单调时钟，以 33 ms 为目标最大采样间隔，并在更近的关键帧边界安排唤醒。Qt 调度可能迟到；若跨过了未发送的中间手势，动作以 `failed` 结束并安全释放，不报告完成。每个采样点发送同时包含左右手槽位的完整帧。

骨架使用 QEMU 内置的确定性 26 关节模板，并根据 hand 镜像；根位置由归一化视口坐标、depthMeters 和当前 HMD 位姿计算。该过程只做确定性坐标变换，不依赖视觉检测或手势分类算法。

pinch 帧同时设置食指 pinch bit、ClickType、PinchStrength、OpenXR pinch action value 和 pinch pose。open 帧保持手部 tracked，但不设置 pinch。每条轨迹的最终 release 发送两帧带 ReleaseGesture 的状态：模板轨迹使用张手，自定义轨迹保留末帧骨架。所有 track 结束后发送双手 no-hand 帧并归还输入所有权。

合成事务活动期间，Test Server 通过现有 runtime suppression 接口暂停已启用的摄像头/MediaPipe 输出，同时拦截宿主鼠标、键盘按下、触摸、手势、数位板和滚轮事件，并在发送周期内持续核对 eye_hand 模式。事务结束且模式仍为 eye_hand 时恢复原运行时状态；如果模式已经切换，则保留该模式自身的 suppression。

## 安全释放

持续 open/pinch 是有界状态，每次请求都会刷新租约；租约到期后自动执行 release 和 no-hand。轨迹由最终 release 关键帧限定时长。以下情况会提前终止活动输入并尽力发送 release/no-hand：

- Test Server 销毁或模拟器关闭；
- Guest 不再可用；
- 视口尺寸变化；
- 交互模式不再是 eye_hand；
- 周期发送失败。

连接断开不会终止已接受的轨迹，也不会立即终止持续手势。持续手势依靠租约兜底；轨迹继续执行到终态。响应丢失后不得重新提交轨迹。

## 状态与结果边界

`get_state.data.handInput` 返回：

| 字段 | 含义 |
| --- | --- |
| supported | 当前构建是否包含合成 Hand Tracking |
| guestHandtrackingEnabled | 合成 Guest Hand Tracking 是否可用；支持该能力时固定为 true，供旧客户端兼容 |
| runtimeGuestHandtrackingEnabled | Experimental 摄像头/MediaPipe Hand Tracking 运行时开关状态；不影响合成输入 |
| active、mode | 是否占用输出及 `idle`、`gesture`、`sequence` 模式 |
| hands | 当前各 track 的 hand、gesture、normalized、depthMeters、active 及 poseSource（template/joints） |
| hand、gesture、normalized、depthMeters | 兼容单手状态；双手时 hand 为 `both` |
| leaseRemainingMs | 持续 open/pinch 的剩余租约；轨迹中为 0 |
| sequenceAction | 最近轨迹的 actionId、state、进度、时长、trackCount、customJoints、gaze；自定义时含 jointSpace=anchor_local/jointOrder=openxr；预设时含 trajectory |
| frameFormat、guestPipe | `HandFrameWire` 和 `handstrack` |
| guestResultAvailable | 当前固定为 false |
| error | Host 周期发送或安全释放错误 |

`accepted`、`completed` 都只描述 Host 侧。当前没有 Guest 消费 ACK，也不能证明应用识别了手势。端到端测试仍需应用状态、Guest 日志或画面变化等独立证据。

## 限制

- 内置模板及按压语义仍为 open、pinch、release；自定义骨架通过 joints 表达。
- 不支持上传原始二进制 `HandFrameWire`，不允许任意覆盖 wire 状态位。
- 不计算真实人体运动学、视觉置信度或 MediaPipe 诊断指标。
- Host 骨架调试覆盖层不作为合成输入的成功判据。
