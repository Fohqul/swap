#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include "except.h"

#ifdef _WIN32
#include <windows.h>

void except(LPCWSTR message, ...) {
	va_list args;
	va_start(args, message);
	vfwprintf(stderr, message, args);
	va_end(args);
	exit(EXIT_FAILURE);
}
#else
void except(const char *message, ...) {
	va_list args;
	va_start(args, message);
	vfprintf(stderr, message, args);
	va_end(args);
	exit(EXIT_FAILURE);
}
#endif
