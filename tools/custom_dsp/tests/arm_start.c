#if defined(__arm__) && defined(__linux__)
/* New GCC sysroots emit a GLIBC_2.34 startup reference from Scrt1.o.
   The old ARM EABI entry point has the same seven-argument ABI. */
typedef int (*main_fn)(int, char **, char **);
typedef void (*init_fn)(void);

extern int dsp_old_start(main_fn, int, char **, init_fn, init_fn, init_fn, void *);
__asm__(".symver dsp_old_start,__libc_start_main@GLIBC_2.4");

int __wrap___libc_start_main(main_fn main, int argc, char **argv,
                             init_fn init, init_fn fini, init_fn rtld_fini, void *stack_end) {
    return dsp_old_start(main,argc,argv,init,fini,rtld_fini,stack_end);
}
#endif
