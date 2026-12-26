# Cannon MT6360 TCPM

The I2C client at 2-004e uses the upstream 6.18 MT6360 PHY initialization
with the existing board interrupt in /tcpc_pd. The ACK tcpci core caches
its alert mask. This bus driver programs it after requesting the IRQ.
Resample after TCPM's initial reset so a cable connected at probe is seen.

Build tcpc and charge-monitor separately with the ACK vendor output:

    for d in tcpc charge-monitor; do
        make -C "$COMMON" O="$OUT" ARCH=arm64 LLVM=1 M="$PWD/cannon/$d" modules
    done

The optional monitor reads the MT6360 ADC and counts HVDCP events.
Its contract fields are TCPM setpoints, meaningful as PD only after
PS_RDY. Check /sys/kernel/debug/usb/tcpm-2-004e/log for the exchange.
USB Type-C current advertisements alone do not establish a contract.
The monitor never drives D+/D-.

Live test on test258 with the 5 V connector overlay: a Xiaomi USB-A
adapter and matching cable advertised fixed 5 V and 9 V at 3 A each.
The 5 V 1.5 A request reached SNK_READY after Accept and PS_RDY.
Input measured 4.925 V at 1.3325 A. USB host reattachment returned
to SDP at 500 mA. No QC negotiation or higher voltage was tested here.
