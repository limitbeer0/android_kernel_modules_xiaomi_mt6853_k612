obj-m += drm_display_helper.o drm_dma_helper.o kfifo_buf.o industrialio-triggered-buffer.o
drm_display_helper-y := drm_display_helper_mod.o drm_dp_dual_mode_helper.o drm_dp_helper.o drm_dp_mst_topology.o drm_dsc_helper.o drm_hdcp_helper.o drm_hdmi_helper.o drm_scdc_helper.o drm_bridge_connector.o drm_hdmi_state_helper.o
drm_dma_helper-y := drm_gem_dma_helper.o drm_fb_dma_helper.o
ccflags-y += -I$(srctree)/drivers/gpu/drm -I$(srctree)/drivers/gpu/drm/display

drm_display_helper-y += drm_hdmi_audio_helper.o drm_hdmi_cec_helper.o drm_hdmi_cec_notifier_helper.o
