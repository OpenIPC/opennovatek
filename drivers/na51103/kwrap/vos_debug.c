// SPDX-License-Identifier: GPL-2.0
/* VOS debug helpers: halt, memory dumps, the debug_kmsg hook. */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/fcntl.h>
#include <linux/io.h>
#include <linux/reboot.h>
#include <kwrap/debug.h>
#include <kwrap/file.h>
#include "kwrap_internal.h"

/* at and above this address debug_dumpmem() takes physical registers */
#define DUMP_IO_BASE	0xF0000000UL

void vos_debug_halt(void)
{
	kernel_halt();
}
EXPORT_SYMBOL(vos_debug_halt);

static void dump_line(ULONG addr, const u8 *p, unsigned int n)
{
	char hex[16 * 3 + 1], asc[17];
	unsigned int i;

	for (i = 0; i < 16; i++) {
		if (i < n) {
			snprintf(hex + i * 3, 4, " %02x", p[i]);
			asc[i] = p[i] >= 0x20 && p[i] < 0x7f ? p[i] : '.';
		} else {
			snprintf(hex + i * 3, 4, "   ");
			asc[i] = ' ';
		}
	}
	asc[16] = '\0';
	pr_info("%08lX :%s  %s\n", addr, hex, asc);
}

void debug_dumpmem(ULONG addr, ULONG length)
{
	void __iomem *io = NULL;
	ULONG start = addr & ~3UL, off;
	u8 line[16];

	if (!addr || !length) {
		pr_warn("debug_dumpmem: invalid addr 0x%08lx length 0x%lx\n", addr, length);
		return;
	}
	if (start >= DUMP_IO_BASE) {
		io = ioremap(start, length);
		if (!io) {
			pr_warn("debug_dumpmem: cannot map 0x%08lx\n", start);
			return;
		}
	}
	pr_info("dump addr=0x%08lx length=0x%08lx to console:\n", start, length);
	for (off = 0; off < length; off += 16) {
		unsigned int n = min_t(ULONG, 16, length - off), i;

		for (i = 0; i < n; i += 4) {
			u32 v = io ? readl(io + off + i) : *(u32 *)(start + off + i);

			memcpy(line + i, &v, 4);
		}
		dump_line(start + off, line, n);
	}
	if (io)
		iounmap(io);
}
EXPORT_SYMBOL(debug_dumpmem);

void debug_dumpmem2file(ULONG addr, ULONG length, CHAR *filename)
{
	VOS_FILE f;
	int n;

	pr_info("dump addr=0x%08lx length=0x%08lx to file %s\n", addr, length, filename);
	f = vos_file_open(filename, O_WRONLY | O_CREAT | O_TRUNC | O_SYNC, 0644);
	if (f == VOS_FILE_INVALID) {
		pr_warn("debug_dumpmem2file: open %s failed\n", filename);
		return;
	}
	n = vos_file_write(f, (const void *)addr, length);
	if (vos_file_close(f))
		pr_warn("debug_dumpmem2file: close %s failed\n", filename);
	pr_info("dump file %s\n", n == (int)length ? "success" : "fail");
}
EXPORT_SYMBOL(debug_dumpmem2file);

static void (*kmsg_hook)(const char *fmtstr, ...);

void debug_kmsg_register(void (*fp)(const char *fmtstr, ...))
{
	WRITE_ONCE(kmsg_hook, fp);
}
EXPORT_SYMBOL(debug_kmsg_register);

/* the hook gets the formatted text, as ("%s", text) */
void debug_kmsg(char *fmtstr, ...)
{
	void (*hook)(const char *fmtstr, ...) = READ_ONCE(kmsg_hook);
	char buf[256];
	va_list ap;

	va_start(ap, fmtstr);
	vsnprintf(buf, sizeof(buf), fmtstr, ap);
	va_end(ap);
	if (hook)
		hook("%s", buf);
	else
		pr_info("%s", buf);
}
EXPORT_SYMBOL(debug_kmsg);
