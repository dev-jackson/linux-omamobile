// SPDX-License-Identifier: GPL-2.0-only
/*
 * Visionox VTDR6115 display controller on the Tianma 6.67" 1080x2400 AMOLED of
 * the Motorola Edge 50 Fusion. The sequences and timings are those of the
 * phone's stock device tree; the structure follows panel-visionox-vtdr6130.c,
 * Copyright (c) 2023, Linaro Limited.
 */

#include <linux/backlight.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/regulator/consumer.h>

#include <drm/display/drm_dsc.h>
#include <drm/display/drm_dsc_helper.h>
#include <drm/drm_mipi_dsi.h>
#include <drm/drm_modes.h>
#include <drm/drm_panel.h>
#include <drm/drm_probe_helper.h>

#include <video/mipi_display.h>

/* The part of the PPS that the panel's register holds */
#define VTDR6115_PPS_SIZE	94

struct vtdr6115 {
	struct drm_panel panel;
	struct drm_dsc_config dsc;
	struct mipi_dsi_device *dsi;
	struct gpio_desc *reset_gpio;
	struct regulator_bulk_data *supplies;
};

static const struct regulator_bulk_data vtdr6115_supplies[] = {
	{ .supply = "vddio" },
	{ .supply = "vci" },
	{ .supply = "dvdd" },
};

static inline struct vtdr6115 *to_vtdr6115(struct drm_panel *panel)
{
	return container_of(panel, struct vtdr6115, panel);
}

static void vtdr6115_reset(struct vtdr6115 *ctx)
{
	gpiod_set_value_cansleep(ctx->reset_gpio, 0);
	usleep_range(2000, 3000);
	gpiod_set_value_cansleep(ctx->reset_gpio, 1);
	usleep_range(5000, 6000);
	gpiod_set_value_cansleep(ctx->reset_gpio, 0);
	msleep(20);
}

static int vtdr6115_on(struct vtdr6115 *ctx)
{
	struct mipi_dsi_multi_context dsi_ctx = { .dsi = ctx->dsi };
	struct drm_dsc_picture_parameter_set pps;
	u8 cmd[1 + VTDR6115_PPS_SIZE] = { 0x70 };

	/*
	 * The panel takes the PPS through a register of its own. Pack it from the
	 * configuration that the DSI host has filled in, so that both ends agree:
	 * the vendor's fixed one has another range_max_qp for the first range.
	 */
	drm_dsc_pps_payload_pack(&pps, &ctx->dsc);
	memcpy(&cmd[1], &pps, VTDR6115_PPS_SIZE);

	ctx->dsi->mode_flags |= MIPI_DSI_MODE_LPM;

	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xf0, 0xaa, 0x10);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xd0, 0x84, 0x24, 0x70, 0x14,
				     0x20, 0x00, 0x39, 0x06, 0x22, 0x0b, 0x00, 0x00, 0x06, 0x32,
				     0x0b, 0x00, 0x00, 0x0b, 0x04, 0x04, 0x22, 0x22);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0x03, 0x01);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0x35, 0x00);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0x53, 0x20);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0x51, 0x00, 0x00);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0x59, 0x09);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0x6f, 0x01);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0x6c, 0x01);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0x6d, 0x00);
	mipi_dsi_dcs_write_buffer_multi(&dsi_ctx, cmd, sizeof(cmd));
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xf0, 0xaa, 0x10);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xb9, 0x01, 0x1b);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xf0, 0xaa, 0x12);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0x65, 0x10);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xd9, 0x2d);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xff, 0x5a, 0x80);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0x65, 0x0e);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xf9, 0xb9);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0x65, 0x0a);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xf9, 0xa8);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xff, 0x5a, 0x81);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0x65, 0x08);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xf6, 0x51, 0x44);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xff, 0x5a, 0x81);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0x65, 0x03);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xf4, 0x03);

	mipi_dsi_dcs_exit_sleep_mode_multi(&dsi_ctx);
	mipi_dsi_msleep(&dsi_ctx, 80);

	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xff, 0x5a, 0x81);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xf3, 0x08);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xff, 0x5a, 0x00);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xf0, 0xaa, 0x00);

	mipi_dsi_dcs_set_display_on_multi(&dsi_ctx);

	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xf0, 0xaa, 0x12);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0x65, 0x10);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xd9, 0x0f);

	return dsi_ctx.accum_err;
}

static int vtdr6115_prepare(struct drm_panel *panel)
{
	struct vtdr6115 *ctx = to_vtdr6115(panel);
	int ret;

	ret = regulator_bulk_enable(ARRAY_SIZE(vtdr6115_supplies), ctx->supplies);
	if (ret)
		return ret;

	vtdr6115_reset(ctx);

	ret = vtdr6115_on(ctx);
	if (ret) {
		dev_err(panel->dev, "failed to initialize the panel: %d\n", ret);
		gpiod_set_value_cansleep(ctx->reset_gpio, 1);
		regulator_bulk_disable(ARRAY_SIZE(vtdr6115_supplies), ctx->supplies);
	}

	return ret;
}

static int vtdr6115_disable(struct drm_panel *panel)
{
	struct vtdr6115 *ctx = to_vtdr6115(panel);
	struct mipi_dsi_multi_context dsi_ctx = { .dsi = ctx->dsi };

	ctx->dsi->mode_flags |= MIPI_DSI_MODE_LPM;

	mipi_dsi_dcs_set_display_off_multi(&dsi_ctx);
	mipi_dsi_msleep(&dsi_ctx, 16);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0x6c, 0x02);
	mipi_dsi_msleep(&dsi_ctx, 5);
	mipi_dsi_dcs_enter_sleep_mode_multi(&dsi_ctx);
	mipi_dsi_msleep(&dsi_ctx, 60);

	return dsi_ctx.accum_err;
}

static int vtdr6115_unprepare(struct drm_panel *panel)
{
	struct vtdr6115 *ctx = to_vtdr6115(panel);

	gpiod_set_value_cansleep(ctx->reset_gpio, 1);
	regulator_bulk_disable(ARRAY_SIZE(vtdr6115_supplies), ctx->supplies);

	return 0;
}

/* The stock timing for 120 Hz; 90 and 60 Hz need a command of their own */
static const struct drm_display_mode vtdr6115_mode = {
	.clock = (1080 + 32 + 32 + 32) * (2400 + 528 + 4 + 20) * 120 / 1000,
	.hdisplay = 1080,
	.hsync_start = 1080 + 32,
	.hsync_end = 1080 + 32 + 32,
	.htotal = 1080 + 32 + 32 + 32,
	.vdisplay = 2400,
	.vsync_start = 2400 + 528,
	.vsync_end = 2400 + 528 + 4,
	.vtotal = 2400 + 528 + 4 + 20,
	.width_mm = 69,
	.height_mm = 155,
	.type = DRM_MODE_TYPE_DRIVER | DRM_MODE_TYPE_PREFERRED,
};

static int vtdr6115_get_modes(struct drm_panel *panel,
			      struct drm_connector *connector)
{
	return drm_connector_helper_get_modes_fixed(connector, &vtdr6115_mode);
}

static const struct drm_panel_funcs vtdr6115_panel_funcs = {
	.prepare = vtdr6115_prepare,
	.disable = vtdr6115_disable,
	.unprepare = vtdr6115_unprepare,
	.get_modes = vtdr6115_get_modes,
};

static int vtdr6115_bl_update_status(struct backlight_device *bl)
{
	struct mipi_dsi_device *dsi = bl_get_data(bl);

	return mipi_dsi_dcs_set_display_brightness_large(dsi,
							 backlight_get_brightness(bl));
}

static const struct backlight_ops vtdr6115_bl_ops = {
	.update_status = vtdr6115_bl_update_status,
};

static struct backlight_device *vtdr6115_create_backlight(struct mipi_dsi_device *dsi)
{
	struct device *dev = &dsi->dev;
	const struct backlight_properties props = {
		.type = BACKLIGHT_RAW,
		.brightness = 1757,	/* the stock default level */
		.max_brightness = 4095,
	};

	return devm_backlight_device_register(dev, dev_name(dev), dev, dsi,
					      &vtdr6115_bl_ops, &props);
}

static int vtdr6115_probe(struct mipi_dsi_device *dsi)
{
	struct device *dev = &dsi->dev;
	struct vtdr6115 *ctx;
	int ret;

	ctx = devm_drm_panel_alloc(dev, struct vtdr6115, panel,
				   &vtdr6115_panel_funcs, DRM_MODE_CONNECTOR_DSI);
	if (IS_ERR(ctx))
		return PTR_ERR(ctx);

	ret = devm_regulator_bulk_get_const(dev, ARRAY_SIZE(vtdr6115_supplies),
					    vtdr6115_supplies, &ctx->supplies);
	if (ret)
		return ret;

	/* Leave the panel running until the first prepare */
	ctx->reset_gpio = devm_gpiod_get(dev, "reset", GPIOD_OUT_LOW);
	if (IS_ERR(ctx->reset_gpio))
		return dev_err_probe(dev, PTR_ERR(ctx->reset_gpio),
				     "failed to get the reset GPIO\n");

	ctx->dsi = dsi;
	mipi_dsi_set_drvdata(dsi, ctx);

	ctx->dsc.dsc_version_major = 1;
	ctx->dsc.dsc_version_minor = 1;
	ctx->dsc.slice_height = 12;
	ctx->dsc.slice_width = 540;
	ctx->dsc.slice_count = 2;
	ctx->dsc.bits_per_component = 10;
	ctx->dsc.bits_per_pixel = 8 << 4;
	ctx->dsc.block_pred_enable = true;

	dsi->dsc = &ctx->dsc;
	dsi->lanes = 4;
	dsi->format = MIPI_DSI_FMT_RGB101010;
	dsi->mode_flags = MIPI_DSI_MODE_VIDEO | MIPI_DSI_MODE_NO_EOT_PACKET |
			  MIPI_DSI_CLOCK_NON_CONTINUOUS |
			  MIPI_DSI_MODE_DSC_ALL_SLICES_IN_PKT;
	ctx->panel.prepare_prev_first = true;

	ctx->panel.backlight = vtdr6115_create_backlight(dsi);
	if (IS_ERR(ctx->panel.backlight))
		return dev_err_probe(dev, PTR_ERR(ctx->panel.backlight),
				     "failed to create the backlight\n");

	ret = devm_drm_panel_add(dev, &ctx->panel);
	if (ret)
		return ret;

	return devm_mipi_dsi_attach(dev, dsi);
}

static const struct of_device_id vtdr6115_of_match[] = {
	{ .compatible = "motorola,cusco-tianma-vtdr6115" },
	{ }
};
MODULE_DEVICE_TABLE(of, vtdr6115_of_match);

static struct mipi_dsi_driver vtdr6115_driver = {
	.probe = vtdr6115_probe,
	.driver = {
		.name = "panel-tianma-vtdr6115",
		.of_match_table = vtdr6115_of_match,
	},
};
module_mipi_dsi_driver(vtdr6115_driver);

MODULE_DESCRIPTION("DRM driver for the Tianma VTDR6115 AMOLED DSI panel");
MODULE_LICENSE("GPL");
