#pragma once

#ifdef _WIN32
#include <windows.h>
__declspec(noreturn) void except(LPCWSTR message, ...);
#else
void except(const char *message, ...) __attribute__((noreturn));
#endif
