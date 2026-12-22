/* SPDX-License-Identifier: LGPL-2.1-or-later
 * The two products codec2's __EMBEDDED__ build takes from CMSIS-DSP. */
#include <stddef.h>
#include "comp.h"

void codec2_dot_product_f32(float *a, float *b, size_t n, float *out)
{
    float s = 0.0f;

    for (size_t i = 0; i < n; i++)
        s += a[i] * b[i];
    *out = s;
}

void codec2_complex_dot_product_f32(COMP *a, COMP *b, size_t n, float *re, float *im)
{
    float r = 0.0f, j = 0.0f;

    for (size_t i = 0; i < n; i++) {
        r += a[i].real * b[i].real - a[i].imag * b[i].imag;
        j += a[i].real * b[i].imag + a[i].imag * b[i].real;
    }
    *re = r;
    *im = j;
}
