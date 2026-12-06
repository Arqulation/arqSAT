/* Copyright (c) 2026 Magnominus
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "kernel.h"

void* memcpy(void* to, const void* from, size_t n)
{
	uint8_t* d = to;
	const uint8_t* s = from;
	while (n--) {
		*d++ = *s++;
	}
	return to;
}

void* memset(void* to, int c, size_t n)
{
	uint8_t* d = to;
	while (n--) {
		*d++ = (uint8_t) c;
	}
	return to;
}

int memcmp(const void* a, const void* b, size_t n)
{
	const uint8_t *x = a, *y = b;
	for (; n--; x++, y++) {
		if (*x != *y) {
			return *x - *y;
		}
	}
	return 0;
}
