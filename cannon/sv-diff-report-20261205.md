# CAMSV deque fail 根因分析：6.12 (isp_6s) vs 4.14 (mt6853) camera_isp.c 对比

<!-- cannon-current-20261226 -->
> **历史检查点 / 2026-12-26：** 以下资料保留原测试的基线和证据，旧 6.12 / 单 boot 等配置不可直接套用到 ACK 6.18.39（v4）现行镜像。新的全局状态见 [当前项目状态 / current status](../STATUS.md) 与 [test261 交接 / handover](ack618/TEST261.md)；旧记录未被重测的硬件结论不自动升级。
<!-- /cannon-current-20261226 -->

对象：cannon / MT6853T，P1 主流正常，CAMSV（AAA PDO/AAO 统计）deque fail，
camsv2_legacy IRQ 在 /proc/interrupts 持续增长（8839 次）但帧不交付。

- 6.12（移植版）：kernel_device_modules-6.12/drivers/misc/mediatek/cameraisp/src/isp_6s/camera_isp.c（12336 行，Makefile 确认实际编译 isp_6s/）
- 4.14（参考版）：MT6853T_xiaomi_custom_kernel/drivers/misc/mediatek/cameraisp/src/mt6853/camera_isp.c（12877 行，Makefile 确认 mt6853/ 目录 + -DDISABLE_SV_TOP0 编译）

## 0. 先排掉的无嫌疑项（都逐行对比过）

| 项目 | 结论 |
|---|---|
| ISP_Irq_CAMSV() handler 主体（4.14 L9847 / 6.12 L9551） | 逻辑完全一致。SV_HW_PASS1_DON_ST / SV_SW_PASS1_DON_ST / SV_SOF_INT_ST 的判断、pstRTBuf[module]->ring_buf[_camsv_imgo_] 标记、wake_up_interruptible(WaitQHeadCamsv[...]) 全部相同。差异只有三处皮毛：timeval→ktime_get_ts64；schedule_work→queue_work(isr_log_wq,...)；log mask ISP_DBG_INT→ISP_DBG_CAMSV_LOG（只影响日志） |
| CAMSV 寄存器宏（两版 inc/cam_regs.h） | 完全一致：CAMSV_REG_INT_STATUS=+0x001C、CAMSV_REG_FBC_IMGO_CTL1=+0x0A00、CAMSV_REG_IMGO_BASE_ADDR=+0x0420、CAMSV_REG_TG_TIME_STAMP=+0x01A0 |
| BASE_HW mmap 枚举（两版 camera_isp.h L35-49 / L43-57） | 一致，CAMSV_2_BASE_HW=0x1A092000 |
| DTS 物理映射 | 4.14 camsv3@1a092000（mt6853.dts L5136）→ handler 2；6.12 camsv2_legacy@1a092000（mt6853.dtsi L4803）→ handler 2。同一块硬件、同一 IRQ type 槽位，一致 |
| G_u4EnableClockCount[cam_idx]==0 早退 | 两版 handler 开头都有同样的检查，不是差异 |
| ISP_CAMSV_Config() 在 6.12 缺失 | 只服务于 #ifndef DISABLE_SV_TOP0 的 stagger 平台，mt6853 在 4.14 里 DISABLE_SV_TOP0 已定义（src/Makefile L41），函数体编译为空，不是本次根因 |
| 4.14 独有的 ion 系列函数（ISP_ion_init 等） | 6.12 走 DMA/iommu，不在 deque 等待路径上 |

## 1. 关键背景：两版的 CAMSV 编号 ABI 不同，6.12 靠 += CAMSV_SHIFT(2) 翻译

- 4.14（DISABLE_SV_TOP0）：
  - inc/camera_isp.h L85：ISP_CAMSV2_IDX = ISP_CAMSV_START_IDX（=10）
  - inc/camera_isp.h L142：ISP_IRQ_TYPE_INT_CAMSV_2_ST = ISP_IRQ_TYPE_INT_CAMSV_START_ST（=10）
  - → 老用户态（HAL 未变）对物理 0x1a092000 这颗 CAMSV 发送的 module/type 值是 10。
- 6.12（isp_6s，固定枚举）：
  - inc/camera_isp.h L70-78：ISP_CAMSV0_IDX = ISP_CAMSV_START_IDX(=10)，物理 0x1a092000 挂在 ISP_CAMSV2_IDX(=12)
  - inc/camera_isp.h L123-127：CAMSV_2_ST = CAMSV_START_ST(=10)+2，handler ISP_Irq_CAMSV_2（L9516）用 type 12
  - → 内核在部分 ioctl 入口做 dev_node += CAMSV_SHIFT(2)（L736 定义）把老 ABI 值 10 翻译成内部 12：
    - ISP_FLUSH_IRQ L3570
    - ISP_WaitIrq L3694（deque 的等待在这里被正确翻译）
    - ISP_GET_DROP_FRAME L4477、int/err info L4553/4577、irq userkey L4607/4704、
      ISP_POWER_CTRL L4861、DBG_File L5118、timestamp L5377、PM_QOS L5398、isp pwr L5816
  - IRQ handler/唤醒侧固定用 12：pstRTBuf[12]、WaitQHeadCamsv[12-10=2]。翻译过的等待能对上。

即：只要某条 ioctl 忘了 +2，用户态的老值就会落到错误的内核槽位。下面两个就是忘掉的。

## 2. Top 3 差异（按可能性排序）

### #1（最可能，直接命中症状）：ISP_BUFFER_CTRL（enque/deque 环形缓冲）没有做 CAMSV_SHIFT

- 6.12：camera_isp.c L4835-4846 `case ISP_BUFFER_CTRL:` 直接 copy_from_user 后调 ISP_Buf_CTRL_FUNC(&rt_buf_ctrl)（L3312），全程未对 rt_buf_ctrl->module 做 +2；compat 路径 L6035 COMPAT_ISP_BUFFER_CTRL 同样没有。
- 4.14：L4973/L3328 同样不做 shift——但 4.14 不需要，因为它的枚举本身就是老 ABI。
- 后果链：
  1. 用户态对这颗 CAMSV 用值 10 做 enque → buffer 登记进 pstRTBuf[10]；
  2. 硬件流起来，camsv2_legacy IRQ 进入 handler，type=12 → 更新的是 pstRTBuf[12]->ring_buf[_camsv_imgo_]（6.12 L9677-9683）并 wake WaitQHeadCamsv[2]；
  3. deque 的 WaitIrq（值 10→+2→12）能被 wake（所以 IRQ 计数一直涨、没有超时崩溃），但 deque 取帧走的还是 ISP_BUFFER_CTRL 读 pstRTBuf[10]——这个槽位永远不会被 handler 更新，frame_cnt/bWaitBufRead 不动 → 用户态报 TG_Camsv_12 port_0 deque fail。
  - 注意所有 18 个 type 的 pstRTBuf[j] 在驱动 init 都有分配（6.12 L7841-7904），所以 handler 不会解引用 NULL、不会 KE，症状就只是"静默丢帧"。
- 修复（6.12 camera_isp.c）：

```c
case ISP_BUFFER_CTRL: {
    struct ISP_BUFFER_CTRL_STRUCT rt_buf_ctrl;

    if (copy_from_user(&rt_buf_ctrl, (void __user *)Param,
               sizeof(struct ISP_BUFFER_CTRL_STRUCT)) == 0) {
        if (IS_CAMSV_TOP0_NOT_AVAILABLE(g_platform_id) &&
            rt_buf_ctrl.module >= ISP_IRQ_TYPE_INT_CAMSV_START_ST &&
            rt_buf_ctrl.module <= ISP_IRQ_TYPE_INT_CAMSV_END_ST)
            rt_buf_ctrl.module += CAMSV_SHIFT;   /* 与 WaitIrq/PowerCtrl 对齐 */
        Ret = ISP_Buf_CTRL_FUNC(&rt_buf_ctrl);
        ...
```
  ISP_ioctl_compat 的 COMPAT_ISP_BUFFER_CTRL（L6035）同步加同样的翻译；若 ISP_Buf_CTRL_FUNC 有 copy_to_user 回写 module 的路径，回写前再减回去。

### #2：ISP_ReadReg / ISP_WriteRegToHw 也没做 CAMSV_SHIFT

- 6.12 L2998 ISP_ReadReg、L3130 ISP_WriteRegToHw：switch (pReg->module) 直接映射到 ISP_CAMSV0_BASE..ISP_CAMSV7_BASE（L3046+ / L3158+），clock 检查用 G_u4EnableClockCount[pReg->module]（L3082/L3188），没有 +2。
- 4.14 L2999/L3139：同样不做 shift，但枚举自洽。
- 后果：用户态用老值 10 经 ioctl 读写 CAMSV 寄存器时，6.12 会解析到 ISP_CAMSV0_BASE = isp_devs[10].regs——而 mt6853.dtsi 里没有 camsv0_legacy/camsv1_legacy 节点（只有 camsv2~7_legacy，L4803-4858），isp_devs[10].regs == NULL、G_u4EnableClockCount[10]==0 → 返回 hw module is off(10) / EFAULT。
- 热路径寄存器（TG/DMA/FBC 配置）用户态多半走 ISP_mmap（物理 pfn，L6503-6522），不受影响，所以 TG 还能流起来；但走 ioctl 的少量寄存器操作会失败。验证：`dmesg | grep "hw module is off"`。
- 修复：在 ISP_ReadReg/ISP_WriteRegToHw 入口对 pReg->module 做与 #1 相同的 += CAMSV_SHIFT（或在 ioctl 层 ISP_READ_REGISTER / ISP_WRITE_REGISTER 分支统一翻译，compat 两条同样处理）。

### #3（次要/需实测排除）：CAMSV 的 IOVA/DMA mapping 语义变化

- 4.14 camsv3@1a092000 节点没有 iommus/dma-ranges，IOMMU port 由 m4u_control_iommu_port(module)（4.14 L2824，CONFIG_MTK_IOMMU_V2）在 clock-on 时按 module 配。
- 6.12 camsv2_legacy 节点带 dma-ranges = <0x2 0x0 0x2 0x0 0x1 0x0>（0x2 前缀的 34-bit IOVA 空间）+ iommus = <&iommu0 M4U_PORT_L13_CAM_CAMSV4>（mt6853.dtsi L4808-4810）。
- 内核 driver 里 enque 不写 CAMSV_REG_IMGO_BASE_ADDR（两版都只有 IRQ dump 读它，6.12 L9707 / 4.14 L10005），基址由用户态经 mmap 的寄存器直写。若 HAL 传下来的 buffer 地址是老 m4u 空间的 MVA，而 6.12 的 iommu 域/port（CAMSV4 port）没按老 MVA 建立映射，DMA 取数失败 → 只有 SOF、没有 SV_HW_PASS1_DON_ST → deque 等不到 DON。这与"IRQ 在进但帧不交付"同样吻合，但前提是 #1 修完仍不复现才升级为主因。
- 实测手段：fail 时 dump CAMSV_REG_FBC_IMGO_CTL1/CTL2（0x0A00/0x0A04）看 FBC_CNT 是否增长、CAMSV_REG_IMGO_BASE_ADDR（0x0420）与 HAL buffer IOVA 是否同空间；同时确认 M4U_PORT_L13_CAM_CAMSV4 在 6.12 iommu port 表里与 4.14 给这颗 CAMSV 配的 port 一致（4.14 老值 module=10 vs 6.12 module=12，m4u_control_iommu_port 的查表输入就差 2，需要顺带核对）。

## 3. 验证手段（内核里现成的钩子）

- 6.12 已内置 bring-up trace：ISP_WaitIrq L3673-3678 `CANNON_WAIT: StType=... Sts=... Timeout=... comm=...`（atomic_t cannon_waitirq_trace，前 300 次）。看 StType 是 10 还是 12 即可确认用户态 ABI，以及等待是否落在 12。
- `dmesg | grep -E "hw module is off|camsv node idx shift|RUNTIME_ISP_CAMSV_START"` 验证 #2 和 runtime shift 探测（L7178-7184，默认 L7813-7814 设为 CAMSV_2_ST/CAMSV2_IDX）。

## 4. 结论

6.12 移植用 isp_6s 的固定 CAMSV 枚举 + CAMSV_SHIFT(2) 在 ioctl 边界翻译老 ABI，但翻译只覆盖了一半入口。ISP_BUFFER_CTRL（enque/deque 的 ring_buf 路径）和 ISP_ReadReg/ISP_WriteRegToHw 漏了 +2：handler 把帧标记进 pstRTBuf[12]，deque 却去读 pstRTBuf[10]，IRQ 计数自然一直涨、帧永远拿不到。按 #1/#2 给出的补丁把这两处加上 shift，即可对齐；若修后仍无 DON，再按 #3 排 IOVA。
