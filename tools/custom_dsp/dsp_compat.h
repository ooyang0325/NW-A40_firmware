#ifndef DSP_COMPAT_H
#define DSP_COMPAT_H

#if defined(__arm__) && defined(__linux__)
#include <math.h>

/* Use the NW-A40's original ARM libm interfaces with newer sysroots. */
extern double dsp_compat_pow(double, double);
extern double dsp_compat_exp(double);

__asm__(".symver dsp_compat_pow,pow@GLIBC_2.4");
__asm__(".symver dsp_compat_exp,exp@GLIBC_2.4");

#define pow dsp_compat_pow
#define exp dsp_compat_exp
#endif

#endif
