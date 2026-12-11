# 手部动作编排与预览

Test Server 支持用“手型＋整体位姿＋时间点”表达动作，也保留完整关节输入。预览和执行共用姿态求值函数，执行仍由 `SyntheticHandInput` 的时钟、输入仲裁和释放路径负责。

以下为源码契约。使用前读取 `get_hand_catalog` 和 capability；运行中的旧二进制可能没有新增字段。所有结果均不包含 Android 消费确认或画面显示确认。

## 能力与限额

| 功能 | 必须检查的新增 capability |
| --- | --- |
| 整体位姿 | `hand_root_transform_v1` |
| 播放倍率 `playbackRate` | `hand_playback_rate_v1` |
| 命名姿态及 `poseId` 引用 | `hand_pose_reference_v1` |
| 批量投影、时间线取样、坐标上下文 | `hand_pose_preview_v1` |
| 双手定姿 | `hand_bimanual_pose_v1` |
| 固定骨长 | `hand_skeleton_constraint_v1` |
| dry-run 与质量检查 | `hand_plan_checks_v1` |
| 发送诊断 | `hand_send_diagnostics_v1` |
| 按动作停止 | `hand_action_stop_v1` |

每个 descriptor 都要求 `supported=true`、`version=1`。原始关节仍检查 `hand_joint_keyframes_v1`，注入仍检查 `spatial_hand_input_v1`。

携带 `playbackRate` 或 `poseId` 时须额外检查对应能力，旧服务端可能忽略这些字段并按默认倍率或内置手型执行。不含这两个字段的模板序列和完整关节序列不要求这两项能力。

| 资源 | 上限 |
| --- | --- |
| 请求 | 64 KiB UTF-8 JSON |
| 姿态库 | 128 项；闲置30分钟过期 |
| 时间线缓存 | 16 个 builder，合计8192关键帧；闲置10分钟过期 |
| 单时间线 | 两手、每手1024帧、合计2048帧、最长30000 ms |
| 单次 append | 每手1..64帧 |
| 预览 | 最多16个时间点或独立姿态；每个姿态最多32个额外点 |
| 投影响应 | `data` 最多1 MiB；线协议还包含相同的 `result` 镜像 |
| 质量检查 | 最多8192个手部姿态样本，保留128条问题 |
| 发送明细 | 每动作128条环形记录；查询最多128条，默认返回0条 |

缓存属于服务实例，每10秒清理过期数据。接受的写请求会续期所引用的姿态；`hand_pose/get` 沿用读取续期行为。投影和 dry-run 不续期、不增加使用次数。过期、替换或删除姿态，不改变已解析计划持有的不可变数据。

## 姿态库与时间线

`hand_pose/put` 接收26关节 `joints`，可选指定 `poseId` 和 `hand`。省略 ID 时由内容生成；同 ID 再次写入会替换缓存内容。put/get/list 返回 `version`，用于识别内容。`hand` 平时是标签；用作骨长参考时必须与轨道手别一致。

`hand_timeline/create` 返回 `timelineId`，可设置 `playbackRate=0.1..4`。随后以 `hand_timeline/append` 上传 tracks。每手首帧从0开始并显式使用 open/pinch，时间跨分块严格递增；commit 前末帧必须显式为 release。

一次 append 的任意手校验失败，整个请求不落入 builder，帧数和有效期不变。成功时返回新的 `planId=timelineId:revision`。普通 commit 成功后消耗 builder；dry-run 不消耗。`hand_timeline/discard` 只删除 builder，不停止已执行动作。

每个自定义关键帧必须提供 `joints` 或 `poseId`，同帧不能两者并存，同轨可混用。引用在接受请求时解析；后续播放不会逐帧查询姿态库。

单手自定义定姿在首次响应、租约和释放阶段均报告 `poseSource=joints`；改用 `set_hand_gesture` 的内置手型后报告 `template`。

## 整体位姿

`set_synthetic_hand_frame` 的单手字段、双手 `hands[]` 及序列/时间线关键帧均支持：

```json
{
  "poseId": "right-open",
  "rootTransform": {
    "translationMeters": [0.15, 0.0, -0.1],
    "rotation": [0, 0, 0.70710678, 0.70710678],
    "pivotJoint": "wrist"
  }
}
```

`translationMeters` 默认为零，每轴范围 ±2 米；四元数按 `[x,y,z,w]` 输入、归一化，不能为零；`pivotJoint` 默认为 wrist（索引1），也可用0..25。同轨参考关节必须一致，省略某帧参数等价于该帧使用默认值，不继承上一帧。

先求局部手型，再对整体位移做线性插值、整体旋转做最短路径 SLERP。关节位置按 `p′ = c + R(p − c) + t`，朝向按 `q′ = R × q` 变换，随后进入原锚点/HMD 换算。整体运动不缩放骨架。变换后的局部关节每轴仍须在 ±2 米内；旋转过渡使用保守包围范围预检，靠近边界的计划可能被拒绝。

`x/y` 仍是 `[0,1]` Qt 逻辑坐标。出画动作通过有界局部平移表达，不放宽锚点范围。完整示例见 [hand-root-sequence.json](hand-root-sequence.json)，提交前需注册其中的 `right-open`。

## 固定骨长

在 `tracks[]` 上显式声明：

```json
{"skeletonConstraint":{"mode":"fixed_bone_lengths","referencePoseId":"right-reference"}}
```

参考姿态必须已注册、标记同一手别，并具有非退化骨骼。拓扑固定为 OpenXR 26关节：wrist 为根，palm 与五个 metacarpal 接 wrist，其余手指依次相连。每段方向做旋转插值，再按参考长度重建骨链；wrist 位置和关节朝向仍按各自规则插值。

时间线只允许在该手的首个分块声明约束。参考 ID、内容版本和26项骨长（wrist为0）通过计划响应及动作查询的 `referenceSkeletons` 返回。约束只保证声明骨长，不保证捏合识别、接触或人体运动学。未开启时保留原始位置线性插值。

## 只读预览

原单姿态请求继续支持仅含 position 的26关节。新增形式三选一：

```json
{"op":"project_hand_pose","poseId":"right-open","rootTransform":{"translationMeters":[0.1,0,0]}}
```

```json
{"op":"project_hand_pose","poses":[{"hand":"left","poseId":"left-open"},{"hand":"right","poseId":"right-open"}]}
```

```json
{"op":"project_hand_pose","timelineId":"返回的timelineId","sampleTimesMs":[0,200,500],"extraPoints":[[0.03,0,-0.1]]}
```

时间点为 authored timeline 毫秒，必须位于已上传时间线的范围内，不乘播放倍率。时间线可尚未补齐末尾 release；预览只返回计划姿态，不模拟额外释放帧和 no-hand 生命周期。独立姿态批量用 `poses` 返回，时间线用 `samples[].atMs/hands` 返回。

`extraPoints` 与手部共享参考关节和整体变换；服务端不解释其业务含义。批量姿态可单独指定 extraPoints，否则使用顶层值。

坐标约定：

- `hmd_relative` 是默认值：局部姿态按执行路径叠加锚点和 HMD 旋转。
- 旧 `anchor_local` 投影名沿用既有行为：输入位置直接作为世界位置，不叠加锚点或 HMD。它与注入接口中名为 anchor_local 的关节空间不同。
- `world_absolute` 同样直接使用世界位置，兼容字段 `anchorWorld` 返回 wrist 世界位置。
- 时间线预览固定使用 `hmd_relative`。

每个关节返回 `local`、`rotation`、`world`、`worldRotation`、`normalized`、`widgetPx`、`inFront`、`projectionValid` 和 `inFrame`。出画坐标不夹回边缘；相机后方、近平面处或不可投影时，normalized/widgetPx 为 null。inFrame 只表示投影落入画面，不表示无遮挡或应用实际可见。

响应的 `context` 包含 Qt 视口宽高、HMD 四元数、当前眼位相机位置和水平/垂直 FOV。后续请求可原样传入 context；同一计划、时刻和上下文使用相同求值规则。未传时读取当前环境。执行继续跟随当前 HMD，传给检查的 context 不会锁定执行相机。离线坐标样例见 [hand-preview.json](hand-preview.json)。

预览不要求 eye_hand 模式、Android 启动完成或输入空闲，也不占输入所有权。提供 context 时不依赖实时 HMD；未提供时必须存在有效 HMD 和视口。

## dry-run 与质量检查

```json
{
  "op": "hand_timeline/commit",
  "timelineId": "返回的timelineId",
  "dryRun": true,
  "checks": {"policy":"warn","sampleStepMs":50}
}
```

dry-run 完整校验可执行计划，返回 `planId`、`playbackRate`、时长、引用骨架、context 和 checks。响应 `accepted=false`、`dispatchScope=none`，不分配 actionId，不占输入，不消耗 builder。

检查使用关键帧、各段中点和均匀时间样本，报告骨长漂移、关节位置步长、朝向步长、关键帧间隔及采样到的出画区间。骨长基准为显式参考骨架，未开启约束则使用首帧。位置步长包含锚点与整体运动；采样间距使用 authored time，关键帧间隔按播放倍率换算为执行时间。出画区间不是连续可见性证明。

| checks 字段 | 默认值 | 范围 |
| --- | --- | --- |
| policy | warn | warn / reject |
| boneLengthToleranceMeters | 0.005 | 0..4 |
| maxJointStepMeters | 0.1 | 0..8 |
| maxRotationStepDegrees | 45 | 0..180 |
| sampleStepMs | 50 | 20..1000，整数 |
| minKeyframeIntervalMs | 33 | 0..30000，整数 |
| maxKeyframeIntervalMs | 500 | 1..30000，整数，不能小于 min |

结构错误直接拒绝。默认质量问题仅报告，带 hand、时间、关节和测量值；超过128条时仍累计 issueCount，并标记 truncated。`policy=reject` 时任一问题会令 dry-run 的 valid=false；真正 commit 会拒绝并保留 builder。服务端不自动平滑、限速或缩小幅度。

普通 commit 只有显式携带 checks 时才运行质量检查。若同时传 context，检查使用该上下文，实际播放仍读取当前环境；执行前应确认两者没有漂移。

## 双手定姿与停止

```json
{
  "op":"set_synthetic_hand_frame",
  "leaseMs":2000,
  "hands":[
    {"hand":"left","poseId":"left-open","gesture":"open","x":0.35},
    {"hand":"right","poseId":"right-open","gesture":"pinch","x":0.65}
  ]
}
```

hands 必须各有一只 left/right，与顶层单手字段互斥。全部校验通过后，双手复用一个序列、一个时钟及一次输入所有权，合成同一手部帧；不承诺 Android 同帧显示。leaseMs 为100..10000 ms，默认2000。返回整数 actionId，到期执行 Release/no-hand，正常结束原因为 lease_expired。

双手定姿不抢占已有合成手或指针动作，也不续期已有双手动作。原单手形式仍支持同手替换、续期和 `set_hand_gesture(gesture=release)`；自定义姿态保持到释放结束。定姿不会暂停应用时间。

```json
{"op":"stop_hand_action","actionId":41}
```

running 动作停止推进并沿现有清理路径释放，终态为 failed、endReason=stopped。releasing 返回当前状态；历史中已有终态则原样返回，不影响新动作。未知或已淘汰 ID 返回错误。清理错误保留在 cleanupErrors，不能当作成功释放；本地所有权仍会归还。

停止覆盖序列、轨迹、语义动作及双手定姿。原单手租约没有 actionId，仍用 release。断连不会自动停止；响应丢失时查询已知 ID，不盲目重发写请求。

## 发送诊断

序列、轨迹、语义动作、时间线 commit 和双手定姿可传 `recordDiagnostics=true`，开启128条循环明细。默认只维护计数和最近时间，不记录明细。

```json
{"op":"get_hand_action","actionId":41,"diagnostics":true,"maxDetails":32}
```

`sendAttempts` 是进入本地手部发送函数的次数，`submittedFrames` 是实际调用现有 pipe 入口的次数，`localSendFailures` 是入口预检失败次数。`localActionError` 还会保留模式变化、迟到、gaze 等导致的动作错误；它不是额外手部发送次数。发送入口没有下游确认，不虚构 Android 成功状态。

时间使用从动作启动起算的单调时钟。明细包含序号、计划时间、实际时间、sample/release/no-hand 类别和本地结果。任一手带 release 的混合帧归类为 release。覆盖旧记录标记 detailsTruncated，查询条数不足标记 queryTruncated；记录随16条动作历史淘汰。

`hostTiming.appliedKeyframeCount` 按各轨道已应用的关键帧边界计数，包含首帧和末帧；同一边界只记一次，重复释放帧不增加计数。`lastKeyframeTimelineMs` 表示已到达边界中的最大时间。它们描述本地应用进度，不是发送帧数或 Android 接收确认。录像 FPS、PTS、掉帧及应用效果仍须独立取证。
