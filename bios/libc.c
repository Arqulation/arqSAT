/* Copyright (c) 2026 Magnominus
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "kernel.h"

// Both a long at a time where they can.
void* memcpy(void* to, const void* from, size_t n)
{
	uint8_t* d = to;
	const uint8_t* s = from;
	if (!(((uintptr_t) d | (uintptr_t) s) & 3)) {
		for (; n >= 4; n -= 4, d += 4, s += 4) {
			*(uint32_t*) d = *(const uint32_t*) s;
		}
	}
	while (n--) {
		*d++ = *s++;
	}
	return to;
}

void* memset(void* to, int c, size_t n)
{
	uint8_t* d = to;
	for (; n && ((uintptr_t) d & 3); n--) {
		*d++ = (uint8_t) c;
	}
	const uint32_t v = (uint8_t) c * 0x01010101u;
	for (; n >= 16; n -= 16, d += 16) {
		((uint32_t*) d)[0] = v;
		((uint32_t*) d)[1] = v;
		((uint32_t*) d)[2] = v;
		((uint32_t*) d)[3] = v;
	}
	for (; n >= 4; n -= 4, d += 4) {
		*(uint32_t*) d = v;
	}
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
