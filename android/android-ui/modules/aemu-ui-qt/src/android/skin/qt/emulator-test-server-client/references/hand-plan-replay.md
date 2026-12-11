# 自包含手部计划与回放

`scripts/replay_hand_plan.py` 是可选的 Python 3.9+ 标准库工具。它把本地计划转换为已有 `hand_pose/*`、`hand_timeline/*` 请求，不增加线协议。其他语言可按同样顺序实现。

## 文件格式

`hand-timeline-plan/1` 是本工具的文件格式，不能直接作为 TCP 请求发给服务端。

```json
{
  "format": "hand-timeline-plan/1",
  "title": "模板轨道字段示例",
  "playbackRate": 1,
  "poses": {},
  "tracks": [{
    "hand": "right",
    "keyframes": [
      {"atMs":0,"x":0.5,"y":0.65,"depthMeters":0.5,"gesture":"open"},
      {"atMs":400,"x":0.5,"y":0.5,"depthMeters":0.5,"gesture":"open"},
      {"atMs":800,"x":0.5,"y":0.5,"depthMeters":0.5,"gesture":"release"}
    ]
  }]
}
```

此处坐标与时间仅演示文件结构，实际值由任务规格和校准结果决定。工具不设应用目标、动作阶段、重复次数或业务成功条件。

| 字段 | 约定 |
| --- | --- |
| `format` | 必填，固定为 `hand-timeline-plan/1` |
| `title` / `description` | 可选说明，不发到服务端 |
| `poses` | 可选字典：`本地名称 → {"hand":"left或right","joints":[完整26项]}`；hand可省略，骨长参考姿态必须标手别 |
| `tracks` | 必填，1..2条不同手轨道；参数沿用协议，自定义帧可混用 joints/poseId |
| `playbackRate` | 可选，0.1..4；不传时不要求倍率能力 |
| `checks` | 可选，沿用 handPlanChecks，默认 `{"policy":"warn"}` |
| `recordDiagnostics` | 可选，true时要求发送诊断能力 |

所有 poseId 和骨长 referencePoseId 必须在文件的 poses 中定义。每手从0开始，首帧明确 open/pinch，时间严格递增，末帧明确 release。每手最多1024帧，总计2048帧，计划最长30000 ms。完整关节例子见 [hand-recipes.md](hand-recipes.md)。

本格式不接收 `gaze`、`gazeFollow` 或固定 `context`，避免把不支持的字段静默丢弃。眼手同步用原始 sequence/trajectory。需要固定上下文预览时，按 [hand-authoring.md](hand-authoring.md) 手工调用；工具的 dry-run 和真实 commit 检查各自使用当时的实时上下文，仍需保持视角稳定。

## 三种模式

在包根目录执行；Windows可将 python3 换成 `py -3`。路径也可以使用绝对路径，不依赖当前工作目录。

```bash
python3 scripts/replay_hand_plan.py validate references/hand-template.plan.json
python3 scripts/replay_hand_plan.py dry-run task.plan.json --journal preview.jsonl
python3 scripts/replay_hand_plan.py play task.plan.json --journal execution.jsonl
```

`task.plan.json`表示调用方已按当前任务生成并校准的计划。

- `validate`：只读本地文件，校验结构、姿态引用、跨块时间顺序、释放和请求大小，不连接模拟器。块数是估算值，在线会按实际 timelineId 重新计算。
- `dry-run`：检查能力和UI控制权限，注册姿态并上传缓存，再运行只读 commit dry-run。不会注入，但上传缓存是写操作。无需 eye_hand 或输入空闲；预览所需的 HMD/视口必须可用。
- `play`：先检查 eye_hand、输入空闲及可查询的HMD动作，再上传和 dry-run；通过后再次检查状态，真实 commit 一次，保存 actionId，等待终态并确认 hand/gaze 释放。Android就绪仍由服务端在执行时校验。

检查有问题时，dry-run会输出完整 checks。`play` 默认不继续；审阅并确认警告符合预期后，才显式传 `--allow-warnings`。该开关不能绕过结构错误或 `checks.policy=reject`。真实 commit 继续携带相同 checks，避免只在预演时检查。

可选连接参数是 `--host`、`--port`、`--timeout`；省略端口时沿用 `AEMU_TEST_SERVER_PORT` 或20178。默认等待期限为计划时长除以倍率再加10秒；可用 `--wait-timeout` 覆盖。

工具不会切换模式、调整HMD、显示手模、开启摄像头或录屏。需要这些步骤时，先按对应操作文档完成。`ok=true` 和 `releaseConfirmed=true` 只描述本地执行与释放；应用效果仍需独立验证。

播放前由 Agent 按 [hand-app-conditions.md](hand-app-conditions.md) 核对应用条件与生成动作；工具不会读取应用源码、解释条件表或判断业务结果。journal 保留传输与执行事实，探索/完整尝试的分类、首次结果、视觉验收及反例回归由 Agent 按 [hand-execution-record.md](hand-execution-record.md) 另行记录。

## 缓存与记录

每次运行为姿态生成独立名称，并重写 poseId 和骨长参考引用。append 同时受每手64帧与64 KiB紧凑UTF-8 JSON限制，按单手分块；上传顺序不会使左右手分开播放。

成功的 dry-run会删除本次 builder 和姿态；成功播放后清理本次姿态。缓存清理失败记在 `cacheCleanupErrors`，不能据此重播。异常退出时保留已上传缓存，便于根据日志检查，最终由服务端闲置期限回收。不会清空其他客户端缓存。

在线模式必须提供一个尚不存在的 `--journal` 文件。工具按行追加开始信息、源文件SHA-256、姿态名称映射、请求、响应和结果；每个写请求发送前先写入并刷新日志。受理响应立即落盘，其中包含 actionId。日志存在“请求但没有响应”时，该请求结果可能未知。日志写入失败也不会触发重发。

## 超时与恢复

1. 有 actionId：用 `python3 client.py hand-action --id <actionId> --wait --wait-timeout 30` 查询原动作。需要提前停止时，按该ID调用 `stop_hand_action`。
2. 没有 actionId：读取状态并核对 journal；不要把“最新动作”当成本工具的动作，也不要盲停它。`requestId`不具备去重能力。
3. builder上传出错或commit结果未知：不要重发同一append/commit。先确认原动作结果及hand/gaze空闲；确需重做时，作为一次新的执行创建新日志和新builder。
4. failed或出现cleanupErrors：记录原动作结果及当前状态。没有确认释放前，不发起新动作。连接中断不会取消输入，Ctrl-C也不会自动停止。

离线测试可运行：

```bash
python3 scripts/test_replay_hand_plan.py
python3 client.py self-test
python3 client.py check-contract
```

测试使用本地数据或临时TCP服务，不连接运行中的模拟器。源码契约检查要求提供服务端源码，独立分发包可按SKILL.md指定 `--source-dir`。
