# 模式、点击与连续拖动

`inject_guest_tap` 和 `inject_guest_drag` 的 `source=eye_hand` 直接发送指针与 pinch 状态，但不提供 26 关节 Hand Tracking。应用需要读取完整手骨架时，改用 [hand-tracking.md](hand-tracking.md) 中的持续手势或关键帧轨迹接口。

## 运行条件

先读取状态并确认对应 capability 支持及 UI 门禁开启。视口必须可见、未最小化，logical 宽高至少为 2。动作期间保持视口尺寸和交互模式稳定。

模式切换请求：

```json
{"op":"set_interaction_mode","mode":"controller_right"}
```

| mode | 注入 source | hand |
| --- | --- | --- |
| `controller_left` | `controller` | `left` |
| `controller_right` | `controller` | `right` |
| `eye_hand` | `eye_hand` | 按实际在线手选择 |

模式切换经底部工具栏应用，成功返回当前 `trackingModeName`、`onlineHand`，但 `guestAcknowledged=false`。Host tracking mode 和 operation mode 都必须匹配输入来源；不要只修改调用方参数而省略实际模式配置。

当前 `onlineHand` 数值为 0=left、1=right、2=both。眼手模式沿用在线手，不自动改为右手。`controllerKeyOpen=false` 时，hand 必须匹配在线手；为 true 时服务端允许指定左右手。若状态无法确定单手且任务未给出 hand，先明确场景所需的手，不要把 both 转成 right。SDK 不代替调用方选择 hand。

## 坐标

坐标原点在 Qt Guest 视口左上角，x 向右、y 向下，均在 `[0,1]`。服务端映射为：

```text
logicalX = round(x * (viewportWidth - 1))
logicalY = round(y * (viewportHeight - 1))
```

尺寸读取 `get_state.data.state.window`。归一化坐标不是宿主桌面坐标，不包含标题栏或工具栏。若目标来自截图，应先识别图中视口区域，再按该区域归一化；不要直接使用整张桌面截图的比例。

Retina 和 Windows DPI 缩放由 Qt logical 坐标体系处理，不额外乘屏幕缩放系数。坐标超界直接修正定位依据，不用钳制坐标掩盖错误。

## 点击

```json
{"op":"inject_guest_tap","source":"controller","hand":"right","coordinateSpace":"normalized","x":0.5,"y":0.5,"holdMs":80}
```

| 字段 | 约束 |
| --- | --- |
| source | 必填，controller 或 eye_hand |
| hand | 必填，left 或 right |
| coordinateSpace | 可省略，唯一支持 normalized |
| x、y | 必填，有限数值，0..1 |
| holdMs | 可选整数，60..2000 ms，默认 80 |

服务端先 Aim，并在约 15 ms 后再次 Aim，再隔约 15 ms Press，保持 holdMs 后 Release。状态为 `aiming → aimed → pressed → completed`；失败可在中途终止为 `failed`。定时器调度和 Guest 消费可能延迟，不将这些时长当成实时保证。

## 拖动

```json
{
  "op":"inject_guest_drag",
  "source":"controller",
  "hand":"right",
  "coordinateSpace":"normalized",
  "holdBeforeMoveMs":80,
  "holdAfterMoveMs":80,
  "path":[
    {"x":0.25,"y":0.5,"atMs":0},
    {"x":0.5,"y":0.5,"atMs":400},
    {"x":0.75,"y":0.5,"atMs":800}
  ]
}
```

| 字段 | 约束 |
| --- | --- |
| source、hand、coordinateSpace | 与点击相同 |
| path | 必填，2..64 个点 |
| 每点 x、y | 必填，有限数值，0..1 |
| 每点 atMs | 必填整数，首点 0，之后严格递增 |
| 最后一个 atMs | 60..10000 ms，表示移动总时长 |
| holdBeforeMoveMs | 按下后移动前的保持时长，60..2000 ms，默认 80 |
| holdAfterMoveMs | 移动结束到释放的保持时长，60..2000 ms，默认 80 |

`atMs=0` 从前保持结束、移动开始时计时，不包括 Aim 和前后保持。相邻路径点之间线性插值，目标每最多 16 ms 或到达下一关键帧时更新一次；它模拟连续的离散输入，不是瞬间跳点。

计时器延迟可能跨过关键帧，服务端按当时 elapsed 插值。不能保证每个关键帧都独立派发，更不能保证 Guest 逐一收到。需要暂停时使用不同递增时间、相同坐标的连续点。

正常状态顺序：

```text
aiming → aimed → pressed → dragging → holding_after_move → completed
```

其中 `pressed` 持续前保持时长，`holding_after_move` 持续后保持时长。轮询可能跳过短暂状态，不要求客户端观察每一步。

可直接使用包内点数组验证参数格式：

```bash
python3 client.py drag --source controller --hand right --path @references/drag-path.json --wait
```

运行前将示例路径调整为当前应用中已确认的目标。

## 异步结果与互斥

提交立即返回 `accepted=true` 及 `actionId`。动作 ID 范围为 `1..9007199254740991`；所有客户端共享同一条输入序列。两类输入互斥，活动期间拒绝新输入和专用模式切换；SDK 自身的锁不覆盖其他进程。

查询指定动作：

```json
{"op":"get_input_action","actionId":41}
```

不带 ID 查询当前/最近动作；启动后可能得到 `idle` 和 ID 0。自动化等待必须指定提交返回的 ID，避免等待其他客户端的动作。

服务端共享缓存最近 16 个终态；动作 ID 在服务端重启后不稳定，达到最大值回绕时清除历史。`unknown actionId` 表示当前实例无法提供该结果，不能据此推断从未执行或安全重发。连接断开不取消动作，服务端没有 `cancel` 操作。

结果常见字段：

| 字段 | 含义 |
| --- | --- |
| actionId、state、active | 身份及 Host 状态 |
| type、source、hand | tap/drag、输入来源和左右手 |
| normalized、logical、viewport | 当前坐标与动作开始时的视口 |
| dispatchScope=host | 结果范围 |
| guestResultAvailable=false | 无 Guest 命中/消费结果 |
| error | failed 时的错误文本 |
| pathPoints、dragDurationMs、dragElapsedMs | 拖动信息，不作为独立完成判据 |
| holdMs 或两个 hold 字段 | 保持参数 |

只依据 `state` 判断终态，不根据 `dragElapsedMs` 或坐标推断完成。`failed` 表示 Host 路径失败；尽管服务端会尝试释放已按下的输入，失败前的部分输入仍可能已到达 Guest。

SDK 的 `tap/drag --wait` 等到 completed 时返回 0，failed 返回 6，超时返回 7。等待超时、中断或查询失败都不会撤销输入。收到终态后再开始下一项操作。

## Guest 结果断言

`completed` 表示 Host 已执行到 Release 分发阶段。当前 `input_result_v1` 不支持，不能证明 Guest 已点击目标、成功拖动对象或完成页面跳转。

需要端到端断言时，由测试应用标记、Guest 日志或已授权的画面观察提供独立证据，并与操作时间及目标关联。报告中分别写明 Host 输入状态和 Guest 断言结果，证据不足时使用“Guest 结果未知”。
