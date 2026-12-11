# 故障处理

## 诊断顺序

1. 保存 stdout JSON、退出码、请求参数、端口、requestId 和已知 actionId。
2. 先判断错误发生于本地校验、预检、实际发送、响应解码还是动作等待。
3. 使用只读状态检查运行中的实例和实际能力。不要因为本地源码支持某功能就假定二进制也支持。
4. 对发送结果不明的写操作停止自动重放。已知动作 ID 时查询对应 ID；未知时仅收集状态和独立证据。
5. 只有完成状态核对、确认不会重复产生用户动作后，才由上层决定新操作。

## 常见错误

| 错误或现象 | 处理 |
| --- | --- |
| connection refused | 检查模拟器是否在运行、Test Server 是否初始化、端口是否正确 |
| UI control disabled | 核对 `get_state.data.uiControlEnabled` 和服务端启动配置；使用启动开关的旧版服务端需设置 `AEMU_TEST_SERVER_UI_CONTROL=1`，客户端环境无法改变运行中服务端的权限 |
| capability unavailable | 保存 runtime descriptor；确认二进制版本，不绕过能力门禁发送猜测请求 |
| Unsupported protocol version | 核对 client/server 协议版本；不要退回无法提供现代 envelope 的 legacy 查询去模拟成功 |
| widget not found | 确认已创建对应面板、objectName 和 scope 正确 |
| Object name is ambiguous | 增加 scopeObjectName 或 className |
| Widget/Action is not visible and enabled | 检查面板可见性和业务状态；不强行替换为桌面输入 |
| another pointer action is active | 查询活动输入并等待其终态；不得并发注入 |
| cannot change mode while a pointer action is active | 等待原动作结束后再切换 |
| guest viewport is not visible / changed during tap | 恢复可见视口，记录原动作失败；错误文字中的 tap 也可能来自拖动共用检查 |
| active controller/eye-hand does not match request | 核对实际 tracking mode、operation mode 和 onlineHand |
| synthetic hand input unavailable in this build | 当前构建未启用 Hand Tracking；检查 runtime capability，不发送合成帧 |
| guest hand tracking is disabled | 旧版服务端要求 Experimental Hand Tracking 开关；当前合成输入版本不再有此前置条件 |
| another synthetic hand input is active | 等待当前轨迹终态，或对当前持续手势发送 release；不能抢占 |
| hand sequence tracks must use unique hands | 每个请求最多包含 left/right 各一条 track |
| final keyframe must explicitly use release | 在每条 track 的最后一个关键帧写明 `gesture=release` |
| hand sequence timing overrun skipped a gesture | Qt回调迟到导致中间手势未能发送；动作失败并释放，延长手势间隔后再决定是否新建动作 |
| joints must contain exactly 26 joint poses | 按 OpenXR 顺序提供全部关节；rotation 顺序是 x/y/z/w |
| joints / joints or poseId must be present on every keyframe | 同一条自定义track的每帧都要提供完整26关节或已注册的 `poseId`，每帧二选一，不允许混入模板帧；姿态引用还需 `hand_pose_reference_v1` |
| rotation norm must be at least | 四元数不能为零或过小；无旋转用 `[0,0,0,1]` |
| generated trajectory leaves normalized viewport | 减小圆/螺旋半径或缩放 span，或将 center 移向视口内部 |
| nearDepthMeters must be less than farDepthMeters | 按与相机距离填写 near/far，不要按动作方向颠倒 |
| startSpan and endSpan must differ | 双手缩放必须产生实际距离变化 |
| active synthetic hand does not match request | release 必须指定当前活动的同一只手 |
| synthetic hand release is in progress | 等待两帧 release 和最终 no-hand 完成后再发起新手势 |
| release hands before releasing gaze | 持续手势先发送 hand release；序列等待终态，gaze 随手结束 |
| cannot replace gaze during a sequence or hand release | 将 gaze 写入序列顶层 keyframes，不能在序列运行中覆盖 |
| release host mouse buttons and modifiers before acquiring synthetic input | 松开宿主鼠标按键和修饰键后再发起新的合成手或 gaze 动作 |
| gaze lease expired before hand sequence / gesture | 查询 gaze 状态，重新设置有效目标后再开始新动作 |
| gaze extends beyond the hand sequence | gaze 末点时间不能超过最长手 track 或预设 durationMs |
| gaze and gazeFollow are mutually exclusive | 显式 gaze 轨迹和食指尖跟随二选一 |
| gazeFollow requires exactly one hand track | 只对单手 sequence 或单手预设使用 `gazeFollow=index_tip` |
| gazeFollow does not support two_hand_scale | 双手缩放的跟随目标不唯一；改用显式 gaze 或单手预设 |
| gaze target is too close to an eye origin | 自定义关节的食指尖不能与 HMD 或左右眼原点重合；修正关节位置后重新提交 |
| cannot change UI while synthetic input is active | 等待合成手或 gaze 事务结束后再修改 UI |
| unknown actionId | 可能已过 16 条历史、实例重启、ID 不属于该实例；保持结果未知，不自动重发 |
| Guest did not acknowledge audio config state | 检查 Guest 配置通道与前置 UI 状态，不用 checkbox 当前值替代 ACK |
| audio output capture already active | 与已有采集所有者协调；不停止其他任务的采集来抢占 |
| capturedDurationMs=0 | 没有完整 PCM 帧；先排查音源和捕获链路 |
| Source unavailable | 单独分发包不附带源码；用 check-contract --source-dir 指定源码，或跳过源码一致性结论 |
| Source contract mismatch | 检查源接口或解析模式变化，核对语义后同步发布包，不能直接更新数值使检查通过 |

## 传输失败与结果未知

connect 失败且尚未进入发送时，客户端给出 `outcomeUnknown=false`；开始 sendall 后无法知道服务端收到了多少数据。写请求在此后发生超时、截断、非法 JSON、ID 不匹配或 envelope 错误时，客户端给出 `outcomeUnknown=true`，不自动重试。

预检中的 get_state 失败不代表实际写操作已发送。客户端错误中的 op/requestId 对应失败的那次 exchange，可用于区分预检与目标请求。服务端明确返回 `ok=false` 也不应一概视为“完全无副作用”，某些处理流程可能已尝试应用模式或分配动作 ID。

已经拿到 actionId 的 pointer 输入可通过下列命令继续观察；这是新查询，不是重放原输入：

```bash
python3 client.py action --id 41 --wait --wait-timeout 20
```

提交响应丢失时，`get_state.data.inputAction` 可作为线索，但服务端没有 requestId→actionId 索引，多客户端环境下不能把最新动作认作自己的。重启后相同数值 ID 也可能代表不同动作。

合成手轨迹使用独立的 action 命名空间：

```bash
python3 client.py hand-action --id 41 --wait --wait-timeout 40
```

轨迹提交响应丢失时，`get_state.data.handInput.sequenceAction` 也只能作为线索；不得据此自动重发轨迹。

## 等待和中断

客户端轮询点击、拖动或合成手轨迹的 completed/failed，默认每约 50 ms 查询一次。一次查询的网络超时可能先于动作等待总期限到达，此时返回传输错误；总期限耗尽则返回 wait_timeout。两者都不取消动作。

持续合成手势使用 `set_hand_gesture` 的 release 和自动租约释放，不使用 actionId。网络失败后先读取 `data.handInput`；如果 `mode=gesture` 且仍 active，对同一 hand 发送 release。响应成功后继续查询，直到 `data.handInput.active=false`，确认两帧 release 和最终 no-hand 已完成。

轨迹由最终 release 关键帧和安全释放逻辑结束，不能用 `set_hand_gesture` 取消。需要提前停止时，先确认支持 `hand_action_stop_v1`，再用已知属于本次任务的 `actionId` 调用 `stop_hand_action`，并等待该动作释放完成；主动停止的终态为 `failed`。没有可靠的 actionId 时只查询和收集证据，不猜测最新动作 ID。不要通过 kill 进程、关闭模拟器或切换模式来伪装正常释放。

独立 gaze 使用 `release_gaze` 和租约兜底。与持续手势组合时，任一租约到期都会先释放手再恢复 gaze；序列接管 gaze 后使用序列时长。断开连接不取消动作。读取 `data.gazeInput.active` 确认 Host 是否已归还 gaze 控制。

## 离线校验与实机证据

```bash
python3 client.py self-test
python3 client.py check-contract
```

自测覆盖分帧、UTF-8、响应截断、长度上限、版本与ID错误、总读取期限、能力门禁、pointer/hand action等待及写响应丢失后不重试。关节用例包括数量、四元数模长、有限数值、全轨字段一致性、编码体积和旧服务端能力缺失。它只访问随机本地端口，不启动或连接模拟器，也不执行C++插值器。

gaze 自测覆盖独立请求和释放、与关节/全部预设的组合、能力缺失时禁止降级，以及坐标、深度、租约和时间轴的请求校验。租约实际到期、输入拦截、眼手发送顺序及退出恢复需要当前 C++ 构建的运行时验证。

源码检查不能证明当前运行的可执行文件包含最新接口。若任务需要实机验证，应先记录二进制身份和启动配置，再查询能力并操作明确的测试目标；编译、启动或关闭模拟器属于单独任务，不由本 Skill 自动执行。
