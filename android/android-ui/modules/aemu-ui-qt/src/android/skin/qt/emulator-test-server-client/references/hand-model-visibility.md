# 系统手模显示

`hand_model_visibility_control_v1` 允许独立控制 Android 侧系统手模的显示许可，不启动摄像头、MediaPipe 或手势追踪，也不修改持久配置。先用 `get_state` 确认能力的 `supported=true`、`version=1`。该能力依赖启用 `ENABLE_HANDTRACKING` 的构建。

以下示例省略传输层的 `version` 和 `requestId`。

```json
{"op":"get_hand_model_visibility"}
{"op":"set_hand_model_visibility","mode":"show"}
```

查询可在只读门禁下使用；设置要求 `uiControlEnabled=true`。

| mode | 显示许可 |
| --- | --- |
| `auto` | 沿用保存的“手追总开关 && 手模显示开关” |
| `show` | 允许系统绘制有效手部数据，不依赖手追总开关 |
| `hide` | 隐藏系统手模，关节输入和应用交互继续运行 |

设置成功和查询返回相同的状态结构。`get_state.data.handModel` 和 `get_hand_catalog.data.handModel` 也提供该状态。

| 字段 | 含义 |
| --- | --- |
| `requestedMode` | 当前临时模式 |
| `supported` | 当前构建是否提供此接口 |
| `effectiveVisible` | 模拟器当前计算出的显示许可，不是渲染器实测结果 |
| `configuredTrackingEnabled` | 保存的 Android 手追总开关 |
| `configuredHostTrackingEnabled` | 摄像头手追配置开关；不表示摄像头此刻正在运行 |
| `configuredModelVisible` | 保存的手模显示开关 |
| `guestAcknowledged` | 固定为 `false`，现有通道没有 Android 回执 |

临时模式由 `PicoUiCommandHandle::syncGuestHandModelVisibility()` 统一应用。配置刷新、合成输入接管与释放、Android 服务重连时，均按当前模式发送命令 `SET_HAND_MODEL_VISIBLE`（33）。接口不改变输入来源的独占与释放规则。

TCP 连接断开不撤销模式，因此一请求一连接的客户端也能使用。动作结束仍须发送 release 和 no-hand 帧；无有效手时，由 Android 渲染器按手部有效性隐藏模型。任务结束应显式恢复先前模式，或设为 `auto`。test-server 析构时恢复 `auto`；进程退出后临时模式不保留。

```python
saved = client.get_hand_model_visibility()["data"]["requestedMode"]
try:
    client.set_hand_model_visibility("show")
    # Submit and wait for the hand action.
finally:
    client.set_hand_model_visibility(saved)
```

`show` 不产生关节数据，也不能代替应用的场景渲染许可。Spatial 应用可通过 `UpperLimbRenderMode.Visible` 允许系统上肢显示。Android 环境还需实现命令 33，并在非 fullspace 场景支持系统手模。视觉验收必须查看实际画面，不能只依据接口成功响应。
