# Cannon MIUI charging indicator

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
