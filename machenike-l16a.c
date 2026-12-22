// SPDX-License-Identifier: GPL-2.0-only
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/dmi.h>
#include <linux/hwmon.h>
#include <linux/input.h>
#include <linux/input/sparse-keymap.h>
#include <linux/kstrtox.h>
#include <linux/leds.h>
#include <linux/module.h>
#include <linux/notifier.h>
#include <linux/platform_profile.h>
#include <linux/slab.h>
#include <linux/sysfs.h>
#include <linux/wmi.h>

#define L16A_MODE_GUID		"99D89064-8D50-42BB-BEA9-155B2E5D0FCD"
#define L16A_EVENT_GUID		"8FAFC061-22DA-46E2-91DB-1FE3D7E5FF3C"
#define L16A_EC_GUID		"43B5A593-AD62-4257-8546-91B0797BEC1B"

#define L16A_METHOD_SET		1
#define L16A_METHOD_GET		2

#define L16A_MODE_BALANCED	0
#define L16A_MODE_PERFORMANCE	1
#define L16A_MODE_QUIET		2

#define L16A_EVENT_TOUCHPAD	0x02
#define L16A_EVENT_KBD_HIGH	0x07
#define L16A_EVENT_KBD_LOW	0x08
#define L16A_EVENT_KBD_OFF	0x09
#define L16A_EVENT_QUIET	0x11
#define L16A_EVENT_BALANCED	0x12
#define L16A_EVENT_PERFORMANCE	0x13
#define L16A_EVENT_CAMERA	0x30
#define L16A_EVENT_FN_LOCK	0x31
#define L16A_EVENT_FAN_BOOST	0x32

#define L16A_STATUS_ON		0x11
#define L16A_STATUS_OFF		0x22

#define L16A_EC_METHOD_READ	1
#define L16A_EC_METHOD_WRITE	2

#define L16A_EC_FAN1		0x218
#define L16A_EC_FAN2		0x298
#define L16A_EC_KBD_LEVEL	0x3e2
#define L16A_EC_FN_LOCK		0x41a

#define L16A_FAN_READ_TRIES	3

#define L16A_SETTLE_TRIES	10
#define L16A_SETTLE_MS		50

struct l16a_data {
	struct wmi_device *wdev;
	struct device *profile_dev;
	struct notifier_block nb;
};

struct l16a_ec_data {
	struct wmi_device *wdev;
	struct led_classdev kbd_led;
	struct notifier_block nb;
};

static BLOCKING_NOTIFIER_HEAD(l16a_event_chain);

static int l16a_call(struct wmi_device *wdev, u32 method, u32 arg, u32 *result)
{
	__le32 arg_le = cpu_to_le32(arg);
	const struct wmi_buffer in = {
		.length = sizeof(arg_le),
		.data = &arg_le,
	};
	struct wmi_buffer out = {};
	int ret;

	ret = wmidev_invoke_method(wdev, 0, method, &in, &out, sizeof(__le32));
	if (ret)
		return ret;

	*result = le32_to_cpup(out.data);
	kfree(out.data);
	return 0;
}

static int l16a_profile_get(struct device *dev, enum platform_profile_option *profile)
{
	struct l16a_data *data = dev_get_drvdata(dev);
	u32 mode;
	int ret;

	ret = l16a_call(data->wdev, L16A_METHOD_GET, 0, &mode);
	if (ret)
		return ret;

	switch (mode) {
	case L16A_MODE_QUIET:
		*profile = PLATFORM_PROFILE_QUIET;
		return 0;
	case L16A_MODE_BALANCED:
		*profile = PLATFORM_PROFILE_BALANCED;
		return 0;
	case L16A_MODE_PERFORMANCE:
		*profile = PLATFORM_PROFILE_PERFORMANCE;
		return 0;
	default:
		return -EIO;
	}
}

static int l16a_profile_set(struct device *dev, enum platform_profile_option profile)
{
	struct l16a_data *data = dev_get_drvdata(dev);
	u32 mode, result;
	int i, ret;

	switch (profile) {
	case PLATFORM_PROFILE_QUIET:
		mode = L16A_MODE_QUIET;
		break;
	case PLATFORM_PROFILE_BALANCED:
		mode = L16A_MODE_BALANCED;
		break;
	case PLATFORM_PROFILE_PERFORMANCE:
		mode = L16A_MODE_PERFORMANCE;
		break;
	default:
		return -EOPNOTSUPP;
	}

	ret = l16a_call(data->wdev, L16A_METHOD_SET, mode, &result);
	if (ret)
		return ret;
	if (result)
		return -EIO;

	for (i = 0; i < L16A_SETTLE_TRIES; i++) {
		msleep(L16A_SETTLE_MS);
		ret = l16a_call(data->wdev, L16A_METHOD_GET, 0, &result);
		if (ret)
			return ret;
		if (result == mode)
			return 0;
	}

	dev_warn(&data->wdev->dev, "mode %u not applied, still %u\n", mode, result);
	return -EIO;
}

static int l16a_profile_probe(void *drvdata, unsigned long *choices)
{
	__set_bit(PLATFORM_PROFILE_QUIET, choices);
	__set_bit(PLATFORM_PROFILE_BALANCED, choices);
	__set_bit(PLATFORM_PROFILE_PERFORMANCE, choices);
	return 0;
}

static const struct platform_profile_ops l16a_profile_ops = {
	.probe = l16a_profile_probe,
	.profile_get = l16a_profile_get,
	.profile_set = l16a_profile_set,
};

static int l16a_mode_changed(struct notifier_block *nb, unsigned long event, void *unused)
{
	struct l16a_data *data = container_of(nb, struct l16a_data, nb);

	switch (event) {
	case L16A_EVENT_QUIET:
	case L16A_EVENT_BALANCED:
	case L16A_EVENT_PERFORMANCE:
		platform_profile_notify(data->profile_dev);
		return NOTIFY_OK;
	default:
		return NOTIFY_DONE;
	}
}

static void l16a_unregister_notifier(void *nb)
{
	blocking_notifier_chain_unregister(&l16a_event_chain, nb);
}

static int l16a_mode_probe(struct wmi_device *wdev, const void *context)
{
	struct device *dev = &wdev->dev;
	struct l16a_data *data;
	int ret;

	data = devm_kzalloc(dev, sizeof(*data), GFP_KERNEL);
	if (!data)
		return -ENOMEM;

	data->wdev = wdev;
	data->profile_dev = devm_platform_profile_register(dev, "machenike-l16a", data,
							   &l16a_profile_ops);
	if (IS_ERR(data->profile_dev))
		return PTR_ERR(data->profile_dev);

	data->nb.notifier_call = l16a_mode_changed;
	ret = blocking_notifier_chain_register(&l16a_event_chain, &data->nb);
	if (ret)
		return ret;

	return devm_add_action_or_reset(dev, l16a_unregister_notifier, &data->nb);
}

static const struct wmi_device_id l16a_mode_ids[] = {
	{ L16A_MODE_GUID, NULL },
	{ }
};
MODULE_DEVICE_TABLE(wmi, l16a_mode_ids);

static struct wmi_driver l16a_mode_driver = {
	.driver = {
		.name = "machenike-l16a",
		.probe_type = PROBE_PREFER_ASYNCHRONOUS,
	},
	.id_table = l16a_mode_ids,
	.probe = l16a_mode_probe,
	.no_singleton = true,
};

static int l16a_ec_call(struct wmi_device *wdev, u32 method, u16 addr, u8 *val)
{
	u8 arg[] = { addr >> 8, addr & 0xff, *val, 0 };
	const struct wmi_buffer in = {
		.length = sizeof(arg),
		.data = arg,
	};
	struct wmi_buffer out = {};
	unsigned int status, value;
	char reply[64];
	ssize_t len;
	int ret;

	ret = wmidev_invoke_method(wdev, 0, method, &in, &out, sizeof(struct wmi_string));
	if (ret)
		return ret;

	len = wmi_string_to_utf8s(out.data, reply, sizeof(reply));
	kfree(out.data);
	if (len < 0)
		return len;

	if (sscanf(reply, "%x,%x", &status, &value) != 2 || status)
		return -EIO;

	*val = value;
	return 0;
}

static int l16a_ec_read(struct wmi_device *wdev, u16 addr, u8 *val)
{
	*val = 0;
	return l16a_ec_call(wdev, L16A_EC_METHOD_READ, addr, val);
}

static int l16a_ec_write(struct wmi_device *wdev, u16 addr, u8 val)
{
	return l16a_ec_call(wdev, L16A_EC_METHOD_WRITE, addr, &val);
}

static const u8 l16a_kbd_levels[] = { 0x00, 0x25, 0x46 };

static enum led_brightness l16a_kbd_get(struct led_classdev *led)
{
	struct l16a_ec_data *data = container_of(led, struct l16a_ec_data, kbd_led);
	int i, ret;
	u8 val;

	ret = l16a_ec_read(data->wdev, L16A_EC_KBD_LEVEL, &val);
	if (ret)
		return ret;

	for (i = 0; i < ARRAY_SIZE(l16a_kbd_levels) - 1; i++)
		if (val <= l16a_kbd_levels[i])
			break;
	return i;
}

static int l16a_kbd_set(struct led_classdev *led, enum led_brightness level)
{
	struct l16a_ec_data *data = container_of(led, struct l16a_ec_data, kbd_led);

	return l16a_ec_write(data->wdev, L16A_EC_KBD_LEVEL, l16a_kbd_levels[level]);
}

static umode_t l16a_fan_visible(const void *drvdata, enum hwmon_sensor_types type,
				u32 attr, int channel)
{
	return 0444;
}

static int l16a_fan_read(struct device *dev, enum hwmon_sensor_types type, u32 attr,
			 int channel, long *val)
{
	struct l16a_ec_data *data = dev_get_drvdata(dev);
	u16 addr = channel ? L16A_EC_FAN2 : L16A_EC_FAN1;
	u8 high, low, check;
	int i, ret;

	ret = l16a_ec_read(data->wdev, addr, &high);
	if (ret)
		return ret;

	/* The speed can change between the two byte reads. */
	for (i = 0; i < L16A_FAN_READ_TRIES; i++) {
		ret = l16a_ec_read(data->wdev, addr + 1, &low);
		if (ret)
			return ret;
		ret = l16a_ec_read(data->wdev, addr, &check);
		if (ret)
			return ret;
		if (check == high) {
			*val = high << 8 | low;
			return 0;
		}
		high = check;
	}
	return -EAGAIN;
}

static const struct hwmon_ops l16a_hwmon_ops = {
	.is_visible = l16a_fan_visible,
	.read = l16a_fan_read,
};

static const struct hwmon_channel_info * const l16a_hwmon_info[] = {
	HWMON_CHANNEL_INFO(fan, HWMON_F_INPUT, HWMON_F_INPUT),
	NULL
};

static const struct hwmon_chip_info l16a_hwmon_chip = {
	.ops = &l16a_hwmon_ops,
	.info = l16a_hwmon_info,
};

static ssize_t fn_lock_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	u8 val;
	int ret;

	ret = l16a_ec_read(to_wmi_device(dev), L16A_EC_FN_LOCK, &val);
	if (ret)
		return ret;
	return sysfs_emit(buf, "%d\n", val == 1);
}

static ssize_t fn_lock_store(struct device *dev, struct device_attribute *attr,
			     const char *buf, size_t count)
{
	bool on;
	int ret;

	ret = kstrtobool(buf, &on);
	if (ret)
		return ret;
	ret = l16a_ec_write(to_wmi_device(dev), L16A_EC_FN_LOCK, on);
	if (ret)
		return ret;
	return count;
}
static DEVICE_ATTR_RW(fn_lock);

static struct attribute *l16a_ec_attrs[] = {
	&dev_attr_fn_lock.attr,
	NULL
};
ATTRIBUTE_GROUPS(l16a_ec);

static int l16a_ec_event(struct notifier_block *nb, unsigned long event, void *unused)
{
	struct l16a_ec_data *data = container_of(nb, struct l16a_ec_data, nb);
	int level;

	switch (event) {
	case L16A_EVENT_KBD_HIGH:
	case L16A_EVENT_KBD_LOW:
	case L16A_EVENT_KBD_OFF:
		level = l16a_kbd_get(&data->kbd_led);
		if (level >= 0)
			led_classdev_notify_brightness_hw_changed(&data->kbd_led, level);
		return NOTIFY_OK;
	case L16A_EVENT_FN_LOCK:
		sysfs_notify(&data->wdev->dev.kobj, NULL, "fn_lock");
		return NOTIFY_OK;
	default:
		return NOTIFY_DONE;
	}
}

static int l16a_ec_probe(struct wmi_device *wdev, const void *context)
{
	struct device *dev = &wdev->dev;
	struct l16a_ec_data *data;
	struct device *hwmon;
	int ret;

	data = devm_kzalloc(dev, sizeof(*data), GFP_KERNEL);
	if (!data)
		return -ENOMEM;

	data->wdev = wdev;
	data->kbd_led.name = "machenike-l16a::kbd_backlight";
	data->kbd_led.max_brightness = ARRAY_SIZE(l16a_kbd_levels) - 1;
	data->kbd_led.flags = LED_BRIGHT_HW_CHANGED;
	data->kbd_led.brightness_get = l16a_kbd_get;
	data->kbd_led.brightness_set_blocking = l16a_kbd_set;
	ret = devm_led_classdev_register(dev, &data->kbd_led);
	if (ret)
		return ret;

	hwmon = devm_hwmon_device_register_with_info(dev, "machenike_l16a", data,
						     &l16a_hwmon_chip, NULL);
	if (IS_ERR(hwmon))
		return PTR_ERR(hwmon);

	data->nb.notifier_call = l16a_ec_event;
	ret = blocking_notifier_chain_register(&l16a_event_chain, &data->nb);
	if (ret)
		return ret;

	return devm_add_action_or_reset(dev, l16a_unregister_notifier, &data->nb);
}

static const struct wmi_device_id l16a_ec_ids[] = {
	{ L16A_EC_GUID, NULL },
	{ }
};
MODULE_DEVICE_TABLE(wmi, l16a_ec_ids);

static struct wmi_driver l16a_ec_driver = {
	.driver = {
		.name = "machenike-l16a-ec",
		.dev_groups = l16a_ec_groups,
		.probe_type = PROBE_PREFER_ASYNCHRONOUS,
	},
	.id_table = l16a_ec_ids,
	.probe = l16a_ec_probe,
	.no_singleton = true,
};

#define L16A_KEY(event, status)	((event) << 8 | (status))

static const struct key_entry l16a_keymap[] = {
	{ KE_KEY, L16A_KEY(L16A_EVENT_TOUCHPAD, L16A_STATUS_ON), { KEY_TOUCHPAD_ON } },
	{ KE_KEY, L16A_KEY(L16A_EVENT_TOUCHPAD, L16A_STATUS_OFF), { KEY_TOUCHPAD_OFF } },
	{ KE_KEY, L16A_KEY(L16A_EVENT_CAMERA, L16A_STATUS_ON), { KEY_CAMERA_ACCESS_ENABLE } },
	{ KE_KEY, L16A_KEY(L16A_EVENT_CAMERA, L16A_STATUS_OFF), { KEY_CAMERA_ACCESS_DISABLE } },
	{ KE_KEY, L16A_KEY(L16A_EVENT_FAN_BOOST, L16A_STATUS_ON), { KEY_PROG1 } },
	{ KE_KEY, L16A_KEY(L16A_EVENT_FAN_BOOST, L16A_STATUS_OFF), { KEY_PROG1 } },
	{ KE_END }
};

static int l16a_event_probe(struct wmi_device *wdev, const void *context)
{
	struct input_dev *input;
	int ret;

	input = devm_input_allocate_device(&wdev->dev);
	if (!input)
		return -ENOMEM;

	input->name = "Machenike L16A hotkeys";
	input->phys = "wmi/input0";
	input->id.bustype = BUS_HOST;
	ret = sparse_keymap_setup(input, l16a_keymap, NULL);
	if (ret)
		return ret;

	dev_set_drvdata(&wdev->dev, input);
	return input_register_device(input);
}

static void l16a_event_notify(struct wmi_device *wdev, const struct wmi_buffer *buf)
{
	struct input_dev *input = dev_get_drvdata(&wdev->dev);
	const u8 *payload = buf->data;
	unsigned int code = L16A_KEY(payload[1], payload[2]);

	/* sparse-keymap reports unmapped codes as KEY_UNKNOWN. */
	if (sparse_keymap_entry_from_scancode(input, code))
		sparse_keymap_report_event(input, code, 1, true);
	blocking_notifier_call_chain(&l16a_event_chain, payload[1], NULL);
}

static const struct wmi_device_id l16a_event_ids[] = {
	{ L16A_EVENT_GUID, NULL },
	{ }
};
MODULE_DEVICE_TABLE(wmi, l16a_event_ids);

static struct wmi_driver l16a_event_driver = {
	.driver = {
		.name = "machenike-l16a-event",
		.probe_type = PROBE_PREFER_ASYNCHRONOUS,
	},
	.id_table = l16a_event_ids,
	.min_event_size = 3,
	.probe = l16a_event_probe,
	.notify_new = l16a_event_notify,
	.no_singleton = true,
};

static const struct dmi_system_id l16a_dmi_table[] = {
	{
		.matches = {
			DMI_EXACT_MATCH(DMI_SYS_VENDOR, "Machenike"),
			DMI_EXACT_MATCH(DMI_PRODUCT_NAME, "L16A"),
		},
	},
	{ }
};

static int __init l16a_init(void)
{
	int ret;

	if (!dmi_check_system(l16a_dmi_table))
		return -ENODEV;

	ret = wmi_driver_register(&l16a_mode_driver);
	if (ret)
		return ret;

	ret = wmi_driver_register(&l16a_ec_driver);
	if (ret)
		goto unregister_mode;

	ret = wmi_driver_register(&l16a_event_driver);
	if (ret)
		goto unregister_ec;
	return 0;

unregister_ec:
	wmi_driver_unregister(&l16a_ec_driver);
unregister_mode:
	wmi_driver_unregister(&l16a_mode_driver);
	return ret;
}
module_init(l16a_init);

static void __exit l16a_exit(void)
{
	wmi_driver_unregister(&l16a_event_driver);
	wmi_driver_unregister(&l16a_ec_driver);
	wmi_driver_unregister(&l16a_mode_driver);
}
module_exit(l16a_exit);

MODULE_DESCRIPTION("Machenike L16A platform driver");
MODULE_LICENSE("GPL");
