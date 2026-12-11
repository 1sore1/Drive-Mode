// SPDX-License-Identifier: MPL-2.0
// Unit-test output and termination intercepted by tools/test_arm.py.
#include <stddef.h>
static void* stderr = NULL;
extern "C" {
int printf(const char*, ...);
int fprintf(void*, const char*, ...);
__attribute__((noreturn)) void exit(int);
void* memset(void*, int, size_t);
size_t strlen(const char*);
}
