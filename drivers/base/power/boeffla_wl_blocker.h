/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _BOEFFLA_WL_BLOCKER_H
#define _BOEFFLA_WL_BLOCKER_H

#include <linux/types.h>

struct wakeup_source;

#ifdef CONFIG_BOEFFLA_WL_BLOCKER
bool boeffla_wl_blocked(struct wakeup_source *ws);
#else
static inline bool boeffla_wl_blocked(struct wakeup_source *ws)
{
	return false;
}
#endif

#endif /* _BOEFFLA_WL_BLOCKER_H */
