#include "include/string.h"

static void sprintf_pad(char** buf_ptr, int count, char pad_char) {
    for (int i = 0; i < count; ++i) *(*buf_ptr)++ = pad_char;
}

// Emits `text` right-padded/left-padded to `width`. zero_pad only applies
// when not left-justified (matches real printf -- '0' is meaningless with
// '-'), and a leading '-' (from itoa()'s signed output) stays before any
// zero-padding rather than after it, e.g. "%05d" of -42 -> "-0042".
static void sprintf_write(char** buf_ptr, const char* text, int width, bool left_justify, bool zero_pad) {
    int len = (int)strlen(text);
    int pad = width - len;
    if (pad < 0) pad = 0;

    if (!left_justify) {
        if (zero_pad && text[0] == '-') {
            *(*buf_ptr)++ = '-';
            ++text;
            --len;
            sprintf_pad(buf_ptr, pad, '0');
        } else {
            sprintf_pad(buf_ptr, pad, zero_pad ? '0' : ' ');
        }
    }
    for (int i = 0; i < len; ++i) *(*buf_ptr)++ = text[i];
    if (left_justify) sprintf_pad(buf_ptr, pad, ' ');
}

// Supports the standard integer/string conversions (d, i, u, o, x, X, c,
// s, p, %), the '-' (left-justify) and '0' (zero-pad) flags, and a
// numeric field width -- covers what every call site in this codebase
// (and any reasonable future one) actually needs. Deliberately does not
// support precision (.N), length modifiers (l/ll/h), or float conversions
// (%f/%e/%g) -- nothing here is 64-bit or float, and this is a
// freestanding kernel with no float-formatting infrastructure to speak of.
//
// Split into vsprintf() (the real implementation) + sprintf() (a 3-line
// va_start/va_end wrapper) so callers that already have a va_list --
// e.g. a caller's own variadic logging wrapper -- can format without a
// second, redundant va_start. Mirrors serial.cpp's existing
// printf_serial()/vprintf_serial() split.
int vsprintf(char* buffer, const char* format, va_list list) {
    char* buf_ptr = buffer;

    for (int i = 0; format[i]; ++i) {
        if (format[i] != '%') {
            *buf_ptr++ = format[i];
            continue;
        }
        ++i;

        bool left_justify = false;
        bool zero_pad = false;
        for (;;) {
            if (format[i] == '-') { left_justify = true; ++i; }
            else if (format[i] == '0') { zero_pad = true; ++i; }
            else break;
        }

        int width = 0;
        while (format[i] >= '0' && format[i] <= '9') {
            width = width * 10 + (format[i] - '0');
            ++i;
        }

        if (format[i] == '\0') {
            // Trailing lone '%' -- emit it literally and stop rather than
            // reading past the format string's terminator.
            *buf_ptr++ = '%';
            break;
        }

        switch (format[i]) {
            case 'c': {
                char c[2] = { (char)va_arg(list, int), '\0' };
                sprintf_write(&buf_ptr, c, width, left_justify, false);
                break;
            }
            case 's': {
                const char* str = va_arg(list, char*);
                sprintf_write(&buf_ptr, str, width, left_justify, false);
                break;
            }
            case 'd':
            case 'i': {
                sprintf_write(&buf_ptr, itoa(va_arg(list, int), 10), width, left_justify, zero_pad);
                break;
            }
            case 'u': {
                sprintf_write(&buf_ptr, utoa(va_arg(list, unsigned int), 10), width, left_justify, zero_pad);
                break;
            }
            case 'o': {
                sprintf_write(&buf_ptr, utoa(va_arg(list, unsigned int), 8), width, left_justify, zero_pad);
                break;
            }
            case 'x':
            case 'X': {
                char* hex = utoa(va_arg(list, unsigned int), 16);
                if (format[i] == 'X') {
                    for (char* h = hex; *h; ++h) if (*h >= 'a' && *h <= 'f') *h -= 32;
                }
                sprintf_write(&buf_ptr, hex, width, left_justify, zero_pad);
                break;
            }
            case 'p': {
                char* hex = utoa((unsigned int)(uintptr_t)va_arg(list, void*), 16);
                char pbuf[12] = { '0', 'x' };
                int k = 0;
                while (hex[k] && k < 8) { pbuf[2 + k] = hex[k]; ++k; }
                pbuf[2 + k] = '\0';
                sprintf_write(&buf_ptr, pbuf, width, left_justify, false);
                break;
            }
            case '%': {
                *buf_ptr++ = '%';
                break;
            }
            default: {
                // Unrecognized conversion -- emit both characters literally
                // rather than silently swallowing the '%'.
                *buf_ptr++ = '%';
                *buf_ptr++ = format[i];
                break;
            }
        }
    }

    *buf_ptr = '\0';
    return buf_ptr - buffer;
}

int sprintf(char* buffer, const char* format, ...) {
    va_list list;
    va_start(list, format);
    int result = vsprintf(buffer, format, list);
    va_end(list);
    return result;
}

char* strchr(const char *str, int c) {
    while (*str != '\0') {
        if (*str == c) {
            return (char *)str;
        }
        ++str;
    }

    return NULL;
}

char* strtok(char *str, const char *delim) {
    static char *lastToken = NULL;  // Keeps track of the last token

    if (str != NULL) {
        lastToken = str;
    } else if (lastToken == NULL) {
        return NULL;  // No more tokens to be found
    }

    // Skip leading delimiters
    char *startToken = lastToken;
    while (*startToken != '\0' && strchr(delim, *startToken) != NULL) {
        ++startToken;
    }

    if (*startToken == '\0') {
        return NULL;  // Reached the end of the input string
    }

    // Find the end of the token
    char *endToken = startToken + 1;
    while (*endToken != '\0' && strchr(delim, *endToken) == NULL) {
        ++endToken;
    }

    // Update the last token pointer for the next call
    lastToken = (*endToken != '\0') ? endToken + 1 : NULL;

    // Null-terminate the token
    *endToken = '\0';

    return startToken;
}

// Shared scratch buffer for itoa()/utoa() -- one slot at index 0 reserved
// for itoa()'s '-' sign, indices 1..32 hold up to 32 base-2 digits (the
// worst case for a 32-bit value), index 33 is the null terminator. See
// docs/DOCS.md ("mods/std/string.cpp -- itoa()/utoa()/sprintf()").
static char g_itoa_buf[34];

static char* format_uint(unsigned int val, int base, bool uppercase) {
	static const char digits_lower[] = "0123456789abcdef";
	static const char digits_upper[] = "0123456789ABCDEF";
	const char* digits = uppercase ? digits_upper : digits_lower;
	int i = 33;
	g_itoa_buf[i] = '\0';
	if (val == 0) {
		g_itoa_buf[--i] = '0';
	} else {
		while (val && i > 0) {
			g_itoa_buf[--i] = digits[val % base];
			val /= base;
		}
	}
	return &g_itoa_buf[i];
}

// Always treats val as an unsigned magnitude, regardless of base -- the
// companion to itoa() below for genuinely unsigned formatting (%u/%o/%x).
char* utoa(unsigned int val, int base) {
	return format_uint(val, base, false);
}

// Non-decimal bases reinterpret val's bit pattern as unsigned (matches
// existing call sites like itoa(pointer_value, 16), and the common itoa()
// convention); base 10 is signed. Negation goes through unsigned
// arithmetic to dodge INT_MIN overflow (-INT_MIN doesn't fit in int).
char* itoa(int val, int base) {
	if (base != 10) return format_uint((unsigned int)val, base, false);
	if (val >= 0) return format_uint((unsigned int)val, 10, false);
	unsigned int mag = (unsigned int)(-(val + 1)) + 1;
	char* digits = format_uint(mag, 10, false);
	char* out = digits - 1; // g_itoa_buf always has room to grow left by one
	*out = '-';
	return out;
}

int atoi(char *s) {
    int acum = 0;
    int factor = 1;
    
    if (*s == '-') {
        factor = -1;
        s++;
    }
    
    while ((*s >= '0') && (*s <= '9')) {
        acum = acum * 10;
        acum = acum + (*s - 48);
        s++;
    }

    return (factor * acum);
}

// See docs/DOCS.md ("mods/std/string.cpp -- memset") -- same technique as
// memcpy() above (`rep stosl` instead of a byte-at-a-time loop), since this
// is just as hot (every buffer zero-init in the kernel goes through it).
void* memset(void* dest, uint8_t val, size_t count) {
	uint8_t* destC = (unsigned char*) dest;
	uint32_t val32 = (uint32_t)val * 0x01010101u;
	size_t words = count / 4;
	size_t trailing = count - words * 4;
	__asm__ volatile(
		"cld\n\t"
		"rep stosl"
		: "+D"(destC), "+c"(words)
		: "a"(val32)
		: "memory"
	);
	for (size_t i = 0; i < trailing; i++) destC[i] = val;
	return dest;
}

void* memchr(const void* str, int c, size_t n) {
	uint8_t *p = (uint8_t*) str;
	uint8_t *end = p + n;
	while (p != end) {
        if (*p == c) return p; ++p;
    }
    return 0;
}

void* memmove(void* dst, const void* src, size_t n) {
	uint8_t *p = (uint8_t*)src;
	uint8_t *q = (uint8_t*)dst;
	uint8_t *end = p + n;
	if (q > p && q < end) {
		p = end;
		q += n;
		while (p != src) {
			*--q = *--p;
		}
	} else {
		while (p != end) {
			*q++ = *p++;
		}
	}
	return dst;
}

size_t strlen(const char* str) {
	uint32_t len = 0;
	while (str[len] && str[len] != '\0') len++;
	return len;
}

size_t strspn(const char* str1, const char* str2) {
	const char* s = str1;
	const char* c;
	while (*str1) {
		for (c = str2; *c; c++)
	    	if (*str1 == *c) break;
		if (*c == '\0') break;
		str1++;
    }
    return str1 - s;
}

char* strcat(char* dest, const char* src) {
	char *rdest = dest;
	while (*dest) dest++;
	while (*dest++ = *src++);
	return rdest;
}

// Taken from: https://wiki.osdev.org/Meaty_Skeleton
int memcmp(const void* aptr, const void* bptr, size_t size) {
	const unsigned char* a = (const unsigned char*) aptr;
	const unsigned char* b = (const unsigned char*) bptr;
	for (size_t i = 0; i < size; i++) {
		if (a[i] < b[i]) return -1;
		else if (b[i] < a[i]) return 1;
	}
	return 0;
}

// Taken from: https://forum.osdev.org/viewtopic.php?f=13&t=1637
char *strcpy(char *s1, const char *s2) {
    char *s1_p = s1;
    while (*s1++ = *s2++);
    return s1_p;
}

// https://github.com/ApplePy/osdev/blob/master/string.c
// See docs/DOCS.md ("mods/std/string.cpp -- strcmp()") -- the old version
// ran strlen() on both strings (two full scans) before ever comparing a
// byte, then a third full pass via strncmp() -- for two long, mostly-equal
// strings (a common case in this codebase's VFS lookups and ELF symbol
// search) that's 3 passes over the data to do what 1 pass suffices for.
// Also fixes a real bug: on a length mismatch it returned `s2 - s1` (a raw
// pointer difference, essentially meaningless/nondeterministic depending on
// where the two buffers happen to sit in memory) instead of a proper
// sign-of-difference comparison result.
int strcmp(const char *s1, const char *s2) {
	while (*s1 && (*s1 == *s2)) {
		s1++;
		s2++;
	}
	return *(const unsigned char*)s1 - *(const unsigned char*)s2;
}

// https://github.com/ApplePy/osdev/blob/master/string.c
int strncmp(const char *s1, const char *s2, size_t n) {
	unsigned int count = 0;
	while (count < n) {
		if (s1[count] == s2[count])
		{
			if (s1[count] == '\0') return 0;
			else {count++;}
		}
		else {return s1[count] - s2[count];}
	}
	return 0;
}

// Taken from: https://github.com/ApplePy/osdev/blob/master/string.c
char *strncpy(char *s1, const char *s2, size_t n) {
	unsigned int extern_iter = 0;
	unsigned int iterator = 0;
	for (iterator = 0; iterator < n; iterator++) {
		if (s2[iterator] != '\0')
			s1[iterator] = s2[iterator];
		else {
			s1[iterator] = s2[iterator];
			extern_iter = iterator + 1;
			break;
		}
	}
	while (extern_iter < n) {
		s1[extern_iter] = '\0';
		extern_iter++;
	}
	return s1;
}

// See docs/DOCS.md ("mods/std/string.cpp -- memcpy") for why this is
// `rep movsl` instead of the byte-at-a-time loop it replaces.
void* memcpy(void* dstptr, const void* srcptr, size_t size) {
	unsigned char* dst = (unsigned char*)dstptr;
	const unsigned char* src = (const unsigned char*)srcptr;
	size_t words = size / 4;
	size_t trailing = size - words * 4;
	__asm__ volatile(
		"cld\n\t"
		"rep movsl"
		: "+D"(dst), "+S"(src), "+c"(words)
		:
		: "memory"
	);
	for (size_t i = 0; i < trailing; i++) dst[i] = src[i];
	return dstptr;
}

char* strdup(const char *str) {
    if (str == NULL) {
        return NULL;
    }
    size_t len = strlen(str);
    char *new_str = malloc(len + 1);
    if (new_str == NULL) {
        return NULL;
    }
    strcpy(new_str, str);
    return new_str;
}

char* strtok_r(char *str, const char *delim, char **saveptr) {
    char *start;
    if (str) {
        start = str;
    } else if (*saveptr) {
        start = *saveptr;
    } else {
        return NULL;
    }

    // Skip leading delimiters
    start += strspn(start, delim);
    if (*start == '\0') {
        *saveptr = NULL;
        return NULL;
    }

    // Find end of token
    char *end = start + strcspn(start, delim);
    if (*end != '\0') {
        *end = '\0';      // Null-terminate token
        *saveptr = end + 1; // Save position for next call
    } else {
        *saveptr = NULL;  // No more tokens
    }

    return start;
}

size_t strcspn(const char *s, const char *reject) {
    const char *p, *r;
    size_t count = 0;

    for (p = s; *p != '\0'; ++p) {
        for (r = reject; *r != '\0'; ++r) {
            if (*p == *r) {
                return count;
            }
        }
        ++count;
    }

    return count;
}

// Write a strrchr function
char* strrchr(const char *str, int c) {
    const char *last = NULL;
    while (*str) {
        if (*str == c) {
            last = str;
        }
        str++;
    }
    return (char *)last; // Return the last occurrence or NULL if not found
}