# HMD 位姿控制

先通过 `get_state` 确认 `hmd_pose_control_v1` 的 `supported=true`、`version=1`。写请求还要求 UI 控制开启、Android 启动完成、位姿 pipe 可用，且没有手部、gaze、指针或待完成的场景事务。请求采用 protocol v1；下列 JSON 省略传输层必需的 `version` 和 `requestId`。

## 保存和恢复

```json
{"op":"get_hmd_pose"}
```

响应 `data` 包含 `positionMeters[3]`、`rotation[4]`（xyzw）、`space=tracking`、`forward/right/up`、`eye`、`eyePositionMeters`、`eyeOffsetMeters`、`horizontalFovDegrees`、`verticalFovDegrees` 和 `poseVersion`。`poseVersion` 是位置与旋转 JSON 的 SHA-256 内容标识，位置不变而眼别或 FOV 变化时可保持不变，不是递增序号或 Android 回执。

恢复时只取保存的 `positionMeters` 和 `rotation`：

```json
{"op":"set_hmd_pose","positionMeters":[0,0,0],"rotation":[0,0,0,1]}
```

上述数值仅表示原点及单位旋转；恢复实际视角应使用此前读取的值。位置各分量限于 `[-100,100]` 米，四元数必须有限且模长大于 `1e-6`，服务端归一化。设置为立即操作，也记录可查询的 `actionId`。

## 相对运动

```json
{"op":"move_hmd","rotationDegrees":[-8,0,0],"space":"local","durationMs":400,"easing":"smoothstep"}
```

该请求原地低头 8°，不改变头部位置。参数如下：

| 字段 | 含义与限制 |
| --- | --- |
| `translationMeters` | 三个米制位移分量，各在 `[-10,10]`；与 rotationDegrees 至少提供一个 |
| `rotationDegrees` | `[pitch,yaw,roll]`，各在 `[-180,180]` 度 |
| `space` | `local`（默认）或 `tracking` |
| `durationMs` | `100..30000` 的整数，默认 `400` |
| `easing` | `smoothstep`（默认）或 `linear` |

右手坐标系中，+X 向右、+Y 向上，初始前向为 -Z。正 pitch 抬头，负 pitch 低头。增量旋转采用 Qt 的 Y × X × Z 组合。`local` 的位移按起始朝向旋转，旋转后乘；`tracking` 直接沿空间轴位移，旋转前乘。服务端检查目标位置限额，不钳制越界目标。平移线性插值，旋转使用最短路径 SLERP，easing 同时作用于两者。

纯旋转始终围绕头部中心。相对轴依据动作起点确定，不会在旋转过程中继续改变位移方向。无效请求不得修改位姿、清理原生输入或占用动作 ID。

## 查询和停止

```json
{"op":"get_hmd_action","actionId":1}
```

不传 ID 返回最新动作，尚未执行时为 `stage=idle`、ID 0。动作字段包括 `stage`、`elapsedMs`、`durationMs`、`startPose`、`targetPose`、`currentPose`、`endReason`、`submitted` 和 `guestResultAvailable=false`；失败时可带 `error`。

`stage` 为 `running/completed/stopped/failed`。保留最近 16 个终态，过期或未知 ID 返回错误：

```json
{"op":"stop_hmd_action","actionId":1}
```

停止保留当前已提交位姿，清零运动导数并释放输入所有权。对仍保留的终态重复停止只返回原结果，不停止其他动作。连接断开不会取消有限动作。超时后查询已知 ID，不重发结果不明的写请求。

运动期间拒绝竞争的 UI、模式、场景和输入修改，屏蔽原生鼠标、键盘、滚轮与手势。查询、只读预览、停止和关闭仍可用。立即设置、终点与停止帧绕过原生节流；自动化 HMD 控制不修改指针深度、MediaPipe 开关，也不发送手部或 gaze 帧。原生路径中接管前已排队的回调不属于 HMD 动作；刚操作过视口时，应先松开按键与修饰键并等待至少 100 ms，再提交动作。

动作期间按下且尚未释放的鼠标键，在动作完成、停止或失败后仍会拦截其拖动和释放事件，直到这一组鼠标键全部松开，避免原生路径使用接管前的拖动坐标。后续完整的新按下操作恢复正常处理；键盘、滚轮等输入仍按动作终态恢复。

`completed` 只描述模拟器侧运动结束；`submitted=true` 只表示进入本地 pipe 发送入口。它们不能证明 Android 已消费或画面已更新。手部仍采用现有 HMD 相对坐标语义，应先调整视角，再重新预览手部轨迹。

## Python 参考用法

```python
saved = client.get_hmd_pose()["data"]
client.move_hmd(rotation_degrees=[-8, 0, 0], wait=True)
client.set_hmd_pose(saved["positionMeters"], saved["rotation"])
```

`wait_hmd_action` 仅查询，返回 `completed` 或 `stopped`，对 `failed` 报错。等待超时不会取消动作。CLI 可通过 `call @request.json` 发送这些操作，调用方也可自行实现 TCP 协议。
