//
// Copyright(C) 2026 Derek Quenneville
//
// You can redistribute and/or modify this program under the terms of the
// GNU General Public License version 2 as published by the Free Software
// Foundation, or any later version. This program is distributed WITHOUT
// ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
// FITNESS FOR A PARTICULAR PURPOSE.
//
//
// Minimal printf-family implementation for LoopyManiac (carried over from
// loopy-sopwith).
//
// picolibc ships several printf implementations and this toolchain's default
// resolves to a cut-down one that ignores width, precision and %s entirely --
// it stops at the first such conversion, so every formatted menu label and
// score came out as a single character. Rather than depend on which variant a
// given toolchain build happens to default to, we provide our own.
//
// This covers exactly the conversions Sopwith uses:
//
//   %s  %c  %d  %i  %u  %x  %X  %ld  %lu  %%  and %p
//   flags '-' and '0', a numeric field width, and a precision (".n"),
//   which the game uses to truncate strings, as in "%-3.3s".
//
// Floating point is deliberately not supported: the game never formats a
// float, and leaving it out keeps this small.
//
// Defining snprintf/vsnprintf here means the linker resolves them from this
// file and never pulls picolibc's versions in.
//

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

// Output sink: writes into the caller's buffer while counting every character
// that *would* have been produced, so we can return the C99 length.
struct outbuf {
	char *buf;
	size_t size; // total buffer size, including the NUL
	size_t len;  // characters that would have been written
};

static void Emit(struct outbuf *o, char c)
{
	if (o->buf != NULL && o->len + 1 < o->size) {
		o->buf[o->len] = c;
	}
	++o->len;
}

static void EmitPad(struct outbuf *o, char c, int n)
{
	while (n-- > 0) {
		Emit(o, c);
	}
}

// Render an unsigned value into buf (reversed on the way out) and return its
// length. base is 10 or 16; 'upper' selects the hex digit case.
static int FormatUnsigned(char *buf, unsigned long v, unsigned base, bool upper)
{
	const char *digits =
	    upper ? "0123456789ABCDEF" : "0123456789abcdef";
	char tmp[24];
	int n = 0, i;

	if (v == 0) {
		tmp[n++] = '0';
	}
	while (v != 0) {
		tmp[n++] = digits[v % base];
		v /= base;
	}
	for (i = 0; i < n; ++i) {
		buf[i] = tmp[n - 1 - i];
	}
	return n;
}

int vsnprintf(char *str, size_t size, const char *fmt, va_list ap)
{
	struct outbuf o;
	const char *p = fmt;

	o.buf = str;
	o.size = size;
	o.len = 0;

	while (*p != '\0') {
		bool left = false, zero = false, is_long = false;
		bool negative = false, upper = false;
		int width = 0, prec = -1;
		unsigned base = 10;
		char numbuf[24];
		int numlen = 0;
		const char *sval = NULL;
		int slen = 0;
		int pad;

		if (*p != '%') {
			Emit(&o, *p++);
			continue;
		}
		++p;

		// Flags.
		for (;;) {
			if (*p == '-') {
				left = true;
			} else if (*p == '0') {
				zero = true;
			} else {
				break;
			}
			++p;
		}

		// Field width, either literal or "*".
		if (*p == '*') {
			width = va_arg(ap, int);
			if (width < 0) {
				left = true;
				width = -width;
			}
			++p;
		} else {
			while (*p >= '0' && *p <= '9') {
				width = width * 10 + (*p - '0');
				++p;
			}
		}

		// Precision.
		if (*p == '.') {
			++p;
			prec = 0;
			if (*p == '*') {
				prec = va_arg(ap, int);
				++p;
			} else {
				while (*p >= '0' && *p <= '9') {
					prec = prec * 10 + (*p - '0');
					++p;
				}
			}
		}

		// Length modifiers. 'h' promotes to int anyway, so ignore it.
		while (*p == 'l' || *p == 'h' || *p == 'z') {
			if (*p == 'l' || *p == 'z') {
				is_long = true;
			}
			++p;
		}

		switch (*p) {
		case '\0':
			// Trailing '%' with no conversion; emit it literally.
			Emit(&o, '%');
			continue;

		case '%':
			Emit(&o, '%');
			++p;
			continue;

		case 'c':
			numbuf[0] = (char) va_arg(ap, int);
			numlen = 1;
			sval = numbuf;
			slen = 1;
			break;

		case 's': {
			sval = va_arg(ap, const char *);
			if (sval == NULL) {
				sval = "(null)";
			}
			// Precision caps the number of characters taken.
			while (sval[slen] != '\0' &&
			       (prec < 0 || slen < prec)) {
				++slen;
			}
			break;
		}

		case 'd':
		case 'i': {
			long v = is_long ? va_arg(ap, long)
			                 : (long) va_arg(ap, int);
			unsigned long uv;

			if (v < 0) {
				negative = true;
				// Negate in unsigned space so LONG_MIN works.
				uv = (unsigned long) -(v + 1) + 1u;
			} else {
				uv = (unsigned long) v;
			}
			numlen = FormatUnsigned(numbuf, uv, 10, false);
			break;
		}

		case 'u':
		case 'x':
		case 'X':
		case 'p': {
			unsigned long uv;

			if (*p == 'p') {
				uv = (unsigned long) (uintptr_t)
				    va_arg(ap, void *);
				base = 16;
			} else {
				uv = is_long
				         ? va_arg(ap, unsigned long)
				         : (unsigned long) va_arg(ap,
				                                  unsigned int);
				if (*p != 'u') {
					base = 16;
					upper = (*p == 'X');
				}
			}
			numlen = FormatUnsigned(numbuf, uv, base, upper);
			break;
		}

		default:
			// Unknown conversion: emit it verbatim so nothing is
			// silently swallowed.
			Emit(&o, '%');
			Emit(&o, *p++);
			continue;
		}
		++p;

		// Common padding and emission for both strings and numbers.
		if (sval != NULL) {
			pad = width - slen;
			if (!left) {
				EmitPad(&o, ' ', pad);
			}
			while (slen-- > 0) {
				Emit(&o, *sval++);
			}
			if (left) {
				EmitPad(&o, ' ', pad);
			}
		} else {
			int i;

			pad = width - numlen - (negative ? 1 : 0);
			// Zero padding is ignored when left-aligned, and the
			// sign must precede the zeros.
			if (!left && zero) {
				if (negative) {
					Emit(&o, '-');
					negative = false;
				}
				EmitPad(&o, '0', pad);
			} else if (!left) {
				EmitPad(&o, ' ', pad);
			}
			if (negative) {
				Emit(&o, '-');
			}
			for (i = 0; i < numlen; ++i) {
				Emit(&o, numbuf[i]);
			}
			if (left) {
				EmitPad(&o, ' ', pad);
			}
		}
	}

	if (o.buf != NULL && o.size > 0) {
		o.buf[o.len < o.size ? o.len : o.size - 1] = '\0';
	}
	return (int) o.len;
}

int snprintf(char *str, size_t size, const char *fmt, ...)
{
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(str, size, fmt, ap);
	va_end(ap);
	return n;
}

int vsprintf(char *str, const char *fmt, va_list ap)
{
	// No bound available; SIZE_MAX effectively disables truncation.
	return vsnprintf(str, (size_t) -1, fmt, ap);
}

int sprintf(char *str, const char *fmt, ...)
{
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(str, (size_t) -1, fmt, ap);
	va_end(ap);
	return n;
}
