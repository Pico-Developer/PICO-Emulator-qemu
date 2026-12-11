# 手型与动作编排方法

手部计划由姿态、整体变换、视口锚点、gesture和时间点组成。各项参数由任务规格或校准数据决定。以下方法适用于自定义手部输入，不预设应用对象、交互目标或动作阶段。

## 手型与语义

内置模板适合只要求 open/pinch/release 语义的任务。需要控制具体关节时，提供完整OpenXR 26关节的位置与朝向，或引用文件内定义的poseId。自定义左手需单独提供，服务端不会自动镜像。

自定义关节的位置共用锚点坐标系，朝向也不做父子累乘。只改rotation不会改变关节位置链；只改position也不会自动求出匹配朝向。构造手型时应同时处理二者，保持骨链连续和关节间的几何关系。对自然度有要求时，使用经过相应验证的手型数据，并单独验证显示效果。

`gesture`控制按压语义，自定义骨架控制几何形态。二者分别编排：发送pinch不自动使自定义关节闭合，两个指尖接近也不自动触发pinch。open可取消按压并保留手，release用于结束该手的跟踪生命周期。

## 姿态复用与整体变换

把重复使用的手型存入poses，逐帧引用poseId。仅改变整手位姿时，优先使用rootTransform，避免重复手写26组位置与朝向。

对局部关节位置p、参考关节位置c、整体旋转R和位移t：

```text
p′ = c + R × (p − c) + t
q′ = R × q
```

位置和朝向同时变换后，再进入锚点/HMD换算。pivot根据任务选择，同一轨道保持一致；省略某帧的rootTransform表示该帧使用默认值，不继承前一帧。

较大姿态差异下，关节位置线性插值可能改变中间骨长。需要固定骨长时，检查能力并显式声明skeletonConstraint，提供同手别、非退化的参考姿态。该约束只控制骨长，不保证运动学、应用识别或显示自然度。

## 控制点对齐

先确认应用采用哪个关节、关节组合、射线或偏移点进行交互。锚点只是坐标转换的参考，不能直接代替应用控制点。

设任务目标换算到锚点局部空间后为u，手型控制点为p₀，则整体位移应为：

```text
t = u − (c + R × (p₀ − c))
```

目标若来自世界坐标或HMD坐标，应先按 [hand-workflow.md](hand-workflow.md) 的坐标规则转换。应用碰撞体半径、交互点偏移和识别阈值由应用定义，不能从示例关节或截图推断。

使用project_hand_pose核对变换后的控制点。多次预览比较时复用同一context，并检查执行前的HMD与视口是否变化。extraPoints可表达附加几何点，但不会创建应用对象或碰撞。

## 时序与多轨道

姿态、锚点和整体变换按相应插值规则变化，gesture在关键帧边界切换。按任务区分连续运动和语义事件；保持时间、速度、重复次数及误差要求由任务或应用契约提供。

双手各自声明完整轨道，使用同一动作时间轴。需要协调时，在同一sequence或timeline中提交；不以两个独立单手动作代替同步要求。两手可以具有不同手型、路径、时序和结束时刻，不默认对称或同时pinch。每条轨道均须最终release。

预览样本应覆盖任务中的关键变化和运动极值。dry-run检查仅描述计划质量；需要的应用条件和实际结果按 [hand-workflow.md](hand-workflow.md) 单独核对。

## 最小协议示例

以下文件用于学习字段组合，可独立进行离线校验；数值是协议示意数据，不是应用校准值或推荐动作参数。修改时应同时替换姿态、目标、时序和验证条件，不能只改标题后用于应用验收。用法见 [hand-plan-replay.md](hand-plan-replay.md)。

| 示例 | 演示能力 |
| --- | --- |
| [hand-template.plan.json](hand-template.plan.json) | 内置手型、归一化锚点与显式release |
| [hand-pose-transform.plan.json](hand-pose-transform.plan.json) | 文件内完整26关节、poseId复用、整体位移和旋转 |
| [hand-multi-track.plan.json](hand-multi-track.plan.json) | 同一时间轴上的两条独立手轨道 |

完整关节示例沿用本包 [joint-sequence.json](joint-sequence.json) 的协议示意骨架，关节朝向统一为identity。它用于说明数据结构，未提供自然手型或应用接触的保证。需要眼手同步时，参考 [gaze-hand-sequence.json](gaze-hand-sequence.json) 和 [gaze-follow-hand-sequence.json](gaze-follow-hand-sequence.json)，不要向timeline文件添加不支持的gaze字段。
