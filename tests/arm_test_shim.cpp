// SPDX-License-Identifier: MPL-2.0
#include <stddef.h>
extern "C" {
__attribute__((noinline)) int printf(const char*, ...) { return 0; }
__attribute__((noinline)) int fprintf(void*, const char*, ...) { return 0; }
__attribute__((noinline, noreturn)) void exit(int) { for (;;) {} }
}
void operator delete(void*) noexcept {}
