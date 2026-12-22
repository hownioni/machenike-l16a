// SPDX-License-Identifier: GPL-2.0-only
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/dmi.h>
#include <linux/module.h>
#include <linux/notifier.h>
#include <linux/platform_profile.h>
#include <linux/slab.h>
#include <linux/wmi.h>

#define L16A_MODE_GUID		"99D89064-8D50-42BB-BEA9-155B2E5D0FCD"
#define L16A_EVENT_GUID		"8FAFC061-22DA-46E2-91DB-1FE3D7E5FF3C"

#define L16A_METHOD_SET		1
#define L16A_METHOD_GET		2

#define L16A_MODE_BALANCED	0
#define L16A_MODE_PERFORMANCE	1
#define L16A_MODE_QUIET		2

#define L16A_EVENT_QUIET	0x11
#define L16A_EVENT_BALANCED	0x12
#define L16A_EVENT_PERFORMANCE	0x13

#define L16A_SETTLE_TRIES	10
#define L16A_SETTLE_MS		50

struct l16a_data {
	struct wmi_device *wdev;
	struct device *profile_dev;
	struct notifier_block nb;
};

static BLOCKING_NOTIFIER_HEAD(l16a_mode_chain);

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

	platform_profile_notify(data->profile_dev);
	return NOTIFY_OK;
}

static void l16a_unregister_notifier(void *nb)
{
	blocking_notifier_chain_unregister(&l16a_mode_chain, nb);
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
	ret = blocking_notifier_chain_register(&l16a_mode_chain, &data->nb);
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

static int l16a_event_probe(struct wmi_device *wdev, const void *context)
{
	return 0;
}

static void l16a_event_notify(struct wmi_device *wdev, const struct wmi_buffer *buf)
{
	const u8 *payload = buf->data;

	switch (payload[1]) {
	case L16A_EVENT_QUIET:
	case L16A_EVENT_BALANCED:
	case L16A_EVENT_PERFORMANCE:
		blocking_notifier_call_chain(&l16a_mode_chain, 0, NULL);
		break;
	}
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
	.min_event_size = 2,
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

	ret = wmi_driver_register(&l16a_event_driver);
	if (ret)
		wmi_driver_unregister(&l16a_mode_driver);
	return ret;
}
module_init(l16a_init);

static void __exit l16a_exit(void)
{
	wmi_driver_unregister(&l16a_event_driver);
	wmi_driver_unregister(&l16a_mode_driver);
}
module_exit(l16a_exit);

MODULE_DESCRIPTION("Machenike L16A performance modes");
MODULE_LICENSE("GPL");
