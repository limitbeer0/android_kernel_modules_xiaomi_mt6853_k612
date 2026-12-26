# test218 ACK 6.18 实机开机成功（2026-12-12）

<!-- cannon-current-20261226 -->
> **Checkpoint context (2026-12-26):** The results below belong to this test or subsystem; do not treat them as current full-image validation. Cannon now uses header v4 with a verified test260 base and an unfinished test261 charging experiment. See [当前项目状态 / current status](../../STATUS.md) and [test261 交接 / handover](TEST261.md).
<!-- /cannon-current-20261226 -->

官方版本：6.18.39-android17-6-g17b650a4e41b-ab17093686-4k。
官方 Image.gz 未修改；118 个外部模块均通过依赖、CRC、GKI 导入检查。
固件与模块位于 boot ramdisk。仅刷 boot，未改 DTBO/LK/Recovery/vbmeta。
实机 sys.boot_completed=1，SurfaceFlinger/zygote running，bootanim stopped，SELinux Enforcing。
用户明确确认实际界面显示和触摸正常。
真实 ADC 电压补偿 PTIM 未完成的 0 读数后，原生电量算法上报 58%，USB Charging；没有固定电量覆盖。
userdata F2FS 正常挂载，fscrypt 兼容模块生效。
原始日志保留在本地 cannon-gki/test218/live/，未随源码发布。导出补丁曾通过 git apply --check；本分支直接保存对应源码及配置。
未验证：熄屏唤醒与全部硬件功能回归；电量算法长期准确性；标准 GKI 之外的 fscrypt 内部 kprobe 仍有跨版本兼容风险。
系统截图命令曾超时，因此显示成功依据用户实机确认，非截图推断。

boot SHA256: fe941a5fd1e8ca6eabb8a3041ea8ad356bc1f404a063eb3a599fc9142e14b5c8

Final live capture was deliberately stopped by host after successful boot confirmation; adb client termination statuses are not device crashes. Logs: dmesg 2936782 bytes, logcat 26589260 bytes.
