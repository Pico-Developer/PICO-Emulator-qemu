# 协议与客户端

## 连接前提

Test Server 属于模拟器进程中的 Qt UI 控制面，监听 IPv4 loopback `127.0.0.1`，默认端口 `20178`。服务端启动时读取 `AEMU_TEST_SERVER_PORT`；只有有效的 `1..65535` 整数会覆盖默认端口。UI 控制权限以 `get_state.data.uiControlEnabled` 为准。当前服务端默认开启；使用启动开关控制权限的旧版服务端要求 `AEMU_TEST_SERVER_UI_CONTROL` 精确为字符串 `1`。客户端环境变量不能改变运行中服务端的权限。

客户端端口优先级为显式 `--port` / SDK `port`、环境变量、默认端口。客户端拒绝无效配置，避免意外连接默认端口。`--host` 接受 IPv4 地址或 `localhost`，后者固定映射为 `127.0.0.1`。服务端不提供认证、TLS 或进程身份凭证；跨主机接入需由调用方提供受控连接通道，不能从一次 `get_state` 推断 PID 或二进制身份。

```bash
python3 client.py --port 20178 --timeout 5 state
```

全局参数放在子命令之前。`--timeout` 单位为秒，限制一次 connect、send 和完整响应读取的总时长，默认 5 秒；预检和实际操作是两次独立 exchange。`--wait-timeout` 是动作接受之后等待结果的独立总期限，pointer 默认20秒，hand 默认40秒。锁等待不计入网络期限。

## 字节协议

所有整数为无符号 32 位、大端序。JSON 为 UTF-8，无 BOM；长度按编码后字节数计算。

| 方向 | 帧 |
| --- | --- |
| JSON 请求 | `uint32_be(2)` + `uint32_be(N)` + N 字节 JSON |
| 响应 | `uint32_be(N)` + N 字节 JSON；没有 command 字段 |
| 旧查询 | 单独 `uint32_be(1)`；响应正文为裸状态对象，没有 `ok/data` envelope |

请求正文上限为 65536 字节。客户端响应上限为 4 MiB，是本客户端的内存保护值，不是服务端声明的协议上限。一次 `recv()` 不保证读满 header 或 body；读取必须循环并共享同一 deadline。TCP 无消息边界，不要用换行符分帧。

本客户端只发送 JSON command 2，每个请求使用新连接，不重试，也不发送 legacy command 1。服务端支持同一连接接收多个帧，但本 SDK 不依赖连接复用。

规范请求示例：

```json
{"version":1,"requestId":"read-state-001","op":"get_state"}
```

成功 envelope 示例；`data` 具体内容取决于操作：

```json
{"protocolVersion":1,"requestId":"read-state-001","ok":true,"data":{},"result":{}}
```

失败 envelope 示例：

```json
{"protocolVersion":1,"requestId":"read-state-001","ok":false,"error":"Unsupported protocol version"}
```

`data` 和 `result` 是相同内容的兼容镜像，不是两个不同阶段。服务端回传原请求中的 `requestId`；如果帧或 JSON 无法解析，可能没有 ID。客户端始终使用非空字符串 ID，拒绝 ID 不匹配、协议版本不匹配和无效 envelope。

`requestId` 不提供去重。相同 ID 的第二次写请求仍可能执行第二次。

## Schema 范围

`protocol.schema.json` 使用 JSON Schema Draft 2020-12。根节点校验规范请求；`#/$defs/response` 校验响应 envelope。`x-transport`、`x-operations`、`x-probes`、`x-capabilities`、`x-inputAction`、`x-handAction`、`x-handJoints`、`x-gazeInput`、`x-syntheticHandInput` 和 `x-sourceConstants` 为机器可读元数据，不是服务端运行状态。

规范请求比服务端的兼容输入更严格：要求 `version/op/requestId`、拒绝未知字段、数值转换歧义和同时提供 combo 的 `index/text`。`client.py` 可补齐 version/ID，并归一化以下旧写法，随后验证规范请求：

| 输入别名 | 规范字段或操作 |
| --- | --- |
| `get_status` | `get_state` |
| `query` | `get_widget` |
| `set_value` | `set_slider` |
| `set_current_index` | `set_combo` |
| 未提供 `op` 时的 `action` | `op`；探针应始终显式提供 `op=run_probe` |
| `objectName` | `target` |
| `set_checked.value` | `checked` |
| `set_combo.value` | `index` |

同义字段同时出现时客户端拒绝请求。Schema 的默认值只作说明；未传入的可选字段由服务端使用默认值。

Python 只实现本 Schema 使用的有限关键字集合，不是通用 JSON Schema 库；遇到不支持的关键字会拒绝对应校验。拖动和合成手轨迹的时间顺序、轨迹手别唯一、首尾手势、预设生成边界等跨项约束由客户端和服务端额外验证，通用 JSON Schema validator 不执行 `x-*` 规则。响应的具体业务字段允许演进；envelope 校验不能证明业务成功。

自定义关节还需校验四元数模长、整条轨迹每帧均提供完整 `joints` 或已注册的 `poseId`，以及请求编码后的64 KiB限制。同一帧不能同时提供两种姿态来源，也不能在自定义轨迹中混入模板帧。参考客户端在提交前同时检查 `spatial_hand_input_v1` 和 `hand_joint_keyframes_v1`；使用姿态引用时还检查 `hand_pose_reference_v1`，防止旧服务端忽略自定义姿态后按模板执行。

gaze 关键帧还需校验时间从0开始、严格递增且不超出手部动作时长。带 gaze 的序列和预设额外预检 `gaze_input_v1`；能力缺失时拒绝发送，不允许降级为仅手输入。

## CLI

| 命令 | 行为 |
| --- | --- |
| `state` | `get_state` |
| `capabilities` | 读取状态后输出 UI 门禁和能力表 |
| `graphics-level` | 查询当前图形等级，可返回 low/medium/high/custom |
| `scene-state` | 查询当前预制或自定义场景 |
| `screenshot [--file-path PATH] [--force-16-by-9\|--no-force-16-by-9]` | 保存 PNG 截图，返回最终宿主机绝对路径；16:9 参数只影响本次截图 |
| `recording start [--file-path PATH] [--force-16-by-9\|--no-force-16-by-9] [--capture-cursor\|--no-capture-cursor]` | 开始 MP4 录屏；显式 16:9 或光标值会更新共享设置 |
| `recording stop` | 停止当前录屏；空闲时返回上次命令会话结果，无记录时返回错误 |
| `recording status` | 只读查询状态、发起方和当前或最近成功录屏路径 |
| `widget TARGET [--scope S] [--class-name C]` | 查询唯一 Qt 对象 |
| `scene SCENE [--image-path PATH]` | 切换预制场景；`SCENE=custom` 时上传并切换 PATH 指定的自定义图片 |
| `set-graphics-level LEVEL` | 设置图形等级，支持 low/medium/high |
| `gaze --x X --y Y [--depth-meters D] [--lease-ms N]` | 保持独立注视点 |
| `release-gaze` | 在没有活动手时归还 gaze 控制 |
| `hand HAND GESTURE [--x X] [--y Y] [--depth-meters D] [--lease-ms N]` | 设置合成手 open/pinch，或执行 release |
| `hand-sequence --tracks @file [--gaze @file \| --gaze-follow index_tip] [--wait]` | 一次提交 1..2 条模板或自定义26关节轨迹；食指尖跟随仅限单手 |
| `hand-trajectory --trajectory @file [--gaze @file \| --gaze-follow index_tip] [--wait]` | 提交几何预设；食指尖跟随不支持双手缩放 |
| `hand-action [--id N] [--wait]` | 查询合成手轨迹；等待必须指定 ID |
| `mode MODE` | 显式切换交互模式 |
| `tap --source S --hand H --x X --y Y [--hold-ms N] [--wait]` | 提交点击，可等待 |
| `drag --source S --hand H --path @file [--hold-before-ms N] [--hold-after-ms N] [--wait]` | 提交拖动，可等待 |
| `action [--id N] [--wait]` | 查询动作；等待必须指定 ID |
| `probe CAP ACTION [--expected true\|false] [--max-duration-ms N]` | 执行受支持的探针 |
| `call JSON` / `call @file` / `call -` | 所有规范操作的通用入口，包含预检 |
| `validate JSON` / `validate @file` / `validate -` | 仅归一化并离线验证请求 |
| `self-test` | 临时 loopback 服务验证传输与客户端行为 |
| `check-contract [--source-dir DIR]` | 静态对照服务端源码 |

`call` 仍受 Schema 校验和能力预检约束，不是任意字节发送器。不自动设置模式，不自动打开面板，不自动重发任何请求。

Windows 使用 `py -3 client.py ...`。JSON 文件推荐 UTF-8，可带 BOM；`@file` / stdin 可避免 Shell 引号差异。拖动 `--path` 文件保存点数组，`--tracks` 保存 track 数组，`--trajectory` 保存单个预设对象，`--gaze` 保存含 keyframes 的对象；`call @file` 文件保存完整请求对象。同一命令的多个 JSON 参数应分别使用文件，不能同时读取同一 stdin。

正常执行 stdout 输出一行 JSON，不混入日志。`--help` 输出人类可读帮助；语法错误仍输出 JSON。直接网络操作成功时返回服务端原始 envelope；`tap/drag/hand-sequence/hand-trajectory --wait` 返回最终查询的 envelope，ID 是查询请求 ID。`capabilities/validate/self-test/check-contract` 返回本地 `{ok,data}` 对象。

错误统一为客户端 envelope，`error` 是对象，与服务端 wire error 字符串不同：

```json
{"ok":false,"error":{"kind":"transport","message":"connection closed before the complete response","requestId":"tap-001","op":"inject_guest_tap","outcomeUnknown":true}}
```

服务端拒绝时，原始 envelope 保存在 `error.response`。等待已知输入动作出错或中断时，ID 保存在 `error.actionId`；提交后等待出错时还保留 `error.acceptedRequestId`。`outcomeUnknown` 表示写请求结果或所等待动作的结果尚不确定，不是失败或取消证明。

| 退出码 | 含义 |
| --- | --- |
| 0 | 本次命令成功；不表示 Guest 应用断言成功 |
| 2 | 参数、文件或本地请求校验失败 |
| 3 | 连接、读写或响应协议错误 |
| 4 | 服务端 `ok=false` |
| 5 | UI 门禁或能力预检失败，实际操作未发送 |
| 6 | 使用 --wait 等待动作时得到 `state=failed` |
| 7 | 等待期限耗尽，动作没有被取消 |
| 8 | 源码契约检查或自测断言失败 |
| 130 | 用户中断；已提交动作不随中断取消 |

## Python SDK

将包目录加入 Python 模块搜索路径，或从本目录运行：

```python
from client import Client, ClientError

client = Client(port=20178, timeout=5.0)
try:
    state = client.get_state()["data"]
    print(state["capabilities"])
except ClientError as error:
    print(error.as_json())
```

`request(dict)`、`get_state()`、`get_scene()`、`get_graphics_level()`、`set_scene(scene, image_path=None)`、`set_custom_scene(image_path)`、`set_graphics_level(level)`、`set_hand_gesture(...)`、`hand_sequence(...)`、`hand_trajectory(...)`、`set_mode(mode)`、`tap(...)`、`drag(...)`、`wait_action(...)` 和 `wait_hand_action(...)` 均返回成功 envelope，失败抛出 `ClientError`。`tap/drag` 的 source、hand 必填；动作提交的 `wait` 默认为 false。`request` 不轮询，适合保存提交响应后由上层编排查询。

`set_gaze(x, y, depth_meters=2.0, lease_ms=2000)` 和 `release_gaze()` 使用相同返回约定。`hand_sequence(tracks, wait=False, wait_timeout=40.0, gaze=None, gaze_follow=None)`、`hand_trajectory(trajectory, wait=False, wait_timeout=40.0, gaze=None, gaze_follow=None)` 的 gaze 参数保存含 keyframes 的对象，`gaze_follow` 当前只允许 `index_tip`；原有位置参数顺序保持兼容。

`capture_screenshot(file_path=None, force_16_by_9=None)` 保存 PNG，省略路径时使用默认目录，显式 16:9 值只影响本次截图，成功返回 `saved=true` 和最终路径。参数与覆盖规则见[截图](operations.md#截图)。

`start_recording(file_path=None, force_16_by_9=None, capture_cursor=None)`、`stop_recording()` 返回录屏受理结果和路径；显式 16:9 或光标值会更新共享设置。`get_recording_state()` 只读查询状态，无需 UI 控制权限，空闲时允许返回空路径。参数、重复停止和返回字段见[录屏](operations.md#录屏)。

单个 Client 实例串行发送请求，`tap/drag/hand_sequence/hand_trajectory(wait=True)` 在提交到等待结束之间持有同一把锁；其他实例和进程仍可能竞争。服务端才是输入互斥的最终裁决方。连接失败、协议错误和业务错误均交给调用方处理，SDK 没有隐式重试。

## 契约检查边界

`check-contract` 默认从包的上一级目录读取服务端源码，也可用 `--source-dir` 指定包含 `emulator-test-server.cpp` 的 Qt 源码目录。检查读取服务端、协议和场景定义，核对规范操作与别名、capability 声明、场景名称、服务端整数常量、gaze 常量映射、合成手轨迹和关节约束、帧命令和 payload 限制，以及部分 Schema 数值约束的内部一致性。实际数量由检查结果返回。

主文件引用 `hand-input/hand-request-handler.h` 时，检查会一并读取该目录中的手部请求、注入、姿态、动作编译和常量文件，以及 Qt 目录中的共享工具；缺少任一组件都会失败。原来的单文件布局，以及使用 `emulator-test-server-hand.h` 的平铺拆分布局仍可检查。轨迹类型只从 `buildHandTrajectory()` 函数体中提取。

检查使用保守的源码模式匹配；无法识别的源码重构也会失败，需要人工核对。它不执行 C++、不核验全部响应字段或运行时语义、不检查二进制与源码的一致性，也不替代实机验证。
