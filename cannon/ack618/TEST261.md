# Cannon ACK 6.18.39 — test261 交接（2026-12-26）

## 1. 基线与已验证项目

- 设备：Redmi Note 9 5G / Cannon / MT6853T。
- 官方 release: `6.18.39-android17-6-g17b650a4e41b-ab17093686-4k`，tag `android17-6.18-2026-12_r1`，build 17093686。使用官方 Android Clang r596125 (22.0.2) 和配套 KMI。
- 当前完整验证的镜像基线是 test260：boot Header v4（官方 Image，空 ramdisk），vendor_boot v4（通用 ramdisk、vendor ramdisk、现有 KernelSU、KO 与固件），独立 DTBO，无单独 init_boot。test218 的单 boot 是历史布局。
- test258 (`1c1af20`)：修复 MT6359P PTIM 双值 IIO 读取及普通重启 SOC 恢复。PTIM 实测 3805 mV；重启后恢复 PMIC 的 54%，MIUI 一致，140 模块正常加载。
- test259 (`fae0faa`)：9 V/1.5 A 固定 PD，实测 8.82 V、输入平均 8.00 W；265.5 s 内净充入 103.3 mAh，43%→45%。普通重启保留 45%，回插电脑恢复 500 mA。
- test260 (`b54f110`)：三次 9 V PD 协商成功，MIUI 快充显示、拔线恢复放电和回插电脑普通 USB 均验证；首次显示约 2 秒。

## 2. test261 已完成 / 未完成的分界

| 项目 | 状态 |
| --- | --- |
| 实验 overlay | 仅把 9 V PDO 从 1.5 A 调为 2 A；完成编译、合并校验；用户确认已刷入，实机 DT 读回 `04 01 90 96 00 02 d0 c8`。 |
| 充电策略候选 | 编译并临时插入 `cannon_bc12.ko`，独立的输入电流和电池侧限制；按实测电压、PD 合同和温度分级控制。不是实际 2 A / 18 W 的实测证据。 |
| MIUI 候选 | 编译并临时插入 `cannon_micharge.ko`，将固定 250 ms 的通知等待移除，保持实测 9 V 条件。 |
| 最后 ADB 记录 | `sys.boot_completed=1`，熄屏 USB 供电；电池 38.2°C，VBUS 4.856250 V，IBUS 0.417500 A，输入状态显示 5 V，不能据此宣称 18 W。 |
| 源码 | 发布目录 HEAD `b54f110`；两份候选 C 源为未提交修改。已刷入的实验 DTBO 不等于发布目录内的标准 1.5 A DTBO。 |
| 发布 | 尚未完成 test261 高压功率实测、持续充电温控回归、正式打包、启动后自动加载验证或提交发布。 |

## 3. 本地产物及证据

工作区：`/home/lei/cannon/gki-6.18.39`。下列是本轮已有产物，路径仅供本机复现/定位，不承诺干净 checkout 可重建：

- `test261/pd18.dtbo` 与 `test261/pd18.dtb`（单 overlay 及合并结果）。
- `C:/Users/Administor/Downloads/cannon-dtbo-ack-pd18/dtbo-src`（实验 overlay 源）。
- `test261/policy/cannon_bc12.ko`：MD5 `c880df1034337e5ab94f1492fd1dfdb4`。
- `test261/mi/cannon_micharge.ko`：MD5 `1b26634c33c26aef0a5ed99f66ac7ce2`。
- `test261/log.sh`：已有采样脚本；存在并不等于已采集一轮 18 W 日志。
- 源码：`publish/cannon/bc12/cannon_bc12.c`、`publish/cannon/micharge/cannon_micharge.c`。

## 4. 续作与验收

原任务在完成临时加载和 USB 5 V / 熄屏检查后因用量上限中断。下一步先基于实际设备状态核对日志、镜像与实验模块版本；确保充电安全限制及原有回退机制保留，由合格的硬件测试确认适配器合同、实测功率和热管理。用现有已验证 test260 作为回退基线。未完成阶段不应标记为稳定版，不应仅凭 PDO 或 MIUI 图标宣称 18 W。QC/PPS、长期电量准确性、跨刷机 SOC 保留、熄屏/休眠和完整硬件回归仍需独立验证。

回到 [项目状态](../../STATUS.md)、[ACK 构建说明](README.md)、[TCPM](../tcpc/README.md)、[BC1.2/PD 策略](../bc12/README.md) 和 [MIUI 指示器](../micharge/README.md)。
