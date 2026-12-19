# Mirror the MediaTek DDK targets for the Cannon external Kbuild.
ccflags-y += -DCCCI_KMODULE_ENABLE -DCANNON_ECCCI_KBUILD
ccflags-y += -I$(src) $(addprefix -I$(src)/,inc hif port fsm udc udc/udc_lib_inc)
ccflags-y += $(addprefix -I$(DEVICE_MODULES_PATH)/drivers/misc/mediatek/, \
	include conn_md/include ccmni scp/include scp/rv memory-amms mdpm pbm slbc)
ccflags-y += -I$(DEVICE_MODULES_PATH)/include -I$(DEVICE_MODULES_PATH)

obj-$(CONFIG_MTK_ECCCI_DRIVER) += ccci_auxadc.o

obj-$(CONFIG_MTK_ECCCI_DRIVER) += ccci_md_all.o
ccci_md_all-y := ccci_bm.o ccci_core.o ccci_modem.o port/ccci_mbrain.o \
	port/ccci_swtp.o port/port_cfg.o port/port_char.o port/port_ctlmsg.o \
	port/port_ipc.o port/port_kernel_interface.o port/port_poller.o port/port_proxy.o \
	port/port_rpc.o port/port_smem.o port/port_sysmsg.o port/port_udc.o \
	udc/udc.o fsm/ap_md_mem.o fsm/ap_md_reg_dump.o fsm/ap_md_reg_dump_gen93.o \
	fsm/ap_md_reg_dump_gen95.o fsm/ap_md_reg_dump_gen97.o fsm/ccci_fsm.o fsm/ccci_fsm_ee.o \
	fsm/ccci_fsm_ioctl.o fsm/ccci_fsm_monitor.o fsm/ccci_fsm_poller.o fsm/ccci_fsm_sys.o \
	fsm/mdee_dumper_v1.o fsm/mdee_dumper_v2.o fsm/mdee_dumper_v3.o fsm/mdee_dumper_v5.o \
	fsm/mdee_dumper_v6.o fsm/md_sys1_platform.o fsm/modem_sys1.o hif/ccci_hif.o

obj-$(CONFIG_MTK_ECCCI_DRIVER) += ccci_ccif.o
ccci_ccif-y := hif/ccci_hif_ccif.o hif/ccci_ringbuf.o

obj-$(CONFIG_MTK_ECCCI_DRIVER) += ccci_cldma.o
ccci_cldma-y := hif/ccci_cldma_plat.o hif/ccci_hif_cldma.o

obj-$(CONFIG_MTK_ECCCI_DRIVER) += ccci_dpmaif.o
ccci_dpmaif-y := hif/ccci_dpmaif_bat.o hif/ccci_dpmaif_com.o hif/ccci_dpmaif_debug.o hif/ccci_dpmaif_drv_com.o \
	hif/ccci_dpmaif_drv_v1.o hif/ccci_dpmaif_drv_v2.o hif/ccci_dpmaif_drv_v3.o hif/ccci_dpmaif_page_pool.o \
	hif/ccci_dpmaif_resv_mem.o hif/ccci_dpmaif_v1_6789.o hif/md_spd_dvfs_fn.o hif/md_spd_dvfs_method.o \
	hif/net_pool.o hif/net_speed.o
