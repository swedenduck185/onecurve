// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * onecurve.ko - Raw Accel-exact mouse curve for Linux.
 *
 * Sits at the head of every mouse's input handler list (the same position
 * YeetMouse/leetmouse use) and rewrites REL_X/REL_Y of each frame with
 * oc_process(), the bit-exact replica of the Windows Raw Accel driver's
 * per-packet arithmetic. No FPU is used, so it is safe in any context.
 *
 * Userspace (the onecurve tool) writes a struct oc_config to /dev/onecurve
 * and can read it back; /sys/module/onecurve/parameters/ exposes the active
 * fingerprint and counters.
 */
#define pr_fmt(fmt) KBUILD_MODNAME ": " fmt

#include <linux/hid.h>
#include <linux/init.h>
#include <linux/input.h>
#include <linux/kernel.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/rcupdate.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/version.h>
#include <linux/atomic.h>
#include <linux/fs.h>

#include "oc_core.h"

#ifndef CONFIG_64BIT
#error "onecurve needs a 64-bit kernel (exact soft-float uses 128-bit integers)"
#endif

/*
 * Linux 6.11 changed input_handler->events to take mutable values and return
 * the new count; 6.11.7 added input_handle->handle_events. Older kernels pass
 * the device's own value buffer as const, so we modify it in place there too
 * (as YeetMouse/leetmouse do), but cannot add events to the frame.
 */
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 11, 0)
#define OC_EVENTS_RETURN_COUNT 1
#else
#define OC_EVENTS_RETURN_COUNT 0
#endif

struct oc_handle {
	struct input_handle handle;
	struct oc_state state;
};

static struct oc_params __rcu *oc_active;
static DEFINE_MUTEX(oc_lock);

static atomic64_t stat_frames = ATOMIC64_INIT(0);
static atomic64_t stat_changed = ATOMIC64_INIT(0);
static atomic64_t stat_rejected = ATOMIC64_INIT(0);
static atomic64_t stat_dropped_axis = ATOMIC64_INIT(0);

static bool skip_virtual;
module_param(skip_virtual, bool, 0444);
MODULE_PARM_DESC(skip_virtual, "Do not attach to virtual (uinput) mice");

/* ------------------------------------------------------------- the hook */

static unsigned int oc_frame(struct input_handle *handle, struct input_value *vals,
			     unsigned int count, bool can_grow)
{
	struct oc_handle *h = container_of(handle, struct oc_handle, handle);
	struct input_dev *dev = handle->dev;
	const struct oc_params *p;
	struct input_value *vx = NULL, *vy = NULL, *syn = NULL;
	oc_i32 x = 0, y = 0, ox, oy;
	unsigned int i;

	p = rcu_dereference(oc_active);
	if (!p || !p->cfg.enabled)
		return count;

	/* The input core flushes one frame per batch, ending with SYN_REPORT. */
	for (i = 0; i < count; i++) {
		struct input_value *v = &vals[i];

		if (v->type == EV_REL) {
			if (v->code == REL_X) {
				vx = v;
				x = v->value;
			} else if (v->code == REL_Y) {
				vy = v;
				y = v->value;
			}
		} else if (v->type == EV_SYN && v->code == SYN_REPORT) {
			syn = v;
			break;
		}
	}
	if (!syn || (!x && !y) || syn != &vals[count - 1])
		return count;

	atomic64_inc(&stat_frames);
	ox = x;
	oy = y;
	if (!oc_process(p, &h->state, &ox, &oy)) {
		atomic64_inc(&stat_rejected);
		return count;
	}
	atomic64_inc(&stat_changed);

	if (vx)
		vx->value = ox;
	if (vy)
		vy->value = oy;

	/* Rotation can move an axis that had no event in this frame. */
	if ((!vx && ox) || (!vy && oy)) {
		if (can_grow && count < dev->max_vals) {
			vals[count] = vals[count - 1];      /* move SYN_REPORT */
			vals[count - 1].type = EV_REL;
			vals[count - 1].code = vx ? REL_Y : REL_X;
			vals[count - 1].value = vx ? oy : ox;
			count++;
		} else {
			atomic64_inc(&stat_dropped_axis);
		}
	}
	return count;
}

#if OC_EVENTS_RETURN_COUNT
static unsigned int oc_events(struct input_handle *handle, struct input_value *vals,
			      unsigned int count)
{
	return oc_frame(handle, vals, count, true);
}
#else
static void oc_events(struct input_handle *handle, const struct input_value *vals,
		      unsigned int count)
{
	/* vals is the input_dev's own buffer; later handlers read it after us */
	oc_frame(handle, (struct input_value *)vals, count, false);
}
#endif

static bool oc_match(struct input_handler *handler, struct input_dev *dev)
{
	if (!test_bit(EV_KEY, dev->evbit) || !test_bit(BTN_LEFT, dev->keybit))
		return false;
	if (!test_bit(EV_REL, dev->evbit) || !test_bit(REL_X, dev->relbit) ||
	    !test_bit(REL_Y, dev->relbit))
		return false;
	if (skip_virtual && dev->id.bustype == BUS_VIRTUAL)
		return false;
	return true;
}

/* Like input_register_handle(), but always first in the device's list so
 * every other handler (evdev, mousedev, ...) sees the modified values. */
static int oc_register_handle_head(struct input_handle *handle)
{
	struct input_handler *handler = handle->handler;
	struct input_dev *dev = handle->dev;
	int error;

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 11, 7)
	handle->handle_events = handler->events;
#endif
	error = mutex_lock_interruptible(&dev->mutex);
	if (error)
		return error;
	list_add_rcu(&handle->d_node, &dev->h_list);
	mutex_unlock(&dev->mutex);
	list_add_tail_rcu(&handle->h_node, &handler->h_list);
	return 0;
}

static int oc_connect(struct input_handler *handler, struct input_dev *dev,
		      const struct input_device_id *id)
{
	struct oc_handle *h;
	int error;

	h = kzalloc(sizeof(*h), GFP_KERNEL);
	if (!h)
		return -ENOMEM;

	h->handle.dev = input_get_device(dev);
	h->handle.handler = handler;
	h->handle.name = "onecurve";

	error = oc_register_handle_head(&h->handle);
	if (error)
		goto err_free;
	error = input_open_device(&h->handle);
	if (error)
		goto err_unregister;

	pr_info("attached to %s (%s)\n", dev->name ?: "unknown", dev->phys ?: "no phys");
	return 0;

err_unregister:
	input_unregister_handle(&h->handle);
err_free:
	input_put_device(dev);
	kfree(h);
	return error;
}

static void oc_disconnect(struct input_handle *handle)
{
	struct oc_handle *h = container_of(handle, struct oc_handle, handle);

	input_close_device(handle);
	input_unregister_handle(handle);
	input_put_device(handle->dev);
	kfree(h);
}

static const struct input_device_id oc_ids[] = {
	{ .flags = INPUT_DEVICE_ID_MATCH_EVBIT, .evbit = { BIT_MASK(EV_REL) } },
	{},
};
MODULE_DEVICE_TABLE(input, oc_ids);

static struct input_handler oc_handler = {
	.name = "onecurve",
	.id_table = oc_ids,
	.events = oc_events,
	.connect = oc_connect,
	.disconnect = oc_disconnect,
	.match = oc_match,
};

/* ------------------------------------------------------- /dev/onecurve */

static ssize_t oc_dev_read(struct file *f, char __user *buf, size_t len, loff_t *pos)
{
	struct oc_config *c;
	const struct oc_params *p;
	ssize_t ret;

	c = kmalloc(sizeof(*c), GFP_KERNEL);
	if (!c)
		return -ENOMEM;
	mutex_lock(&oc_lock);
	p = rcu_dereference_protected(oc_active, lockdep_is_held(&oc_lock));
	if (p) {
		*c = p->cfg;
	} else {
		oc_default_config(c);
		c->enabled = 0;
		oc_canonicalize(c);
	}
	mutex_unlock(&oc_lock);
	ret = simple_read_from_buffer(buf, len, pos, c, sizeof(*c));
	kfree(c);
	return ret;
}

static ssize_t oc_dev_write(struct file *f, const char __user *buf, size_t len, loff_t *pos)
{
	struct oc_params *np, *old;
	struct oc_config *canon;
	const char *err;
	int same;

	if (*pos != 0 || len != sizeof(struct oc_config))
		return -EINVAL;
	np = kmalloc(sizeof(*np), GFP_KERNEL);
	if (!np)
		return -ENOMEM;
	if (copy_from_user(&np->cfg, buf, len)) {
		kfree(np);
		return -EFAULT;
	}
	err = oc_validate(&np->cfg);
	if (err) {
		pr_warn("rejected config: %s\n", err);
		kfree(np);
		return -EINVAL;
	}
	canon = kmemdup(&np->cfg, sizeof(*canon), GFP_KERNEL);
	if (!canon) {
		kfree(np);
		return -ENOMEM;
	}
	oc_canonicalize(canon);
	same = !memcmp(canon, &np->cfg, sizeof(*canon));
	kfree(canon);
	if (!same) {
		pr_warn("rejected config: not canonical\n");
		kfree(np);
		return -EINVAL;
	}
	oc_prepare(&np->cfg, np);

	mutex_lock(&oc_lock);
	old = rcu_dereference_protected(oc_active, lockdep_is_held(&oc_lock));
	rcu_assign_pointer(oc_active, np);
	mutex_unlock(&oc_lock);
	synchronize_rcu();
	kfree(old);

	pr_info("config applied, fingerprint %016llx\n", oc_fingerprint(&np->cfg));
	return len;
}

static const struct file_operations oc_fops = {
	.owner = THIS_MODULE,
	.read = oc_dev_read,
	.write = oc_dev_write,
	.llseek = default_llseek,
};

static struct miscdevice oc_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "onecurve",
	.fops = &oc_fops,
	.mode = 0644,	/* anyone may read the active curve; writing needs root */
};

/* ------------------------------------------------------------ sysfs info */

static int oc_get_fingerprint(char *buf, const struct kernel_param *kp)
{
	const struct oc_params *p;
	int n;

	rcu_read_lock();
	p = rcu_dereference(oc_active);
	if (p)
		n = sysfs_emit(buf, "%016llx%s\n", oc_fingerprint(&p->cfg),
			       p->cfg.enabled ? "" : " (disabled)");
	else
		n = sysfs_emit(buf, "none\n");
	rcu_read_unlock();
	return n;
}

static int oc_get_stats(char *buf, const struct kernel_param *kp)
{
	return sysfs_emit(buf, "frames=%lld changed=%lld rejected=%lld dropped_axis=%lld\n",
			  atomic64_read(&stat_frames), atomic64_read(&stat_changed),
			  atomic64_read(&stat_rejected), atomic64_read(&stat_dropped_axis));
}

static const struct kernel_param_ops oc_fp_ops = { .get = oc_get_fingerprint };
static const struct kernel_param_ops oc_stats_ops = { .get = oc_get_stats };
module_param_cb(fingerprint, &oc_fp_ops, NULL, 0444);
MODULE_PARM_DESC(fingerprint, "Fingerprint of the active curve (same value as on Windows)");
module_param_cb(stats, &oc_stats_ops, NULL, 0444);
MODULE_PARM_DESC(stats, "Frame counters");

/* ---------------------------------------------------------------- module */

static int __init oc_init(void)
{
	int error;

	error = misc_register(&oc_misc);
	if (error)
		return error;
	error = input_register_handler(&oc_handler);
	if (error) {
		misc_deregister(&oc_misc);
		return error;
	}
	pr_info("loaded (Raw Accel 1.7.1 exact arithmetic, waiting for a curve)\n");
	return 0;
}

static void __exit oc_exit(void)
{
	struct oc_params *old;

	input_unregister_handler(&oc_handler);
	misc_deregister(&oc_misc);
	mutex_lock(&oc_lock);
	old = rcu_dereference_protected(oc_active, lockdep_is_held(&oc_lock));
	RCU_INIT_POINTER(oc_active, NULL);
	mutex_unlock(&oc_lock);
	synchronize_rcu();
	kfree(old);
}

module_init(oc_init);
module_exit(oc_exit);

MODULE_DESCRIPTION("OneCurve: mouse curve with Windows Raw Accel-identical arithmetic");
MODULE_AUTHOR("OneCurve contributors");
MODULE_LICENSE("GPL");
