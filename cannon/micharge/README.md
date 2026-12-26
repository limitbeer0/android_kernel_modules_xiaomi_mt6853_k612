# Cannon MIUI charging indicator

<!-- cannon-current-20261226 -->
## Latest status (2026-12-26)

test260 verified the MIUI charging indicator for fixed 9 V PD, restored discharging on cable removal and ordinary USB charging on reconnect. First indication was about 2 seconds. test261 removes the fixed 250 ms notification delay by scheduling the refresh immediately, but still gates the UI report on observed PD and bus voltage; it does not directly program charger registers. Candidate compiled and temporarily loaded; faster UX and higher power have not yet been verified. See [test261 handover](../ack618/TEST261.md) and [status](../../STATUS.md).
<!-- /cannon-current-20261226 -->

Build this external module with the same ACK vendor configuration as
cannon/tcpc. Load after the MT6360 ADC, charger and TCPM modules.
No charger registers or current limits are written by this module.

MIUI reads /sys/class/power_supply/usb/quick_charge_type and listens
for POWER_SUPPLY_QUICK_CHARGE_TYPE in power supply change events.
Report 1 for online fixed 9 V PD only when the bus is measured in
the 9 V window. Report 0 for 5 V, host, detach and unknown states.
This is not a Xiaomi authentication, QC, PPS or wattage claim.

To check detach, compare battery/status, mt6360-chg.1.auto/online,
tcpm-source-psy-2-004e/online and usb/online with dumpsys battery.
When unplugged, all three online values should be zero and Android
status should be 3. A connected USB host can have negative net battery
current while the charger is enabled.
