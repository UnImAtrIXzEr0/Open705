/* SPDX-License-Identifier: LGPL-2.1-or-later
 * What codec2 and newlib's libm want of a C library the app does not have.
 * codec2 only prints when asked to be verbose, and never is: nothing goes
 * anywhere. A failed assert stops as the app's own do (rtos/hooks.c). */
#include <ctype.h>
#include <reent.h>
#include <stdio.h>

void vAssertCalled(const char *file, int line);

static struct _reent reent;             /* stderr is a pointer in it */
struct _reent *_impure_ptr = &reent;
static int err;

/* <ctype.h>'s classes, by character + 1: codec2 only looks for letters and
 * digits (reliable_text.c) */
const char _ctype_[1 + 256] = {
    [1 + '0' ... 1 + '9'] = _N,
    [1 + 'A' ... 1 + 'Z'] = _U,
    [1 + 'a' ... 1 + 'z'] = _L,
};

int *__errno(void)
{
    return &err;
}

void __assert_func(const char *file, int line, const char *func, const char *what)
{
    (void)func;
    (void)what;
    vAssertCalled(file, line);
    for (;;)
        ;
}

void abort(void)
{
    vAssertCalled("codec2 abort", 0);
    for (;;)
        ;
}

int fprintf(FILE *f, const char *fmt, ...)
{
    (void)f;
    (void)fmt;
    return 0;
}

size_t fwrite(const void *p, size_t size, size_t n, FILE *f)
{
    (void)p;
    (void)size;
    (void)f;
    return n;
}

/* libm's unwinding tables name these (its tables are discarded, app.ld);
 * without them libgcc's whole unwinder would come in */
void __aeabi_unwind_cpp_pr0(void)
{
}

void __aeabi_unwind_cpp_pr1(void)
{
}
