// SPDX-License-Identifier: GPL-2.0
/*
 * Parsing and printing of /proc/xm/xminfo (see xm_info_text.h).
 *
 * xm_bootargs is a comma-separated list U-Boot builds from its environment
 * and the flash, e.g.
 *   XmUart=0,XmAuto=1,Id=NULL,Mac0=00:0b:3f:00:00:01,Mac1=NULL,HwId=NULL,
 *   SysIndex=0,RomfsIndex=0,CorruptFlag=0x0,BackupCount=0
 * Each key is looked up with strstr() in the whole string, the way the
 * vendor's kernel does it (so "Id=" would also match inside "HwId=" if Id
 * were missing): numbers are decimal, CorruptFlag hexadecimal, a byte each;
 * strings run to the next comma, cut to the field's size less one.
 */
#ifdef HOST_TEST
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define xm_strtoul(s, base) strtoul(s, NULL, base)
static int xm_snprintf(char *buf, int size, const char *fmt, ...)
{
	va_list ap;
	int n;

	if (size <= 0)
		return 0;
	va_start(ap, fmt);
	n = vsnprintf(buf, size, fmt, ap);
	va_end(ap);
	return n < size ? n : size - 1;	/* as scnprintf */
}
#else
#include <linux/kernel.h>
#include <linux/stddef.h>
#include <linux/string.h>
#define xm_strtoul(s, base) simple_strtoul(s, NULL, base)
#define xm_snprintf scnprintf
#endif

#include "xm_info_text.h"

enum { XI_DEC, XI_HEX, XI_STR };

struct xi_field {
	const char *key;
	int type;
	size_t off, size;
};

#define XI_F(k, t, m) { k, t, offsetof(struct xm_info, m), sizeof(((struct xm_info *)0)->m) }

static const struct xi_field xi_fields[] = {
	XI_F("XmAuto=", XI_DEC, xmauto),
	XI_F("XmUart=", XI_DEC, xmuart),
	XI_F("Mac0=", XI_STR, mac0),
	XI_F("Mac1=", XI_STR, mac1),
	XI_F("Id=", XI_STR, id),
	XI_F("HwId=", XI_STR, hwid),
	XI_F("SysIndex=", XI_DEC, sys_index),
	XI_F("RomfsIndex=", XI_DEC, romfs_index),
	XI_F("CorruptFlag=", XI_HEX, corrupt_flag),
	XI_F("BackupCount=", XI_DEC, backup_count),
};

void xm_info_init(struct xm_info *xi)
{
	memset(xi, 0, sizeof(*xi));
	strcpy(xi->keys[0].name, "xmkenv");
	strcpy(xi->keys[1].name, "sdcd");
}

void xm_info_parse(struct xm_info *xi, const char *args)
{
	size_t i, n;

	for (i = 0; i < sizeof(xi_fields) / sizeof(xi_fields[0]); i++) {
		const struct xi_field *f = &xi_fields[i];
		const char *v = strstr(args, f->key);
		u8 *p = (u8 *)xi + f->off;

		if (!v)
			continue;
		v += strlen(f->key);
		switch (f->type) {
		case XI_DEC:
		case XI_HEX:
			*p = (u8)xm_strtoul(v, f->type == XI_HEX ? 16 : 10);
			break;
		default:
			for (n = 0; n + 1 < f->size && v[n] && v[n] != ','; n++)
				p[n] = v[n];
			break;
		}
	}
}

int xm_info_format(const struct xm_info *xi, char *buf, int size)
{
	int len = 0, i;

	len += xm_snprintf(buf + len, size - len,
		"######XMINFO######\nHWID:%s\nethaddr0:%s\nethaddr1:%s\n"
		"xmauto:%d\nxmuart:%d\nID:%s\nxmboot_sys:%d\nromfs_index:%d\n"
		"corrupt_flag:%d\nbackup_count:%d\n",
		xi->hwid, xi->mac0, xi->mac1, xi->xmauto, xi->xmuart, xi->id,
		xi->sys_index, xi->romfs_index, xi->corrupt_flag, xi->backup_count);
	/* the vendor's: with xmkenv at 1, the named keys after it */
	if (xi->keys[0].value == 1)
		for (i = 1; i < XM_INFO_NKEYS && xi->keys[i].name[0]; i++)
			len += xm_snprintf(buf + len, size - len, "%s:%d\n",
					   xi->keys[i].name, (int)xi->keys[i].value);
	len += xm_snprintf(buf + len, size - len, "##################\n");
	return len;
}

int xm_info_write(struct xm_info *xi, const char *buf, int len)
{
	char s[XM_INFO_WRITE_MAX + 1];
	int i;

	if (len < 0 || len > XM_INFO_WRITE_MAX)
		return -1;
	memcpy(s, buf, len);
	s[len] = 0;
	for (i = 0; i < XM_INFO_NKEYS && xi->keys[i].name[0]; i++) {
		const char *p = strstr(s, xi->keys[i].name);
		size_t n = strlen(xi->keys[i].name);

		if (p && p[n] == '=')
			xi->keys[i].value = (u32)xm_strtoul(p + n + 1, 10);
	}
	return 0;
}

int xm_info_key(const struct xm_info *xi, const char *name)
{
	int i;

	if (!name)
		return -1;
	for (i = 0; i < XM_INFO_NKEYS && xi->keys[i].name[0]; i++)
		if (!strcmp(xi->keys[i].name, name))
			return (int)xi->keys[i].value;
	return -1;
}
