/* SPDX-License-Identifier: GPL-2.0 */
/* Module version tag: VOS_MODULE_VERSION(name, major, minor, bugfix, ext). */
#ifndef _VOS_VERINFO_H_
#define _VOS_VERINFO_H_

#define __vos_str(x)	#x
#define __vos_xstr(x)	__vos_str(x)

#if defined(__KERNEL__)
#include <linux/module.h>
#define VOS_MODULE_VERSION(_l, _major, _minor, _bugfix, _ext) \
	MODULE_VERSION(__vos_xstr(_major) "." __vos_xstr(_minor) "." __vos_xstr(_bugfix))
#else
#define VOS_MODULE_VERSION(_l, _major, _minor, _bugfix, _ext) \
	const char _l##_LIBRARY_VERSION_INFO[] = \
		__vos_xstr(_l) "#" __vos_xstr(_major) "." __vos_xstr(_minor) "." __vos_xstr(_bugfix)
#endif

#endif /* _VOS_VERINFO_H_ */
