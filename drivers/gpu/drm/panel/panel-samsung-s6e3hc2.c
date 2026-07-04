// SPDX-License-Identifier: GPL-2.0-only
/*
 * Samsung AMOLED DSC CMD panel driver for the OnePlus 7 Pro (guacamole).
 *
 * Init sequence extracted from the OnePlus Android kernel (project 18821).
 * DSC params: 2 encoders, 1440x3120, slice 65x720, bpc=8 bpp=8.
 *
 * Based on panel-lg-nt37280-lh568wf3-ed01.c (SM8150 DSC reference).
 */

#include <linux/backlight.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/regulator/consumer.h>

#include <video/mipi_display.h>

#include <drm/display/drm_dsc.h>
#include <drm/display/drm_dsc_helper.h>
#include <drm/drm_mipi_dsi.h>
#include <drm/drm_modes.h>
#include <drm/drm_panel.h>
#include <drm/drm_probe_helper.h>

struct guac_panel {
	struct drm_panel panel;
	struct mipi_dsi_device *dsi;
	struct drm_dsc_config dsc;
	struct regulator_bulk_data *supplies;
	struct gpio_desc *reset_gpio;
};

static const struct regulator_bulk_data guac_panel_supplies[] = {
	{ .supply = "vddio" },
	{ .supply = "vci" },
};

static inline struct guac_panel *to_guac_panel(struct drm_panel *panel)
{
	return container_of(panel, struct guac_panel, panel);
}

/* Reset sequence from Android: GPIO high 8ms, low 1ms, high 5ms */
static void guac_panel_reset(struct guac_panel *ctx)
{
	gpiod_set_value_cansleep(ctx->reset_gpio, 0);
	msleep(8);
	gpiod_set_value_cansleep(ctx->reset_gpio, 1);
	msleep(1);
	gpiod_set_value_cansleep(ctx->reset_gpio, 0);
	msleep(5);
}

static int guac_panel_on(struct guac_panel *ctx)
{
	struct mipi_dsi_multi_context dsi_ctx = { .dsi = ctx->dsi };

	/* Scaler disable (before sleep out, matching Android on-command order) */
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xc3, 0x00);

	/* Sleep Out, wait 10ms for panel stabilisation */
	mipi_dsi_dcs_exit_sleep_mode_multi(&dsi_ctx);
	mipi_dsi_msleep(&dsi_ctx, 10);

	/* TE on (vsync only) */
	mipi_dsi_dcs_set_tear_on_multi(&dsi_ctx, MIPI_DSI_DCS_TEAR_MODE_VBLANK);

	/* CASET/PASET: full-frame 1440x3120 */
	mipi_dsi_dcs_set_column_address_multi(&dsi_ctx, 0, 1439);
	mipi_dsi_dcs_set_page_address_multi(&dsi_ctx, 0, 3119);

	/* TSP sync enable */
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xf0, 0x5a, 0x5a);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xb9,
				     0x01, 0xc0, 0x3c, 0x0b,
				     0x00, 0x00, 0x00, 0x11, 0x03);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xf0, 0xa5, 0xa5);

	/* Fast Discharge setting */
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xf0, 0x5a, 0x5a);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xb0, 0x45);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xb5, 0x48);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xf0, 0xa5, 0xa5);

	/* FFC enable (OSC clock frequency compensation) */
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xf0, 0x5a, 0x5a);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xfc, 0x5a, 0x5a);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xb0, 0x1e);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xc5, 0x09, 0x10, 0xb4, 0x24, 0xfb);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xf0, 0xa5, 0xa5);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xfc, 0xa5, 0xa5);

	/* OSC spread disable */
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xf0, 0x5a, 0x5a);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xfc, 0x5a, 0x5a);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xb0, 0x37);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xc5, 0x04, 0xff, 0x00, 0x01, 0x64);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xf0, 0xa5, 0xa5);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xfc, 0xa5, 0xa5);

	/* Dither IP enable */
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xfc, 0x5a, 0x5a);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xb0, 0x86);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xeb, 0x01);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xfc, 0xa5, 0xa5);

	/* Dimming and brightness control — 60 Hz mode */
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xf0, 0x5a, 0x5a);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xb0, 0x05);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xb1, 0x01); /* 1-frame dimming */
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xb0, 0x02);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xb5, 0xd3); /* ELVSS DIM ON */
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0x53, 0x20); /* 60 Hz */
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xf0, 0xa5, 0xa5);

	mipi_dsi_dcs_set_display_on_multi(&dsi_ctx);

	return dsi_ctx.accum_err;
}

static int guac_panel_off(struct guac_panel *ctx)
{
	struct mipi_dsi_multi_context dsi_ctx = { .dsi = ctx->dsi };

	mipi_dsi_dcs_set_display_off_multi(&dsi_ctx);
	mipi_dsi_msleep(&dsi_ctx, 10);
	mipi_dsi_dcs_enter_sleep_mode_multi(&dsi_ctx);
	mipi_dsi_msleep(&dsi_ctx, 120);

	return dsi_ctx.accum_err;
}

static int guac_panel_prepare(struct drm_panel *panel)
{
	struct guac_panel *ctx = to_guac_panel(panel);
	struct device *dev = &ctx->dsi->dev;
	struct drm_dsc_picture_parameter_set pps;
	int ret;

	ret = regulator_bulk_enable(ARRAY_SIZE(guac_panel_supplies), ctx->supplies);
	if (ret < 0) {
		dev_err(dev, "failed to enable regulators: %d\n", ret);
		return ret;
	}

	guac_panel_reset(ctx);

	ret = guac_panel_on(ctx);
	if (ret < 0) {
		dev_err(dev, "failed to initialize panel: %d\n", ret);
		gpiod_set_value_cansleep(ctx->reset_gpio, 1);
		regulator_bulk_disable(ARRAY_SIZE(guac_panel_supplies), ctx->supplies);
		return ret;
	}

	drm_dsc_pps_payload_pack(&pps, &ctx->dsc);

	ret = mipi_dsi_picture_parameter_set(ctx->dsi, &pps);
	if (ret < 0) {
		dev_err(panel->dev, "failed to transmit PPS: %d\n", ret);
		return ret;
	}

	ret = mipi_dsi_compression_mode(ctx->dsi, true);
	if (ret < 0) {
		dev_err(dev, "failed to enable compression mode: %d\n", ret);
		return ret;
	}

	msleep(28);

	return 0;
}

static int guac_panel_unprepare(struct drm_panel *panel)
{
	struct guac_panel *ctx = to_guac_panel(panel);
	struct device *dev = &ctx->dsi->dev;
	int ret;

	ret = guac_panel_off(ctx);
	if (ret < 0)
		dev_err(dev, "failed to un-initialize panel: %d\n", ret);

	gpiod_set_value_cansleep(ctx->reset_gpio, 1);
	regulator_bulk_disable(ARRAY_SIZE(guac_panel_supplies), ctx->supplies);

	return 0;
}

/*
 * Timings from Android panel dtsi (timing@0, 60 fps):
 *   HFP=16 HBP=8 HSW=8   VFP=400 VBP=1156 VSW=28
 * DSI clock: 1100 MHz (byte clock)
 */
static const struct drm_display_mode guac_panel_60hz_mode = {
	.clock		= (1440 + 16 + 8 + 8) * (3120 + 400 + 28 + 1156) * 60 / 1000,
	.hdisplay	= 1440,
	.hsync_start	= 1440 + 16,
	.hsync_end	= 1440 + 16 + 8,
	.htotal		= 1440 + 16 + 8 + 8,
	.vdisplay	= 3120,
	.vsync_start	= 3120 + 400,
	.vsync_end	= 3120 + 400 + 28,
	.vtotal		= 3120 + 400 + 28 + 1156,
	.width_mm	= 74,
	.height_mm	= 162,
	.type		= DRM_MODE_TYPE_DRIVER,
};

static int guac_panel_get_modes(struct drm_panel *panel,
				struct drm_connector *connector)
{
	struct drm_display_mode *mode;

	mode = drm_mode_duplicate(connector->dev, &guac_panel_60hz_mode);
	if (!mode)
		return -ENOMEM;
	drm_mode_probed_add(connector, mode);

	connector->display_info.width_mm = guac_panel_60hz_mode.width_mm;
	connector->display_info.height_mm = guac_panel_60hz_mode.height_mm;

	return 1;
}

static const struct drm_panel_funcs guac_panel_funcs = {
	.prepare	= guac_panel_prepare,
	.unprepare	= guac_panel_unprepare,
	.get_modes	= guac_panel_get_modes,
};

static int guac_panel_bl_update_status(struct backlight_device *bl)
{
	struct mipi_dsi_device *dsi = bl_get_data(bl);
	u16 brightness = backlight_get_brightness(bl);
	int ret;

	dsi->mode_flags &= ~MIPI_DSI_MODE_LPM;
	ret = mipi_dsi_dcs_set_display_brightness_large(dsi, brightness);
	dsi->mode_flags |= MIPI_DSI_MODE_LPM;

	return ret;
}

static const struct backlight_ops guac_panel_bl_ops = {
	.update_status = guac_panel_bl_update_status,
};

static int guac_panel_probe(struct mipi_dsi_device *dsi)
{
	struct device *dev = &dsi->dev;
	struct guac_panel *ctx;
	int ret;

	ctx = devm_kzalloc(dev, sizeof(*ctx), GFP_KERNEL);
	if (!ctx)
		return -ENOMEM;

	ret = devm_regulator_bulk_get_const(dev, ARRAY_SIZE(guac_panel_supplies),
					    guac_panel_supplies, &ctx->supplies);
	if (ret < 0)
		return ret;

	ctx->reset_gpio = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(ctx->reset_gpio))
		return dev_err_probe(dev, PTR_ERR(ctx->reset_gpio),
				     "failed to get reset-gpios\n");

	ctx->dsi = dsi;
	mipi_dsi_set_drvdata(dsi, ctx);

	dsi->lanes = 4;
	dsi->format = MIPI_DSI_FMT_RGB888;
	dsi->mode_flags = MIPI_DSI_MODE_NO_EOT_PACKET |
			  MIPI_DSI_CLOCK_NON_CONTINUOUS | MIPI_DSI_MODE_LPM;

	drm_panel_init(&ctx->panel, dev, &guac_panel_funcs, DRM_MODE_CONNECTOR_DSI);
	ctx->panel.prepare_prev_first = true;

	ctx->panel.backlight = devm_backlight_device_register(
		dev, dev_name(dev), dev, dsi, &guac_panel_bl_ops,
		&(const struct backlight_properties){
			.type		= BACKLIGHT_RAW,
			.brightness	= 2047,
			.max_brightness	= 4095,
		});
	if (IS_ERR(ctx->panel.backlight))
		return dev_err_probe(dev, PTR_ERR(ctx->panel.backlight),
				     "failed to create backlight\n");

	drm_panel_add(&ctx->panel);

	/* DSC 1.0, 2 slices of 720x65, bpc=8 bpp=8 */
	dsi->dsc = &ctx->dsc;
	ctx->dsc.dsc_version_major = 1;
	ctx->dsc.dsc_version_minor = 0;
	ctx->dsc.slice_height = 65;
	ctx->dsc.slice_width = 720;
	WARN_ON(1440 % ctx->dsc.slice_width);
	ctx->dsc.slice_count = 1440 / ctx->dsc.slice_width;
	ctx->dsc.bits_per_component = 8;
	ctx->dsc.bits_per_pixel = 8 << 4; /* 4 fractional bits */
	ctx->dsc.block_pred_enable = true;

	ret = mipi_dsi_attach(dsi);
	if (ret < 0) {
		drm_panel_remove(&ctx->panel);
		return dev_err_probe(dev, ret, "failed to attach to DSI host\n");
	}

	return 0;
}

static void guac_panel_remove(struct mipi_dsi_device *dsi)
{
	struct guac_panel *ctx = mipi_dsi_get_drvdata(dsi);
	int ret;

	ret = mipi_dsi_detach(dsi);
	if (ret < 0)
		dev_err(&dsi->dev, "failed to detach from DSI host: %d\n", ret);

	drm_panel_remove(&ctx->panel);
}

static const struct of_device_id guac_panel_of_match[] = {
	{ .compatible = "oneplus,guacamole-samsung-dsc" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, guac_panel_of_match);

static struct mipi_dsi_driver guac_panel_driver = {
	.probe = guac_panel_probe,
	.remove = guac_panel_remove,
	.driver = {
		.name = "panel-samsung-oneplus7pro-dsc",
		.of_match_table = guac_panel_of_match,
	},
};
module_mipi_dsi_driver(guac_panel_driver);

MODULE_AUTHOR("OnePlus 7 Pro postmarketOS port contributors");
MODULE_DESCRIPTION("Samsung AMOLED DSC CMD panel for OnePlus 7 Pro");
MODULE_LICENSE("GPL");
