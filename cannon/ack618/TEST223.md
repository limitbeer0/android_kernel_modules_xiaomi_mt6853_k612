# Cannon test223 RF diagnostics

<!-- cannon-current-20261226 -->
> **Checkpoint context (2026-12-26):** The results below belong to this test or subsystem; do not treat them as current full-image validation. Cannon now uses header v4 with a verified test260 base and an unfinished test261 charging experiment. See [当前项目状态 / current status](../../STATUS.md) and [test261 交接 / handover](TEST261.md).
<!-- /cannon-current-20261226 -->

Use test222 with modules.spmi.load inserted before modules.modem.load
and the MT6315 supply references in dtbo-src. Both MT6315 rails read
825 mV before BROM and at MD release. The probe does not set voltage.

Run tools/rf-sample.sh as root on the phone as soon as adb connects.
Capture stdout on the host and save dmesg separately after 83 s.
Run python3 tools/rf-events.py samples.log kernel.log on the host.
The script assumes the Cannon MT6359P debugfs layout and reads six
monitor registers and GPIO169. Timestamps mark sample starts, not edges.

| test223 run | READY | first low sample | next high sample | exception |
| --- | ---: | ---: | ---: | ---: |
| normal | 55.466 | 56.590 | 57.240 | 62.189 |
| RIL paused from 55.91 to 68.01 | 55.018 | 56.240 | 56.550 | 61.612 |

Times are seconds since boot. VFE28, VRF18 and VRFCK changed together.
VRF12, VA09, VBBCK and GPIO169 did not change in these samples.
Both runs reported digrf_mipi.c with parameter 0x80. The pause began
after RIL startup. Early commands and normal RF clock gating remain
possible. Neither run establishes a causal link to the supply changes.
