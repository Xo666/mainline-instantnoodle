// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2024, Teguh Sobirin <teguh@sobir.in>.
 *
 * This driver is for the switch-mode battery charger power delivery
 * and boost hardware found in pm8150b and related PMICs.
 * This work based on pmi8998 charger driver by 
 * Caleb Connolly <caleb.connolly@linaro.org>
 * Should be merged with the existing charger driver in the future.
 */

#include <linux/bits.h>
#include <linux/devm-helpers.h>
#include <linux/iio/consumer.h>
#include <linux/interrupt.h>
#include <linux/kernel.h>
#include <linux/minmax.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/pm.h>
#include <linux/pm_wakeirq.h>
#include <linux/of.h>
#include <linux/power_supply.h>
#include <linux/regmap.h>
#include <linux/types.h>
#include <linux/workqueue.h>

/* clang-format off */
#define BATTERY_CHARGER_STATUS_1			0x06
#define ICL_INCR_REQ_FOR_PRECHG_BIT			BIT(7)
#define ZERO_CHARGE_CURRENT_BIT				BIT(6)
#define STEP_CHARGING_STATUS_SHIFT			3
#define STEP_CHARGING_STATUS_MASK			GENMASK(5, 3)
#define BATTERY_CHARGER_STATUS_MASK			GENMASK(2, 0)

#define BATTERY_CHARGER_STATUS_2			0x07
#define DROP_IN_BATTERY_VOLTAGE_REFERENCE_BIT		BIT(7)
#define VBATT_LTET_RECHARGE_BIT				BIT(6)
#define VBATT_GTET_INHIBIT_BIT				BIT(5)
#define VBATT_GTET_FLOAT_VOLTAGE_BIT			BIT(4)
#define BATT_GT_FULL_ON_BIT				BIT(3)
#define CHARGER_ERROR_STATUS_SFT_EXPIRE_BIT		BIT(2)
#define CHARGER_ERROR_STATUS_BAT_OV_BIT			BIT(1)
#define CHARGER_ERROR_STATUS_BAT_TERM_MISSING_BIT	BIT(0)

#define BATTERY_CHARGER_STATUS_4		0x0A
#define CHARGE_CURRENT_REFERENCE_MASK		GENMASK(7, 0)

#define BATTERY_CHARGER_STATUS_7_REG		0x0D
#define BAT_TEMP_STATUS_SOFT_LIMIT_MASK		GENMASK(5, 4)
#define BAT_TEMP_STATUS_HOT_SOFT_BIT		BIT(5)
#define BAT_TEMP_STATUS_COLD_SOFT_BIT		BIT(4)
#define BAT_TEMP_STATUS_HARD_LIMIT_MASK		GENMASK(3, 2)
#define BAT_TEMP_STATUS_TOO_HOT_BIT		BIT(3)
#define BAT_TEMP_STATUS_TOO_COLD_BIT		BIT(2)
#define BAT_TEMP_STATUS_TOO_HOT_AFP_BIT		BIT(1)
#define BAT_TEMP_STATUS_TOO_COLD_AFP_BIT	BIT(0)

#define CHARGING_ENABLE_CMD			0x42
#define CHARGING_ENABLE_CMD_BIT			BIT(0)
#define CHARGING_ENABLE_POF_BIT			BIT(1)

#define CHGR_CFG2				0x51
#define EN_FAVOR_IN_BIT				BIT(5)
#define BAT_OV_ECC_BIT				BIT(4)
#define I_TERM_BIT				BIT(3)
#define AUTO_RECHG_BIT				BIT(2)
#define SOC_BASED_RECHG_BIT			BIT(1)
#define CHARGER_INHIBIT_BIT			BIT(0)

#define PRE_CHARGE_CURRENT_CFG			0x60
#define PRE_CHARGE_CURRENT_SETTING_MASK		GENMASK(2, 0)

#define FAST_CHARGE_CURRENT_CFG			0x61
#define FAST_CHARGE_CURRENT_SETTING_MASK	GENMASK(7, 0)

#define FLOAT_VOLTAGE_CFG			0x70
#define FLOAT_VOLTAGE_SETTING_MASK		GENMASK(7, 0)
#define FLOAT_VOLTAGE_MIN_UV			3600000
#define FLOAT_VOLTAGE_MAX_UV			4790000
#define FLOAT_VOLTAGE_STEP_UV			10000

#define CHARGE_RCHG_SOC_THRESHOLD_CFG_REG	0x7D
#define CHARGE_RCHG_SOC_THRESHOLD_CFG_MASK	GENMASK(7, 0)

#define FAST_CHARGE_SAFETY_TIMER_CFG		0xA2
#define FAST_CHARGE_SAFETY_TIMER_MASK		GENMASK(1, 0)
#define FAST_CHARGE_SAFETY_TIMER_768_MIN	2

#define ICL_STATUS				0x107
#define ICL_INPUT_CURRENT_LIMIT_MASK		GENMASK(7, 0)

#define AICL_STATUS				0x108
#define AICL_INPUT_CURRENT_LIMIT_MASK		GENMASK(7, 0)

#define POWER_PATH_STATUS				0x10B
#define P_PATH_INPUT_SS_DONE_BIT			BIT(7)
#define P_PATH_USBIN_SUSPEND_STS_BIT			BIT(6)
#define P_PATH_DCIN_SUSPEND_STS_BIT			BIT(5)
#define P_PATH_USE_USBIN_BIT				BIT(4)
#define P_PATH_USE_DCIN_BIT				BIT(3)
#define P_PATH_POWER_PATH_MASK				GENMASK(2, 1)
#define P_PATH_VALID_INPUT_POWER_SOURCE_STS_BIT		BIT(0)

#define OTG_CFG					0x153
#define OTG_RESERVED_BIT			BIT(7)
#define FAST_ROLE_SWAP_START_OPTION_BIT		BIT(6)
#define DIS_OTG_ON_TSD_BIT			BIT(5)
#define OTG_CFG_4_BIT				BIT(4)
#define EN_SOC_BASED_OTG_UVLO_BIT		BIT(3)
#define ENABLE_OTG_IN_DEBUG_MODE_BIT		BIT(2)
#define OTG_EN_SRC_CFG_BIT			BIT(1)
#define OTG_HICCUP_CNTR_RST_TIMER_SEL_BIT	BIT(0)

#define APSD_STATUS				0x307
#define APSD_STATUS_7_BIT			BIT(7)
#define HVDCP_CHECK_TIMEOUT_BIT			BIT(6)
#define SLOW_PLUGIN_TIMEOUT_BIT			BIT(5)
#define ENUMERATION_DONE_BIT			BIT(4)
#define VADP_CHANGE_DONE_AFTER_AUTH_BIT		BIT(3)
#define QC_AUTH_DONE_STATUS_BIT			BIT(2)
#define QC_CHARGER_BIT				BIT(1)
#define APSD_DTC_STATUS_DONE_BIT		BIT(0)

#define APSD_RESULT_STATUS			0x308
#define APSD_RESULT_STATUS_7_BIT		BIT(7)
#define APSD_RESULT_STATUS_MASK			GENMASK(6, 0)
#define QC_3P0_BIT				BIT(6)
#define QC_2P0_BIT				BIT(5)
#define FLOAT_CHARGER_BIT			BIT(4)
#define DCP_CHARGER_BIT				BIT(3)
#define CDP_CHARGER_BIT				BIT(2)
#define OCP_CHARGER_BIT				BIT(1)
#define SDP_CHARGER_BIT				BIT(0)

#define USBIN_INT_RT_STS_OFFSET			0x310
#define USBIN_PLUGIN_RT_STS_BIT			BIT(4)

#define USBIN_CMD_IL				0x340
#define USBIN_SUSPEND_BIT			BIT(0)

#define CMD_APSD				0x341
#define APSD_RERUN_BIT				BIT(0)

#define CMD_ICL_OVERRIDE			0x342
#define ICL_OVERRIDE_BIT			BIT(0)

#define TYPE_C_CFG				0x358
#define BC1P2_START_ON_CC_BIT			BIT(7)

#define HVDCP_PULSE_COUNT_MAX			0x35b
#define HVDCP_PULSE_COUNT_MAX_QC2_MASK		GENMASK(7, 6)

#define USBIN_ADAPTER_ALLOW_CFG			0x360
#define USBIN_ADAPTER_ALLOW_MASK		GENMASK(3, 0)

#define USBIN_OPTIONS_1_CFG			0x362
#define HVDCP_AUTH_ALG_EN_CFG_BIT		BIT(6)
#define HVDCP_AUTONOMOUS_MODE_EN_CFG_BIT	BIT(5)
#define BC1P2_SRC_DETECT_BIT			BIT(3)
#define HVDCP_EN_BIT				BIT(2)
#define HVDCP_NO_AUTH_QC3_CFG_BIT		BIT(1)

#define USBIN_LOAD_CFG				0x365
#define ICL_OVERRIDE_AFTER_APSD_BIT		BIT(4)
#define USBIN_AICL_STEP_TIMING_SEL_MASK		GENMASK(3, 2)
#define USBIN_IN_COLLAPSE_GF_SEL_MASK		GENMASK(1, 0)

#define USBIN_ICL_OPTIONS			0x366
#define CFG_USB3P0_SEL_BIT			BIT(2)
#define USB51_MODE_BIT				BIT(1)
#define USBIN_MODE_CHG_BIT			BIT(0)

#define USBIN_CURRENT_LIMIT_CFG			0x370
#define USBIN_CURRENT_LIMIT_MASK		GENMASK(7, 0)

#define USBIN_AICL_OPTIONS_CFG			0x380
#define SUSPEND_ON_COLLAPSE_USBIN_BIT		BIT(7)
#define USBIN_AICL_PERIODIC_RERUN_EN_BIT	BIT(4)
#define USBIN_AICL_ADC_EN_BIT			BIT(3)
#define USBIN_AICL_EN_BIT			BIT(2)

#define USBIN_5V_AICL_THRESHOLD_CFG		0x381
#define USBIN_5V_AICL_THRESHOLD_CFG_MASK	GENMASK(2, 0)

#define USBIN_CONT_AICL_THRESHOLD_CFG		0x384
#define USBIN_CONT_AICL_THRESHOLD_CFG_MASK	GENMASK(5, 0)

#define DCIN_CMD_IL				0x440
#define DCIN_SUSPEND_BIT			BIT(0)

#define TYPE_C_SNK_STATUS			0x506
#define DETECTED_SRC_TYPE_MASK			GENMASK(6, 0)
#define SNK_RP_STD_DAM_BIT			BIT(6)
#define SNK_RP_1P5_DAM_BIT			BIT(5)
#define SNK_RP_3P0_DAM_BIT			BIT(4)
#define SNK_DAM_MASK				GENMASK(6, 4)
#define SNK_DAM_500MA_BIT			BIT(6)
#define SNK_DAM_1500MA_BIT			BIT(5)
#define SNK_DAM_3000MA_BIT			BIT(4)
#define SNK_RP_STD_BIT				BIT(3)
#define SNK_RP_1P5_BIT				BIT(2)
#define SNK_RP_3P0_BIT				BIT(1)
#define SNK_RP_SHORT_BIT			BIT(0)

#define TYPE_C_MODE_CFG				0x544
#define TYPEC_TRY_MODE_MASK			GENMASK(4, 3)
#define EN_TRY_SNK_BIT				BIT(4)
#define EN_TRY_SRC_BIT				BIT(3)
#define TYPEC_POWER_ROLE_CMD_MASK		GENMASK(2, 0)
#define EN_SRC_ONLY_BIT				BIT(2)
#define EN_SNK_ONLY_BIT				BIT(1)
#define TYPEC_DISABLE_CMD_BIT			BIT(0)

#define TYPEC_TYPE_C_VCONN_CONTROL		0x546
#define VCONN_EN_ORIENTATION_BIT		BIT(2)
#define VCONN_EN_VALUE_BIT			BIT(1)
#define VCONN_EN_SRC_BIT			BIT(0)

#define TYPE_C_DEBUG_ACCESS_SINK		0x54a
#define TYPEC_DEBUG_ACCESS_SINK_MASK		GENMASK(4, 0)

#define DEBUG_ACCESS_SRC_CFG			0x54C
#define EN_UNORIENTED_DEBUG_ACCESS_SRC_BIT	BIT(0)

#define TYPE_C_EXIT_STATE_CFG			0x550
#define BYPASS_VSAFE0V_DURING_ROLE_SWAP_BIT	BIT(3)
#define SEL_SRC_UPPER_REF_BIT			BIT(2)
#define EXIT_SNK_BASED_ON_CC_BIT		BIT(0)

#define TYPE_C_INTERRUPT_EN_CFG_1			0x55e
#define TYPEC_LEGACY_CABLE_INT_EN_BIT			BIT(7)
#define TYPEC_NONCOMPLIANT_LEGACY_CABLE_INT_EN_BIT	BIT(6)
#define TYPEC_TRYSOURCE_DETECT_INT_EN_BIT		BIT(5)
#define TYPEC_TRYSINK_DETECT_INT_EN_BIT			BIT(4)
#define TYPEC_CCOUT_DETACH_INT_EN_BIT			BIT(3)
#define TYPEC_CCOUT_ATTACH_INT_EN_BIT			BIT(2)
#define TYPEC_VBUS_DEASSERT_INT_EN_BIT			BIT(1)
#define TYPEC_VBUS_ASSERT_INT_EN_BIT			BIT(0)

#define BARK_BITE_WDOG_PET			0x643
#define BARK_BITE_WDOG_PET_BIT			BIT(0)

#define WD_CFG					0x651
#define WATCHDOG_TRIGGER_AFP_EN_BIT		BIT(7)
#define BARK_WDOG_INT_EN_BIT			BIT(6)
#define BITE_WDOG_INT_EN_BIT			BIT(5)
#define SFT_AFTER_WDOG_IRQ_MASK			GENMASK(4, 3)
#define WDOG_IRQ_SFT_BIT			BIT(2)
#define WDOG_TIMER_EN_ON_PLUGIN_BIT		BIT(1)
#define WDOG_TIMER_EN_BIT			BIT(0)

#define SNARL_BARK_BITE_WD_CFG			0x653
#define BITE_WDOG_DISABLE_CHARGING_CFG_BIT	BIT(7)
#define SNARL_WDOG_TIMEOUT_MASK			GENMASK(6, 4)
#define BARK_WDOG_TIMEOUT_MASK			GENMASK(3, 2)
#define BITE_WDOG_TIMEOUT_MASK			GENMASK(1, 0)

#define AICL_RERUN_TIME_CFG			0x661
#define AICL_RERUN_TIME_MASK			GENMASK(1, 0)

#define SDP_CURRENT_UA			500000
#define CDP_CURRENT_UA			1500000
#define DCP_CURRENT_UA			2000000
#define CURRENT_MAX_UA			3000000

/* Fuel gauge of PM8150B, not relative to the charger base */
#define FG_BATT_SOC_EN_CTL		0x4046

/* End of charge with an external fuel gauge, as in the OnePlus 8 vendor driver */
#define FULL_CURRENT_UA			220000
#define FULL_VOLTAGE_MARGIN_UV		50000
#define RECHARGE_VOLTAGE_DROP_UV	100000
#define FULL_CHECK_COUNT		6
#define GAUGE_INTERVAL_MS		5000

/* Stop charging after this many failed readings of the external fuel gauge */
#define GAUGE_MAX_ERRORS		3

/* Battery current limit unless the source supplies 3 A */
#define SLOW_SOURCE_BATT_UA		2200000

/* Lower the current of a cold battery above HIGH and until below LOW */
#define COLD_BATT_HIGH_UV		4180000
#define COLD_BATT_LOW_UV		4080000

/* Go back to a milder temperature zone only after 2 C, in 0.1 C */
#define TEMP_HYSTERESIS			20

/* Attempts to get a charger type result before staying at SDP_CURRENT_UA */
#define APSD_MAX_RETRIES		5

/* pmi8150b registers represent current in increments of 1/40th of an amp */
#define CURRENT_SCALE_FACTOR		50000

/* The input current sense output is 0.2 V/A, so 1 uV stands for 5 uA */
#define USB_IN_I_UA_PER_UV		5
/* clang-format on */

/* BATTERY_CHARGER_STATUS_1, the SMB5 order differs from SMB2 */
enum charger_status {
	INHIBIT_CHARGE = 0,
	TRICKLE_CHARGE,
	PRE_CHARGE,
	FULLON_CHARGE,
	TAPER_CHARGE,
	TERMINATE_CHARGE,
	PAUSE_CHARGE,
	DISABLE_CHARGE,
};

struct smb5_register {
	u16 addr;
	u8 mask;
	u8 val;
};

/**
 * struct smb5_temp_zone - charging limits for a range of battery temperatures
 * @min_temp:		Lower end of the range in 0.1 C
 * @max_uv:		Voltage limit, 0 for the limit of the battery
 * @current_ua:		Battery current limit, 0 to stop charging
 * @high_uv_current_ua:	The same for a battery voltage above COLD_BATT_HIGH_UV
 * @health:		Reported health
 */
struct smb5_temp_zone {
	int min_temp;
	int max_uv;
	int current_ua;
	int high_uv_current_ua;
	int health;
};

/*
 * From the OnePlus 8 vendor device tree, for a USB PD source. The vendor
 * software also lowers the input current from 35 C on while the display is on.
 * The display state is not known here, so always use a lower current.
 */
static const struct smb5_temp_zone smb5_temp_zones[] = {
	{ INT_MIN, 3980000, 0, 0, POWER_SUPPLY_HEALTH_COLD },
	{ -20, 3980000, 300000, 300000, POWER_SUPPLY_HEALTH_COOL },
	{ 0, 0, 1850000, 1100000, POWER_SUPPLY_HEALTH_COOL },
	{ 50, 0, 2600000, 1850000, POWER_SUPPLY_HEALTH_GOOD },
	{ 120, 0, 3000000, 3000000, POWER_SUPPLY_HEALTH_GOOD },
	{ 350, 0, 2000000, 2000000, POWER_SUPPLY_HEALTH_GOOD },
	{ 450, 4130000, 1100000, 1100000, POWER_SUPPLY_HEALTH_WARM },
	{ 500, 4130000, 0, 0, POWER_SUPPLY_HEALTH_OVERHEAT },
};

#define TEMP_ZONE_NORMAL		4
#define TEMP_ZONE_WARM			6

/**
 * struct smb5_chip - smb5 chip structure
 * @dev:		Device reference for power_supply
 * @name:		The platform device name
 * @base:		Base address for smb5 registers
 * @regmap:		Register map
 * @batt_info:		Battery data from DT
 * @status_change_work: Worker to handle plug/unplug events
 * @apsd_retries:	Charger detection retries since the last plug event
 * @initialized:	Probe is done, status_change_work may be scheduled
 * @max_uv:		Current battery voltage limit
 * @current_ua:		Current battery current limit, 0 if not set yet
 * @external_gauge:	The battery is measured by another fuel gauge
 * @gauge:		External fuel gauge, NULL until it is available
 * @gauge_work:		Worker to control the charge with an external fuel gauge
 * @gauge_errors:	Consecutive failed readings of the fuel gauge
 * @full_count:		Consecutive checks that found the battery full
 * @full:		Charging was stopped because the battery is full
 * @temp_zone:		Index of the battery temperature in smb5_temp_zones
 * @temp_stop:		Charging was stopped because of the battery temperature
 * @high_uv:		The battery voltage is high for a cold battery
 * @cable_irq:		USB plugin IRQ
 * @wakeup_enabled:	If the cable IRQ will cause a wakeup
 * @usb_in_i_chan:	USB_IN current measurement channel
 * @usb_in_v_chan:	USB_IN voltage measurement channel
 * @chg_psy:		Charger power supply instance
 */
struct smb5_chip {
	struct device *dev;
	const char *name;
	unsigned int base;
	struct regmap *regmap;
	struct power_supply_battery_info *batt_info;

	struct delayed_work status_change_work;
	unsigned int apsd_retries;
	bool initialized;

	int max_uv;
	int current_ua;

	bool external_gauge;
	struct power_supply *gauge;
	struct delayed_work gauge_work;
	unsigned int gauge_errors;
	unsigned int full_count;
	bool full;
	unsigned int temp_zone;
	bool temp_stop;
	bool high_uv;

	int cable_irq;
	bool wakeup_enabled;

	struct iio_channel *usb_in_i_chan;
	struct iio_channel *usb_in_v_chan;

	struct power_supply *chg_psy;
};

static enum power_supply_property smb5_properties[] = {
	POWER_SUPPLY_PROP_MANUFACTURER,
	POWER_SUPPLY_PROP_MODEL_NAME,
	POWER_SUPPLY_PROP_CURRENT_MAX,
	POWER_SUPPLY_PROP_CURRENT_NOW,
	POWER_SUPPLY_PROP_VOLTAGE_NOW,
	POWER_SUPPLY_PROP_STATUS,
	POWER_SUPPLY_PROP_HEALTH,
	POWER_SUPPLY_PROP_ONLINE,
	POWER_SUPPLY_PROP_USB_TYPE,
};

static int smb5_get_prop_usb_online(struct smb5_chip *chip, int *val)
{
	unsigned int stat;
	int rc;

	rc = regmap_read(chip->regmap, chip->base + USBIN_INT_RT_STS_OFFSET, &stat);
	if (rc < 0) {
		dev_err(chip->dev, "Couldn't read USBIN_RT_STS rc=%d\n", rc);
		return rc;
	}

	*val = !!(stat & USBIN_PLUGIN_RT_STS_BIT);
	return 0;
}

/*
 * Qualcomm "automatic power source detection" aka APSD
 * tells us what type of charger we're connected to. Returns -EAGAIN while
 * the detection is still running.
 */
static int smb5_apsd_get_charger_type(struct smb5_chip *chip, int *val)
{
	unsigned int apsd_stat, stat;
	int usb_online = 0;
	int rc;

	rc = smb5_get_prop_usb_online(chip, &usb_online);
	if (!usb_online) {
		*val = POWER_SUPPLY_USB_TYPE_UNKNOWN;
		return rc;
	}

	rc = regmap_read(chip->regmap, chip->base + APSD_STATUS, &apsd_stat);
	if (rc < 0) {
		dev_err(chip->dev, "Failed to read apsd status, rc = %d", rc);
		return rc;
	}
	if (!(apsd_stat & APSD_DTC_STATUS_DONE_BIT)) {
		dev_dbg(chip->dev, "Apsd not ready\n");
		return -EAGAIN;
	}

	rc = regmap_read(chip->regmap, chip->base + APSD_RESULT_STATUS, &stat);
	if (rc < 0) {
		dev_err(chip->dev, "Failed to read apsd result, rc = %d", rc);
		return rc;
	}

	stat &= APSD_RESULT_STATUS_MASK;

	if (stat & CDP_CHARGER_BIT){
		*val = POWER_SUPPLY_USB_TYPE_CDP;
	} else if (stat & DCP_CHARGER_BIT){
		*val = POWER_SUPPLY_USB_TYPE_DCP;
	} else if (stat & QC_2P0_BIT){
		*val = POWER_SUPPLY_USB_TYPE_DCP;
	} else if (stat & QC_3P0_BIT){
		*val = POWER_SUPPLY_USB_TYPE_DCP;
	} else if (stat & SDP_CHARGER_BIT) {
		*val = POWER_SUPPLY_USB_TYPE_SDP;
	} else {
		/*
		 * OCP or FLOAT. When plugged in at runtime, a computer is
		 * reported as either one and a wall charger as OCP as well,
		 * so this does not tell how much the source can supply.
		 */
		*val = POWER_SUPPLY_USB_TYPE_UNKNOWN;
	}

	return 0;
}

static int smb5_get_prop_status(struct smb5_chip *chip, int *val)
{
	unsigned char stat[2];
	int usb_online = 0;
	int rc;

	rc = smb5_get_prop_usb_online(chip, &usb_online);
	if (!usb_online) {
		*val = POWER_SUPPLY_STATUS_DISCHARGING;
		return rc;
	}

	if (chip->full) {
		*val = POWER_SUPPLY_STATUS_FULL;
		return 0;
	}

	rc = regmap_bulk_read(chip->regmap,
			      chip->base + BATTERY_CHARGER_STATUS_1, &stat, 2);
	if (rc < 0) {
		dev_err(chip->dev, "Failed to read charging status ret=%d\n",
			rc);
		return rc;
	}

	if (stat[1] & CHARGER_ERROR_STATUS_BAT_OV_BIT) {
		*val = POWER_SUPPLY_STATUS_NOT_CHARGING;
		return 0;
	}

	stat[0] = stat[0] & BATTERY_CHARGER_STATUS_MASK;

	switch (stat[0]) {
	case TRICKLE_CHARGE:
	case PRE_CHARGE:
	case FULLON_CHARGE:
	case TAPER_CHARGE:
		*val = POWER_SUPPLY_STATUS_CHARGING;
		return rc;
	case PAUSE_CHARGE:
	case DISABLE_CHARGE:
		*val = POWER_SUPPLY_STATUS_NOT_CHARGING;
		return rc;
	case TERMINATE_CHARGE:
	case INHIBIT_CHARGE:
		*val = POWER_SUPPLY_STATUS_FULL;
		return rc;
	default:
		*val = POWER_SUPPLY_STATUS_UNKNOWN;
		return rc;
	}
}

static inline int smb5_get_current_limit(struct smb5_chip *chip,
					 unsigned int *val)
{
	int rc = regmap_read(chip->regmap, chip->base + AICL_STATUS, val);

	if (rc >= 0)
		*val *= CURRENT_SCALE_FACTOR;	
	return rc;
}

static int smb5_set_current_limit(struct smb5_chip *chip, unsigned int val)
{
	unsigned char val_raw;

	if (val > 4950000) {
		dev_err(chip->dev,
			"Can't set current limit higher than 4950000uA");
		return -EINVAL;
	}
	val_raw = val / CURRENT_SCALE_FACTOR;

	return regmap_write(chip->regmap, chip->base + USBIN_CURRENT_LIMIT_CFG,
		val_raw);
}

/*
 * Current offered through USB Power Delivery or the Type-C Rp level. Returns 0
 * if the source only advertises default USB power, or if there is no Type-C
 * port controller to ask.
 */
static unsigned int smb5_get_typec_limit(struct smb5_chip *chip)
{
	union power_supply_propval val;
	int rc;

	rc = power_supply_get_property_from_supplier(chip->chg_psy,
						     POWER_SUPPLY_PROP_CURRENT_MAX,
						     &val);
	if (rc < 0 || val.intval <= 0)
		return 0;

	return min_t(unsigned int, val.intval, CURRENT_MAX_UA);
}

static void smb5_status_change_work(struct work_struct *work)
{
	unsigned int charger_type, current_ua, typec_ua, stat;
	int usb_online = 0;
	int count, rc;
	struct smb5_chip *chip;

	chip = container_of(work, struct smb5_chip, status_change_work.work);

	smb5_get_prop_usb_online(chip, &usb_online);
	if (!usb_online)
		return;

	for (count = 0; count < 3; count++) {
		dev_dbg(chip->dev, "get charger type retry %d\n", count);
		rc = smb5_apsd_get_charger_type(chip, &charger_type);
		if (rc != -EAGAIN)
			break;
		msleep(100);
	}

	typec_ua = smb5_get_typec_limit(chip);

	if (rc < 0) {
		/* Never draw more than any USB port supplies on a guess */
		current_ua = typec_ua ?: SDP_CURRENT_UA;
		smb5_set_current_limit(chip, current_ua);

		if (rc != -EAGAIN) {
			dev_err(chip->dev, "get charger type failed: %d\n", rc);
			return;
		}

		if (chip->apsd_retries >= APSD_MAX_RETRIES) {
			dev_warn(chip->dev,
				 "charger detection did not finish, staying at %u mA\n",
				 current_ua / 1000);
			return;
		}

		/* Let a running detection finish before restarting it */
		if (chip->apsd_retries++)
			regmap_update_bits(chip->regmap, chip->base + CMD_APSD,
					   APSD_RERUN_BIT, APSD_RERUN_BIT);
		schedule_delayed_work(&chip->status_change_work,
				      msecs_to_jiffies(1000));
		return;
	}

	switch (charger_type) {
	case POWER_SUPPLY_USB_TYPE_CDP:
		current_ua = CDP_CURRENT_UA;
		break;
	case POWER_SUPPLY_USB_TYPE_DCP:
		current_ua = DCP_CURRENT_UA;
		break;
	case POWER_SUPPLY_USB_TYPE_SDP:
	default:
		current_ua = SDP_CURRENT_UA;
		break;
	}

	/* USB-C gives PD and Rp advertisements precedence over BC1.2 */
	if (typec_ua)
		current_ua = typec_ua;

	smb5_set_current_limit(chip, current_ua);
	if (!regmap_read(chip->regmap, chip->base + APSD_RESULT_STATUS, &stat))
		dev_info(chip->dev,
			 "APSD result 0x%02x, USB-C %u mA, input limit %u mA\n",
			 stat, typec_ua / 1000, current_ua / 1000);
	power_supply_changed(chip->chg_psy);
}

/* The battery may be above a limit that was lowered for its temperature */
static bool smb5_voltage_limit_lowered(struct smb5_chip *chip)
{
	return chip->batt_info &&
	       chip->max_uv < chip->batt_info->voltage_max_design_uv;
}

static int smb5_set_float_voltage(struct smb5_chip *chip, int uv)
{
	unsigned int code;
	int rc;

	if (uv < FLOAT_VOLTAGE_MIN_UV || uv > FLOAT_VOLTAGE_MAX_UV)
		return dev_err_probe(chip->dev, -EINVAL,
				     "unsupported battery voltage limit %d uV\n",
				     uv);

	/* Round down, the battery limit must never be exceeded */
	code = (uv - FLOAT_VOLTAGE_MIN_UV) / FLOAT_VOLTAGE_STEP_UV;
	rc = regmap_update_bits(chip->regmap, chip->base + FLOAT_VOLTAGE_CFG,
				FLOAT_VOLTAGE_SETTING_MASK, code);
	if (rc < 0)
		return dev_err_probe(chip->dev, rc, "Couldn't set vbat max\n");

	rc = regmap_read(chip->regmap, chip->base + FLOAT_VOLTAGE_CFG, &code);
	if (rc < 0)
		return dev_err_probe(chip->dev, rc, "Couldn't read vbat max\n");

	dev_info(chip->dev, "float voltage %u mV\n",
		 (FLOAT_VOLTAGE_MIN_UV + code * FLOAT_VOLTAGE_STEP_UV) / 1000);

	return 0;
}

static int smb5_enable_charging(struct smb5_chip *chip, bool enable)
{
	int rc;

	rc = regmap_update_bits(chip->regmap, chip->base + CHARGING_ENABLE_CMD,
				CHARGING_ENABLE_CMD_BIT,
				enable ? CHARGING_ENABLE_CMD_BIT : 0);
	if (rc < 0)
		dev_err(chip->dev, "Couldn't %s charging rc=%d\n",
			enable ? "start" : "stop", rc);

	return rc;
}

static void smb5_set_full(struct smb5_chip *chip, bool full)
{
	chip->full_count = 0;
	if (chip->full == full)
		return;

	if (smb5_enable_charging(chip, !full && !chip->temp_stop) < 0)
		return;

	chip->full = full;
	dev_info(chip->dev, "%s\n", full ? "battery full, charging stopped" :
					   "charging enabled again");
	power_supply_changed(chip->chg_psy);
}

static void smb5_set_temp_stop(struct smb5_chip *chip, bool stop)
{
	if (chip->temp_stop == stop)
		return;

	if (smb5_enable_charging(chip, !stop && !chip->full) < 0)
		return;

	chip->full_count = 0;
	chip->temp_stop = stop;
	dev_info(chip->dev, "charging %s by battery temperature\n",
		 stop ? "stopped" : "allowed again");
	power_supply_changed(chip->chg_psy);
}

static void smb5_set_battery_limits(struct smb5_chip *chip, int max_uv,
				    int current_ua)
{
	int rc;

	if (chip->max_uv != max_uv && !smb5_set_float_voltage(chip, max_uv))
		chip->max_uv = max_uv;

	if (chip->current_ua == current_ua)
		return;

	rc = regmap_write(chip->regmap, chip->base + FAST_CHARGE_CURRENT_CFG,
			  current_ua / CURRENT_SCALE_FACTOR);
	if (rc < 0) {
		dev_err(chip->dev, "Couldn't set battery current rc=%d\n", rc);
		return;
	}

	chip->current_ua = current_ua;
	dev_info(chip->dev, "battery current limit %d mA\n", current_ua / 1000);
}

/* Follow a more extreme temperature at once, but go back with a hysteresis */
static unsigned int smb5_find_temp_zone(unsigned int zone, int temp)
{
	while (zone > 0 && temp < smb5_temp_zones[zone].min_temp -
	       (zone > TEMP_ZONE_NORMAL ? TEMP_HYSTERESIS : 0))
		zone--;

	while (zone < ARRAY_SIZE(smb5_temp_zones) - 1 &&
	       temp >= smb5_temp_zones[zone + 1].min_temp +
	       (zone < TEMP_ZONE_NORMAL ? TEMP_HYSTERESIS : 0))
		zone++;

	return zone;
}

static void smb5_update_temp_limits(struct smb5_chip *chip, int uv, int temp)
{
	int max_uv = chip->batt_info->voltage_max_design_uv;
	const struct smb5_temp_zone *zone;
	unsigned int index;
	int current_ua;

	index = smb5_find_temp_zone(chip->temp_zone, temp);
	zone = &smb5_temp_zones[index];
	if (index != chip->temp_zone) {
		chip->temp_zone = index;
		dev_info(chip->dev, "battery temperature %s%d.%d C\n",
			 temp < 0 ? "-" : "", abs(temp) / 10, abs(temp) % 10);
		power_supply_changed(chip->chg_psy);
	}

	if (uv > COLD_BATT_HIGH_UV)
		chip->high_uv = true;
	else if (uv < COLD_BATT_LOW_UV)
		chip->high_uv = false;

	current_ua = chip->high_uv ? zone->high_uv_current_ua : zone->current_ua;
	if (smb5_get_typec_limit(chip) < CURRENT_MAX_UA)
		current_ua = min(current_ua, SLOW_SOURCE_BATT_UA);

	if (zone->max_uv)
		max_uv = min(max_uv, zone->max_uv);

	/* Lower the limits before charging is allowed again */
	if (current_ua)
		smb5_set_battery_limits(chip, max_uv, current_ua);
	smb5_set_temp_stop(chip, !current_ua);
}

static int smb5_read_gauge(struct smb5_chip *chip, int *uv, int *ua, int *temp)
{
	union power_supply_propval val;
	struct power_supply *gauge;
	int rc;

	if (!chip->gauge) {
		gauge = power_supply_get_by_reference(dev_fwnode(chip->dev),
						      "qcom,fuel-gauge");
		if (IS_ERR_OR_NULL(gauge))
			return -ENODEV;
		chip->gauge = gauge;
	}

	rc = power_supply_get_property(chip->gauge,
				       POWER_SUPPLY_PROP_VOLTAGE_NOW, &val);
	if (rc < 0)
		return rc;
	*uv = val.intval;

	rc = power_supply_get_property(chip->gauge,
				       POWER_SUPPLY_PROP_CURRENT_NOW, &val);
	if (rc < 0)
		return rc;
	*ua = val.intval;

	rc = power_supply_get_property(chip->gauge, POWER_SUPPLY_PROP_TEMP, &val);
	if (rc < 0)
		return rc;
	*temp = val.intval;

	return 0;
}

/*
 * The charger ends the charge on the current that the fuel gauge of the PMIC
 * measures. With an external fuel gauge that one is off, ask the other one.
 * It also knows the battery temperature, which the charger does not check.
 */
static void smb5_gauge_work(struct work_struct *work)
{
	struct smb5_chip *chip = container_of(work, struct smb5_chip,
					      gauge_work.work);
	int design_uv = chip->batt_info->voltage_max_design_uv;
	int uv, ua, temp, usb_online = 0;

	smb5_get_prop_usb_online(chip, &usb_online);
	if (!usb_online) {
		smb5_set_full(chip, false);
		return;
	}

	if (smb5_read_gauge(chip, &uv, &ua, &temp) < 0) {
		chip->full_count = 0;
		if (chip->gauge_errors < GAUGE_MAX_ERRORS)
			chip->gauge_errors++;
		if (chip->gauge_errors >= GAUGE_MAX_ERRORS) {
			dev_err_once(chip->dev, "Couldn't read the fuel gauge\n");
			smb5_set_temp_stop(chip, true);
		}
		goto out;
	}

	chip->gauge_errors = 0;
	smb5_update_temp_limits(chip, uv, temp);

	if (chip->full) {
		if (uv < chip->max_uv - RECHARGE_VOLTAGE_DROP_UV)
			smb5_set_full(chip, false);
	} else if (!chip->temp_stop && !smb5_voltage_limit_lowered(chip) &&
		   uv > design_uv - FULL_VOLTAGE_MARGIN_UV &&
		   abs(ua) <= FULL_CURRENT_UA) {
		if (++chip->full_count >= FULL_CHECK_COUNT)
			smb5_set_full(chip, true);
	} else {
		chip->full_count = 0;
	}

out:
	schedule_delayed_work(&chip->gauge_work,
			      msecs_to_jiffies(GAUGE_INTERVAL_MS));
}

static void smb5_put_gauge(void *data)
{
	struct smb5_chip *chip = data;

	if (chip->gauge)
		power_supply_put(chip->gauge);
}

static int smb5_init_external_gauge(struct smb5_chip *chip)
{
	int rc;

	chip->temp_zone = TEMP_ZONE_NORMAL;
	chip->external_gauge = device_property_present(chip->dev,
						       "qcom,fuel-gauge");
	if (!chip->external_gauge)
		return 0;

	/* It reads next to no current, which looks like the end of charge */
	rc = regmap_write(chip->regmap, FG_BATT_SOC_EN_CTL, 0);
	if (rc < 0)
		return dev_err_probe(chip->dev, rc,
				     "Couldn't disable the PMIC fuel gauge\n");

	rc = devm_add_action_or_reset(chip->dev, smb5_put_gauge, chip);
	if (rc < 0)
		return rc;

	return devm_delayed_work_autocancel(chip->dev, &chip->gauge_work,
					    smb5_gauge_work);
}

static int smb5_get_iio_chan(struct smb5_chip *chip, struct iio_channel *chan,
			     int *val)
{
	int rc;
	union power_supply_propval status;

	rc = power_supply_get_property(chip->chg_psy, POWER_SUPPLY_PROP_STATUS,
				       &status);
	if (rc < 0 || status.intval != POWER_SUPPLY_STATUS_CHARGING) {
		*val = 0;
		return 0;
	}

	if (IS_ERR(chan)) {
		dev_err(chip->dev, "Failed to chan, err = %li", PTR_ERR(chan));
		return PTR_ERR(chan);
	}

	return iio_read_channel_processed(chan, val);
}

static int smb5_get_prop_health(struct smb5_chip *chip, int *val)
{
	int rc, usb_online = 0;
	unsigned int stat;

	rc = regmap_read(chip->regmap, chip->base + BATTERY_CHARGER_STATUS_2,
			 &stat);
	if (rc < 0) {
		dev_err(chip->dev, "Couldn't read charger status rc=%d\n", rc);
		return rc;
	}

	if (stat & CHARGER_ERROR_STATUS_BAT_OV_BIT &&
	    !smb5_voltage_limit_lowered(chip)) {
		*val = POWER_SUPPLY_HEALTH_OVERVOLTAGE;
		return 0;
	}

	/* The fuel gauge is only checked while a cable is connected */
	smb5_get_prop_usb_online(chip, &usb_online);
	if (chip->external_gauge && usb_online) {
		if (chip->gauge_errors >= GAUGE_MAX_ERRORS)
			*val = POWER_SUPPLY_HEALTH_UNKNOWN;
		else
			*val = smb5_temp_zones[chip->temp_zone].health;
		return 0;
	}

	rc = regmap_read(chip->regmap, chip->base + BATTERY_CHARGER_STATUS_7_REG,
			 &stat);
	if (rc < 0) {
		dev_err(chip->dev, "Couldn't read charger status 7 rc=%d\n", rc);
		return rc;
	}

	if (stat & BAT_TEMP_STATUS_TOO_COLD_BIT)
		*val = POWER_SUPPLY_HEALTH_COLD;
	else if (stat & BAT_TEMP_STATUS_TOO_HOT_BIT)
		*val = POWER_SUPPLY_HEALTH_OVERHEAT;
	else if (stat & BAT_TEMP_STATUS_COLD_SOFT_BIT)
		*val = POWER_SUPPLY_HEALTH_COOL;
	else if (stat & BAT_TEMP_STATUS_HOT_SOFT_BIT)
		*val = POWER_SUPPLY_HEALTH_WARM;
	else
		*val = POWER_SUPPLY_HEALTH_GOOD;

	return 0;
}

static int smb5_get_property(struct power_supply *psy,
			     enum power_supply_property psp,
			     union power_supply_propval *val)
{
	struct smb5_chip *chip = power_supply_get_drvdata(psy);
	int rc;

	switch (psp) {
	case POWER_SUPPLY_PROP_MANUFACTURER:
		val->strval = "Qualcomm";
		return 0;
	case POWER_SUPPLY_PROP_MODEL_NAME:
		val->strval = chip->name;
		return 0;
	case POWER_SUPPLY_PROP_CURRENT_MAX:
		return smb5_get_current_limit(chip, &val->intval);
	case POWER_SUPPLY_PROP_CURRENT_NOW:
		rc = smb5_get_iio_chan(chip, chip->usb_in_i_chan, &val->intval);
		if (rc < 0)
			return rc;
		val->intval *= USB_IN_I_UA_PER_UV;
		return 0;
	case POWER_SUPPLY_PROP_VOLTAGE_NOW:
		return smb5_get_iio_chan(chip, chip->usb_in_v_chan,
					 &val->intval);
	case POWER_SUPPLY_PROP_ONLINE:
		return smb5_get_prop_usb_online(chip, &val->intval);
	case POWER_SUPPLY_PROP_STATUS:
		return smb5_get_prop_status(chip, &val->intval);
	case POWER_SUPPLY_PROP_HEALTH:
		return smb5_get_prop_health(chip, &val->intval);
	case POWER_SUPPLY_PROP_USB_TYPE:
		rc = smb5_apsd_get_charger_type(chip, &val->intval);
		if (rc == -EAGAIN) {
			/* An error would suppress the whole uevent */
			val->intval = POWER_SUPPLY_USB_TYPE_UNKNOWN;
			return 0;
		}
		return rc;
	default:
		dev_err(chip->dev, "invalid property: %d\n", psp);
		return -EINVAL;
	}
}

static int smb5_set_property(struct power_supply *psy,
			     enum power_supply_property psp,
			     const union power_supply_propval *val)
{
	struct smb5_chip *chip = power_supply_get_drvdata(psy);

	switch (psp) {
	case POWER_SUPPLY_PROP_CURRENT_MAX:
		return smb5_set_current_limit(chip, val->intval);
	default:
		dev_err(chip->dev, "No setter for property: %d\n", psp);
		return -EINVAL;
	}
}

static int smb5_property_is_writable(struct power_supply *psy,
				     enum power_supply_property psp)
{
	switch (psp) {
	case POWER_SUPPLY_PROP_CURRENT_MAX:
		return 1;
	default:
		return 0;
	}
}

static irqreturn_t smb5_handle_batt_overvoltage(int irq, void *data)
{
	struct smb5_chip *chip = data;
	unsigned int status;

	regmap_read(chip->regmap, chip->base + BATTERY_CHARGER_STATUS_2,
		    &status);

	if (status & CHARGER_ERROR_STATUS_BAT_OV_BIT) {
		/* The hardware stops charging automatically */
		if (!smb5_voltage_limit_lowered(chip))
			dev_err(chip->dev, "battery overvoltage detected\n");
		power_supply_changed(chip->chg_psy);
	}

	return IRQ_HANDLED;
}

static irqreturn_t smb5_handle_usb_plugin(int irq, void *data)
{
	struct smb5_chip *chip = data;

	/*
	 * The limit register keeps the value of the previous source. Go back
	 * to the safe default until the new one has been identified.
	 */
	smb5_set_current_limit(chip, SDP_CURRENT_UA);
	chip->apsd_retries = 0;

	power_supply_changed(chip->chg_psy);

	schedule_delayed_work(&chip->status_change_work,
			      msecs_to_jiffies(1500));
	if (chip->external_gauge)
		schedule_delayed_work(&chip->gauge_work,
				      msecs_to_jiffies(1500));

	return IRQ_HANDLED;
}

static irqreturn_t smb5_handle_usb_icl_change(int irq, void *data)
{
	struct smb5_chip *chip = data;

	power_supply_changed(chip->chg_psy);

	return IRQ_HANDLED;
}

static irqreturn_t smb5_handle_wdog_bark(int irq, void *data)
{
	struct smb5_chip *chip = data;
	int rc;

	power_supply_changed(chip->chg_psy);

	rc = regmap_write(chip->regmap, chip->base + BARK_BITE_WDOG_PET,
			  BARK_BITE_WDOG_PET_BIT);
	if (rc < 0)
		dev_err(chip->dev, "Couldn't pet the dog rc=%d\n", rc);

	return IRQ_HANDLED;
}

/* The Type-C port controller has a new contract or source advertisement */
static void smb5_external_power_changed(struct power_supply *psy)
{
	struct smb5_chip *chip = power_supply_get_drvdata(psy);

	if (chip->initialized)
		schedule_delayed_work(&chip->status_change_work, 0);
}

static const struct power_supply_desc smb5_psy_desc = {
	.name = "pmi8998_charger",
	.type = POWER_SUPPLY_TYPE_USB,
	.usb_types = BIT(POWER_SUPPLY_USB_TYPE_SDP) |
		     BIT(POWER_SUPPLY_USB_TYPE_CDP) |
 		     BIT(POWER_SUPPLY_USB_TYPE_DCP) |
		     BIT(POWER_SUPPLY_USB_TYPE_UNKNOWN),
	.properties = smb5_properties,
	.num_properties = ARRAY_SIZE(smb5_properties),
	.get_property = smb5_get_property,
	.set_property = smb5_set_property,
	.property_is_writeable = smb5_property_is_writable,
	.external_power_changed = smb5_external_power_changed,
};

/* Init sequence derived from vendor downstream driver */
static const struct smb5_register smb5_init_seq[] = {
	{ .addr = USBIN_CMD_IL, .mask = USBIN_SUSPEND_BIT, .val = 0 },
	{ .addr = AICL_RERUN_TIME_CFG, .mask = AICL_RERUN_TIME_MASK, .val = 0 },
	/*
	 * By default configure us as an upstream facing port
	 * FIXME: This will be handled by the type-c driver
	 */
	{ .addr = TYPE_C_MODE_CFG,
	  .mask = EN_TRY_SNK_BIT | EN_SNK_ONLY_BIT,
	  .val = EN_TRY_SNK_BIT },
	{ .addr = TYPEC_TYPE_C_VCONN_CONTROL,
	  .mask = VCONN_EN_ORIENTATION_BIT | VCONN_EN_SRC_BIT |
		  VCONN_EN_VALUE_BIT,
	  .val = VCONN_EN_SRC_BIT },
	{ .addr = DEBUG_ACCESS_SRC_CFG,
	  .mask = EN_UNORIENTED_DEBUG_ACCESS_SRC_BIT,
	  .val = EN_UNORIENTED_DEBUG_ACCESS_SRC_BIT },
	{ .addr = TYPE_C_EXIT_STATE_CFG,
	  .mask = SEL_SRC_UPPER_REF_BIT,
	  .val = SEL_SRC_UPPER_REF_BIT },
	/*
	 * Disable Type-C factory mode and stay in Attached.SRC state when VCONN
	 * over-current happens
	 */
	{ .addr = TYPE_C_CFG,
	  .mask = BC1P2_START_ON_CC_BIT,
	  .val = 0 },
	{ .addr = TYPE_C_DEBUG_ACCESS_SINK,
	  .mask = TYPEC_DEBUG_ACCESS_SINK_MASK,
	  .val = 0x17 },
	/* Configure VBUS for software control */
	{ .addr = OTG_CFG, .mask = OTG_EN_SRC_CFG_BIT, .val = 0 },
	/*
	 * Recharge at 98 % in units of 1/255. Only used if the recharge is
	 * based on the state of charge, by default it is based on VBAT.
	 */
	{ .addr = CHARGE_RCHG_SOC_THRESHOLD_CFG_REG,
	  .mask = CHARGE_RCHG_SOC_THRESHOLD_CFG_MASK,
	  .val = 250 },
	/* 384 minutes are too short for a full charge from a computer */
	{ .addr = FAST_CHARGE_SAFETY_TIMER_CFG,
	  .mask = FAST_CHARGE_SAFETY_TIMER_MASK,
	  .val = FAST_CHARGE_SAFETY_TIMER_768_MIN },
	/* Enable charging */
	{ .addr = CHARGING_ENABLE_CMD,
	  .mask = CHARGING_ENABLE_CMD_BIT,
	  .val = CHARGING_ENABLE_CMD_BIT },
	/* Enable BC1P2 Src detect */
	{ .addr = USBIN_OPTIONS_1_CFG,
	  .mask = BC1P2_SRC_DETECT_BIT,
	  .val = BC1P2_SRC_DETECT_BIT },
	/* Set the default SDP charger type to a 500ma USB 2.0 port */
	{ .addr = USBIN_ICL_OPTIONS,
	  .mask = USBIN_MODE_CHG_BIT,
	  .val = USBIN_MODE_CHG_BIT },
	{ .addr = CMD_ICL_OVERRIDE,
	  .mask = ICL_OVERRIDE_BIT,
	  .val = 0 },
	{ .addr = USBIN_LOAD_CFG,
	  .mask = ICL_OVERRIDE_AFTER_APSD_BIT,
	  .val = 0 },
	/* Disable watchdog */
	{ .addr = SNARL_BARK_BITE_WD_CFG, .mask = 0xff, .val = 0 },
	{ .addr = WD_CFG,
	  .mask = WATCHDOG_TRIGGER_AFP_EN_BIT | WDOG_TIMER_EN_ON_PLUGIN_BIT |
		  BARK_WDOG_INT_EN_BIT,
	  .val = 0 },
	/*
	 * Enable Automatic Input Current Limit, this will slowly ramp up the current
	 * When connected to a wall charger, and automatically stop when it detects
	 * the charger current limit (voltage drop?) or it reaches the programmed limit.
	 */
	{ .addr = USBIN_AICL_OPTIONS_CFG,
	  .mask = USBIN_AICL_PERIODIC_RERUN_EN_BIT | USBIN_AICL_ADC_EN_BIT
			| USBIN_AICL_EN_BIT | SUSPEND_ON_COLLAPSE_USBIN_BIT,
	  .val = USBIN_AICL_PERIODIC_RERUN_EN_BIT | USBIN_AICL_ADC_EN_BIT
			| USBIN_AICL_EN_BIT | SUSPEND_ON_COLLAPSE_USBIN_BIT },
};

static int smb5_init_hw(struct smb5_chip *chip)
{
	int rc, i;
	for (i = 0; i < ARRAY_SIZE(smb5_init_seq); i++) {
		dev_dbg(chip->dev, "%d: Writing 0x%02x to 0x%02x\n", i,
			smb5_init_seq[i].val, smb5_init_seq[i].addr);
		rc = regmap_update_bits(chip->regmap,
					chip->base + smb5_init_seq[i].addr,
					smb5_init_seq[i].mask,
					smb5_init_seq[i].val);
		if (rc < 0)
			return dev_err_probe(chip->dev, rc,
					     "%s: init command %d failed\n",
					     __func__, i);
	}
	return 0;
}

static int smb5_init_irq(struct smb5_chip *chip, int *irq, const char *name,
			 irqreturn_t (*handler)(int irq, void *data))
{
	int irqnum;
	int rc;

	irqnum = platform_get_irq_byname(to_platform_device(chip->dev), name);
	if (irqnum < 0)
		return irqnum;

	rc = devm_request_threaded_irq(chip->dev, irqnum, NULL, handler,
				       IRQF_ONESHOT, name, chip);
	if (rc < 0)
		return dev_err_probe(chip->dev, rc, "Couldn't request irq %s\n",
				     name);

	if (irq)
		*irq = irqnum;

	return 0;
}

static int smb5_probe(struct platform_device *pdev)
{
	struct power_supply_config supply_config = {};
	struct power_supply_desc *desc;
	struct smb5_chip *chip;
	int rc, irq;

	chip = devm_kzalloc(&pdev->dev, sizeof(*chip), GFP_KERNEL);
	if (!chip)
		return -ENOMEM;

	chip->dev = &pdev->dev;
	chip->name = pdev->name;

	chip->regmap = dev_get_regmap(pdev->dev.parent, NULL);
	if (!chip->regmap)
		return dev_err_probe(chip->dev, -ENODEV,
				     "failed to locate the regmap\n");

	rc = device_property_read_u32(chip->dev, "reg", &chip->base);
	if (rc < 0)
		return dev_err_probe(chip->dev, rc,
				     "Couldn't read base address\n");

	chip->usb_in_v_chan = devm_iio_channel_get(chip->dev, "usb_in_v_div_16");
	if (IS_ERR(chip->usb_in_v_chan))
		return dev_err_probe(chip->dev, PTR_ERR(chip->usb_in_v_chan),
				     "Couldn't get usb_in_v_div_16 IIO channel\n");

	chip->usb_in_i_chan = devm_iio_channel_get(chip->dev, "usb_in_i_uv");
	if (IS_ERR(chip->usb_in_i_chan)) {
		return dev_err_probe(chip->dev, PTR_ERR(chip->usb_in_i_chan),
				     "Couldn't get usb_in_i_uv IIO channel\n");
	}

	rc = smb5_init_hw(chip);
	if (rc < 0)
		return rc;

	supply_config.drv_data = chip;
	supply_config.fwnode = dev_fwnode(&pdev->dev);

	desc = devm_kzalloc(chip->dev, sizeof(smb5_psy_desc), GFP_KERNEL);
	if (!desc)
		return -ENOMEM;
	memcpy(desc, &smb5_psy_desc, sizeof(smb5_psy_desc));
	desc->name =
		devm_kasprintf(chip->dev, GFP_KERNEL, "%s-charger",
			       (const char *)device_get_match_data(chip->dev));
	if (!desc->name)
		return -ENOMEM;

	chip->chg_psy =
		devm_power_supply_register(chip->dev, desc, &supply_config);
	if (IS_ERR(chip->chg_psy))
		return dev_err_probe(chip->dev, PTR_ERR(chip->chg_psy),
				     "failed to register power supply\n");

	rc = power_supply_get_battery_info(chip->chg_psy, &chip->batt_info);
	if (rc)
		return dev_err_probe(chip->dev, rc,
				     "Failed to get battery info\n");

	rc = devm_delayed_work_autocancel(chip->dev, &chip->status_change_work,
					  smb5_status_change_work);
	if (rc)
		return dev_err_probe(chip->dev, rc,
				     "Failed to init status change work\n");

	rc = smb5_set_float_voltage(chip, chip->batt_info->voltage_max_design_uv);
	if (rc < 0)
		return rc;

	chip->max_uv = chip->batt_info->voltage_max_design_uv;

	rc = smb5_init_external_gauge(chip);
	if (rc < 0)
		return rc;

	rc = smb5_init_irq(chip, &irq, "bat-ov", smb5_handle_batt_overvoltage);
	if (rc < 0)
		return rc;

	rc = smb5_init_irq(chip, &chip->cable_irq, "usbin-plugin",
			   smb5_handle_usb_plugin);
	if (rc < 0)
		return rc;

	rc = smb5_init_irq(chip, &irq, "usbin-icl-change",
			   smb5_handle_usb_icl_change);
	if (rc < 0)
		return rc;
	rc = smb5_init_irq(chip, &irq, "wdog-bark", smb5_handle_wdog_bark);
	if (rc < 0)
		return rc;

	rc = dev_pm_set_wake_irq(chip->dev, chip->cable_irq);
	if (rc < 0)
		return dev_err_probe(chip->dev, rc, "Couldn't set wake irq\n");

	platform_set_drvdata(pdev, chip);

	/* Initialise charger state */
	chip->initialized = true;
	schedule_delayed_work(&chip->status_change_work, 0);
	if (chip->external_gauge)
		schedule_delayed_work(&chip->gauge_work, 0);

	return 0;
}

static const struct of_device_id smb5_match_id_table[] = {
	{ .compatible = "qcom,pm8150b-charger", .data = "pm8150b" },
	{ /* sentinal */ }
};
MODULE_DEVICE_TABLE(of, smb5_match_id_table);

static int smb5_suspend(struct device *dev)
{
	const struct smb5_temp_zone *zone = &smb5_temp_zones[TEMP_ZONE_WARM];
	struct smb5_chip *chip = dev_get_drvdata(dev);
	int current_ua = zone->current_ua;

	if (!chip->external_gauge)
		return 0;

	cancel_delayed_work_sync(&chip->gauge_work);

	/* Nothing checks the temperature now, use limits that suit up to 50 C */
	if (chip->current_ua)
		current_ua = min(current_ua, chip->current_ua);
	smb5_set_battery_limits(chip, min(zone->max_uv, chip->max_uv), current_ua);

	return 0;
}

static int smb5_resume(struct device *dev)
{
	struct smb5_chip *chip = dev_get_drvdata(dev);

	if (chip->external_gauge)
		schedule_delayed_work(&chip->gauge_work, 0);

	return 0;
}

static DEFINE_SIMPLE_DEV_PM_OPS(smb5_pm_ops, smb5_suspend, smb5_resume);

static struct platform_driver qcom_spmi_smb5 = {
	.probe = smb5_probe,
	.driver = {
		.name = "qcom-pm8150b-charger",
		.of_match_table = smb5_match_id_table,
		.pm = pm_sleep_ptr(&smb5_pm_ops),
		},
};

module_platform_driver(qcom_spmi_smb5);

MODULE_AUTHOR("Caleb Connolly <caleb.connolly@linaro.org>");
MODULE_DESCRIPTION("Qualcomm SMB5 Charger Driver");
MODULE_LICENSE("GPL");
