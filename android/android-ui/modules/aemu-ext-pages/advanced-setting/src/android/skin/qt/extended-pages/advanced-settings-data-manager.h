/*
 * Copyright (c) 2025 ByteDance Ltd. All rights reserved
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#pragma once

#include <QObject>
#include <QString>

#include "android/skin/qt/pico-common.h"

/**
 * 高级设置数据与业务操作的统一管理类。
 *
 * 该类以进程级单例形式存在，用于解除高级设置业务逻辑对
 * AdvancedSettingsPage 生命周期的依赖。即使高级设置页面尚未创建，
 * PicoUiCommandHandle 也可以先将 ROM 回传的图形参数写入本类；页面创建后
 * 再从本类读取当前状态并完成 UI 回显。
 *
 * 本类负责：
 * 1. 维护“已应用值（applied）”和“待提交值（pending）”两套状态；
 * 2. 维护低、中、高、自定义预设与三个 ROM 图形参数之间的映射；
 * 3. 接收 ROM 返回的 2D 高清、分辨率等级和 MSAA 等级；
 * 4. 读取和写入 AVD.conf、config.ini 中的高级设置；
 * 5. 在用户确认应用后向 ROM 下发图形设置命令；
 * 6. 计算存储空间、内存的可配置范围及修改状态。
 *
 * 本类不负责 QWidget 控件操作、弹窗、页面切换、快照清理和模拟器退出。
 * 所有接口预期在 Qt 主线程中调用。
 */
class AdvancedSettingsDataManager final : public QObject {
    Q_OBJECT

public:
    /**
     * 图形质量预设。
     *
     * 枚举值会直接保存到每个 AVD 的 AVD.conf 中，因此修改枚举值时必须
     * 同时考虑已有配置的兼容性。
     */
    enum class GraphicsPreset {
        SmoothLow = 0,          ///< 流畅（低）：0 / 0 / 0。
        BalancedMedium = 1,     ///< 均衡（中）：0 / 1 / 2。
        HighDefinitionHigh = 2, ///< 高清（高）：1 / 2 / 4。
        Custom = 3,             ///< 自定义：保留用户分别设置的三个参数。
    };

    /**
     * ROM 图形参数集合。
     *
     * 参数值与 Host/Guest 协议保持一致：
     * - highDef2D：0 表示不支持，1 表示支持；
     * - resolution：0/1/2 分别表示 1440/2160/2560 分辨率等级；
     * - msaa：0/2/4 分别表示关闭、2x、4x。
     */
    struct GraphicsSettings {
        /// ROM 侧 2D 高清开关，默认关闭。
        int highDef2D = 0;

        /// ROM 侧分辨率等级，默认使用等级 1（2160x2158）。
        int resolution = 1;

        /// ROM 侧 MSAA 等级，默认使用 4x。
        int msaa = 4;

        /// 判断两组图形参数是否完全相同。
        bool operator==(const GraphicsSettings& other) const {
            return highDef2D == other.highDef2D &&
                   resolution == other.resolution && msaa == other.msaa;
        }

        /// 判断两组图形参数是否至少存在一项不同。
        bool operator!=(const GraphicsSettings& other) const {
            return !(*this == other);
        }
    };

    /**
     * 获取进程内唯一的数据管理实例。
     *
     * 使用函数内静态对象保证首次使用时创建，后续调用返回同一实例。
     */
    static AdvancedSettingsDataManager& instance();

    /**
     * 初始化 Host 侧高级设置数据。
     *
     * 读取 AVD 的存储、内存和预设配置，并计算可配置范围。该函数具有幂等性，
     * 重复调用不会覆盖当前状态。ROM 图形参数可能在本函数调用前或调用后到达。
     */
    void initialize();

    /// 返回本次会话中已经应用或由 ROM 确认的图形参数。
    const GraphicsSettings& appliedGraphics() const;

    /// 返回页面当前编辑中的图形参数，可能尚未写入 ROM。
    const GraphicsSettings& pendingGraphics() const;

    /// 返回已经应用的图形预设。
    GraphicsPreset appliedGraphicsPreset() const;

    /// 返回用户当前选择但可能尚未应用的图形预设。
    GraphicsPreset pendingGraphicsPreset() const;

    /// 返回已应用的数据分区容量，单位 GiB。
    int appliedStorageGiB() const;

    /// 返回用户当前编辑的数据分区容量，单位 GiB。
    int pendingStorageGiB() const;

    /// 返回允许设置的最小数据分区容量，单位 GiB。
    int minStorageGiB() const;

    /// 返回根据 AVD 所在磁盘可用空间计算出的最大容量，单位 GiB。
    int maxStorageGiB() const;

    /// 返回已应用的虚拟机内存大小，单位 GiB。
    int appliedMemoryGiB() const;

    /// 返回用户当前编辑的虚拟机内存大小，单位 GiB。
    int pendingMemoryGiB() const;

    /// 返回允许设置的最小虚拟机内存，单位 GiB。
    int minMemoryGiB() const;

    /// 返回根据宿主机物理内存计算出的最大虚拟机内存，单位 GiB。
    int maxMemoryGiB() const;

    /**
     * 判断是否存在尚未应用的修改。
     *
     * 比较图形参数、图形预设、存储空间和内存的 pending/applied 状态。
     */
    bool hasPendingChanges() const;

    /// 判断数据分区容量是否被用户修改。
    bool storageModified() const;

    /**
     * 判断关闭模拟器时是否需要传递 AVD 名称。
     *
     * 修改数据分区容量后需要使用 AVD 名称执行额外的等待和进程清理流程。
     */
    bool shouldPassAvdNameOnRestartClose() const;

    /**
     * 设置待提交图形预设。
     *
     * 低、中、高预设会同时更新三个 pending 图形参数；选择自定义时允许页面
     * 分别编辑参数。如果已应用预设也是自定义，则恢复已应用的自定义参数。
     */
    void setPendingGraphicsPreset(GraphicsPreset preset);

    /// 设置待提交的 2D 高清开关，并将待提交预设标记为自定义。
    void setPendingHighDef2D(int value);

    /// 设置待提交的分辨率等级，并将待提交预设标记为自定义。
    void setPendingResolution(int value);

    /// 设置待提交的 MSAA 等级，并将待提交预设标记为自定义。
    void setPendingMsaa(int value);

    /// 设置待提交的数据分区容量；传入值会被限制在允许范围内。
    void setPendingStorageGiB(int value);

    /// 设置待提交的虚拟机内存；传入值会被限制在允许范围内。
    void setPendingMemoryGiB(int value);

    /**
     * 接收并保存 ROM 回传的单项图形参数。
     *
     * 由 PicoUiCommandHandle 在解析 SYSTEM_PROP_CONFIG 后调用。三项参数全部
     * 到达后，本类根据实际参数和 AVD.conf 中保存的预设标识计算最终预设，
     * 并同步 applied/pending 状态。
     */
    void updateRomGraphicsProperty(SystemPropType type, int value);

    /// 放弃全部待提交修改，将 pending 状态恢复为 applied 状态。
    void restorePendingChanges();

    /**
     * 仅应用待提交的图形设置，不提交存储和内存修改。
     *
     * @return 三项 ROM 图形参数是否发生变化；返回 true 表示需要重启。
     */
    bool applyPendingGraphicsChanges();

    /**
     * 应用全部待提交修改。
     *
     * 图形参数变化时向 ROM 下发三条设置命令并更新 Host 分辨率配置；存储和
     * 内存变化时写入 AVD config.ini；最后保存预设标识并同步 applied 状态。
     * 快照清理和模拟器退出由调用方负责。
     */
    void applyPendingChanges();

signals:
    /**
     * 数据状态发生变化时发出。
     *
     * 页面收到该信号后重新读取本类状态并刷新控件。信号不携带状态副本，
     * 避免重复维护结构体的 Qt 元类型注册。
     */
    void stateChanged();

private:
    /// 私有构造函数，禁止外部创建实例，只允许通过 instance() 访问。
    AdvancedSettingsDataManager();

    /// 根据三项图形参数匹配低、中、高预设；无法匹配时返回自定义。
    GraphicsPreset presetForGraphics(const GraphicsSettings& settings) const;

    /// 将低、中、高预设转换为对应的三项 ROM 图形参数。
    GraphicsSettings graphicsForPreset(GraphicsPreset preset) const;

    /// 返回当前 AVD 的每 AVD UI 配置文件 AVD.conf 路径。
    QString avdSettingsFilePath() const;

    /// 从 AVD.conf 读取图形预设编号；不存在或非法时返回 -1。
    int loadSavedGraphicsPresetIndex() const;

    /// 将图形预设编号写入当前 AVD 的 AVD.conf。
    void saveGraphicsPresetToAvdConf(GraphicsPreset preset) const;

    /**
     * 综合 ROM 实际参数和 AVD.conf 预设记录，确定当前预设。
     *
     * 保存为自定义时始终保留自定义语义；保存为标准预设但与 ROM 参数不匹配
     * 时降级为自定义，避免 UI 显示与实际参数不一致。
     */
    void reconcileGraphicsPreset();

    /// 读取当前数据分区容量，并根据磁盘空间初始化容量范围。
    void initializeStorage();

    /// 读取当前虚拟机内存，并根据宿主机物理内存初始化内存范围。
    void initializeMemory();

    /// 将待提交的数据分区容量写入 AVD config.ini。
    void saveStorageSpaceToConfigIni();

    /// 将待提交的内存大小写入 AVD config.ini 和运行时硬件配置。
    void saveMemorySpaceToConfigIni();

    /// 将待提交分辨率转换为 LCD 尺寸和 skin，并写入 AVD config.ini。
    void applyResolutionSettings();

    /// 通过 emuqtcommand PicoPipe 向 ROM 发送一条图形设置命令。
    void sendGraphicsCommand(HostCommandType type, int value);

    /// Host 侧基础数据是否已经初始化，用于保证 initialize() 幂等。
    bool mInitialized = false;

    /// 是否已经收到 ROM 回传的 2D 高清参数。
    bool mHasRomHighDef2D = false;

    /// 是否已经收到 ROM 回传的分辨率等级。
    bool mHasRomResolution = false;

    /// 是否已经收到 ROM 回传的 MSAA 等级。
    bool mHasRomMsaa = false;

    /// 修改数据分区后，退出流程是否需要携带 AVD 名称。
    bool mShouldPassAvdNameOnRestartClose = false;

    /// 已应用或由 ROM 确认的图形参数，作为恢复和修改检测的基准。
    GraphicsSettings mAppliedGraphics;

    /// 用户当前编辑中的图形参数。
    GraphicsSettings mPendingGraphics;

    /// 已应用的图形预设。
    GraphicsPreset mAppliedGraphicsPreset = GraphicsPreset::Custom;

    /// 用户当前选择但可能尚未应用的图形预设。
    GraphicsPreset mPendingGraphicsPreset = GraphicsPreset::Custom;

    /// 已应用的数据分区容量，单位 GiB。
    int mAppliedStorageGiB = 0;

    /// 用户当前编辑的数据分区容量，单位 GiB。
    int mPendingStorageGiB = 0;

    /// 数据分区允许设置的最小容量，单位 GiB。
    int mMinStorageGiB = 6;

    /// 数据分区允许设置的最大容量，单位 GiB。
    int mMaxStorageGiB = 6;

    /// 已应用的虚拟机内存大小，单位 GiB。
    int mAppliedMemoryGiB = 0;

    /// 用户当前编辑的虚拟机内存大小，单位 GiB。
    int mPendingMemoryGiB = 0;

    /// 虚拟机内存允许设置的最小值，单位 GiB。
    int mMinMemoryGiB = 6;

    /// 虚拟机内存允许设置的最大值，单位 GiB。
    int mMaxMemoryGiB = 12;
};
