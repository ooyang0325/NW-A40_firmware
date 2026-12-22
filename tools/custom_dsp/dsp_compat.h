#ifndef DSP_COMPAT_H
#define DSP_COMPAT_H

#if defined(__arm__) && defined(__linux__)
#include <math.h>
#include <pthread.h>
#include <time.h>
#include <dlfcn.h>

/* The NW-A40 libc/libm/libpthread/librt/libdl expose GLIBC_2.4.
   Keep the original ARM EABI interfaces when building with a newer sysroot. */
extern double dsp_compat_pow(double, double);
extern double dsp_compat_exp(double);
extern int dsp_compat_pthread_create(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);
extern int dsp_compat_pthread_join(pthread_t, void **);
extern int dsp_compat_pthread_once(pthread_once_t *, void (*)(void));
extern int dsp_compat_clock_gettime(clockid_t, struct timespec *);
extern void *dsp_compat_dlsym(void *, const char *);

__asm__(".symver dsp_compat_pow,pow@GLIBC_2.4");
__asm__(".symver dsp_compat_exp,exp@GLIBC_2.4");
__asm__(".symver dsp_compat_pthread_create,pthread_create@GLIBC_2.4");
__asm__(".symver dsp_compat_pthread_join,pthread_join@GLIBC_2.4");
__asm__(".symver dsp_compat_pthread_once,pthread_once@GLIBC_2.4");
__asm__(".symver dsp_compat_clock_gettime,clock_gettime@GLIBC_2.4");
__asm__(".symver dsp_compat_dlsym,dlsym@GLIBC_2.4");

#define pow dsp_compat_pow
#define exp dsp_compat_exp
#define pthread_create dsp_compat_pthread_create
#define pthread_join dsp_compat_pthread_join
#define pthread_once dsp_compat_pthread_once
#define clock_gettime dsp_compat_clock_gettime
#define dlsym dsp_compat_dlsym
#endif

#endif
