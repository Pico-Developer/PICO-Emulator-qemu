# 音频与语言探针

所有探针都通过 `run_probe`，并要求 `uiControlEnabled=true`，包括 `status` 和语言 sample。执行前读取运行时能力 descriptor。一次只运行一个探针编排，避免多个 Agent 共享 UI 或采集资源。

## PCM 输出统计

开始采集：

```json
{"op":"run_probe","capability":"audio_output_metrics_v1","action":"start","maxDurationMs":5000}
```

`maxDurationMs` 为整数，范围 100..30000 ms，默认 5000；这是采集自动停止期限，不是网络等待时长。start 立即返回，并通过 Host AudioCaptureEngine 在后台统计 48 kHz、16-bit、双声道、S16LE PCM，不生成 WAV 或音频下载路径。

采样期间播放任务指定的 Guest 测试音源，按实际测试时间窗口查询：

```json
{"op":"run_probe","capability":"audio_output_metrics_v1","action":"status"}
```

最后读取并消费结果：

```json
{"op":"run_probe","capability":"audio_output_metrics_v1","action":"stop"}
```

| 状态 | 行为 |
| --- | --- |
| 未开始采集 | status 返回 running=false、available=false、timedOut=false |
| 正在采集 | 再次 start 返回 already active |
| 自动超时 | 停止采集但保留统计，可 status 或 stop 读取，timedOut=true |
| 显式 stop 成功 | 返回最终统计并清除本次结果 |
| 没有结果时 stop | 返回 not started |
| 自动超时后再次 start | 开始新采集，并丢弃上一次保留的统计 |

status 是非消费查询，stop 是消费操作。如果 stop 响应丢失，不重复 stop 来恢复结果；返回的最终统计可能已不可恢复。

| 指标 | 含义 |
| --- | --- |
| format | sampleRate=48000、bits=16、channels=2、encoding=s16le |
| bytes、frames | 捕获字节数及完整立体声帧数 |
| capturedDurationMs | `frames / 48000 * 1000`，不是经过的墙钟时间 |
| rmsLeft、rmsRight | 按 32768 归一化后的 RMS |
| peakLeft、peakRight | 归一化绝对峰值 |
| leftRightDb | `20 * log10((rmsLeft+1e-12)/(rmsRight+1e-12))` |
| channelCorrelation | 去均值相关系数；样本不足或方差近零时为 0 |
| clippingRatio | 到达 S16 正负端点的采样数占左右声道总采样数的比例 |
| silent | 两侧 RMS 都低于 0.001 |
| running、timedOut | 采集状态及是否被自动期限停止 |

先检查 frames 和 capturedDurationMs。没有捕获数据时 RMS 也为零，不能把“没有样本”直接解释为“Guest 正在输出静音”。非零 RMS 只表明捕获路径存在信号，不能单凭声道差或相关系数证明空间化、方位正确或宿主扬声器实际出声。

## Guest 音频配置 ACK

先打开 debugging 面板，通过 `get_widget` 查询 `audioCheckBox`（scope `pageDebugging`），必要时用 `set_checked` 应用任务要求的配置。然后发起 sample：

```json
{"op":"run_probe","capability":"guest_audio_config_ack_v1","action":"sample","expected":true}
```

expected 必须是布尔值，并且发起时 UI checkbox 已反映该值。服务端会在阻断信号期间把 checkbox 临时翻成哨兵值，向 Guest 请求最新系统配置，最多等待约 3 秒，确认新回包把 UI 恢复为 expected。因此此探针会临时改变 Host UI 状态，不是纯读取；同一时间不要操作音频 checkbox。

客户端单次超时应大于探针等待时间，默认 5 秒通常可覆盖服务端 3 秒等待及通信余量。成功结果：

```json
{"requested":true,"effective":true,"acknowledged":true,"scope":"guest_config_ack","renderingVerified":false}
```

这表明 Guest 配置回包确认，与声音实际播放、渲染效果或空间音频算法正确性不同。失败时根据服务端错误区分 UI 未匹配、对象未创建及 Guest 未确认；不要把 UI 的 checked 值当作 ACK。

## 语言

```json
{"op":"run_probe","capability":"language_state_v1","action":"sample"}
```

成功返回 `locale` 和 `stableLabel`。能力支持取决于当前语言状态是否可用。只需要查看语言且 UI 门禁未开启时，可读取 `get_state.data.language`；不要把 probe 门禁误报为语言能力不存在。

## 结果报告

记录 capability、采集参数和实际测量窗口，并分别报告：是否获得样本、PCM 指标、Guest 配置 ACK、额外的听音或业务断言。Test Server 不提供 `spatial_audio_state_v1`；不得补造其结果。
