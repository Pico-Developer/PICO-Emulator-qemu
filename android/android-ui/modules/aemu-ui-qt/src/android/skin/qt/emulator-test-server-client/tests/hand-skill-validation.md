# 手部 Skill 验证记录

验证日期：2026-12-03。源码基线：`d3d0214a4f876045c01c6cc2ae28ce910f21faad`。验证对象为 QEMU 工作树中的 `android/android-ui/modules/aemu-ui-qt/src/android/skin/qt/emulator-test-server-client/`，共33个发布文件；源码契约检查使用相邻 Qt 源码目录及其 `hand-input/` 组件。

## 结果

| 检查 | 结果 |
| --- | --- |
| `python3 -B scripts/test_replay_hand_plan.py` | 31项通过 |
| `python3 -B client.py self-test` | 54项通过，未连接模拟器 |
| `python3 -B client.py check-contract` | 通过；核对49个操作（含别名）、30项能力、25个常量、7个场景和8个gaze常量 |
| 三份plan的实际CLI离线校验 | 全部通过 |
| 文档相对链接检查 | 70处引用均存在；不含本记录 |
| Python 3.9语法与JSON检查 | 3个Python文件、12个JSON文件通过；7份完整请求示例通过客户端校验 |
| 既有SDK与协议兼容性 | 21个原有公开方法均保留；原有操作、能力及源码常量元数据未改写 |
| 截图与录屏接口 | 4个SDK方法的AST与基线一致；路径、权限及单次提交行为自测通过 |
| `git diff --check` | 通过 |

回放测试覆盖帧数和UTF-8字节双重分块、跨块时序、poseId引用、内联关节混用、骨长参考手别、pivot一致性、末帧release、运行前能力/模式/互斥检查、dry-run质量门禁，以及按倍率计算等待期限。

客户端自测覆盖HMD读写、位姿边界、按stage等待和停止、手模显示门禁、姿态引用、整体变换、双手定姿、预览、按动作ID停止，以及既有截图、录屏、指针和眼手输入接口。

异常路径覆盖commit响应丢失、actionId缺失、等待超时、动作失败、释放未确认、写日志失败和已有日志保护。未重复提交或盲停最新动作。四项CLI测试使用临时TCP服务，验证真实参考客户端的分帧、完整调用流程及结构化输出；没有连接运行中的模拟器。

## 示例

| 文件 | 手型数 | 关键帧数 | 计划时长 |
| --- | --- | --- | --- |
| `hand-template.plan.json` | 使用内置模板 | 3 | 800 ms |
| `hand-pose-transform.plan.json` | 1 | 4 | 1200 ms |
| `hand-multi-track.plan.json` | 使用内置模板 | 7 | 1000 ms |

完整关节示例的数据与本包既有 `joint-sequence.json` 首帧逐项一致，关节朝向统一为identity。示例分别覆盖内置模板、姿态引用与整体变换、多轨道独立时序；均不绑定应用目标或业务成功条件。表中时长只描述示例文件。

Prompt、入口和工作流按协议能力及任务阶段组织。应用目标、控制点、手型、时序、执行次数、停止条件和判定规则均要求来自任务规格或校准结果；示例数值不作为默认应用参数。

## 范围与未验证项

本记录覆盖客户端分发包的离线校验、临时TCP服务测试及源码契约检查，不覆盖服务端运行时行为验证。回放工具没有应用名称、场景目标或业务判定分支，执行参数由输入计划提供。

未执行QEMU构建，未验证运行中二进制的在线dry-run或真实播放，也未验证新plan在当前应用中的接触、抓取、画面自然度或录像。离线通过不表示应用识别通过；在线执行前仍需校准目标和视角并取得应用证据。

## 本机日志

完整日志保存在本机临时目录 `/var/folders/cp/p4gb524n7wqbmz65p4hzg2r00000gn/T/client-restore-20261203-_w0amfnw/`，可能随系统清理而移除：

- 回放测试：`replay-tests.log`
- 客户端自测：`client-self-test.log`
- 源码契约：`contract.log`
- 示例CLI：`plan-template.log`、`plan-pose.log`、`plan-tracks.log`
- 包完整性、SDK兼容性及文档链接：`package-check.log`
- 补丁格式与变更范围：`final-check.log`
