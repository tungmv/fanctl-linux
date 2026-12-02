// SPDX-License-Identifier: GPL-2.0
/*
 * fanctl: userspacecontrolled fan speed for Apple Silicon (macsmc-hwmon).
 *
 * Writes the SMC fan keys directly (F0Md/F0Tg, F1Md/F1Tg) using the
 * exported apple_smc_write() API — the same keys the macsmc-hwmon driver
 * uses when fan_control is enabled. This bypasses the DT gate that the
 * newer Aurora kernel applies to macsmc_hwmon_fans_request().
 *
 * WARNING: manual fan control is unsafe — the SMC firmware will not save
 * you from a bad fan curve. Writing speed = 0 or unloading the module
 * returns both fans to automatic SMC control.
 *
 * Usage:
 *   echo 50 > /sys/module/fanctl/parameters/speed   # 50% fan speed
 *   cat /sys/module/fanctl/parameters/speed
 *   echo 0  > /sys/module/fanctl/parameters/speed   # automatic (SMC)
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/device.h>
#include <linux/platform_device.h>
#include <linux/mfd/macsmc.h>
#include <linux/mutex.h>

MODULE_LICENSE("GPL");
MODULE_AUTHOR("fanctl");
MODULE_DESCRIPTION("Userspace fan control for Apple Silicon via SMC keys");

/* The struct macsmc_hwmon layout: struct device *dev; struct apple_smc *smc;
 * so smc is at driver_data + 8 bytes (confirmed by disassembly of the
 * in-tree driver). We avoid including the private struct definition. */
#define HWMON_SMC_OFFSET 8

struct fanctl_state {
	struct apple_smc *smc;
	struct device *hwmon_dev;
	unsigned int speed;   /* 0 = auto, 1..100 = percent */
	struct mutex lock;
};

static struct fanctl_state ctl;

/* SMC keys for fan 1 and fan 2 */
#define FAN_KEYS(n) \
	__SMC_KEY('F', #n[0], 'M', 'd'), __SMC_KEY('F', #n[0], 'T', 'g')

static inline u32 fan_mode_key(int fan)
{
	return __SMC_KEY('F', '0' + fan, 'M', 'd');
}

static inline u32 fan_target_key(int fan)
{
	return __SMC_KEY('F', '0' + fan, 'T', 'g');
}

static inline u32 fan_min_key(int fan)
{
	return __SMC_KEY('F', '0' + fan, 'M', 'n');
}

static inline u32 fan_max_key(int fan)
{
	return __SMC_KEY('F', '0' + fan, 'M', 'x');
}

/* Convert RPM to the IEEE-754 float bit pattern that the SMC 'flt' type
 * expects. Same encoding as macsmc_hwmon_write_f32() in the mainline driver. */
static u32 rpm_to_flt_bits(long rpm)
{
	u64 val;
	u32 fval = 0;
	int exp, neg = 0;

	if (rpm < 0) {
		neg = 1;
		val = -rpm;
	} else {
		val = rpm;
	}

	if (val) {
		exp = fls64(val) - 1;
		if (exp > 23)
			val >>= exp - 23;
		else
			val <<= 23 - exp;
		fval = ((u32)neg << 31) |
		       ((u32)(exp + 127) << 23) |
		       ((u32)val & 0x7fffff);
	}
	return fval;
}

/* Read back an SMC 'flt' value as RPM (integer part). */
static int flt_bits_to_rpm(u32 bits, long *rpm)
{
	int exp = (bits >> 23) & 0xff;
	u32 mant = bits & 0x7fffff;
	long v;

	if (exp == 0 || exp == 255)
		return -EINVAL;
	v = (long)(mant | 0x800000);
	/* exp - 127 - 23 */
	if (exp >= 127 + 23)
		v <<= (exp - 127 - 23);
	else
		v >>= (127 + 23 - exp);
	*rpm = (bits & 0x80000000) ? -v : v;
	return 0;
}

static int fanctl_read_key_flt(u32 key, long *val)
{
	u32 bits;
	int ret = apple_smc_read(ctl.smc, key, &bits, sizeof(bits));
	if (ret < 0)
		return ret;
	if (ret != sizeof(bits))
		return -EIO;
	return flt_bits_to_rpm(bits, val);
}

static int fanctl_set_fan(int fan, unsigned int percent)
{
	long min_rpm = 0, max_rpm = 0, target;
	u32 bits;
	u8 mode;
	int ret;

	/* 0 -> hand control back to SMC: clear mode, clear target */
	if (percent == 0) {
		mode = 0;
		ret = apple_smc_write(ctl.smc, fan_mode_key(fan), &mode, 1);
		if (ret < 0)
			return ret;
		bits = 0;
		return apple_smc_write(ctl.smc, fan_target_key(fan), &bits, 4);
	}

	if (percent > 100)
		return -EINVAL;

	/* Read the fan's allowed range from the SMC and clamp to it. */
	ret = fanctl_read_key_flt(fan_min_key(fan), &min_rpm);
	if (ret)
		return ret;
	ret = fanctl_read_key_flt(fan_max_key(fan), &max_rpm);
	if (ret)
		return ret;
	if (min_rpm <= 0 || max_rpm <= min_rpm)
		return -EINVAL;

	target = min_rpm + ((max_rpm - min_rpm) * percent) / 100;
	if (target > max_rpm)
		target = max_rpm;

	/* Enter manual mode first, then set target RPM. */
	mode = 1;
	ret = apple_smc_write(ctl.smc, fan_mode_key(fan), &mode, 1);
	if (ret < 0)
		return ret;

	bits = rpm_to_flt_bits(target);
	ret = apple_smc_write(ctl.smc, fan_target_key(fan), &bits, 4);
	if (ret < 0) {
		/* Best effort: restore automatic mode on failure */
		mode = 0;
		apple_smc_write(ctl.smc, fan_mode_key(fan), &mode, 1);
		return ret;
	}

	pr_info("fanctl: fan %d -> %u%% (%ld RPM)\n", fan + 1, percent, target);
	return 0;
}

static int fanctl_apply(unsigned int percent)
{
	int ret;

	if (percent > 100)
		return -EINVAL;

	mutex_lock(&ctl.lock);
	ret = fanctl_set_fan(0, percent);
	if (!ret)
		ret = fanctl_set_fan(1, percent);
	if (!ret)
		ctl.speed = percent;
	mutex_unlock(&ctl.lock);

	return ret;
}

static int fanctl_speed_set(const char *val, const struct kernel_param *kp)
{
	unsigned int pct;
	int ret = kstrtouint(val, 10, &pct);
	if (ret)
		return ret;
	return fanctl_apply(pct);
}

static int fanctl_speed_get(char *buffer, const struct kernel_param *kp)
{
	long rpm1 = 0, rpm2 = 0;

	if (ctl.smc &&
	    !fanctl_read_key_flt(fan_target_key(0), &rpm1) &&
	    !fanctl_read_key_flt(fan_target_key(1), &rpm2))
		return sysfs_emit(buffer, "%u fan1_target=%ld fan2_target=%ld\n",
				  ctl.speed, rpm1, rpm2);
	return sysfs_emit(buffer, "%u\n", ctl.speed);
}

static const struct kernel_param_ops fanctl_speed_ops = {
	.set = fanctl_speed_set,
	.get = fanctl_speed_get,
};

module_param_cb(speed, &fanctl_speed_ops, NULL, 0644);
MODULE_PARM_DESC(speed, "Fan speed percent (0=auto SMC, 1-100=manual)");

static int __init fanctl_init(void)
{
	struct device *dev;
	struct apple_smc **smc_ptr;

	dev = bus_find_device_by_name(&platform_bus_type, NULL, "macsmc-hwmon");
	if (!dev) {
		pr_err("fanctl: macsmc-hwmon device not found\n");
		return -ENODEV;
	}

	smc_ptr = (struct apple_smc **)((char *)dev_get_drvdata(dev) + HWMON_SMC_OFFSET);
	if (!smc_ptr || !*smc_ptr) {
		put_device(dev);
		pr_err("fanctl: could not get apple_smc pointer\n");
		return -ENODEV;
	}

	ctl.hwmon_dev = dev;
	ctl.smc = *smc_ptr;
	mutex_init(&ctl.lock);

	pr_info("fanctl: loaded (smc=%p), write speed 0..100 to control fans\n", ctl.smc);
	return 0;
}

static void __exit fanctl_exit(void)
{
	/* Always give the fans back to the SMC on unload. */
	fanctl_set_fan(0, 0);
	fanctl_set_fan(1, 0);
	put_device(ctl.hwmon_dev);
	pr_info("fanctl: unloaded, fans returned to SMC\n");
}

module_init(fanctl_init);
module_exit(fanctl_exit);
