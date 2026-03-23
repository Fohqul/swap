#pragma once

#ifdef _WIN32
#include <windows.h>
__declspec(noreturn) void except(LPCWSTR message, ...);
#endif
