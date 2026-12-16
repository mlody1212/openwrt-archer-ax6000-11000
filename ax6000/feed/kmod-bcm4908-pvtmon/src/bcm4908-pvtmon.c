// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
/*
 * BCM4908 SoC temperature via the PVTMON (Process-Voltage-Temperature monitor).
 *
 * The PVT monitor is not ours alone. The PMC firmware that CFE starts runs an
 * AVS loop on it: its control register flips between 0x7c3a and 0x7c3b every
 * 4 ms, a core voltage conversion (channel 3), found 2026-09-27 by sampling the
 * register. The temperature is therefore read by the PMC, through the mailbox
 * that bcm-pmb drives (bcm_pmb_get_pvt(), the BCA SDK's GetPVT(), command 21;
 * kernel patch 746). The earlier attempt with command 70 failed only because
 * 70 is GetPVT on the BCM6838; the BCM4908 PMC numbers it 21.
 *
 * Until then this driver switched the monitor to channel 0 itself, like the
 * SDK's volts_show() debug hook: auto-scan off, channel + clk_en + power_on,
 * reset released, samples from the data register. That disturbed the PMC's
 * voltage measurement, and the PMC's conversions got into ours - see the note
 * at pvt_read_temp_direct(). It stays only for a PMC that does not answer, as
 * then nothing else drives the monitor.
 *
 * Register layout PMAPVTMONControl (4908_map_part.h) at PROC_MON 0x80280000 +
 * 0x100: control 0x00 cfg_lo 0x08 data 0x10 ascan_cfg 0x20 warn_temp 0x24
 * reset_temp 0x28 temp_value 0x2c (data/warn/reset = 10-bit ADC codes).
 *
 * hwmon only (temp1_input/max/crit) — NO thermal_zone, so no governor / trip /
 * emergency-poweroff can ever act on it (a bad reading once bricked the board).
 */

#include <linux/delay.h>
#include <linux/hwmon.h>
#include <linux/io.h>
#include <linux/minmax.h>
#include <linux/module.h>
#include <linux/mod_devicetable.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>
#include <linux/reset/bcm63xx_pmb.h>

#define PVT_CONTROL		0x00
#define PVT_DATA		0x10
#define PVT_ASCAN_CFG		0x20
#define PVT_WARN_TEMP		0x24
#define PVT_RESET_TEMP		0x28
#define PVT_TEMP_VALUE		0x2c

#define PVT_CTRL_RSTB		BIT(0)
#define PVT_CTRL_PWR_ON		BIT(1)		/* !pwr_dn */
#define PVT_CTRL_CLK_EN		BIT(3)
#define PVT_CTRL_SEL_SHIFT	4
#define PVT_SEL_TEMPERATURE	0

#define PVT_DATA_STALE		BIT(15)

/* Conversions per read. 8 is enough for a stable median and keeps the whole
 * sequence under ~1 ms even if every sample needs its guard loop.
 */
#define PVT_SAMPLES		8

/* Readings per value when the PMC takes them: a median of three, about 5 ms
 * each.
 */
#define PVT_PMC_SAMPLES		3

/* Conversions thrown away after the reset is released, before sampling.
 * One was not enough - see the comment in pvt_read_temp_direct().
 */
#define PVT_SETTLE_READS	4
#define PVT_ADC_MASK		0x3ff

struct bcm4908_pvt {
	void __iomem *base;
	struct mutex lock;	/* serialises the shared PVTMON */
};

/* Stock BCA-SDK conversion for 4908 (pvtmon_convert case 0, default):
 * T[mdegC] = (41004000 - 48705 * raw) / 100, raw = 10-bit ADC code.
 * Verified live: warn=601->117C, reset=571->132C.
 */
static long pvt_raw_to_mc(u32 raw)
{
	return (41004000L - 48705L * (long)(raw & PVT_ADC_MASK)) / 100;
}

/* Manual conversion of the temperature channel, for a PMC that does not
 * answer on its mailbox (with a running PMC use pvt_read_temp_pmc()).
 *
 * Takes the MEDIAN of PVT_SAMPLES conversions into *out (10-bit ADC code);
 * returns 0, or -EIO if not a single conversion completed.
 *
 * Task #82. This sensor occasionally returns a wrong code, and it does NOT flag
 * it - PVT_DATA_STALE is clear on the bad ones. The value is what gives it away,
 * and it is always the same value:
 *
 *   good  52058 mC -> raw 735 = 0x2DF
 *   good  52545 mC -> raw 734 = 0x2DE
 *   BAD   36472 mC -> raw 767 = 0x2FF
 *
 * It was taken for a settling artefact (bit 5 reading as one). It is the PMC:
 * 767 is the code of the core voltage its AVS loop converts every 4 ms (944 mV,
 * channel 3; the PMC itself reported 769 on 2026-09-27), picked up whenever the
 * PMC switched the monitor back in the middle of our sequence. The two
 * defences below only made it rarer, and neither alone was enough:
 *   - discarding STALE samples: an unfinished conversion really was being folded
 *     in, but the bad codes are not STALE, so this fixed nothing on its own;
 *   - the median: dropped the bad-read rate from ~13% to ~2.5%, but a burst that
 *     covers the start of the sequence can spoil five of eight samples and take
 *     the middle one with it.
 *
 * Measuring this needs patience: two runs of the SAME code gave 12.5% and 2.5%,
 * so a sample of twenty cannot tell those apart. Use 100+ before concluding
 * anything about a change here.
 *
 * It matters beyond cosmetics: the formula is 41004000 - 48705*raw, so a LOW
 * code reads HOT. The same glitch in the other direction would trip the
 * ledcenter temp_alert threshold on nothing at all.
 */
static int pvt_read_temp_direct(struct bcm4908_pvt *pvt, u32 *out)
{
	u32 ctrl = (PVT_SEL_TEMPERATURE << PVT_CTRL_SEL_SHIFT) |
		   PVT_CTRL_CLK_EN | PVT_CTRL_PWR_ON;
	u32 s[PVT_SAMPLES];
	u32 orig_ascan, d, key;
	int i, j, guard, good = 0;

	mutex_lock(&pvt->lock);

	orig_ascan = readl(pvt->base + PVT_ASCAN_CFG);
	writel(orig_ascan & ~1u, pvt->base + PVT_ASCAN_CFG);	/* disable auto-scan */

	writel(ctrl, pvt->base + PVT_CONTROL);			/* select + power up */
	udelay(50);
	writel(ctrl | PVT_CTRL_RSTB, pvt->base + PVT_CONTROL);	/* release reset */

	/* Let the ADC settle before believing anything it says. One discarded
	 * read was not enough - see the bit-5 note in the function comment.
	 */
	for (i = 0; i < PVT_SETTLE_READS; i++) {
		readl(pvt->base + PVT_DATA);
		udelay(10);
	}

	for (i = 0; i < PVT_SAMPLES; i++) {
		for (guard = 0; guard < 100; guard++) {
			d = readl(pvt->base + PVT_DATA);
			if (!(d & PVT_DATA_STALE))
				break;
			udelay(10);
		}
		if (d & PVT_DATA_STALE)		/* never completed - not a reading */
			continue;

		s[good++] = d & PVT_ADC_MASK;
	}

	writel(orig_ascan, pvt->base + PVT_ASCAN_CFG);		/* restore */
	mutex_unlock(&pvt->lock);

	if (!good)
		return -EIO;

	/* Insertion sort - PVT_SAMPLES is 8, so this is cheaper than anything
	 * clever and has no worst case worth worrying about.
	 */
	for (i = 1; i < good; i++) {
		key = s[i];
		for (j = i - 1; j >= 0 && s[j] > key; j--)
			s[j + 1] = s[j];
		s[j + 1] = key;
	}

	*out = s[good / 2];
	return 0;
}

/* The PMC takes the reading (GetPVT); median of PVT_PMC_SAMPLES into *out.
 * Returns 0, -ENODEV when no PMC answers on the mailbox, or another error.
 */
static int pvt_read_temp_pmc(u32 *out)
{
	u32 s[PVT_PMC_SAMPLES], t;
	int i, j, err;

	for (i = 0; i < PVT_PMC_SAMPLES; i++) {
		err = bcm_pmb_get_pvt(PVT_SEL_TEMPERATURE, &s[i]);
		if (err)
			return err;
	}

	for (i = 1; i < PVT_PMC_SAMPLES; i++)
		for (j = i; j > 0 && s[j - 1] > s[j]; j--) {
			t = s[j];
			s[j] = s[j - 1];
			s[j - 1] = t;
		}

	*out = s[PVT_PMC_SAMPLES / 2];
	return 0;
}

static int pvt_read_temp_raw(struct bcm4908_pvt *pvt, u32 *out)
{
	int err = pvt_read_temp_pmc(out);

	if (err == -ENODEV)
		return pvt_read_temp_direct(pvt, out);
	return err;
}

static int bcm4908_pvt_read(struct device *dev, enum hwmon_sensor_types type,
			    u32 attr, int channel, long *val)
{
	struct bcm4908_pvt *pvt = dev_get_drvdata(dev);
	u32 raw;
	int ret;

	if (type != hwmon_temp)
		return -EOPNOTSUPP;

	switch (attr) {
	case hwmon_temp_input:
		/* Report the error rather than a made-up number: a reader that
		 * sees -EIO can skip the sample, one that sees a plausible-
		 * looking temperature cannot.
		 */
		ret = pvt_read_temp_raw(pvt, &raw);
		if (ret)
			return ret;
		break;
	case hwmon_temp_max:	raw = readl(pvt->base + PVT_WARN_TEMP);		break;
	case hwmon_temp_crit:	raw = readl(pvt->base + PVT_RESET_TEMP);		break;
	default:		return -EOPNOTSUPP;
	}

	/* sanity-clamp; NEVER fabricate/trip on a bad reading */
	*val = clamp(pvt_raw_to_mc(raw), -40000L, 150000L);
	return 0;
}

static umode_t bcm4908_pvt_is_visible(const void *d, enum hwmon_sensor_types type,
				      u32 attr, int channel)
{
	return (type == hwmon_temp) ? 0444 : 0;
}

static const struct hwmon_channel_info * const bcm4908_pvt_info[] = {
	HWMON_CHANNEL_INFO(temp, HWMON_T_INPUT | HWMON_T_MAX | HWMON_T_CRIT),
	NULL
};

static const struct hwmon_ops bcm4908_pvt_hwmon_ops = {
	.is_visible = bcm4908_pvt_is_visible,
	.read = bcm4908_pvt_read,
};

static const struct hwmon_chip_info bcm4908_pvt_chip = {
	.ops = &bcm4908_pvt_hwmon_ops,
	.info = bcm4908_pvt_info,
};

static int bcm4908_pvt_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct bcm4908_pvt *pvt;
	struct device *hwmon;
	u32 raw;

	pvt = devm_kzalloc(dev, sizeof(*pvt), GFP_KERNEL);
	if (!pvt)
		return -ENOMEM;

	pvt->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(pvt->base))
		return PTR_ERR(pvt->base);

	mutex_init(&pvt->lock);

	if (pvt_read_temp_raw(pvt, &raw))
		dev_info(dev, "SoC temp unavailable (warn=%ld reset=%ld)\n",
			 pvt_raw_to_mc(readl(pvt->base + PVT_WARN_TEMP)),
			 pvt_raw_to_mc(readl(pvt->base + PVT_RESET_TEMP)));
	else
		dev_info(dev, "SoC temp %ld mC (warn=%ld reset=%ld)\n",
			 pvt_raw_to_mc(raw),
			 pvt_raw_to_mc(readl(pvt->base + PVT_WARN_TEMP)),
			 pvt_raw_to_mc(readl(pvt->base + PVT_RESET_TEMP)));

	hwmon = devm_hwmon_device_register_with_info(dev, "bcm4908_pvtmon", pvt,
						     &bcm4908_pvt_chip, NULL);
	return PTR_ERR_OR_ZERO(hwmon);
}

static const struct of_device_id bcm4908_pvt_of_match[] = {
	{ .compatible = "brcm,bcm4908-pvtmon" },
	{ }
};
MODULE_DEVICE_TABLE(of, bcm4908_pvt_of_match);

static struct platform_driver bcm4908_pvt_driver = {
	.probe = bcm4908_pvt_probe,
	.driver = {
		.name = "bcm4908-pvtmon",
		.of_match_table = bcm4908_pvt_of_match,
	},
};
module_platform_driver(bcm4908_pvt_driver);

MODULE_DESCRIPTION("BCM4908 PVTMON temperature, read by the PMC (hwmon)");
MODULE_LICENSE("GPL");
