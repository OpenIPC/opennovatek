// SPDX-License-Identifier: GPL-2.0
/*
 * sscanf_s / vsscanf_s: sscanf with bounded string conversions, see
 * include/kwrap/stdio.h for the contract. Self-contained (no libc or
 * kernel helpers) so that the host test builds the same code.
 */
#ifndef HOST_TEST
#include <linux/kernel.h>
#include <linux/export.h>
#endif
#include <stdarg.h>
#include <kwrap/stdio.h>

#define NUM_MAX_WIDTH	31	/* longest integer field taken */

enum ss_size { SZ_CHAR, SZ_SHORT, SZ_INT, SZ_LLONG };

static int ss_isspace(int c)
{
	return c == ' ' || (c >= '\t' && c <= '\r');
}

static int ss_digit(int c, int base)
{
	int v;

	if (c >= '0' && c <= '9')
		v = c - '0';
	else if (c >= 'a' && c <= 'z')
		v = c - 'a' + 10;
	else if (c >= 'A' && c <= 'Z')
		v = c - 'A' + 10;
	else
		return -1;
	return v < base ? v : -1;
}

/*
 * Parse an integer of at most width chars. base 0 picks 8/10/16 from the
 * prefix. Returns chars consumed, 0 if there is no number.
 */
static int ss_number(const char *s, int width, int base, unsigned long long *out)
{
	unsigned long long v = 0;
	int i = 0, neg = 0, digits = 0, d;

	if (i < width && (s[i] == '+' || s[i] == '-')) {
		neg = s[i] == '-';
		i++;
	}
	if ((base == 0 || base == 16) && i + 1 < width && s[i] == '0' &&
	    (s[i + 1] == 'x' || s[i + 1] == 'X') && i + 2 < width &&
	    ss_digit((unsigned char)s[i + 2], 16) >= 0) {
		base = 16;
		i += 2;
	} else if (base == 0) {
		base = (i < width && s[i] == '0') ? 8 : 10;
	}
	while (i < width && (d = ss_digit((unsigned char)s[i], base)) >= 0) {
		v = v * base + d;
		i++;
		digits++;
	}
	if (!digits)
		return 0;
	*out = neg ? 0 - v : v;
	return i;
}

int vsscanf_s(const char *buf, const char *fmt, va_list args)
{
	const char *s = buf;
	int stored = 0;		/* fields assigned */
	int done = 0;		/* conversions completed, assigned or not */

	while (*fmt) {
		int suppress = 0, width = 0, base = 10;
		enum ss_size size = SZ_INT;
		char conv;

		if (ss_isspace((unsigned char)*fmt)) {
			while (ss_isspace((unsigned char)*fmt))
				fmt++;
			while (ss_isspace((unsigned char)*s))
				s++;
			continue;
		}
		if (*fmt != '%' || fmt[1] == '%') {
			if (*fmt == '%')
				fmt++;
			if (!*s)
				goto input_end;
			if (*s != *fmt)
				return stored;
			s++;
			fmt++;
			continue;
		}

		fmt++;
		if (*fmt == '*') {
			suppress = 1;
			fmt++;
		}
		while (*fmt >= '0' && *fmt <= '9')
			width = width * 10 + (*fmt++ - '0');
		for (;; fmt++) {
			if (*fmt == 'h')
				size = size == SZ_SHORT ? SZ_CHAR : SZ_SHORT;
			else if (*fmt == 'l')
				size = size == SZ_INT && fmt[-1] == 'l' ? SZ_LLONG : SZ_INT;
			else if (*fmt == 'q' || *fmt == 'L')
				size = SZ_LLONG;
			else
				break;
		}
		conv = *fmt++;

		if (conv == 'n') {
			if (!suppress)
				*va_arg(args, int *) = (int)(s - buf);
			done++;
			continue;
		}

		if (conv != 'c' && conv != '[') {
			while (ss_isspace((unsigned char)*s))
				s++;
		}
		if (!*s)
			goto input_end;

		switch (conv) {
		case 's': {
			char *dst = NULL;
			unsigned int cap = 0, n = 0;

			if (!suppress) {
				dst = va_arg(args, char *);
				cap = va_arg(args, unsigned int);
			}
			while (s[n] && !ss_isspace((unsigned char)s[n]) &&
			       (!width || (int)n < width))
				n++;
			if (!suppress) {
				unsigned int i;

				if (n + 1 > cap)
					goto overflow;
				for (i = 0; i < n; i++)
					dst[i] = s[i];
				dst[n] = '\0';
				stored++;
			}
			s += n;
			done++;
			break;
		}
		case 'c': {
			char *dst = NULL;
			unsigned int cap = 0;
			int n = width ? width : 1, i;

			if (!suppress) {
				dst = va_arg(args, char *);
				cap = va_arg(args, unsigned int);
				if ((unsigned int)n > cap)
					goto overflow;
			}
			for (i = 0; i < n; i++)
				if (!s[i])
					goto input_end;
			if (!suppress) {
				for (i = 0; i < n; i++)
					dst[i] = s[i];
				stored++;
			}
			s += n;
			done++;
			break;
		}
		case '[': {
			unsigned char set[256];
			int invert = 0, i, n = 0;
			char *dst = suppress ? NULL : va_arg(args, char *);

			/* no size argument: only a width bounds what is stored */
			if (dst && !width)
				return stored;
			if (*fmt == '^') {
				invert = 1;
				fmt++;
			}
			for (i = 0; i < 256; i++)
				set[i] = 0;
			/* a leading ']' is a member, not the end of the set */
			if (*fmt == ']')
				set[(unsigned char)*fmt++] = 1;
			while (*fmt && *fmt != ']') {
				unsigned char lo = *fmt++;

				if (*fmt == '-' && fmt[1] && fmt[1] != ']' &&
				    (unsigned char)fmt[1] >= lo) {
					unsigned char hi = fmt[1];

					for (i = lo; i <= hi; i++)
						set[i] = 1;
					fmt += 2;
				} else {
					set[lo] = 1;
				}
			}
			if (*fmt == ']')
				fmt++;
			while (s[n] && (set[(unsigned char)s[n]] ^ invert) &&
			       (!width || n < width)) {
				if (dst)
					dst[n] = s[n];
				n++;
			}
			if (!n)
				return stored;
			if (dst) {
				dst[n] = '\0';
				stored++;
			}
			s += n;
			done++;
			break;
		}
		case 'd':
		case 'i':
		case 'u':
		case 'o':
		case 'x':
		case 'X':
		case 'p': {
			unsigned long long v;
			int w = width && width < NUM_MAX_WIDTH ? width : NUM_MAX_WIDTH;
			int n;

			if (conv == 'i')
				base = 0;
			else if (conv == 'o')
				base = 8;
			else if (conv == 'x' || conv == 'X' || conv == 'p')
				base = 16;
			if (conv == 'p')
				size = SZ_INT;	/* pointers are 32-bit */
			n = ss_number(s, w, base, &v);
			if (!n)
				return stored;
			s += n;
			if (!suppress) {
				switch (size) {
				case SZ_CHAR:
					*va_arg(args, signed char *) = (signed char)v;
					break;
				case SZ_SHORT:
					*va_arg(args, short *) = (short)v;
					break;
				case SZ_LLONG:
					*va_arg(args, long long *) = (long long)v;
					break;
				default:
					*va_arg(args, int *) = (int)v;
					break;
				}
				stored++;
			}
			done++;
			break;
		}
		default:
			/* floating point and unknown conversions end the scan */
			goto input_end;
		}
	}
	return stored;

overflow:
input_end:
	return done ? stored : -1;
}

int sscanf_s(const char *buf, const char *fmt, ...)
{
	va_list args;
	int ret;

	va_start(args, fmt);
	ret = vsscanf_s(buf, fmt, args);
	va_end(args);
	return ret;
}

#ifndef HOST_TEST
EXPORT_SYMBOL(vsscanf_s);
EXPORT_SYMBOL(sscanf_s);
#endif
