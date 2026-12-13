# test211 实机结果（2026-12-12）
boot SHA256 1740df16d7bc10e63cd45ac5d6326f93c9136e20ad8ebb1ef5ffde5b6b48c2e7。
官方 Image.gz SHA256 d9b1412348212fd18189e3d58598b8fe8037a6967085347c449653f7608d8620 不变。
官方原始 release：6.12.97-android16-7-gfd16b21e2b97-ab17094856-4k。
只刷 boot，未刷 DTBO/Recovery/LK/vbmeta。

118 模块导入 CRC/许可及提供者检查通过。
GED 在无 GPU OPP supplier 时先返回 -EPROBE_DEFER，完成初始化才发布 /proc/ged。
实测 probe_stage=ready、probe_error=0。
GED 18/22 metadata 区域、读写、共享 fd 生命周期、fd0、非法大小/指针回滚检查全通过。
cannon-fscrypt-legacy 只读计数：首次采集 key_hits=1029、iv_hits=96857；
随后 key_hits=4630、iv_hits=602752。原 DE 文件读取为有效 ABX 二进制 XML。

adb root 已通过标准 debug ramdisk + 同 ROM userdebug policy 生效。
这一轮启动中手动 setenforce 0 后，sys.boot_completed=1，
zygote/SurfaceFlinger=running，bootanim=stopped；
DRM DSI connected/enabled，截图 screen.png 已保存。
用户明确确认：实际显示、触摸、熄屏唤醒都正常。

尚未确认：无需手动 permissive 的全自动冷启动、4.14 对新写入加密文件的交叉读取、
无线/基带及其余硬件完整回归。fscrypt ko 使用内部函数 kprobe，不是稳定 KMI 承诺。
后续用户提供 Nova APK/LKM，已在本镜像上另做 runtime 测试，详见 ../kernelsu-test/RESULT.md。
