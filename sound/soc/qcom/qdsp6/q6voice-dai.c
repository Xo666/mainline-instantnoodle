// SPDX-License-Identifier: GPL-2.0
// Copyright (c) 2012-2017, The Linux Foundation. All rights reserved.
// Copyright (c) 2020, Stephan Gerhold

#include <linux/limits.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <sound/soc.h>
#include <dt-bindings/sound/qcom,q6afe.h>
#include <dt-bindings/sound/qcom,q6voice.h>
#include "q6voice.h"

#define DRV_NAME	"q6voice-dai"

static enum q6voice_path_type q6voice_get_path(unsigned int dai_id)
{
	switch (dai_id) {
	case CS_VOICE:
		return Q6VOICE_PATH_VOICE;
	case VOICEMMODE1:
		return Q6VOICE_PATH_VOICEMMODE1;
	}

	return Q6VOICE_PATH_COUNT;
}

/*
 * The ports behind the mixers are up by now. The DSP hears nothing from a
 * microphone whose port starts after the voice processing.
 */
static int q6voice_dai_prepare(struct snd_pcm_substream *substream,
			       struct snd_soc_dai *dai)
{
	struct q6voice *v = snd_soc_dai_get_drvdata(dai);
	enum q6voice_path_type path = q6voice_get_path(dai->driver->id);

	if (path == Q6VOICE_PATH_COUNT) {
		dev_err(dai->dev, "Invalid DAI ID %u\n", dai->driver->id);
		return -EINVAL;
	}

	return q6voice_start(v, path, substream->stream);
}

static void q6voice_dai_shutdown(struct snd_pcm_substream *substream,
				 struct snd_soc_dai *dai)
{
	struct q6voice *v = snd_soc_dai_get_drvdata(dai);
	enum q6voice_path_type path = q6voice_get_path(dai->driver->id);

	if (path == Q6VOICE_PATH_COUNT) {
		dev_err(dai->dev, "Invalid DAI ID %u\n", dai->driver->id);
		return;
	}

	q6voice_stop(v, path, substream->stream);
}

static struct snd_soc_dai_ops q6voice_dai_ops = {
	.prepare = q6voice_dai_prepare,
	.shutdown = q6voice_dai_shutdown,
};

static struct snd_soc_dai_driver q6voice_dais[] = {
	{
		.id = CS_VOICE,
		.name = "CS-VOICE",
		/* The constraints here are not really meaningful... */
		.playback = {
			.stream_name =	"CS-VOICE Playback",
			.formats =	SNDRV_PCM_FMTBIT_S16_LE,
			.rates =	SNDRV_PCM_RATE_8000,
			.rate_min =	8000,
			.rate_max =	8000,
			.channels_min =	1,
			.channels_max =	1,
		},
		.capture = {
			.stream_name =	"CS-VOICE Capture",
			.formats =	SNDRV_PCM_FMTBIT_S16_LE,
			.rates =	SNDRV_PCM_RATE_8000,
			.rate_min =	8000,
			.rate_max =	8000,
			.channels_min =	1,
			.channels_max =	1,
		},
		.ops = &q6voice_dai_ops,
	},
	{
		.id = VOICEMMODE1,
		.name = "VOICEMMODE1",
		.playback = {
			.stream_name =	"VOICEMMODE1 Playback",
			.formats =	SNDRV_PCM_FMTBIT_S16_LE,
			.rates =	SNDRV_PCM_RATE_8000,
			.rate_min =	8000,
			.rate_max =	8000,
			.channels_min =	1,
			.channels_max =	1,
		},
		.capture = {
			.stream_name =	"VOICEMMODE1 Capture",
			.formats =	SNDRV_PCM_FMTBIT_S16_LE,
			.rates =	SNDRV_PCM_RATE_8000,
			.rate_min =	8000,
			.rate_max =	8000,
			.channels_min =	1,
			.channels_max =	1,
		},
		.ops = &q6voice_dai_ops,
	},
};

/* FIXME: Use codec2codec instead */
static struct snd_pcm_hardware q6voice_dai_hardware = {
	.info =			SNDRV_PCM_INFO_INTERLEAVED,
	.buffer_bytes_max =	4096 * 2,
	.period_bytes_min =	2048,
	.period_bytes_max =	4096,
	.periods_min =		2,
	.periods_max =		4,
	.fifo_size =		0,
};

static int q6voice_dai_open(struct snd_soc_component *component,
			    struct snd_pcm_substream *substream)
{
	substream->runtime->hw = q6voice_dai_hardware;
	return 0;
}

static int q6voice_get_mixer(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *ucontrol, bool capture)
{
	struct snd_soc_dapm_context *dapm = snd_soc_dapm_kcontrol_dapm(kcontrol);
	struct snd_soc_component *c = snd_soc_dapm_to_component(dapm);
	struct soc_mixer_control *mc =
		(struct soc_mixer_control *)kcontrol->private_value;
	struct q6voice *v = snd_soc_component_get_drvdata(c);
	enum q6voice_path_type path = q6voice_get_path(mc->shift);

	if (path == Q6VOICE_PATH_COUNT) {
		dev_err(c->dev, "Invalid DAI ID %u\n", mc->shift);
		return -EINVAL;
	}

	ucontrol->value.integer.value[0] =
		q6voice_get_port(v, path, capture) == mc->reg;
	return 0;
}

static int q6voice_put_mixer(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *ucontrol, bool capture)
{
	struct snd_soc_dapm_context *dapm = snd_soc_dapm_kcontrol_dapm(kcontrol);
	struct snd_soc_component *c = snd_soc_dapm_to_component(dapm);
	struct soc_mixer_control *mc =
		(struct soc_mixer_control *)kcontrol->private_value;
	struct q6voice *v = snd_soc_component_get_drvdata(c);
	bool val = !!ucontrol->value.integer.value[0];
	enum q6voice_path_type path = q6voice_get_path(mc->shift);

	if (path == Q6VOICE_PATH_COUNT) {
		dev_err(c->dev, "Invalid DAI ID %u\n", mc->shift);
		return -EINVAL;
	}

	if (val)
		q6voice_set_port(v, path, capture, mc->reg);
	else if (q6voice_get_port(v, path, capture) == mc->reg)
		q6voice_set_port(v, path, capture, 0);

	snd_soc_dapm_mixer_update_power(dapm, kcontrol, val, NULL);
	return 1;
}

static int q6voice_get_mixer_capture(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *ucontrol)
{
	return q6voice_get_mixer(kcontrol, ucontrol, true);
}

static int q6voice_get_mixer_playback(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *ucontrol)
{
	return q6voice_get_mixer(kcontrol, ucontrol, false);
}

static int q6voice_put_mixer_capture(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *ucontrol)
{
	return q6voice_put_mixer(kcontrol, ucontrol, true);
}

static int q6voice_put_mixer_playback(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *ucontrol)
{
	return q6voice_put_mixer(kcontrol, ucontrol, false);
}

static int q6voice_get_topology_kctrl(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *ucontrol)
{
	struct snd_soc_component *c = snd_kcontrol_chip(kcontrol);
	struct soc_mixer_control *mc =
		(struct soc_mixer_control *)kcontrol->private_value;
	struct q6voice *v = snd_soc_component_get_drvdata(c);
	enum q6voice_path_type path = q6voice_get_path(mc->reg);
	bool capture = !!mc->shift;

	if (path >= Q6VOICE_PATH_COUNT) {
		dev_err(c->dev, "Invalid DAI ID %u\n", mc->reg);
		return -EINVAL;
	}

	ucontrol->value.integer.value[0] =
		q6voice_get_topology(v, path, capture);

	return 0;
}

static int q6voice_put_topology_kctrl(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *ucontrol)
{
	struct snd_soc_component *c = snd_kcontrol_chip(kcontrol);
	struct soc_mixer_control *mc =
		(struct soc_mixer_control *)kcontrol->private_value;
	struct q6voice *v = snd_soc_component_get_drvdata(c);
	u32 val = ucontrol->value.integer.value[0];
	enum q6voice_path_type path = q6voice_get_path(mc->reg);
	bool capture = !!mc->shift;

	if (path >= Q6VOICE_PATH_COUNT) {
		dev_err(c->dev, "Invalid DAI ID %u\n", mc->reg);
		return -EINVAL;
	}

	q6voice_set_topology(v, path, capture, val);

	return 1;
}

static const struct snd_kcontrol_new q6voice_kcontrols[] = {
	SOC_SINGLE_EXT("VoiceMMode1 TX Topology", VOICEMMODE1, 1, S32_MAX, 0,
		       q6voice_get_topology_kctrl, q6voice_put_topology_kctrl),
	SOC_SINGLE_EXT("VoiceMMode1 RX Topology", VOICEMMODE1, 0, S32_MAX, 0,
		       q6voice_get_topology_kctrl, q6voice_put_topology_kctrl),
};

#define Q6VOICE_TX_CTL(name, port, dai)					\
	SOC_SINGLE_EXT(name, port, dai, 1, 0,				\
		       q6voice_get_mixer_capture, q6voice_put_mixer_capture)

#define Q6VOICE_RX_CTL(name, port, dai)					\
	SOC_SINGLE_EXT(name, port, dai, 1, 0,				\
		       q6voice_get_mixer_playback, q6voice_put_mixer_playback)

#define Q6VOICE_TX_CTLS(dai)						\
	Q6VOICE_TX_CTL("PRI_MI2S_TX", PRIMARY_MI2S_TX, dai), \
	Q6VOICE_TX_CTL("SEC_MI2S_TX", SECONDARY_MI2S_TX, dai), \
	Q6VOICE_TX_CTL("TERT_MI2S_TX", TERTIARY_MI2S_TX, dai), \
	Q6VOICE_TX_CTL("QUAT_MI2S_TX", QUATERNARY_MI2S_TX, dai), \
	Q6VOICE_TX_CTL("QUIN_MI2S_TX", QUINARY_MI2S_TX, dai), \
	Q6VOICE_TX_CTL("VA_CODEC_DMA_TX_0", VA_CODEC_DMA_TX_0, dai), \
	Q6VOICE_TX_CTL("TX_CODEC_DMA_TX_3", TX_CODEC_DMA_TX_3, dai),

static const struct snd_kcontrol_new cs_voice_tx_mixer_controls[] = {
	Q6VOICE_TX_CTLS(CS_VOICE)
};

static const struct snd_kcontrol_new voicemmode1_tx_mixer_controls[] = {
	Q6VOICE_TX_CTLS(VOICEMMODE1)
};

#define Q6VOICE_RX_MIXER(port)						\
static const struct snd_kcontrol_new port##_mixer_controls[] = {	\
	Q6VOICE_RX_CTL("CS-Voice", port, CS_VOICE),			\
	Q6VOICE_RX_CTL("VoiceMMode1", port, VOICEMMODE1),		\
}

Q6VOICE_RX_MIXER(PRIMARY_MI2S_RX);
Q6VOICE_RX_MIXER(SECONDARY_MI2S_RX);
Q6VOICE_RX_MIXER(TERTIARY_MI2S_RX);
Q6VOICE_RX_MIXER(QUATERNARY_MI2S_RX);
Q6VOICE_RX_MIXER(QUINARY_MI2S_RX);
Q6VOICE_RX_MIXER(WSA_CODEC_DMA_RX_0);
Q6VOICE_RX_MIXER(RX_CODEC_DMA_RX_0);

#define Q6VOICE_RX_WIDGET(name, port)					\
	SND_SOC_DAPM_MIXER(name " Voice Mixer", SND_SOC_NOPM, 0, 0,	\
			   port##_mixer_controls,			\
			   ARRAY_SIZE(port##_mixer_controls))

static const struct snd_soc_dapm_widget q6voice_dapm_widgets[] = {
	SND_SOC_DAPM_AIF_IN("CS-VOICE_DL1", "CS-VOICE Playback", 0, SND_SOC_NOPM, 0, 0),
	SND_SOC_DAPM_AIF_OUT("CS-VOICE_UL1", "CS-VOICE Capture", 0, SND_SOC_NOPM, 0, 0),
	SND_SOC_DAPM_MIXER("CS-Voice Capture Mixer", SND_SOC_NOPM, 0, 0,
			   cs_voice_tx_mixer_controls,
			   ARRAY_SIZE(cs_voice_tx_mixer_controls)),
	SND_SOC_DAPM_AIF_IN("VOICEMMODE1_DL1", "VOICEMMODE1 Playback", 0, SND_SOC_NOPM, 0, 0),
	SND_SOC_DAPM_AIF_OUT("VOICEMMODE1_UL1", "VOICEMMODE1 Capture", 0, SND_SOC_NOPM, 0, 0),
	SND_SOC_DAPM_MIXER("VoiceMMode1 Capture Mixer", SND_SOC_NOPM, 0, 0,
			   voicemmode1_tx_mixer_controls,
			   ARRAY_SIZE(voicemmode1_tx_mixer_controls)),
	Q6VOICE_RX_WIDGET("PRI_MI2S_RX", PRIMARY_MI2S_RX),
	Q6VOICE_RX_WIDGET("SEC_MI2S_RX", SECONDARY_MI2S_RX),
	Q6VOICE_RX_WIDGET("TERT_MI2S_RX", TERTIARY_MI2S_RX),
	Q6VOICE_RX_WIDGET("QUAT_MI2S_RX", QUATERNARY_MI2S_RX),
	Q6VOICE_RX_WIDGET("QUIN_MI2S_RX", QUINARY_MI2S_RX),
	Q6VOICE_RX_WIDGET("WSA_CODEC_DMA_RX_0", WSA_CODEC_DMA_RX_0),
	Q6VOICE_RX_WIDGET("RX_CODEC_DMA_RX_0", RX_CODEC_DMA_RX_0),
};

#define Q6VOICE_TX_ROUTES(port)						\
	{ "CS-Voice Capture Mixer", port, port },			\
	{ "VoiceMMode1 Capture Mixer", port, port }

#define Q6VOICE_RX_ROUTES(port)						\
	{ port " Voice Mixer", "CS-Voice", "CS-VOICE_DL1" },		\
	{ port " Voice Mixer", "VoiceMMode1", "VOICEMMODE1_DL1" },	\
	{ port, NULL, port " Voice Mixer" }

static const struct snd_soc_dapm_route q6voice_dapm_routes[] = {
	Q6VOICE_TX_ROUTES("PRI_MI2S_TX"),
	Q6VOICE_TX_ROUTES("SEC_MI2S_TX"),
	Q6VOICE_TX_ROUTES("TERT_MI2S_TX"),
	Q6VOICE_TX_ROUTES("QUAT_MI2S_TX"),
	Q6VOICE_TX_ROUTES("QUIN_MI2S_TX"),
	Q6VOICE_TX_ROUTES("VA_CODEC_DMA_TX_0"),
	Q6VOICE_TX_ROUTES("TX_CODEC_DMA_TX_3"),
	{ "CS-VOICE_UL1", NULL, "CS-Voice Capture Mixer" },
	{ "VOICEMMODE1_UL1", NULL, "VoiceMMode1 Capture Mixer" },

	Q6VOICE_RX_ROUTES("PRI_MI2S_RX"),
	Q6VOICE_RX_ROUTES("SEC_MI2S_RX"),
	Q6VOICE_RX_ROUTES("TERT_MI2S_RX"),
	Q6VOICE_RX_ROUTES("QUAT_MI2S_RX"),
	Q6VOICE_RX_ROUTES("QUIN_MI2S_RX"),
	Q6VOICE_RX_ROUTES("WSA_CODEC_DMA_RX_0"),
	Q6VOICE_RX_ROUTES("RX_CODEC_DMA_RX_0"),
};

static unsigned int q6voice_reg_read(struct snd_soc_component *component,
				     unsigned int reg)
{
	/* default value */
	return 0;
}

static int q6voice_reg_write(struct snd_soc_component *component,
			     unsigned int reg, unsigned int val)
{
	/* dummy */
	return 0;
}

static const struct snd_soc_component_driver q6voice_dai_component = {
	.name = DRV_NAME,
	.open = q6voice_dai_open,

	.controls = q6voice_kcontrols,
	.num_controls = ARRAY_SIZE(q6voice_kcontrols),
	.dapm_widgets = q6voice_dapm_widgets,
	.num_dapm_widgets = ARRAY_SIZE(q6voice_dapm_widgets),
	.dapm_routes = q6voice_dapm_routes,
	.num_dapm_routes = ARRAY_SIZE(q6voice_dapm_routes),
	.read = q6voice_reg_read,
	.write = q6voice_reg_write,

	/* Needs to probe after q6afe */
	.probe_order = SND_SOC_COMP_ORDER_LATE,
};

static int q6voice_dai_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct q6voice *v;
	struct device_node *np = dev_of_node(dev);
	bool cvd_v2_3;

	cvd_v2_3 = of_property_read_bool(np, "qcom,cvd-v2.3");

	v = q6voice_create(dev, cvd_v2_3);
	if (IS_ERR(v))
		return PTR_ERR(v);

	dev_set_drvdata(dev, v);

	return devm_snd_soc_register_component(dev, &q6voice_dai_component,
					       q6voice_dais,
					       ARRAY_SIZE(q6voice_dais));
}

static const struct of_device_id q6voice_dai_device_id[] = {
	{ .compatible = "qcom,q6voice-dais" },
	{},
};
MODULE_DEVICE_TABLE(of, q6voice_dai_device_id);

static struct platform_driver q6voice_dai_platform_driver = {
	.driver = {
		.name = "q6voice-dai",
		.of_match_table = of_match_ptr(q6voice_dai_device_id),
	},
	.probe = q6voice_dai_probe,
};
module_platform_driver(q6voice_dai_platform_driver);

MODULE_AUTHOR("Stephan Gerhold <stephan@gerhold.net>");
MODULE_DESCRIPTION("Q6Voice DAI driver");
MODULE_LICENSE("GPL v2");
