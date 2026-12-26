// SPDX-License-Identifier: GPL-2.0-only
/*
 * FourSemi FS19xx (device id 0x29) mono smart amplifier
 *
 * The register model follows the GPL-2.0 driver in Motorola's kernel release
 * for the Edge 50 Fusion. The speaker presets are not in this file: they come
 * from the preset file that ships with the device.
 */

#include <linux/bitfield.h>
#include <linux/delay.h>
#include <linux/firmware.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/regmap.h>
#include <linux/unaligned.h>
#include <sound/pcm_params.h>
#include <sound/soc.h>
#include <sound/tlv.h>

#define FS19XX_STATUS		0x00
#define FS19XX_DEVID		0x03
#define FS19XX_OTPKEY		0x0b
#define FS19XX_CHIPINI		0x0e
#define FS19XX_PWRCTRL		0x10
#define FS19XX_SYSCTRL		0x11
#define FS19XX_SPKCOEF		0x14
#define FS19XX_AUDIOCTRL	0x16
#define FS19XX_I2SCTRL		0x17
#define FS19XX_DACCTRL		0x30
#define FS19XX_TSCTRL		0x4c
#define FS19XX_PLLCTRL1		0xa1
#define FS19XX_PLLCTRL2		0xa2
#define FS19XX_PLLCTRL3		0xa3

#define FS19XX_ID		0x29
#define FS19XX_KEY		0xca91
#define FS19XX_PWR_ON		0x0000
#define FS19XX_PWR_DOWN		0x0001
#define FS19XX_PWR_RESET	0x0002
#define FS19XX_SYS_ON		0x00ef
#define FS19XX_DAC_UNMUTE	0x0210
#define FS19XX_DAC_MUTE		0x0310
#define FS19XX_VOLUME		GENMASK(15, 8)
#define FS19XX_I2S_RATE		GENMASK(15, 12)
#define FS19XX_I2S_DOE		BIT(11)
#define FS19XX_I2S_CHANNEL	GENMASK(4, 3)
#define FS19XX_TS_EN		BIT(3)

/*
 * 0.375 dB per step, 0xff is 0 dB. There is no speaker protection running:
 * stop at -30 dB, the highest level tried on the phone.
 */
#define FS19XX_VOLUME_MAX	0xaf
#define FS19XX_VOLUME_DEFAULT	0x7f

#define FS19XX_SCENE_MUSIC	0x0001
#define FS19XX_SCENE_RECEIVER	0x8000

/* Preset file layout, all fields are little endian 16 bit words */
#define FSM_SIZE		22
#define FSM_NDEV		26
#define FSM_INDEX		28
#define FSM_DEV_NLIST		26
#define FSM_DEV_ADDR		30
#define FSM_DEV_TYPE		32
#define FSM_DEV_LISTS		40
#define FSM_LIST_INFO		1
#define FSM_LIST_COMMON		2
#define FSM_LIST_SCENES		3
#define FSM_INFO_TEMPR_COEF	1
#define FSM_INFO_POSITION	16
#define FSM_POSITION_LEFT	GENMASK(3, 2)

enum fs19xx_mode { FS19XX_OFF, FS19XX_SPEAKER, FS19XX_RECEIVER };

/* Values of the channel field, 0 is not used by the vendor code */
enum fs19xx_channel { FS19XX_LEFT = 1, FS19XX_RIGHT, FS19XX_MONO };

struct fs19xx {
	struct device *dev;
	struct regmap *regmap;
	struct gpio_desc *reset;
	struct mutex lock; /* chip state, mode and volume */
	const u8 *fsm;
	size_t fsm_size;
	size_t dev_off;
	unsigned int rate;
	unsigned int bclk;
	unsigned int mode;
	unsigned int volume;
	unsigned int channel;
	bool stream;
	bool on;
};

struct fs19xx_pll {
	unsigned int bclk;
	u16 c1, c2, c3;
};

static const struct fs19xx_pll fs19xx_plls[] = {
	{ 1536000, 0x0260, 0x0540, 0x0006 },
	{ 3072000, 0x0260, 0x0540, 0x000c },
};

static int fsm_word(struct fs19xx *fs, size_t off)
{
	if (off + 2 > fs->fsm_size)
		return -EINVAL;
	return get_unaligned_le16(fs->fsm + off);
}

/* Offset of the entries of a list of this amplifier, and their number */
static int fsm_list(struct fs19xx *fs, int type, size_t entry, int *len)
{
	int i, n, off, t;

	n = fsm_word(fs, fs->dev_off + FSM_DEV_NLIST);
	for (i = 0; i < n; i++) {
		off = fsm_word(fs, fs->dev_off + FSM_DEV_LISTS + 4 * i);
		t = fsm_word(fs, fs->dev_off + FSM_DEV_LISTS + 4 * i + 2);
		if (off < 0 || t < 0)
			return -EINVAL;
		if (t != type)
			continue;
		off += fs->dev_off + FSM_DEV_LISTS;
		*len = fsm_word(fs, off);
		if (*len <= 0 || off + 2 + *len * entry > fs->fsm_size)
			return -EINVAL;
		return off + 2;
	}
	return -ENOENT;
}

static int fs19xx_load_presets(struct fs19xx *fs)
{
	struct i2c_client *client = to_i2c_client(fs->dev);
	const struct firmware *fw;
	const char *name;
	int i, n, off, ret;

	ret = device_property_read_string(fs->dev, "firmware-name", &name);
	if (ret)
		return ret;
	ret = request_firmware(&fw, name, fs->dev);
	if (ret)
		return ret;
	fs->fsm = devm_kmemdup(fs->dev, fw->data, fw->size, GFP_KERNEL);
	fs->fsm_size = fw->size;
	release_firmware(fw);
	if (!fs->fsm)
		return -ENOMEM;

	if (fsm_word(fs, FSM_SIZE) != fs->fsm_size)
		return -EINVAL;
	n = fsm_word(fs, FSM_NDEV);
	for (i = 0; i < n; i++) {
		off = fsm_word(fs, FSM_INDEX + 4 * i);
		if (off < 0)
			return -EINVAL;
		if (fsm_word(fs, off + FSM_DEV_ADDR) != client->addr)
			continue;
		if (fsm_word(fs, off + FSM_DEV_TYPE) >> 8 != FS19XX_ID)
			return -EINVAL;
		fs->dev_off = off;
		return 0;
	}
	return -ENOENT;
}

/* One preset entry: register, first bit and width - 1, then the field value */
static int fs19xx_write_field(struct fs19xx *fs, size_t off)
{
	unsigned int desc = fsm_word(fs, off), val = fsm_word(fs, off + 2);
	unsigned int reg = desc & 0xff, pos = (desc >> 8) & 0xf, len = desc >> 12;

	/* Position 15 with a length marks a delay or a wait, no preset has one */
	if (pos + len > 15)
		return -EINVAL;
	if (len == 15)
		return regmap_write(fs->regmap, reg, val);
	return regmap_update_bits(fs->regmap, reg, GENMASK(pos + len, pos), val << pos);
}

static int fs19xx_write_common(struct fs19xx *fs)
{
	int i, len, ret, off = fsm_list(fs, FSM_LIST_COMMON, 4, &len);

	if (off < 0)
		return off;
	for (i = 0; i < len; i++) {
		ret = fs19xx_write_field(fs, off + 4 * i);
		if (ret)
			return ret;
	}
	return 0;
}

/* Returns the number of registers written, 0 if the speaker lacks the scene */
static int fs19xx_write_scene(struct fs19xx *fs, unsigned int scene)
{
	int i, len, ret, n = 0, off = fsm_list(fs, FSM_LIST_SCENES, 6, &len);

	if (off < 0)
		return off;
	for (i = 0; i < len; i++) {
		if (!(fsm_word(fs, off + 6 * i) & scene))
			continue;
		ret = fs19xx_write_field(fs, off + 6 * i + 2);
		if (ret)
			return ret;
		n++;
	}
	return n;
}

static int fs19xx_stop(struct fs19xx *fs)
{
	int ret;

	fs->on = false;
	ret = regmap_write(fs->regmap, FS19XX_DACCTRL, FS19XX_DAC_MUTE);
	ret = regmap_write(fs->regmap, FS19XX_PWRCTRL, FS19XX_PWR_DOWN) ?: ret;
	ret = regmap_write(fs->regmap, FS19XX_SYSCTRL, 0) ?: ret;
	msleep(35);
	return ret;
}

static int fs19xx_init_chip(struct fs19xx *fs)
{
	unsigned int val;
	int i, len, off, coef, ret;

	for (i = 0; i < 5; i++) {
		/* The chip does not acknowledge the write that resets it */
		regmap_write(fs->regmap, FS19XX_PWRCTRL, FS19XX_PWR_RESET);
		usleep_range(15000, 16000);
		ret = regmap_write(fs->regmap, FS19XX_PWRCTRL, FS19XX_PWR_DOWN);
		if (!ret)
			ret = regmap_read(fs->regmap, FS19XX_CHIPINI, &val);
		if (!ret && (val == 0x0003 || val == 0x0300))
			break;
	}
	if (i == 5)
		return -ETIMEDOUT;

	off = fsm_list(fs, FSM_LIST_INFO, 2, &len);
	if (off < 0 || len <= FSM_INFO_POSITION)
		return -EINVAL;
	coef = fsm_word(fs, off + 2 * FSM_INFO_TEMPR_COEF);
	fs->channel = fsm_word(fs, off + 2 * FSM_INFO_POSITION) & FSM_POSITION_LEFT ?
		      FS19XX_LEFT : FS19XX_RIGHT;
	ret = regmap_write(fs->regmap, FS19XX_SPKCOEF, coef << 1);
	if (ret)
		return ret;
	ret = fs19xx_write_common(fs);
	if (ret)
		return ret;
	return fs19xx_stop(fs);
}

static int fs19xx_set_volume(struct fs19xx *fs)
{
	return regmap_update_bits(fs->regmap, FS19XX_AUDIOCTRL, FS19XX_VOLUME,
				  FIELD_PREP(FS19XX_VOLUME, min(fs->volume, FS19XX_VOLUME_MAX)));
}

static int fs19xx_set_channel(struct fs19xx *fs)
{
	return regmap_update_bits(fs->regmap, FS19XX_I2SCTRL, FS19XX_I2S_CHANNEL,
				  FIELD_PREP(FS19XX_I2S_CHANNEL, fs->channel));
}

static int fs19xx_start(struct fs19xx *fs)
{
	unsigned int scene = fs->mode == FS19XX_RECEIVER ?
			     FS19XX_SCENE_RECEIVER : FS19XX_SCENE_MUSIC;
	const struct fs19xx_pll *pll = NULL;
	unsigned int status = 0;
	int i, ret;

	if (fs->mode == FS19XX_OFF)
		return 0;
	for (i = 0; i < ARRAY_SIZE(fs19xx_plls); i++)
		if (fs19xx_plls[i].bclk == fs->bclk)
			pll = &fs19xx_plls[i];
	if (!pll || fs->rate != 48000)
		return -EINVAL;

	ret = fs19xx_write_scene(fs, scene);
	if (ret <= 0)
		return ret;
	/* The scene leaves the volume at 0 dB: lower it while still powered down */
	ret = fs19xx_set_volume(fs);
	if (ret)
		goto err;

	const struct reg_sequence seq[] = {
		{ FS19XX_OTPKEY, FS19XX_KEY },
		{ FS19XX_PLLCTRL1, pll->c1 },
		{ FS19XX_PLLCTRL2, pll->c2 },
		{ FS19XX_PLLCTRL3, pll->c3 },
		{ FS19XX_OTPKEY, 0 },
		{ FS19XX_SYSCTRL, FS19XX_SYS_ON },
		{ FS19XX_PWRCTRL, FS19XX_PWR_ON },
	};

	ret = regmap_update_bits(fs->regmap, FS19XX_I2SCTRL, FS19XX_I2S_RATE | FS19XX_I2S_DOE,
				 FIELD_PREP(FS19XX_I2S_RATE, 9) | FS19XX_I2S_DOE);
	if (ret)
		goto err;
	ret = fs19xx_set_channel(fs);
	if (ret)
		goto err;
	ret = regmap_multi_reg_write(fs->regmap, seq, ARRAY_SIZE(seq));
	if (ret)
		goto err;
	ret = fs19xx_set_volume(fs);
	if (ret)
		goto err;
	ret = regmap_write(fs->regmap, FS19XX_DACCTRL, FS19XX_DAC_UNMUTE);
	if (ret)
		goto err;
	fs->on = true;
	usleep_range(10000, 11000);
	ret = regmap_update_bits(fs->regmap, FS19XX_TSCTRL, FS19XX_TS_EN,
				 fs->mode == FS19XX_RECEIVER ? 0 : FS19XX_TS_EN);
	if (ret)
		goto err;
	regmap_read(fs->regmap, FS19XX_STATUS, &status);
	dev_dbg(fs->dev, "on, volume %u, status %04x\n", fs->volume, status);
	return 0;
err:
	fs19xx_stop(fs);
	return ret;
}

static int fs19xx_hw_params(struct snd_pcm_substream *substream,
			    struct snd_pcm_hw_params *params, struct snd_soc_dai *dai)
{
	struct fs19xx *fs = snd_soc_component_get_drvdata(dai->component);

	guard(mutex)(&fs->lock);
	fs->rate = params_rate(params);
	fs->bclk = fs->rate * 2 * params_physical_width(params);
	return 0;
}

static int fs19xx_mute(struct snd_soc_dai *dai, int mute, int direction)
{
	struct fs19xx *fs = snd_soc_component_get_drvdata(dai->component);

	guard(mutex)(&fs->lock);
	if (fs->stream == !mute)
		return 0;
	fs->stream = !mute;
	if (mute)
		return fs->on ? fs19xx_stop(fs) : 0;
	return fs19xx_start(fs);
}

static const struct snd_soc_dai_ops fs19xx_dai_ops = {
	.hw_params = fs19xx_hw_params,
	.mute_stream = fs19xx_mute,
	.no_capture_mute = 1,
};

static struct snd_soc_dai_driver fs19xx_dai = {
	.name = "fs19xx-amp",
	.playback = {
		.stream_name = "Playback",
		.channels_min = 1,
		.channels_max = 2,
		.rates = SNDRV_PCM_RATE_48000,
		.formats = SNDRV_PCM_FMTBIT_S16_LE | SNDRV_PCM_FMTBIT_S32_LE,
	},
	.ops = &fs19xx_dai_ops,
};

static int fs19xx_volume_info(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_info *info)
{
	info->type = SNDRV_CTL_ELEM_TYPE_INTEGER;
	info->count = 1;
	info->value.integer.max = FS19XX_VOLUME_MAX;
	return 0;
}

static int fs19xx_volume_get(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *value)
{
	struct fs19xx *fs = snd_soc_component_get_drvdata(snd_kcontrol_chip(kcontrol));

	guard(mutex)(&fs->lock);
	value->value.integer.value[0] = fs->volume;
	return 0;
}

static int fs19xx_volume_put(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *value)
{
	struct fs19xx *fs = snd_soc_component_get_drvdata(snd_kcontrol_chip(kcontrol));
	long volume = value->value.integer.value[0];
	int ret;

	if (volume < 0 || volume > FS19XX_VOLUME_MAX)
		return -EINVAL;
	guard(mutex)(&fs->lock);
	if (fs->volume == volume)
		return 0;
	fs->volume = volume;
	ret = fs->on ? fs19xx_set_volume(fs) : 0;
	return ret < 0 ? ret : 1;
}

static const char * const fs19xx_modes[] = { "Off", "Speaker", "Receiver" };
static const struct soc_enum fs19xx_mode_enum =
	SOC_ENUM_SINGLE_EXT(ARRAY_SIZE(fs19xx_modes), fs19xx_modes);

static int fs19xx_mode_get(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *value)
{
	struct fs19xx *fs = snd_soc_component_get_drvdata(snd_kcontrol_chip(kcontrol));

	guard(mutex)(&fs->lock);
	value->value.enumerated.item[0] = fs->mode;
	return 0;
}

static int fs19xx_mode_put(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *value)
{
	struct fs19xx *fs = snd_soc_component_get_drvdata(snd_kcontrol_chip(kcontrol));
	unsigned int mode = value->value.enumerated.item[0];
	int ret = 0;

	if (mode >= ARRAY_SIZE(fs19xx_modes))
		return -EINVAL;
	guard(mutex)(&fs->lock);
	if (fs->mode == mode)
		return 0;
	if (fs->on)
		fs19xx_stop(fs);
	fs->mode = mode;
	if (fs->stream)
		ret = fs19xx_start(fs);
	return ret < 0 ? ret : 1;
}

static const char * const fs19xx_channels[] = { "Left", "Right", "Mono" };
static const struct soc_enum fs19xx_channel_enum =
	SOC_ENUM_SINGLE_EXT(ARRAY_SIZE(fs19xx_channels), fs19xx_channels);

static int fs19xx_channel_get(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *value)
{
	struct fs19xx *fs = snd_soc_component_get_drvdata(snd_kcontrol_chip(kcontrol));

	guard(mutex)(&fs->lock);
	value->value.enumerated.item[0] = fs->channel - FS19XX_LEFT;
	return 0;
}

static int fs19xx_channel_put(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *value)
{
	struct fs19xx *fs = snd_soc_component_get_drvdata(snd_kcontrol_chip(kcontrol));
	unsigned int item = value->value.enumerated.item[0];
	int ret;

	if (item >= ARRAY_SIZE(fs19xx_channels))
		return -EINVAL;
	guard(mutex)(&fs->lock);
	if (fs->channel == item + FS19XX_LEFT)
		return 0;
	fs->channel = item + FS19XX_LEFT;
	ret = fs->on ? fs19xx_set_channel(fs) : 0;
	return ret < 0 ? ret : 1;
}

/* 0.375 dB steps rounded to the 0.01 dB unit of the TLV at both ends */
static const DECLARE_TLV_DB_MINMAX(fs19xx_tlv, -9563, -3000);

static const struct snd_kcontrol_new fs19xx_controls[] = {
	{
		.iface = SNDRV_CTL_ELEM_IFACE_MIXER,
		.name = "Amp Volume",
		.access = SNDRV_CTL_ELEM_ACCESS_READWRITE | SNDRV_CTL_ELEM_ACCESS_TLV_READ,
		.info = fs19xx_volume_info,
		.get = fs19xx_volume_get,
		.put = fs19xx_volume_put,
		.tlv.p = fs19xx_tlv,
	},
	SOC_ENUM_EXT("Amp Mode", fs19xx_mode_enum, fs19xx_mode_get, fs19xx_mode_put),
	SOC_ENUM_EXT("Amp Channel", fs19xx_channel_enum, fs19xx_channel_get, fs19xx_channel_put),
};

static const struct snd_soc_dapm_widget fs19xx_widgets[] = {
	SND_SOC_DAPM_OUTPUT("OUT"),
};

static const struct snd_soc_dapm_route fs19xx_routes[] = {
	{ "OUT", NULL, "Playback" },
};

static const struct snd_soc_component_driver fs19xx_component = {
	.controls = fs19xx_controls,
	.num_controls = ARRAY_SIZE(fs19xx_controls),
	.dapm_widgets = fs19xx_widgets,
	.num_dapm_widgets = ARRAY_SIZE(fs19xx_widgets),
	.dapm_routes = fs19xx_routes,
	.num_dapm_routes = ARRAY_SIZE(fs19xx_routes),
};

static const struct regmap_config fs19xx_regmap = {
	.reg_bits = 8,
	.val_bits = 16,
	.max_register = 0xff,
};

static void fs19xx_assert_reset(void *data)
{
	struct fs19xx *fs = data;

	gpiod_set_value_cansleep(fs->reset, 1);
}

static int fs19xx_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct fs19xx *fs;
	unsigned int id;
	int i, ret;

	fs = devm_kzalloc(dev, sizeof(*fs), GFP_KERNEL);
	if (!fs)
		return -ENOMEM;
	fs->dev = dev;
	fs->volume = FS19XX_VOLUME_DEFAULT;
	i2c_set_clientdata(client, fs);
	ret = devm_mutex_init(dev, &fs->lock);
	if (ret)
		return ret;

	fs->reset = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(fs->reset))
		return dev_err_probe(dev, PTR_ERR(fs->reset), "no reset line\n");
	ret = devm_add_action_or_reset(dev, fs19xx_assert_reset, fs);
	if (ret)
		return ret;
	fs->regmap = devm_regmap_init_i2c(client, &fs19xx_regmap);
	if (IS_ERR(fs->regmap))
		return PTR_ERR(fs->regmap);

	ret = fs19xx_load_presets(fs);
	if (ret)
		return dev_err_probe(dev, ret, "no speaker presets\n");

	usleep_range(10000, 11000);
	gpiod_set_value_cansleep(fs->reset, 0);
	/* Measured: up to 16 ms the first time after power on, 4 ms later */
	for (i = 0; i < 20; i++) {
		usleep_range(5000, 6000);
		ret = regmap_read(fs->regmap, FS19XX_DEVID, &id);
		if (!ret)
			break;
	}
	if (ret)
		return dev_err_probe(dev, ret, "no answer\n");
	if (id >> 8 != FS19XX_ID)
		return dev_err_probe(dev, -ENODEV, "unknown device id %04x\n", id);
	ret = fs19xx_init_chip(fs);
	if (ret)
		return dev_err_probe(dev, ret, "cannot initialize\n");

	return devm_snd_soc_register_component(dev, &fs19xx_component, &fs19xx_dai, 1);
}

static const struct of_device_id fs19xx_of_match[] = {
	{ .compatible = "foursemi,fs19xx" },
	{ }
};
MODULE_DEVICE_TABLE(of, fs19xx_of_match);

static struct i2c_driver fs19xx_driver = {
	.driver = { .name = "fs19xx", .of_match_table = fs19xx_of_match },
	.probe = fs19xx_probe,
};
module_i2c_driver(fs19xx_driver);

MODULE_DESCRIPTION("FourSemi FS19xx smart amplifier");
MODULE_LICENSE("GPL");
