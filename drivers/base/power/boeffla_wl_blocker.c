// SPDX-License-Identifier: GPL-2.0
/*
 * Boeffla wakelock blocker
 *
 * Lets userspace name wakeup sources that should be ignored, so that
 * known battery-draining wakelocks cannot keep the device awake.
 * Based on the idea and sysfs layout of andip71's Boeffla wakelock
 * blocker, so existing kernel managers keep working:
 *
 *   /sys/class/misc/boeffla_wakelock_blocker/wakelock_blocker
 *   /sys/class/misc/boeffla_wakelock_blocker/wakelock_blocker_default
 *   /sys/class/misc/boeffla_wakelock_blocker/debug
 *   /sys/class/misc/boeffla_wakelock_blocker/version
 *
 * Lists are separated by ';'. Writing an empty string clears a list.
 */

#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/pm_wakeup.h>
#include <linux/rcupdate.h>
#include <linux/slab.h>
#include <linux/string.h>

#include "boeffla_wl_blocker.h"

#define BOEFFLA_WL_BLOCKER_VERSION	"1.1.0"
#define WL_LIST_MAX			1024	/* per list */
#define WL_NAME_MAX			128

static char list_user[WL_LIST_MAX];
static char list_default[WL_LIST_MAX] = CONFIG_BOEFFLA_WL_BLOCKER_DEFAULT_LIST;
static DEFINE_MUTEX(list_lock);

/* ";default;user;" — read under RCU by the wakeup hot path */
static char __rcu *search_list;
static bool wl_blocker_debug;

static void rebuild_search_list(void)
{
	char *new, *old;
	size_t len = strlen(list_default) + strlen(list_user) + 4;

	lockdep_assert_held(&list_lock);

	if (!list_default[0] && !list_user[0]) {
		new = NULL;
	} else {
		new = kmalloc(len, GFP_KERNEL);
		if (!new)
			return;
		scnprintf(new, len, ";%s;%s;", list_default, list_user);
	}

	old = rcu_dereference_protected(search_list,
					lockdep_is_held(&list_lock));
	rcu_assign_pointer(search_list, new);
	synchronize_rcu();
	kfree(old);
}

bool boeffla_wl_blocked(struct wakeup_source *ws)
{
	char needle[WL_NAME_MAX + 3];
	const char *list;
	bool blocked = false;

	if (!ws || !ws->name || !ws->name[0])
		return false;

	rcu_read_lock();
	list = rcu_dereference(search_list);
	if (list && strlen(ws->name) <= WL_NAME_MAX) {
		snprintf(needle, sizeof(needle), ";%s;", ws->name);
		blocked = strstr(list, needle) != NULL;
	}
	rcu_read_unlock();

	if (blocked && unlikely(wl_blocker_debug))
		pr_info("boeffla_wl_blocker: blocked %s\n", ws->name);

	return blocked;
}

static ssize_t store_list(char *dst, const char *buf, size_t n)
{
	size_t len = n;

	/* strip trailing newline / whitespace from echo */
	while (len && (buf[len - 1] == '\n' || buf[len - 1] == ' ' ||
		       buf[len - 1] == '\t'))
		len--;
	if (len >= WL_LIST_MAX)
		return -EINVAL;

	mutex_lock(&list_lock);
	memcpy(dst, buf, len);
	dst[len] = '\0';
	rebuild_search_list();
	mutex_unlock(&list_lock);

	return n;
}

static ssize_t show_list(const char *src, char *buf)
{
	ssize_t ret;

	mutex_lock(&list_lock);
	ret = scnprintf(buf, PAGE_SIZE, "%s\n", src);
	mutex_unlock(&list_lock);

	return ret;
}

static ssize_t wakelock_blocker_show(struct device *dev,
				     struct device_attribute *attr, char *buf)
{
	return show_list(list_user, buf);
}

static ssize_t wakelock_blocker_store(struct device *dev,
				      struct device_attribute *attr,
				      const char *buf, size_t n)
{
	return store_list(list_user, buf, n);
}

static ssize_t wakelock_blocker_default_show(struct device *dev,
					     struct device_attribute *attr,
					     char *buf)
{
	return show_list(list_default, buf);
}

static ssize_t wakelock_blocker_default_store(struct device *dev,
					      struct device_attribute *attr,
					      const char *buf, size_t n)
{
	return store_list(list_default, buf, n);
}

static ssize_t debug_show(struct device *dev, struct device_attribute *attr,
			  char *buf)
{
	return scnprintf(buf, PAGE_SIZE, "%d\n", wl_blocker_debug);
}

static ssize_t debug_store(struct device *dev, struct device_attribute *attr,
			   const char *buf, size_t n)
{
	bool val;

	if (kstrtobool(buf, &val))
		return -EINVAL;
	WRITE_ONCE(wl_blocker_debug, val);

	return n;
}

static ssize_t version_show(struct device *dev, struct device_attribute *attr,
			    char *buf)
{
	return scnprintf(buf, PAGE_SIZE, "%s\n", BOEFFLA_WL_BLOCKER_VERSION);
}

static DEVICE_ATTR_RW(wakelock_blocker);
static DEVICE_ATTR_RW(wakelock_blocker_default);
static DEVICE_ATTR_RW(debug);
static DEVICE_ATTR_RO(version);

static struct attribute *boeffla_wl_blocker_attrs[] = {
	&dev_attr_wakelock_blocker.attr,
	&dev_attr_wakelock_blocker_default.attr,
	&dev_attr_debug.attr,
	&dev_attr_version.attr,
	NULL,
};
ATTRIBUTE_GROUPS(boeffla_wl_blocker);

static struct miscdevice boeffla_wl_blocker_dev = {
	.minor	= MISC_DYNAMIC_MINOR,
	.name	= "boeffla_wakelock_blocker",
	.groups	= boeffla_wl_blocker_groups,
};

static int __init boeffla_wl_blocker_init(void)
{
	int ret;

	ret = misc_register(&boeffla_wl_blocker_dev);
	if (ret) {
		pr_err("boeffla_wl_blocker: misc_register failed: %d\n", ret);
		return ret;
	}

	mutex_lock(&list_lock);
	rebuild_search_list();
	mutex_unlock(&list_lock);

	pr_info("boeffla_wl_blocker: v%s, default list \"%s\"\n",
		BOEFFLA_WL_BLOCKER_VERSION, list_default);
	return 0;
}
late_initcall(boeffla_wl_blocker_init);
