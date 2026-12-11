# Guest 手模显示控制协议

## 协议定义

Host 通过现有 `emuqtcommand` pipe 向 guest pipe service 发送手模显示状态。使用既有 `HostCommand` 消息结构，无需新增 pipe 服务或修改骨骼帧格式。

| 项目 | 定义 |
| --- | --- |
| 方向 | Host → Guest |
| Pipe 名称 | `emuqtcommand` |
| 命令名称 | `SET_HAND_MODEL_VISIBLE` |
| 命令编号 | `33`，十六进制 `0x21` |
| 消息体长度 | 8 字节 |
| `type` | 偏移 0，32 位有符号整数，固定为 `33` |
| `value` | 偏移 4，32 位有符号整数；`0` 隐藏，`1` 显示 |
| 应用范围 | Guest 模拟器手模的整体显隐，包含左右手 |
| 应答 | 本次协议不新增 ACK |

Host 命令表已分配编号 `33`。Guest 团队需核对其命令表，确保该编号未被其他命令占用，双方保持一致。

命令体沿用现有通道的原始结构字节编码。当前支持的 host 平台均为小端，因此两个字段均按小端解析，不对该命令新增网络字节序转换。

## Pipe 帧格式与字节示例

底层 pipe 在消息体之前自动添加 4 字节小端无符号长度。该长度仅计算消息体，不包含长度字段本身。

```text
uint32_le payload_length = 8
int32_le  type           = 33
int32_le  value          = 0 或 1
```

完整帧长度为 12 字节：

```text
显示：08 00 00 00 | 21 00 00 00 | 01 00 00 00
隐藏：08 00 00 00 | 21 00 00 00 | 00 00 00 00
      消息体长度   命令编号       显示值
```

如果 guest 的公共读取层已经消费长度字段，命令分发层收到的是后面 8 字节，不应再次读取长度字段。继续使用现有完整帧读取逻辑，不能假设一次读取必然返回完整消息。

## Host 状态与发送时机

发送状态为：

```text
visible = mode == show || (mode == auto && 手追踪总开关开启 && 手模显示开关开启)
```

`mode` 是 test-server 的临时覆盖项，默认 `auto`。`show` 允许显示有效手模，`hide` 隐藏手模，两者都不修改追踪开关或启动摄像头。`auto` 沿用保存的配置：关闭手追踪总开关时隐藏，重新开启时按保存的手模显示设置恢复。

test-server 提供 `get_hand_model_visibility` 和 `set_hand_model_visibility`，要求检查 `hand_model_visibility_control_v1`。TCP 断连不撤销覆盖；显式设置 `auto` 或 test-server 析构时恢复默认规则。

Host 在以下时机发送当前状态：

1. 用户修改手模显示开关。
2. 手追踪运行配置应用，包括总开关变化和启动初始化。
3. 每次收到 guest 的既有 `PICO_SERVICE_STARTED` 通知，包括服务重启。
4. test-server 修改临时显示模式，或在析构时恢复 `auto`。

测试工具临时暂停摄像头追踪不改变保存的开关值，因此不会仅因临时暂停而要求隐藏手模。此行为允许 guest 继续显示通过 `handstrack` 注入的合成手。

Pipe 尚未建立时，既有发送接口会丢弃消息，不缓存待连接数据。Guest 必须在 `emuqtcommand` 连接和命令接收流程就绪后发送 `PICO_SERVICE_STARTED`，使 host 重发最新状态。服务重连后也需要重新通知。

## Guest 接收与渲染适配

Guest pipe service 为命令 `33` 增加处理分支，并将状态传递到手模渲染模块：

- 校验消息体长度为 8 字节。
- `value=0` 设置隐藏，`value=1` 设置显示；其他值忽略并记录日志。
- 使用设置操作，重复收到相同值不得反转状态。
- 保存最近收到的显示状态。渲染器尚未创建、手模稍后初始化或场景重建时，应用该状态。
- 建议在首次接收状态前默认隐藏，避免服务初始化期间出现与 host 设置不一致的手模。
- 显示开关只控制渲染许可；未追踪到有效手时，仍遵循原有手模有效性和生命周期规则。
- 隐藏手模时继续处理 `handstrack`，不停止手部追踪、不清空骨骼输入，也不影响 gaze、pinch 或交互事件。
- 旧版本遇到不认识的命令应忽略该帧并继续接收后续命令。

本命令不修改 `SystemPropType`、`handstrack`、`emuhandstate` 或 gaze 数据格式。

## 联调检查

| 场景 | 预期 |
| --- | --- |
| 总开关开启，手模显示开启 | 收到 `33/1`；有效手模可见 |
| 关闭手模显示 | 收到 `33/0`；手模隐藏，gaze 和 pinch 继续工作 |
| auto 模式下总开关关闭 | 收到 `33/0` |
| auto 模式下总开关重新开启 | 按保存的手模显示设置收到 `33/0` 或 `33/1` |
| 总开关关闭，设置 show | 收到 `33/1`；摄像头保持关闭，有效合成手可见 |
| 设置 hide | 收到 `33/0`；手部交互继续运行 |
| show/hide 模式下配置刷新或服务重连 | 保留临时模式对应的状态 |
| 显式恢复 auto 或 test-server 析构 | 恢复保存的总开关与手模开关对应状态 |
| 服务启动前修改开关 | 服务就绪通知后收到最新状态 |
| Pipe service 重启或重连 | 再次通知就绪，恢复 host 当前状态 |
| 渲染器或场景重建 | 保持最近收到的显示状态 |
| 重复发送同一状态 | 显隐结果不变 |
| 手模关闭期间持续输入骨骼、gaze、pinch | 数据和交互正常，手模保持隐藏 |

## Host 源码入口

- 命令定义：`android/android-ui/modules/aemu-ui-qt/src/android/skin/qt/pico-common.h`
- 发送与服务就绪同步：`android/android-ui/modules/aemu-ui-qt/src/android/skin/qt/pico-ui-command-handle.cpp`，`syncGuestHandModelVisibility()`
- 手模开关入口：`android/android-ui/modules/aemu-ext-pages-pico/experimental/src/android/skin/qt/extended-pages/experimental-page.cpp`，`onSkeletonDisplayComboBoxChanged()`
- 手追踪配置同步：`android/android-ui/modules/aemu-ui-qt/src/android/skin/qt/emulator-qt-window.cpp`，`applyRuntimeHandtrackingState()`
- 帧封装：`android/emu/hardware/src/android/emulation/PicoemuPipe.cpp`
