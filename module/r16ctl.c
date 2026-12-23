// SPDX-License-Identifier: GPL-2.0
/* Thunderobot R16 (NLY board): sensors, lighting, fans and Fn keys over WMI. */
#include <linux/dmi.h>
#include <linux/hwmon.h>
#include <linux/input.h>
#include <linux/jiffies.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/pm.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/sysfs.h>
#include <linux/wmi.h>
#include <linux/workqueue.h>

#define R16_GUID	"644C5791-B7B0-4123-A90B-E93876E0DAAD"
#define R16_EVENT_GUID	"ABBC0F20-8EA1-11D1-00A0-C90629100000"
#define R16_CC_GUID	"74286D6E-429C-427A-B34B-B5D15D032B05"
#define R16_GET		0xfa00
#define R16_SET		0xfb00

#define R16_LED		0x0100
#define R16_HW		0x0200
#define R16_MODEL	0x0201
#define R16_CAPS	0x0202
#define R16_FAN		0x0205
#define R16_FANSTAT	0x0206
#define R16_HW2		0x0207

#define R16_POWER	0x0300
#define R16_EVCLEAR	0x0400

#define FAN_AUTO	0xff
#define FAN_MIN		30
#define FAN_CHECK	(2 * HZ)
#define FAN_TIMEOUT	(10 * HZ)	/* back to automatic without new commands */
#define TEMP_CPU_MAX	95
#define TEMP_GPU_MAX	88

struct r16_msg {
	__le16 a0, a1;
	__le32 a[7];		/* a2..a6 + 2 reserved */
} __packed;
static_assert(sizeof(struct r16_msg) == 32);

struct r16 {
	struct wmi_device *wdev;
	struct mutex lock;	/* block write + read are one transaction */
	unsigned long stamp;
	bool valid;
	u32 temp[3], fan[3];
	struct delayed_work watchdog;
	unsigned long fan_stamp;
	bool manual;
	u32 pct[3];
};

static int r16_xfer(struct r16 *r, struct r16_msg *m)
{
	struct wmi_buffer in = { .length = sizeof(*m), .data = m };
	struct wmi_buffer out = {};
	int ret;

	lockdep_assert_held(&r->lock);
	ret = wmidev_set_block(r->wdev, 0, &in);
	if (ret)
		return ret;
	ret = wmidev_query_block(r->wdev, 0, &out, sizeof(*m));
	if (ret)
		return ret;
	memcpy(m, out.data, sizeof(*m));
	kfree(out.data);
	return 0;
}

static int r16_get(struct r16 *r, u16 cmd, struct r16_msg *m)
{
	memset(m, 0, sizeof(*m));
	m->a0 = cpu_to_le16(R16_GET);
	m->a1 = cpu_to_le16(cmd);
	return r16_xfer(r, m);
}

static int r16_update(struct r16 *r)
{
	struct r16_msg m;
	int ret;

	lockdep_assert_held(&r->lock);
	if (r->valid && time_before(jiffies, r->stamp + HZ))
		return 0;
	r->valid = false;
	ret = r16_get(r, R16_HW, &m);
	if (ret)
		return ret;
	r->temp[0] = le32_to_cpu(m.a[0]) & 0xff;
	r->temp[1] = le32_to_cpu(m.a[1]) & 0xff;
	r->fan[0] = le32_to_cpu(m.a[2]) & 0xffff;
	r->fan[1] = le32_to_cpu(m.a[3]) & 0xffff;
	ret = r16_get(r, R16_HW2, &m);
	if (ret)
		return ret;
	r->temp[2] = le32_to_cpu(m.a[0]) & 0xff;
	r->fan[2] = le32_to_cpu(m.a[1]) & 0xffff;
	r->stamp = jiffies;
	r->valid = true;
	return 0;
}

static int r16_set(struct r16 *r, u16 cmd, u32 x, u32 y, u32 z)
{
	struct r16_msg m = {};

	m.a0 = cpu_to_le16(R16_SET);
	m.a1 = cpu_to_le16(cmd);
	m.a[0] = cpu_to_le32(x);
	m.a[1] = cpu_to_le32(y);
	m.a[2] = cpu_to_le32(z);
	return r16_xfer(r, &m);
}

static int r16_fan_auto(struct r16 *r)
{
	int ret, ret2;

	lockdep_assert_held(&r->lock);
	ret = r16_set(r, R16_FANSTAT, 0, 0, 0);
	ret2 = r16_set(r, R16_FAN, FAN_AUTO, FAN_AUTO, FAN_AUTO);
	ret = ret ?: ret2;
	if (!ret)
		r->manual = false;
	return ret;
}

/* No temperature reading counts as unsafe */
static bool r16_unsafe(struct r16 *r)
{
	if (r16_update(r))
		return true;
	return r->temp[0] >= TEMP_CPU_MAX || r->temp[1] >= TEMP_GPU_MAX;
}

static bool r16_full(const u32 *p)
{
	return p[0] == 100 && p[1] == 100 && p[2] == 100;
}

static void r16_watchdog(struct work_struct *work)
{
	struct r16 *r = container_of(to_delayed_work(work), struct r16, watchdog);

	mutex_lock(&r->lock);
	if (r->manual && (time_after(jiffies, r->fan_stamp + FAN_TIMEOUT) ||
			  (r16_unsafe(r) && !r16_full(r->pct)))) {
		dev_warn(&r->wdev->dev, "ventiladores: regreso a automatico\n");
		r16_fan_auto(r);
	}
	if (r->manual)
		schedule_delayed_work(&r->watchdog, FAN_CHECK);
	mutex_unlock(&r->lock);
}

static umode_t r16_visible(const void *d, enum hwmon_sensor_types t, u32 attr, int ch)
{
	return 0444;
}

static int r16_read(struct device *dev, enum hwmon_sensor_types t, u32 attr, int ch, long *val)
{
	struct r16 *r = dev_get_drvdata(dev);
	int ret;

	mutex_lock(&r->lock);
	ret = r16_update(r);
	if (!ret)
		*val = t == hwmon_temp ? r->temp[ch] * 1000L : r->fan[ch];
	mutex_unlock(&r->lock);
	return ret;
}

static const char * const r16_labels[] = { "CPU", "GPU", "SYS" };

static int r16_read_string(struct device *dev, enum hwmon_sensor_types t, u32 attr, int ch,
			   const char **str)
{
	*str = r16_labels[ch];
	return 0;
}

static const struct hwmon_ops r16_hwmon_ops = {
	.is_visible = r16_visible,
	.read = r16_read,
	.read_string = r16_read_string,
};

static const struct hwmon_channel_info * const r16_info[] = {
	HWMON_CHANNEL_INFO(temp, HWMON_T_INPUT | HWMON_T_LABEL, HWMON_T_INPUT | HWMON_T_LABEL,
			   HWMON_T_INPUT | HWMON_T_LABEL),
	HWMON_CHANNEL_INFO(fan, HWMON_F_INPUT | HWMON_F_LABEL, HWMON_F_INPUT | HWMON_F_LABEL,
			   HWMON_F_INPUT | HWMON_F_LABEL),
	NULL
};

static const struct hwmon_chip_info r16_chip = { .ops = &r16_hwmon_ops, .info = r16_info };

static ssize_t firmware_dump_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	static const u16 cmds[] = { R16_LED, R16_HW, R16_MODEL, R16_CAPS,
				    R16_FAN, R16_FANSTAT, R16_HW2 };
	struct r16 *r = dev_get_drvdata(dev);
	struct r16_msg m;
	int i, j, ret, n = 0;

	mutex_lock(&r->lock);
	for (i = 0; i < ARRAY_SIZE(cmds); i++) {
		ret = r16_get(r, cmds[i], &m);
		if (ret) {
			n += sysfs_emit_at(buf, n, "%04x error %d\n", cmds[i], ret);
			continue;
		}
		n += sysfs_emit_at(buf, n, "%04x: %04x %04x", cmds[i], le16_to_cpu(m.a0),
				   le16_to_cpu(m.a1));
		for (j = 0; j < ARRAY_SIZE(m.a); j++)
			n += sysfs_emit_at(buf, n, " %08x", le32_to_cpu(m.a[j]));
		n += sysfs_emit_at(buf, n, "\n");
	}
	mutex_unlock(&r->lock);
	return n;
}
static DEVICE_ATTR_ADMIN_RO(firmware_dump);

/* "zone mode level rrggbb"; zone 0 is the lid logo, 3-5 the keyboard */
static ssize_t led_store(struct device *dev, struct device_attribute *attr,
			 const char *buf, size_t count)
{
	struct r16 *r = dev_get_drvdata(dev);
	unsigned int zone, mode, level, rgb;
	char extra;
	int ret;

	if (sscanf(buf, "%u %u %u %x %c", &zone, &mode, &level, &rgb, &extra) != 4)
		return -EINVAL;
	if (zone > 8 || level > 2 || rgb > 0xffffff)
		return -EINVAL;
	/* 1 static, 3 breathing, 6 cycle, 7 ambilight (keyboard only) */
	if (mode != 1 && mode != 3 && mode != 6 && !(mode == 7 && zone >= 3 && zone <= 5))
		return -EINVAL;

	mutex_lock(&r->lock);
	ret = r16_set(r, R16_LED, zone, mode << 28 | level << 24 | rgb, 0);
	mutex_unlock(&r->lock);
	return ret ?: count;
}
static DEVICE_ATTR_WO(led);

/* "auto" or "cpu gpu sys" in percent; must be repeated within FAN_TIMEOUT */
static ssize_t fan_store(struct device *dev, struct device_attribute *attr,
			 const char *buf, size_t count)
{
	struct r16 *r = dev_get_drvdata(dev);
	u32 p[3];
	char extra;
	int i, ret;

	if (sysfs_streq(buf, "auto")) {
		mutex_lock(&r->lock);
		ret = r16_fan_auto(r);
		mutex_unlock(&r->lock);
		return ret ?: count;
	}
	if (sscanf(buf, "%u %u %u %c", &p[0], &p[1], &p[2], &extra) != 3)
		return -EINVAL;
	for (i = 0; i < 3; i++)
		if (p[i] < FAN_MIN || p[i] > 100)
			return -EINVAL;

	mutex_lock(&r->lock);
	if (r16_unsafe(r) && !r16_full(p)) {
		if (r->manual)
			r16_fan_auto(r);
		ret = -EBUSY;
		goto out;
	}
	ret = r->manual ? 0 : r16_set(r, R16_FANSTAT, 1, 0, 0);
	if (!ret)
		ret = r16_set(r, R16_FAN, p[0], p[1], p[2]);
	if (ret) {
		r16_fan_auto(r);
		goto out;
	}
	memcpy(r->pct, p, sizeof(p));
	r->fan_stamp = jiffies;
	if (!r->manual) {
		r->manual = true;
		mod_delayed_work(system_wq, &r->watchdog, FAN_CHECK);
	}
out:
	mutex_unlock(&r->lock);
	return ret ?: count;
}

static ssize_t fan_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct r16 *r = dev_get_drvdata(dev);
	int n;

	mutex_lock(&r->lock);
	n = r->manual ? sysfs_emit(buf, "%u %u %u\n", r->pct[0], r->pct[1], r->pct[2]) :
			sysfs_emit(buf, "auto\n");
	mutex_unlock(&r->lock);
	return n;
}
static DEVICE_ATTR_RW(fan);

/* 1 locks the Windows key */
static ssize_t winlock_store(struct device *dev, struct device_attribute *attr,
			     const char *buf, size_t count)
{
	struct r16 *r = dev_get_drvdata(dev);
	struct r16_msg m = {};
	bool on;
	int ret;

	ret = kstrtobool(buf, &on);
	if (ret)
		return ret;
	m.a0 = cpu_to_le16(R16_SET);
	m.a1 = cpu_to_le16(R16_HW);
	m.a[4] = cpu_to_le32(on);
	mutex_lock(&r->lock);
	ret = r16_xfer(r, &m);
	mutex_unlock(&r->lock);
	return ret ?: count;
}
static DEVICE_ATTR_WO(winlock);

/* 0 high performance, 1 gaming, 2 office */
static ssize_t power_mode_store(struct device *dev, struct device_attribute *attr,
				const char *buf, size_t count)
{
	struct r16 *r = dev_get_drvdata(dev);
	u32 v;
	int ret;

	ret = kstrtou32(buf, 0, &v);
	if (ret)
		return ret;
	if (v > 2)
		return -EINVAL;
	mutex_lock(&r->lock);
	ret = r16_set(r, R16_POWER, v, 0, 0);
	mutex_unlock(&r->lock);
	return ret ?: count;
}
static DEVICE_ATTR_WO(power_mode);

/* Acknowledge a key: 2 mode, 3 control center, 4 camera */
static ssize_t event_clear_store(struct device *dev, struct device_attribute *attr,
				 const char *buf, size_t count)
{
	struct r16 *r = dev_get_drvdata(dev);
	u32 v;
	int ret;

	ret = kstrtou32(buf, 0, &v);
	if (ret)
		return ret;
	if (v < 2 || v > 4)
		return -EINVAL;
	mutex_lock(&r->lock);
	ret = r16_set(r, R16_EVCLEAR, v == 2, v == 3, v == 4);
	mutex_unlock(&r->lock);
	return ret ?: count;
}
static DEVICE_ATTR_WO(event_clear);

static struct attribute *r16_attrs[] = {
	&dev_attr_firmware_dump.attr,
	&dev_attr_led.attr,
	&dev_attr_fan.attr,
	&dev_attr_winlock.attr,
	&dev_attr_power_mode.attr,
	&dev_attr_event_clear.attr,
	NULL
};
ATTRIBUTE_GROUPS(r16);

static int r16_probe(struct wmi_device *wdev, const void *ctx)
{
	struct device *hw;
	struct r16 *r;

	r = devm_kzalloc(&wdev->dev, sizeof(*r), GFP_KERNEL);
	if (!r)
		return -ENOMEM;
	r->wdev = wdev;
	mutex_init(&r->lock);
	INIT_DELAYED_WORK(&r->watchdog, r16_watchdog);
	dev_set_drvdata(&wdev->dev, r);
	hw = devm_hwmon_device_register_with_info(&wdev->dev, "r16ctl", r, &r16_chip, NULL);
	return PTR_ERR_OR_ZERO(hw);
}

static int r16_suspend(struct device *dev)
{
	struct r16 *r = dev_get_drvdata(dev);

	mutex_lock(&r->lock);
	if (r->manual)
		r16_fan_auto(r);
	mutex_unlock(&r->lock);
	return 0;
}
static DEFINE_SIMPLE_DEV_PM_OPS(r16_pm, r16_suspend, NULL);

static void r16_remove(struct wmi_device *wdev)
{
	struct r16 *r = dev_get_drvdata(&wdev->dev);

	cancel_delayed_work_sync(&r->watchdog);
	r16_suspend(&wdev->dev);
}

static const struct wmi_device_id r16_ids[] = { { R16_GUID, NULL }, { } };
MODULE_DEVICE_TABLE(wmi, r16_ids);

static struct wmi_driver r16_driver = {
	.driver = { .name = "r16ctl", .dev_groups = r16_groups,
		    .pm = pm_sleep_ptr(&r16_pm) },
	.id_table = r16_ids,
	.probe = r16_probe,
	.remove = r16_remove,
	.no_singleton = true,
};

/* Fn keys: latest firmware events, one "sequence data" per line; supports poll() */
#define EV_LEN	32
#define EV_KEEP	16

struct r16_ev {
	spinlock_t lock;
	u32 seq;
	u8 data[EV_KEEP][EV_LEN];
};

static ssize_t events_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct r16_ev *e = dev_get_drvdata(dev);
	unsigned long flags;
	int n = 0;
	u32 i;

	spin_lock_irqsave(&e->lock, flags);
	for (i = e->seq > EV_KEEP ? e->seq - EV_KEEP : 0; i < e->seq; i++)
		n += sysfs_emit_at(buf, n, "%u %*phN\n", i + 1, EV_LEN, e->data[i % EV_KEEP]);
	spin_unlock_irqrestore(&e->lock, flags);
	return n;
}
static DEVICE_ATTR_RO(events);

static struct attribute *r16_ev_attrs[] = { &dev_attr_events.attr, NULL };
ATTRIBUTE_GROUPS(r16_ev);

static void r16_ev_push(struct device *dev, const u8 *data, size_t len)
{
	struct r16_ev *e = dev_get_drvdata(dev);
	unsigned long flags;
	u8 *d;

	spin_lock_irqsave(&e->lock, flags);
	d = e->data[e->seq % EV_KEEP];
	memset(d, 0, EV_LEN);
	memcpy(d, data, min_t(size_t, len, EV_LEN));
	e->seq++;
	spin_unlock_irqrestore(&e->lock, flags);
	sysfs_notify(&dev->kobj, NULL, "events");
}

static void r16_ev_notify(struct wmi_device *wdev, const struct wmi_buffer *b)
{
	r16_ev_push(&wdev->dev, b->data, b->length);
}

/*
 * The airplane mode key arrives as a regular key (hwdb: prog1) that no desktop
 * handles: push it to the HotkeyOSD channel with our own code, 0xf0.
 */
#define EV_AIRPLANE	0xf0

static DEFINE_MUTEX(r16_key_lock);
static struct device *r16_key_dev;

static void r16_key_work_fn(struct work_struct *w)
{
	static const u8 data[] = { EV_AIRPLANE };

	mutex_lock(&r16_key_lock);
	if (r16_key_dev)
		r16_ev_push(r16_key_dev, data, sizeof(data));
	mutex_unlock(&r16_key_lock);
}
static DECLARE_WORK(r16_key_work, r16_key_work_fn);

static void r16_key_event(struct input_handle *h, unsigned int type, unsigned int code, int value)
{
	if (type == EV_KEY && code == KEY_PROG1 && value == 1)
		schedule_work(&r16_key_work);
}

static int r16_key_connect(struct input_handler *handler, struct input_dev *dev,
			   const struct input_device_id *id)
{
	struct input_handle *h = kzalloc(sizeof(*h), GFP_KERNEL);
	int ret;

	if (!h)
		return -ENOMEM;
	h->dev = dev;
	h->handler = handler;
	h->name = "r16ctl";
	ret = input_register_handle(h);
	if (ret)
		goto err_free;
	ret = input_open_device(h);
	if (ret)
		goto err_unregister;
	return 0;

err_unregister:
	input_unregister_handle(h);
err_free:
	kfree(h);
	return ret;
}

static void r16_key_disconnect(struct input_handle *h)
{
	input_close_device(h);
	input_unregister_handle(h);
	kfree(h);
}

static const struct input_device_id r16_key_ids[] = {
	{
		.flags = INPUT_DEVICE_ID_MATCH_BUS | INPUT_DEVICE_ID_MATCH_EVBIT,
		.bustype = BUS_I8042,
		.evbit = { BIT_MASK(EV_KEY) },
	},
	{ }
};

static struct input_handler r16_key_handler = {
	.name = "r16ctl",
	.event = r16_key_event,
	.connect = r16_key_connect,
	.disconnect = r16_key_disconnect,
	.id_table = r16_key_ids,
};

static int r16_ev_probe(struct wmi_device *wdev, const void *context)
{
	struct r16_ev *e = devm_kzalloc(&wdev->dev, sizeof(*e), GFP_KERNEL);

	if (!e)
		return -ENOMEM;
	spin_lock_init(&e->lock);
	dev_set_drvdata(&wdev->dev, e);
	if (context) {
		mutex_lock(&r16_key_lock);
		r16_key_dev = &wdev->dev;
		mutex_unlock(&r16_key_lock);
	}
	return 0;
}

static void r16_ev_remove(struct wmi_device *wdev)
{
	mutex_lock(&r16_key_lock);
	if (r16_key_dev == &wdev->dev)
		r16_key_dev = NULL;
	mutex_unlock(&r16_key_lock);
}

static const struct wmi_device_id r16_ev_ids[] = {
	{ R16_EVENT_GUID, &r16_key_lock },	/* HotkeyOSD keys; has context: gets the airplane key */
	{ R16_CC_GUID, NULL },		/* Control Center keys */
	{ }
};

static struct wmi_driver r16_ev_driver = {
	.driver = { .name = "r16ctl-events", .dev_groups = r16_ev_groups },
	.id_table = r16_ev_ids,
	.probe = r16_ev_probe,
	.remove = r16_ev_remove,
	.notify_new = r16_ev_notify,
	.min_event_size = 1,
	.no_singleton = true,
};

static const struct dmi_system_id r16_dmi[] = {
	{ .matches = { DMI_EXACT_MATCH(DMI_BOARD_VENDOR, "THUNDEROBOT"),
		       DMI_EXACT_MATCH(DMI_BOARD_NAME, "NLY") } },
	{ }
};

static int __init r16_init(void)
{
	int ret;

	if (!dmi_check_system(r16_dmi))
		return -ENODEV;
	ret = wmi_driver_register(&r16_driver);
	if (ret)
		return ret;
	ret = wmi_driver_register(&r16_ev_driver);
	if (ret)
		goto err_main;
	ret = input_register_handler(&r16_key_handler);
	if (ret)
		goto err_ev;
	return 0;

err_ev:
	wmi_driver_unregister(&r16_ev_driver);
err_main:
	wmi_driver_unregister(&r16_driver);
	return ret;
}
module_init(r16_init);

static void __exit r16_exit(void)
{
	input_unregister_handler(&r16_key_handler);
	cancel_work_sync(&r16_key_work);
	wmi_driver_unregister(&r16_ev_driver);
	wmi_driver_unregister(&r16_driver);
}
module_exit(r16_exit);

MODULE_DESCRIPTION("Thunderobot R16 WMI");
MODULE_LICENSE("GPL");
